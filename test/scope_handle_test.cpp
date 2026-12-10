#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <exception>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/scope_handle.hpp"

using cyberverse::runtime::execution::handle_state;
using cyberverse::runtime::execution::scope_handle;
using cyberverse::runtime::execution::spawn_scope_handle;

using cyberverse::runtime::execution::handle_status;

namespace {

/**
 * @brief Whether @p handle reports a terminal observation status.
 *
 * handle no longer exposes done(); tests that only care about "terminal or not"
 * use this helper instead of repeating the two non-terminal status values.
 */
template <typename Handle>
bool observed_terminal(const Handle& handle) {
  const auto status = handle.status();
  return status != handle_status::running && status != handle_status::unattached;
}

} // namespace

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

stdexec::task<int> progress_answer_task(std::shared_ptr<handle_state<int>> state) {
  state->set_progress(0.5f);
  co_await wait_for_stop_sender{};
  co_return 42;
}

stdexec::task<int> failing_task() {
  throw std::runtime_error("scope handle failure");
  co_return 0;
}

stdexec::task<int> stopped_task() {
  co_yield stdexec::with_stopped{};
  co_return 0;
}

stdexec::task<void> void_task() { co_return; }

stdexec::task<std::unique_ptr<int>> move_only_task() { co_return std::make_unique<int>(7); }

stdexec::task<int> cancelled_task(std::shared_ptr<handle_state<int>> state, std::atomic<bool>* observed) {
  co_await wait_for_stop_sender{};
  *observed = state->stop_requested();
  co_return 0;
}

template <typename Handle>
concept has_value_api = requires(Handle& value) { value.value(); };

template <typename Handle>
concept has_error_api = requires(Handle& value) { value.error(); };

template <typename Handle>
concept has_result_api = requires(Handle& value) { value.result(); };

} // namespace

static_assert(std::is_same_v<scope_handle<int>, scope_handle<int, std::exception_ptr>>);
static_assert(std::is_same_v<scope_handle<>, scope_handle<void, std::exception_ptr>>);
static_assert(std::is_same_v<scope_handle<int>::value_type, int>);
static_assert(std::is_same_v<scope_handle<>::value_type, void>);

static_assert(std::is_default_constructible_v<scope_handle<int>>);
static_assert(std::is_nothrow_default_constructible_v<scope_handle<int>>);
static_assert(std::is_move_constructible_v<scope_handle<int>>);
static_assert(std::is_nothrow_move_constructible_v<scope_handle<int>>);
static_assert(!std::is_copy_constructible_v<scope_handle<int>>);
static_assert(!std::is_copy_assignable_v<scope_handle<int>>);
static_assert(std::is_move_assignable_v<scope_handle<int>>);

static_assert(has_value_api<scope_handle<int>>);
static_assert(!has_value_api<scope_handle<void>>);
static_assert(has_error_api<scope_handle<int>>);
static_assert(has_error_api<scope_handle<void>>);
static_assert(!has_result_api<scope_handle<int>>);

TEST_CASE("default scope_handle is unattached and inert", "[runtime][scope-handle]") {
  scope_handle<int> scope;

  CHECK_FALSE(scope.is_attached());
  CHECK(scope.status() == handle_status::unattached);
  CHECK(scope.progress() == 0.0f);
  CHECK_FALSE(scope.can_cancel());

  scope.cancel();
  CHECK_FALSE(scope.wait());
  CHECK_FALSE(scope.wait_timeout(std::chrono::milliseconds{ 0 }));
}

TEST_CASE("scope_handle owns a successful task and exposes its value", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state<int>>();
  auto scope = spawn_scope_handle(answer_task(), state, inline_env{});

  CHECK(scope.is_attached());
  REQUIRE(scope.wait());

  CHECK(observed_terminal(scope));
  CHECK(scope.status() == handle_status::success);
  CHECK_FALSE(scope.status() == handle_status::error);
  CHECK_FALSE(scope.status() == handle_status::stopped);
  CHECK(scope.progress() == 1.0f);
  CHECK(observed_terminal(*state));
  CHECK(state->status() == handle_status::success);
  CHECK(scope.is_attached());

  const auto& const_scope = scope;
  CHECK(const_scope.value() == 42);
  CHECK(scope.take_value() == 42);
}

TEST_CASE("scope_handle moves a move-only value", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state<std::unique_ptr<int>>>();
  auto scope = spawn_scope_handle(move_only_task(), state, inline_env{});

  REQUIRE(scope.wait());
  REQUIRE(scope.status() == handle_status::success);

  auto value = scope.take_value();
  REQUIRE(value != nullptr);
  CHECK(*value == 7);
}

TEST_CASE("scope_handle supports void tasks without a value", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state<void>>();
  auto scope = spawn_scope_handle(void_task(), state, inline_env{});

  REQUIRE(scope.wait());
  CHECK(scope.status() == handle_status::success);
  CHECK_FALSE(scope.status() == handle_status::error);
  CHECK_FALSE(scope.status() == handle_status::stopped);
}

