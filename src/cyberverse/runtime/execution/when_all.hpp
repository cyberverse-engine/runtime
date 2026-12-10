/**
 * @file when_all.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Runtime-sized all-of composition for homogeneous stdexec tasks
 * @version 0.1
 * @date 2026-12-09
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <atomic>
#include <cstddef>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include <stdexec/execution.hpp>

namespace cyberverse {
namespace runtime {
namespace execution {

/**
 * @brief Result type of async_when_all for one child value type.
 *
 * `void` children have no result, so the composition completes with `void`.
 * Non-void children complete with their values in child-index order.
 *
 * @tparam T Child value type.
 */
template <class T>
using when_all_result_t = std::conditional_t<std::is_void_v<T>, void, std::vector<T>>;

namespace detail {

/** @brief Placeholder value storage for a void all-of composition. */
struct when_all_no_values {};

/**
 * @brief Shared completion state for one dynamic all-of operation.
 *
 * Every child reports success by storing its value in `values[index]` (non-void
 * only), failure through `record_error()`, and cancellation through
 * `record_stopped()`. The first error wins; a stopped child marks the whole
 * composition cancelled. `cancelled` is only consulted when no error was
 * recorded, so a real failure is never masked by a sibling's cancellation.
 *
 * `error` is written under `mutex` by the first failing child and read after
 * the scope join, which provides the necessary happens-before edge.
 *
 * @tparam T Child value type.
 */
template <class T>
struct when_all_state {
  /** @brief Storage type for child results; empty for void children. */
  using values_type = std::conditional_t<std::is_void_v<T>, when_all_no_values, std::vector<std::optional<T>>>;

  /**
   * @brief Create state for @p count children.
   *
   * @param count Number of children; sizes the result slots for non-void T.
   */
  explicit when_all_state(std::size_t count) {
    if constexpr (!std::is_void_v<T>) {
      values.resize(count);
    }
  }

  /**
   * @brief Record the first failure without throwing.
   *
   * The first caller wins; later failures are dropped. The caller is
   * responsible for requesting stop on the composition scope.
   *
   * @param failure Exception reported by the failing child.
   */
  void record_error(std::exception_ptr failure) noexcept {
    if (failed.exchange(true, std::memory_order_acq_rel)) {
      return;
    }
    std::lock_guard lock(mutex);
    error = std::move(failure);
  }

  /**
   * @brief Record that a child completed with set_stopped().
   *
   * Stopped children are treated as cancellation of the whole composition
   * unless a real error was also recorded.
   */
  void record_stopped() noexcept { cancelled.store(true, std::memory_order_release); }

  /** @brief Result slots indexed by child position. */
  values_type values;

  /** @brief First failure flag, checked after the join. */
  std::atomic<bool> failed{ false };

  /** @brief A stopped child was observed. */
  std::atomic<bool> cancelled{ false };

  /** @brief Serializes the first error publication. */
  std::mutex mutex;

  /** @brief First reported failure; written once, read after the join. */
  std::exception_ptr error;
};

/**
 * @brief Start one child on @p sched and attach the completion handlers.
 *
 * The child is started through `starts_on`, so a child that completes
 * synchronously still runs on the pool instead of inside the spawn loop. The
 * resulting sender has no set_error and no set_stopped completion, which is a
 * precondition of stdexec::spawn().
 *
 * @param child Task to run.
 * @param sched Scheduler that starts the child.
 * @param state Shared completion state.
 * @param scope Scope that owns the child and propagates cancellation.
 * @param index Child position for result storage.
 * @return Spawnable sender that always completes with set_value().
 */
template <class T, stdexec::scheduler Scheduler>
[[nodiscard]] auto make_when_all_child(stdexec::task<T> child,
                                       Scheduler sched,
                                       std::shared_ptr<when_all_state<T>> state,
                                       stdexec::counting_scope& scope,
                                       std::size_t index) {
  auto started = stdexec::starts_on(sched, std::move(child));
  auto with_value = [&]() {
    if constexpr (std::is_void_v<T>) {
      return std::move(started);
    } else {
      return std::move(started) | stdexec::then([state, index](T value) {
               state->values[index].emplace(std::move(value));
             });
    }
  }();

  return std::move(with_value) | stdexec::upon_error([state, &scope](std::exception_ptr failure) noexcept {
           state->record_error(std::move(failure));
           scope.request_stop();
         }) |
         stdexec::upon_stopped([state, &scope]() noexcept {
           state->record_stopped();
           scope.request_stop();
         });
}

} // namespace detail

