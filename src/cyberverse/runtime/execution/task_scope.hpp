/**
 * @file task_scope.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Owning child scope bound to a scheduler's pool
 * @version 0.2
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <expected>
#include <memory>
#include <optional>
#include <system_error>
#include <type_traits>
#include <utility>

#include <exec/static_thread_pool.hpp>
#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/error.hpp"
#include "cyberverse/runtime/execution/scheduler.hpp"
#include "cyberverse/runtime/execution/strand.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {

/**
 * @brief Copyable, non-owning handle to the pool scheduler.
 *
 * This is an alias for the concrete stdexec pool scheduler rather than a new
 * abstraction: runtime has a single pool implementation, so a wrapper would only
 * hide the type while dropping the capabilities of the real scheduler. The
 * alias gives the public API a stable name and a single place to change if the
 * pool ever changes.
 *
 * The handle is valid only while the scheduler that produced it is alive and
 * not closing, and only for operations scheduled before the pool is released.
 * Obtain it from task_scope::scheduler(), which returns std::nullopt once the
 * scope or its owner begins closing.
 */
using pool_scheduler = exec::static_thread_pool::scheduler;

} // namespace execution
} // namespace runtime
} // namespace cyberverse

#include "cyberverse/runtime/execution/detail/scope_state.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {

/**
 * @brief Owning child scope bound to a scheduler's worker pool.
 *
 * A task_scope owns every operation submitted through it: submit() and its
 * tracked variants spawn into the scope's own counting scope, and destroying
 * the scope cancels and joins them. It is created only by
 * scheduler::make_scope(); the returned object is movable but not copyable, and
 * the scheduler must outlive it.
 *
 * The scope is a full submission surface, just like scheduler: submit() is
 * fire-and-forget, the state-taking submit() records a caller-created
 * handle_state, submit_tracked() creates the state internally, and
 * submit_mapped() maps the sender's completion through a compile-time policy.
 * The difference is ownership: work submitted to a scheduler belongs to the
 * scheduler's root scope, work submitted to a task_scope belongs to this scope.
 *
 * Scope-wide cancellation uses request_stop(); the token is fused into the
 * operation environment of every submission, so cooperative senders observe it
 * through get_stop_token(). close() rejects new submissions, and join() waits
 * for every accepted operation. The destructor performs all three.
 *
 * Separation from scheduler:
 * - scheduler::close() cancels and joins every child scope created by
 *   make_scope() before releasing the pool. Child scopes are flat: a scope does
 *   not create further scopes, and its own close/join does not propagate to
 *   anything else.
 * - A scope may outlive the scheduler object: after close() its submissions
 *   return `closed` and scheduler() reports std::nullopt. It must not outlive
 *   the scheduler's pool in any other way, because its work runs on that pool.
 *
 * Thread safety: submit(), close(), and join() must be serialized by the owner;
 * scheduler() may be called from any thread. join() must not be called from a
 * task running on the same scope (it would wait for itself).
 */
class task_scope final {
public:
  task_scope(task_scope&&) noexcept;
  task_scope& operator=(task_scope&&) noexcept;

  /** @brief Cancel and join every accepted operation, then release the scope. */
  ~task_scope();

  task_scope(const task_scope&) = delete;
  task_scope& operator=(const task_scope&) = delete;

  /** @brief Whether this object owns a scope; false when moved from. */
  [[nodiscard]] bool is_attached() const noexcept { return state_ != nullptr; }

  /**
   * @brief Pool scheduler handle for composing work inside this scope.
   *
   * @return The pool scheduler, or std::nullopt once the scope is closed or the
   *         owning scheduler has begun closing. A returned handle must not be
   *         used after the scope is destroyed or the scheduler closes.
   */
  [[nodiscard]] std::optional<pool_scheduler> scheduler() const;

  /**
   * @brief Submit an arbitrary sender to this scope.
   *
   * The sender is started on the pool and associated with the scope, so
   * close()/join() wait for it. Value, error, and stopped completions are
   * consumed; use submit_tracked() when the outcome must be observed.
   *
   * @param sender Sender to execute.
   * @param options Reserved scheduling preferences.
   * @return Empty error code if spawned; `closed`, `submit_failed`, or
   *         `invalid_argument` (moved-from scope) otherwise.
   */
  template <stdexec::sender Sender>
  [[nodiscard]] std::error_code submit(Sender&& sender, schedule_options options = {}) {
    if (!state_) {
      return make_error_code(scheduler_errc::invalid_argument);
    }
    return detail::submit_on(*state_, std::forward<Sender>(sender), options);
  }

