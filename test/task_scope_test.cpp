/**
 * @file scope_test.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Tests for task_scope and the scheduler-owned scope registry
 * @version 0.1
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/error.hpp"
#include "cyberverse/runtime/execution/handle.hpp"
#include "cyberverse/runtime/execution/scheduler.hpp"
#include "cyberverse/runtime/execution/task_scope.hpp"

using cyberverse::runtime::execution::handle;
using cyberverse::runtime::execution::handle_status;
using cyberverse::runtime::execution::make_error_code;
using cyberverse::runtime::execution::pool_scheduler;
using cyberverse::runtime::execution::scheduler;
using cyberverse::runtime::execution::scheduler_errc;
using cyberverse::runtime::execution::scheduler_init_options;
using cyberverse::runtime::execution::task_scope;

static_assert(stdexec::scheduler<pool_scheduler>);

namespace {

/** @brief Polling interval for the cooperative test tasks. */
constexpr auto poll_interval = std::chrono::milliseconds{ 1 };

/**
 * @brief Wait until the operation's stop token is requested.
 *
 * Records that the task started and that the stop request was observed. The
 * completion is stopped so a tracked observer can distinguish cancellation from
 * success.
 */
stdexec::task<void> wait_for_stop_task(std::atomic<bool>* started, std::atomic<bool>* observed) {
  started->store(true);
  const auto token = co_await stdexec::get_stop_token();
  while (!token.stop_requested()) {
    std::this_thread::sleep_for(poll_interval);
  }
  observed->store(true);
  co_yield stdexec::with_stopped{};
  co_return;
}

/** @brief Coroutine that completes with a value after a short delay. */
stdexec::task<int> answer_task() { co_return 42; }

/** @brief Domain error used by the mapped-submission tests. */
struct scope_error {
  int code = 0;

  friend bool operator==(const scope_error&, const scope_error&) noexcept = default;
};

/** @brief Unwraps the std::expected returned by a coroutine. */
struct expected_map {
  using value_type = int;
  using error_type = scope_error;

  static std::expected<int, scope_error> from_value(std::expected<int, scope_error> result) noexcept { return result; }

  static scope_error from_error(std::exception_ptr) noexcept { return scope_error{ -1 }; }
};

/** @brief Coroutine whose domain error rides in the value channel. */
stdexec::task<std::expected<int, scope_error>> expected_task(int value) {
  if (value < 0) {
    co_return std::unexpected(scope_error{ -value });
  }
  co_return value;
}

/** @brief Wait until @p flag becomes true or the deadline passes. */
bool wait_for_flag(const std::atomic<bool>& flag) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
  while (!flag.load() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(poll_interval);
  }
  return flag.load();
}

} // namespace

TEST_CASE("task_scope submits work and joins it", "[runtime][scope]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());

  std::atomic<int> executions{ 0 };
  CHECK_FALSE(scope->submit(stdexec::just() | stdexec::then([&] {
                              executions.fetch_add(1);
                            })));
  scope->join();
  CHECK(executions.load() == 1);
}

TEST_CASE("task_scope rejects submissions after close", "[runtime][scope]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());

  scope->close();
  CHECK_FALSE(scope->scheduler().has_value());
  CHECK(scope->submit(stdexec::just()) == make_error_code(scheduler_errc::closed));

  scope->join();
}

TEST_CASE("task_scope request_stop cancels cooperative work", "[runtime][scope]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  CHECK_FALSE(scope->submit(wait_for_stop_task(&started, &observed)));
  REQUIRE(wait_for_flag(started));

  scope->request_stop();
  scope->join();
  CHECK(observed.load());
}

TEST_CASE("task_scope destructor cancels and joins its work", "[runtime][scope]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };

  {
    auto scope = instance.make_scope();
    REQUIRE(scope.has_value());
    CHECK_FALSE(scope->submit(wait_for_stop_task(&started, &observed)));
    REQUIRE(wait_for_flag(started));
  }

  CHECK(observed.load());
}

