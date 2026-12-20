#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

#include "cyberverse/runtime/frame/bridge.hpp"

using cyberverse::runtime::frame::bridge;
using cyberverse::runtime::frame::bridge_batch;
using cyberverse::runtime::frame::bridge_config;
using cyberverse::runtime::frame::bridge_sequence;
using cyberverse::runtime::frame::execution_mode;

namespace {

struct test_payload {
  int value = 0;
};

std::shared_ptr<const test_payload> make_payload(int value) {
  return std::make_shared<test_payload>(test_payload{ value });
}

} // namespace

TEST_CASE("bridge serial mode uses a single-slot publish acquire apply sequence", "[runtime][bridge]") {
  bridge<test_payload> transport{ execution_mode::serial };

  CHECK(transport.mode() == execution_mode::serial);
  CHECK(transport.published_sequence() == 0);
  CHECK(transport.applied_sequence() == 0);
  CHECK_FALSE(transport.cancelled());

  auto first = transport.publish(make_payload(42));
  REQUIRE(first.has_value());
  CHECK(*first == 1);
  CHECK(transport.published_sequence() == 1);
  CHECK(transport.applied_sequence() == 0);
  CHECK_FALSE(transport.wait_for_drain());

  CHECK_THROWS_AS(transport.publish(make_payload(43)), std::logic_error);

  auto acquired = transport.try_acquire();
  REQUIRE(acquired.has_value());
  CHECK(acquired->sequence == 1);
  CHECK(acquired->payload->value == 42);
  CHECK_THROWS_AS(transport.try_acquire(), std::logic_error);
  CHECK_THROWS_AS(transport.wait_for_batch(), std::logic_error);
  CHECK_THROWS_AS(transport.mark_applied(2), std::logic_error);

  transport.mark_applied(*first);
  CHECK(transport.applied_sequence() == 1);
  CHECK(transport.wait_for_drain());
  CHECK_FALSE(transport.try_acquire().has_value());

  auto second = transport.publish(make_payload(7));
  REQUIRE(second.has_value());
  CHECK(*second == 2);
  auto second_batch = transport.wait_for_batch();
  REQUIRE(second_batch.has_value());
  CHECK(second_batch->sequence == 2);
  CHECK(second_batch->payload->value == 7);
  transport.mark_applied(*second);
  CHECK(transport.wait_for_drain());

  CHECK_THROWS_AS(transport.publish(nullptr), std::invalid_argument);
  transport.cancel();
  transport.cancel();
  CHECK(transport.cancelled());
  CHECK_FALSE(transport.publish(make_payload(9)).has_value());
  CHECK_FALSE(transport.try_acquire().has_value());
  CHECK(transport.published_sequence() == 2);
  CHECK(transport.applied_sequence() == 2);
}

TEST_CASE("bridge rejects invalid configuration and null payloads", "[runtime][bridge]") {
  CHECK_THROWS_AS((bridge<test_payload>{ execution_mode::parallel, bridge_config{ 0 } }), std::invalid_argument);
  CHECK_THROWS_AS((bridge<test_payload>{ execution_mode::serial, bridge_config{ 0 } }), std::invalid_argument);

  bridge<test_payload> serial{ execution_mode::serial };
  CHECK_THROWS_AS(serial.publish(nullptr), std::invalid_argument);

  bridge<test_payload> parallel{ execution_mode::parallel };
  CHECK_THROWS_AS(parallel.publish(nullptr), std::invalid_argument);
}

