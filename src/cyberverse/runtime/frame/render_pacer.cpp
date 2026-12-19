/**
 * @file render_pacer.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Render pacing implementation
 * @version 0.2
 * @date 2026-11-16
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/frame/render_pacer.hpp"

#include <algorithm>
#include <cmath>

#include "cyberverse/runtime/time_source.hpp"

namespace cyberverse::runtime::frame {
namespace {

constexpr int kDefaultAdjustInterval = 30;
constexpr double kRecoveryUtilization = 0.70;
constexpr double kShrinkFactor = 0.9;
constexpr double kGrowFactor = 1.1;

bool is_positive_finite(double value) noexcept { return std::isfinite(value) && value > 0.0; }

// Normalize render pacing fields together; unlimited mode intentionally forces
// the minimum rate to zero so automatic adaptation is disabled.
void normalize_config(render_pacer_config& config) noexcept {
  if (!std::isfinite(config.target_render_hz) || config.target_render_hz < 0.0) {
    config.target_render_hz = 0.0;
  }

  if (config.target_render_hz > 0.0) {
    if (!is_positive_finite(config.min_render_hz)) {
      config.min_render_hz = config.target_render_hz;
    } else {
      config.min_render_hz = std::clamp(config.min_render_hz, 0.0, config.target_render_hz);
    }
  } else {
    config.min_render_hz = 0.0;
  }

  if (config.auto_adjust_interval <= 0) {
    config.auto_adjust_interval = kDefaultAdjustInterval;
  }
}

} // namespace

render_pacer::render_pacer() noexcept : render_pacer(render_pacer_config{}) {}

render_pacer::render_pacer(const render_pacer_config& config) noexcept { set_config(config); }

void render_pacer::set_config(const render_pacer_config& config) noexcept {
  // Replacing the whole configuration restarts adaptation and the pacing
  // deadline; the caller is choosing a new pacing regime.
  config_ = config;
  normalize_config(config_);
  desired_render_hz_ = config_.target_render_hz;
  target_render_hz_ = desired_render_hz_;
  frames_since_adjust_ = 0;
  next_deadline_ = 0.0;
  has_deadline_ = false;
}

const render_pacer_config& render_pacer::config() const noexcept { return config_; }

void render_pacer::target_render_hz(double hz) noexcept {
  config_.target_render_hz = hz;
  normalize_config(config_);
  desired_render_hz_ = config_.target_render_hz;
  target_render_hz_ = desired_render_hz_;
  frames_since_adjust_ = 0;
  next_deadline_ = 0.0;
  has_deadline_ = false;
}

void render_pacer::min_render_hz(double hz) noexcept {
  config_.min_render_hz = hz;
  normalize_config(config_);
}

void render_pacer::auto_render_hz(bool enabled) noexcept { config_.auto_render_hz = enabled; }

void render_pacer::auto_adjust_interval(int frames) noexcept {
  config_.auto_adjust_interval = frames;
  normalize_config(config_);
}

double render_pacer::target_render_hz() const noexcept { return target_render_hz_; }

double render_pacer::desired_render_hz() const noexcept { return desired_render_hz_; }

bool render_pacer::is_unlimited() const noexcept { return target_render_hz_ <= 0.0; }

bool render_pacer::should_throttle(double elapsed_since_last_present) const noexcept {
  if (is_unlimited() || !std::isfinite(elapsed_since_last_present)) {
    return false;
  }
  return elapsed_since_last_present < target_frame_time();
}

double render_pacer::target_frame_time() const noexcept { return is_unlimited() ? 0.0 : 1.0 / target_render_hz_; }

void render_pacer::observe(const render_pacing_sample& sample) noexcept {
  // Adaptation is deliberately coarse: only sample at the configured interval,
  // then shrink on sustained over-budget frames or recover with headroom.
  if (!config_.auto_render_hz || desired_render_hz_ <= 0.0 || target_render_hz_ <= 0.0) {
    return;
  }
  if (config_.min_render_hz >= desired_render_hz_ || sample.total_frames == 0) {
    return;
  }

  ++frames_since_adjust_;
  if (frames_since_adjust_ < config_.auto_adjust_interval) {
    return;
  }
  frames_since_adjust_ = 0;

  const double utilization = std::max(
      { sample.logic_utilization, sample.record_submit_present_utilization, sample.record_submit_utilization });

  if (sample.over_budget || sample.work_over_budget) {
    target_render_hz_ = std::max(config_.min_render_hz, target_render_hz_ * kShrinkFactor);
  } else if (!sample.jittering && utilization < kRecoveryUtilization) {
    target_render_hz_ = std::min(desired_render_hz_, target_render_hz_ * kGrowFactor);
  }
}

void render_pacer::sleep_until_next_frame(time_source& source) {
  // Unlimited pacing does not maintain a deadline; clear any stale one so a
  // later switch back to limited mode starts fresh.
  if (is_unlimited()) {
    has_deadline_ = false;
    return;
  }

  const double now = source.now();
  if (!has_deadline_) {
    has_deadline_ = true;
    next_deadline_ = now;
  }

  // Advance by exactly one target frame. If the process fell far behind the
  // deadline, reset it to now rather than issuing a burst of back-to-back waits.
  next_deadline_ += target_frame_time();
  if (next_deadline_ > now) {
    source.sleep_until(next_deadline_);
  }

  const double after = source.now();
  if (after - next_deadline_ > target_frame_time()) {
    next_deadline_ = after;
  }
}

} // namespace cyberverse::runtime::frame
