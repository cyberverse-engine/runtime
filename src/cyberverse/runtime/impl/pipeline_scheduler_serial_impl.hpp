/**
 * @file pipeline_scheduler_serial_impl.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Serial pipeline scheduler implementation
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <algorithm>
#include <atomic>
#include <concepts>
#include <cstdint>
#include <expected>
#include <memory>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "cyberverse/runtime/clock_tree.hpp"
#include "cyberverse/runtime/diligent_recorder.hpp"
#include "cyberverse/runtime/frame_budget.hpp"
#include "cyberverse/runtime/frame_clock.hpp"
#include "cyberverse/runtime/frame_context.hpp"
#include "cyberverse/runtime/frame_schedule.hpp"
#include "cyberverse/runtime/frame_stats.hpp"
#include "cyberverse/runtime/impl/pipeline_scheduler_common.hpp"
#include "cyberverse/runtime/impl/timing.hpp"
#include "cyberverse/runtime/impl/traits.hpp"
#include "cyberverse/runtime/logic_pipeline.hpp"
#include "cyberverse/runtime/record_pipeline.hpp"
#include "cyberverse/runtime/recorded_pass.hpp"
#include "cyberverse/runtime/snapshot.hpp"
#include "cyberverse/runtime/submit_runner.hpp"
#include "cyberverse/runtime/this_thread.hpp"

namespace cyberverse {
namespace runtime {

template <PipelineBundle Bundle>
class pipeline_scheduler_impl<pipeline_schedule_policy::serial, Bundle> {
public:
  using types = pipeline_scheduler_types<Bundle>;
  using recorder_type = typename types::recorder_type;
  using logic_pipeline_types = typename types::logic_pipeline_types;
  using record_pipeline_types = typename types::record_pipeline_types;
  using submit_runner_type = typename types::submit_runner_type;
  using logic_payload_types = typename types::logic_payload_types;
  using record_payload_types = typename types::record_payload_types;
  using recorded_pass_type = typename types::recorded_pass_type;

  /**
   * @brief Construct the implementation and its pipeline bundle.
   *
   * @tparam Ts PipelineBundle constructor argument types.
   * @param args Arguments forwarded to PipelineBundle.
   */
  template <typename... Ts>
  explicit pipeline_scheduler_impl(Ts&&... args)
      : bundle_(std::forward<Ts>(args)...), stats_(0.1, detail::fallback_budget(bundle_.schedule())) {}

  /**
   * @brief Run the serial frame loop with pacing until quit or error.
   */
  void run() {
    double next_deadline = 0.0;
    bool has_deadline = false;

    while (!should_quit()) {
      const double frame_delta = bundle_.consume_frame_delta();
      frame_budget budget = frame_budget::unlimited();

      if (!bundle_.schedule().is_unlimited()) {
        const double target = bundle_.schedule().target_frame_time();
        const double now = bundle_.pacing_clock().now();
        if (!has_deadline) {
          next_deadline = now;
          has_deadline = true;
        }
        next_deadline += target;

        if (next_deadline > now) {
          bundle_.pacing_clock().sleep_until(next_deadline);
        }

        const double after = bundle_.pacing_clock().now();
        if (after - next_deadline > target) {
          next_deadline = after;
        }

        const double remaining = std::clamp(next_deadline + target - after, 0.0, target);
        budget = frame_budget(remaining, bundle_.pacing_clock());
      }

      std::expected<bool, std::error_code> result = step_frame(frame_delta, budget);
      if (!result.has_value()) {
        last_error_ = result.error();
        break;
      }
      if (!*result) {
        break;
      }
    }
  }

  /**
   * @brief Execute one frame with an unlimited budget.
   *
   * @param frame_delta Real seconds since the previous frame.
   * @return True to continue, false on quit, or a recording/submission error.
   */
  std::expected<bool, std::error_code> step_frame(double frame_delta) {
    return step_frame(frame_delta, frame_budget::unlimited());
  }

  /**
   * @brief Execute one serial frame.
   *
   * Runs poll, clock update, prelude, logic, frame context, record, submit, and
   * stats in order. The budget is forwarded to Bundle::on_frame_prelude.
   *
   * @param frame_delta Real seconds since the previous frame.
   * @param budget Frame budget for the prelude.
   * @return True to continue, false on quit, or a recording/submission error.
   */
  std::expected<bool, std::error_code> step_frame(double frame_delta, frame_budget budget) {
    if (should_quit() || stepping_) {
      return false;
    }

    struct stepping_guard {
      explicit stepping_guard(bool& p_stepping) : stepping(p_stepping) { stepping = true; }
      ~stepping_guard() { stepping = false; }
      bool& stepping;
    } guard(stepping_);

    set_this_as_render_thread();
    bundle_.submit_runner().release_pending();
    bundle_.poll();
    if (should_quit()) {
      return false;
    }

    const double sanitized_frame_delta = detail::sanitize_delta(frame_delta);
    bundle_.clocks().update(sanitized_frame_delta);

    const detail::frame_clock_type::time_point prelude_start = detail::frame_clock_type::now();
    bundle_.on_frame_prelude(sanitized_frame_delta, budget);
    const double prelude_time = detail::seconds_between(prelude_start, detail::frame_clock_type::now());
    if (should_quit()) {
      return false;
    }

    const detail::frame_clock_type::time_point logic_start = detail::frame_clock_type::now();
    std::apply(
        [&](auto&... pipelines) {
          (pipelines.prepare(), ...);
        },
        bundle_.logic_pipelines());
    if (should_quit()) {
      return false;
    }
    auto snapshots = std::apply(
        [&](auto&... pipelines) {
          return std::tuple{ pipelines.run()... };
        },
        bundle_.logic_pipelines());
    const double logic_time = detail::seconds_between(logic_start, detail::frame_clock_type::now());
    if (should_quit()) {
      return false;
    }

    const frame_context context = bundle_.make_frame_context(frame_index_, sanitized_frame_delta, budget);

    const detail::frame_clock_type::time_point record_start = detail::frame_clock_type::now();
    auto passes = record_passes(snapshots, context);
    if (!passes.has_value()) {
      last_error_ = passes.error();
      return std::unexpected(passes.error());
    }
    const double record_time = detail::seconds_between(record_start, detail::frame_clock_type::now());
    if (should_quit()) {
      return false;
    }

    const detail::frame_clock_type::time_point submit_start = detail::frame_clock_type::now();
    auto submitted = submit_passes(*passes);
    if (!submitted.has_value()) {
      last_error_ = submitted.error();
      return std::unexpected(submitted.error());
    }
    const double submit_time = detail::seconds_between(submit_start, detail::frame_clock_type::now());

    // Diligent deferred contexts retain dynamic/upload heap allocations until
    // FinishFrame(). Command lists are already executed by present() here, so
    // this is the correct point to release those per-frame heaps.
    if constexpr (requires { bundle_.deferred_context().FinishFrame(); }) {
      bundle_.deferred_context().FinishFrame();
    }

    int fixed_steps = 0;
    std::apply(
        [&](const auto&... frame) {
          ((fixed_steps += frame.perf_stats.fixed_steps), ...);
        },
        snapshots);

    std::uint32_t fence_pool_expansions = 0;
    if constexpr (requires { bundle_.submit_runner().fence_pool_expansions(); }) {
      fence_pool_expansions = bundle_.submit_runner().fence_pool_expansions();
    }
    const frame_sample sample{
      .frame_time = sanitized_frame_delta,
      .logic_time = logic_time,
      .record_submit_present_time = record_time + submit_time,
      .fixed_logic_steps = fixed_steps,
      .prelude_time = prelude_time,
      .fence_pool_expansions = fence_pool_expansions,
    };
    stats_.record_frame(sample);
    bundle_.schedule().observe(stats_);
    stats_.set_budget(detail::fallback_budget(bundle_.schedule()));
    ++frame_index_;
    return true;
  }

  /**
   * @brief Request loop termination from any thread.
   */
  void request_quit() noexcept { quit_.store(true, std::memory_order_release); }

  /**
   * @brief Return whether the scheduler or pipeline bundle requested quit.
   *
   * @return True when the frame loop should stop.
   */
  bool should_quit() const noexcept { return quit_.load(std::memory_order_acquire) || bundle_.should_quit(); }

  /**
   * @brief Access the pipeline bundle.
   *
   * @return Mutable reference to the pipeline bundle.
   */
  Bundle& bundle() noexcept { return bundle_; }

  /**
   * @brief Access the pipeline bundle.
   *
   * @return Const reference to the pipeline bundle.
   */
  const Bundle& bundle() const noexcept { return bundle_; }

  /**
   * @brief Return aggregate frame statistics.
   *
   * @return Const reference to the owned collector.
   */
  const frame_stats& stats() const noexcept { return stats_; }

  /**
   * @brief Return the next frame index / completed frame count.
   *
   * @return Completed frame count.
   */
  std::uint64_t frame_index() const noexcept { return frame_index_; }

  /**
   * @brief Return the last recording or submission error.
   *
   * @return Last error, or an empty error_code.
   */
  std::error_code last_error() const noexcept { return last_error_; }

