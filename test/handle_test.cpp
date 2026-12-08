#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <concepts>
#include <cstddef>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/handle.hpp"

using cyberverse::runtime::execution::aggregate_stop_source;
using cyberverse::runtime::execution::create_handle_and_state;
using cyberverse::runtime::execution::handle;
using cyberverse::runtime::execution::handle_state;
using cyberverse::runtime::execution::report_failure;
using cyberverse::runtime::execution::report_progress;
using cyberverse::runtime::execution::report_success;
using cyberverse::runtime::execution::track;
using cyberverse::runtime::execution::track_spawnable;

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

stdexec::task<int> progress_task(std::shared_ptr<handle_state> state) {
  co_await report_progress(state, 0.25f);
  co_return 42;
}

stdexec::task<int> failing_task() {
  throw std::runtime_error("tracked failure");
  co_return 0;
}

stdexec::task<void> stopped_task() { co_yield stdexec::with_stopped{}; }

stdexec::task<void> cancellable_task(std::shared_ptr<handle_state> state) {
  co_await wait_for_stop_sender{};
  if (state->stop_requested()) {
    state->set_failure();
  }
}

} // namespace

static_assert(std::is_default_constructible_v<handle>);
static_assert(std::is_nothrow_default_constructible_v<handle>);
static_assert(std::is_copy_constructible_v<handle>);
static_assert(std::is_copy_assignable_v<handle>);
static_assert(std::is_nothrow_move_constructible_v<handle>);
static_assert(std::is_nothrow_move_assignable_v<handle>);

static_assert(std::is_copy_constructible_v<aggregate_stop_source>);
static_assert(std::is_nothrow_move_constructible_v<aggregate_stop_source>);
static_assert(std::is_nothrow_move_assignable_v<aggregate_stop_source>);

TEST_CASE("default handle is an empty no-op observer", "[runtime][handle]") {
  handle observer;

  CHECK_FALSE(observer.done());
  CHECK_FALSE(observer.success());
  CHECK_FALSE(observer.failed());
  CHECK(observer.progress() == 0.0f);
  CHECK_FALSE(observer.can_cancel());

  observer.cancel();
  observer.wait();
  CHECK_FALSE(observer.wait_timeout(std::chrono::milliseconds{ 0 }));
}

TEST_CASE("aggregate_stop_source shares one cancellation source", "[runtime][handle]") {
  aggregate_stop_source source;
  REQUIRE(source.stop_possible());
  CHECK_FALSE(source.stop_requested());
  CHECK(source.get_token().stop_possible());
  CHECK_FALSE(source.get_token().stop_requested());

  const auto token = source.get_token();
  CHECK(source.request_stop());
  CHECK(source.stop_requested());
  CHECK(token.stop_requested());
  CHECK_FALSE(source.request_stop());

  aggregate_stop_source copy = source;
  CHECK(copy.stop_possible());
  CHECK(copy.stop_requested());
  CHECK_FALSE(copy.request_stop());
}

TEST_CASE("moved-from aggregate_stop_source is empty", "[runtime][handle]") {
  aggregate_stop_source source;
  aggregate_stop_source moved = std::move(source);

  CHECK(moved.stop_possible());
  CHECK_FALSE(source.stop_possible());
  CHECK_FALSE(source.stop_requested());
  CHECK_FALSE(source.request_stop());
  CHECK_FALSE(source.get_token().stop_possible());
}

TEST_CASE("handle_state reports progress and successful completion", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();

  CHECK_FALSE(observer.done());
  CHECK(observer.can_cancel());
  CHECK(observer.progress() == 0.0f);

  state->set_progress(0.25f);
  CHECK(observer.progress() == 0.25f);

  state->set_progress(-1.0f);
  CHECK(observer.progress() == 0.0f);

  state->set_progress(2.0f);
  CHECK(observer.progress() == 1.0f);

  state->set_progress(std::numeric_limits<float>::quiet_NaN());
  CHECK(observer.progress() == 1.0f);

  state->set_success();
  CHECK(observer.done());
  CHECK(observer.success());
  CHECK_FALSE(observer.failed());
  CHECK(observer.progress() == 1.0f);
  CHECK_FALSE(observer.can_cancel());

  // The first terminal outcome wins.
  state->set_failure();
  CHECK(observer.success());
  CHECK_FALSE(observer.failed());

  state->set_progress(0.5f);
  CHECK(observer.progress() == 1.0f);
}

TEST_CASE("handle_state retains progress on failure", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();

  state->set_progress(0.4f);
  state->set_failure();

  CHECK(observer.done());
  CHECK_FALSE(observer.success());
  CHECK(observer.failed());
  CHECK(observer.progress() == 0.4f);

  state->set_success();
  CHECK(observer.failed());
}

TEST_CASE("handle copies share state and cooperative cancellation", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();
  auto copy = observer;

  CHECK(copy.can_cancel());
  copy.cancel();

  CHECK(state->stop_requested());
  CHECK_FALSE(observer.can_cancel());
  CHECK_FALSE(copy.can_cancel());

  state->set_failure();
  CHECK(observer.done());
  CHECK(copy.done());
  CHECK(observer.failed());
  CHECK(copy.failed());
}

TEST_CASE("handle assignment adopts the assigned state", "[runtime][handle]") {
  auto [first, first_state] = create_handle_and_state();
  auto [second, second_state] = create_handle_and_state();

  first = second;
  first_state->set_success();
  CHECK_FALSE(first.done());

  second_state->set_failure();
  CHECK(first.done());
  CHECK(first.failed());
}

