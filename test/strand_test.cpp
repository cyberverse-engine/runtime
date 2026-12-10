#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/error.hpp"
#include "cyberverse/runtime/execution/strand.hpp"

using cyberverse::runtime::execution::make_error_code;
using cyberverse::runtime::execution::schedule_options;
using cyberverse::runtime::execution::scheduler;
using cyberverse::runtime::execution::scheduler_errc;
using cyberverse::runtime::execution::scheduler_init_options;
using cyberverse::runtime::execution::strand;

namespace {

stdexec::task<int> answer_task(std::atomic<int>* executions) {
  executions->fetch_add(1);
  co_return 42;
}

void spin_until(const std::atomic<bool>& flag) {
  while (!flag.load()) {
    std::this_thread::yield();
  }
}

/**
 * @brief Wait until the strand operation's stop token is requested.
 *
 * release lets a failing test unblock the task so close() can still finish.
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

TEST_CASE("strand is created by an initialized scheduler", "[runtime][strand]") {
  scheduler instance;

  // Before init() every scheduler function except init() and the destructor
  // throws; a strand cannot exist without a root scope.
  CHECK_THROWS_AS((void)instance.make_strand(), std::system_error);

  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
  auto serial = instance.make_strand();

  std::atomic<int> count{ 0 };
  CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                              count.fetch_add(1);
                            })));
  CHECK_FALSE(instance.close());

  CHECK(count.load() == 1);
}

TEST_CASE("strand may outlive its scheduler", "[runtime][strand]") {
  auto instance = std::make_unique<scheduler>();
  REQUIRE_FALSE(instance->init(scheduler_init_options{ 1 }));
  auto serial = instance->make_strand();

  std::atomic<int> count{ 0 };
  CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                              count.fetch_add(1);
                            })));
  REQUIRE_FALSE(instance->close());
  CHECK(count.load() == 1);

  // The strand keeps the root scope state alive; after the scheduler is gone,
  // submissions are rejected and never touch the released pool.
  instance.reset();
  CHECK(serial.submit(stdexec::just()) == make_error_code(scheduler_errc::closed));
}

TEST_CASE("strand executes submissions in order", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 4 }));
  auto serial = instance.make_strand();

  std::mutex mutex;
  std::vector<int> order;
  std::atomic<int> in_flight{ 0 };
  std::atomic<int> overlaps{ 0 };

  constexpr int task_count = 64;
  for (int i = 0; i < task_count; ++i) {
    CHECK_FALSE(serial.submit(stdexec::just(i) | stdexec::then([&](int value) {
                                if (in_flight.fetch_add(1) != 0) {
                                  overlaps.fetch_add(1);
                                }
                                {
                                  std::lock_guard lock(mutex);
                                  order.push_back(value);
                                }
                                std::this_thread::sleep_for(std::chrono::microseconds{ 100 });
                                in_flight.fetch_sub(1);
                              })));
  }

  CHECK_FALSE(instance.close());

  REQUIRE(order.size() == static_cast<std::size_t>(task_count));
  for (int i = 0; i < task_count; ++i) {
    CHECK(order[static_cast<std::size_t>(i)] == i);
  }
  CHECK(overlaps.load() == 0);
}

TEST_CASE("strand serializes tasks across pool workers", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 4 }));
  auto serial = instance.make_strand();

  std::atomic<int> in_flight{ 0 };
  std::atomic<int> overlaps{ 0 };
  std::atomic<int> executions{ 0 };

  for (int i = 0; i < 32; ++i) {
    CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                                if (in_flight.fetch_add(1) != 0) {
                                  overlaps.fetch_add(1);
                                }
                                std::this_thread::sleep_for(std::chrono::milliseconds{ 1 });
                                in_flight.fetch_sub(1);
                                executions.fetch_add(1);
                              })));
  }

  CHECK_FALSE(instance.close());
  CHECK(executions.load() == 32);
  CHECK(overlaps.load() == 0);
}

TEST_CASE("strand consumes value error and stopped completions", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 2 }));
  auto serial = instance.make_strand();

  std::mutex mutex;
  std::vector<int> order;
  std::atomic<int> executions{ 0 };

  CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                              std::lock_guard lock(mutex);
                              order.push_back(1);
                            })));
  CHECK_FALSE(serial.submit(answer_task(&executions)));
  CHECK_FALSE(serial.submit(stdexec::just_error(std::make_exception_ptr(std::runtime_error("strand")))));
  CHECK_FALSE(serial.submit(stdexec::just_stopped()));
  CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                              std::lock_guard lock(mutex);
                              order.push_back(2);
                            })));

  CHECK_FALSE(instance.close());

  CHECK(executions.load() == 1);
  REQUIRE(order.size() == 2);
  CHECK(order[0] == 1);
  CHECK(order[1] == 2);
}

TEST_CASE("strand consumes multi-value completions", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 2 }));
  auto serial = instance.make_strand();

  std::atomic<int> total{ 0 };
  CHECK_FALSE(serial.submit(stdexec::just(1, 2, 3) | stdexec::then([&](int a, int b, int c) {
                              total.fetch_add(a + b + c);
                            })));
  CHECK_FALSE(instance.close());

  CHECK(total.load() == 6);
}

TEST_CASE("scheduler close waits for queued strand work", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
  auto serial = instance.make_strand();

  std::atomic<bool> started{ false };
  std::atomic<bool> released{ false };
  std::atomic<bool> close_finished{ false };
  std::atomic<int> queued_executions{ 0 };
  std::error_code close_result;

  CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                              started.store(true);
                              while (!released.load()) {
                                std::this_thread::yield();
                              }
                            })));
  spin_until(started);

  for (int i = 0; i < 3; ++i) {
    CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                                queued_executions.fetch_add(1);
                              })));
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
  CHECK(queued_executions.load() == 3);
}

TEST_CASE("scheduler close cancels strand work and advances the chain", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
  auto serial = instance.make_strand();

  std::atomic<bool> started{ false };
  std::atomic<bool> observed{ false };
  std::atomic<bool> release{ false };
  std::atomic<bool> ran_after{ false };

  CHECK_FALSE(serial.submit(wait_for_stop_task(&started, &observed, &release)));
  CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                              ran_after.store(true);
                            })));
  spin_until(started);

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
  CHECK(ran_after.load());
}

TEST_CASE("strand rejects submissions after scheduler close", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
  auto serial = instance.make_strand();
  REQUIRE_FALSE(instance.close());

  std::atomic<int> executions{ 0 };
  CHECK(serial.submit(stdexec::just() | stdexec::then([&] {
                        executions.fetch_add(1);
                      })) == make_error_code(scheduler_errc::closed));
  CHECK(executions.load() == 0);
}

TEST_CASE("strand accepts concurrent submissions", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 4 }));
  auto serial = instance.make_strand();

  constexpr int submitter_count = 4;
  constexpr int per_submitter = 16;
  std::atomic<int> in_flight{ 0 };
  std::atomic<int> overlaps{ 0 };
  std::atomic<int> submit_errors{ 0 };
  std::atomic<int> total{ 0 };

  std::mutex mutex;
  std::vector<std::pair<int, int>> order;
  order.reserve(static_cast<std::size_t>(submitter_count * per_submitter));

  std::vector<std::thread> submitters;
  submitters.reserve(submitter_count);
  for (int submitter = 0; submitter < submitter_count; ++submitter) {
    submitters.emplace_back([&, submitter] {
      for (int sequence = 0; sequence < per_submitter; ++sequence) {
        const std::error_code result =
            serial.submit(stdexec::just(submitter, sequence) | stdexec::then([&](int id, int index) {
                            if (in_flight.fetch_add(1) != 0) {
                              overlaps.fetch_add(1);
                            }
                            {
                              std::lock_guard lock(mutex);
                              order.emplace_back(id, index);
                            }
                            std::this_thread::sleep_for(std::chrono::microseconds{ 100 });
                            in_flight.fetch_sub(1);
                            total.fetch_add(1);
                          }));
        if (result) {
          submit_errors.fetch_add(1);
        }
      }
    });
  }
  for (auto& submitter : submitters) {
    submitter.join();
  }

  CHECK_FALSE(instance.close());

  CHECK(submit_errors.load() == 0);
  CHECK(total.load() == submitter_count * per_submitter);
  CHECK(overlaps.load() == 0);
  CHECK(order.size() == static_cast<std::size_t>(submitter_count * per_submitter));

  // Concurrent submitters only observe the strand lock order, but each
  // submitter's own sequence must stay in program order.
  std::vector<int> last_sequence(static_cast<std::size_t>(submitter_count), -1);
  for (const auto& [id, index] : order) {
    CHECK(last_sequence[static_cast<std::size_t>(id)] + 1 == index);
    last_sequence[static_cast<std::size_t>(id)] = index;
  }
}

TEST_CASE("strand supports nested submission from its own task", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 2 }));
  auto serial = instance.make_strand();

  std::mutex mutex;
  std::vector<char> order;
  std::atomic<bool> can_submit_nested{ false };
  std::atomic<int> nested_result{ -1 };

  CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                              {
                                std::lock_guard lock(mutex);
                                order.push_back('A');
                              }
                              spin_until(can_submit_nested);
                              const std::error_code result = serial.submit(stdexec::just() | stdexec::then([&] {
                                                                             std::lock_guard lock(mutex);
                                                                             order.push_back('B');
                                                                           }));
                              nested_result.store(result.value());
                            })));
  CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                              std::lock_guard lock(mutex);
                              order.push_back('C');
                            })));

  can_submit_nested.store(true);

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 2 };
  while (nested_result.load() < 0 && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }

  CHECK_FALSE(instance.close());

  CHECK(nested_result.load() == 0);
  REQUIRE(order.size() == 3);
  CHECK(order[0] == 'A');
  CHECK(order[1] == 'C');
  CHECK(order[2] == 'B');
}

TEST_CASE("strands keep independent submission chains", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 4 }));
  auto first = instance.make_strand();
  auto second = instance.make_strand();

  std::mutex mutex;
  std::vector<int> first_order;
  std::vector<int> second_order;

  for (int i = 0; i < 16; ++i) {
    CHECK_FALSE(first.submit(stdexec::just(i) | stdexec::then([&](int value) {
                               std::lock_guard lock(mutex);
                               first_order.push_back(value);
                             })));
    CHECK_FALSE(second.submit(stdexec::just(i) | stdexec::then([&](int value) {
                                std::lock_guard lock(mutex);
                                second_order.push_back(value);
                              })));
  }

  CHECK_FALSE(instance.close());

  REQUIRE(first_order.size() == 16);
  REQUIRE(second_order.size() == 16);
  for (int i = 0; i < 16; ++i) {
    CHECK(first_order[static_cast<std::size_t>(i)] == i);
    CHECK(second_order[static_cast<std::size_t>(i)] == i);
  }
}

TEST_CASE("strand destruction does not cancel submitted tasks", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));

  std::atomic<bool> started{ false };
  std::atomic<bool> released{ false };
  std::atomic<int> queued_executions{ 0 };

  {
    auto serial = instance.make_strand();
    CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                                started.store(true);
                                while (!released.load()) {
                                  std::this_thread::yield();
                                }
                              })));
    spin_until(started);

    for (int i = 0; i < 2; ++i) {
      CHECK_FALSE(serial.submit(stdexec::just() | stdexec::then([&] {
                                  queued_executions.fetch_add(1);
                                })));
    }
  }

  released.store(true);
  CHECK_FALSE(instance.close());

  CHECK(queued_executions.load() == 2);
}

TEST_CASE("strand keeps order with a single worker", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
  auto serial = instance.make_strand();

  std::mutex mutex;
  std::vector<int> order;
  constexpr int task_count = 16;
  for (int i = 0; i < task_count; ++i) {
    CHECK_FALSE(serial.submit(stdexec::just(i) | stdexec::then([&](int value) {
                                std::lock_guard lock(mutex);
                                order.push_back(value);
                              })));
  }
  CHECK_FALSE(instance.close());

  REQUIRE(order.size() == static_cast<std::size_t>(task_count));
  for (int i = 0; i < task_count; ++i) {
    CHECK(order[static_cast<std::size_t>(i)] == i);
  }
}

TEST_CASE("strand handles a large backlog", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 4 }));
  auto serial = instance.make_strand();

  constexpr int task_count = 5000;
  std::atomic<int> last_seen{ 0 };
  std::atomic<int> order_errors{ 0 };

  for (int i = 0; i < task_count; ++i) {
    CHECK_FALSE(serial.submit(stdexec::just(i) | stdexec::then([&](int value) {
                                if (last_seen.fetch_add(1) != value) {
                                  order_errors.fetch_add(1);
                                }
                              })));
  }

  CHECK_FALSE(instance.close());

  CHECK(last_seen.load() == task_count);
  CHECK(order_errors.load() == 0);
}

TEST_CASE("strand accepts reserved scheduling options", "[runtime][strand]") {
  scheduler instance;
  REQUIRE_FALSE(instance.init(scheduler_init_options{ 1 }));
  auto serial = instance.make_strand();

  CHECK_FALSE(serial.submit(stdexec::just(), schedule_options{}));
  CHECK_FALSE(instance.close());
}

static_assert(!std::is_default_constructible_v<strand>);
static_assert(!std::is_constructible_v<strand, scheduler&>);
static_assert(!std::is_copy_constructible_v<strand>);
static_assert(!std::is_copy_assignable_v<strand>);
static_assert(!std::is_move_constructible_v<strand>);
static_assert(!std::is_move_assignable_v<strand>);
static_assert(std::is_same_v<decltype(std::declval<scheduler&>().make_strand()), strand>);
static_assert(std::is_same_v<decltype(std::declval<strand&>().submit(stdexec::just())), std::error_code>);
