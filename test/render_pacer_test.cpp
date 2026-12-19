#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>

#include "cyberverse/runtime/frame/render_pacer.hpp"

using Catch::Approx;
using cyberverse::runtime::frame::render_pacer;
using cyberverse::runtime::frame::render_pacer_config;
using cyberverse::runtime::frame::render_pacing_sample;

TEST_CASE("render_pacer defaults to a limited 60 Hz target", "[runtime][render-pacer]") {
  render_pacer pacer;

  CHECK_FALSE(pacer.is_unlimited());
  CHECK(pacer.target_render_hz() == Approx(60.0));
  CHECK(pacer.desired_render_hz() == Approx(60.0));
  CHECK(pacer.target_frame_time() == Approx(1.0 / 60.0));
  CHECK(pacer.should_throttle(0.0));
  CHECK(pacer.should_throttle(0.01));
  CHECK_FALSE(pacer.should_throttle(1.0));
  CHECK_FALSE(pacer.should_throttle(std::numeric_limits<double>::quiet_NaN()));
}

TEST_CASE("render_pacer normalizes invalid configuration", "[runtime][render-pacer]") {
  render_pacer_config config;
  config.target_render_hz = std::numeric_limits<double>::quiet_NaN();
  config.min_render_hz = -1.0;
  config.auto_adjust_interval = 0;

  render_pacer pacer(config);

  CHECK(pacer.is_unlimited());
  CHECK(pacer.target_frame_time() == Approx(0.0));
  CHECK(pacer.config().auto_adjust_interval == 30);
}

TEST_CASE("render_pacer adapts the render target from pacing samples", "[runtime][render-pacer]") {
  render_pacer_config config;
  config.auto_adjust_interval = 1;
  render_pacer pacer(config);

  pacer.observe(render_pacing_sample{
      .total_frames = 1,
      .over_budget = true,
      .jittering = false,
      .logic_utilization = 0.9,
      .record_submit_present_utilization = 0.8,
  });
  CHECK(pacer.target_render_hz() < pacer.desired_render_hz());

  const double reduced = pacer.target_render_hz();
  pacer.observe(render_pacing_sample{
      .total_frames = 2,
      .over_budget = false,
      .jittering = false,
      .logic_utilization = 0.1,
      .record_submit_present_utilization = 0.1,
  });
  CHECK(pacer.target_render_hz() > reduced);
}

TEST_CASE("render_pacer accepts the work-only utilization field", "[runtime][render-pacer]") {
  render_pacer_config config;
  config.auto_adjust_interval = 1;
  render_pacer pacer(config);

  pacer.observe(render_pacing_sample{
      .total_frames = 1,
      .over_budget = true,
      .jittering = false,
      .logic_utilization = 0.9,
      .record_submit_present_utilization = 0.8,
  });
  const double reduced = pacer.target_render_hz();
  REQUIRE(reduced < pacer.desired_render_hz());

  pacer.observe(render_pacing_sample{
      .total_frames = 2,
      .over_budget = false,
      .jittering = false,
      .logic_utilization = 0.0,
      .record_submit_utilization = 0.9,
  });
  CHECK(pacer.target_render_hz() == Approx(reduced));

  pacer.observe(render_pacing_sample{
      .total_frames = 3,
      .over_budget = false,
      .jittering = false,
      .logic_utilization = 0.0,
      .record_submit_utilization = 0.1,
  });
  CHECK(pacer.target_render_hz() > reduced);
}

TEST_CASE("render_pacer accepts the work-only over-budget signal", "[runtime][render-pacer]") {
  render_pacer_config config;
  config.auto_adjust_interval = 1;
  render_pacer pacer(config);

  pacer.observe(render_pacing_sample{
      .total_frames = 1,
      .logic_utilization = 0.9,
      .record_submit_utilization = 0.8,
      .work_over_budget = true,
  });
  CHECK(pacer.target_render_hz() < pacer.desired_render_hz());
}
