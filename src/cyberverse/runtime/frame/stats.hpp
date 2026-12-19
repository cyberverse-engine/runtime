/**
 * @file stats.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Smoothed frame statistics and budget/jitter detection
 * @version 0.1
 * @date 2026-10-22
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "cyberverse/runtime/frame/stage_timing.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {

/**
 * @brief One measured frame.
 *
 * All times are in seconds. Invalid (negative or non-finite) values are
 * treated as zero by @ref stats::record_frame.
 */
struct sample {
  /** Wall-clock interval between two frame starts, including any throttle wait. */
  double frame_time = 0.0;

  /** Time spent executing logic updates in this frame. */
  double logic_time = 0.0;

  /** Time spent recording, submitting, and presenting in this frame. */
  double record_submit_present_time = 0.0;

  /** Number of fixed logic steps executed in this frame. */
  int fixed_logic_steps = 0;

  /** Time spent executing frame preludes in this frame. */
  double prelude_time = 0.0;

  /** Fence-pool expansions caused by no free fence in this frame. */
  std::uint32_t fence_pool_expansions = 0;

  /**
   * Record/submit work time in this frame, excluding present blocking waits.
   *
   * New frame loops populate this field. The legacy
   * @ref record_submit_present_time field remains for old pipeline executors
   * that still include presentation in one aggregate.
   */
  double record_submit_time = 0.0;
};

/**
 * @brief Exponentially smoothed frame timing and health flags.
 *
 * Every recorded sample updates independent EMAs for frame interval, prelude
 * time, logic time, record/submit work time, and the legacy
 * record+submit+present aggregate. The first sample initializes the EMAs
 * directly; it does not raise the jitter or over-budget flags because startup
 * work is not a representative steady-state frame.
 *
 * Budget semantics: @ref budget is the frame interval the runtime is trying
 * to hit (usually `1 / target_render_hz`). A frame is "over budget" when its
 * interval exceeds the budget by more than @ref over_budget_ratio for
 * @ref over_budget_streak_threshold consecutive frames. Jitter is detected by
 * comparing the raw frame interval with the previous smoothed interval.
 */
class stats {
public:
  /** Consecutive frames above @ref over_budget_ratio that raise @ref is_over_budget. */
  static constexpr int over_budget_streak_threshold = 3;

  /** Consecutive frames deviating from the smoothed interval that raise @ref is_jittering. */
  static constexpr int jitter_streak_threshold = 4;

  /** Relative deviation above which a frame counts as jitter. */
  static constexpr double jitter_ratio = 0.2;

  /** Multiplier above which a frame interval counts as over budget. */
  static constexpr double over_budget_ratio = 1.1;

  /** Maximum number of samples retained by the rolling window. */
  static constexpr std::size_t max_window_size = 256;

  /** Default rolling-window capacity (about two seconds at 60 Hz). */
  static constexpr std::size_t default_window_size = 120;

  /**
   * @brief Construct an empty statistics collector.
   *
   * @param ema_alpha Smoothing factor in `(0, 1]`; invalid values fall back to 0.1.
   * @param budget Frame budget in seconds; invalid values fall back to 1/60 s.
   * @param window_size Rolling-window capacity, clamped to
   * `[1, max_window_size]`.
   */
  explicit stats(double ema_alpha = 0.1,
                 double budget = 1.0 / 60.0,
                 std::size_t window_size = default_window_size) noexcept;

  /**
   * @brief Record one frame and refresh the smoothed values and flags.
   *
   * The first call only initializes the EMAs. Subsequent calls update the
   * EMA with `alpha * sample + (1 - alpha) * previous` and evaluate the
   * jitter/over-budget counters.
   */
  void record_frame(const sample& sample) noexcept;

  /**
   * @brief Clear all samples and flags while keeping alpha and budget.
   */
  void reset() noexcept;

  /** @brief Smoothed wall-clock frame interval in seconds (0 before the first sample). */
  double smoothed_frame_time() const noexcept;

  /** @brief Smoothed prelude time in seconds (0 before the first sample). */
  double smoothed_prelude_time() const noexcept;

  /** @brief Smoothed logic time in seconds (0 before the first sample). */
  double smoothed_logic_time() const noexcept;

  /** @brief Smoothed record+submit+present time in seconds (0 before the first sample). */
  double smoothed_record_submit_present_time() const noexcept;

  /** @brief Smoothed record/submit work time in seconds, excluding present waits. */
  double smoothed_record_submit_time() const noexcept;

  /**
   * @brief Instantaneous frames per second derived from the smoothed interval.
   *
   * Returns 0 before the first sample or when the smoothed interval is zero.
   */
  double average_fps() const noexcept;

  /** @brief Smoothed prelude time divided by the frame budget. */
  double prelude_utilization() const noexcept;

  /** @brief Smoothed logic time divided by the frame budget. */
  double logic_utilization() const noexcept;

  /** @brief Smoothed record+submit+present time divided by the frame budget. */
  double record_submit_present_utilization() const noexcept;

