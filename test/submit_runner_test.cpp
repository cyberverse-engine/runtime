#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>

#include "cyberverse/runtime/submit_runner.hpp"
#include "fake_fence_pool.hpp"
#include "fake_recorder.hpp"

using cyberverse::runtime::fence_status;
using cyberverse::runtime::fence_token;
using cyberverse::runtime::recorded_pass;
using cyberverse::runtime::submit_runner;
using test_support::fake_command_list;
using test_support::fake_fence_pool;
using test_support::fake_frame_backend;
using test_support::fake_immediate_context;
using test_support::fake_presenter;
using test_support::fake_recorder;
using test_support::fake_swap_chain;

static_assert(cyberverse::runtime::CommandRecorder<cyberverse::runtime::diligent_recorder>);
static_assert(std::is_default_constructible_v<recorded_pass<>>);

namespace {

using test_runner = submit_runner<fake_recorder, fake_presenter, fake_frame_backend, fake_fence_pool>;

std::unique_ptr<recorded_pass<fake_recorder>> make_frame(int value) {
  auto frame = std::make_unique<recorded_pass<fake_recorder>>();
  frame->commands = std::make_shared<fake_command_list>();
  frame->commands->commands.push_back(value);
  frame->frame_index = static_cast<std::uint64_t>(value);
  return frame;
}

} // namespace

TEST_CASE("submit_runner executes command lists and presents once", "[runtime][submit]") {
  fake_frame_backend::fail_execute = false;
  fake_presenter::fail_present = false;
  fake_immediate_context immediate;
  fake_swap_chain swap;
  auto fences = std::make_unique<fake_fence_pool>();
  fake_fence_pool* fences_ptr = fences.get();
  test_runner runner(immediate, swap, std::move(fences), false);

  auto first = make_frame(1);
  std::weak_ptr<fake_command_list> first_commands = first->commands;
  CHECK(runner.submit(std::move(first)).has_value());
  CHECK(runner.submit(make_frame(2)).has_value());
  CHECK(runner.present().has_value());
  CHECK_FALSE(first_commands.expired());

  REQUIRE(immediate.executed.size() == 2);
  CHECK(immediate.executed[0] == std::vector<int>{ 1 });
  CHECK(immediate.executed[1] == std::vector<int>{ 2 });
  CHECK(swap.presents == 1);
  CHECK_FALSE(swap.last_vsync);

  fences_ptr->complete(1);
  fences_ptr->complete(2);
  runner.release_pending();
  CHECK(first_commands.expired());
}

TEST_CASE("submit_runner rejects a null fence pool", "[runtime][submit]") {
  fake_immediate_context immediate;
  fake_swap_chain swap;

  CHECK_THROWS_AS((test_runner(immediate, swap, nullptr, false)), std::invalid_argument);
}

TEST_CASE("submit_runner reports execute and present failures", "[runtime][submit]") {
  fake_immediate_context immediate;
  fake_swap_chain swap;
  test_runner runner(immediate, swap, std::make_unique<fake_fence_pool>());

  fake_frame_backend::fail_execute = true;
  CHECK_FALSE(runner.submit(make_frame(1)).has_value());
  fake_frame_backend::fail_execute = false;

  fake_presenter::fail_present = true;
  CHECK_FALSE(runner.present().has_value());
  fake_presenter::fail_present = false;
}

TEST_CASE("submit_runner binds and completes pass fence tokens", "[runtime][submit][fence]") {
  fake_frame_backend::fail_execute = false;
  fake_presenter::fail_present = false;
  fake_immediate_context immediate;
  fake_swap_chain swap;
  auto fences = std::make_unique<fake_fence_pool>();
  fake_fence_pool* fences_ptr = fences.get();
  test_runner runner(immediate, swap, std::move(fences), false);

  auto pass = make_frame(1);
  fence_token completion = pass->completion;
  CHECK(runner.submit(std::move(pass)).has_value());
  CHECK(completion.status() == fence_status::pending);
  CHECK(fences_ptr->fence_pool_expansions() == 1);
  CHECK_FALSE(completion.is_complete());

  fences_ptr->complete(1);
  runner.release_pending();
  CHECK(completion.is_complete());
}

TEST_CASE("submit_runner retains a command list until its fence completes", "[runtime][submit][fence]") {
  fake_immediate_context immediate;
  fake_swap_chain swap;
  auto fences = std::make_unique<fake_fence_pool>();
  fake_fence_pool* fences_ptr = fences.get();
  test_runner runner(immediate, swap, std::move(fences), false);

  auto pass = make_frame(1);
  std::weak_ptr<fake_command_list> commands = pass->commands;
  CHECK(runner.submit(std::move(pass)).has_value());
  CHECK(runner.pending_pass_count() == 1);

  runner.release_pending();
  CHECK(runner.pending_pass_count() == 1);
  CHECK_FALSE(commands.expired());

  fences_ptr->complete(1);
  runner.release_pending();
  CHECK(runner.pending_pass_count() == 0);
  CHECK(commands.expired());
}

TEST_CASE("submit_runner retains pass resources until its fence completes", "[runtime][submit][fence]") {
  fake_immediate_context immediate;
  fake_swap_chain swap;
  auto fences = std::make_unique<fake_fence_pool>();
  fake_fence_pool* fences_ptr = fences.get();
  test_runner runner(immediate, swap, std::move(fences), false);

  auto owner = std::make_shared<int>(42);
  std::weak_ptr<const void> owner_weak = owner;
  auto pass = make_frame(1);
  pass->resources = std::make_shared<cyberverse::runtime::detail::pass_resources>();
  pass->resources->retain(std::move(owner));

  CHECK(runner.submit(std::move(pass)).has_value());
  runner.release_pending();
  CHECK_FALSE(owner_weak.expired());

  fences_ptr->complete(1);
  runner.release_pending();
  CHECK(owner_weak.expired());
}

TEST_CASE("submit_runner keeps a pass when fence signaling fails", "[runtime][submit][fence]") {
  fake_immediate_context immediate;
  fake_swap_chain swap;
  auto fences = std::make_unique<fake_fence_pool>();
  fake_fence_pool::fail_signal = true;
  test_runner runner(immediate, swap, std::move(fences), false);

  auto pass = make_frame(1);
  std::weak_ptr<fake_command_list> commands = pass->commands;
  CHECK_FALSE(runner.submit(std::move(pass)).has_value());
  fake_fence_pool::fail_signal = false;

  CHECK(runner.pending_pass_count() == 1);
  CHECK_FALSE(commands.expired());

  runner.release_pending();
  CHECK(runner.pending_pass_count() == 1);
  CHECK_FALSE(commands.expired());
}

TEST_CASE("submit_runner waits for pending work before destruction", "[runtime][submit][fence]") {
  fake_immediate_context immediate;
  fake_swap_chain swap;
  fake_frame_backend::wait_idle_count = 0;

  std::weak_ptr<fake_command_list> commands;
  {
    test_runner runner(immediate, swap, std::make_unique<fake_fence_pool>());
    auto pass = make_frame(1);
    commands = pass->commands;
    CHECK(runner.submit(std::move(pass)).has_value());
    CHECK(runner.pending_pass_count() == 1);
  }

  CHECK(fake_frame_backend::wait_idle_count == 1);
  CHECK(commands.expired());
}
