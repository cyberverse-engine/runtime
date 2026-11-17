/**
 * @file logic_pipeline_impl.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Logic pipeline implementation
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "cyberverse/runtime/frame/detail/timing.hpp"
#include "cyberverse/runtime/frame/fixed_step_scheduler.hpp"
#include "cyberverse/runtime/frame/logic_stage.hpp"
#include "cyberverse/runtime/frame/snapshot.hpp"
#include "cyberverse/runtime/frame/stage_timing.hpp"
#include "cyberverse/runtime/frame/time_domain.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {
namespace detail {

/**
 * @brief Internal implementation of one logic pipeline.
 *
 * Owns the stage bundle, the bound time domain, and the fixed-step scheduler.
 * The public logic_pipeline forwards its lifetime and API to this type.
 */
template <LogicStageBundle Stages>
class logic_pipeline_impl {
public:
  /** @brief Payload type produced by the stage bundle. */
  using payload_type = typename Stages::payload_type;

  /**
   * @brief Construct the implementation.
   *
   * @param domain Time domain supplying the effective delta. Must not be null.
   * @param args Arguments forwarded to the stage bundle constructor.
   *
   * @throws std::invalid_argument when @p domain is null.
   */
  template <typename... Ts>
  explicit logic_pipeline_impl(std::shared_ptr<time_domain> domain, Ts&&... args)
      : stages_(std::forward<Ts>(args)...), time_domain_(std::move(domain)) {
    if (!time_domain_) {
      throw std::invalid_argument("logic_pipeline: time domain must not be null");
    }
    initialize_stage_timings();
  }

  /**
   * @brief Run the optional pre-logic synchronization hook.
   *
   * The pipeline calls this once before fixed/variable stages. It executes on
   * the thread that drives the pipeline (the scheduler/coordinator thread), not
   * on a stage worker. A bundle may implement `prepare()` to drain an input
   * queue or refresh frame-local input; the method is optional.
   */
  void prepare() {
    if constexpr (requires { stages_.prepare(); }) {
      stages_.prepare();
    }
  }

  /**
   * @brief Advance the pipeline and build one payload snapshot.
   *
   * The fixed-step scheduler determines how many fixed steps to run. Fixed
   * stages then run with the fixed logic delta, variable stages run once with
   * the time domain's frame delta, and extract() runs once at the end.
   */
  snapshot<payload_type> run() {
    const detail::frame_clock_type::time_point start = detail::frame_clock_type::now();
    const double stage_delta = time_domain_->delta();
    const std::size_t fixed_count = stages_.fixed_step_stage_size();
    const std::size_t variable_count = stages_.variable_step_stage_size();
    stage_timings_.begin_frame();

    fixed_step_result result{};
    double logic_delta = stage_delta;
    double alpha = 1.0;
    if (fixed_count != 0) {
      result = scheduler_.step(stage_delta);
      logic_delta = scheduler_.logic_step();
      alpha = result.alpha;
      for (int step = 0; step < result.logic_steps; ++step) {
        std::size_t stage_index = 0;
        stages_.for_each_fixed_step_stages([&](auto& stage) {
          const detail::frame_clock_type::time_point stage_start = detail::frame_clock_type::now();
          stage.update(logic_delta);
          stage_timings_.add(stage_index++, detail::seconds_between(stage_start, detail::frame_clock_type::now()));
        });
        ++logic_tick_;
      }
    }

    if (variable_count != 0) {
      std::size_t stage_index = fixed_count;
      stages_.for_each_variable_step_stages([&](auto& stage) {
        const detail::frame_clock_type::time_point stage_start = detail::frame_clock_type::now();
        stage.update(stage_delta);
        stage_timings_.add(stage_index++, detail::seconds_between(stage_start, detail::frame_clock_type::now()));
      });
      ++logic_tick_;
    }

    payload_type payload = stages_.extract();
    const double logic_time = detail::seconds_between(start, detail::frame_clock_type::now());

    logic_meta meta;
    meta.logic_tick = logic_tick_;
    meta.logic_delta = logic_delta;
    meta.alpha = alpha;
    meta.clock_time = time_domain_->total_time();
    meta.dropped_backlog = result.dropped_backlog;

    logic_perf_stats perf;
    perf.logic_time = logic_time;
    perf.fixed_steps = result.logic_steps;
    perf.variable_steps = variable_count != 0 ? 1 : 0;

    return snapshot<payload_type>{ meta, std::move(payload), perf };
  }

  /** @brief Mutable access to the owned stage bundle. */
  Stages& stages() noexcept { return stages_; }

  /** @brief Read-only access to the owned stage bundle. */
  const Stages& stages() const noexcept { return stages_; }

  /** @brief Mutable access to this pipeline's fixed-step scheduler. */
  fixed_step_scheduler& scheduler() noexcept { return scheduler_; }

  /** @brief Read-only access to this pipeline's fixed-step scheduler. */
  const fixed_step_scheduler& scheduler() const noexcept { return scheduler_; }

  /** @brief Mutable access to the bound time domain. */
  time_domain& domain() noexcept { return *time_domain_; }

  /** @brief Read-only access to the bound time domain. */
  const time_domain& domain() const noexcept { return *time_domain_; }

  /** @brief Mutable access to the current-frame stage timings. */
  stage_timing_group& stage_timings() noexcept { return stage_timings_; }

  /** @brief Read-only access to the current-frame stage timings. */
  const stage_timing_group& stage_timings() const noexcept { return stage_timings_; }

  /** @brief Number of logic iterations completed by this pipeline. */
  std::uint64_t logic_tick() const noexcept { return logic_tick_; }

private:
  /** @brief Register fixed then variable stage names once during construction. */
  void initialize_stage_timings() {
    stages_.for_each_fixed_step_stages([this](auto& stage) {
      using stage_type = std::remove_reference_t<decltype(stage)>;
      stage_timings_.add_stage(stage_type::stage_name);
    });
    stages_.for_each_variable_step_stages([this](auto& stage) {
      using stage_type = std::remove_reference_t<decltype(stage)>;
      stage_timings_.add_stage(stage_type::stage_name);
    });
  }

  /** @brief Owned stages and their payload construction hooks. */
  Stages stages_;

  /** @brief Current-frame timing entries in fixed-then-variable order. */
  stage_timing_group stage_timings_;

  /** @brief Shared time domain driving this pipeline; never null. */
  std::shared_ptr<time_domain> time_domain_;

  /** @brief Per-pipeline fixed-step accumulator. */
  fixed_step_scheduler scheduler_;

  /** @brief Logic iteration counter included in emitted metadata. */
  std::uint64_t logic_tick_ = 0;
};

} // namespace detail
} // namespace frame
} // namespace runtime
} // namespace cyberverse
