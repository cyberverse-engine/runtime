#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <memory>

#include "cyberverse/runtime/frame/time_domain_tree.hpp"

using Catch::Approx;
using cyberverse::runtime::frame::make_time_domain;
using cyberverse::runtime::frame::time_domain;
using cyberverse::runtime::frame::time_domain_tree;

TEST_CASE("time_domain_tree owns an anonymous root", "[runtime][time-domain]") {
  time_domain_tree tree;

  REQUIRE(tree.root() != nullptr);
  CHECK(tree.root()->is_root());
  CHECK(tree.root()->is_paused_locally() == false);
}

TEST_CASE("time_domain_tree update recurses through factory children", "[runtime][time-domain]") {
  time_domain_tree tree;
  auto game = make_time_domain(*tree.root());
  auto ui = make_time_domain(*game);

  game->set_time_scale(0.5);
  tree.update(1.0);

  CHECK(tree.root()->delta() == Approx(1.0));
  CHECK(game->delta() == Approx(0.5));
  CHECK(ui->delta() == Approx(0.5));
}

TEST_CASE("time_domain_tree root can be attached under by a parent owner", "[runtime][time-domain]") {
  time_domain_tree tree;
  auto gameplay = make_time_domain(*tree.root());
  auto world = make_time_domain(*gameplay);

  gameplay->set_time_scale(0.25);
  tree.update(0.8);

  CHECK(world->delta() == Approx(0.2));
  CHECK(world->effective_time_scale() == Approx(0.25));
}