TEST_CASE("scope_handle records a task failure with its error", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state<int>>();
  auto scope = spawn_scope_handle(failing_task(), state, inline_env{});

  REQUIRE(scope.wait());
  CHECK(observed_terminal(scope));
  CHECK_FALSE(scope.status() == handle_status::success);
  CHECK(scope.status() == handle_status::error);
  CHECK_FALSE(scope.status() == handle_status::stopped);
  REQUIRE(scope.error() != nullptr);

  CHECK_THROWS_AS(std::rethrow_exception(scope.error()), std::runtime_error);
}

TEST_CASE("scope_handle records a stopped completion distinctly", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state<int>>();
  auto scope = spawn_scope_handle(stopped_task(), state, inline_env{});

  REQUIRE(scope.wait());
  CHECK(observed_terminal(scope));
  CHECK(scope.status() == handle_status::stopped);
  CHECK_FALSE(scope.status() == handle_status::error);
  CHECK_FALSE(scope.status() == handle_status::success);
}

TEST_CASE("scope_handle exposes progress written by the task", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state<int>>();
  auto scope = spawn_scope_handle(progress_answer_task(state), state, inline_env{});

  CHECK(scope.progress() == 0.5f);
  CHECK_FALSE(observed_terminal(scope));

  scope.cancel();
  REQUIRE(scope.wait());

  CHECK(scope.status() == handle_status::success);
  CHECK(scope.progress() == 1.0f);
  CHECK(scope.value() == 42);
}

TEST_CASE("scope_handle move transfers ownership", "[runtime][scope-handle]") {
  auto state = std::make_shared<handle_state<int>>();
  auto first = spawn_scope_handle(answer_task(), state, inline_env{});

  auto second = std::move(first);
  CHECK_FALSE(first.is_attached());
  CHECK(second.is_attached());

  REQUIRE(second.wait());
  CHECK(second.status() == handle_status::success);
  CHECK(second.value() == 42);
}

TEST_CASE("scope_handle movement does not disturb a running task", "[runtime][scope-handle]") {
  std::atomic<bool> observed_stop{ false };
  auto state = std::make_shared<handle_state<int>>();
  auto first = spawn_scope_handle(cancelled_task(state, &observed_stop), state, inline_env{});

  auto second = std::move(first);
  CHECK_FALSE(first.is_attached());
  CHECK_FALSE(observed_stop.load());

  second.cancel();
  REQUIRE(second.wait());

  CHECK(observed_stop.load());
  CHECK(second.status() == handle_status::success);
}

TEST_CASE("scope_handle destruction cancels and joins the task", "[runtime][scope-handle]") {
  std::atomic<bool> observed_stop{ false };

  {
    auto state = std::make_shared<handle_state<int>>();
    auto scope = spawn_scope_handle(cancelled_task(state, &observed_stop), state, inline_env{});
    CHECK(scope.is_attached());
    CHECK_FALSE(observed_stop.load());
  }

  CHECK(observed_stop.load());
}

TEST_CASE("scope_handle move assignment cancels the previous task", "[runtime][scope-handle]") {
  std::atomic<bool> observed_stop{ false };

  auto old_state = std::make_shared<handle_state<int>>();
  auto old_scope = spawn_scope_handle(cancelled_task(old_state, &observed_stop), old_state, inline_env{});

  auto new_state = std::make_shared<handle_state<int>>();
  auto new_scope = spawn_scope_handle(answer_task(), new_state, inline_env{});

  old_scope = std::move(new_scope);

  CHECK(observed_stop.load());
  CHECK_FALSE(new_scope.is_attached());
  CHECK(old_scope.is_attached());
  REQUIRE(old_scope.wait());
  CHECK(old_scope.status() == handle_status::success);
  CHECK(old_scope.value() == 42);
}

TEST_CASE("scope_handle explicit cancel requests stop", "[runtime][scope-handle]") {
  std::atomic<bool> observed_stop{ false };
  auto state = std::make_shared<handle_state<int>>();
  auto scope = spawn_scope_handle(cancelled_task(state, &observed_stop), state, inline_env{});

  CHECK(scope.is_attached());
  CHECK(scope.can_cancel());
  scope.cancel();
  CHECK_FALSE(scope.can_cancel());

  REQUIRE(scope.wait());
  CHECK(observed_stop.load());
  CHECK(observed_terminal(scope));
  CHECK(scope.status() == handle_status::success);
}

TEST_CASE("spawn_scope_handle rejects a null state", "[runtime][scope-handle]") {
  CHECK_THROWS_AS(spawn_scope_handle(answer_task(), std::shared_ptr<handle_state<int>>{}, inline_env{}),
                  std::invalid_argument);
}
