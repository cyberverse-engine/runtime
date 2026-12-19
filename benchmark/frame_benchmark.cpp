#include <benchmark/benchmark.h>

#include "cyberverse/runtime/frame/fixed_step_scheduler.hpp"
#include "cyberverse/runtime/frame/render_pacer.hpp"
#include "cyberverse/runtime/frame/stage_timing.hpp"
#include "cyberverse/runtime/frame/stats.hpp"
#include "cyberverse/runtime/frame/time_domain_tree.hpp"
#include "cyberverse/runtime/logic_runtime.hpp"

using cyberverse::runtime::logic_frame_context;
using cyberverse::runtime::logic_module;
using cyberverse::runtime::logic_runtime;
using cyberverse::runtime::frame::fixed_step_scheduler;
using cyberverse::runtime::frame::make_time_domain;
using cyberverse::runtime::frame::render_pacer;
using cyberverse::runtime::frame::stage_timing_group;
using cyberverse::runtime::frame::stats;
using cyberverse::runtime::frame::time_domain_tree;

namespace {

constexpr double kLogicStep = 1.0 / 60.0;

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
    benchmark::DoNotOptimize(make_time_domain(*tree.root()));
  }
  for (auto _ : state) {
    tree.update(kLogicStep);
  }
}
BENCHMARK(BM_TimeDomainTreeUpdate);

static void BM_LogicRuntime(benchmark::State& state) {
  logic_runtime runtime;
  logic_module& module = runtime.create_module("benchmark");
  module.add_fixed([](logic_frame_context&) {
  });
  module.add_variable([](logic_frame_context&) {
  });
  for (auto _ : state) {
    runtime.run_frame(kLogicStep);
    benchmark::DoNotOptimize(runtime.frame_index());
  }
}
BENCHMARK(BM_LogicRuntime);

static void BM_StageTimingAdd(benchmark::State& state) {
  stage_timing_group timings;
  timings.add_stage("fixed_stage");
  for (auto _ : state) {
    timings.add(0, 0.001);
  }
}
BENCHMARK(BM_StageTimingAdd);

BENCHMARK_MAIN();
