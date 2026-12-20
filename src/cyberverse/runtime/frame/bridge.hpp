/**
 * @file bridge.hpp
 * @brief Generic logic-to-render batch transport
 * @version 0.1
 * @date 2026-12-20
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <variant>

#include "cyberverse/runtime/frame/bridge_types.hpp"
#include "cyberverse/runtime/frame/detail/parallel_bridge.hpp"
#include "cyberverse/runtime/frame/detail/serial_bridge.hpp"
#include "cyberverse/runtime/frame/execution_mode.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {

/**
 * @brief Generic one-way batch transport between logic and render domains.
 *
 * bridge<Payload> is an independent runtime frame component. It does not own or
 * depend on a coordinator, a logic_runtime or render-core. The integration layer
 * chooses Payload, publishes complete immutable batches from the logic role and
 * applies them from the render role.
 *
 * The construction mode is fixed for the lifetime of the bridge:
 *
 * - serial uses a same-thread single slot without locks or a worker thread;
 * - parallel uses a bounded single-producer/single-consumer queue. The capacity
 *   covers both queued and acquired-but-not-yet-applied batches.
 *
 * publish() is producer-only; try_acquire()/wait_for_batch()/mark_applied() are
 * consumer-only. Sequence observers, cancel() and cancelled() are safe from any
 * thread. Calling producer or consumer operations concurrently from additional
 * threads is outside the contract. The serial bridge's wait_for_batch() is an
 * immediate try because no other thread can publish. The parallel bridge blocks
 * until a batch arrives or cancel() wakes the consumer.
 *
 * cancel() is thread-safe and idempotent. It rejects further publishes, wakes
 * producer, consumer and drain waiters, and does not drain queued batches by
 * itself. The bridge must outlive all operations and any payload reference the
 * consumer still uses.
 */
template <class Payload>
class bridge final {
public:
  /** @brief Payload carried by a batch. */
  using payload_type = Payload;

  /** @brief Acquired batch type returned to the consumer. */
  using batch_type = bridge_batch<Payload>;

  /**
   * @brief Construct the mode-specific bridge.
   *
   * @param mode Serial or parallel transport implementation; fixed afterwards.
   * @param config Capacity configuration used by the parallel implementation.
   * @throws std::invalid_argument for an unknown mode or a zero capacity.
   */
  explicit bridge(execution_mode mode, bridge_config config = {}) : impl_(make_impl(mode, config)) {}

  ~bridge() = default;

  bridge(const bridge&) = delete;
  bridge& operator=(const bridge&) = delete;
  bridge(bridge&&) = delete;
  bridge& operator=(bridge&&) = delete;

  /** @brief Execution mode configured at construction. */
  [[nodiscard]] execution_mode mode() const noexcept {
    return impl_.index() == 0 ? execution_mode::serial : execution_mode::parallel;
  }

  /**
   * @brief Publish one complete immutable payload batch.
   *
   * Producer role only. In parallel mode this blocks while published minus
   * applied has reached bridge_config::max_outstanding_batches. Serial mode
   * never blocks and rejects a second outstanding batch.
   *
   * @return The bridge-assigned sequence, or nullopt when cancelled.
   * @throws std::invalid_argument for a null payload.
   * @throws std::logic_error in serial mode when a batch is already outstanding.
   */
  std::optional<bridge_sequence> publish(std::shared_ptr<const Payload> payload) {
    return std::visit(
        [&](auto& implementation) {
          return implementation.publish(std::move(payload));
        },
        impl_);
  }

  /**
   * @brief Take the next batch without blocking.
   *
   * Consumer role only. Returns nullopt when no batch is queued or the bridge
   * was cancelled. A consumer may hold only one acquired batch until it calls
   * mark_applied().
   */
  std::optional<batch_type> try_acquire() {
    return std::visit(
        [](auto& implementation) {
          return implementation.try_acquire();
        },
        impl_);
  }

  /**
   * @brief Wait for and take the next batch.
   *
   * Consumer role only. Parallel mode blocks until a batch is published or
   * cancel() wakes the wait. Serial mode is an immediate try_acquire().
   */
  std::optional<batch_type> wait_for_batch() {
    return std::visit(
        [](auto& implementation) {
          return implementation.wait_for_batch();
        },
        impl_);
  }

  /**
   * @brief Acknowledge that the acquired batch has been fully applied.
   *
   * Consumer role only. Advances applied_sequence() and wakes producers waiting
   * for capacity. The sequence must identify the current in-flight batch.
   */
  void mark_applied(bridge_sequence sequence) {
    std::visit(
        [&](auto& implementation) {
          implementation.mark_applied(sequence);
        },
        impl_);
  }

  /**
   * @brief Wait until every published batch has been fully applied.
   *
   * Parallel mode blocks until applied_sequence() == published_sequence() or
   * until cancel() prevents further progress. Serial mode never blocks and
   * reports whether the single slot is caught up. A return value of false can
   * mean cancellation or, in serial mode, an integration error where the
   * render half has not yet applied the current batch.
   */
  bool wait_for_drain() {
    return std::visit(
        [](auto& implementation) {
          return implementation.wait_for_drain();
        },
        impl_);
  }

  /** @brief Reject new publishes and wake all waiters without draining; idempotent. */
  void cancel() noexcept {
    if (impl_.index() == 0) {
      std::get<detail::serial_bridge<Payload>>(impl_).cancel();
    } else {
      std::get<detail::parallel_bridge<Payload>>(impl_).cancel();
    }
  }

  /** @brief Whether cancel() was called. */
  [[nodiscard]] bool cancelled() const noexcept {
    return std::visit(
        [](const auto& implementation) {
          return implementation.cancelled();
        },
        impl_);
  }

  /** @brief Sequence of the last successfully published batch. */
  [[nodiscard]] bridge_sequence published_sequence() const noexcept {
    return std::visit(
        [](const auto& implementation) {
          return implementation.published_sequence();
        },
        impl_);
  }

  /** @brief Sequence of the last fully acknowledged batch. */
  [[nodiscard]] bridge_sequence applied_sequence() const noexcept {
    return std::visit(
        [](const auto& implementation) {
          return implementation.applied_sequence();
        },
        impl_);
  }

private:
  using impl_variant = std::variant<detail::serial_bridge<Payload>, detail::parallel_bridge<Payload>>;

  /** @brief Build the fixed mode-specific variant after validating configuration. */
  static impl_variant make_impl(execution_mode mode, bridge_config config) {
    if (config.max_outstanding_batches == 0) {
      throw std::invalid_argument("bridge_config::max_outstanding_batches must be greater than zero");
    }
    if (mode == execution_mode::serial) {
      return impl_variant{ std::in_place_type<detail::serial_bridge<Payload>> };
    }
    if (mode == execution_mode::parallel) {
      return impl_variant{ std::in_place_type<detail::parallel_bridge<Payload>>, config.max_outstanding_batches };
    }
    throw std::invalid_argument("bridge requires execution_mode::serial or execution_mode::parallel");
  }

  /** @brief Active serial or parallel transport implementation, fixed at construction. */
  impl_variant impl_;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
