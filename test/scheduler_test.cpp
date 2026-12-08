#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/scheduler.hpp"

using cyberverse::runtime::execution::default_scheduler;
using cyberverse::runtime::execution::make_error_code;
using cyberverse::runtime::execution::schedule_options;
using cyberverse::runtime::execution::scheduler;
using cyberverse::runtime::execution::scheduler_errc;
using cyberverse::runtime::execution::scheduler_init_options;

namespace {

stdexec::task<int> answer_task(std::atomic<int>* executions) {
  executions->fetch_add(1);
  co_return 42;
}

} // namespace

TEST_CASE("scheduler reports lifecycle errors before init", "[runtime][scheduler]") {
  scheduler instance;

  CHECK(instance.submit(stdexec::just()) == make_error_code(scheduler_errc::not_initialized));
  CHECK(instance.close() == make_error_code(scheduler_errc::not_initialized));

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

TEST_CASE("scheduler rejects submissions after close", "[runtime][scheduler]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
  REQUIRE_FALSE(instance.close());

  CHECK(instance.submit(stdexec::just()) == make_error_code(scheduler_errc::closed));
  CHECK(instance.close().value() == 0);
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
}

static_assert(!std::is_copy_constructible_v<scheduler>);
static_assert(!std::is_copy_assignable_v<scheduler>);
static_assert(!std::is_move_constructible_v<scheduler>);
static_assert(!std::is_move_assignable_v<scheduler>);
