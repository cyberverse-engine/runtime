/**
 * @file strand.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Serial execution view over a task scope
 * @version 0.4
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <memory>
#include <system_error>
#include <utility>

#include <stdexec/execution.hpp>

// scheduler.hpp defines schedule_options and error.hpp defines the execution
// error symbols; both are needed below.
#include "cyberverse/runtime/execution/error.hpp"
#include "cyberverse/runtime/execution/scheduler.hpp"

#include "cyberverse/runtime/execution/detail/scope_state.hpp"
#include "cyberverse/runtime/execution/detail/strand_impl.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {

/**
 * @brief Serial execution view over one task scope.
 *
 * A strand accepts arbitrary senders and runs them one at a time in submission
 * order: a submission starts only after the previous submission has completed,
 * regardless of whether the previous one completed with a value, an error, or a
 * stop.
 *
 * Every accepted submission is spawned into the owning scope state before
 * submit() returns. For a strand created by scheduler::make_strand() that scope
 * is the scheduler's root scope; for one created by task_scope::make_strand() it
 * is that child scope. The owning scope's close()/join() therefore waits for
 * queued strand work exactly like it waits for submit() work; there is no
 * strand-level join.
 *
 * The strand holds a shared reference to the scope state, so it may outlive both
 * the scheduler and the task_scope that created it. Once that scope is closed,
 * submissions return `closed`; they never touch the released pool. Destroying
 * the strand neither cancels nor waits for submitted tasks.
 *
 * A strand is created only by scheduler::make_strand() or
 * task_scope::make_strand(); construction is private. A strand obtained from a
 * moved-from task_scope rejects submissions with `invalid_argument`.
 *
 * The strand does not guarantee thread affinity; consecutive tasks may run on
 * different workers. A task running on a strand must not block waiting for later
 * work on the same strand (for example with sync_wait) or close the owning
 * scheduler, because that work can only start after the blocking task finishes.
 *
 * Destruction must not race a concurrent submit().
 */
class strand final {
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
   * The sender is started on the owning scope's pool after every previously
   * accepted submission has completed, and its value/error/stopped completions
   * are consumed. A failed submission does not advance the chain.
   *
   * @param sender Sender to execute after the previously accepted submissions.
   * @param options Reserved scheduling preferences.
   * @return Empty error code if the operation was spawned; `closed`,
   *         `submit_failed`, or `invalid_argument` otherwise.
   */
  template <stdexec::sender Sender>
  [[nodiscard]] std::error_code submit(Sender&& sender, schedule_options options = {}) {
    if (!impl_) {
      return make_error_code(scheduler_errc::invalid_argument);
    }
    return impl_->submit(std::forward<Sender>(sender), options);
  }

private:
  friend class scheduler;
  friend class task_scope;

  /**
   * @brief Bind to @p state; only the owning scheduler or task_scope creates a
   *        strand.
   *
   * @param state Scope state kept alive for the strand's lifetime; may be null
   *              for a moved-from task_scope, in which case submissions fail.
   */
  explicit strand(std::shared_ptr<detail::scope_state> state) noexcept;

  /** @brief Keeps the owning scope state alive while the strand exists. */
  std::shared_ptr<detail::scope_state> keep_alive_;

  /** @brief Serial chain state bound to the scope. */
  std::unique_ptr<detail::strand_impl> impl_;
};

inline strand::strand(std::shared_ptr<detail::scope_state> state) noexcept : keep_alive_(std::move(state)) {
  if (keep_alive_) {
    impl_ = std::make_unique<detail::strand_impl>(*keep_alive_);
  }
}

} // namespace execution
} // namespace runtime
} // namespace cyberverse
