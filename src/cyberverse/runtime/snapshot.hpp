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
#include <utility>

namespace cyberverse {
namespace runtime {

/**
 * @brief Logic-owned metadata for one snapshot; frame-level data lives in frame_context.
 */
struct logic_meta {
  std::uint64_t logic_tick = 0;
  double logic_delta = 0.0;
  double alpha = 0.0;
  double clock_time = 0.0;
  bool dropped_backlog = false;
};

/**
 * @brief Timing captured by one logic pipeline run.
 */
struct logic_perf_stats {
  double logic_time = 0.0;
  int fixed_steps = 0;
  int variable_steps = 0;
};

/**
 * @brief Immutable-by-convention payload produced for one logic frame.
 */
template <typename Payload>
struct snapshot {
  using payload_type = Payload;

  logic_meta meta;
  payload_type payload;
  logic_perf_stats perf_stats;
};

} // namespace runtime
} // namespace cyberverse
