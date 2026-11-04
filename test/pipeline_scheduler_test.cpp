#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <system_error>
#include <tuple>
#include <vector>

#include "cyberverse/runtime/frame_clock.hpp"
#include "cyberverse/runtime/logic_pipeline.hpp"
#include "cyberverse/runtime/logic_stage.hpp"
#include "cyberverse/runtime/pipeline_scheduler.hpp"
#include "cyberverse/runtime/record_pipeline.hpp"
#include "cyberverse/runtime/record_stage.hpp"
#include "cyberverse/runtime/submit_runner.hpp"
#include "fake_fence_pool.hpp"
#include "fake_recorder.hpp"

using Catch::Approx;
using cyberverse::runtime::clock_tree;
using cyberverse::runtime::frame_budget;
using cyberverse::runtime::frame_context;
using cyberverse::runtime::frame_schedule;
using cyberverse::runtime::logic_pipeline;
using cyberverse::runtime::logic_stage;
using cyberverse::runtime::pipeline_schedule_policy;
using cyberverse::runtime::pipeline_scheduler;
using cyberverse::runtime::record_context;
using cyberverse::runtime::record_pipeline;
using cyberverse::runtime::record_stage;
using cyberverse::runtime::recorded_pass;
using cyberverse::runtime::snapshot;
using cyberverse::runtime::steady_frame_clock;
using cyberverse::runtime::submit_runner;
using test_support::fake_deferred_context;
using test_support::fake_fence_pool;
using test_support::fake_frame_backend;
using test_support::fake_immediate_context;
using test_support::fake_presenter;
using test_support::fake_recorder;
using test_support::fake_swap_chain;

namespace {

class manual_frame_clock final : public cyberverse::runtime::frame_clock {
public:
  double now() noexcept override { return now_; }
  void sleep_until(double deadline) override {
    if (deadline > now_) {
      now_ = deadline;
    }
  }
  void advance(double seconds) { now_ += seconds; }
  double now_ = 0.0;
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

  void prepare() { ++prepares; }

  int prepares = 0;
  fixed_stage fixed;
  variable_stage variable;
};

struct scheduler_record_stage final : record_stage<scheduler_record_stage, int, fake_deferred_context> {
  void record_impl(const snapshot<int>& snap, const record_context& context, fake_deferred_context& ddc) {
    previous = observed;
    observed = context.completion;
    ddc.commands.push_back(snap.payload);
    ddc.commands.push_back(static_cast<int>(context.frame.frame_index));
  }

  cyberverse::runtime::fence_token previous;
  cyberverse::runtime::fence_token observed;
};

struct game_record {
  using payload_type = int;

  std::size_t stage_size() const noexcept { return 1; }

  template <typename Visitor>
  void for_each_stages(Visitor&& visitor) {
    visitor(stage);
  }

  scheduler_record_stage stage;
};

struct test_bundle {
  using recorder_type = fake_recorder;
  using frame_backend_type = fake_frame_backend;
  using logic_pipeline_types = std::tuple<logic_pipeline<game_logic>>;
  using record_pipeline_types = std::tuple<record_pipeline<game_record, fake_recorder, fake_frame_backend>>;
  using submit_runner_type = submit_runner<fake_recorder, fake_presenter, fake_frame_backend, fake_fence_pool>;

  clock_tree clock_tree_instance;
  frame_schedule schedule_instance;
  steady_frame_clock pacing_instance;
  fake_deferred_context deferred;
  fake_immediate_context immediate;
  fake_swap_chain swap;
  std::unique_ptr<fake_fence_pool> fences_owner;
  fake_fence_pool* fences = nullptr;
  submit_runner_type submit;
  logic_pipeline_types logic;
  record_pipeline_types record;

  int polls = 0;
  int preludes = 0;
  bool quit = false;
  bool quit_after_prelude = false;
  bool prelude_budget_seen = false;
  bool prelude_budget_unlimited = false;
  double prelude_budget_remaining = -1.0;
  bool context_budget_seen = false;
  double context_budget_remaining = -1.0;

  test_bundle()
      : fences_owner(std::make_unique<fake_fence_pool>())
      , fences(fences_owner.get())
      , submit(immediate, swap, std::move(fences_owner))
      , logic(clock_tree_instance.ensure("game")) {}

