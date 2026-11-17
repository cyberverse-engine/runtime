/**
 * @file fixed_step_scheduler.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Fixed-step scheduler implementation
 * @version 0.2
 * @date 2026-11-16
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/frame/fixed_step_scheduler.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace cyberverse::runtime::frame {
namespace {

constexpr double kStepEpsilon = 1e-9;
constexpr double kDefaultLogicHz = 60.0;
constexpr double kDefaultMaxFrameTime = 0.25;
constexpr int kDefaultMaxLogicSteps = 5;

bool is_positive_finite(double value) noexcept { return std::isfinite(value) && value > 0.0; }

// Normalize all fields together so every mutation entry point shares the same
// fallback behavior.
void normalize_config(fixed_step_config& config) noexcept {
  if (!is_positive_finite(config.target_logic_hz)) {
    config.target_logic_hz = kDefaultLogicHz;
  }
  if (!is_positive_finite(config.max_frame_time)) {
    config.max_frame_time = kDefaultMaxFrameTime;
  }
  if (config.max_logic_steps_per_frame <= 0) {
    config.max_logic_steps_per_frame = kDefaultMaxLogicSteps;
  }
}

} // namespace

fixed_step_scheduler::fixed_step_scheduler() noexcept : fixed_step_scheduler(fixed_step_config{}) {}

fixed_step_scheduler::fixed_step_scheduler(const fixed_step_config& config) noexcept : config_(config) {
  normalize_config(config_);
}

fixed_step_result fixed_step_scheduler::step(double delta) noexcept {
  fixed_step_result result;

  // Sanitize and clamp the frame delta before adding it to the accumulator. The
  // clamp prevents a long stall from turning into an unbounded catch-up burst.
  double sanitized = delta;
  if (!std::isfinite(sanitized) || sanitized < 0.0) {
    sanitized = 0.0;
  }
  if (sanitized > config_.max_frame_time) {
    sanitized = config_.max_frame_time;
    result.dropped_backlog = true;
  }

  accumulator_ += sanitized;

  // A normalized config always yields a positive step, but keep this guard for
  // defensive robustness at the public noexcept boundary.
  const double step = logic_step();
  if (!is_positive_finite(step)) {
    accumulator_ = 0.0;
    return result;
  }

  const double pending = accumulator_;
  const double raw_steps = std::floor(pending / step + kStepEpsilon);

  int steps = 0;
  if (raw_steps > static_cast<double>(std::numeric_limits<int>::max())) {
    steps = std::numeric_limits<int>::max();
  } else {
    steps = static_cast<int>(raw_steps);
  }

  if (steps > config_.max_logic_steps_per_frame) {
    steps = config_.max_logic_steps_per_frame;
    result.dropped_backlog = true;

    // Discard whole steps that cannot be executed, but keep the fractional
    // phase so rendering still interpolates between logic states.
    accumulator_ = std::fmod(pending, step);
    if (accumulator_ >= step - kStepEpsilon) {
      accumulator_ = 0.0;
    }
  } else {
    accumulator_ = pending - static_cast<double>(steps) * step;
  }

  if (accumulator_ < 0.0) {
    accumulator_ = 0.0;
  }

  result.logic_steps = steps;
  result.alpha = std::clamp(accumulator_ / step, 0.0, 1.0);
  return result;
}

void fixed_step_scheduler::reset() noexcept { accumulator_ = 0.0; }

const fixed_step_config& fixed_step_scheduler::config() const noexcept { return config_; }

void fixed_step_scheduler::set_config(const fixed_step_config& config) noexcept {
  config_ = config;
  normalize_config(config_);
}

void fixed_step_scheduler::target_logic_hz(double hz) noexcept {
  config_.target_logic_hz = hz;
  normalize_config(config_);
}

void fixed_step_scheduler::max_frame_time(double seconds) noexcept {
  config_.max_frame_time = seconds;
  normalize_config(config_);
}

void fixed_step_scheduler::max_logic_steps_per_frame(int steps) noexcept {
  config_.max_logic_steps_per_frame = steps;
  normalize_config(config_);
}

double fixed_step_scheduler::logic_step() const noexcept { return 1.0 / config_.target_logic_hz; }

double fixed_step_scheduler::accumulator() const noexcept { return accumulator_; }

} // namespace cyberverse::runtime::frame
