/**
 * @file timing.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Internal timing helpers
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <chrono>
#include <cmath>

#include "cyberverse/runtime/frame_schedule.hpp"

namespace cyberverse {
namespace runtime {
namespace detail {

using frame_clock_type = std::chrono::steady_clock;

inline double seconds_between(frame_clock_type::time_point begin, frame_clock_type::time_point end) noexcept {
  return std::chrono::duration<double>(end - begin).count();
}

inline double fallback_budget(const frame_schedule& schedule) noexcept {
  const double target = schedule.target_frame_time();
  if (target > 0.0) {
    return target;
  }
  const double logic = schedule.logic_step();
  return logic > 0.0 ? logic : 1.0 / 60.0;
}

inline double sanitize_delta(double delta) noexcept { return std::isfinite(delta) && delta > 0.0 ? delta : 0.0; }

} // namespace detail
} // namespace runtime
} // namespace cyberverse
