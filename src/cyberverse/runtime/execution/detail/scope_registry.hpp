/**
 * @file scope_registry.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Scheduler-owned registry of live child scopes
 * @version 0.2
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace cyberverse {
namespace runtime {
namespace execution {
namespace detail {

/** @brief Shared state of one task_scope; defined in execution/detail/scope_state.hpp. */
struct scope_state;

/**
 * @brief Scheduler-owned registry of live child scopes.
 *
 * The registry holds weak references: ownership stays with the task_scope (and
 * any strand that keeps the state alive). A scope unregisters itself from its
 * destructor, so the registry does not grow with the number of scopes ever
 * created.
 *
 * begin_close() is the scheduler's shutdown barrier: it atomically stops
 * accepting new scopes and returns strong references to every live scope, which
 * the scheduler then cancels, closes, and joins before releasing the pool.
 * Holding the strong references during that sequence keeps the scope state
 * alive even if its owner is destroyed concurrently.
 *
 * The registry is implemented in execution/detail/scope_registry.cpp; it does
 * not depend on the full scope state definition, which lives in
 * execution/detail/scope_state.hpp.
 */
class scope_registry {
public:
  /** @brief Whether close() has begun; new scopes must be rejected. */
  [[nodiscard]] bool closing() const noexcept { return closing_.load(std::memory_order_acquire); }

  /**
   * @brief Register a live scope.
   *
   * @param state Scope state to register; must be non-null.
   * @return false when the registry is already closing.
   */
  [[nodiscard]] bool add(const std::shared_ptr<scope_state>& state);

  /**
   * @brief Remove @p state and any expired entries.
   *
   * Safe to call after begin_close(); the entry list is then empty.
   *
   * @param state Scope state being destroyed; must be non-null.
   */
  void remove(scope_state* state) noexcept;

  /**
   * @brief Enter the closing state and snapshot every live scope.
   *
   * @return Strong references to the live scopes; expired entries are dropped.
   */
  [[nodiscard]] std::vector<std::shared_ptr<scope_state>> begin_close();

private:
  /** @brief Serializes registration, removal, and the close snapshot. */
  std::mutex mutex_;

  /** @brief Weak references to every registered scope. */
  std::vector<std::weak_ptr<scope_state>> scopes_;

  /** @brief Set once by begin_close(); never cleared. */
  std::atomic<bool> closing_{ false };
};

} // namespace detail
} // namespace execution
} // namespace runtime
} // namespace cyberverse
