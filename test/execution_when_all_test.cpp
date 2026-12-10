/**
 * @file execution_when_all_test.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Tests for the runtime-sized all-of composition
 * @version 0.1
 * @date 2026-12-09
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <exception>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <exec/static_thread_pool.hpp>
#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/when_all.hpp"

using cyberverse::runtime::execution::async_when_all;

namespace {

/** @brief Child that completes with a fixed value. */
stdexec::task<int> value_task(int value) { co_return value; }

/** @brief Child that completes with set_stopped(). */
stdexec::task<int> stopped_task() {
  co_yield stdexec::with_stopped{};
  co_return 0;
}

/** @brief Child that records its run count. */
stdexec::task<void> void_task(std::atomic<int>* started) {
  started->fetch_add(1);
  co_return;
}

/**
 * @brief Child that spins until its stop token is requested.
 *
 * `started` becomes true once the child is running so a test can request stop
 * deterministically; `observed` records that the token was actually seen.
 */
stdexec::task<int> stop_aware_task(std::atomic<bool>* started, std::atomic<bool>* observed) {
  started->store(true);
  const auto token = co_await stdexec::get_stop_token();
  while (!token.stop_requested()) {
    co_await stdexec::starts_on(stdexec::inline_scheduler{}, stdexec::just());
  }
  observed->store(true);
  co_return 0;
}

/**
 * @brief Child that records its start and finishes only after a stop request.
 *
 * It spins on the inline scheduler so the sibling failure can request stop while
 * this child is already running; the completion counter proves the join waited
 * for it.
 */
stdexec::task<int> stop_until_cancelled(int value, std::atomic<int>* started, std::atomic<int>* finished) {
  started->fetch_add(1);
  const auto token = co_await stdexec::get_stop_token();
  while (!token.stop_requested()) {
    co_await stdexec::starts_on(stdexec::inline_scheduler{}, stdexec::just());
  }
  finished->fetch_add(1);
  co_return value;
}

/**
 * @brief Child that fails only after both siblings have started.
 *
 * Waiting for the siblings removes the race where a not-yet-started sibling
 * observes the stop request from the failure and completes without running its
 * body, which would make the finished count nondeterministic.
 */
stdexec::task<int> fail_after_two_starts(std::atomic<int>* started) {
  while (started->load() < 2) {
    co_await stdexec::starts_on(stdexec::inline_scheduler{}, stdexec::just());
  }
  throw std::runtime_error("when_all child failed");
  co_return 0;
}

} // namespace

TEST_CASE("async_when_all without children completes with an empty result", "[runtime][when_all]") {
  exec::static_thread_pool pool{ 1 };

  auto [values] = stdexec::sync_wait(async_when_all(std::vector<stdexec::task<int>>{}, pool.get_scheduler())).value();
  CHECK(values.empty());
}

TEST_CASE("async_when_all preserves child order", "[runtime][when_all]") {
  exec::static_thread_pool pool{ 4 };

  std::vector<stdexec::task<int>> children;
  children.reserve(8);
  for (int index = 0; index < 8; ++index) {
    children.push_back(value_task(index * 10));
  }

  auto [values] = stdexec::sync_wait(async_when_all(std::move(children), pool.get_scheduler())).value();
  REQUIRE(values.size() == 8);
  for (int index = 0; index < 8; ++index) {
    CHECK(values[static_cast<std::size_t>(index)] == index * 10);
  }
}

TEST_CASE("async_when_all supports a single child", "[runtime][when_all]") {
  exec::static_thread_pool pool{ 1 };

  std::vector<stdexec::task<int>> children;
  children.push_back(value_task(42));

  auto [values] = stdexec::sync_wait(async_when_all(std::move(children), pool.get_scheduler())).value();
  REQUIRE(values.size() == 1);
  CHECK(values[0] == 42);
}

TEST_CASE("async_when_all rethrows the first failure after joining siblings", "[runtime][when_all]") {
  exec::static_thread_pool pool{ 4 };

  std::atomic<int> started{ 0 };
  std::atomic<int> finished{ 0 };
  std::vector<stdexec::task<int>> children;
  children.push_back(stop_until_cancelled(1, &started, &finished));
  children.push_back(fail_after_two_starts(&started));
  children.push_back(stop_until_cancelled(3, &started, &finished));

  CHECK_THROWS_AS(stdexec::sync_wait(async_when_all(std::move(children), pool.get_scheduler())), std::runtime_error);
  // The failure is rethrown only after the join, so both already-started
  // siblings observed the stop request and ran to completion.
  CHECK(started.load() == 2);
  CHECK(finished.load() == 2);
}

TEST_CASE("async_when_all reports a stopped child as cancellation", "[runtime][when_all]") {
  exec::static_thread_pool pool{ 2 };

  std::vector<stdexec::task<int>> children;
  children.push_back(value_task(1));
  children.push_back(stopped_task());

  try {
    (void)stdexec::sync_wait(async_when_all(std::move(children), pool.get_scheduler()));
    FAIL("async_when_all should report cancellation");
  } catch (const std::system_error& error) {
    CHECK(error.code() == std::errc::operation_canceled);
  }
}

TEST_CASE("async_when_all does not start children for an already stopped parent", "[runtime][when_all]") {
  exec::static_thread_pool pool{ 2 };
  stdexec::inplace_stop_source parent;
  REQUIRE(parent.request_stop());

  std::atomic<int> started{ 0 };
  std::vector<stdexec::task<void>> children;
  children.push_back(void_task(&started));
  children.push_back(void_task(&started));

  try {
    (void)stdexec::sync_wait(async_when_all(std::move(children), pool.get_scheduler(), parent.get_token()));
    FAIL("async_when_all should report cancellation");
  } catch (const std::system_error& error) {
    CHECK(error.code() == std::errc::operation_canceled);
  }
  CHECK(started.load() == 0);
}

TEST_CASE("async_when_all forwards parent cancellation to running children", "[runtime][when_all]") {
  exec::static_thread_pool pool{ 2 };
  stdexec::inplace_stop_source parent;

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  std::vector<stdexec::task<int>> children;
  children.push_back(stop_aware_task(&started, &observed));

  std::exception_ptr failure;
  std::thread runner([&] {
    try {
      (void)stdexec::sync_wait(async_when_all(std::move(children), pool.get_scheduler(), parent.get_token()));
    } catch (...) {
      failure = std::current_exception();
    }
  });

  while (!started.load()) {
    std::this_thread::yield();
  }
  REQUIRE(parent.request_stop());
  runner.join();

  REQUIRE(failure != nullptr);
  try {
    std::rethrow_exception(failure);
  } catch (const std::system_error& error) {
    CHECK(error.code() == std::errc::operation_canceled);
  }
  CHECK(observed.load());
}

TEST_CASE("async_when_all supports void children", "[runtime][when_all]") {
  exec::static_thread_pool pool{ 4 };

  std::atomic<int> started{ 0 };
  std::vector<stdexec::task<void>> children;
  for (int index = 0; index < 4; ++index) {
    children.push_back(void_task(&started));
  }

  stdexec::sync_wait(async_when_all(std::move(children), pool.get_scheduler()));
  CHECK(started.load() == 4);
}
