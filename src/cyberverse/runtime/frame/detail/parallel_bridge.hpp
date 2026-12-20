/**
 * @file parallel_bridge.hpp
 * @brief Parallel (bounded SPSC) bridge implementation
 * @version 0.1
 * @date 2026-12-20
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

#include "cyberverse/runtime/frame/bridge_types.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {
namespace detail {

/**
 * @brief Bounded single-producer/single-consumer batch transport.
 *
 * publish() is called only by the logic thread and try_acquire()/
 * wait_for_batch()/mark_applied() only by the render thread. cancel() and the
 * sequence observers are safe from any thread. The capacity counts all
 * published but unacknowledged batches, including an acquired batch whose
 * payload is being applied. A payload stays owned by the caller's
 * shared_ptr once acquired; the bridge keeps no extra payload copy.
 */
template <class Payload>
class parallel_bridge final {
public:
  /** @brief Configure the maximum number of outstanding batches. */
  explicit parallel_bridge(std::size_t max_outstanding_batches) : capacity_(max_outstanding_batches) {
    if (capacity_ == 0) {
      throw std::invalid_argument("parallel_bridge capacity must be greater than zero");
    }
  }

  ~parallel_bridge() = default;

  parallel_bridge(const parallel_bridge&) = delete;
  parallel_bridge& operator=(const parallel_bridge&) = delete;
  parallel_bridge(parallel_bridge&&) = delete;
  parallel_bridge& operator=(parallel_bridge&&) = delete;

  /**
   * @brief Publish one immutable batch, waiting for capacity when necessary.
   *
   * The returned sequence is assigned only after space is available and the
   * batch has been enqueued. Capacity covers queued and acquired-but-not-yet
   * applied batches. The wait is interrupted by cancel().
   *
   * @return The assigned sequence, or nullopt when cancelled.
   * @throws std::invalid_argument for a null payload.
   */
  std::optional<bridge_sequence> publish(std::shared_ptr<const Payload> payload) {
    if (!payload) {
      throw std::invalid_argument("parallel_bridge cannot publish a null payload");
    }

    std::unique_lock lock{ mutex_ };
    cv_.wait(lock, [this] {
      return cancelled_.load(std::memory_order_acquire) || outstanding() < capacity_;
    });
    if (cancelled_.load(std::memory_order_acquire)) {
      return std::nullopt;
    }

    const bridge_sequence sequence = published_.load(std::memory_order_relaxed) + 1;
    queue_.push_back(entry{ sequence, std::move(payload) });
    published_.store(sequence, std::memory_order_release);
    lock.unlock();
    cv_.notify_all();
    return sequence;
  }

  /**
   * @brief Take the next batch without blocking.
   *
   * @return The acquired batch, or nullopt when none is queued or the bridge
   *         is cancelled.
   * @throws std::logic_error when a previously acquired batch is still in flight.
   */
  std::optional<bridge_batch<Payload>> try_acquire() {
    std::lock_guard lock{ mutex_ };
    if (cancelled_.load(std::memory_order_acquire)) {
      return std::nullopt;
    }
    if (in_flight_sequence_ != 0) {
      throw std::logic_error("parallel_bridge already has an in-flight batch");
    }
    if (queue_.empty()) {
      return std::nullopt;
    }
    return take_front_locked();
  }

  /**
   * @brief Wait for the next batch or cancellation.
   *
   * @return The acquired batch, or nullopt when cancelled.
   * @throws std::logic_error when a previously acquired batch is still in flight.
   */
  std::optional<bridge_batch<Payload>> wait_for_batch() {
    std::unique_lock lock{ mutex_ };
    if (cancelled_.load(std::memory_order_acquire)) {
      return std::nullopt;
    }
    if (in_flight_sequence_ != 0) {
      throw std::logic_error("parallel_bridge already has an in-flight batch");
    }
    cv_.wait(lock, [this] {
      return cancelled_.load(std::memory_order_acquire) || !queue_.empty();
    });
    if (cancelled_.load(std::memory_order_acquire)) {
      return std::nullopt;
    }
    return take_front_locked();
  }

  /**
   * @brief Acknowledge the in-flight batch after render has applied it.
   *
   * @throws std::logic_error when no batch is in flight or the sequence differs.
   */
  void mark_applied(bridge_sequence sequence) {
    std::lock_guard lock{ mutex_ };
    if (in_flight_sequence_ == 0 || in_flight_sequence_ != sequence) {
      throw std::logic_error("parallel_bridge mark_applied does not match the in-flight batch");
    }
    in_flight_sequence_ = 0;
    applied_.store(sequence, std::memory_order_release);
    cv_.notify_all();
  }

  /**
   * @brief Wait until every published batch has been acknowledged or cancelled.
   *
   * @return True when applied_sequence == published_sequence; false when
   *         cancellation ended the wait before that condition.
   */
  bool wait_for_drain() {
    std::unique_lock lock{ mutex_ };
    cv_.wait(lock, [this] {
      return cancelled_.load(std::memory_order_acquire) ||
             applied_.load(std::memory_order_acquire) == published_.load(std::memory_order_acquire);
    });
    return applied_.load(std::memory_order_acquire) == published_.load(std::memory_order_acquire);
  }

  /** @brief Reject new publishes and wake every waiter; idempotent and thread-safe. */
  void cancel() noexcept {
    {
      std::lock_guard lock{ mutex_ };
      cancelled_.store(true, std::memory_order_release);
    }
    cv_.notify_all();
  }

  /** @brief Whether cancel() was called. */
  [[nodiscard]] bool cancelled() const noexcept { return cancelled_.load(std::memory_order_acquire); }

  /** @brief Sequence of the last successfully published batch. */
  [[nodiscard]] bridge_sequence published_sequence() const noexcept {
    return published_.load(std::memory_order_acquire);
  }

  /** @brief Sequence of the last fully acknowledged batch. */
  [[nodiscard]] bridge_sequence applied_sequence() const noexcept { return applied_.load(std::memory_order_acquire); }

private:
  struct entry {
    bridge_sequence sequence = 0;
    std::shared_ptr<const Payload> payload;
  };

  /** @brief Number of published but unacknowledged batches. */
  [[nodiscard]] bridge_sequence outstanding() const noexcept {
    return published_.load(std::memory_order_acquire) - applied_.load(std::memory_order_acquire);
  }

  /** @brief Move the front entry to the single in-flight slot; caller holds the mutex. */
  bridge_batch<Payload> take_front_locked() {
    entry front = std::move(queue_.front());
    queue_.pop_front();
    in_flight_sequence_ = front.sequence;
    return bridge_batch<Payload>{ front.sequence, std::move(front.payload) };
  }

  /** @brief Maximum published minus acknowledged batches. */
  std::size_t capacity_;

  /** @brief Protects the queue and in-flight sequence for the two runner roles. */
  std::mutex mutex_;

  /** @brief Wakes capacity, batch and drain waiters. */
  std::condition_variable cv_;

  /** @brief Published batches not yet acquired by the consumer. */
  std::deque<entry> queue_;

  /** @brief Sequence acquired but not yet acknowledged; zero when none. */
  bridge_sequence in_flight_sequence_ = 0;

  /** @brief Last successfully published sequence. */
  std::atomic<bridge_sequence> published_{ 0 };

  /** @brief Last fully applied sequence. */
  std::atomic<bridge_sequence> applied_{ 0 };

  /** @brief Set by cancel(); protected by mutex for CV wake ordering. */
  std::atomic<bool> cancelled_{ false };
};

} // namespace detail
} // namespace frame
} // namespace runtime
} // namespace cyberverse