TEST_CASE("bridge parallel mode preserves order until mark_applied advances the watermark", "[runtime][bridge]") {
  bridge<test_payload> transport{ execution_mode::parallel, bridge_config{ .max_outstanding_batches = 2 } };

  auto first = transport.publish(make_payload(10));
  auto second = transport.publish(make_payload(20));
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  CHECK(*first == 1);
  CHECK(*second == 2);
  CHECK(transport.published_sequence() == 2);
  CHECK(transport.applied_sequence() == 0);

  auto first_batch = transport.try_acquire();
  REQUIRE(first_batch.has_value());
  CHECK(first_batch->sequence == 1);
  CHECK(first_batch->payload->value == 10);
  CHECK(transport.applied_sequence() == 0);
  CHECK_THROWS_AS(transport.try_acquire(), std::logic_error);

  transport.mark_applied(*first);
  CHECK(transport.applied_sequence() == 1);

  auto second_batch = transport.wait_for_batch();
  REQUIRE(second_batch.has_value());
  CHECK(second_batch->sequence == 2);
  CHECK(second_batch->payload->value == 20);
  transport.mark_applied(*second);
  CHECK(transport.applied_sequence() == 2);
  CHECK(transport.wait_for_drain());
  CHECK_FALSE(transport.try_acquire().has_value());
  CHECK(transport.published_sequence() == 2);
}

TEST_CASE("bridge parallel capacity includes an acquired batch until mark_applied", "[runtime][bridge]") {
  bridge<test_payload> transport{ execution_mode::parallel, bridge_config{ .max_outstanding_batches = 1 } };

  auto first = transport.publish(make_payload(1));
  REQUIRE(first.has_value());
  auto first_batch = transport.try_acquire();
  REQUIRE(first_batch.has_value());

  std::promise<void> publisher_started;
  std::promise<std::optional<bridge_sequence>> publish_result;
  auto publish_future = publish_result.get_future();
  std::thread publisher([&] {
    publisher_started.set_value();
    publish_result.set_value(transport.publish(make_payload(2)));
  });
  publisher_started.get_future().wait();

  const auto while_in_flight = publish_future.wait_for(std::chrono::milliseconds{ 100 });
  CHECK(while_in_flight == std::future_status::timeout);
  CHECK(transport.published_sequence() == 1);
  if (while_in_flight == std::future_status::timeout) {
    transport.mark_applied(*first);
  } else {
    transport.cancel();
  }

  if (publish_future.wait_for(std::chrono::seconds{ 5 }) != std::future_status::ready) {
    transport.cancel();
    publisher.join();
    FAIL("publish did not resume after capacity was released");
  }
  auto second = publish_future.get();
  publisher.join();

  REQUIRE(second.has_value());
  CHECK(*second == 2);
  auto second_batch = transport.wait_for_batch();
  REQUIRE(second_batch.has_value());
  CHECK(second_batch->payload->value == 2);
  transport.mark_applied(*second);
  CHECK(transport.wait_for_drain());
}

TEST_CASE("bridge parallel wait_for_batch wakes when a batch is published", "[runtime][bridge]") {
  bridge<test_payload> transport{ execution_mode::parallel };

  std::promise<void> waiter_started;
  std::promise<std::optional<bridge_batch<test_payload>>> wait_result;
  auto wait_future = wait_result.get_future();
  std::thread waiter([&] {
    waiter_started.set_value();
    auto batch = transport.wait_for_batch();
    if (batch) {
      transport.mark_applied(batch->sequence);
    }
    wait_result.set_value(std::move(batch));
  });
  waiter_started.get_future().wait();

  CHECK(wait_future.wait_for(std::chrono::milliseconds{ 100 }) == std::future_status::timeout);
  auto sequence = transport.publish(make_payload(5));
  REQUIRE(sequence.has_value());

  if (wait_future.wait_for(std::chrono::seconds{ 5 }) != std::future_status::ready) {
    transport.cancel();
    waiter.join();
    FAIL("wait_for_batch did not wake after publish");
  }
  auto batch = wait_future.get();
  waiter.join();

  REQUIRE(batch.has_value());
  CHECK(batch->sequence == *sequence);
  CHECK(batch->payload->value == 5);
  CHECK(transport.applied_sequence() == *sequence);
  CHECK(transport.wait_for_drain());
}

