/**
 * @file scheduler_impl.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Internal lifecycle and submission implementation for scheduler
 * @version 0.1
 * @date 2026-12-06
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <system_error>
#include <utility>

#include <exec/static_thread_pool.hpp>
#include <stdexec/execution.hpp>

namespace cyberverse {
namespace runtime {
namespace execution {
namespace detail {

/**
 * @brief Adapt an arbitrary sender into a spawnable terminal sender.
 *
 * Values are discarded, errors are consumed, and stopped completions become
 * successful values. The resulting sender has only a set_value_t() completion,
 * which is what stdexec::spawn requires because it has no receiver to deliver
 * values or errors to.
 */
template <stdexec::sender Sender>
[[nodiscard]] auto make_spawnable(Sender&& sender) {
  return stdexec::upon_stopped(stdexec::upon_error(stdexec::then(std::forward<Sender>(sender),
                                                                 [](auto&&...) noexcept {
                                                                 }),
                                                   [](auto&&) noexcept {
                                                   }),
                               []() noexcept {
                               });
}

/**
 * @brief Lifecycle, worker pool, and completion tracking for scheduler.
 *
 * The scheduler public header includes this file after defining
 * schedule_options, scheduler_errc, and make_error_code(). This header is an
 * implementation detail and is not intended to be included directly.
 */
class scheduler_impl {
public:
  scheduler_impl() = default;
  scheduler_impl(const scheduler_impl&) = delete;
  scheduler_impl& operator=(const scheduler_impl&) = delete;
  scheduler_impl(scheduler_impl&&) = delete;
  scheduler_impl& operator=(scheduler_impl&&) = delete;
  ~scheduler_impl() = default;

  /** @brief Initialize the pool and counting scope. */
  std::error_code init(scheduler_init_options options);

  /** @brief Drain submitted work and destroy the pool. */
  std::error_code close();

  /**
   * @brief Build a sender against the pool and spawn it into the scope.
   *
   * The builder receives the pool scheduler so callers can compose work that
   * must be scheduled back onto the same pool (strand uses it for its
   * serialization hop). The builder runs while the lifecycle lock is held, so
   * close() either observes the new association and waits for it, or changes
   * the state first and makes this submission fail.
   *
   * @param build Invocable with the pool scheduler; returns a sender that must
   *              not complete with set_error.
   * @return Empty error code if the operation was spawned; not_initialized,
   *         closed, or submit_failed otherwise.
   */
  template <class Build>
  std::error_code submit_with(Build&& build) {
    std::unique_lock lock(mutex_);
    if (state_ == state::uninitialized) {
      return make_error_code(scheduler_errc::not_initialized);
    }
    if (state_ != state::initialized) {
      return make_error_code(scheduler_errc::closed);
    }

    // Keep the mutex until spawn has associated the operation with the scope.
    // close() therefore either observes the association and waits for it, or
    // changes the state first and makes this submission fail.
    exec::static_thread_pool& pool = *pool_;

    try {
      auto work = make_spawnable(stdexec::starts_on(pool.get_scheduler(), build(pool.get_scheduler())));
      auto env = stdexec::env{ stdexec::prop{ stdexec::get_start_scheduler, pool.get_scheduler() },
                               stdexec::prop{ stdexec::get_allocator, std::allocator<std::byte>{} } };
      stdexec::spawn(std::move(work), scope_->get_token(), std::move(env));
    } catch (...) {
      return make_error_code(scheduler_errc::submit_failed);
    }
    return {};
  }

  /** @brief Start an arbitrary sender on the pool. */
  template <stdexec::sender Sender>
  std::error_code submit(Sender&& sender, schedule_options options) {
    (void)options;
    return submit_with([&sender](auto) {
      return std::forward<Sender>(sender);
    });
  }

private:
  /** @brief Scheduler lifecycle. */
  enum class state {
    uninitialized,
    initialized,
    closing,
    closed,
  };

  /** @brief Serializes init, close, and submission association. */
  std::mutex mutex_;

  /** @brief Wakes concurrent close callers. */
  std::condition_variable close_condition_;

  /** @brief Current lifecycle state. */
  state state_ = state::uninitialized;

  /** @brief Error returned by the first close call. */
  std::error_code close_error_;

  /** @brief Worker pool; non-null only while initialized or closing. */
  std::unique_ptr<exec::static_thread_pool> pool_;

  /** @brief Tracks every spawned operation for close(). */
  std::unique_ptr<stdexec::simple_counting_scope> scope_;
};

} // namespace detail
} // namespace execution
} // namespace runtime
} // namespace cyberverse
