#include <limits>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "cyberverse/runtime/frame/stage_timing.hpp"
#include "cyberverse/runtime/frame/stats.hpp"

using Catch::Approx;
using cyberverse::runtime::frame::stage_timing;
using cyberverse::runtime::frame::stage_timing_group;
using cyberverse::runtime::frame::stats;

TEST_CASE("stage_timing_group registers stable static indices", "[runtime][stage-timing]") {
  stage_timing_group group;
  const std::size_t first = group.add_stage("movement");
  const std::size_t second = group.add_stage("physics");

  CHECK(first == 0);
  CHECK(second == 1);
  REQUIRE(group.stages().size() == 2);
  CHECK(group.stages()[0].name == "movement");
  CHECK(group.stages()[1].name == "physics");
}

TEST_CASE("stage_timing_group accumulates by index", "[runtime][stage-timing]") {
  stage_timing_group group;
  group.add_stage("movement");
  group.add_stage("physics");

  group.add(0, 0.25);
  group.add(0, 0.75);
  group.add(1, 0.5);

  CHECK(group.stages()[0].seconds == Approx(1.0));
  CHECK(group.stages()[1].seconds == Approx(0.5));
}

TEST_CASE("stage_timing_group begin_frame clears all entries", "[runtime][stage-timing]") {
  stage_timing_group group;
  group.add_stage("movement");
  group.add(0, 1.0);

  group.begin_frame();

  REQUIRE(group.stages().size() == 1);
  CHECK(group.stages()[0].seconds == 0.0);
}

TEST_CASE("stage_timing_group ignores invalid durations", "[runtime][stage-timing]") {
  stage_timing_group group;
  group.add_stage("movement");

  group.add(0, -1.0);
  group.add(0, 0.0);
  group.add(0, std::numeric_limits<double>::quiet_NaN());

  CHECK(group.stages()[0].seconds == 0.0);
}

TEST_CASE("stats reset clears registered stage groups", "[runtime][stage-timing]") {
  stage_timing_group logic_group;
  stage_timing_group record_group;
  logic_group.add_stage("logic");
  record_group.add_stage("record");
  logic_group.add(0, 0.5);
  record_group.add(0, 0.25);

  stats stats;
  stats.add_logic_stage_group(logic_group);
  stats.add_record_stage_group(record_group);

  REQUIRE(stats.logic_stage_groups().size() == 1);
  REQUIRE(stats.record_stage_groups().size() == 1);
  stats.reset();

  CHECK(logic_group.stages()[0].seconds == 0.0);
  CHECK(record_group.stages()[0].seconds == 0.0);
}
