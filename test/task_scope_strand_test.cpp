/**
 * @file task_scope_strand_test.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Tests for the task_scope-owned serial strand
 * @version 0.1
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/error.hpp"
#include "cyberverse/runtime/execution/scheduler.hpp"
#include "cyberverse/runtime/execution/task_scope.hpp"

using cyberverse::runtime::execution::make_error_code;
using cyberverse::runtime::execution::scheduler;
using cyberverse::runtime::execution::scheduler_errc;
using cyberverse::runtime::execution::scheduler_init_options;
using cyberverse::runtime::execution::task_scope;

namespace {

/** @brief Polling interval for the cooperative test tasks. */
constexpr auto poll_interval = std::chrono::milliseconds{ 1 };

/** @brief Wait until the operation's stop token is requested. */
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

} // namespace

TEST_CASE("scope strand runs its submissions in order", "[runtime][scope-strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 4 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());
  auto serial = scope->make_strand();

  std::mutex mutex;
  std::vector<int> order;
  for (int index = 0; index < 4; ++index) {
    CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&, index] {
                                std::lock_guard lock(mutex);
                                order.push_back(index);
                              })));
  }

  scope->join();

  std::lock_guard lock(mutex);
  CHECK(order == std::vector<int>{ 0, 1, 2, 3 });
}

TEST_CASE("scope strand work is owned by its scope", "[runtime][scope-strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 2 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());
  auto serial = scope->make_strand();

  std::atomic<bool> completed{ false };
  CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                              std::this_thread::sleep_for(std::chrono::milliseconds{ 10 });
                              completed.store(true);
                            })));

  scope->close();
  scope->join();
  CHECK(completed.load());
}

TEST_CASE("scope strand submissions fail after the scope closes", "[runtime][scope-strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());
  auto serial = scope->make_strand();

  scope->close();
  CHECK(serial.submit(stdexec::just()) == make_error_code(scheduler_errc::closed));
  scope->join();
}

TEST_CASE("strand from a moved-from scope rejects submissions", "[runtime][scope-strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  auto scope = instance.make_scope();
  REQUIRE(scope.has_value());
  task_scope moved = std::move(*scope);

  auto serial = scope->make_strand();
  CHECK(serial.submit(stdexec::just()) == make_error_code(scheduler_errc::invalid_argument));

  CHECK_FALSE(moved.submit(stdexec::just()));
  moved.join();
}

TEST_CASE("destroying the scope cancels queued strand work", "[runtime][scope-strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };

  {
    auto scope = instance.make_scope();
    REQUIRE(scope.has_value());
    auto serial = scope->make_strand();
    CHECK_FALSE(serial.submit(wait_for_stop_task(&started, &observed)));
    while (!started.load()) {
      std::this_thread::sleep_for(poll_interval);
    }
  }

  CHECK(observed.load());
}
