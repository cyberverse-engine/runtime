/**
 * @file scheduler.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Explicit stdexec multithread task scheduler
 * @version 0.1
 * @date 2026-12-06
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstdint>
#include <memory>
#include <system_error>
#include <type_traits>
#include <utility>

#include <stdexec/execution.hpp>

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

/** @brief Logical errors reported by scheduler operations. */
enum class scheduler_errc : int {
  not_initialized = 1, ///< Scheduler has not been initialized
  already_initialized, ///< init() was already called successfully
  closed,              ///< Scheduler is closing or closed
  init_failed,         ///< Worker pool or internal scope creation failed
  submit_failed,       ///< A sender could not be spawned
  close_failed,        ///< Waiting for submitted tasks failed
};

/** @brief Error category for scheduler_errc. */
[[nodiscard]] const std::error_category& scheduler_error_category() noexcept;

/** @brief Create std::error_code from scheduler_errc. */
[[nodiscard]] std::error_code make_error_code(scheduler_errc error) noexcept;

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

namespace detail {
// Serial execution state; defined in execution/detail/strand_impl.hpp.
class strand_impl;
} // namespace detail

/**
 * @brief Explicit multithread task scheduler.
 *
 * scheduler owns a stdexec static_thread_pool and a counting scope. Senders
 * submitted through submit() are started on that pool and are tracked until
 * completion. close() stops accepting submissions, waits for every submitted
 * operation to finish, and then destroys the pool.
 *
 * Lifecycle:
 * - Constructed uninitialized.
 * - init() may be called once; a successful init is final.
 * - submit() and close() before init() return not_initialized; those failed
 *   calls do not consume the single initialization.
 * - close() is idempotent and may be called concurrently; every close caller
 *   waits until the first one has drained all submitted work.
 * - After close, submit() and init() return closed.
 *
 * submit() is fire-and-forget: value, error, and stopped completions are
 * consumed; no result or handle is returned. Use handle_state/scope_handle
 * inside the submitted work when observation or a result is required.
 *
 * The scheduler is not copyable or movable. A scheduler instance can be
 * constructed independently; default_scheduler() returns the process-wide
 * default instance. Concurrent init(), close(), and submit() calls are
 * serialized by the implementation; destruction must not race another call.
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
   * @brief Close the scheduler if necessary, waiting for submitted tasks.
   *
   * Ignores the result of close(); errors are intentionally not thrown from
   * the destructor.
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
   * @brief Stop accepting submissions and wait for all submitted tasks.
   *
   * The scheduler closes its counting scope, waits for every operation
   * submitted before close, and then destroys the worker pool. This does not
   * cancel tasks; a task that never finishes makes close block forever. Work
   * spawned directly on another context by a submitted task is outside this
   * scheduler's tracking and join.
   *
   * Concurrent callers wait for the same close result. Calling close after a
   * successful close returns the previous result.
   *
   * @return Empty error code on success.
   */
  [[nodiscard]] std::error_code close();

  /**
   * @brief Submit an arbitrary sender to the worker pool.
   *
   * The sender is started on the scheduler's pool, its value/error/stopped
   * completions are consumed, and the operation is associated with the
   * scheduler's counting scope so close() can wait for it.
   *
   * @param sender Sender to execute. It need not complete with void; success
   * values are discarded.
   * @param options Reserved scheduling preferences.
   * @return Empty error code if the operation was spawned; not_initialized,
   * closed, or submit_failed otherwise.
   */
  template <stdexec::sender Sender>
  [[nodiscard]] std::error_code submit(Sender&& sender, schedule_options options = {}) {
    return impl_->submit(std::forward<Sender>(sender), options);
  }

  /**
   * @brief Create a serial execution view over this scheduler's pool.
   *
   * The returned strand runs submitted tasks one at a time in submission order
   * and stops accepting submissions when close() begins. Creation does not
   * require a successful init(); strand submissions report the same lifecycle
   * errors as submit(). The scheduler must outlive the strand. Include
   * cyberverse/runtime/execution.hpp (or execution/strand.hpp) to use the
   * returned value.
   *
   * @return Strand bound to this scheduler.
   */
  [[nodiscard]] strand make_strand();

private:
  /**
   * @brief Spawn a sender that is built against the pool scheduler.
   *
   * Used by detail::strand_impl to compose work that must be scheduled back
   * onto this scheduler's pool. The builder runs while the lifecycle lock is
   * held, so close() either observes the new association or rejects the
   * submission.
   *
   * @param build Invocable with the pool scheduler; returns a sender that must
   *              not complete with set_error.
   * @return Empty error code if the operation was spawned.
   */
  template <class Build>
  [[nodiscard]] std::error_code submit_with(Build&& build) {
    return impl_->submit_with(std::forward<Build>(build));
  }

  /** @brief Opaque lifecycle, pool, and scope state. */
  std::unique_ptr<detail::scheduler_impl> impl_;

  friend class detail::strand_impl;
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

namespace std {
template <>
struct is_error_code_enum<cyberverse::runtime::execution::scheduler_errc> : true_type {};
} // namespace std
