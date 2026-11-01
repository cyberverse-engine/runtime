/**
 * @file record_pipeline_impl.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Record pipeline implementation
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>

#include "cyberverse/runtime/diligent_recorder.hpp"
#include "cyberverse/runtime/frame_backend.hpp"
#include "cyberverse/runtime/frame_context.hpp"
#include "cyberverse/runtime/impl/timing.hpp"
#include "cyberverse/runtime/record_context.hpp"
#include "cyberverse/runtime/record_stage.hpp"
#include "cyberverse/runtime/recorded_pass.hpp"
#include "cyberverse/runtime/snapshot.hpp"

namespace cyberverse {
namespace runtime {

template <RecordStageBundle Stages, CommandRecorder Recorder, FrameBackend Backend>
  requires FrameBackendFor<Backend, typename Recorder::command_list>
class record_pipeline_impl {
public:
  using payload_type = typename Stages::payload_type;

  template <typename... Ts>
  explicit record_pipeline_impl(Ts&&... args) : stages_(std::forward<Ts>(args)...) {}

  std::expected<std::unique_ptr<recorded_pass<Recorder>>, std::error_code>
  record(const snapshot<payload_type>& snap,
         const frame_context& context,
         typename Recorder::deferred_context& deferred_context,
         typename Backend::immediate_context_id_type immediate_context_id) {
    const detail::frame_clock_type::time_point start = detail::frame_clock_type::now();
    fence_token completion;
    auto resources = std::make_shared<detail::pass_resources>();
    record_context ctx{ context, completion, *resources };
    Recorder::begin_record(deferred_context, immediate_context_id);

    try {
      stages_.for_each_stages([&](auto& stage) {
        stage.record(snap, ctx, deferred_context);
      });
    } catch (...) {
      (void)Recorder::finish_record(deferred_context);
      detail::fence_token_access::cancel(completion);
      throw;
    }

    std::optional<typename Recorder::command_list> commands = Recorder::finish_record(deferred_context);
    if (!commands.has_value()) {
      detail::fence_token_access::cancel(completion);
      return std::unexpected(std::make_error_code(std::errc::io_error));
    }

    auto pass = std::make_unique<recorded_pass<Recorder>>();
    pass->resources = std::move(resources);
    pass->commands = std::move(*commands);
    pass->frame_index = context.frame_index;
    pass->perf_stats.record_time = detail::seconds_between(start, detail::frame_clock_type::now());
    pass->perf_stats.stage_count = stages_.stage_size();
    pass->completion = completion;
    return pass;
  }

  Stages& stages() noexcept { return stages_; }
  const Stages& stages() const noexcept { return stages_; }

private:
  Stages stages_;
};

} // namespace runtime
} // namespace cyberverse
