#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <expected>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/error.hpp"
#include "cyberverse/runtime/execution/handle.hpp"
#include "cyberverse/runtime/execution/scheduler.hpp"
#include "cyberverse/runtime/execution/task_scope.hpp"

using cyberverse::runtime::execution::create_handle_and_state;
using cyberverse::runtime::execution::default_scheduler;
using cyberverse::runtime::execution::handle;
using cyberverse::runtime::execution::handle_state;
using cyberverse::runtime::execution::make_error_code;
using cyberverse::runtime::execution::schedule_options;
using cyberverse::runtime::execution::scheduler;
using cyberverse::runtime::execution::scheduler_errc;
using cyberverse::runtime::execution::scheduler_init_options;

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

/** @brief Domain error carried by the mapped-completion tests. */
struct mapped_error {
  int code = 0;

  friend bool operator==(const mapped_error&, const mapped_error&) noexcept = default;
};

/**
 * @brief Maps an int value completion into success or a domain error.
 *
 * A negative value becomes a domain error with the negated code; every error
 * completion becomes code -1, which also covers unexpected exceptions.
 */
struct int_map {
  using value_type = int;
  using error_type = mapped_error;

  static std::expected<int, mapped_error> from_value(int value) noexcept {
    if (value < 0) {
      return std::unexpected(mapped_error{ -value });
    }
    return value;
  }

  static mapped_error from_error(std::exception_ptr) noexcept { return mapped_error{ -1 }; }
};

/** @brief Maps a bool value completion into a void success or a domain error. */
struct bool_map {
  using value_type = void;
  using error_type = mapped_error;

  static std::expected<void, mapped_error> from_value(bool accepted) noexcept {
    if (!accepted) {
      return std::unexpected(mapped_error{ 7 });
    }
    return {};
  }

  /** @brief Value completion of a sender that completes with no value. */
  static std::expected<void, mapped_error> from_value() noexcept { return {}; }

  static mapped_error from_error(std::exception_ptr) noexcept { return mapped_error{ -1 }; }
};

/**
 * @brief Unwraps the std::expected returned by a coroutine.
 *
 * This is the shape submit_mapped() exists for: the coroutine can only report
 * its domain error through the value, and the map moves it into the handle
 * error channel.
 */
struct expected_map {
  using value_type = int;
  using error_type = mapped_error;

  static std::expected<int, mapped_error> from_value(std::expected<int, mapped_error> result) noexcept {
    return result;
  }

  static mapped_error from_error(std::exception_ptr) noexcept { return mapped_error{ -1 }; }
};

/** @brief Coroutine whose natural result nests the domain error in the value. */
stdexec::task<std::expected<int, mapped_error>> expected_task(int value) {
  if (value < 0) {
    co_return std::unexpected(mapped_error{ -value });
  }
  co_return value;
}

stdexec::task<int> answer_task(std::atomic<int>* executions) {
  executions->fetch_add(1);
  co_return 42;
}

stdexec::task<int> failing_task() {
  throw std::runtime_error("scheduler tracked failure");
  co_return 0;
}

/**
 * @brief Wait until the operation's stop token is requested or release is set.
 *
 * The observed flag records whether the stop token was actually requested. The
 * release flag lets a failing test unblock the task so the scheduler can still
 * be closed and the process cannot hang.
 */
stdexec::task<void>
wait_for_stop_task(std::atomic<bool>* started, std::atomic<bool>* observed, std::atomic<bool>* release) {
  started->store(true);
  const auto token = co_await stdexec::get_stop_token();
  while (!token.stop_requested() && !release->load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
  }
  observed->store(token.stop_requested());
  if (token.stop_requested()) {
    co_yield stdexec::with_stopped{};
  }
  co_return;
}

} // namespace

TEST_CASE("scheduler throws before init", "[runtime][scheduler]") {
  scheduler instance;

  const auto expect_not_initialized = [](auto&& call) {
    try {
      call();
      FAIL("expected std::system_error(not_initialized)");
    } catch (const std::system_error& error) {
      CHECK(error.code() == make_error_code(scheduler_errc::not_initialized));
    }
  };

  expect_not_initialized([&] {
    (void)instance.submit(stdexec::just());
  });
  expect_not_initialized([&] {
    (void)instance.submit(stdexec::just(), schedule_options{});
  });
  expect_not_initialized([&] {
    (void)instance.submit_tracked(stdexec::just());
  });
  expect_not_initialized([&] {
    (void)instance.submit_mapped<int_map>(stdexec::just(1));
  });
  expect_not_initialized([&] {
    (void)instance.make_scope();
  });
  expect_not_initialized([&] {
    (void)instance.make_strand();
  });
  expect_not_initialized([&] {
    (void)instance.close();
  });

  // A failed pre-init call does not consume the single initialization.
  CHECK_FALSE(instance.init(scheduler_init_options{ 1 }));
  CHECK_FALSE(instance.submit(stdexec::just(), schedule_options{}));
  CHECK_FALSE(instance.close());
}

