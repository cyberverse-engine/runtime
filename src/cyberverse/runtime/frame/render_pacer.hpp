/**
 * @file render_pacer.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Render pacing policy
 * @version 0.2
 * @date 2026-11-16
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstdint>

#include "cyberverse/runtime/time_source.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {

/**
 * @brief Normalized configuration for render pacing.
 *
 * A target rate of zero means unlimited rendering. Invalid values are
 * normalized by the pacer: a negative/non-finite target becomes unlimited, the
 * minimum rate is clamped to the target, and a non-positive adjustment interval
 * falls back to 30 frames.
 */
struct render_pacer_config {
  /** Desired render rate in Hz; zero means unlimited. */
  double target_render_hz = 60.0;

  /** Lower bound for automatic render-rate adaptation. */
  double min_render_hz = 30.0;

  /** Enable automatic render-rate adaptation through observe(). */
  bool auto_render_hz = true;

  /** Number of observed frames between two adaptive adjustments. */
  int auto_adjust_interval = 30;
};

/**
 * @brief Portable input for adaptive render pacing.
 *
 * The runtime derives this from runtime::frame::stats; the frame layer intentionally does
 * not depend on the root runtime statistics type.
 */
struct render_pacing_sample {
  /** @brief Total frames observed; zero disables adaptation for this sample. */
  std::uint64_t total_frames = 0;

  /** @brief Whether the observed frames exceeded the frame budget. */
  bool over_budget = false;

  /** @brief Whether the observed frame interval is jittering. */
  bool jittering = false;

  /** @brief Smoothed logic time divided by the frame budget. */
  double logic_utilization = 0.0;

  /** @brief Smoothed record/submit/present time divided by the frame budget. */
  double record_submit_present_utilization = 0.0;

  /**
   * Smoothed record/submit work utilization for new frame loops.
   *
   * This is the work-only replacement for
   * record_submit_present_utilization. The legacy field remains for existing
   * callers; observe() takes the larger of the two compatibility inputs.
   */
  double record_submit_utilization = 0.0;

  /**
   * Work-only over-budget signal for frame loops that must not feed cadence
   * diagnostics into adaptation.
   *
   * New frame loops derive this from work utilization instead of frame_time.
   * observe() treats it as an over-budget signal alongside the legacy
   * @ref over_budget field.
   */
  bool work_over_budget = false;
};

/**
 * @brief Render pacing policy and sleep helper.
 *
 * The pacer owns the desired/active render rate and adaptive counters. It does
 * not own logic-step configuration or a fixed-step accumulator.
 */
class render_pacer {
public:
  /** @brief Construct with the default 60 Hz limited pacing configuration. */
  render_pacer() noexcept;

  /**
   * @brief Construct from a configuration and normalize invalid values.
   *
   * @param config Render pacing settings to copy.
   */
  explicit render_pacer(const render_pacer_config& config) noexcept;

  /**
   * @brief Construct from individual settings and normalize invalid values.
   *
   * @param target_render_hz Desired render rate in Hz; zero means unlimited.
   * @param min_render_hz Lower bound for automatic adaptation.
   * @param auto_render_hz Enable automatic rate adaptation.
   * @param auto_adjust_interval Frames between adaptive adjustments.
   */
  render_pacer(double target_render_hz, double min_render_hz, bool auto_render_hz, int auto_adjust_interval) noexcept;

  /** @brief Replace the whole configuration and normalize it. */
  void set_config(const render_pacer_config& config) noexcept;

  /** @brief Read-only access to the normalized configuration. */
  [[nodiscard]] const render_pacer_config& config() const noexcept;

  /** @brief Set the desired render rate; zero or negative means unlimited. */
  void target_render_hz(double hz) noexcept;

  /** @brief Set the lower bound used by automatic adaptation. */
  void min_render_hz(double hz) noexcept;

  /** @brief Enable or disable automatic adaptation. */
  void auto_render_hz(bool enabled) noexcept;

  /** @brief Set the number of frames between adaptive adjustments. */
  void auto_adjust_interval(int frames) noexcept;

  /** @brief Current render rate in Hz, including automatic adaptation. */
  [[nodiscard]] double target_render_hz() const noexcept;

  /** @brief Render rate configured by the caller, ignoring adaptation. */
  [[nodiscard]] double desired_render_hz() const noexcept;

  /** @brief Return whether rendering is unlimited. */
  [[nodiscard]] bool is_unlimited() const noexcept;

  /**
   * @brief Return whether the caller should wait before presenting.
   *
   * Always false when unlimited. When true, the caller should wait for
   * `target_frame_time() - elapsed_since_last_present` seconds.
   */
  [[nodiscard]] bool should_throttle(double elapsed_since_last_present) const noexcept;

  /** @brief One render frame interval in seconds; 0 when unlimited. */
  [[nodiscard]] double target_frame_time() const noexcept;

  /**
   * @brief Feed observed frame health into automatic rate adaptation.
   *
   * A no-op when adaptation is disabled, rendering is unlimited, or no frames
   * have been observed.
   */
  void observe(const render_pacing_sample& sample) noexcept;

  /**
   * @brief Sleep until the next paced frame.
   *
   * This helper is intended for the render pipeline. It is a no-op when
   * rendering is unlimited. The caller invokes it once per frame before
   * recording/presenting.
   */
  void sleep_until_next_frame(time_source& source);

private:
  /** @brief Normalized render-pacing settings. */
  render_pacer_config config_{};

  /** @brief Caller-requested render rate before adaptation. */
  double desired_render_hz_ = 60.0;

  /** @brief Currently active render rate after adaptation. */
  double target_render_hz_ = 60.0;

  /** @brief Frames observed since the last adaptive adjustment. */
  int frames_since_adjust_ = 0;

  /** @brief Next monotonic deadline used by sleep_until_next_frame(). */
  double next_deadline_ = 0.0;

  /** @brief Whether next_deadline_ has been initialized. */
  bool has_deadline_ = false;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
