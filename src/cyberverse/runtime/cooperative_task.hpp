/**
 * @file cooperative_task.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Cooperatively cancellable long-running coroutine
 * @version 0.1
 * @date 2026-12-03
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <concepts>
#include <coroutine>
#include <exception>
#include <functional>
#include <optional>

namespace cyberverse {
namespace runtime {

/** @brief Contract violations reported by cooperative_task. */
enum class cooperative_task_violation {
  /** The coroutine yielded again after acknowledging cancellation. */
  yield_after_cancel,

  /** The coroutine used co_await; only co_yield is allowed. */
  await_not_allowed,

  /** cancel() resumed the coroutine but it did not finish. */
  suspended_after_cancel,
};

/**
 * @brief Compile-time policy invoked for a cooperative task contract violation.
 *
 * A policy must provide `on_violation(violation) noexcept`. The default
 * implementation terminates. A test or embedding policy may return instead;
 * in that case the task destroys the invalid coroutine frame and becomes
 * invalid.
 */
template <typename T>
concept CooperativeTaskViolationHandler = requires(cooperative_task_violation violation) {
  { T::on_violation(violation) } noexcept -> std::same_as<void>;
};

/** @brief Default policy: an unrecoverable contract violation terminates. */
struct terminate_on_violation {
  /** @brief Terminate the process; this function does not return. */
  [[noreturn]] static void on_violation(cooperative_task_violation) noexcept { std::terminate(); }
};

/**
 * @brief Cooperatively cancellable coroutine for long-running iterative work.
 *
 * A cooperative task is intended for algorithms that must make progress across
 * frames while remaining responsive to cancellation. The coroutine yields one
 * value per iteration and checks the yield result for a cancellation request.
 *
 * Contract:
 * - Each iteration ends with `co_yield value`.
 * - `co_yield` returns `bool`: false means keep going, true means cancellation
 *   was requested and the coroutine must `co_return` immediately.
 * - `co_await` is not allowed anywhere in the coroutine body.
 * - `co_yield cooperative_task_skip{value}` forces a suspension regardless of
 *   the budget predicate; the next resume continues after that yield.
 * - After a true yield result, the coroutine must not suspend again before
 *   `co_return` (no `co_await`, another `co_yield`, or suspension during
 *   destruction). Violating this calls `std::terminate` from cancel().
 * - Long computations must be split into chunks with a `co_yield` between
 *   chunks; otherwise cancellation waits for the next yield.
 * - The predicate passed to resume() must not throw.
 * - A violation policy may observe a contract violation without terminating.
 *   If it returns, the coroutine frame is destroyed and the task becomes
 *   invalid; the default policy calls std::terminate.
 *
 * Lifetime:
 * - start() creates the coroutine suspended at initial_suspend.
 * - resume(pred) runs until the predicate requests a pause or the coroutine
 *   completes.
 * - cancel() requests cancellation, resumes the coroutine to completion, and
 *   destroys it.
 * - The destructor cancels an unfinished coroutine.
 *
 * Threading:
 * - start(), resume(), cancel(), and the queries must be called from the same
 *   thread. The coroutine itself does not provide cross-thread synchronization;
 *   a caller may add its own lock. Cross-thread cancellation still only takes
 *   effect at a yield point.
 *
 * @tparam Yield Value yielded once per iteration. It must be movable into
 * `std::optional<Yield>`.
 * @tparam ViolationHandler Policy invoked on a contract violation. It must
 * satisfy CooperativeTaskViolationHandler.
 */
/**
 * @brief Yield marker that forces a suspension regardless of the budget
 * predicate.
 *
 * It does not complete the task. resume() returns the value and the next call
 * continues after this yield.
 *
 * @tparam Yield Value yielded for this forced pause.
 */
template <typename Yield>
struct cooperative_task_skip {
  /** @brief Value returned to the caller for this forced pause. */
  Yield value;
};

/** @brief Deduction guide for cooperative_task_skip{value}. */
template <typename Yield>
cooperative_task_skip(Yield) -> cooperative_task_skip<Yield>;

template <typename Yield, CooperativeTaskViolationHandler ViolationHandler = terminate_on_violation>
class cooperative_task {
public:
  /**
   * @brief Budget predicate used by resume().
   *
   * An empty predicate pauses at every yield. A predicate that returns true
   * requests a pause at the current yield; false continues through the yield.
   * The predicate runs on the resume thread and must not throw.
   */
  using predicate_fn = std::function<bool()>;

  /** @brief Create an empty task that is already done. */
  cooperative_task() noexcept = default;

  /** @brief Cancel an unfinished task, then destroy the coroutine frame. */
  ~cooperative_task();

  /** @brief Transfer ownership of the coroutine frame. */
  cooperative_task(cooperative_task&&) noexcept;

  /** @brief Cancel and release the current task, then take @p other's frame. */
  cooperative_task& operator=(cooperative_task&&) noexcept;

  cooperative_task(const cooperative_task&) = delete;
  cooperative_task& operator=(const cooperative_task&) = delete;

  /**
   * @brief Create a coroutine task.
   *
   * @param fn Callable returning `cooperative_task<Yield>`.
   * @param args Arguments forwarded to @p fn.
   * @return A task suspended before its body starts.
   */
  template <typename Fn, typename... Args>
  static cooperative_task start(Fn fn, Args&&... args);

  /**
   * @brief Drive the coroutine until a pause point or completion.
   *
   * @param pred Budget predicate. Empty pauses at every yield.
   * @return The last yielded value before pausing, or `std::nullopt` when the
   * coroutine completed. Exceptions thrown by the coroutine are rethrown here.
   */
  std::optional<Yield> resume(predicate_fn pred);

  /**
   * @brief Request cancellation and destroy the coroutine.
   *
   * Sets the stop flag and resumes once. A coroutine that follows the contract
   * observes a true yield result and executes `co_return`. If it remains
   * suspended, the contract was violated and the process terminates.
   */
  void cancel();

  /** @brief Whether the task is empty, completed, or cancelled. */
  bool done() const noexcept;

  /** @brief Whether this object currently owns a coroutine frame. */
  bool valid() const noexcept;

  /**
   * @brief Coroutine promise type.
   *
   * Public because coroutine_traits must discover it. Construction remains
   * private to the factory/coroutine machinery.
   */
  struct promise_type;

private:
  explicit cooperative_task(std::coroutine_handle<promise_type> h) noexcept;

  /** @brief Owned coroutine frame; null after move or cancellation. */
  std::coroutine_handle<promise_type> handle_{};
};

} // namespace runtime
} // namespace cyberverse

#include "cyberverse/runtime/detail/cooperative_task_impl.hpp"
