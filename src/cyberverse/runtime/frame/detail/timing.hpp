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

namespace cyberverse {
namespace runtime {
namespace frame {
namespace detail {

/** @brief Monotonic clock type used for internal frame timing measurements. */
using frame_clock_type = std::chrono::steady_clock;

/**
 * @brief Convert a monotonic time-point interval to floating-point seconds.
 *
 * @param begin Interval start.
 * @param end Interval end; may be earlier than @p begin, producing a negative
 * duration that callers should not publish as elapsed time.
 */
inline double seconds_between(frame_clock_type::time_point begin, frame_clock_type::time_point end) noexcept {
  return std::chrono::duration<double>(end - begin).count();
}

/**
 * @brief Clamp a caller-supplied delta to a finite, non-negative value.
 *
 * Negative, NaN, and infinite inputs become zero so they cannot poison an
 * accumulator or propagate into logic state.
 */
inline double sanitize_delta(double delta) noexcept { return std::isfinite(delta) && delta > 0.0 ? delta : 0.0; }

} // namespace detail
} // namespace frame
} // namespace runtime
} // namespace cyberverse
