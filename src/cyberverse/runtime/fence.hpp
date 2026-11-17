/**
 * @file fence.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Completion fence token and timeline
 * @version 0.3
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>

namespace cyberverse {
namespace runtime {

class fence_token;

namespace detail {
struct fence_token_access;
}

/**
 * @brief State of a recorded-pass completion token.
 */
enum class fence_status {
  none,        ///< No fence configured; nothing to wait for
  unsubmitted, ///< Token created, pass not submitted
  pending,     ///< Submitted, GPU has not completed the pass
  complete,    ///< GPU completed the pass
  cancelled,   ///< Pass was discarded or cancelled
  failed,      ///< Fence acquire/signal/execute failed
};

/**
 * @brief Monotonic completed-value watermark shared by fence tokens.
 *
 * The pool updates this from its in-flight fences. A pending token is complete
 * when its submit value is less than or equal to this value.
 */
struct fence_timeline {
  std::atomic<std::uint64_t> completed{ 0 };
};

/**
 * @brief Non-blocking completion token for one recorded pass.
 *
 * Copies share the same state. A record stage receives the current pass token
 * through record_context, may store it, and can query it in a later frame.
 */
class fence_token {
public:
  fence_token();

  /** @brief Whether this token owns shared completion state. */
  [[nodiscard]] bool has_state() const noexcept;

  /** @brief Current status, resolving pending tokens against the timeline. */
  [[nodiscard]] fence_status status() const noexcept;

  /** @brief True for none/complete tokens; false for unsubmitted/pending/cancelled/failed. */
  [[nodiscard]] bool is_complete() const noexcept;

  /** @brief True for none/complete/cancelled/failed, regardless of GPU safety. */
  [[nodiscard]] bool is_terminal() const noexcept;

  /** @brief True when the pass can be safely destroyed: none/complete/cancelled. */
  [[nodiscard]] bool is_releasable() const noexcept;

  /** @brief Submit value; 0 before the pass is submitted. */
  [[nodiscard]] std::uint64_t value() const noexcept;

private:
  friend struct detail::fence_token_access;

  /** @brief Attach this token to a submitted value and its completion timeline. */
  void bind(std::shared_ptr<fence_timeline> timeline, std::uint64_t submit_value) noexcept;

  /** @brief Reset the status to the no-fence state. */
  void mark_none() noexcept;

  /** @brief Mark the pass as cancelled without waiting for the GPU. */
  void cancel() noexcept;

  /** @brief Mark the pass as failed after an acquire/execute/signal failure. */
  void fail() noexcept;

  /** @brief Cancel only if the pass was never submitted. */
  void cancel_if_unsubmitted() noexcept;

  /** @brief Shared token state; copies of a token point at the same object. */
  struct state {
    /** @brief Current lifecycle state. */
    std::atomic<fence_status> status{ fence_status::unsubmitted };

    /** @brief Submit value used to resolve pending against the timeline. */
    std::atomic<std::uint64_t> value{ 0 };

    /** @brief Completion watermark shared with the fence pool. */
    std::shared_ptr<fence_timeline> timeline;
  };

  /** @brief Shared state; null only for a moved-from token. */
  std::shared_ptr<state> state_;
};

namespace detail {

/** @brief Controlled mutation seam for fence_token lifecycle operations. */
struct fence_token_access {
  static void bind(fence_token& token, std::shared_ptr<fence_timeline> timeline, std::uint64_t submit_value) noexcept {
    token.bind(std::move(timeline), submit_value);
  }

  static void mark_none(fence_token& token) noexcept { token.mark_none(); }
  static void cancel(fence_token& token) noexcept { token.cancel(); }
  static void fail(fence_token& token) noexcept { token.fail(); }
  static void cancel_if_unsubmitted(fence_token& token) noexcept { token.cancel_if_unsubmitted(); }
};

} // namespace detail

} // namespace runtime
} // namespace cyberverse
