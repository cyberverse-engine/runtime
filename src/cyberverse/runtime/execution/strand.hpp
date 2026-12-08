/**
 * @file strand.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Serial execution view over a scheduler's thread pool
 * @version 0.1
 * @date 2026-12-08
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <memory>
#include <system_error>
#include <utility>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/scheduler.hpp"

// strand_impl is a detail header that expects scheduler, schedule_options, and
// make_error_code() to be visible.
#include "cyberverse/runtime/execution/detail/strand_impl.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {

/**
 * @brief Serial execution view over one scheduler.
 *
 * A strand accepts arbitrary senders and runs them one at a time in submission
 * order: a submission starts only after the previous submission has completed,
 * regardless of whether the previous one completed with a value, an error, or
 * a stop.
 *
 * Every accepted submission is spawned into the scheduler's counting scope
 * before submit() returns. scheduler::close() therefore waits for queued
 * strand work exactly like it waits for scheduler::submit() work; there is no
 * strand-level join. The submission chain is reference counted by its own
 * gates, so destroying the strand does not cancel or wait for submitted tasks.
 *
 * A strand is created only by scheduler::make_strand(); construction is
 * private, and the scheduler must outlive it.
 *
 * submit() is fire-and-forget: value, error, and stopped completions are
 * consumed and no result or handle is returned. Use handle_state/scope_handle
 * inside the submitted work when observation or a result is required.
 *
 * The strand does not guarantee thread affinity; consecutive tasks may run on
 * different workers. A task running on a strand must not block waiting for
 * later work on the same strand (for example with sync_wait) or call
 * scheduler::close(), because that work can only start after the blocking task
 * finishes.
 *
 * Destruction must not race a concurrent submit(); like the scheduler, the
 * strand is not safe to destroy while another thread is using it.
 */
class strand {
public:
  /** @brief Destroy the handle; submitted tasks keep running. */
  ~strand() = default;

  strand(const strand&) = delete;
  strand& operator=(const strand&) = delete;
  strand(strand&&) = delete;
  strand& operator=(strand&&) = delete;

  /**
   * @brief Append an arbitrary sender to the strand's serial chain.
   *
   * The sender is started on the owning scheduler's pool after every previously
   * accepted submission has completed, and its value/error/stopped completions
   * are consumed. A failed submission does not advance the chain.
   *
   * @param sender Sender to execute after the previously accepted submissions.
   * @param options Reserved scheduling preferences.
   * @return Empty error code if the operation was spawned; not_initialized,
   *         closed, or submit_failed otherwise.
   */
  template <stdexec::sender Sender>
  [[nodiscard]] std::error_code submit(Sender&& sender, schedule_options options = {}) {
    return impl_->submit(std::forward<Sender>(sender), options);
  }

private:
  friend class scheduler;

  /** @brief Construct a strand bound to target; only the scheduler creates. */
  explicit strand(scheduler& target);

  /** @brief Serial chain state. */
  std::unique_ptr<detail::strand_impl> impl_;
};

inline strand::strand(scheduler& target) : impl_(std::make_unique<detail::strand_impl>(target)) {}

inline strand scheduler::make_strand() { return strand{ *this }; }

} // namespace execution
} // namespace runtime
} // namespace cyberverse
