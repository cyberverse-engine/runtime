#include <catch2/catch_test_macros.hpp>

#include <tuple>

#include "cyberverse/runtime/execution.hpp"

using stdexec::just;
using stdexec::sync_wait;

TEST_CASE("runtime exposes stdexec senders", "[runtime][execution]") {
  auto result = sync_wait(just(42));

  REQUIRE(result.has_value());
  CHECK(std::get<0>(*result) == 42);
}