  /** @brief Smoothed record/submit work time divided by the frame budget. */
  double record_submit_utilization() const noexcept;

  /**
   * @brief Return whether the last @ref jitter_streak_threshold frames jittered.
   */
  bool is_jittering() const noexcept;

  /**
   * @brief Return whether the last @ref over_budget_streak_threshold frames were over budget.
   */
  bool is_over_budget() const noexcept;

  /** @brief Number of recorded samples since construction or @ref reset. */
  std::uint64_t total_frames() const noexcept;

  /** @brief Fence-pool growths in the most recently recorded frame. */
  std::uint32_t last_fence_pool_expansions() const noexcept;

  /** @brief Sum of fence-pool growths since construction or @ref reset. */
  std::uint64_t total_fence_pool_expansions() const noexcept;

  /**
   * @brief Change the frame budget used by utilization and over-budget checks.
   *
   * Changing the budget resets the over-budget streak; the EMAs are kept.
   * Invalid (non-positive/non-finite) values are ignored.
   */
  void set_budget(double seconds) noexcept;

  /** @brief Frame budget currently used by this collector, in seconds. */
  double budget() const noexcept;

  /** @brief Smallest frame interval in the rolling window (0 when empty). */
  double min_frame_time() const noexcept;

  /** @brief Largest frame interval in the rolling window (0 when empty). */
  double max_frame_time() const noexcept;

  /**
   * @brief Percentile of the rolling window frame intervals.
   *
   * @param p Fraction in `[0, 1]`; values outside the range are clamped.
   * @return Linearly interpolated percentile, or 0 when the window is empty.
   * The query uses stack storage and performs no heap allocation.
   */
  double percentile(double p) const noexcept;

  /** @brief Budget minus the smoothed frame interval in seconds. */
  double budget_margin() const noexcept;

  /** @brief Rolling-window capacity in samples. */
  std::size_t window_size() const noexcept;

  /** @brief Number of samples currently in the rolling window. */
  std::size_t window_sample_count() const noexcept;

  /**
   * @brief Register one logic pipeline's per-stage timing group.
   *
   * The group is owned by the pipeline and must outlive this stats collector.
   * Registration is one-time; per-frame updates write through the pointer.
   */
  void add_logic_stage_group(stage_timing_group& group);

  /** @brief Register one record pipeline's per-stage timing group. */
  void add_record_stage_group(stage_timing_group& group);

  /** @brief Registered logic stage groups in pipeline order. */
  [[nodiscard]] std::span<stage_timing_group* const> logic_stage_groups() const noexcept;

  /** @brief Registered record stage groups in pipeline order. */
  [[nodiscard]] std::span<stage_timing_group* const> record_stage_groups() const noexcept;

private:
  /** @brief Append one frame interval to the fixed rolling window. */
  void record_window_sample(double frame_time) noexcept;

  /** @brief EMA smoothing factor in `(0, 1]`. */
  double ema_alpha_;

  /** @brief Frame budget used for utilization and over-budget checks. */
  double budget_;

  /** @brief Smoothed frame interval in seconds. */
  double smoothed_frame_time_ = 0.0;

  /** @brief Smoothed prelude time in seconds. */
  double smoothed_prelude_time_ = 0.0;

  /** @brief Smoothed logic time in seconds. */
  double smoothed_logic_time_ = 0.0;

  /** @brief Smoothed record+submit+present time in seconds. */
  double smoothed_record_submit_present_time_ = 0.0;

  /** @brief Smoothed record/submit work time in seconds. */
  double smoothed_record_submit_time_ = 0.0;

  /** @brief Number of frames recorded since construction or reset. */
  std::uint64_t total_frames_ = 0;

  /** @brief Fence-pool expansions in the most recent sample. */
  std::uint32_t last_fence_pool_expansions_ = 0;

  /** @brief Cumulative fence-pool expansions since construction or reset. */
  std::uint64_t total_fence_pool_expansions_ = 0;

  /** @brief Consecutive jitter samples. */
  int jitter_streak_ = 0;

  /** @brief Consecutive over-budget samples. */
  int over_budget_streak_ = 0;

  /** @brief Whether the EMAs have been initialized by the first sample. */
  bool has_sample_ = false;

  /** @brief Rolling-window capacity in samples. */
  std::size_t window_capacity_ = default_window_size;

  /** @brief Number of valid samples currently in window_. */
  std::size_t window_count_ = 0;

  /** @brief Next slot to overwrite in window_. */
  std::size_t window_next_ = 0;

  /** @brief Ring buffer of recent frame intervals. */
  std::array<double, max_window_size> window_{};

  /** @brief Non-owning logic timing groups; lifetime is owned by pipelines. */
  std::vector<stage_timing_group*> logic_stage_groups_;

  /** @brief Non-owning record timing groups; lifetime is owned by pipelines. */
  std::vector<stage_timing_group*> record_stage_groups_;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
