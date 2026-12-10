/**
 * @file scheduler.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Explicit stdexec multithread task scheduler
 * @version 0.5
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <system_error>
#include <type_traits>
#include <utility>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/error.hpp"
#include "cyberverse/runtime/execution/handle.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {

/**
 * @brief Per-submission scheduling preferences.
 *
 * Currently empty. Future fields may describe affinity, priority, task tags,
 * or observation hooks without changing the submit signature.
 */
struct schedule_options {};

/**
 * @brief Scheduler initialization parameters.
 */
struct scheduler_init_options {
  /**
   * @brief Number of worker threads.
   *
   * Zero selects std::thread::hardware_concurrency(), falling back to one
   * worker when the platform reports zero.
   */
  std::uint32_t thread_count = 0;
};

} // namespace execution
} // namespace runtime
} // namespace cyberverse

// scheduler_impl is a detail header that expects the options, error enum, and
// make_error_code() above to be visible.
#include "cyberverse/runtime/execution/detail/scheduler_impl.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {

// strand is defined in execution/strand.hpp. It is only created by
// scheduler::make_strand(); including scheduler.hpp alone is not enough to use
// the returned value.
class strand;

// task_scope is defined in execution/task_scope.hpp. It is only created by
// scheduler::make_scope(); including scheduler.hpp alone is not enough to use
// the returned value.
class task_scope;

/**
 * @brief Explicit multithread task scheduler.
 *
 * scheduler owns a stdexec static_thread_pool and a counting scope. Senders
 * submitted through submit() are started on that pool, are associated with the
 * scheduler's counting scope, and are tracked until completion. close() stops
 * accepting submissions, requests cooperative global cancellation, waits for
 * every submitted operation to finish, and then destroys the pool.
 *
 * Lifecycle:
 * - Constructed uninitialized.
 * - init() may be called once; a successful init is final.
 * - Before a successful init(), every function except init() and the
 *   destructor throws std::system_error carrying scheduler_errc::not_initialized.
 *   Those failed calls do not consume the single initialization.
 * - After init(), the scheduler owns one root task_scope that every submission
 *   and strand is routed through; close() drains it through the same registry
 *   as child scopes, so there is no separate root shutdown path.
 * - close() is idempotent and may be called concurrently; every close caller
 *   waits until the first one has drained all submitted work.
 * - close() also cancels and joins every live child scope created by
 *   make_scope() before the pool is released.
 * - After close begins, submit(), init(), and strand submissions return closed.
 *
 * Submission forms (all of them install the fused scheduler-wide stop token and
 * are owned by the scheduler's root scope):
 * - submit(sender, options) is fire-and-forget. Value, error, and stopped
 *   completions are consumed and no result or handle is returned.
 * - submit(sender, state, options) records the terminal outcome in a shared
 *   handle_state<R, E>, installs that state's stop token in the operation
 *   environment, and lets the caller observe the result, wait, and request
 *   per-task cooperative cancellation through handle::cancel().
 * - submit_tracked<R, E>(sender, options) creates the state internally and
 *   returns std::expected<handle<R, E>, std::error_code>, so the common case
 *   does not need a separate create_handle_and_state() call.
 * - submit_mapped<Map>(sender, options) does the same but converts the
 *   sender's completion through a compile-time Map policy, so a coroutine that
 *   returns std::expected can report its domain error through handle::error().
 *
 * The scheduler remains the owner of every submitted operation. Handles only
 * observe it: destroying a handle neither cancels nor joins the operation.
 * Cancellation is cooperative, so close() still blocks on a task that never
 * observes its stop token. A per-task cancel request does not cancel other
 * tasks.
 *
 * The scheduler is not copyable or movable. A scheduler instance can be
 * constructed independently; default_scheduler() returns the process-wide
 * default instance. Concurrent init(), close(), and submit() calls are
 * serialized by the implementation; destruction must not race another call.
 *
 * close() is responsible for global cancellation: it requests stop on the
 * scheduler-wide stop source before waiting. Stop callbacks run on the thread
 * that calls close(), so they must not block or call back into the scheduler.
 *
 * Do not call close() or destroy the scheduler from a task submitted to the
 * same scheduler: close waits for that task and would deadlock waiting for
 * itself.
 */
class scheduler {
public:
  /** @brief Construct an uninitialized scheduler with no worker threads. */
  scheduler();

  /**
   * @brief Close the scheduler if necessary, cancelling and waiting for tasks.
   *
   * Equivalent to close(): outstanding operations receive a global stop
   * request and are then joined. Ignores the result of close(); errors are
   * intentionally not thrown from the destructor.
   */
  ~scheduler();

