#define CYBERVERSE_TEST_ONLY
#include <benchmark/benchmark.h>

#include <memory>
#include <tuple>
#include <vector>

#include "cyberverse/runtime.hpp"

using cyberverse::runtime::clock_tree;
using cyberverse::runtime::frame_budget;
using cyberverse::runtime::frame_context;
using cyberverse::runtime::frame_sample;
using cyberverse::runtime::frame_schedule;
using cyberverse::runtime::frame_stats;
using cyberverse::runtime::logic_pipeline;
using cyberverse::runtime::logic_stage;
using cyberverse::runtime::pipeline_schedule_policy;
using cyberverse::runtime::pipeline_scheduler;
using cyberverse::runtime::record_context;
using cyberverse::runtime::record_pipeline;
using cyberverse::runtime::record_stage;
using cyberverse::runtime::schedule_config;
using cyberverse::runtime::snapshot;
using cyberverse::runtime::steady_frame_clock;
using cyberverse::runtime::submit_runner;

namespace {

struct fake_command_list {
  std::vector<int> commands;
};
struct fake_deferred_context {
  std::vector<int> commands;
};
struct fake_immediate_context {
  int executed = 0;
};
struct fake_swap_chain {
  int presents = 0;
};
struct fake_recorder {
  using deferred_context = fake_deferred_context;
  using immediate_context_id_type = Diligent::Uint32;
  using command_list = std::shared_ptr<fake_command_list>;
  static void begin_record(deferred_context& ddc, immediate_context_id_type) { ddc.commands.clear(); }
  static std::optional<command_list> finish_record(deferred_context& ddc) {
    auto commands = std::make_shared<fake_command_list>();
    commands->commands = ddc.commands;
    return commands;
  }
};

struct fake_frame_backend {
  using immediate_context = fake_immediate_context;
  using swap_chain = fake_swap_chain;
  using immediate_context_id_type = Diligent::Uint32;
  static bool execute(immediate_context& immediate, fake_recorder::command_list&) {
    ++immediate.executed;
    return true;
  }

  static void wait_idle(immediate_context&) {}
};

struct fake_presenter {
  bool operator()(fake_swap_chain& swap, bool) const {
    ++swap.presents;
    return true;
  }
};

class benchmark_fence_pool {
public:
  [[nodiscard]] std::shared_ptr<cyberverse::runtime::fence_timeline> timeline() const noexcept { return timeline_; }
  bool acquire(std::uint64_t) { return true; }
  bool signal(std::uint64_t value) {
    timeline_->completed.store(value, std::memory_order_release);
    return true;
  }
  void poll_completed() noexcept {}
  void cancel(std::uint64_t) noexcept {}
  [[nodiscard]] std::uint32_t fence_pool_expansions() const noexcept { return 0; }
  void reset_fence_pool_expansions() noexcept {}

private:
  std::shared_ptr<cyberverse::runtime::fence_timeline> timeline_ =
      std::make_shared<cyberverse::runtime::fence_timeline>();
};

struct fixed_stage final : logic_stage<fixed_stage, int, true> {
  void update_impl(double) { ++calls; }
  int calls = 0;
};
struct variable_stage final : logic_stage<variable_stage, int, false> {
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

struct record_stage_impl final : record_stage<record_stage_impl, int, fake_deferred_context> {
  void record_impl(const snapshot<int>& snap, const record_context&, fake_deferred_context& ddc) {
    ddc.commands.push_back(snap.payload);
  }
};
struct game_record {
  using payload_type = int;
  std::size_t stage_size() const noexcept { return 1; }
  template <typename Visitor>
  void for_each_stages(Visitor&& visitor) {
    visitor(stage);
  }
  record_stage_impl stage;
};

struct benchmark_bundle {
  using recorder_type = fake_recorder;
  using frame_backend_type = fake_frame_backend;
  using logic_pipeline_types = std::tuple<logic_pipeline<game_logic>>;
  using record_pipeline_types = std::tuple<record_pipeline<game_record, fake_recorder, fake_frame_backend>>;
  using submit_runner_type = submit_runner<fake_recorder, fake_presenter, fake_frame_backend, benchmark_fence_pool>;

  clock_tree clock_tree_instance;
  frame_schedule schedule_instance;
  steady_frame_clock pacing_instance;
  fake_deferred_context deferred;
  fake_immediate_context immediate;
  fake_swap_chain swap;
  submit_runner_type submit{ immediate, swap, std::make_unique<benchmark_fence_pool>() };
  logic_pipeline_types logic{ clock_tree_instance.ensure("game") };
  record_pipeline_types record;

