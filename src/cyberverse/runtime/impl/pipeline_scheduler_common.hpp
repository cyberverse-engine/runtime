/**
 * @file pipeline_scheduler_common.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Shared pipeline scheduler types and concepts
 * @version 0.3
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <concepts>
#include <cstdint>
#include <expected>
#include <memory>
#include <system_error>
#include <type_traits>
#include <utility>

#include "cyberverse/runtime/clock_tree.hpp"
#include "cyberverse/runtime/diligent_recorder.hpp"
#include "cyberverse/runtime/frame_backend.hpp"
#include "cyberverse/runtime/frame_budget.hpp"
#include "cyberverse/runtime/frame_clock.hpp"
#include "cyberverse/runtime/frame_context.hpp"
#include "cyberverse/runtime/frame_schedule.hpp"
#include "cyberverse/runtime/frame_stats.hpp"
#include "cyberverse/runtime/impl/traits.hpp"
#include "cyberverse/runtime/record_pipeline.hpp"
#include "cyberverse/runtime/recorded_pass.hpp"
#include "cyberverse/runtime/submit_runner.hpp"

namespace cyberverse {
namespace runtime {

/**
 * @brief Frame scheduling policies.
 *
 * Only serial is implemented. Each policy has its own pipeline_scheduler_impl
 * specialization in a separate header; unsupported policies fail at instantiation.
 */
enum class pipeline_schedule_policy {
  serial,
  concurrent_logic,
  concurrent_submit,
  concurrent_all,
};

/** @brief Whether a pipeline schedule policy is implemented. */
constexpr bool is_pipeline_schedule_policy_supported(pipeline_schedule_policy policy) noexcept {
  return policy == pipeline_schedule_policy::serial;
}

/**
 * @brief Compile-time submit-runner requirements.
 */
template <typename Runner, typename Recorder>
concept SubmitRunner = requires(Runner& runner, std::unique_ptr<recorded_pass<Recorder>> pass) {
  { runner.submit(std::move(pass)) } -> std::same_as<std::expected<void, std::error_code>>;
  { runner.present() } -> std::same_as<std::expected<void, std::error_code>>;
  { runner.release_pending() } noexcept;
};

/**
 * @brief Compile-time pipeline bundle required by pipeline_scheduler.
 *
 * A bundle owns the pipeline state but not the scheduling policy. The mode is
 * supplied separately as the pipeline_scheduler template parameter.
 */
template <typename T>
concept PipelineBundle = requires(T& bundle, std::uint64_t frame_index, double dt) {
  typename T::recorder_type;
  typename T::logic_pipeline_types;
  typename T::record_pipeline_types;
  typename T::submit_runner_type;
  typename T::frame_backend_type;

  requires CommandRecorder<typename T::recorder_type>;
  requires FrameBackendFor<typename T::frame_backend_type, typename T::recorder_type::command_list>;
  requires SubmitRunner<typename T::submit_runner_type, typename T::recorder_type>;

  { bundle.logic_pipelines() } -> std::same_as<typename T::logic_pipeline_types&>;
  { bundle.record_pipelines() } -> std::same_as<typename T::record_pipeline_types&>;
  { bundle.deferred_context() } -> std::same_as<typename T::recorder_type::deferred_context&>;
  { bundle.immediate_context_id() } -> std::same_as<typename T::frame_backend_type::immediate_context_id_type>;
  { bundle.submit_runner() } -> std::same_as<typename T::submit_runner_type&>;
  { bundle.make_frame_context(frame_index, dt, std::declval<const frame_budget&>()) } -> std::same_as<frame_context>;

  { bundle.clocks() } -> std::same_as<clock_tree&>;
  { bundle.schedule() } -> std::same_as<frame_schedule&>;
  { bundle.pacing_clock() } -> std::same_as<frame_clock&>;
  { bundle.on_frame_prelude(dt, std::declval<const frame_budget&>()) } -> std::same_as<void>;

  { bundle.poll() } -> std::same_as<void>;
  { bundle.should_quit() } -> std::convertible_to<bool>;
  { bundle.consume_frame_delta() } -> std::convertible_to<double>;
};

namespace detail {

/** @brief Dependent false used by unsupported scheduler specializations. */
template <typename>
inline constexpr bool always_false_v = false;

} // namespace detail

/**
 * @brief Common derived types shared by every scheduler implementation.
 */
template <PipelineBundle Bundle>
struct pipeline_scheduler_types {
  using bundle_type = Bundle;
  using recorder_type = typename Bundle::recorder_type;
  using frame_backend_type = typename Bundle::frame_backend_type;
  using logic_pipeline_types = typename Bundle::logic_pipeline_types;
  using record_pipeline_types = typename Bundle::record_pipeline_types;
  using submit_runner_type = typename Bundle::submit_runner_type;
  using logic_payload_types = typename detail::payload_types_from_pipelines<logic_pipeline_types>::type;
  using record_payload_types = typename detail::payload_types_from_pipelines<record_pipeline_types>::type;
  using recorded_pass_type = recorded_pass<recorder_type>;

  static_assert(detail::unique_payloads<logic_payload_types>::value, "logic payload types must be unique");
  static_assert(detail::record_tuple_uses_recorder<record_pipeline_types, recorder_type>::value,
                "every record pipeline must use the scheduler recorder type");
  static_assert(detail::record_tuple_uses_backend<record_pipeline_types, frame_backend_type>::value,
                "every record pipeline must use the scheduler frame backend type");
  static_assert(detail::record_payloads_subset<record_payload_types, logic_payload_types>::value,
                "every record payload must be produced by a logic pipeline");
  static_assert(std::is_default_constructible_v<frame_context>);
};

/**
 * @brief Scheduler implementation selected by pipeline_schedule_policy.
 *
 * The primary template is intentionally undefined. Each implemented policy
 * provides a partial specialization in its own header; unsupported policies have
 * a specialization that fails with a clear static_assert when instantiated.
 */
template <pipeline_schedule_policy SchedulePolicy, PipelineBundle Bundle>
class pipeline_scheduler_impl;

} // namespace runtime
} // namespace cyberverse
