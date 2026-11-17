/**
 * @file time_budget.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Read-only frame time budget
 * @version 0.2
 * @date 2026-11-17
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include "cyberverse/runtime/time_source.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {

/**
 * @brief Read-only view of the time remaining in one frame.
 *
 * A finite time budget records a start time and a duration. It does not reserve
 * time, split time between tasks, or cancel work; every query samples the bound
 * time source. Multiple concurrent tasks may therefore share one budget and
 * all observe the same absolute deadline.
 *
 * Use has_remaining() or remaining_seconds() for cooperative checks, and
 * deadline_seconds() when a task needs an absolute deadline. Cancellation is a
 * separate concern and should use the concurrency framework's cancellation
 * mechanism rather than this type.
 *
 * The time source is non-owning and must outlive the budget. A source used from
 * multiple tasks must provide thread-safe now() calls.
 */
class time_budget {
public:
  /**
   * @brief Create an unlimited budget with no time source.
   *
   * Unlimited budgets always report remaining time and a positive-infinity
   * deadline. used_seconds() returns zero.
   */
  [[nodiscard]] static time_budget unlimited() noexcept;

  /**
   * @brief Start a finite budget at the source's current time.
   *
   * @param seconds Available duration in seconds. A negative or non-finite
   * value creates an unlimited budget; zero creates an already-exhausted one.
   * @param source Monotonic time source used for all later queries. It must
   * outlive this budget.
   */
  explicit time_budget(double seconds, time_source& source) noexcept;

  /** @brief Whether this budget has no time limit. */
  [[nodiscard]] bool is_unlimited() const noexcept;

  /**
   * @brief Whether any time remains at the instant of the call.
   *
   * Unlimited budgets always return true. This is a cooperative check and does
   * not reserve time for the caller.
   */
  [[nodiscard]] bool has_remaining() const noexcept;

  /**
   * @brief Remaining seconds at the instant of the call.
   *
   * Unlimited budgets return `std::numeric_limits<double>::max()`. Finite
   * budgets never return a negative value.
   */
  [[nodiscard]] double remaining_seconds() const noexcept;

  /** @brief Seconds elapsed since construction; zero for unlimited budgets. */
  [[nodiscard]] double used_seconds() const noexcept;

  /**
   * @brief Absolute deadline on the bound time source.
   *
   * Finite budgets return `start_seconds + duration`; unlimited budgets return
   * positive infinity.
   */
  [[nodiscard]] double deadline_seconds() const noexcept;

private:
  /** @brief Create the unlimited state used by unlimited(). */
  time_budget() noexcept;

  /** @brief Sample the bound source, or zero when no source is bound. */
  [[nodiscard]] double current_seconds() const noexcept;

  /** @brief Seconds elapsed since construction, clamped at zero. */
  [[nodiscard]] double elapsed_seconds() const noexcept;

  /** @brief Non-owning time source; null for an unlimited budget. */
  time_source* source_ = nullptr;

  /** @brief Time source value captured at construction. */
  double start_seconds_ = 0.0;

  /** @brief Total duration in seconds; negative means unlimited. */
  double duration_seconds_ = -1.0;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
