#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/scope_handle.hpp"

using cyberverse::runtime::execution::handle_state;
using cyberverse::runtime::execution::scope_handle;
using cyberverse::runtime::execution::spawn_scope_handle;

namespace {

struct inline_env {
  auto query(stdexec::get_start_scheduler_t) const noexcept { return stdexec::inline_scheduler{}; }
  auto query(stdexec::get_allocator_t) const noexcept { return std::allocator<std::byte>{}; }
};

/** @brief Sender that completes with true when its receiver sees a stop request. */
struct wait_for_stop_sender {
  using sender_concept = stdexec::sender_t;
  using completion_signatures = stdexec::completion_signatures<stdexec::set_value_t(bool)>;

  template <typename Receiver>
  struct operation {
    Receiver receiver;

    struct callback {
      operation* self;

      void operator()() && noexcept { stdexec::set_value(std::move(self->receiver), true); }
    };

    stdexec::inplace_stop_callback<callback> callback_;

    operation(Receiver receiver, stdexec::inplace_stop_token token)
        : receiver(std::move(receiver)), callback_(token, callback{ this }) {}

    void start() & noexcept {}
  };

  template <typename Receiver>
  auto connect(Receiver&& receiver) && {
    const auto token = stdexec::get_stop_token(stdexec::get_env(receiver));
    return operation<std::decay_t<Receiver>>{ std::forward<Receiver>(receiver), token };
  }

  auto get_env() const noexcept { return stdexec::env<>{}; }
};

stdexec::task<int> answer_task() { co_return 42; }

stdexec::task<int> progress_answer_task(std::shared_ptr<handle_state> state) {
  state->set_progress(0.5f);
  co_await wait_for_stop_sender{};
  co_return 42;
}

stdexec::task<int> failing_task() {
  throw std::runtime_error("scope handle failure");
  co_return 0;
}

stdexec::task<void> void_task() { co_return; }

stdexec::task<std::unique_ptr<int>> move_only_task() { co_return std::make_unique<int>(7); }

stdexec::task<int> cancelled_task(std::shared_ptr<handle_state> state, std::atomic<bool>* observed) {
  co_await wait_for_stop_sender{};
  *observed = state->stop_requested();
  co_return 0;
}

template <typename Handle>
concept has_result = requires(Handle& value) { value.result(); };

} // namespace

static_assert(std::is_default_constructible_v<scope_handle<int>>);
static_assert(std::is_nothrow_default_constructible_v<scope_handle<int>>);
static_assert(std::is_move_constructible_v<scope_handle<int>>);
static_assert(std::is_nothrow_move_constructible_v<scope_handle<int>>);
static_assert(!std::is_copy_constructible_v<scope_handle<int>>);
static_assert(!std::is_copy_assignable_v<scope_handle<int>>);
static_assert(std::is_move_assignable_v<scope_handle<int>>);

static_assert(has_result<scope_handle<int>>);
static_assert(!has_result<scope_handle<void>>);

TEST_CASE("default scope_handle is unattached and inert", "[runtime][scope-handle]") {
  scope_handle<int> scope;

  CHECK_FALSE(scope.is_attached());
  CHECK_FALSE(scope.done());
  CHECK_FALSE(scope.success());
  CHECK_FALSE(scope.failed());
  CHECK(scope.progress() == 0.0f);
  CHECK_FALSE(scope.can_cancel());

  scope.cancel();
  scope.wait();
  CHECK_FALSE(scope.wait_timeout(std::chrono::milliseconds{ 0 }));
}

TEST_CASE("scope_handle owns a successful task and exposes its result", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state>();
  auto scope = spawn_scope_handle(answer_task(), state, inline_env{});

  CHECK(scope.is_attached());
  scope.wait();

  CHECK(scope.done());
  CHECK(scope.success());
  CHECK_FALSE(scope.failed());
  CHECK(scope.progress() == 1.0f);
  CHECK(state->done());
  CHECK(state->success());
  CHECK(scope.is_attached());

  const auto& const_scope = scope;
  CHECK(const_scope.result() == 42);
  CHECK(scope.result() == 42);
}

TEST_CASE("scope_handle moves a move-only result", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state>();
  auto scope = spawn_scope_handle(move_only_task(), state, inline_env{});

  scope.wait();
  REQUIRE(scope.success());

  auto value = scope.result();
  REQUIRE(value != nullptr);
  CHECK(*value == 7);
}

