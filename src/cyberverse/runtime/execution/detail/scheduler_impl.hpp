/**
 * @file scheduler_impl.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Internal lifecycle and submission implementation for scheduler
 * @version 0.4
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <system_error>
#include <utility>

#include <exec/static_thread_pool.hpp>
#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/detail/scope_state.hpp"
#include "cyberverse/runtime/execution/detail/submit_core.hpp"
#include "cyberverse/runtime/execution/error.hpp"
#include "cyberverse/runtime/execution/handle.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {
namespace detail {

/**
 * @brief Lifecycle, worker pool, and completion tracking for scheduler.
 *
 * The scheduler public header includes this file after defining
 * schedule_options. The error symbols come from execution/error.hpp, which this
 * header includes directly. This header is an implementation detail and is not
 * intended to be included directly.
 */
class scheduler_impl {
public:
  scheduler_impl() : registry_(std::make_shared<scope_registry>()) {}
  scheduler_impl(const scheduler_impl&) = delete;
  scheduler_impl& operator=(const scheduler_impl&) = delete;
  scheduler_impl(scheduler_impl&&) = delete;
  scheduler_impl& operator=(scheduler_impl&&) = delete;
  ~scheduler_impl() = default;

  /** @brief Initialize the pool and counting scope. */
  std::error_code init(scheduler_init_options options);

  /** @brief Request global stop, drain submitted work, and destroy the pool. */
  std::error_code close();

  /**
   * @brief Throw when the scheduler has not been initialized.
   *
   * Every public scheduler entry point except init() and the destructor calls
   * this first, so calling into an uninitialized scheduler is a programming
   * error rather than a returned error code.
   *
   * @throws std::system_error carrying scheduler_errc::not_initialized.
   */
  void require_initialized();

  /**
   * @brief Root scope created by init().
   *
   * The root is registered in the scope registry exactly like a child scope, so
   * close() cancels and joins it through the same path. It stays alive until the
   * scheduler is destroyed, which keeps post-close submissions returning
   * `closed` and lets strands outlive the scheduler object.
   *
   * @return Shared root scope state.
   * @throws std::system_error carrying scheduler_errc::not_initialized before
   *         a successful init().
   */
  [[nodiscard]] std::shared_ptr<scope_state> root();

  /**
   * @brief Close during destruction without throwing.
   *
   * No-op when init() was never called; otherwise runs close() and swallows its
   * errors, because a destructor must not throw.
   */
  void close_if_initialized() noexcept;

  /**
   * @brief Create a child scope bound to the pool, if it is available.
   *
   * Registers the new scope in the scheduler-owned scope registry, so close()
   * can cancel and join it before the pool is destroyed. The scope is not
   * registered when the scheduler is not initialized or is closing.
   *
   * @return Child scope state, or null when the pool is unavailable.
   */
  [[nodiscard]] std::shared_ptr<scope_state> make_scope_state();

private:
  /** @brief Scheduler lifecycle. */
  enum class state {
    uninitialized,
    initialized,
    closing,
    closed,
  };

  /** @brief Serializes init, close, and submission association. */
  std::mutex mutex_;

  /** @brief Wakes concurrent close callers. */
  std::condition_variable close_condition_;

  /** @brief Current lifecycle state. */
  state state_ = state::uninitialized;

  /** @brief Error returned by the first close call. */
  std::error_code close_error_;

  /** @brief Worker pool; non-null only while initialized or closing. */
  std::unique_ptr<exec::static_thread_pool> pool_;

  /**
   * @brief Root scope created by init() and registered in the registry.
   *
   * All public submission and strand operations forward to this scope. close()
   * treats it like any other registered scope, so the scheduler has no separate
   * drain path.
   */
  std::shared_ptr<scope_state> root_;

  /**
   * @brief Registry of live child scopes created by make_scope().
   *
   * Shared with every scope_state, which keeps it alive for a scope that
   * outlives the scheduler. close() uses it to cancel and join child scopes
   * before the pool is released; the member itself may be destroyed before the
   * pool because the surviving scope states hold their own references.
   */
  std::shared_ptr<scope_registry> registry_;
};

} // namespace detail
} // namespace execution
} // namespace runtime
} // namespace cyberverse
