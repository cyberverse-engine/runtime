#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <memory>

#include "cyberverse/runtime/frame/time_domain.hpp"
#include "cyberverse/runtime/frame/time_domain_tree.hpp"

using Catch::Approx;
using cyberverse::runtime::frame::make_time_domain;
using cyberverse::runtime::frame::time_domain;
using cyberverse::runtime::frame::time_domain_tree;

TEST_CASE("time_domain starts at full speed", "[runtime][time-domain]") {
  time_domain_tree owner;
  auto node = owner.root();

  CHECK(node->is_root());
  CHECK_FALSE(node->is_paused_locally());
  CHECK_FALSE(node->is_paused());
  CHECK(node->local_time_scale() == Approx(1.0));
  CHECK(node->effective_time_scale() == Approx(1.0));
  CHECK(node->delta() == Approx(0.0));
  CHECK(node->total_time() == Approx(0.0));
}

TEST_CASE("time_domain advances delta and total time", "[runtime][time-domain]") {
  time_domain_tree owner;
  auto node = owner.root();

  node->update(0.25);
  CHECK(node->delta() == Approx(0.25));
  CHECK(node->total_time() == Approx(0.25));

  node->update(0.50);
  CHECK(node->delta() == Approx(0.50));
  CHECK(node->total_time() == Approx(0.75));
}

TEST_CASE("time_domain pause freezes delta and total time", "[runtime][time-domain]") {
  time_domain_tree owner;
  auto node = owner.root();

  node->update(0.25);
  node->set_paused(true);
  REQUIRE(node->is_paused_locally());
  REQUIRE(node->is_paused());

  node->update(1.0);
  CHECK(node->delta() == Approx(0.0));
  CHECK(node->total_time() == Approx(0.25));

  node->set_paused(false);
  node->update(0.5);
  CHECK(node->delta() == Approx(0.5));
  CHECK(node->total_time() == Approx(0.75));
}

TEST_CASE("time_domain time scale is clamped and scaled", "[runtime][time-domain]") {
  time_domain_tree owner;
  auto node = owner.root();

  node->set_time_scale(2.5);
  CHECK(node->local_time_scale() == Approx(2.5));
  node->update(0.1);
  CHECK(node->delta() == Approx(0.25));

  node->set_time_scale(-1.0);
  CHECK(node->local_time_scale() == Approx(0.0));
  node->update(1.0);
  CHECK(node->delta() == Approx(0.0));

  node->set_time_scale(1000.0);
  CHECK(node->local_time_scale() == Approx(100.0));

  node->set_time_scale(std::numeric_limits<double>::quiet_NaN());
  CHECK(node->local_time_scale() == Approx(1.0));
}

TEST_CASE("time_domain ignores invalid real deltas", "[runtime][time-domain]") {
  time_domain_tree owner;
  auto node = owner.root();
  node->update(0.25);

  node->update(-1.0);
  CHECK(node->delta() == Approx(0.0));
  node->update(std::numeric_limits<double>::quiet_NaN());
  CHECK(node->delta() == Approx(0.0));
  node->update(std::numeric_limits<double>::infinity());
  CHECK(node->delta() == Approx(0.0));
  CHECK(node->total_time() == Approx(0.25));
}

TEST_CASE("time_domain children inherit ancestor pause and time scale", "[runtime][time-domain]") {
  time_domain_tree owner;
  auto root = owner.root();
  auto game = make_time_domain(*root);
  auto ui = make_time_domain(*root);

  root->set_time_scale(0.5);
  game->set_time_scale(0.5);

  CHECK_FALSE(game->is_root());
  CHECK(game->effective_time_scale() == Approx(0.25));
  CHECK(ui->effective_time_scale() == Approx(0.5));

  owner.update(1.0);
  CHECK(root->delta() == Approx(0.5));
  CHECK(game->delta() == Approx(0.25));
  CHECK(ui->delta() == Approx(0.5));

  const double game_total = game->total_time();
  root->set_paused(true);
  owner.update(1.0);
  CHECK(root->delta() == Approx(0.0));
  CHECK(game->delta() == Approx(0.0));
  CHECK(ui->delta() == Approx(0.0));
  CHECK(game->total_time() == Approx(game_total));
}

TEST_CASE("time_domain sibling clocks stay independent", "[runtime][time-domain]") {
  time_domain_tree owner;
  auto root = owner.root();
  auto game = make_time_domain(*root);
  auto ui = make_time_domain(*root);

  game->set_paused(true);
  owner.update(0.5);

  CHECK(game->delta() == Approx(0.0));
  CHECK(ui->delta() == Approx(0.5));
}

TEST_CASE("time_domain grandchild inherits through its parent", "[runtime][time-domain]") {
  time_domain_tree owner;
  auto root = owner.root();
  auto gameplay = make_time_domain(*root);
  auto combat = make_time_domain(*gameplay);

  gameplay->set_time_scale(0.5);
  gameplay->set_paused(true);
  owner.update(1.0);

  CHECK(combat->effective_time_scale() == Approx(0.5));
  CHECK(combat->is_paused());
  CHECK(combat->delta() == Approx(0.0));
}

TEST_CASE("time_domain advance touches one node while advance_subtree follows children", "[runtime][time-domain]") {
  time_domain_tree owner;
  auto root = owner.root();
  auto child = make_time_domain(*root);

  root->advance(1.0);
  CHECK(root->delta() == Approx(1.0));
  CHECK(child->delta() == Approx(0.0));

  root->advance_subtree(0.25);
  CHECK(root->delta() == Approx(0.25));
  CHECK(child->delta() == Approx(0.25));
}

TEST_CASE("time_domain parent weakly observes children and child keeps its parent alive", "[runtime][time-domain]") {
  std::weak_ptr<time_domain> parent_weak;
  std::weak_ptr<time_domain> child_weak;

  {
    time_domain_tree owner;
    auto child = make_time_domain(*owner.root());
    parent_weak = owner.root();
    child_weak = child;

    child.reset();
    CHECK(child_weak.expired());
    CHECK_FALSE(parent_weak.expired());
    // Pruning the expired weak child entry during traversal is safe.
    owner.root()->advance_subtree(0.1);
  }

  CHECK(parent_weak.expired());

  std::shared_ptr<time_domain> child;
  {
    auto owner = std::make_unique<time_domain_tree>();
    parent_weak = owner->root();
    child = make_time_domain(*owner->root());
  }

  // The live child keeps its root parent alive after the tree owner is gone.
  CHECK_FALSE(parent_weak.expired());
  CHECK_FALSE(child->is_root());
  child.reset();
  CHECK(parent_weak.expired());
}
