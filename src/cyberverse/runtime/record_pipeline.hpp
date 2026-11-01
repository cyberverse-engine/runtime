/**
 * @file record_pipeline.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Record pipeline
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstdint>
#include <expected>
#include <memory>
#include <system_error>
#include <utility>

#include "cyberverse/runtime/diligent_recorder.hpp"
#include "cyberverse/runtime/frame_backend.hpp"
#include "cyberverse/runtime/frame_context.hpp"
#include "cyberverse/runtime/impl/record_pipeline_impl.hpp"
#include "cyberverse/runtime/recorded_pass.hpp"
#include "cyberverse/runtime/snapshot.hpp"

namespace cyberverse {
namespace runtime {

/**
 * @brief Turns one snapshot into one recorded command list.
 */
template <RecordStageBundle Stages,
          CommandRecorder Recorder = diligent_recorder,
          FrameBackend Backend = diligent_frame_backend>
  requires FrameBackendFor<Backend, typename Recorder::command_list>
class record_pipeline final {
public:
  using payload_type = typename Stages::payload_type;
  using recorder_type = Recorder;
  using backend_type = Backend;

  template <typename... Ts>
  explicit record_pipeline(Ts&&... args) : impl_(std::forward<Ts>(args)...) {}

  std::expected<std::unique_ptr<recorded_pass<Recorder>>, std::error_code>
  record(const snapshot<payload_type>& snap,
         const frame_context& context,
         typename Recorder::deferred_context& deferred_context,
         typename Backend::immediate_context_id_type immediate_context_id) {
    return impl_.record(snap, context, deferred_context, immediate_context_id);
  }

  Stages& stages() noexcept { return impl_.stages(); }
  const Stages& stages() const noexcept { return impl_.stages(); }

private:
  record_pipeline_impl<Stages, Recorder, Backend> impl_;
};

} // namespace runtime
} // namespace cyberverse