TEST_CASE("scheduler init succeeds once", "[runtime][scheduler]") {
  scheduler instance;

  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
  CHECK(instance.init(scheduler_init_options{ 1 }) == make_error_code(scheduler_errc::already_initialized));
  CHECK_FALSE(instance.close());
  CHECK(instance.init(scheduler_init_options{ 1 }) == make_error_code(scheduler_errc::closed));
}

TEST_CASE("scheduler makes child scopes only while initialized", "[runtime][scheduler]") {
  scheduler instance;

  CHECK_THROWS_AS((void)instance.make_scope(), std::system_error);

  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
  {
    auto scope = instance.make_scope();
    REQUIRE(scope.has_value());
    CHECK(scope->is_attached());
    REQUIRE(scope->scheduler().has_value());
    CHECK_FALSE(scope->submit(stdexec::just()));
  }

  REQUIRE_FALSE(instance.close());
  CHECK_FALSE(instance.make_scope().has_value());
}

TEST_CASE("scheduler executes and closes submitted tasks", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<int> total{ 0 };
  CHECK_FALSE(instance.submit(stdexec::just(1, 2, 3) | stdexec::then([&](int a, int b, int c) {
                                total.fetch_add(a + b + c);
                              })));
  CHECK_FALSE(instance.submit(stdexec::just() | stdexec::then([&] {
                                total.fetch_add(1);
                              })));
  CHECK_FALSE(instance.close());

  CHECK(total.load() == 7);
}

TEST_CASE("scheduler consumes value error and stopped completions", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<int> executions{ 0 };
  CHECK_FALSE(instance.submit(answer_task(&executions)));
  CHECK_FALSE(instance.submit(stdexec::just_error(std::make_exception_ptr(std::runtime_error("scheduler")))));
  CHECK_FALSE(instance.submit(stdexec::just_stopped()));
  CHECK_FALSE(instance.close());

  CHECK(executions.load() == 1);
}

TEST_CASE("scheduler tracked submit records success", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<int> executions{ 0 };
  auto [observer, state] = create_handle_and_state<int>();

  CHECK_FALSE(instance.submit(answer_task(&executions), state));
  REQUIRE(observer.wait_timeout(std::chrono::seconds{ 2 }));
  CHECK(observer.status() == handle_status::success);
  CHECK_FALSE(observer.status() == handle_status::error);
  CHECK_FALSE(observer.status() == handle_status::stopped);
  CHECK(observer.value() == 42);
  CHECK(executions.load() == 1);

  CHECK_FALSE(instance.close());
}

TEST_CASE("scheduler tracked submit records failure", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto [observer, state] = create_handle_and_state<int>();

  CHECK_FALSE(instance.submit(failing_task(), state));
  REQUIRE(observer.wait_timeout(std::chrono::seconds{ 2 }));
  CHECK(observer.status() == handle_status::error);
  CHECK(static_cast<bool>(observer.error()));

  CHECK_FALSE(instance.close());
}

TEST_CASE("scheduler tracked submit cancellation is per-task", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 2 }));

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  std::atomic<bool> release{ false };

  auto [cancelled, cancelled_state] = create_handle_and_state<void>();
  auto [completed, completed_state] = create_handle_and_state<int>();
  std::atomic<int> executions{ 0 };

  REQUIRE_FALSE(instance.submit(wait_for_stop_task(&started, &observed, &release), cancelled_state));
  REQUIRE_FALSE(instance.submit(answer_task(&executions), completed_state));

  while (!started.load()) {
    std::this_thread::yield();
  }

  cancelled.cancel();
  const bool cancelled_finished = cancelled.wait_timeout(std::chrono::seconds{ 2 });
  if (!cancelled_finished) {
    release.store(true);
  }

  const bool completed_finished = completed.wait_timeout(std::chrono::seconds{ 2 });
  if (!completed_finished) {
    release.store(true);
  }

  CHECK_FALSE(instance.close());

  CHECK(cancelled_finished);
  CHECK(cancelled.status() == handle_status::stopped);
  CHECK(observed.load());
  CHECK(completed_finished);
  CHECK(completed.status() == handle_status::success);
  CHECK(completed.value() == 42);
  CHECK(executions.load() == 1);
}

