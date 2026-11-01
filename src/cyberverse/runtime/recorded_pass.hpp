/**
 * @file recorded_pass.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Recorded command list
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstddef>
#include <cstdint>

#include "cyberverse/runtime/diligent_recorder.hpp"
#include "cyberverse/runtime/fence.hpp"
#include "cyberverse/runtime/record_context.hpp"

namespace cyberverse {
namespace runtime {

/**
 * @brief Timing and size captured while recording one pass.
 */
struct record_perf_stats {
  double record_time = 0.0;
  std::size_t stage_count = 0;
};

/**
 * @brief One recorded command list (a pass) ready for submission.
 *
 * The recorder policy owns the command-list type. The default Diligent
 * recorder stores a RefCntAutoPtr<ICommandList>. The resources member retains
 * pass-scoped GPU ownership until the pass is released after its fence.
 */
template <CommandRecorder Recorder = diligent_recorder>
struct recorded_pass {
  std::shared_ptr<detail::pass_resources> resources;
  typename Recorder::command_list commands;
  std::uint64_t frame_index = 0;
  record_perf_stats perf_stats;
  fence_token completion;

  ~recorded_pass() { detail::fence_token_access::cancel_if_unsubmitted(completion); }

  recorded_pass() = default;
  recorded_pass(const recorded_pass&) = delete;
  recorded_pass& operator=(const recorded_pass&) = delete;
  recorded_pass(recorded_pass&&) = default;
  recorded_pass& operator=(recorded_pass&&) = default;
};

} // namespace runtime
} // namespace cyberverse
