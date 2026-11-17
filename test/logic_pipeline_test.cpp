#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <stdexcept>

#include "cyberverse/runtime/frame/logic_pipeline.hpp"
#include "cyberverse/runtime/frame/logic_stage.hpp"
#include "cyberverse/runtime/frame/time_domain_tree.hpp"

using Catch::Approx;
using cyberverse::runtime::frame::logic_pipeline;
using cyberverse::runtime::logic_stage;
using cyberverse::runtime::frame::time_domain_tree;

namespace {

struct fixed_stage final : logic_stage<fixed_stage, int, true> {
  void update_impl(double dt) {
    ++calls;
    last_dt = dt;
  }

  int calls = 0;
  double last_dt = 0.0;
};

struct variable_stage final : logic_stage<variable_stage, int, false> {
  void update_impl(double dt) {
    ++calls;
    last_dt = dt;
  }

  int calls = 0;
  double last_dt = 0.0;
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

  int extract() { return fixed.calls * 10 + variable.calls; }

  fixed_stage fixed;
  variable_stage variable;
};

struct missing_for_each_bundle {
  using payload_type = int;
  std::size_t fixed_step_stage_size() const noexcept { return 0; }
  std::size_t variable_step_stage_size() const noexcept { return 0; }
  int extract() { return 0; }
};

} // namespace

static_assert(cyberverse::runtime::LogicStageBundle<game_logic>);
static_assert(!cyberverse::runtime::LogicStageBundle<missing_for_each_bundle>);

TEST_CASE("logic_pipeline runs fixed steps then one variable step", "[runtime][logic]") {
  time_domain_tree clocks;
  auto game_clock = clocks.ensure("game");
  logic_pipeline<game_logic> pipeline(game_clock);

  clocks.update(0.05);
  const auto result = pipeline.run();

  CHECK(pipeline.stages().fixed.calls == 3);
  CHECK(pipeline.stages().variable.calls == 1);
  CHECK(pipeline.stages().fixed.last_dt == Approx(1.0 / 60.0));
  CHECK(pipeline.stages().variable.last_dt == Approx(0.05));
  CHECK(result.payload == 31);
  CHECK(result.meta.logic_delta == Approx(1.0 / 60.0));
  CHECK(result.meta.alpha >= 0.0);
  CHECK(result.meta.alpha < 1.0);
  CHECK(result.perf_stats.fixed_steps == 3);
  CHECK(result.perf_stats.variable_steps == 1);
}

TEST_CASE("logic_pipeline uses the clock delta", "[runtime][logic]") {
  time_domain_tree clocks;
  auto game_clock = clocks.ensure("game");
  game_clock->set_time_scale(0.5);
  logic_pipeline<game_logic> pipeline(game_clock);

  clocks.update(0.1);
  const auto result = pipeline.run();

  CHECK(pipeline.stages().variable.last_dt == Approx(0.05));
  CHECK(result.meta.clock_time == Approx(0.05));
}

TEST_CASE("logic_pipeline rejects a null clock", "[runtime][logic]") {
  CHECK_THROWS_AS(logic_pipeline<game_logic>(nullptr), std::invalid_argument);
}