TEST_CASE("scheduler tracked cancellation before start completes the handle", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<bool> blocker_started{ false };
  std::atomic<bool> blocker_release{ false };
  CHECK_FALSE(instance.submit(stdexec::just() | stdexec::then([&] {
                                blocker_started.store(true);
                                while (!blocker_release.load()) {
                                  std::this_thread::yield();
                                }
                              })));
  while (!blocker_started.load()) {
    std::this_thread::yield();
  }

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  std::atomic<bool> release{ false };
  auto [observer, state] = create_handle_and_state<void>();

  REQUIRE_FALSE(instance.submit(wait_for_stop_task(&started, &observed, &release), state));

  // The single worker is still blocked, so this task is queued, not started.
  observer.cancel();
  blocker_release.store(true);

  const bool done = observer.wait_timeout(std::chrono::seconds{ 2 });
  if (!done) {
    release.store(true);
  }

  CHECK_FALSE(instance.close());
  CHECK(done);
  CHECK(started.load());
  CHECK(observer.status() == handle_status::stopped);
  CHECK(observed.load());
}

TEST_CASE("scheduler tracked submit rejects a null state", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  const std::shared_ptr<handle_state<int>> state;
  CHECK(instance.submit(stdexec::just(1), state) == make_error_code(scheduler_errc::invalid_argument));

  CHECK_FALSE(instance.close());
}

TEST_CASE("scheduler submit_tracked returns a typed handle", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<int> executions{ 0 };
  auto result = instance.submit_tracked<int>(answer_task(&executions));
  REQUIRE(result.has_value());

  auto observer = std::move(*result);
  REQUIRE(observer.wait_timeout(std::chrono::seconds{ 2 }));
  CHECK(observer.status() == handle_status::success);
  CHECK(observer.value() == 42);
  CHECK(executions.load() == 1);

  CHECK_FALSE(instance.close());
}

TEST_CASE("scheduler submit_tracked defaults to a void handle", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto result = instance.submit_tracked(stdexec::just(42));
  static_assert(std::is_same_v<decltype(result), std::expected<handle<void, std::exception_ptr>, std::error_code>>);
  REQUIRE(result.has_value());

  auto observer = std::move(*result);
  REQUIRE(observer.wait_timeout(std::chrono::seconds{ 2 }));
  CHECK(observer.status() == handle_status::success);

  CHECK_FALSE(instance.close());
}

TEST_CASE("scheduler submit_tracked records failure", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto result = instance.submit_tracked<int>(failing_task());
  REQUIRE(result.has_value());

  auto observer = std::move(*result);
  REQUIRE(observer.wait_timeout(std::chrono::seconds{ 2 }));
  CHECK(observer.status() == handle_status::error);
  CHECK(static_cast<bool>(observer.error()));

  CHECK_FALSE(instance.close());
}

TEST_CASE("scheduler submit_tracked supports a custom error type", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto result =
      instance.submit_tracked<void, std::error_code>(stdexec::just_error(std::make_error_code(std::errc::io_error)));
  REQUIRE(result.has_value());

  auto observer = std::move(*result);
  REQUIRE(observer.wait_timeout(std::chrono::seconds{ 2 }));
  CHECK(observer.status() == handle_status::error);
  CHECK(observer.error() == std::make_error_code(std::errc::io_error));

  CHECK_FALSE(instance.close());
}

TEST_CASE("scheduler submit_tracked handle can cancel the task", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  std::atomic<bool> release{ false };

  auto result = instance.submit_tracked(wait_for_stop_task(&started, &observed, &release));
  REQUIRE(result.has_value());
  auto observer = std::move(*result);

  while (!started.load()) {
    std::this_thread::yield();
  }

  observer.cancel();
  const bool done = observer.wait_timeout(std::chrono::seconds{ 2 });
  if (!done) {
    release.store(true);
  }

  CHECK_FALSE(instance.close());
  CHECK(done);
  CHECK(observer.status() == handle_status::stopped);
  CHECK(observed.load());
}

TEST_CASE("scheduler submit_tracked reports lifecycle errors", "[runtime][scheduler]") {
  scheduler instance;

  CHECK_THROWS_AS((void)instance.submit_tracked<int>(stdexec::just(1)), std::system_error);

  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
  REQUIRE_FALSE(instance.close());

  const auto after_close = instance.submit_tracked<int>(stdexec::just(1));
  REQUIRE_FALSE(after_close.has_value());
  CHECK(after_close.error() == make_error_code(scheduler_errc::closed));
}