/**
 * @brief All-of composition over a runtime-sized set of homogeneous tasks.
 *
 * Unlike `stdexec::when_all`, the child count is chosen at run time. The
 * algorithm is lazy: creating the returned task does not start anything; the
 * first `co_await` starts every child on @p sched through `starts_on`.
 *
 * Completion rules:
 * - the composition completes only after every started child has finished, so
 *   the caller's state stays alive for the whole operation;
 * - the first child failure is rethrown after the join; the other children
 *   receive a cooperative stop request;
 * - a child that completes with `set_stopped()` marks the composition
 *   cancelled; if no child failed, the composition throws
 *   `std::system_error(std::errc::operation_canceled)`;
 * - non-void results are returned in child-index order; void children produce
 *   `void`.
 *
 * Cancellation:
 * - if @p parent is already stopped on entry, no child is started and the
 *   composition completes with `operation_canceled`;
 * - if @p parent is stopped while running, the composition scope is stopped
 *   and every child observes the token through its environment (cooperative
 *   cancellation), then the join still waits for all children.
 *
 * The returned task's environment does not need a scheduler: the join is
 * delivered on @p sched through an explicitly injected environment.
 *
 * @tparam T Child value type; must be movable when not void.
 * @param children Lazily started child tasks; consumed by the call.
 * @param sched Scheduler that runs the children and delivers the join.
 * @param parent Optional parent stop token forwarded to the children.
 * @return Task completing with the ordered child values, or with the first
 *         failure/cancellation error.
 */
template <class T>
auto async_when_all(std::vector<stdexec::task<T>> children,
                    stdexec::scheduler auto sched,
                    stdexec::inplace_stop_token parent = {}) -> stdexec::task<when_all_result_t<T>> {
  using state_type = detail::when_all_state<T>;

  auto state = std::make_shared<state_type>(children.size());

  // An already-cancelled parent must not start work that the caller has
  // abandoned. Surface cancellation through the same error channel as a child
  // failure so callers have one failure path to handle.
  if (parent.stop_requested()) {
    throw std::system_error(std::make_error_code(std::errc::operation_canceled));
  }

  stdexec::counting_scope scope;

  // Forward parent cancellation to the composition scope. The callback object
  // is declared after the scope, so it is destroyed first, and it is also reset
  // explicitly before this frame is destroyed.
  auto on_parent_stop = [&scope]() noexcept {
    scope.request_stop();
  };
  using parent_callback_type = stdexec::inplace_stop_callback<decltype(on_parent_stop)>;
  std::optional<parent_callback_type> parent_callback;
  if (parent.stop_possible()) {
    parent_callback.emplace(parent, on_parent_stop);
  }

  // Spawn every child. If spawning itself throws (for example from an
  // allocation failure), remember the failure, stop the already started
  // children, and still close/join so no child can outlive this frame.
  std::exception_ptr spawn_error;
  bool spawn_failed = false;
  for (std::size_t index = 0; index < children.size(); ++index) {
    try {
      stdexec::spawn(detail::make_when_all_child(std::move(children[index]), sched, state, scope, index),
                     scope.get_token());
    } catch (...) {
      spawn_failed = true;
      spawn_error = std::current_exception();
      scope.request_stop();
      break;
    }
  }

  scope.close();

  // join() is delivered through the environment's start scheduler, so supply
  // one explicitly instead of requiring it from the awaiting coroutine.
  auto join_env = stdexec::env{ stdexec::prop{ stdexec::get_start_scheduler, sched } };
  try {
    co_await stdexec::write_env(scope.join(), std::move(join_env));
  } catch (...) {
    if (!spawn_failed) {
      spawn_failed = true;
      spawn_error = std::current_exception();
    }
  }

  parent_callback.reset();

  if (spawn_failed) {
    std::rethrow_exception(spawn_error);
  }
  if (state->failed.load(std::memory_order_acquire)) {
    std::rethrow_exception(state->error);
  }
  // A parent stop request is authoritative even if every child happened to
  // finish successfully: the caller asked to abandon the composition, and
  // reporting success could make it publish results it no longer wants.
  if (state->cancelled.load(std::memory_order_acquire) || parent.stop_requested()) {
    throw std::system_error(std::make_error_code(std::errc::operation_canceled));
  }

  if constexpr (!std::is_void_v<T>) {
    std::vector<T> results;
    results.reserve(state->values.size());
    for (auto& value : state->values) {
      results.push_back(std::move(*value));
    }
    co_return results;
  }
}

} // namespace execution
} // namespace runtime
} // namespace cyberverse