  scheduler(const scheduler&) = delete;
  scheduler& operator=(const scheduler&) = delete;
  scheduler(scheduler&&) = delete;
  scheduler& operator=(scheduler&&) = delete;

  /**
   * @brief Initialize the worker pool.
   *
   * A failed initialization leaves the scheduler uninitialized and may be
   * retried. A successful initialization is final; later calls return
   * already_initialized. Calls made when the scheduler is closing or closed
   * return closed.
   *
   * @param options Worker count and future initialization preferences.
   * @return Empty error code on success.
   */
  [[nodiscard]] std::error_code init(scheduler_init_options options = {});

  /**
   * @brief Stop accepting submissions, cancel cooperatively, and wait for tasks.
   *
   * The scheduler first changes to the closing state so every new submission
   * fails, then requests stop on its scheduler-wide stop source. Every submit
   * path injects that token into the operation environment, so cooperative
   * senders observe the request through get_stop_token(). The scheduler then
   * closes its counting scope, waits for every operation submitted before
   * close, and destroys the worker pool. The scheduler's own scheduling hop is
   * not cancelled: queued operations are still started and then observe the
   * request, so cooperative work can stop itself instead of being dropped
   * before it runs. Cancellation is not forced: a task that ignores the stop
   * token makes close block until it finishes or forever. Work spawned directly
   * on another context by a submitted task is outside this scheduler's tracking
   * and join.
   *
   * Stop callbacks triggered by the global request run on the thread that
   * calls close() and must not block, throw, or call back into the scheduler.
   *
   * Concurrent callers wait for the same close result. Calling close after a
   * successful close returns the previous result.
   *
   * @return Empty error code on success.
   */
  [[nodiscard]] std::error_code close();

  /**
   * @brief Create a child scope that submits to the same worker pool.
   *
   * The returned scope owns work submitted through it and must be destroyed
   * (or closed and joined) before the scheduler releases its pool. Unlike
   * pool-level scheduling, a child scope carries its own counting scope and
   * stop source: task_scope::close()/join() wait for its own work, and
   * task_scope::request_stop() cancels only that work.
   *
   * scheduler::close() treats every live child scope as part of its own drain:
   * it requests stop, closes, and joins them before destroying the pool. A
   * scope that outlives the scheduler object is inert afterwards: its
   * submissions return `closed` and scheduler() reports std::nullopt.
   *
   * @return The child scope on success; `std::nullopt` before a successful
   *         init() and after close() begins.
   */
  [[nodiscard]] std::optional<task_scope> make_scope();

  /**
   * @brief Submit an arbitrary sender to the worker pool.
   *
   * The sender is started on the scheduler's pool, its value/error/stopped
   * completions are consumed, and the operation is associated with the
   * scheduler's counting scope so close() can wait for it. No result is
   * reported to the caller.
   *
   * This overload offers no per-task cancellation. A sender that reads
   * get_stop_token() still observes the global stop request issued by close().
   * Use the tracked overload when a result, progress, or per-task cancellation
   * is required.
   *
   * @param sender Sender to execute. It need not complete with void; success
   * values are discarded.
   * @param options Reserved scheduling preferences.
   * @return Empty error code if the operation was spawned; closed or
   * submit_failed otherwise.
   * @throws std::system_error carrying scheduler_errc::not_initialized before a
   *         successful init().
   */
  template <stdexec::sender Sender>
  [[nodiscard]] std::error_code submit(Sender&& sender, schedule_options options = {}) {
    return detail::submit_on(*impl_->root(), std::forward<Sender>(sender), options);
  }

  /**
   * @brief Submit a sender and record its terminal outcome in a shared state.
   *
   * The sender is wrapped in track_spawnable(), so a value completion stores
   * R in @p state and reports success, an error completion stores E and reports
   * failure, and a stopped completion reports stopped. The operation is started
   * on the scheduler's pool and tracked by close() exactly like the
   * fire-and-forget overload.
   *
   * The state's stop token is installed in the operation environment, fused
   * with the scheduler-wide token requested by close(). A handle observing
   * @p state can therefore request cooperative cancellation of this task with
   * handle::cancel() without affecting other submissions. The sender must react
   * to the token (for example by awaiting get_stop_token()) and complete with
   * set_stopped() for stopped() to be observable; a task that returns a value
   * after a cancel request reports success.
   *
   * If this call returns an error, no operation was started and @p state is
   * never completed. Check the error code before waiting on the handle.
   *
   * @tparam Sender Sender with a completion shape accepted by
   *                track_spawnable(): exactly one value completion for a
   *                non-void R, and every error completion storable in E.
   * @tparam R Result type observed on success.
   * @tparam E Error type observed on failure.
   * @param sender Sender to execute.
   * @param state Shared task state created by create_handle_and_state(); must
   *              be non-null.
   * @param options Reserved scheduling preferences.
   * @return Empty error code if the operation was spawned; closed,
   * submit_failed, or invalid_argument (null @p state) otherwise.
   * @throws std::system_error carrying scheduler_errc::not_initialized before a
   *         successful init().
   */
  template <stdexec::sender Sender, typename R, typename E>
  [[nodiscard]] std::error_code
  submit(Sender&& sender, std::shared_ptr<handle_state<R, E>> state, schedule_options options = {}) {
    return detail::submit_tracked_on(*impl_->root(), std::forward<Sender>(sender), std::move(state), options);
  }

