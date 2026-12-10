#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <exception>
#include <expected>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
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
using cyberverse::runtime::execution::report_error;
using cyberverse::runtime::execution::report_progress;
using cyberverse::runtime::execution::report_stopped;
using cyberverse::runtime::execution::report_value;
using cyberverse::runtime::execution::track;
using cyberverse::runtime::execution::track_spawnable;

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

/** @brief Error type used to verify that E may be any nothrow-constructible type. */
struct test_error {
  int code;
};

stdexec::task<int> progress_task(std::shared_ptr<handle_state<int>> state) {
  co_await report_progress(state, 0.25f);
  co_return 42;
}

stdexec::task<int> failing_task() {
  throw std::runtime_error("tracked failure");
  co_return 0;
}

stdexec::task<int> stopped_task() {
  co_yield stdexec::with_stopped{};
  co_return 0;
}

stdexec::task<int> cancellable_task(std::shared_ptr<handle_state<int>> state) {
  co_await wait_for_stop_sender{};
  if (state->stop_requested()) {
    co_yield stdexec::with_stopped{};
  }
  co_return 0;
}

template <typename Handle>
concept has_value_api = requires(Handle& value) { value.value(); };

template <typename Handle>
concept has_take_value_api = requires(Handle& value) { value.take_value(); };

template <typename Handle>
concept has_error_api = requires(Handle& value) { value.error(); };

template <typename Handle>
concept has_take_error_api = requires(Handle& value) { value.take_error(); };

} // namespace

static_assert(std::is_same_v<handle<>, handle<void, std::exception_ptr>>);
static_assert(std::is_same_v<handle<int>, handle<int, std::exception_ptr>>);
static_assert(std::is_same_v<handle_state<>::value_type, void>);
static_assert(std::is_same_v<handle_state<int>::error_type, std::exception_ptr>);
static_assert(std::is_same_v<handle<int>::value_type, int>);
static_assert(std::is_same_v<handle<>::value_type, void>);

static_assert(std::is_default_constructible_v<handle<int>>);
static_assert(std::is_nothrow_default_constructible_v<handle<int>>);
static_assert(std::is_copy_constructible_v<handle<int>>);
static_assert(std::is_copy_assignable_v<handle<int>>);
static_assert(std::is_nothrow_move_constructible_v<handle<int>>);
static_assert(std::is_nothrow_move_assignable_v<handle<int>>);
static_assert(std::is_copy_constructible_v<handle<>>);
static_assert(std::is_nothrow_move_constructible_v<handle<>>);

static_assert(has_value_api<handle<int>>);
static_assert(has_take_value_api<handle<int>>);
static_assert(!has_value_api<handle<>>);
static_assert(!has_take_value_api<handle<>>);
static_assert(has_error_api<handle<int>>);
static_assert(has_take_error_api<handle<int>>);
static_assert(has_error_api<handle<>>);
static_assert(has_take_error_api<handle<>>);

static_assert(!std::is_copy_constructible_v<handle_state<int>>);
static_assert(!std::is_move_constructible_v<handle_state<int>>);

static_assert(std::is_copy_constructible_v<aggregate_stop_source>);
static_assert(std::is_nothrow_move_constructible_v<aggregate_stop_source>);
static_assert(std::is_nothrow_move_assignable_v<aggregate_stop_source>);

/** @brief Maps an even value to half of it and an odd value to an error. */
struct halve_map {
  using value_type = int;
  using error_type = int;

  static std::expected<int, int> from_value(int value) noexcept {
    if (value % 2 != 0) {
      return std::unexpected(value);
    }
    return value / 2;
  }

  static int from_error(std::exception_ptr) noexcept { return -1; }
};

TEST_CASE("default handle is an empty no-op observer", "[runtime][handle]") {
  handle<int> observer;

  CHECK_FALSE(observer.is_attached());
  CHECK(observer.status() == handle_status::unattached);
  CHECK(observer.progress() == 0.0f);
  CHECK_FALSE(observer.can_cancel());

  observer.cancel();
  CHECK_FALSE(observer.wait());
  CHECK_FALSE(observer.wait_timeout(std::chrono::milliseconds{ 0 }));
}

