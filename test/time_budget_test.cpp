#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>

#include "cyberverse/runtime/frame/time_budget.hpp"
#include "cyberverse/runtime/time_source.hpp"

using Catch::Approx;
using cyberverse::runtime::time_source;
using cyberverse::runtime::frame::time_budget;

namespace {

/** @brief Deterministic time source for budget countdown tests. */
class manual_time_source final : public time_source {
public:
  double now() noexcept override { return now_seconds; }

  void sleep_until(double) override {}

  void advance(double seconds) noexcept { now_seconds += seconds; }

  double now_seconds = 0.0;
};

} // namespace

TEST_CASE("time_budget unlimited never expires", "[runtime][budget]") {
  const time_budget budget = time_budget::unlimited();

  CHECK(budget.is_unlimited());
  CHECK(budget.has_remaining());
  CHECK(budget.remaining_seconds() == std::numeric_limits<double>::max());
  CHECK(budget.used_seconds() == 0.0);
  CHECK(std::isinf(budget.deadline_seconds()));
  CHECK(budget.deadline_seconds() > 0.0);
}

TEST_CASE("time_budget counts down against a time source", "[runtime][budget]") {
  manual_time_source source;
  const time_budget budget{ 1.0, source };

  CHECK_FALSE(budget.is_unlimited());
  CHECK(budget.remaining_seconds() == Approx(1.0));
  CHECK(budget.deadline_seconds() == Approx(1.0));

  source.advance(0.25);
  CHECK(budget.used_seconds() == Approx(0.25));
  CHECK(budget.remaining_seconds() == Approx(0.75));
  CHECK(budget.has_remaining());

  source.advance(0.75);
  CHECK(budget.remaining_seconds() == 0.0);
  CHECK_FALSE(budget.has_remaining());
}

TEST_CASE("time_budget normalizes invalid durations to unlimited", "[runtime][budget]") {
  manual_time_source source;
  CHECK(time_budget(-1.0, source).is_unlimited());
  CHECK(time_budget(std::numeric_limits<double>::quiet_NaN(), source).is_unlimited());
  CHECK(time_budget(std::numeric_limits<double>::infinity(), source).is_unlimited());
}

TEST_CASE("time_budget zero duration is finite but exhausted", "[runtime][budget]") {
  manual_time_source source;
  const time_budget budget{ 0.0, source };

  CHECK_FALSE(budget.is_unlimited());
  CHECK_FALSE(budget.has_remaining());
  CHECK(budget.remaining_seconds() == 0.0);
}

TEST_CASE("time_budget clamps clock regressions", "[runtime][budget]") {
  manual_time_source source;
  source.now_seconds = 10.0;
  time_budget budget{ 1.0, source };

  source.now_seconds = 9.0;
  CHECK(budget.used_seconds() == 0.0);
  CHECK(budget.remaining_seconds() == Approx(1.0));
}

TEST_CASE("time_budget copies share the same deadline", "[runtime][budget]") {
  manual_time_source source;
  const time_budget original{ 1.0, source };
  const time_budget copy = original;

  source.advance(0.5);
  CHECK(copy.used_seconds() == Approx(0.5));
  CHECK(copy.remaining_seconds() == original.remaining_seconds());
  CHECK(copy.deadline_seconds() == original.deadline_seconds());
}
