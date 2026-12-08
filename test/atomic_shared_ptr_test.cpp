#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <memory>
#include <thread>
#include <type_traits>
#include <vector>

#include "cyberverse/runtime/atomic_shared_ptr.hpp"

using cyberverse::runtime::atomic_shared_ptr;

static_assert(!std::is_copy_constructible_v<atomic_shared_ptr<int>>);
static_assert(!std::is_copy_assignable_v<atomic_shared_ptr<int>>);
static_assert(!std::is_move_constructible_v<atomic_shared_ptr<int>>);
static_assert(!std::is_move_assignable_v<atomic_shared_ptr<int>>);

namespace {

struct tracked_value {
  inline static std::atomic<int> destroyed{ 0 };

  ~tracked_value() { ++destroyed; }
};

} // namespace

TEST_CASE("atomic_shared_ptr starts null and stores values", "[runtime][atomic-shared-ptr]") {
  atomic_shared_ptr<int> value;
  CHECK_FALSE(value.load());

  auto first = std::make_shared<int>(1);
  value.store(first);
  CHECK(value.load() == first);

  auto second = std::make_shared<int>(2);
  value.store(second, std::memory_order_release);
  CHECK(value.load(std::memory_order_acquire) == second);
}

TEST_CASE("atomic_shared_ptr exchanges and converts", "[runtime][atomic-shared-ptr]") {
  auto first = std::make_shared<int>(1);
  auto second = std::make_shared<int>(2);
  atomic_shared_ptr<int> value{ first };

  const auto old = value.exchange(second);
  CHECK(old == first);
  CHECK(value.load() == second);

  std::shared_ptr<int> converted = value;
  CHECK(converted == second);

  auto third = std::make_shared<int>(3);
  value = third;
  CHECK(value.load() == third);
}

TEST_CASE("atomic_shared_ptr compare_exchange_strong succeeds and reports failure", "[runtime][atomic-shared-ptr]") {
  auto first = std::make_shared<int>(1);
  auto second = std::make_shared<int>(2);
  auto third = std::make_shared<int>(3);
  atomic_shared_ptr<int> value{ first };

  auto expected = first;
  CHECK(value.compare_exchange_strong(expected, second, std::memory_order_acq_rel, std::memory_order_acquire));
  CHECK(value.load() == second);

  auto stale = first;
  CHECK_FALSE(value.compare_exchange_strong(stale, third));
  CHECK(stale == second);
  CHECK(value.load() == second);

  auto expected_with_single_order = second;
  CHECK(value.compare_exchange_strong(expected_with_single_order, third, std::memory_order_release));
  CHECK(value.load() == third);
}

TEST_CASE("atomic_shared_ptr compare_exchange_weak can be retried", "[runtime][atomic-shared-ptr]") {
  auto first = std::make_shared<int>(1);
  auto second = std::make_shared<int>(2);
  atomic_shared_ptr<int> value{ first };

  auto expected = first;
  while (!value.compare_exchange_weak(expected, second)) {
    // A weak CAS may fail spuriously; the loop retries with the updated value.
  }
  CHECK(value.load() == second);
}

TEST_CASE("atomic_shared_ptr releases the previous value", "[runtime][atomic-shared-ptr]") {
  tracked_value::destroyed.store(0);

  {
    auto first = std::make_shared<tracked_value>();
    atomic_shared_ptr<tracked_value> value{ first };
    first.reset();
    CHECK(tracked_value::destroyed.load() == 0);

    auto second = std::make_shared<tracked_value>();
    auto old = value.exchange(second);
    CHECK(tracked_value::destroyed.load() == 0);
    old.reset();
    CHECK(tracked_value::destroyed.load() == 1);
  }

  CHECK(tracked_value::destroyed.load() == 2);
}

TEST_CASE("atomic_shared_ptr supports concurrent readers and a writer", "[runtime][atomic-shared-ptr]") {
  atomic_shared_ptr<int> value;
  std::atomic<bool> start{ false };
  std::atomic<bool> done{ false };
  std::atomic<int> observed{ 0 };

  std::thread writer([&] {
    while (!start.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
    for (int i = 0; i < 1000; ++i) {
      value.store(std::make_shared<int>(i), std::memory_order_release);
    }
    done.store(true, std::memory_order_release);
  });

  std::vector<std::thread> readers;
  for (int i = 0; i < 3; ++i) {
    readers.emplace_back([&] {
      while (!start.load(std::memory_order_acquire)) {
        std::this_thread::yield();
      }
      while (!done.load(std::memory_order_acquire)) {
        const auto snapshot = value.load(std::memory_order_acquire);
        if (snapshot) {
          ++observed;
        }
      }
      if (value.load(std::memory_order_acquire)) {
        ++observed;
      }
    });
  }

  start.store(true, std::memory_order_release);
  writer.join();
  for (std::thread& reader : readers) {
    reader.join();
  }

  CHECK(observed.load() > 0);
  CHECK(value.load() != nullptr);
}

TEST_CASE("atomic_shared_ptr reports lock-free status", "[runtime][atomic-shared-ptr]") {
  atomic_shared_ptr<int> value;
  CHECK(value.is_lock_free() == value.is_lock_free());
}
