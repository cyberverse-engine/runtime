#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>

#include "cyberverse/runtime/frame/fixed_step_scheduler.hpp"

using Catch::Approx;
using cyberverse::runtime::frame::fixed_step_config;
using cyberverse::runtime::frame::fixed_step_result;
using cyberverse::runtime::frame::fixed_step_scheduler;

namespace {
constexpr double kStep = 1.0 / 60.0;
}

TEST_CASE("fixed_step_scheduler uses default 60 Hz configuration", "[runtime][fixed-step]") {
  fixed_step_scheduler scheduler;

  CHECK(scheduler.logic_step() == Approx(kStep));
  CHECK(scheduler.config().target_logic_hz == Approx(60.0));
  CHECK(scheduler.config().max_frame_time == Approx(0.25));
  CHECK(scheduler.config().max_logic_steps_per_frame == 5);
}

TEST_CASE("fixed_step_scheduler accumulates and catches up", "[runtime][fixed-step]") {
  fixed_step_scheduler scheduler;

  const fixed_step_result first = scheduler.step(kStep);
  CHECK(first.logic_steps == 1);
  CHECK(first.alpha == Approx(0.0).margin(1e-9));
  CHECK_FALSE(first.dropped_backlog);

  scheduler.reset();
  const fixed_step_result partial = scheduler.step(kStep * 0.5);
  CHECK(partial.logic_steps == 0);
  CHECK(partial.alpha == Approx(0.5));

  const fixed_step_result completed = scheduler.step(kStep * 0.5);
  CHECK(completed.logic_steps == 1);
  CHECK(completed.alpha == Approx(0.0).margin(1e-9));

  scheduler.reset();
  const fixed_step_result catch_up = scheduler.step(0.05);
  CHECK(catch_up.logic_steps == 3);
  CHECK(catch_up.alpha == Approx(0.0).margin(1e-6));
}

TEST_CASE("fixed_step_scheduler clamps and drops excess steps", "[runtime][fixed-step]") {
  fixed_step_config config;
  config.max_frame_time = 0.05;
  config.max_logic_steps_per_frame = 2;
  fixed_step_scheduler scheduler(config);

  const fixed_step_result result = scheduler.step(10.0);
  CHECK(result.logic_steps == 2);
  CHECK(result.dropped_backlog);
  CHECK(result.alpha == Approx(0.0).margin(1e-6));
}

TEST_CASE("fixed_step_scheduler normalizes invalid configuration", "[runtime][fixed-step]") {
  fixed_step_config config;
  config.target_logic_hz = std::numeric_limits<double>::quiet_NaN();
  config.max_frame_time = -1.0;
  config.max_logic_steps_per_frame = 0;
  fixed_step_scheduler scheduler(config);

  CHECK(scheduler.config().target_logic_hz == Approx(60.0));
  CHECK(scheduler.config().max_frame_time == Approx(0.25));
  CHECK(scheduler.config().max_logic_steps_per_frame == 5);
}