  logic_pipeline_types& logic_pipelines() noexcept { return logic; }
  record_pipeline_types& record_pipelines() noexcept { return record; }
  fake_deferred_context& deferred_context() noexcept { return deferred; }
  fake_frame_backend::immediate_context_id_type immediate_context_id() const noexcept { return 0; }
  submit_runner_type& submit_runner() noexcept { return submit; }
  frame_context make_frame_context(uint64_t frame_index, double frame_delta, frame_budget budget) {
    return frame_context{ nullptr, nullptr, {}, frame_index, frame_delta, budget };
  }
  clock_tree& clocks() noexcept { return clock_tree_instance; }
  frame_schedule& schedule() noexcept { return schedule_instance; }
  cyberverse::runtime::frame_clock& pacing_clock() noexcept { return pacing_instance; }
  void on_frame_prelude(double, const frame_budget&) {}
  void poll() noexcept {}
  bool should_quit() const noexcept { return false; }
  double consume_frame_delta() noexcept { return 1.0 / 60.0; }
};

void fill_over_budget_stats(frame_stats& stats) {
  for (int i = 0; i < 8; ++i) {
    stats.record_frame(frame_sample{ .frame_time = 0.030,
                                     .logic_time = 0.012,
                                     .record_submit_present_time = 0.012,
                                     .fixed_logic_steps = 1,
                                     .prelude_time = 0.0 });
  }
}

} // namespace

static void BM_SchedulerStep60(benchmark::State& state) {
  frame_schedule schedule;
  auto scheduler = schedule.new_fixed_step_scheduler();
  for (auto _ : state) {
    auto result = scheduler.step(1.0 / 60.0);
    benchmark::DoNotOptimize(result);
  }
}
BENCHMARK(BM_SchedulerStep60);

static void BM_SchedulerStepCatchUp(benchmark::State& state) {
  frame_schedule schedule;
  auto scheduler = schedule.new_fixed_step_scheduler();
  for (auto _ : state) {
    auto result = scheduler.step(0.050);
    benchmark::DoNotOptimize(result);
  }
}
BENCHMARK(BM_SchedulerStepCatchUp);

static void BM_ClockTreeUpdate(benchmark::State& state) {
  clock_tree tree;
  for (int i = 0; i < 16; ++i) {
    tree.ensure("stage" + std::to_string(i));
  }
  for (auto _ : state) {
    tree.update(1.0 / 60.0);
    double root_delta = tree.root()->delta();
    benchmark::DoNotOptimize(root_delta);
  }
}
BENCHMARK(BM_ClockTreeUpdate);

static void BM_ScheduleObserve(benchmark::State& state) {
  schedule_config config;
  config.auto_adjust_interval = 1;
  frame_schedule schedule(config);
  frame_stats stats(0.1, 1.0 / 60.0);
  fill_over_budget_stats(stats);
  for (auto _ : state) {
    schedule.observe(stats);
    benchmark::DoNotOptimize(schedule.target_render_hz());
  }
}
BENCHMARK(BM_ScheduleObserve);

static void BM_StatsRecord(benchmark::State& state) {
  frame_stats stats;
  const frame_sample sample{ .frame_time = 1.0 / 60.0,
                             .logic_time = 0.002,
                             .record_submit_present_time = 0.004,
                             .fixed_logic_steps = 1,
                             .prelude_time = 0.0 };
  for (auto _ : state) {
    stats.record_frame(sample);
    benchmark::DoNotOptimize(stats.smoothed_frame_time());
  }
}
BENCHMARK(BM_StatsRecord);

static void BM_StatsQueries(benchmark::State& state) {
  frame_stats stats;
  for (int i = 0; i < 8; ++i) {
    stats.record_frame(frame_sample{ .frame_time = 1.0 / 60.0,
                                     .logic_time = 0.002,
                                     .record_submit_present_time = 0.004,
                                     .fixed_logic_steps = 1,
                                     .prelude_time = 0.0 });
  }
  for (auto _ : state) {
    bool unhealthy = stats.is_jittering() || stats.is_over_budget();
    benchmark::DoNotOptimize(unhealthy);
    benchmark::DoNotOptimize(stats.average_fps());
  }
}
BENCHMARK(BM_StatsQueries);

static void BM_PipelineSchedulerSerial(benchmark::State& state) {
  pipeline_scheduler<pipeline_schedule_policy::serial, benchmark_bundle> scheduler;
  for (auto _ : state) {
    auto result = scheduler.step_frame(1.0 / 60.0);
    benchmark::DoNotOptimize(result);
  }
}
BENCHMARK(BM_PipelineSchedulerSerial);

static void BM_LogicPipelineFixed(benchmark::State& state) {
  clock_tree tree;
  logic_pipeline<game_logic> pipeline(tree.ensure("game"));
  for (auto _ : state) {
    tree.update(1.0 / 60.0);
    auto snap = pipeline.run();
    benchmark::DoNotOptimize(snap);
  }
}
BENCHMARK(BM_LogicPipelineFixed);

BENCHMARK_MAIN();