private:
  /**
   * @brief Record every record pipeline from its matching snapshot.
   *
   * @param snapshots Snapshots produced by the logic pipelines this frame.
   * @param context Frame context shared by all record pipelines.
   * @return Recorded passes, or the first recording error.
   */
  template <typename Snapshots>
  std::expected<std::vector<std::unique_ptr<recorded_pass_type>>, std::error_code>
  record_passes(const Snapshots& snapshots, const frame_context& context) {
    std::vector<std::unique_ptr<recorded_pass_type>> passes;
    std::error_code error;

    std::apply(
        [&](auto&... pipelines) {
          auto record_one = [&](auto& pipeline) {
            if (error) {
              return;
            }
            using payload_type = typename std::remove_reference_t<decltype(pipeline)>::payload_type;
            auto pass = pipeline.record(std::get<snapshot<payload_type>>(snapshots),
                                        context,
                                        bundle_.deferred_context(),
                                        bundle_.immediate_context_id());
            if (!pass.has_value()) {
              error = pass.error();
              return;
            }
            passes.push_back(std::move(*pass));
          };
          (record_one(pipelines), ...);
        },
        bundle_.record_pipelines());

    if (error) {
      return std::unexpected(error);
    }
    return passes;
  }

  std::expected<void, std::error_code> submit_passes(std::vector<std::unique_ptr<recorded_pass_type>>& passes) {
    for (std::unique_ptr<recorded_pass_type>& pass : passes) {
      auto result = bundle_.submit_runner().submit(std::move(pass));
      if (!result.has_value()) {
        return result;
      }
    }
    return bundle_.submit_runner().present();
  }

  Bundle bundle_;
  frame_stats stats_;
  std::uint64_t frame_index_ = 0;
  bool stepping_ = false;
  std::atomic<bool> quit_{ false };
  std::error_code last_error_;
};

} // namespace runtime
} // namespace cyberverse
