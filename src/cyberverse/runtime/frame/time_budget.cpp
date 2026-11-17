/**
 * @file time_budget.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Read-only frame time budget implementation
 * @version 0.2
 * @date 2026-11-17
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/frame/time_budget.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace cyberverse::runtime::frame {
namespace {

// Any negative duration is the internal unlimited sentinel. Public negative and
// non-finite inputs are normalized to this value.
constexpr double kUnlimitedDuration = -1.0;

bool is_unlimited_duration(double seconds) noexcept { return !std::isfinite(seconds) || seconds < 0.0; }

} // namespace

time_budget::time_budget() noexcept : duration_seconds_(kUnlimitedDuration) {}

time_budget time_budget::unlimited() noexcept { return time_budget{}; }

time_budget::time_budget(double seconds, time_source& source) noexcept
    : source_(&source)
    , start_seconds_(source.now())
    , duration_seconds_(is_unlimited_duration(seconds) ? kUnlimitedDuration : seconds) {}

bool time_budget::is_unlimited() const noexcept { return duration_seconds_ < 0.0; }

bool time_budget::has_remaining() const noexcept { return is_unlimited() || remaining_seconds() > 0.0; }

double time_budget::remaining_seconds() const noexcept {
  if (is_unlimited()) {
    return std::numeric_limits<double>::max();
  }

  // Clamp at zero: a non-monotonic test source must not produce a negative
  // remaining duration.
  return std::max(0.0, duration_seconds_ - elapsed_seconds());
}

double time_budget::used_seconds() const noexcept {
  if (is_unlimited()) {
    return 0.0;
  }
  return elapsed_seconds();
}

double time_budget::deadline_seconds() const noexcept {
  if (is_unlimited()) {
    return std::numeric_limits<double>::infinity();
  }
  return start_seconds_ + duration_seconds_;
}

double time_budget::current_seconds() const noexcept { return source_ != nullptr ? source_->now() : 0.0; }

double time_budget::elapsed_seconds() const noexcept {
  // A source regression is treated as no elapsed time; callers still get a
  // non-negative view of the budget.
  return std::max(0.0, current_seconds() - start_seconds_);
}

} // namespace cyberverse::runtime::frame