TEST_CASE("scheduler submit_tracked observes global cancellation", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  std::atomic<bool> release{ false };

  auto result = instance.submit_tracked(wait_for_stop_task(&started, &observed, &release));
  REQUIRE(result.has_value());
  auto observer = std::move(*result);

  while (!started.load()) {
    std::this_thread::yield();
  }

  std::atomic<bool> close_finished{ false };
  std::thread closer([&] {
    (void)instance.close();
    close_finished.store(true);
  });

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 2 };
  while (!close_finished.load() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
  }
  if (!close_finished.load()) {
    release.store(true);
  }
  closer.join();

  CHECK(close_finished.load());
  CHECK(observed.load());
  CHECK(observer.status() == handle_status::stopped);
}

TEST_CASE("scheduler close waits for all submitted tasks", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 2 }));

  std::atomic<int> count{ 0 };
  for (int i = 0; i < 8; ++i) {
    CHECK_FALSE(instance.submit(stdexec::just() | stdexec::then([&] {
                                  count.fetch_add(1);
                                })));
  }

  CHECK_FALSE(instance.close());
  CHECK(count.load() == 8);
}

TEST_CASE("scheduler close blocks until a running task completes", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<bool> started{ false };
  std::atomic<bool> released{ false };
  std::atomic<bool> close_finished{ false };
  std::error_code close_result;

  CHECK_FALSE(instance.submit(stdexec::just() | stdexec::then([&] {
                                started.store(true);
                                while (!released.load()) {
                                  std::this_thread::yield();
                                }
                              })));

  while (!started.load()) {
    std::this_thread::yield();
  }

  std::thread closer([&] {
    close_result = instance.close();
    close_finished.store(true);
  });

  std::this_thread::sleep_for(std::chrono::milliseconds{ 20 });
  CHECK_FALSE(close_finished.load());

  released.store(true);
  closer.join();

  CHECK_FALSE(close_result);
  CHECK(close_finished.load());
}

TEST_CASE("scheduler close requests global cancellation", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  std::atomic<bool> release{ false };

  REQUIRE_FALSE(instance.submit(wait_for_stop_task(&started, &observed, &release)));
  while (!started.load()) {
    std::this_thread::yield();
  }

  std::atomic<bool> close_finished{ false };
  std::error_code close_result;
  std::thread closer([&] {
    close_result = instance.close();
    close_finished.store(true);
  });

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 2 };
  while (!close_finished.load() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
  }
  if (!close_finished.load()) {
    release.store(true);
  }
  closer.join();

  CHECK_FALSE(close_result);
  CHECK(close_finished.load());
  CHECK(observed.load());
}

TEST_CASE("scheduler close reports stopped on a tracked task", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  std::atomic<bool> release{ false };
  auto [observer, state] = create_handle_and_state<void>();

  REQUIRE_FALSE(instance.submit(wait_for_stop_task(&started, &observed, &release), state));
  while (!started.load()) {
    std::this_thread::yield();
  }

  std::atomic<bool> close_finished{ false };
  std::thread closer([&] {
    (void)instance.close();
    close_finished.store(true);
  });

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 2 };
  while (!close_finished.load() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
  }
  if (!close_finished.load()) {
    release.store(true);
  }
  closer.join();

  CHECK(close_finished.load());
  CHECK(observed.load());
  CHECK(observer.status() == handle_status::stopped);
}

TEST_CASE("scheduler rejects submissions after close", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
  REQUIRE_FALSE(instance.close());

  CHECK(instance.submit(stdexec::just()) == make_error_code(scheduler_errc::closed));

  auto [observer, state] = create_handle_and_state<int>();
  CHECK(instance.submit(stdexec::just(1), state) == make_error_code(scheduler_errc::closed));
  CHECK_FALSE(observed_terminal(observer));

  CHECK(instance.close().value() == 0);
}

TEST_CASE("scheduler rejects submissions while close is draining", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<bool> started{ false };
  std::atomic<bool> released{ false };
  CHECK_FALSE(instance.submit(stdexec::just() | stdexec::then([&] {
                                started.store(true);
                                while (!released.load()) {
                                  std::this_thread::yield();
                                }
                              })));

  while (!started.load()) {
    std::this_thread::yield();
  }

  std::thread closer([&] {
    (void)instance.close();
  });

  bool saw_closed = false;
  for (int attempt = 0; attempt < 2000 && !saw_closed; ++attempt) {
    if (instance.submit(stdexec::just()) == make_error_code(scheduler_errc::closed)) {
      saw_closed = true;
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
    }
  }

  released.store(true);
  closer.join();

  CHECK(saw_closed);
}

