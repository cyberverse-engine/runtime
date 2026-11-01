/**
 * @file pipeline_scheduler.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Compile-time pipeline scheduler
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstdint>
#include <expected>
#include <system_error>
#include <utility>

#include "cyberverse/runtime/frame_budget.hpp"
#include "cyberverse/runtime/frame_stats.hpp"
#include "cyberverse/runtime/impl/pipeline_scheduler_common.hpp"
#include "cyberverse/runtime/impl/pipeline_scheduler_concurrent_all_impl.hpp"
#include "cyberverse/runtime/impl/pipeline_scheduler_concurrent_logic_impl.hpp"
#include "cyberverse/runtime/impl/pipeline_scheduler_concurrent_submit_impl.hpp"
#include "cyberverse/runtime/impl/pipeline_scheduler_serial_impl.hpp"

namespace cyberverse {
namespace runtime {

/**
 * @brief Total frame scheduler entry point.
 *
 * Only pipeline_schedule_policy::serial is implemented. Instantiating any other mode is a
 * compile-time error.
 */
template <pipeline_schedule_policy SchedulePolicy, PipelineBundle Bundle>
class pipeline_scheduler {
public:
  /**
   * @brief Construct the scheduler and its pipeline bundle.
   *
   * All arguments are forwarded to the PipelineBundle constructor; the bundle
   * must be constructible from the supplied arguments.
   *
   * @tparam Ts PipelineBundle constructor argument types.
   * @param args Arguments forwarded to PipelineBundle.
   */
  template <typename... Ts>
  explicit pipeline_scheduler(Ts&&... args) : impl_(std::forward<Ts>(args)...) {}

  /** @brief Scheduling policy selected at compile time. */
  static constexpr pipeline_schedule_policy policy = SchedulePolicy;

  /**
   * @brief Run until quit is requested or the schedule reports an error.
   *
   * Pacing is owned by this method: it calls Bundle::consume_frame_delta, waits through
   * Bundle::pacing_clock().sleep_until(), creates a frame budget, and delegates
   * each frame to step_frame. A record or submit error stops the loop and is
   * available through last_error().
   */
  void run() { impl_.run(); }

  /**
   * @brief Execute exactly one frame with an unlimited budget.
   *
   * This is the deterministic primitive for tests and custom loops. It does not
   * read Bundle::consume_frame_delta, sleep, or throttle.
   *
   * @param frame_delta Real seconds since the previous frame.
   * @return True to continue, false when quit was observed, or an error from
   * recording/submission.
   */
  std::expected<bool, std::error_code> step_frame(double frame_delta) { return impl_.step_frame(frame_delta); }

  /**
   * @brief Execute exactly one frame with a caller-supplied budget.
   *
   * The same budget is passed to Bundle::on_frame_prelude. It is advisory and does
   * not cause logic steps or present to be skipped.
   *
   * @param frame_delta Real seconds since the previous frame.
   * @param budget Frame budget for this call.
   * @return True to continue, false when quit was observed, or an error from
   * recording/submission.
   */
  std::expected<bool, std::error_code> step_frame(double frame_delta, frame_budget budget) {
    return impl_.step_frame(frame_delta, budget);
  }

  /**
   * @brief Request that the loop stop after the current frame.
   *
   * Safe to call from another thread.
   */
  void request_quit() noexcept { impl_.request_quit(); }

  /**
   * @brief Return whether quit was requested or Bundle reports quit.
   *
   * @return True when run() should stop.
   */
  bool should_quit() const noexcept { return impl_.should_quit(); }

  /**
   * @brief Access the pipeline bundle.
   *
   * @return Mutable reference to Bundle.
   */
  Bundle& bundle() noexcept { return impl_.bundle(); }

  /**
   * @brief Access the pipeline bundle.
   *
   * @return Const reference to Bundle.
   */
  const Bundle& bundle() const noexcept { return impl_.bundle(); }

  /**
   * @brief Return the scheduler's aggregate frame statistics.
   *
   * @return Const reference to the owned frame_stats collector.
   */
  const frame_stats& stats() const noexcept { return impl_.stats(); }

  /**
   * @brief Return the number of successfully completed frames.
   *
   * The index starts at zero and increments only after submit, present, and
   * statistics all complete.
   *
   * @return Completed frame count / next frame index.
   */
  std::uint64_t frame_index() const noexcept { return impl_.frame_index(); }

  /**
   * @brief Return the last recording or submission error.
   *
   * An empty error_code means no error was recorded. The value is set when
   * step_frame returns an error and remains until the scheduler is destroyed.
   *
   * @return Last error, or an empty error_code.
   */
  std::error_code last_error() const noexcept { return impl_.last_error(); }

private:
  pipeline_scheduler_impl<SchedulePolicy, Bundle> impl_;
};

} // namespace runtime
} // namespace cyberverse
