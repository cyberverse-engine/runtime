/**
 * @file snapshot.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Logic-frame output snapshot
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstdint>

namespace cyberverse {
namespace runtime {
namespace frame {

/**
 * @brief Logic-owned metadata for one snapshot; frame-level data lives in frame_context.
 */
struct logic_meta {
  /** Monotonic count of logic iterations executed by this pipeline. */
  std::uint64_t logic_tick = 0;

  /**
   * Effective delta applied by the last fixed logic step, in seconds.
   *
   * When the pipeline has no fixed-step stages this is the frame's
   * time-domain delta instead.
   */
  double logic_delta = 0.0;

  /**
   * Interpolation fraction in `[0, 1)` between the previous and next fixed
   * logic step after the run.
   *
   * Fixed-step pipelines use this to interpolate rendering; pipelines without
   * fixed-step stages leave it at 1.0.
   */
  double alpha = 0.0;

  /** Accumulated time of the bound time domain at the end of the run, in seconds. */
  double clock_time = 0.0;

  /** True when catch-up steps were discarded because they exceeded the step limit. */
  bool dropped_backlog = false;
};

/**
 * @brief Timing captured by one logic pipeline run.
 */
struct logic_perf_stats {
  /** Wall-clock seconds spent in the logic run, including payload extraction. */
  double logic_time = 0.0;

  /** Number of fixed logic steps executed during the run. */
  int fixed_steps = 0;

  /**
   * Number of variable-step passes executed during the run.
   *
   * The current pipeline executes its variable-stage group at most once per
   * frame, so this is either 0 or 1.
   */
  int variable_steps = 0;
};

/**
 * @brief Immutable-by-convention payload produced for one logic frame.
 */
template <typename Payload>
struct snapshot {
  /** Type of the logic payload produced by this pipeline. */
  using payload_type = Payload;

  /** Logic-owned frame metadata. */
  logic_meta meta;

  /** Logic output consumed by downstream logic and record stages. */
  payload_type payload;

  /** Timing and step counts for this logic run. */
  logic_perf_stats perf_stats;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