  logic_pipeline_types& logic_pipelines() noexcept { return logic; }
  record_pipeline_types& record_pipelines() noexcept { return record; }
  fake_deferred_context& deferred_context() noexcept { return deferred; }
  fake_frame_backend::immediate_context_id_type immediate_context_id() const noexcept { return 0; }
  submit_runner_type& submit_runner() noexcept { return submit; }
  frame_context make_frame_context(uint64_t frame_index, double frame_delta, frame_budget budget) {
    context_budget_seen = true;
    context_budget_remaining = budget.remaining_seconds();
    return frame_context{ nullptr, nullptr, {}, frame_index, frame_delta, budget };
  }

  clock_tree& clocks() noexcept { return clock_tree_instance; }
  frame_schedule& schedule() noexcept { return schedule_instance; }
  cyberverse::runtime::frame_clock& pacing_clock() noexcept { return pacing_instance; }
  void on_frame_prelude(double, const frame_budget& budget) {
    ++preludes;
    prelude_budget_seen = true;
    prelude_budget_unlimited = budget.is_unlimited();
    prelude_budget_remaining = budget.remaining_seconds();
    if (quit_after_prelude) {
      quit = true;
    }
  }
  void poll() noexcept { ++polls; }
  bool should_quit() const noexcept { return quit; }
  double consume_frame_delta() noexcept { return 1.0 / 60.0; }
};

struct logging_submit_runner {
  int releases = 0;
  int presents = 0;

  std::expected<void, std::error_code> submit(std::unique_ptr<recorded_pass<fake_recorder>>) { return {}; }
  std::expected<void, std::error_code> present() {
    ++presents;
    return {};
  }
  void release_pending() noexcept { ++releases; }
};

struct custom_runner_bundle {
  using recorder_type = fake_recorder;
  using frame_backend_type = fake_frame_backend;
  using logic_pipeline_types = std::tuple<>;
  using record_pipeline_types = std::tuple<>;
  using submit_runner_type = logging_submit_runner;

  clock_tree clock_tree_instance;
  frame_schedule schedule_instance;
  steady_frame_clock pacing_instance;
  submit_runner_type runner;
  bool quit = false;

  logic_pipeline_types& logic_pipelines() noexcept { return logic; }
  record_pipeline_types& record_pipelines() noexcept { return record; }
  fake_deferred_context& deferred_context() noexcept { return deferred; }
  fake_frame_backend::immediate_context_id_type immediate_context_id() const noexcept { return 0; }
  submit_runner_type& submit_runner() noexcept { return runner; }
  frame_context make_frame_context(uint64_t frame_index, double frame_delta, frame_budget budget) {
    return frame_context{ nullptr, nullptr, {}, frame_index, frame_delta, budget };
  }
  clock_tree& clocks() noexcept { return clock_tree_instance; }
  frame_schedule& schedule() noexcept { return schedule_instance; }
  cyberverse::runtime::frame_clock& pacing_clock() noexcept { return pacing_instance; }
  void on_frame_prelude(double, const frame_budget&) {}
  void poll() noexcept {}
  bool should_quit() const noexcept { return quit; }
  double consume_frame_delta() noexcept { return 1.0 / 60.0; }

  logic_pipeline_types logic;
  record_pipeline_types record;
  fake_deferred_context deferred;
};

} // namespace

TEST_CASE("pipeline_scheduler accepts a custom submit runner", "[runtime][scheduler]") {
  static_assert(cyberverse::runtime::PipelineBundle<custom_runner_bundle>);
  pipeline_scheduler<pipeline_schedule_policy::serial, custom_runner_bundle> scheduler;

  auto result = scheduler.step_frame(1.0 / 60.0);

  REQUIRE(result.has_value());
  CHECK(*result);
  CHECK(scheduler.bundle().runner.releases == 1);
  CHECK(scheduler.bundle().runner.presents == 1);
}

