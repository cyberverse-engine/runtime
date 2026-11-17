/**
 * @file time_source.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Physical time source implementation
 * @version 0.2
 * @date 2026-11-16
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/time_source.hpp"

#include <thread>

namespace cyberverse::runtime {
namespace {

using steady_clock_type = std::chrono::steady_clock;

} // namespace

double steady_time_source::now() noexcept {
  // Expose seconds relative to construction so callers get a small, stable
  // monotonic value instead of an implementation-defined epoch.
  return std::chrono::duration<double>(steady_clock_type::now() - origin_).count();
}

void steady_time_source::sleep_until(double deadline) {
  // Deadlines in the past (or invalid values) must not sleep.
  if (!(deadline > now())) {
    return;
  }

  // Convert the relative deadline back to the steady-clock time point used by
  // std::this_thread::sleep_until.
  const auto target =
      origin_ + std::chrono::duration_cast<steady_clock_type::duration>(std::chrono::duration<double>(deadline));
  std::this_thread::sleep_until(target);
}

} // namespace cyberverse::runtime