TEST_CASE("default void handle is an empty no-op observer", "[runtime][handle]") {
  handle<> observer;

  CHECK_FALSE(observer.is_attached());
  CHECK(observer.status() == handle_status::unattached);
  CHECK_FALSE(observer.can_cancel());

  observer.cancel();
  CHECK_FALSE(observer.wait());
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

TEST_CASE("handle_state reports progress and a successful result", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();

  CHECK_FALSE(observed_terminal(observer));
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

  state->set_value(42);
  CHECK(observed_terminal(observer));
  CHECK(observer.status() == handle_status::success);
  CHECK_FALSE(observer.status() == handle_status::error);
  CHECK_FALSE(observer.status() == handle_status::stopped);
  CHECK(observer.progress() == 1.0f);
  CHECK_FALSE(observer.can_cancel());
  CHECK(observer.value() == 42);
  CHECK(state->status() == handle_status::success);

  // The first terminal outcome wins, so later updates are ignored.
  state->set_error(std::make_exception_ptr(std::runtime_error("ignored")));
  CHECK(observer.status() == handle_status::success);
  CHECK_FALSE(observer.status() == handle_status::error);
  CHECK(observer.value() == 42);

  state->set_progress(0.5f);
  CHECK(observer.progress() == 1.0f);
}

TEST_CASE("handle_state stores a failure error and retains progress", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();

  state->set_progress(0.4f);
  state->set_error(std::make_exception_ptr(std::runtime_error("boom")));

  CHECK(observed_terminal(observer));
  CHECK_FALSE(observer.status() == handle_status::success);
  CHECK(observer.status() == handle_status::error);
  CHECK_FALSE(observer.status() == handle_status::stopped);
  CHECK(observer.progress() == 0.4f);
  REQUIRE(observer.error() != nullptr);

  try {
    std::rethrow_exception(observer.error());
    FAIL("rethrow_exception did not throw");
  } catch (const std::runtime_error& error) {
    CHECK(std::string(error.what()) == "boom");
  }

  // A later success must not overwrite the stored error.
  state->set_value(7);
  CHECK(observer.status() == handle_status::error);
  CHECK_FALSE(observer.status() == handle_status::success);

  const auto moved = observer.take_error();
  CHECK(moved != nullptr);
}

TEST_CASE("handle_state reports stopped distinctly from failure", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();

  state->set_progress(0.6f);
  state->set_stopped();

  CHECK(observed_terminal(observer));
  CHECK_FALSE(observer.status() == handle_status::success);
  CHECK_FALSE(observer.status() == handle_status::error);
  CHECK(observer.status() == handle_status::stopped);
  CHECK(observer.progress() == 0.6f);

  state->set_value(7);
  CHECK(observer.status() == handle_status::stopped);
  CHECK_FALSE(observer.status() == handle_status::success);
}

TEST_CASE("handle copies share state and cooperative cancellation", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();
  auto copy = observer;

  CHECK(copy.can_cancel());
  CHECK(state->request_stop());
  CHECK_FALSE(state->request_stop());
  CHECK(state->stop_requested());
  CHECK_FALSE(observer.can_cancel());
  CHECK_FALSE(copy.can_cancel());

  state->set_stopped();
  CHECK(observed_terminal(observer));
  CHECK(observed_terminal(copy));
  CHECK(observer.status() == handle_status::stopped);
  CHECK(copy.status() == handle_status::stopped);
}

TEST_CASE("handle cancel requests stop on the shared state", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();
  auto copy = observer;

  copy.cancel();
  CHECK(state->stop_requested());
  CHECK_FALSE(observer.can_cancel());

  state->set_error(std::make_exception_ptr(std::runtime_error("cancelled")));
  CHECK(observer.status() == handle_status::error);
  CHECK(copy.status() == handle_status::error);
}

TEST_CASE("handle assignment adopts the assigned state", "[runtime][handle]") {
  auto [first, first_state] = create_handle_and_state<int>();
  auto [second, second_state] = create_handle_and_state<int>();

  first = second;
  first_state->set_value(1);
  CHECK_FALSE(observed_terminal(first));

  second_state->set_value(2);
  CHECK(observed_terminal(first));
  CHECK(first.status() == handle_status::success);
  CHECK(first.value() == 2);
}

TEST_CASE("moved-from handle behaves like an empty handle", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();
  handle<int> moved = std::move(observer);

  CHECK_FALSE(observer.is_attached());
  CHECK(observer.status() == handle_status::unattached);
  CHECK(observer.progress() == 0.0f);
  CHECK_FALSE(observer.can_cancel());
  observer.cancel();
  CHECK_FALSE(observer.wait());
  CHECK_FALSE(observer.wait_timeout(std::chrono::milliseconds{ 0 }));

  CHECK(moved.can_cancel());
  state->set_value(9);
  CHECK(moved.status() == handle_status::success);
  CHECK(moved.value() == 9);
}

TEST_CASE("handle wait_timeout follows the terminal outcome", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();

  CHECK_FALSE(observer.wait_timeout(std::chrono::milliseconds{ 0 }));

  state->set_value(3);
  CHECK(observer.wait_timeout(std::chrono::milliseconds{ 0 }));
  CHECK(observer.wait_timeout(std::chrono::seconds{ 1 }));
  REQUIRE(observer.wait());
}

TEST_CASE("handle wait publishes the result to a waiting thread", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();

  std::thread waiter([&observer] {
    (void)observer.wait();
  });
  state->set_value(99);
  waiter.join();

  CHECK(observer.status() == handle_status::success);
  CHECK(observer.value() == 99);
}

TEST_CASE("handle make_env injects the shared stop token", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();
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

TEST_CASE("track forwards a value and stores a copy", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<std::shared_ptr<int>>();
  const auto payload = std::make_shared<int>(5);

  auto result = stdexec::sync_wait(track(stdexec::just(payload), state));

  REQUIRE(result.has_value());
  CHECK(std::get<0>(*result) == payload);
  CHECK(observed_terminal(observer));
  CHECK(observer.status() == handle_status::success);
  CHECK(observer.progress() == 1.0f);
  CHECK(observer.value() == payload);
}

TEST_CASE("track forwards errors and stores the error value", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();

  CHECK_THROWS_AS(stdexec::sync_wait(track(failing_task(), state)), std::runtime_error);

  CHECK(observed_terminal(observer));
  CHECK(observer.status() == handle_status::error);
  CHECK_FALSE(observer.status() == handle_status::success);
  CHECK_FALSE(observer.status() == handle_status::stopped);
  REQUIRE(observer.error() != nullptr);
}

TEST_CASE("track records stopped completion as stopped", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();

  auto result = stdexec::sync_wait(track(stopped_task(), state));

  CHECK_FALSE(result.has_value());
  CHECK(observed_terminal(observer));
  CHECK(observer.status() == handle_status::stopped);
  CHECK_FALSE(observer.status() == handle_status::error);
  CHECK_FALSE(observer.status() == handle_status::success);
}

TEST_CASE("track_spawnable stores a move-only result", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<std::unique_ptr<int>>();

  auto result = stdexec::sync_wait(track_spawnable(stdexec::just(std::make_unique<int>(7)), state));

  REQUIRE(result.has_value());
  CHECK(observed_terminal(observer));
  CHECK(observer.status() == handle_status::success);
  CHECK(observer.progress() == 1.0f);

  auto value = observer.take_value();
  REQUIRE(value != nullptr);
  CHECK(*value == 7);
}

TEST_CASE("track_spawnable stores a string result", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<std::string>();

  auto result = stdexec::sync_wait(track_spawnable(stdexec::just(std::string("text")), state));

  REQUIRE(result.has_value());
  CHECK(observer.status() == handle_status::success);
  CHECK(observer.value() == "text");
}

TEST_CASE("track_spawnable records errors as failure and stops downstream", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();

  auto result = stdexec::sync_wait(track_spawnable(failing_task(), state));

  CHECK_FALSE(result.has_value());
  CHECK(observed_terminal(observer));
  CHECK(observer.status() == handle_status::error);
  CHECK_FALSE(observer.status() == handle_status::success);
  CHECK_FALSE(observer.status() == handle_status::stopped);
  REQUIRE(observer.error() != nullptr);
}

TEST_CASE("track_spawnable records stopped completion", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();

  auto result = stdexec::sync_wait(track_spawnable(stopped_task(), state));

  CHECK_FALSE(result.has_value());
  CHECK(observer.status() == handle_status::stopped);
  CHECK_FALSE(observer.status() == handle_status::error);
}

TEST_CASE("track supports a custom error type", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<void, test_error>();

  auto recovered = track(stdexec::just_error(test_error{ 7 }), state) | stdexec::upon_error([](test_error error) {
                     return error.code;
                   });
  auto result = stdexec::sync_wait(std::move(recovered));

  REQUIRE(result.has_value());
  CHECK(std::get<0>(*result) == 7);
  CHECK(observer.status() == handle_status::error);
  CHECK_FALSE(observer.status() == handle_status::success);
  CHECK(observer.error().code == 7);
}

TEST_CASE("void handle tracks status without a result", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<>();
  CHECK(observer.is_attached());

  auto result = stdexec::sync_wait(track(stdexec::just(42), state));

  REQUIRE(result.has_value());
  CHECK(observer.status() == handle_status::success);
  CHECK_FALSE(observer.status() == handle_status::error);

  auto [failed_observer, failed_state] = create_handle_and_state<>();
  CHECK_THROWS_AS(stdexec::sync_wait(track(failing_task(), failed_state)), std::runtime_error);
  CHECK(failed_observer.status() == handle_status::error);
  REQUIRE(failed_observer.error() != nullptr);
}

TEST_CASE("report senders update handle state", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();

  auto progress_result = stdexec::sync_wait(report_progress(state, 0.5f));
  REQUIRE(progress_result.has_value());
  CHECK(observer.progress() == 0.5f);

  auto value_result = stdexec::sync_wait(report_value(state, 7));
  REQUIRE(value_result.has_value());
  CHECK(observer.status() == handle_status::success);
  CHECK(observer.value() == 7);
  CHECK(observer.progress() == 1.0f);

  auto [failed_observer, failed_state] = create_handle_and_state<int>();
  auto error_result =
      stdexec::sync_wait(report_error(failed_state, std::make_exception_ptr(std::runtime_error("report"))));
  REQUIRE(error_result.has_value());
  CHECK(failed_observer.status() == handle_status::error);
  REQUIRE(failed_observer.error() != nullptr);

  auto [stopped_observer, stopped_state] = create_handle_and_state<int>();
  auto stopped_result = stdexec::sync_wait(report_stopped(stopped_state));
  REQUIRE(stopped_result.has_value());
  CHECK(stopped_observer.status() == handle_status::stopped);

  auto [void_observer, void_state] = create_handle_and_state<>();
  auto void_result = stdexec::sync_wait(report_value(void_state));
  REQUIRE(void_result.has_value());
  CHECK(void_observer.status() == handle_status::success);
}

TEST_CASE("report_progress is awaitable in an stdexec task", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();

  auto result = stdexec::sync_wait(progress_task(state));

  REQUIRE(result.has_value());
  CHECK(std::get<0>(*result) == 42);
  CHECK(observer.progress() == 0.25f);
  CHECK_FALSE(observed_terminal(observer));
}

TEST_CASE("spawned tracked task reports success and its result", "[runtime][handle]") {
  stdexec::simple_counting_scope scope;
  auto [observer, state] = create_handle_and_state<int>();

  stdexec::spawn(track_spawnable(progress_task(state), state), scope.get_token(), state->make_env(inline_env{}));

  scope.close();
  stdexec::sync_wait(scope.join());
  REQUIRE(observer.wait());

  CHECK(observed_terminal(observer));
  CHECK(observer.status() == handle_status::success);
  CHECK(observer.value() == 42);
  CHECK(observer.progress() == 1.0f);
}

TEST_CASE("spawned tracked task observes handle cancellation", "[runtime][handle]") {
  stdexec::simple_counting_scope scope;
  auto [observer, state] = create_handle_and_state<int>();

  stdexec::spawn(track_spawnable(cancellable_task(state), state), scope.get_token(), state->make_env(inline_env{}));

  CHECK(observer.can_cancel());
  observer.cancel();
  CHECK_FALSE(observer.can_cancel());

  scope.close();
  stdexec::sync_wait(scope.join());
  REQUIRE(observer.wait());

  CHECK(observed_terminal(observer));
  CHECK(observer.status() == handle_status::stopped);
  CHECK_FALSE(observer.status() == handle_status::error);
}

TEST_CASE("handle status moves from running to exactly one terminal status", "[runtime][handle]") {
  auto [success_observer, success_state] = create_handle_and_state<int>();
  CHECK(success_observer.status() == handle_status::running);
  CHECK(success_observer.can_cancel());
  success_state->set_value(1);
  CHECK(success_observer.status() == handle_status::success);
  CHECK_FALSE(success_observer.can_cancel());

  auto [error_observer, error_state] = create_handle_and_state<int>();
  error_state->set_error(std::make_exception_ptr(std::runtime_error("status")));
  CHECK(error_observer.status() == handle_status::error);

  auto [stopped_observer, stopped_state] = create_handle_and_state<int>();
  stopped_state->set_stopped();
  CHECK(stopped_observer.status() == handle_status::stopped);
}

TEST_CASE("handle payload accessors throw when the payload is not readable", "[runtime][handle]") {
  handle<int> empty;
  CHECK_THROWS_AS(empty.value(), std::logic_error);
  CHECK_THROWS_AS(empty.take_value(), std::logic_error);
  CHECK_THROWS_AS(empty.error(), std::logic_error);
  CHECK_THROWS_AS(empty.take_error(), std::logic_error);

  auto [observer, state] = create_handle_and_state<int>();
  CHECK_THROWS_AS(observer.value(), std::logic_error);
  CHECK_THROWS_AS(observer.error(), std::logic_error);

  state->set_value(5);
  CHECK(observer.value() == 5);
  CHECK_THROWS_AS(observer.error(), std::logic_error);

  const int moved = observer.take_value();
  CHECK(moved == 5);
  CHECK_THROWS_AS(observer.take_value(), std::logic_error);
  CHECK_THROWS_AS(observer.value(), std::logic_error);

  auto [stopped_observer, stopped_state] = create_handle_and_state<int>();
  stopped_state->set_stopped();
  CHECK_THROWS_AS(stopped_observer.value(), std::logic_error);
  CHECK_THROWS_AS(stopped_observer.error(), std::logic_error);
}

TEST_CASE("handle error accessors throw after the error is taken", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int>();
  state->set_error(std::make_exception_ptr(std::runtime_error("taken")));
  REQUIRE(observer.status() == handle_status::error);

  const std::exception_ptr first = observer.take_error();
  CHECK(first != nullptr);
  CHECK_THROWS_AS(observer.take_error(), std::logic_error);
  CHECK_THROWS_AS(observer.error(), std::logic_error);
}

TEST_CASE("track_mapped maps a value completion into success or failure", "[runtime][handle]") {
  auto [success_observer, success_state] = create_handle_and_state<int, int>();
  stdexec::sync_wait(track_mapped<halve_map>(stdexec::just(10), success_state));
  CHECK(success_observer.status() == handle_status::success);
  CHECK(success_observer.value() == 5);

  auto [error_observer, error_state] = create_handle_and_state<int, int>();
  stdexec::sync_wait(track_mapped<halve_map>(stdexec::just(7), error_state));
  CHECK(error_observer.status() == handle_status::error);
  CHECK(error_observer.error() == 7);
  CHECK_THROWS_AS(error_observer.value(), std::logic_error);
}

TEST_CASE("track_mapped maps a sender error into the state error", "[runtime][handle]") {
  auto [observer, state] = create_handle_and_state<int, int>();
  stdexec::sync_wait(
      track_mapped<halve_map>(stdexec::just_error(std::make_exception_ptr(std::runtime_error("mapped"))), state));
  CHECK(observer.status() == handle_status::error);
  CHECK(observer.error() == -1);
}
