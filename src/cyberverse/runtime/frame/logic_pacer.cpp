/**
 * @file logic_pacer.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Fixed-rate outer logic frame pacing and deadline sleep
 * @version 0.1
 * @date 2026-12-18
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/frame/logic_pacer.hpp"

#include <cmath>

namespace cyberverse {
namespace runtime {
namespace frame {
namespace {

/**
 * @brief Normalize a logic-frame rate; non-finite or negative values mean unlimited.
 */
void normalize_config(logic_pacer_config& config) noexcept {
  if (!std::isfinite(config.target_logic_hz) || config.target_logic_hz < 0.0) {
    config.target_logic_hz = 0.0;
  }
}

} // namespace

logic_pacer::logic_pacer() noexcept : logic_pacer(logic_pacer_config{}) {}

logic_pacer::logic_pacer(const logic_pacer_config& config) noexcept { set_config(config); }

void logic_pacer::set_config(const logic_pacer_config& config) noexcept {
  // A new rate is a new pacing regime; do not carry the previous deadline into
  // it.
  config_ = config;
  normalize_config(config_);
  next_deadline_ = 0.0;
  has_deadline_ = false;
}

void logic_pacer::target_logic_hz(double hz) noexcept {
  logic_pacer_config config = config_;
  config.target_logic_hz = hz;
  set_config(config);
}

bool logic_pacer::should_throttle(double elapsed_since_last_frame) const noexcept {
  if (is_unlimited() || !std::isfinite(elapsed_since_last_frame)) {
    return false;
  }
  return elapsed_since_last_frame < target_frame_time();
}

double logic_pacer::target_frame_time() const noexcept { return is_unlimited() ? 0.0 : 1.0 / config_.target_logic_hz; }

void logic_pacer::sleep_until_next_frame(time_source& source) {
  // Unlimited pacing does not keep a deadline. Switching back to a limited
  // rate must start from a fresh deadline.
  if (is_unlimited()) {
    has_deadline_ = false;
    return;
  }

  const double now = source.now();
  if (!has_deadline_) {
    has_deadline_ = true;
    next_deadline_ = now;
  }

  // Advance by exactly one target frame. A long stall is not replayed as a
  // burst of wakeups: once the deadline falls more than a frame behind, it is
  // moved to the current time.
  next_deadline_ += target_frame_time();
  if (next_deadline_ > now) {
    source.sleep_until(next_deadline_);
  }

  const double after = source.now();
  if (after - next_deadline_ > target_frame_time()) {
    next_deadline_ = after;
  }
}

} // namespace frame
} // namespace runtime
} // namespace cyberverse