TEST_CASE("scope_handle supports void tasks without result", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state>();
  auto scope = spawn_scope_handle(void_task(), state, inline_env{});

  scope.wait();
  CHECK(scope.success());
  CHECK_FALSE(scope.failed());
}

TEST_CASE("scope_handle records task failure", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state>();
  auto scope = spawn_scope_handle(failing_task(), state, inline_env{});

  scope.wait();
  CHECK(scope.done());
  CHECK_FALSE(scope.success());
  CHECK(scope.failed());
}

TEST_CASE("scope_handle exposes progress written by the task", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state>();
  auto scope = spawn_scope_handle(progress_answer_task(state), state, inline_env{});

  CHECK(scope.progress() == 0.5f);
  CHECK_FALSE(scope.done());

  scope.cancel();
  scope.wait();

  CHECK(scope.success());
  CHECK(scope.progress() == 1.0f);
  CHECK(scope.result() == 42);
}

TEST_CASE("scope_handle move transfers ownership", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state>();
  auto first = spawn_scope_handle(answer_task(), state, inline_env{});

  auto second = std::move(first);
  CHECK_FALSE(first.is_attached());
  CHECK(second.is_attached());

  second.wait();
  CHECK(second.success());
  CHECK(second.result() == 42);
}

TEST_CASE("scope_handle movement does not disturb a running task", "[runtime][scope-handle]") {
  std::atomic<bool> observed_stop{ false };
  auto state = std::make_shared<handle_state>();
  auto first = spawn_scope_handle(cancelled_task(state, &observed_stop), state, inline_env{});

  auto second = std::move(first);
  CHECK_FALSE(first.is_attached());
  CHECK_FALSE(observed_stop.load());

  second.cancel();
  second.wait();

  CHECK(observed_stop.load());
  CHECK(second.success());
}

TEST_CASE("scope_handle destruction cancels and joins the task", "[runtime][scope-handle]") {
  std::atomic<bool> observed_stop{ false };

  {
    auto state = std::make_shared<handle_state>();
    auto scope = spawn_scope_handle(cancelled_task(state, &observed_stop), state, inline_env{});
    CHECK(scope.is_attached());
    CHECK_FALSE(observed_stop.load());
  }

  CHECK(observed_stop.load());
}

TEST_CASE("scope_handle move assignment cancels the previous task", "[runtime][scope-handle]") {
  std::atomic<bool> observed_stop{ false };

  auto old_state = std::make_shared<handle_state>();
  auto old_scope = spawn_scope_handle(cancelled_task(old_state, &observed_stop), old_state, inline_env{});

  auto new_state = std::make_shared<handle_state>();
  auto new_scope = spawn_scope_handle(answer_task(), new_state, inline_env{});

  old_scope = std::move(new_scope);

  CHECK(observed_stop.load());
  CHECK_FALSE(new_scope.is_attached());
  CHECK(old_scope.is_attached());
  old_scope.wait();
  CHECK(old_scope.success());
  CHECK(old_scope.result() == 42);
}

TEST_CASE("scope_handle explicit cancel requests stop", "[runtime][scope-handle]") {
  std::atomic<bool> observed_stop{ false };
  auto state = std::make_shared<handle_state>();
  auto scope = spawn_scope_handle(cancelled_task(state, &observed_stop), state, inline_env{});

  CHECK(scope.is_attached());
  CHECK(scope.can_cancel());
  scope.cancel();
  CHECK_FALSE(scope.can_cancel());

  scope.wait();
  CHECK(observed_stop.load());
  CHECK(scope.done());
  CHECK(scope.success());
}

TEST_CASE("spawn_scope_handle rejects a null state", "[runtime][scope-handle]") {
  CHECK_THROWS_AS(spawn_scope_handle(answer_task(), std::shared_ptr<handle_state>{}, inline_env{}),
                  std::invalid_argument);
}

TEST_CASE("handle is_attached tracks state association", "[runtime][handle]") {
  cyberverse::runtime::execution::handle empty;
  CHECK_FALSE(empty.is_attached());

  auto [observer, state] = cyberverse::runtime::execution::create_handle_and_state();
  CHECK(observer.is_attached());

  auto moved = std::move(observer);
  CHECK_FALSE(observer.is_attached());
  CHECK(moved.is_attached());

  state->set_success();
  CHECK(moved.is_attached());
  CHECK(moved.success());
}
