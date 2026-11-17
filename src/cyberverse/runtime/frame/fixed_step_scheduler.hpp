/**
 * @file fixed_step_scheduler.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Fixed-step accumulator for one logic pipeline
 * @version 0.2
 * @date 2026-11-16
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

namespace cyberverse {
namespace runtime {
namespace frame {

/**
 * @brief Normalized configuration for fixed-step logic advancement.
 *
 * Invalid values are normalized by the scheduler: non-positive/non-finite
 * target rates fall back to 60 Hz, non-positive/non-finite frame limits fall
 * back to 0.25 s, and non-positive step limits fall back to 5.
 */
struct fixed_step_config {
  /** Fixed logic frequency in Hz. */
  double target_logic_hz = 60.0;

  /** Upper bound for one frame delta in seconds. */
  double max_frame_time = 0.25;

  /** Maximum number of fixed logic steps executed in one frame. */
  int max_logic_steps_per_frame = 5;
};

/**
 * @brief Result of advancing a fixed-step scheduler by one frame delta.
 */
struct fixed_step_result {
  /** Number of fixed logic steps the caller should execute now. */
  int logic_steps = 0;

  /** Fraction in `[0, 1)` between the previous and the next logic step. */
  double alpha = 0.0;

  /** True when accumulated time was discarded to prevent a death spiral. */
  bool dropped_backlog = false;
};

/**
 * @brief Independent fixed-step accumulator for one logic pipeline.
 *
 * The scheduler owns only an accumulator and a normalized configuration. It
 * has no clock and no thread affinity: the logic pipeline supplies the
 * effective time-domain delta on every step. It intentionally contains no render
 * pacing or presentation logic.
 */
class fixed_step_scheduler {
public:
  /** @brief Construct with the default 60 Hz fixed-step configuration. */
  fixed_step_scheduler() noexcept;

  /**
   * @brief Construct from a configuration and normalize invalid values.
   *
   * @param config Fixed-step settings to copy.
   */
  explicit fixed_step_scheduler(const fixed_step_config& config) noexcept;

  /**
   * @brief Construct from individual settings and normalize invalid values.
   *
   * @param target_logic_hz Fixed logic frequency in Hz.
   * @param max_frame_time Maximum delta consumed per frame, in seconds.
   * @param max_logic_steps_per_frame Maximum catch-up steps per frame.
   */
  fixed_step_scheduler(double target_logic_hz, double max_frame_time, int max_logic_steps_per_frame) noexcept;

  /**
   * @brief Advance this scheduler's accumulator.
   *
   * The delta is sanitized (negative/non-finite becomes zero), clamped to
   * `max_frame_time`, and converted to zero or more fixed logic steps. Excess
   * whole steps are discarded and `dropped_backlog` is set when more steps are
   * pending than `max_logic_steps_per_frame`.
   */
  fixed_step_result step(double delta) noexcept;

  /** @brief Clear this scheduler's accumulator. */
  void reset() noexcept;

  /** @brief Read-only access to the normalized configuration. */
  [[nodiscard]] const fixed_step_config& config() const noexcept;

  /** @brief Replace the whole configuration and normalize it. */
  void set_config(const fixed_step_config& config) noexcept;

  /** @brief Replace the fixed logic frequency. Invalid values fall back to 60 Hz. */
  void target_logic_hz(double hz) noexcept;

  /** @brief Replace the per-frame delta clamp. Invalid values fall back to 0.25 s. */
  void max_frame_time(double seconds) noexcept;

  /** @brief Replace the maximum catch-up steps. Values below 1 fall back to 5. */
  void max_logic_steps_per_frame(int steps) noexcept;

  /** @brief Duration of one fixed logic step, in seconds. */
  [[nodiscard]] double logic_step() const noexcept;

  /** @brief Unconsumed time currently held by this scheduler, in seconds. */
  [[nodiscard]] double accumulator() const noexcept;

private:
  /** @brief Normalized fixed-step settings. */
  fixed_step_config config_{};

  /** @brief Unconsumed fractional frame time in seconds. */
  double accumulator_ = 0.0;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