TEST_CASE("bridge cancel wakes a blocked wait_for_batch without draining queued batches", "[runtime][bridge]") {
  bridge<test_payload> transport{ execution_mode::parallel, bridge_config{ .max_outstanding_batches = 2 } };

  std::promise<void> waiter_started;
  std::promise<std::optional<bridge_batch<test_payload>>> wait_result;
  auto wait_future = wait_result.get_future();
  std::thread waiter([&] {
    waiter_started.set_value();
    wait_result.set_value(transport.wait_for_batch());
  });
  waiter_started.get_future().wait();
  CHECK(wait_future.wait_for(std::chrono::milliseconds{ 50 }) == std::future_status::timeout);

  transport.cancel();
  if (wait_future.wait_for(std::chrono::seconds{ 5 }) != std::future_status::ready) {
    waiter.join();
    FAIL("cancel did not wake wait_for_batch");
  }
  waiter.join();
  CHECK(transport.cancelled());
  CHECK_FALSE(wait_future.get().has_value());
  CHECK_FALSE(transport.publish(make_payload(1)).has_value());

  // Queued, unacquired batches remain owned by the bridge but are no longer
  // handed to the consumer after cancellation.
  auto transport2 = bridge<test_payload>{ execution_mode::parallel, bridge_config{ .max_outstanding_batches = 2 } };
  REQUIRE(transport2.publish(make_payload(10)).has_value());
  REQUIRE(transport2.publish(make_payload(20)).has_value());
  transport2.cancel();
  CHECK_FALSE(transport2.try_acquire().has_value());
  CHECK_FALSE(transport2.wait_for_drain());
  CHECK(transport2.published_sequence() == 2);
  CHECK(transport2.applied_sequence() == 0);
}

TEST_CASE("bridge cancel releases a producer waiting for capacity", "[runtime][bridge]") {
  bridge<test_payload> transport{ execution_mode::parallel, bridge_config{ .max_outstanding_batches = 1 } };

  auto first = transport.publish(make_payload(1));
  REQUIRE(first.has_value());
  auto first_batch = transport.try_acquire();
  REQUIRE(first_batch.has_value());

  std::promise<void> publisher_started;
  std::promise<std::optional<bridge_sequence>> publish_result;
  auto publish_future = publish_result.get_future();
  std::thread publisher([&] {
    publisher_started.set_value();
    publish_result.set_value(transport.publish(make_payload(2)));
  });
  publisher_started.get_future().wait();
  CHECK(publish_future.wait_for(std::chrono::milliseconds{ 100 }) == std::future_status::timeout);

  transport.cancel();
  if (publish_future.wait_for(std::chrono::seconds{ 5 }) != std::future_status::ready) {
    publisher.join();
    FAIL("cancel did not wake publish waiting for capacity");
  }
  auto result = publish_future.get();
  publisher.join();

  CHECK_FALSE(result.has_value());
  CHECK(transport.cancelled());
  CHECK(transport.published_sequence() == 1);
}

TEST_CASE("bridge cancel wakes a drain wait without consuming the queued batch", "[runtime][bridge]") {
  bridge<test_payload> transport{ execution_mode::parallel, bridge_config{ .max_outstanding_batches = 1 } };

  auto first = transport.publish(make_payload(1));
  REQUIRE(first.has_value());

  std::promise<void> waiter_started;
  std::promise<bool> drain_result;
  auto drain_future = drain_result.get_future();
  std::thread waiter([&] {
    waiter_started.set_value();
    drain_result.set_value(transport.wait_for_drain());
  });
  waiter_started.get_future().wait();
  CHECK(drain_future.wait_for(std::chrono::milliseconds{ 100 }) == std::future_status::timeout);

  transport.cancel();
  if (drain_future.wait_for(std::chrono::seconds{ 5 }) != std::future_status::ready) {
    waiter.join();
    FAIL("cancel did not wake wait_for_drain");
  }
  auto drained = drain_future.get();
  waiter.join();

  CHECK_FALSE(drained);
  CHECK(transport.applied_sequence() == 0);
  CHECK_FALSE(transport.try_acquire().has_value());
}