TEST_CASE("pipeline_scheduler runs the serial logic-record-submit chain", "[runtime][scheduler]") {
  fake_recorder::fail_finish = false;
  fake_frame_backend::fail_execute = false;
  fake_presenter::fail_present = false;
  pipeline_scheduler<pipeline_schedule_policy::serial, test_bundle> scheduler;

  auto result = scheduler.step_frame(1.0 / 60.0);

  REQUIRE(result.has_value());
  CHECK(*result);
  CHECK(scheduler.bundle().polls == 1);
  CHECK(scheduler.bundle().preludes == 1);
  CHECK(std::get<0>(scheduler.bundle().logic).stages().prepares == 1);
  CHECK(std::get<0>(scheduler.bundle().logic).stages().fixed.calls == 1);
  CHECK(std::get<0>(scheduler.bundle().logic).stages().variable.calls == 1);
  CHECK(scheduler.bundle().immediate.executed.size() == 1);
  CHECK(scheduler.bundle().immediate.executed[0] == std::vector<int>{ 2, 0 });
  CHECK(scheduler.bundle().swap.presents == 1);
  CHECK(scheduler.bundle().deferred.finish_frames == 1);
  CHECK(scheduler.stats().total_frames() == 1);
  CHECK(scheduler.stats().smoothed_logic_time() >= 0.0);
  CHECK(scheduler.stats().smoothed_record_submit_present_time() >= 0.0);
  CHECK(scheduler.stats().last_fence_pool_expansions() == 1);
  CHECK(scheduler.frame_index() == 1);
}

TEST_CASE("pipeline_scheduler passes the injected budget to the prelude", "[runtime][scheduler]") {
  manual_frame_clock budget_clock;
  frame_budget budget(1.0, budget_clock);
  pipeline_scheduler<pipeline_schedule_policy::serial, test_bundle> scheduler;

  auto result = scheduler.step_frame(1.0 / 60.0, budget);

  REQUIRE(result.has_value());
  CHECK(scheduler.bundle().prelude_budget_seen);
  CHECK_FALSE(scheduler.bundle().prelude_budget_unlimited);
  CHECK(scheduler.bundle().prelude_budget_remaining == Approx(1.0));
  CHECK(scheduler.bundle().context_budget_seen);
  CHECK(scheduler.bundle().context_budget_remaining == Approx(1.0));
}

TEST_CASE("pipeline_scheduler stops after a prelude quit", "[runtime][scheduler]") {
  pipeline_scheduler<pipeline_schedule_policy::serial, test_bundle> scheduler;
  scheduler.bundle().quit_after_prelude = true;

  scheduler.run();

  CHECK(scheduler.bundle().polls == 1);
  CHECK(scheduler.bundle().preludes == 1);
  CHECK(scheduler.bundle().immediate.executed.empty());
  CHECK(scheduler.bundle().swap.presents == 0);
  CHECK(scheduler.stats().total_frames() == 0);
}

TEST_CASE("pipeline_scheduler propagates recording errors", "[runtime][scheduler]") {
  fake_recorder::fail_finish = true;
  pipeline_scheduler<pipeline_schedule_policy::serial, test_bundle> scheduler;

  auto result = scheduler.step_frame(1.0 / 60.0);
  fake_recorder::fail_finish = false;

  CHECK_FALSE(result.has_value());
  CHECK(result.error() == std::make_error_code(std::errc::io_error));
  CHECK(scheduler.last_error() == std::make_error_code(std::errc::io_error));
  CHECK(scheduler.bundle().swap.presents == 0);
}

TEST_CASE("pipeline_scheduler schedule mode support", "[runtime][scheduler]") {
  static_assert(cyberverse::runtime::is_pipeline_schedule_policy_supported(pipeline_schedule_policy::serial));
  static_assert(
      !cyberverse::runtime::is_pipeline_schedule_policy_supported(pipeline_schedule_policy::concurrent_logic));
  static_assert(
      !cyberverse::runtime::is_pipeline_schedule_policy_supported(pipeline_schedule_policy::concurrent_submit));
  static_assert(!cyberverse::runtime::is_pipeline_schedule_policy_supported(pipeline_schedule_policy::concurrent_all));
}

TEST_CASE("pipeline_scheduler exposes the previous pass fence to the next frame", "[runtime][scheduler][fence]") {
  pipeline_scheduler<pipeline_schedule_policy::serial, test_bundle> scheduler;

  REQUIRE(scheduler.step_frame(1.0 / 60.0).has_value());
  auto& stage = std::get<0>(scheduler.bundle().record).stages().stage;
  REQUIRE(stage.observed.value() == 1);
  CHECK_FALSE(stage.observed.is_complete());

  scheduler.bundle().fences->complete(1);
  REQUIRE(scheduler.step_frame(1.0 / 60.0).has_value());

  CHECK(stage.previous.is_complete());
  CHECK(stage.observed.status() == cyberverse::runtime::fence_status::pending);
  CHECK(scheduler.stats().last_fence_pool_expansions() == 0);
}
