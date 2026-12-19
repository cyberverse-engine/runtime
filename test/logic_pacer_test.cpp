#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>

#include "cyberverse/runtime/frame/logic_pacer.hpp"
#include "cyberverse/runtime/time_source.hpp"

using Catch::Approx;
using cyberverse::runtime::time_source;
using cyberverse::runtime::frame::logic_pacer;
using cyberverse::runtime::frame::logic_pacer_config;

namespace {

class fake_time_source final : public time_source {
public:
  double now_seconds = 0.0;
  int sleep_calls = 0;
  double last_deadline = 0.0;

  double now() noexcept override { return now_seconds; }

  void sleep_until(double deadline) override {
    ++sleep_calls;
    last_deadline = deadline;
    if (deadline > now_seconds) {
      now_seconds = deadline;
    }
  }
};

} // namespace

TEST_CASE("logic_pacer defaults to a limited 60 Hz target", "[runtime][logic-pacer]") {
  logic_pacer pacer;

  CHECK_FALSE(pacer.is_unlimited());
  CHECK(pacer.target_logic_hz() == Approx(60.0));
  CHECK(pacer.target_frame_time() == Approx(1.0 / 60.0));
  CHECK(pacer.should_throttle(0.0));
  CHECK(pacer.should_throttle(0.01));
  CHECK_FALSE(pacer.should_throttle(1.0));
  CHECK_FALSE(pacer.should_throttle(std::numeric_limits<double>::quiet_NaN()));
  CHECK_FALSE(pacer.should_throttle(std::numeric_limits<double>::infinity()));
}

TEST_CASE("logic_pacer normalizes invalid target rates to unlimited", "[runtime][logic-pacer]") {
  logic_pacer nan_pacer(logic_pacer_config{ .target_logic_hz = std::numeric_limits<double>::quiet_NaN() });
  CHECK(nan_pacer.is_unlimited());
  CHECK(nan_pacer.target_logic_hz() == Approx(0.0));
  CHECK(nan_pacer.target_frame_time() == Approx(0.0));
  CHECK_FALSE(nan_pacer.should_throttle(0.0));

  logic_pacer negative_pacer;
  negative_pacer.target_logic_hz(-10.0);
  CHECK(negative_pacer.is_unlimited());

  logic_pacer zero_pacer;
  zero_pacer.target_logic_hz(0.0);
  CHECK(zero_pacer.is_unlimited());

  zero_pacer.target_logic_hz(120.0);
  CHECK_FALSE(zero_pacer.is_unlimited());
  CHECK(zero_pacer.target_logic_hz() == Approx(120.0));
  CHECK(zero_pacer.target_frame_time() == Approx(1.0 / 120.0));
}

TEST_CASE("logic_pacer sleeps on the next fixed-rate deadline", "[runtime][logic-pacer]") {
  fake_time_source source;
  logic_pacer pacer(logic_pacer_config{ .target_logic_hz = 60.0 });

  pacer.sleep_until_next_frame(source);
  CHECK(source.sleep_calls == 1);
  CHECK(source.last_deadline == Approx(1.0 / 60.0));
  CHECK(source.now_seconds == Approx(1.0 / 60.0));

  pacer.sleep_until_next_frame(source);
  CHECK(source.sleep_calls == 2);
  CHECK(source.last_deadline == Approx(2.0 / 60.0));
  CHECK(source.now_seconds == Approx(2.0 / 60.0));
}

TEST_CASE("logic_pacer does not burst after a long stall", "[runtime][logic-pacer]") {
  fake_time_source source;
  logic_pacer pacer;

  pacer.sleep_until_next_frame(source);
  REQUIRE(source.sleep_calls == 1);

  source.now_seconds = 1.0;
  pacer.sleep_until_next_frame(source);
  CHECK(source.sleep_calls == 1);
  CHECK(source.now_seconds == Approx(1.0));

  pacer.sleep_until_next_frame(source);
  CHECK(source.sleep_calls == 2);
  CHECK(source.last_deadline == Approx(1.0 + 1.0 / 60.0));
}

TEST_CASE("logic_pacer changing the rate restarts the deadline", "[runtime][logic-pacer]") {
  fake_time_source source;
  logic_pacer pacer;

  pacer.sleep_until_next_frame(source);
  REQUIRE(source.now_seconds == Approx(1.0 / 60.0));

  pacer.target_logic_hz(30.0);
  pacer.sleep_until_next_frame(source);
  CHECK(source.sleep_calls == 2);
  CHECK(source.last_deadline == Approx(1.0 / 60.0 + 1.0 / 30.0));
  CHECK(source.now_seconds == Approx(1.0 / 60.0 + 1.0 / 30.0));
}

TEST_CASE("logic_pacer unlimited mode neither sleeps nor keeps a stale deadline", "[runtime][logic-pacer]") {
  fake_time_source source;
  logic_pacer pacer(logic_pacer_config{ .target_logic_hz = 0.0 });

  pacer.sleep_until_next_frame(source);
  CHECK(source.sleep_calls == 0);
  CHECK(source.now_seconds == Approx(0.0));

  pacer.target_logic_hz(60.0);
  pacer.sleep_until_next_frame(source);
  CHECK(source.sleep_calls == 1);
  CHECK(source.last_deadline == Approx(1.0 / 60.0));
}