TEST_CASE("scheduler close is idempotent", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  const auto first = instance.close();
  const auto second = instance.close();

  CHECK_FALSE(first);
  CHECK(first == second);
}

TEST_CASE("concurrent scheduler close callers share the result", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
  CHECK_FALSE(instance.submit(stdexec::just()));

  std::error_code first;
  std::error_code second;
  std::thread a([&] {
    first = instance.close();
  });
  std::thread b([&] {
    second = instance.close();
  });
  a.join();
  b.join();

  CHECK_FALSE(first);
  CHECK(first == second);
}

TEST_CASE("scheduler supports the default worker count", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{}));
  CHECK_FALSE(instance.close());
}

TEST_CASE("default scheduler is a stable singleton", "[runtime][scheduler]") {
  CHECK(&default_scheduler() == &default_scheduler());
}

TEST_CASE("scheduler errors have readable messages", "[runtime][scheduler]") {
  const auto error = make_error_code(scheduler_errc::not_initialized);
  CHECK_FALSE(error.message().empty());
  CHECK(error.category().name() != nullptr);

  const std::error_code implicit = scheduler_errc::closed;
  CHECK(implicit == make_error_code(scheduler_errc::closed));
  CHECK_FALSE(make_error_code(scheduler_errc::invalid_argument).message().empty());
}

static_assert(!std::is_copy_constructible_v<scheduler>);
static_assert(!std::is_copy_assignable_v<scheduler>);
static_assert(!std::is_move_constructible_v<scheduler>);
static_assert(!std::is_move_assignable_v<scheduler>);

TEST_CASE("submit_mapped converts a value completion into success or a domain error", "[runtime][scheduler][mapped]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto success = instance.submit_mapped<expected_map>(expected_task(42));
  REQUIRE(success.has_value());
  REQUIRE(success->wait());
  CHECK(success->status() == handle_status::success);
  CHECK(success->value() == 42);

  auto failure = instance.submit_mapped<expected_map>(expected_task(-13));
  REQUIRE(failure.has_value());
  REQUIRE(failure->wait());
  CHECK(failure->status() == handle_status::error);
  CHECK(failure->error() == mapped_error{ 13 });
  CHECK_THROWS_AS(failure->value(), std::logic_error);

  REQUIRE_FALSE(instance.close());
}

TEST_CASE("submit_mapped maps sender errors into the domain error", "[runtime][scheduler][mapped]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto failure = instance.submit_mapped<int_map>(failing_task());
  REQUIRE(failure.has_value());
  REQUIRE(failure->wait());
  CHECK(failure->status() == handle_status::error);
  CHECK(failure->error() == mapped_error{ -1 });

  REQUIRE_FALSE(instance.close());
}

TEST_CASE("submit_mapped forwards stopped completions without consulting the map", "[runtime][scheduler][mapped]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto stopped = instance.submit_mapped<int_map>(stdexec::just_stopped());
  REQUIRE(stopped.has_value());
  REQUIRE(stopped->wait());
  CHECK(stopped->status() == handle_status::stopped);

  REQUIRE_FALSE(instance.close());
}

TEST_CASE("submit_mapped throws before init", "[runtime][scheduler][mapped]") {
  scheduler instance;

  CHECK_THROWS_AS((void)instance.submit_mapped<expected_map>(expected_task(1)), std::system_error);
}

TEST_CASE("submit_mapped supports void results", "[runtime][scheduler][mapped]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto accepted = instance.submit_mapped<bool_map>(stdexec::just(true));
  REQUIRE(accepted.has_value());
  REQUIRE(accepted->wait());
  CHECK(accepted->status() == handle_status::success);

  auto rejected = instance.submit_mapped<bool_map>(stdexec::just(false));
  REQUIRE(rejected.has_value());
  REQUIRE(rejected->wait());
  CHECK(rejected->status() == handle_status::error);
  CHECK(rejected->error() == mapped_error{ 7 });

  REQUIRE_FALSE(instance.close());
}

TEST_CASE("submit_mapped installs the per-task stop token", "[runtime][scheduler][mapped]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  std::atomic<bool> release{ false };

  auto observer = instance.submit_mapped<bool_map>(wait_for_stop_task(&started, &observed, &release));
  REQUIRE(observer.has_value());
  while (!started.load()) {
    std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
  }

  observer->cancel();
  REQUIRE(observer->wait());
  CHECK(observer->status() == handle_status::stopped);
  CHECK(observed.load());

  release.store(true);
  REQUIRE_FALSE(instance.close());
}