  /**
   * @brief Submit a sender and record its terminal outcome in @p state.
   *
   * Equivalent to scheduler::submit(sender, state, options), but the operation
   * is owned by this scope.
   *
   * @tparam Sender Sender with a completion shape accepted by
   *                track_spawnable().
   * @tparam R Result type observed on success.
   * @tparam E Error type observed on failure.
   * @param sender Sender to execute.
   * @param state Shared task state created by create_handle_and_state(); must
   *              be non-null.
   * @param options Reserved scheduling preferences.
   * @return Empty error code if spawned; `closed`, `submit_failed`, or
   *         `invalid_argument` otherwise.
   */
  template <stdexec::sender Sender, typename R, typename E>
  [[nodiscard]] std::error_code
  submit(Sender&& sender, std::shared_ptr<handle_state<R, E>> state, schedule_options options = {}) {
    if (!state_) {
      return make_error_code(scheduler_errc::invalid_argument);
    }
    return detail::submit_tracked_on(*state_, std::forward<Sender>(sender), std::move(state), options);
  }

  /**
   * @brief Submit a sender and return a handle for its terminal outcome.
   *
   * @tparam R Result type observed on success; void discards values.
   * @tparam E Error type observed on failure.
   * @tparam Sender Sender with a completion shape accepted by
   *                track_spawnable().
   * @param sender Sender to execute.
   * @param options Reserved scheduling preferences.
   * @return The observing handle on success; the submission error otherwise.
   */
  template <typename R = void, typename E = std::exception_ptr, stdexec::sender Sender>
  [[nodiscard]] std::expected<handle<R, E>, std::error_code> submit_tracked(Sender&& sender,
                                                                            schedule_options options = {}) {
    if (!state_) {
      return std::unexpected(make_error_code(scheduler_errc::invalid_argument));
    }
    return detail::submit_tracked_expected<R, E>(*state_, std::forward<Sender>(sender), options);
  }

  /**
   * @brief Submit a sender and shape its completion through a mapping policy.
   *
   * @tparam Map Compile-time mapping policy; see track_mapped().
   * @tparam Sender Sender to execute.
   * @param sender Sender to execute.
   * @param options Reserved scheduling preferences.
   * @return The observing handle on success; the submission error otherwise.
   */
  template <typename Map, stdexec::sender Sender>
  [[nodiscard]] std::expected<handle<typename Map::value_type, typename Map::error_type>, std::error_code>
  submit_mapped(Sender&& sender, schedule_options options = {}) {
    if (!state_) {
      return std::unexpected(make_error_code(scheduler_errc::invalid_argument));
    }
    return detail::submit_mapped_expected<Map>(*state_, std::forward<Sender>(sender), options);
  }

  /** @brief Request cooperative cancellation of every accepted operation. */
  void request_stop() noexcept;

  /** @brief Reject new submissions; idempotent. */
  void close() noexcept;

  /** @brief Block until every accepted operation finished; idempotent. */
  void join();

  /**
   * @brief Create a serial execution view over this scope.
   *
   * Submissions to the returned strand run one at a time in submission order,
   * but each step is spawned into this scope, so close()/join() wait for queued
   * strand work. Two strands on the same scope serialize independently.
   * Destroying the strand neither cancels nor waits for submitted work.
   *
   * @return Strand bound to this scope. For a moved-from scope the result
   *         rejects submissions with `invalid_argument`.
   */
  [[nodiscard]] strand make_strand() { return strand{ state_ }; }

private:
  friend class scheduler;

  /**
   * @brief Attach to a registered scope state.
   *
   * @param state Non-null state created by scheduler::make_scope().
   */
  explicit task_scope(std::shared_ptr<detail::scope_state> state) noexcept;

  /** @brief Shared scope state; null after a move. */
  std::shared_ptr<detail::scope_state> state_;
};

} // namespace execution
} // namespace runtime
} // namespace cyberverse
