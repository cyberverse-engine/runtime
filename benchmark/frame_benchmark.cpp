#include <benchmark/benchmark.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "cyberverse/runtime/frame/fixed_step_scheduler.hpp"
#include "cyberverse/runtime/frame/logic_pipeline.hpp"
#include "cyberverse/runtime/frame/logic_stage.hpp"
#include "cyberverse/runtime/frame/render_pacer.hpp"
#include "cyberverse/runtime/frame/stage_timing.hpp"
#include "cyberverse/runtime/frame/stats.hpp"
#include "cyberverse/runtime/frame/time_domain_tree.hpp"

using cyberverse::runtime::logic_stage;
using cyberverse::runtime::frame::fixed_step_scheduler;
using cyberverse::runtime::frame::logic_pipeline;
using cyberverse::runtime::frame::render_pacer;
using cyberverse::runtime::frame::stage_timing_group;
using cyberverse::runtime::frame::stats;
using cyberverse::runtime::frame::time_domain_tree;

namespace {

constexpr double kLogicStep = 1.0 / 60.0;

class fixed_stage final : public logic_stage<fixed_stage, int, true> {
public:
  static constexpr std::string_view stage_name = "fixed_stage";

  void update_impl(double) { ++calls; }
  int calls = 0;
};

class variable_stage final : public logic_stage<variable_stage, int, false> {
public:
  static constexpr std::string_view stage_name = "variable_stage";

  void update_impl(double) { ++calls; }
  int calls = 0;
};

struct game_logic {
  using payload_type = int;

  std::size_t fixed_step_stage_size() const noexcept { return 1; }
  std::size_t variable_step_stage_size() const noexcept { return 1; }

  template <typename Visitor>
  void for_each_fixed_step_stages(Visitor&& visitor) {
    visitor(fixed);
  }

  template <typename Visitor>
  void for_each_variable_step_stages(Visitor&& visitor) {
    visitor(variable);
  }

  int extract() { return fixed.calls + variable.calls; }

  fixed_stage fixed;
  variable_stage variable;
};

} // namespace

static void BM_FixedStep60(benchmark::State& state) {
  fixed_step_scheduler scheduler;
  for (auto _ : state) {
    const auto result = scheduler.step(kLogicStep);
    benchmark::DoNotOptimize(result);
  }
}
BENCHMARK(BM_FixedStep60);

static void BM_FixedStepCatchUp(benchmark::State& state) {
  fixed_step_scheduler scheduler;
  for (auto _ : state) {
    const auto result = scheduler.step(0.05);
    benchmark::DoNotOptimize(result);
  }
}
BENCHMARK(BM_FixedStepCatchUp);

static void BM_RenderPacerThrottle(benchmark::State& state) {
  render_pacer pacer;
  for (auto _ : state) {
    benchmark::DoNotOptimize(pacer.should_throttle(0.01));
  }
}
BENCHMARK(BM_RenderPacerThrottle);

static void BM_StatsRecord(benchmark::State& state) {
  stats stats;
  for (auto _ : state) {
    stats.record_frame({ .frame_time = kLogicStep, .logic_time = 0.001, .record_submit_present_time = 0.001 });
  }
}
BENCHMARK(BM_StatsRecord);

static void BM_TimeDomainTreeUpdate(benchmark::State& state) {
  time_domain_tree tree;
  for (int index = 0; index < 16; ++index) {
    tree.ensure("stage" + std::to_string(index));
  }
  for (auto _ : state) {
    tree.update(kLogicStep);
  }
}
BENCHMARK(BM_TimeDomainTreeUpdate);

static void BM_LogicPipeline(benchmark::State& state) {
  time_domain_tree tree;
  auto domain = tree.ensure("game");
  logic_pipeline<game_logic> pipeline(domain);
  for (auto _ : state) {
    tree.update(kLogicStep);
    benchmark::DoNotOptimize(pipeline.run());
  }
}
BENCHMARK(BM_LogicPipeline);

static void BM_StageTimingAdd(benchmark::State& state) {
  stage_timing_group timings;
  timings.add_stage("fixed_stage");
  for (auto _ : state) {
    timings.add(0, 0.001);
  }
}
BENCHMARK(BM_StageTimingAdd);

BENCHMARK_MAIN();
