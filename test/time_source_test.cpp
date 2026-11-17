#include <catch2/catch_test_macros.hpp>

#include "cyberverse/runtime/time_source.hpp"

using cyberverse::runtime::steady_time_source;

TEST_CASE("steady_time_source reports monotonic time", "[runtime][time-source]") {
  steady_time_source source;

  const double first = source.now();
  const double second = source.now();

  CHECK(first >= 0.0);
  CHECK(second >= first);
}

TEST_CASE("steady_time_source sleeps until a future deadline", "[runtime][time-source]") {
  steady_time_source source;

  const double start = source.now();
  source.sleep_until(start + 0.001);

  CHECK(source.now() >= start);
}