  /**
   * @brief Submit a sender and return a handle for its terminal outcome.
   *
   * Convenience wrapper around submit(sender, state, options): creates the
   * shared handle_state<R, E>, submits the sender, and returns the observing
   * handle or the submission error. The operation starts on the scheduler's
   * pool and is owned and joined by the scheduler exactly like the other submit
   * forms; per-task cancellation and global close() cancellation use the same
   * fused stop-token environment.
   *
   * R defaults to void, which discards every value completion. Pass R
   * explicitly to read a result (for example submit_tracked<int>(task)). E
   * defaults to std::exception_ptr and must be nothrow constructible from every
   * error completion of the sender.
   *
   * Progress reporting is not available through this overload because the state
   * is created internally. Use submit(sender, state, options) when the sender
   * must report progress.
   *
   * On failure no operation is started, the internal state is discarded, and
   * the expected contains closed or submit_failed (the last is also used for
   * allocation failure). Before a successful init() this function throws
   * `std::system_error` carrying scheduler_errc::not_initialized instead of
   * returning an error. The returned handle is non-owning; ignoring it neither
   * cancels nor joins the operation.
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
    return detail::submit_tracked_expected<R, E>(*impl_->root(), std::forward<Sender>(sender), options);
  }

  /**
   * @brief Submit a sender and shape its completion through a mapping policy.
   *
   * Identical to submit_tracked() except that the terminal sender is built
   * with track_mapped<Map>(): Map::from_value() converts every value completion
   * into std::expected<Map::value_type, Map::error_type>, where an engaged
   * expected reports success and an unengaged one reports failure, and
   * Map::from_error() converts every error completion into Map::error_type.
   *
   * This is the form to use when the operation's natural result carries a
   * domain error that must be observed through handle::error() rather than
   * nested inside handle::value(). A typical Map accepts the std::expected
   * returned by a coroutine:
   *
   * @code
   * struct load_map {
   *   using value_type = void;
   *   using error_type = load_error;
   *   static std::expected<void, load_error> from_value(load_result&& result) noexcept;
   *   static load_error from_error(std::exception_ptr error) noexcept;
   * };
   * auto handle = scheduler.submit_mapped<load_map>(load_task(uri));
   * @endcode
   *
   * The operation starts on the scheduler's pool, is owned and joined by the
   * scheduler, and supports the same per-task cancellation as submit_tracked():
   * the fused scheduler-wide/per-task stop token is installed in the operation
   * environment.
   *
   * On failure no operation is started, the internal state is discarded, and
   * the expected contains closed, submit_failed, or invalid_argument. Before a
   * successful init() this function throws `std::system_error` carrying
   * scheduler_errc::not_initialized. Map must define value_type, error_type, a noexcept
   * from_value() returning std::expected<value_type, error_type>, and a
   * noexcept from_error() returning error_type. Both must accept every
   * completion the sender advertises.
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
    return detail::submit_mapped_expected<Map>(*impl_->root(), std::forward<Sender>(sender), options);
  }

  /**
   * @brief Create a serial execution view over this scheduler's root scope.
   *
   * The returned strand runs submitted tasks one at a time in submission order
   * and is owned by the scheduler's root scope, so close() waits for queued
   * strand work. It holds a reference to the root scope state, so it may outlive
   * the scheduler object; submissions after close() return `closed`.
   *
   * @throws std::system_error carrying scheduler_errc::not_initialized before a
   *         successful init().
   * @return Strand bound to the scheduler's root scope.
   */
  [[nodiscard]] strand make_strand();

private:
  /** @brief Opaque lifecycle, pool, root scope, and registry state. */
  std::unique_ptr<detail::scheduler_impl> impl_;
};

/**
 * @brief Process-wide default scheduler.
 *
 * The returned object is initially uninitialized. Initialize it before use.
 * The reference remains valid for the lifetime of the process. Call close()
 * explicitly before program shutdown when tasks may still be running; the
 * static destructor otherwise waits for them during static destruction.
 */
[[nodiscard]] scheduler& default_scheduler();

} // namespace execution
} // namespace runtime
} // namespace cyberverse
