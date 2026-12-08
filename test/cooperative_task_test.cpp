#include <catch2/catch_test_macros.hpp>

#include <coroutine>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "cyberverse/runtime/cooperative_task.hpp"

using cyberverse::runtime::cooperative_task;
using cyberverse::runtime::cooperative_task_skip;
using cyberverse::runtime::cooperative_task_violation;
using cyberverse::runtime::CooperativeTaskViolationHandler;
using cyberverse::runtime::terminate_on_violation;

namespace {

struct probe {
  int started = 0;
  int finished = 0;
  int cancelled = 0;
  int destroyed = 0;
};

struct probe_guard {
  probe* state;

  ~probe_guard() { ++state->destroyed; }
};

struct move_only {
  explicit move_only(int value) : value(value) {}
  move_only(move_only&&) noexcept = default;
  move_only& operator=(move_only&&) noexcept = default;
  move_only(const move_only&) = delete;
  move_only& operator=(const move_only&) = delete;

  int value;
};

struct recording_violation_handler {
  inline static int count = 0;
  inline static cooperative_task_violation last = cooperative_task_violation::yield_after_cancel;

  static void reset() noexcept {
    count = 0;
    last = cooperative_task_violation::yield_after_cancel;
  }

  static void on_violation(cooperative_task_violation violation) noexcept {
    ++count;
    last = violation;
  }
};

struct invalid_violation_handler {
  static void on_violation(cooperative_task_violation) {}
};

using recording_task = cooperative_task<int, recording_violation_handler>;

static_assert(CooperativeTaskViolationHandler<terminate_on_violation>);
static_assert(CooperativeTaskViolationHandler<recording_violation_handler>);
static_assert(!CooperativeTaskViolationHandler<invalid_violation_handler>);
static_assert(std::is_same_v<cooperative_task<int>, cooperative_task<int, terminate_on_violation>>);

cooperative_task<int> counting_task(int limit, probe& state) {
  ++state.started;
  probe_guard guard{ &state };

  for (int value = 0; value <= limit; ++value) {
    const bool cancelled = co_yield value;
    if (cancelled) {
      ++state.cancelled;
      co_return;
    }
  }

  ++state.finished;
}

cooperative_task<int> failing_task() {
  throw std::runtime_error("cooperative task failure");
  co_return;
}

cooperative_task<int> failing_after_yield_task() {
  co_yield 7;
  throw std::runtime_error("cooperative task failure after yield");
  co_return;
}

recording_task yield_after_cancel_task() {
  const bool cancelled = co_yield 0;
  if (cancelled) {
    co_yield 1;
  }
}

recording_task await_task() {
  co_await std::suspend_never{};
  co_return;
}

recording_task suspend_await_task() {
  co_await std::suspend_always{};
  co_return;
}

recording_task normal_cancel_task() {
  const bool cancelled = co_yield 0;
  if (cancelled) {
    co_return;
  }
}

cooperative_task<int> skip_task() {
  co_yield 0;
  co_yield cooperative_task_skip{ 1 };
  co_yield 2;
  co_return;
}

cooperative_task<int> skip_first_task() {
  co_yield cooperative_task_skip{ 7 };
  co_return;
}

cooperative_task<move_only> move_skip_task() {
  co_yield cooperative_task_skip{ move_only{ 9 } };
  co_return;
}

} // namespace

TEST_CASE("cooperative_task starts suspended and yields values", "[runtime][cooperative-task]") {
  probe state;
  auto task = cooperative_task<int>::start(counting_task, 2, state);

  CHECK(task.valid());
  CHECK_FALSE(task.done());
  CHECK(state.started == 0);

  const auto first = task.resume(nullptr);
  REQUIRE(first.has_value());
  CHECK(*first == 0);
  CHECK(state.started == 1);
  CHECK_FALSE(task.done());

  const auto second = task.resume(nullptr);
  REQUIRE(second.has_value());
  CHECK(*second == 1);
  CHECK_FALSE(task.done());
}

