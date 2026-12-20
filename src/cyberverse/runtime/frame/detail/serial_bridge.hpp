/**
 * @file serial_bridge.hpp
 * @brief Serial (single-threaded, single-slot) bridge implementation
 * @version 0.1
 * @date 2026-12-20
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

#include "cyberverse/runtime/frame/bridge_types.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {
namespace detail {

/**
 * @brief Immediate single-slot batch handoff for serial execution.
 *
 * The producer and consumer operations are expected on the serial runner
 * thread in the order publish -> acquire -> mark_applied. No thread, mutex,
 * condition_variable or queue is used. cancel() and the sequence observers are
 * safe to call from other threads. At most one batch is pending or in-flight.
 * Violating the single-slot protocol throws std::logic_error.
 */
template <class Payload>
class serial_bridge final {
public:
  serial_bridge() = default;
  ~serial_bridge() = default;

  serial_bridge(const serial_bridge&) = delete;
  serial_bridge& operator=(const serial_bridge&) = delete;
  serial_bridge(serial_bridge&&) = delete;
  serial_bridge& operator=(serial_bridge&&) = delete;

  /**
   * @brief Publish one complete immutable batch when the slot is empty.
   *
   * @return The assigned sequence, or nullopt after cancel().
   * @throws std::invalid_argument for a null payload.
   * @throws std::logic_error when a batch is already pending or in flight.
   */
  std::optional<bridge_sequence> publish(std::shared_ptr<const Payload> payload) {
    if (!payload) {
      throw std::invalid_argument("serial_bridge cannot publish a null payload");
    }
    if (cancelled_.load(std::memory_order_acquire)) {
      return std::nullopt;
    }
    if (pending_ || in_flight_sequence_ != 0) {
      throw std::logic_error("serial_bridge has an outstanding batch");
    }

    const bridge_sequence sequence = published_.load(std::memory_order_relaxed) + 1;
    pending_ = std::move(payload);
    published_.store(sequence, std::memory_order_release);
    return sequence;
  }

  /**
   * @brief Take the pending batch without blocking.
   *
   * @return The acquired batch, or nullopt when no batch is pending or the
   *         bridge is cancelled.
   * @throws std::logic_error when another acquired batch is still in flight.
   */
  std::optional<bridge_batch<Payload>> try_acquire() {
    if (cancelled_.load(std::memory_order_acquire)) {
      return std::nullopt;
    }
    if (in_flight_sequence_ != 0) {
      throw std::logic_error("serial_bridge already has an in-flight batch");
    }
    if (!pending_) {
      return std::nullopt;
    }

    const bridge_sequence sequence = published_.load(std::memory_order_acquire);
    bridge_batch<Payload> batch{ sequence, std::move(pending_) };
    pending_.reset();
    in_flight_sequence_ = sequence;
    return batch;
  }

  /**
   * @brief Serial wait is an immediate try because no other thread produces data.
   */
  std::optional<bridge_batch<Payload>> wait_for_batch() { return try_acquire(); }

  /**
   * @brief Acknowledge the single in-flight batch after it has been applied.
   *
   * @throws std::logic_error when no batch is in flight or the sequence differs.
   */
  void mark_applied(bridge_sequence sequence) {
    if (in_flight_sequence_ == 0 || in_flight_sequence_ != sequence) {
      throw std::logic_error("serial_bridge mark_applied does not match the in-flight batch");
    }
    applied_.store(sequence, std::memory_order_release);
    in_flight_sequence_ = 0;
  }

  /**
   * @brief Serial drain never waits; report whether the single slot is caught up.
   *
   * A correct serial coordinator calls this only after the render half of the
   * current iteration has applied its batch, so it normally returns true. A
   * false result reports an integration error instead of blocking forever.
   */
  bool wait_for_drain() noexcept {
    return applied_.load(std::memory_order_acquire) == published_.load(std::memory_order_acquire);
  }

  /** @brief Terminal cancellation; this bridge has no internal waiters to wake. */
  void cancel() noexcept { cancelled_.store(true, std::memory_order_release); }

  /** @brief Whether cancel() was called. */
  [[nodiscard]] bool cancelled() const noexcept { return cancelled_.load(std::memory_order_acquire); }

  /** @brief Sequence of the last successfully published batch. */
  [[nodiscard]] bridge_sequence published_sequence() const noexcept {
    return published_.load(std::memory_order_acquire);
  }

  /** @brief Sequence of the last fully acknowledged batch. */
  [[nodiscard]] bridge_sequence applied_sequence() const noexcept { return applied_.load(std::memory_order_acquire); }

private:
  /** @brief Payload waiting for its single consumer take. */
  std::shared_ptr<const Payload> pending_;

  /** @brief Sequence acquired by the consumer and not yet acknowledged. */
  bridge_sequence in_flight_sequence_ = 0;

  /** @brief Last successfully published sequence. */
  std::atomic<bridge_sequence> published_{ 0 };

  /** @brief Last fully applied sequence. */
  std::atomic<bridge_sequence> applied_{ 0 };

  /** @brief Set by cancel(); read by both runner threads. */
  std::atomic<bool> cancelled_{ false };
};

} // namespace detail
} // namespace frame
} // namespace runtime
} // namespace cyberverse
