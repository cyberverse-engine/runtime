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

#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <utility>

#include "cyberverse/runtime/clock_node.hpp"
#include "cyberverse/runtime/frame_schedule.hpp"
#include "cyberverse/runtime/impl/timing.hpp"
#include "cyberverse/runtime/logic_stage.hpp"
#include "cyberverse/runtime/snapshot.hpp"

namespace cyberverse {
namespace runtime {

template <LogicStageBundle Stages>
class logic_pipeline_impl {
public:
  using payload_type = typename Stages::payload_type;

  template <typename... Ts>
  explicit logic_pipeline_impl(std::shared_ptr<clock_node> clock, Ts&&... args)
      : stages_(std::forward<Ts>(args)...), clock_(std::move(clock)), scheduler_(schedule_.new_fixed_step_scheduler()) {
    if (!clock_) {
      throw std::invalid_argument("logic_pipeline: clock must not be null");
    }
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

  snapshot<payload_type> run() {
    const detail::frame_clock_type::time_point start = detail::frame_clock_type::now();
    const double stage_delta = clock_->delta();
    const std::size_t fixed_count = stages_.fixed_step_stage_size();
    const std::size_t variable_count = stages_.variable_step_stage_size();

    step_result result{};
    double logic_delta = stage_delta;
    double alpha = 1.0;
    if (fixed_count != 0) {
      result = scheduler_.step(stage_delta);
      logic_delta = scheduler_.logic_step();
      alpha = result.alpha;
      for (int step = 0; step < result.logic_steps; ++step) {
        stages_.for_each_fixed_step_stages([&](auto& stage) {
          stage.update(logic_delta);
        });
        ++logic_tick_;
      }
    }

    if (variable_count != 0) {
      stages_.for_each_variable_step_stages([&](auto& stage) {
        stage.update(stage_delta);
      });
      ++logic_tick_;
    }

    payload_type payload = stages_.extract();
    const double logic_time = detail::seconds_between(start, detail::frame_clock_type::now());

    logic_meta meta;
    meta.logic_tick = logic_tick_;
    meta.logic_delta = logic_delta;
    meta.alpha = alpha;
    meta.clock_time = clock_->total_time();
    meta.dropped_backlog = result.dropped_backlog;

    logic_perf_stats perf;
    perf.logic_time = logic_time;
    perf.fixed_steps = result.logic_steps;
    perf.variable_steps = variable_count != 0 ? 1 : 0;

    return snapshot<payload_type>{ meta, std::move(payload), perf };
  }

  Stages& stages() noexcept { return stages_; }
  const Stages& stages() const noexcept { return stages_; }
  frame_schedule& schedule() noexcept { return schedule_; }
  const frame_schedule& schedule() const noexcept { return schedule_; }
  clock_node& clock() noexcept { return *clock_; }
  const clock_node& clock() const noexcept { return *clock_; }
  std::uint64_t logic_tick() const noexcept { return logic_tick_; }

private:
  Stages stages_;
  std::shared_ptr<clock_node> clock_;
  frame_schedule schedule_;
  frame_schedule::fixed_step_scheduler scheduler_;
  std::uint64_t logic_tick_ = 0;
};

} // namespace runtime
} // namespace cyberverse
