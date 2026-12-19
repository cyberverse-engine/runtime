/**
 * @file logic_pacer.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Fixed-rate pacing for the outer logic frame loop
 * @version 0.1
 * @date 2026-12-18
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
 * @brief Configuration for fixed-rate outer logic frame pacing.
 *
 * `target_logic_hz` is the desired frequency at which the outer logic runner
 * invokes logic_runtime::run_frame(). It is not the fixed simulation step rate:
 * that is configured independently by each logic_module's fixed_step_scheduler
 * (fixed_step_config::target_logic_hz). A zero or negative target means
 * unlimited pacing.
 */
struct logic_pacer_config {
  /** @brief Desired outer logic frame rate in Hz; zero means unlimited. */
  double target_logic_hz = 60.0;
};

/**
 * @brief Fixed-rate pacing policy and sleep helper for a logic frame loop.
 *
 * logic_pacer controls only when the engine-layer logic runner starts the next
 * logic frame. It does not advance a time_domain, compute a frame delta, step
 * a fixed_step_scheduler, run callbacks, or choose a simulation step rate.
 * Callers pass the actual elapsed physical time to
 * logic_runtime::run_frame(); the pacer's target is used for wake-up deadlines
 * only.
 *
 * The pacer uses the physical time_source and has an independent deadline from
 * render_pacer. render_pacer owns render-specific adaptive pacing and must not
 * be reused for logic pacing. In serial execution, only one pacer should own
 * the loop's sleep schedule; in parallel execution, the logic runner may use
 * this pacer alongside the render runner's render_pacer.
 *
 * The class is not thread-safe. All calls for one pacer must be serialized by
 * its runner, normally on the logic thread.
 */
class logic_pacer {
public:
  /** @brief Construct with the default fixed-rate 60 Hz configuration. */
  logic_pacer() noexcept;

  /**
   * @brief Construct from a configuration and normalize invalid values.
   *
   * @param config Configuration to copy. Non-finite or negative target rates
   *        are normalized to zero (unlimited).
   */
  explicit logic_pacer(const logic_pacer_config& config) noexcept;

  /**
   * @brief Replace the configuration and reset the next-frame deadline.
   *
   * @param config New pacing configuration; invalid target rates become
   *        unlimited.
   */
  void set_config(const logic_pacer_config& config) noexcept;

  /** @brief Read-only access to normalized configuration. */
  [[nodiscard]] const logic_pacer_config& config() const noexcept { return config_; }

  /**
   * @brief Set the desired outer logic frame rate in Hz.
   *
   * A zero or negative/non-finite value selects unlimited pacing. Changing the
   * rate resets the next deadline.
   */
  void target_logic_hz(double hz) noexcept;

  /** @brief Configured outer logic frame rate in Hz; zero means unlimited. */
  [[nodiscard]] double target_logic_hz() const noexcept { return config_.target_logic_hz; }

  /** @brief Return whether this pacer has no frame-rate limit. */
  [[nodiscard]] bool is_unlimited() const noexcept { return config_.target_logic_hz <= 0.0; }

  /**
   * @brief Return whether the caller should wait before its next logic frame.
   *
   * Always false for unlimited pacing or a non-finite elapsed value. When true,
   * the caller should wait until `target_frame_time() - elapsed` has elapsed.
   */
  [[nodiscard]] bool should_throttle(double elapsed_since_last_frame) const noexcept;

  /** @brief One outer logic frame interval in seconds; zero when unlimited. */
  [[nodiscard]] double target_frame_time() const noexcept;

  /**
   * @brief Sleep until the next paced logic frame deadline.
   *
   * This is a no-op when unlimited. The first call establishes a fresh
   * deadline; later calls advance it by one frame interval. If the caller has
   * fallen far behind, the deadline resets to now instead of issuing a burst
   * of immediate wakeups. The pacer does not compute frame deltas; the caller
   * must measure actual time from its time_source.
   */
  void sleep_until_next_frame(time_source& source);

private:
  /** @brief Normalized outer logic-frame rate configuration. */
  logic_pacer_config config_{};

  /** @brief Next deadline used by sleep_until_next_frame(), in seconds. */
  double next_deadline_ = 0.0;

  /** @brief Whether next_deadline_ has been initialized for the current regime. */
  bool has_deadline_ = false;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