TEST_CASE("cooperative_task resumes until the predicate reports exhaustion", "[runtime][cooperative-task]") {
  probe state;
  auto task = cooperative_task<int>::start(counting_task, 10, state);
  int calls = 0;

  const auto value = task.resume([&calls] {
    ++calls;
    return calls == 3;
  });

  REQUIRE(value.has_value());
  CHECK(*value == 2);
  CHECK(calls == 3);
  CHECK_FALSE(task.done());
}

TEST_CASE("cooperative_task reports completion and finished cleanup", "[runtime][cooperative-task]") {
  probe state;
  auto task = cooperative_task<int>::start(counting_task, 1, state);

  CHECK_FALSE(task.resume([] {
                    return false;
                  })
                  .has_value());
  CHECK(task.done());
  CHECK(state.finished == 1);
  CHECK(state.destroyed == 1);
  CHECK_FALSE(task.resume(nullptr).has_value());
}

TEST_CASE("cooperative_task cancel resumes to co_return and destroys", "[runtime][cooperative-task]") {
  probe state;
  auto task = cooperative_task<int>::start(counting_task, 10, state);
  REQUIRE(task.resume(nullptr).has_value());

  task.cancel();

  CHECK(task.done());
  CHECK_FALSE(task.valid());
  CHECK(state.cancelled == 1);
  CHECK(state.destroyed == 1);
  CHECK(state.finished == 0);
}

TEST_CASE("cooperative_task cancel works before the first resume", "[runtime][cooperative-task]") {
  probe state;
  auto task = cooperative_task<int>::start(counting_task, 10, state);

  task.cancel();

  CHECK(task.done());
  CHECK_FALSE(task.valid());
  CHECK(state.started == 1);
  CHECK(state.cancelled == 1);
  CHECK(state.destroyed == 1);
}

TEST_CASE("cooperative_task destructor cancels a task that never resumed", "[runtime][cooperative-task]") {
  probe state;
  {
    auto task = cooperative_task<int>::start(counting_task, 10, state);
    CHECK(task.valid());
  }

  CHECK(state.started == 1);
  CHECK(state.cancelled == 1);
  CHECK(state.destroyed == 1);
}

TEST_CASE("cooperative_task destructor cancels a suspended task", "[runtime][cooperative-task]") {
  probe state;
  {
    auto task = cooperative_task<int>::start(counting_task, 10, state);
    REQUIRE(task.resume(nullptr).has_value());
  }

  CHECK(state.cancelled == 1);
  CHECK(state.destroyed == 1);
}

TEST_CASE("cooperative_task moves preserve the coroutine handle", "[runtime][cooperative-task]") {
  probe state;
  auto first = cooperative_task<int>::start(counting_task, 2, state);
  auto second = std::move(first);

  CHECK_FALSE(first.valid());
  CHECK(second.valid());
  CHECK_FALSE(first.resume(nullptr).has_value());

  const auto value = second.resume(nullptr);
  REQUIRE(value.has_value());
  CHECK(*value == 0);
}

TEST_CASE("cooperative_task move assignment cancels the previous coroutine", "[runtime][cooperative-task]") {
  probe first_state;
  probe second_state;
  auto first = cooperative_task<int>::start(counting_task, 10, first_state);
  auto second = cooperative_task<int>::start(counting_task, 10, second_state);
  REQUIRE(first.resume(nullptr).has_value());
  REQUIRE(second.resume(nullptr).has_value());

  first = std::move(second);

  CHECK(first_state.cancelled == 1);
  CHECK(first_state.destroyed == 1);
  CHECK_FALSE(second.valid());
  CHECK(first.valid());

  const auto value = first.resume(nullptr);
  REQUIRE(value.has_value());
  CHECK(*value == 1);
}

TEST_CASE("cooperative_task rethrows an exception after a yield", "[runtime][cooperative-task]") {
  auto task = cooperative_task<int>::start(failing_after_yield_task);

  const auto first = task.resume(nullptr);
  REQUIRE(first.has_value());
  CHECK(*first == 7);
  CHECK_THROWS_AS(task.resume(nullptr), std::runtime_error);
  CHECK(task.done());
}

TEST_CASE("cooperative_task rethrows coroutine exceptions", "[runtime][cooperative-task]") {
  auto task = cooperative_task<int>::start(failing_task);

  CHECK_THROWS_AS(task.resume(nullptr), std::runtime_error);
  CHECK(task.done());
  CHECK_FALSE(task.resume(nullptr).has_value());
}