TEST_CASE("moved-from task_scope is inert", "[runtime][scope]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());
  task_scope moved = std::move(*scope);

  CHECK(scope->is_attached() == false);
  CHECK_FALSE(scope->scheduler().has_value());
  CHECK(scope->submit(stdexec::just()) == make_error_code(scheduler_errc::invalid_argument));
  scope->close();
  scope->join();

  CHECK(moved.is_attached());
  CHECK_FALSE(moved.submit(stdexec::just()));
  moved.join();
}

TEST_CASE("scheduler close drains child scopes", "[runtime][scope]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  CHECK_FALSE(scope->submit(wait_for_stop_task(&started, &observed)));
  REQUIRE(wait_for_flag(started));

  REQUIRE_FALSE(instance.close());

  CHECK(observed.load());
  CHECK_FALSE(scope->scheduler().has_value());
  CHECK(scope->submit(stdexec::just()) == make_error_code(scheduler_errc::closed));
  scope->join();
}

TEST_CASE("scheduler close waits for naturally completing child work", "[runtime][scope]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());

  std::atomic<bool> completed{ false };
  CHECK_FALSE(scope->submit(stdexec::just() | stdexec::then([&] {
                              std::this_thread::sleep_for(std::chrono::milliseconds{ 20 });
                              completed.store(true);
                            })));

  REQUIRE_FALSE(instance.close());
  CHECK(completed.load());
}

TEST_CASE("task_scope may outlive its scheduler", "[runtime][scope]") {
  std::optional<task_scope> scope;
  {
    scheduler instance;
    REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
    scope = instance.make_scope();
    REQUIRE(scope.has_value());
    CHECK_FALSE(scope->submit(stdexec::just()));
    REQUIRE_FALSE(instance.close());
  }

  CHECK_FALSE(scope->scheduler().has_value());
  CHECK(scope->submit(stdexec::just()) == make_error_code(scheduler_errc::closed));
  scope->join();
  scope.reset();
}

TEST_CASE("task_scope submit_tracked reports the result", "[runtime][scope]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());

  auto tracked = scope->submit_tracked<int>(answer_task());
  REQUIRE(tracked.has_value());
  REQUIRE(tracked->wait());
  CHECK(tracked->status() == handle_status::success);
  CHECK(tracked->value() == 42);
}

TEST_CASE("task_scope submit_tracked cancellation reaches the operation", "[runtime][scope]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  auto tracked = scope->submit_tracked(wait_for_stop_task(&started, &observed));
  REQUIRE(tracked.has_value());
  REQUIRE(wait_for_flag(started));

  tracked->cancel();
  REQUIRE(tracked->wait());
  CHECK(tracked->status() == handle_status::stopped);
  CHECK(observed.load());
}

TEST_CASE("task_scope submit_mapped moves a domain error into the error channel", "[runtime][scope]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());

  auto failure = scope->submit_mapped<expected_map>(expected_task(-13));
  REQUIRE(failure.has_value());
  REQUIRE(failure->wait());
  CHECK(failure->status() == handle_status::error);
  CHECK(failure->error() == scope_error{ 13 });
  CHECK_THROWS_AS(failure->value(), std::logic_error);

  auto success = scope->submit_mapped<expected_map>(expected_task(7));
  REQUIRE(success.has_value());
  REQUIRE(success->wait());
  CHECK(success->status() == handle_status::success);
  CHECK(success->value() == 7);
}

TEST_CASE("task_scope destruction stops in-flight tracked work", "[runtime][scope]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  std::optional<handle<>> tracked;

  {
    auto scope = instance.make_scope();
    REQUIRE(scope.has_value());
    auto submitted = scope->submit_tracked(wait_for_stop_task(&started, &observed));
    REQUIRE(submitted.has_value());
    tracked = std::move(*submitted);
    REQUIRE(wait_for_flag(started));
  }

  REQUIRE(tracked->wait());
  CHECK(tracked->status() == handle_status::stopped);
  CHECK(observed.load());
}