TEST_CASE("moved-from handle behaves like an empty handle", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();
  handle moved = std::move(observer);

  CHECK_FALSE(observer.done());
  CHECK_FALSE(observer.success());
  CHECK_FALSE(observer.failed());
  CHECK(observer.progress() == 0.0f);
  CHECK_FALSE(observer.can_cancel());
  observer.cancel();
  observer.wait();
  CHECK_FALSE(observer.wait_timeout(std::chrono::milliseconds{ 0 }));

  CHECK(moved.can_cancel());
  state->set_success();
  CHECK(moved.success());
}

TEST_CASE("handle wait_timeout follows the terminal outcome", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();

  CHECK_FALSE(observer.wait_timeout(std::chrono::milliseconds{ 0 }));

  state->set_success();
  CHECK(observer.wait_timeout(std::chrono::milliseconds{ 0 }));
  CHECK(observer.wait_timeout(std::chrono::seconds{ 1 }));
  observer.wait();
}

TEST_CASE("handle wait resumes a waiting thread", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();

  std::thread waiter([&observer] {
    observer.wait();
  });
  state->set_success();
  waiter.join();

  CHECK(observer.success());
}

TEST_CASE("handle make_env injects the shared stop token", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();
  auto env = state->make_env(inline_env{});

  const auto token = stdexec::get_stop_token(env);
  static_assert(std::same_as<decltype(token), const stdexec::inplace_stop_token>);
  CHECK(token.stop_possible());
  CHECK_FALSE(token.stop_requested());

  const auto scheduler = env.query(stdexec::get_start_scheduler_t{});
  static_assert(std::same_as<decltype(scheduler), const stdexec::inline_scheduler>);

  observer.cancel();
  CHECK(token.stop_requested());
  CHECK(state->stop_requested());
}

TEST_CASE("track forwards successful completion to the handle", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();

  auto result = stdexec::sync_wait(track(stdexec::just(42), state));

  REQUIRE(result.has_value());
  CHECK(std::get<0>(*result) == 42);
  CHECK(observer.done());
  CHECK(observer.success());
  CHECK(observer.progress() == 1.0f);
}

TEST_CASE("track forwards errors and records failure", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();

  CHECK_THROWS_AS(stdexec::sync_wait(track(failing_task(), state)), std::runtime_error);

  CHECK(observer.done());
  CHECK(observer.failed());
}

TEST_CASE("track records stopped completion as failure", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();

  auto result = stdexec::sync_wait(track(stopped_task(), state));

  CHECK_FALSE(result.has_value());
  CHECK(observer.done());
  CHECK(observer.failed());
}

TEST_CASE("track_spawnable discards values and records status", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();

  auto result = stdexec::sync_wait(track_spawnable(stdexec::just(42), state));

  REQUIRE(result.has_value());
  CHECK(observer.done());
  CHECK(observer.success());
  CHECK(observer.progress() == 1.0f);
}

TEST_CASE("track_spawnable records errors as stopped completion", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();

  auto result = stdexec::sync_wait(track_spawnable(failing_task(), state));

  CHECK_FALSE(result.has_value());
  CHECK(observer.done());
  CHECK(observer.failed());
}

TEST_CASE("report senders update handle state", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();

  auto progress_result = stdexec::sync_wait(report_progress(state, 0.5f));
  REQUIRE(progress_result.has_value());
  CHECK(observer.progress() == 0.5f);

  auto success_result = stdexec::sync_wait(report_success(state));
  REQUIRE(success_result.has_value());
  CHECK(observer.success());
  CHECK(observer.progress() == 1.0f);

  auto [failed_observer, failed_state] = create_handle_and_state();
  auto failure_result = stdexec::sync_wait(report_failure(failed_state));
  REQUIRE(failure_result.has_value());
  CHECK(failed_observer.failed());
}

TEST_CASE("report_progress is awaitable in an stdexec task", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state();

  auto result = stdexec::sync_wait(progress_task(state));

  REQUIRE(result.has_value());
  CHECK(std::get<0>(*result) == 42);
  CHECK(observer.progress() == 0.25f);
  CHECK_FALSE(observer.done());
}

TEST_CASE("spawned tracked task reports success to the handle", "[runtime][handle]") {
  stdexec::simple_counting_scope scope;
  auto [observer, state] = create_handle_and_state();

  stdexec::spawn(track_spawnable(progress_task(state), state), scope.get_token(), state->make_env(inline_env{}));

  scope.close();
  stdexec::sync_wait(scope.join());
  observer.wait();

  CHECK(observer.done());
  CHECK(observer.success());
  CHECK(observer.progress() == 1.0f);
}

TEST_CASE("spawned tracked task observes handle cancellation", "[runtime][handle]") {
  stdexec::simple_counting_scope scope;
  auto [observer, state] = create_handle_and_state();

  stdexec::spawn(track_spawnable(cancellable_task(state), state), scope.get_token(), state->make_env(inline_env{}));

  CHECK(observer.can_cancel());
  observer.cancel();
  CHECK_FALSE(observer.can_cancel());

  scope.close();
  stdexec::sync_wait(scope.join());
  observer.wait();

  CHECK(observer.done());
  CHECK(observer.failed());
}