TEST_CASE("cooperative_task cancel releases a completed task", "[runtime][cooperative-task]") {
  probe state;
  auto task = cooperative_task<int>::start(counting_task, 0, state);
  REQUIRE(task.resume(nullptr).has_value());
  CHECK_FALSE(task.resume(nullptr).has_value());
  CHECK(task.done());
  CHECK(task.valid());

  task.cancel();
  CHECK(task.done());
  CHECK_FALSE(task.valid());
}

TEST_CASE("cooperative_task reports a second yield after cancellation", "[runtime][cooperative-task]") {
  recording_violation_handler::reset();
  auto task = recording_task::start(yield_after_cancel_task);
  REQUIRE(task.resume(nullptr).has_value());

  task.cancel();

  CHECK(recording_violation_handler::count == 1);
  CHECK(recording_violation_handler::last == cooperative_task_violation::yield_after_cancel);
  CHECK(task.done());
  CHECK_FALSE(task.valid());
}

TEST_CASE("cooperative_task rejects all co_await calls", "[runtime][cooperative-task]") {
  recording_violation_handler::reset();
  auto task = recording_task::start(await_task);

  CHECK_FALSE(task.resume(nullptr).has_value());
  CHECK(recording_violation_handler::count == 1);
  CHECK(recording_violation_handler::last == cooperative_task_violation::await_not_allowed);
  CHECK(task.done());
}

TEST_CASE("cooperative_task rejects a suspending co_await before suspension", "[runtime][cooperative-task]") {
  recording_violation_handler::reset();
  auto task = recording_task::start(suspend_await_task);

  CHECK_FALSE(task.resume(nullptr).has_value());
  CHECK(recording_violation_handler::count == 1);
  CHECK(recording_violation_handler::last == cooperative_task_violation::await_not_allowed);
  CHECK(task.done());
}

TEST_CASE("cooperative_task_skip forces a pause regardless of predicate", "[runtime][cooperative-task]") {
  auto task = cooperative_task<int>::start(skip_task);
  int calls = 0;

  const auto skipped = task.resume([&calls] {
    ++calls;
    return false;
  });
  REQUIRE(skipped.has_value());
  CHECK(*skipped == 1);
  CHECK(calls == 1);
  CHECK_FALSE(task.done());

  const auto finished = task.resume([&calls] {
    ++calls;
    return false;
  });
  CHECK_FALSE(finished.has_value());
  CHECK(task.done());
}

TEST_CASE("cooperative_task_skip ignores a predicate that would pause", "[runtime][cooperative-task]") {
  auto task = cooperative_task<int>::start(skip_first_task);
  int calls = 0;

  const auto skipped = task.resume([&calls] {
    ++calls;
    return true;
  });
  REQUIRE(skipped.has_value());
  CHECK(*skipped == 7);
  CHECK(calls == 0);
  CHECK_FALSE(task.done());

  CHECK_FALSE(task.resume(nullptr).has_value());
  CHECK(task.done());
}

TEST_CASE("cooperative_task_skip supports move-only values", "[runtime][cooperative-task]") {
  auto task = cooperative_task<move_only>::start(move_skip_task);

  auto skipped = task.resume(nullptr);
  REQUIRE(skipped.has_value());
  CHECK(skipped->value == 9);
  CHECK_FALSE(task.done());

  CHECK_FALSE(task.resume(nullptr).has_value());
  CHECK(task.done());
}

TEST_CASE("cooperative_task normal cancellation does not report a violation", "[runtime][cooperative-task]") {
  recording_violation_handler::reset();
  auto task = recording_task::start(normal_cancel_task);
  REQUIRE(task.resume(nullptr).has_value());

  task.cancel();

  CHECK(recording_violation_handler::count == 0);
  CHECK(task.done());
  CHECK_FALSE(task.valid());
}

TEST_CASE("default cooperative_task is invalid and inert", "[runtime][cooperative-task]") {
  cooperative_task<int> task;

  CHECK_FALSE(task.valid());
  CHECK(task.done());
  CHECK_FALSE(task.resume(nullptr).has_value());
  task.cancel();
  CHECK(task.done());
}
