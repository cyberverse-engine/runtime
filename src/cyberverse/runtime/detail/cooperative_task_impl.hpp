/**
 * @file cooperative_task_impl.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Cooperative task coroutine implementation
 * @version 0.1
 * @date 2026-12-03
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include "cyberverse/runtime/cooperative_task.hpp"

#include <atomic>
#include <exception>
#include <utility>

namespace cyberverse {
namespace runtime {
namespace detail {

/**
 * @brief Internal exception used to unwind a coroutine after a handler chose
 * to recover from a contract violation.
 *
 * The exception is caught by promise_type::unhandled_exception() and is never
 * exposed as a public API.
 */
struct cooperative_task_contract_violation {};

} // namespace detail

template <typename Yield, CooperativeTaskViolationHandler ViolationHandler>
struct cooperative_task<Yield, ViolationHandler>::promise_type {
  /** @brief Most recent value produced by co_yield for resume() to return. */
  std::optional<Yield> yielded;

  /** @brief Budget predicate active for the current resume() call. */
  predicate_fn pred;

  /** @brief Set by cancel(); observed by yield_value without resuming twice. */
  std::atomic<bool> stop{ false };

  /** @brief First exception thrown by the coroutine body, rethrown by resume(). */
  std::exception_ptr exception;

  /** @brief True after the coroutine observed a true cancellation yield result. */
  bool cancellation_acknowledged = false;

  /** @brief Set when a policy allowed recovery from a contract violation. */
  bool contract_violation = false;

  // Suspend before the body so the caller can choose the first predicate.
  std::suspend_always initial_suspend() noexcept { return {}; }
  std::suspend_always final_suspend() noexcept { return {}; }

  /**
   * @brief Report a violation and unwind the coroutine.
   *
   * The default policy terminates. A policy that returns is followed by an
   * internal exception so the coroutine reaches unhandled_exception() and can
   * be destroyed by cancel().
   */
  [[noreturn]] void report_violation(cooperative_task_violation violation) {
    contract_violation = true;
    ViolationHandler::on_violation(violation);
    throw detail::cooperative_task_contract_violation{};
  }

  /** @brief Common awaiter for normal and forced cooperative yields. */
  struct yield_awaiter {
    promise_type* p;
    bool force;

    // Normal yield suspends only on cancellation or a true predicate. A skip
    // yield always suspends unless cancellation has already been requested.
    bool await_ready() const noexcept {
      if (p->stop.load(std::memory_order_acquire))
        return true;
      if (force)
        return false;
      if (!p->pred)
        return false;
      return !p->pred();
    }
    void await_suspend(std::coroutine_handle<>) noexcept {}

    // The co_yield expression evaluates to the cancellation request.
    bool await_resume() noexcept {
      const bool cancelled = p->stop.load(std::memory_order_acquire);
      if (cancelled) {
        p->cancellation_acknowledged = true;
      }
      return cancelled;
    }
  };

  // Awaiter returned by co_yield; the await_resume result is the cancellation
  // check exposed to the coroutine.
  auto yield_value(Yield v) {
    if (cancellation_acknowledged) {
      report_violation(cooperative_task_violation::yield_after_cancel);
    }

    yielded = std::move(v);
    return yield_awaiter{ this, false };
  }

  /** @brief Forced yield used by cooperative_task_skip. */
  auto yield_value(cooperative_task_skip<Yield> skip) {
    if (cancellation_acknowledged) {
      report_violation(cooperative_task_violation::yield_after_cancel);
    }

    yielded = std::move(skip.value);
    return yield_awaiter{ this, true };
  }

  /** @brief Awaiter used only to keep a forbidden co_await type-correct. */
  struct forbidden_awaiter {
    bool await_ready() const noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) noexcept {}
    void await_resume() noexcept {}
  };

  /**
   * @brief Reject every co_await in a cooperative task.
   *
   * `co_yield` does not pass through await_transform. Any co_await, including
   * an immediately-ready one, is a contract violation.
   */
  template <typename Awaitable>
  forbidden_awaiter await_transform(Awaitable&&) {
    report_violation(cooperative_task_violation::await_not_allowed);
    return {};
  }

  /** @brief A cooperative task has no return value. */
  void return_void() noexcept {}

  /** @brief Capture a body exception, ignoring the internal violation unwind. */
  void unhandled_exception() noexcept {
    if (contract_violation) {
      return;
    }
    exception = std::current_exception();
  }

  /** @brief Build the caller-owned task at coroutine creation. */
  cooperative_task get_return_object() {
    return cooperative_task{ std::coroutine_handle<promise_type>::from_promise(*this) };
  }
};

template <typename Yield, CooperativeTaskViolationHandler ViolationHandler>
template <typename Fn, typename... Args>
cooperative_task<Yield, ViolationHandler> cooperative_task<Yield, ViolationHandler>::start(Fn fn, Args&&... args) {
  // Calling a coroutine function creates the frame and returns its
  // get_return_object() value immediately.
  return fn(std::forward<Args>(args)...);
}

template <typename Yield, CooperativeTaskViolationHandler ViolationHandler>
std::optional<Yield> cooperative_task<Yield, ViolationHandler>::resume(predicate_fn pred) {
  if (!handle_ || handle_.done())
    return std::nullopt;

  auto& p = handle_.promise();
  p.pred = std::move(pred);
  p.yielded.reset();

  handle_.resume();

  if (p.contract_violation) {
    return std::nullopt;
  }
  if (p.exception) {
    auto ex = std::exchange(p.exception, nullptr);
    std::rethrow_exception(ex);
  }

  if (handle_.done())
    return std::nullopt;
  return std::move(p.yielded);
}

template <typename Yield, CooperativeTaskViolationHandler ViolationHandler>
void cooperative_task<Yield, ViolationHandler>::cancel() {
  if (!handle_)
    return;

  if (!handle_.done()) {
    auto& p = handle_.promise();
    p.stop.store(true, std::memory_order_release);

    handle_.resume();

    if (!handle_.done()) {
      // The coroutine suspended again after cancellation. A policy may return
      // to request cleanup; the default policy terminates.
      ViolationHandler::on_violation(cooperative_task_violation::suspended_after_cancel);
      handle_.destroy();
      handle_ = nullptr;
      return;
    }
  }

  // cancel() always destroys: calling it on a naturally completed task also
  // releases the coroutine frame and makes valid() false.
  handle_.destroy();
  handle_ = nullptr;
}

template <typename Yield, CooperativeTaskViolationHandler ViolationHandler>
cooperative_task<Yield, ViolationHandler>::~cooperative_task() {
  if (!handle_)
    return;

  // Reuse the cooperative cancel path so destruction never abandons a
  // suspended coroutine without giving it a chance to unwind.
  if (!handle_.done())
    cancel();

  if (handle_) {
    handle_.destroy();
    handle_ = nullptr;
  }
}

template <typename Yield, CooperativeTaskViolationHandler ViolationHandler>
bool cooperative_task<Yield, ViolationHandler>::done() const noexcept {
  return !handle_ || handle_.done();
}

template <typename Yield, CooperativeTaskViolationHandler ViolationHandler>
bool cooperative_task<Yield, ViolationHandler>::valid() const noexcept {
  return static_cast<bool>(handle_);
}

template <typename Yield, CooperativeTaskViolationHandler ViolationHandler>
cooperative_task<Yield, ViolationHandler>::cooperative_task(std::coroutine_handle<promise_type> h) noexcept
    : handle_(h) {}

template <typename Yield, CooperativeTaskViolationHandler ViolationHandler>
cooperative_task<Yield, ViolationHandler>::cooperative_task(cooperative_task&& o) noexcept
    : handle_(std::exchange(o.handle_, {})) {}

template <typename Yield, CooperativeTaskViolationHandler ViolationHandler>
cooperative_task<Yield, ViolationHandler>&
cooperative_task<Yield, ViolationHandler>::operator=(cooperative_task&& o) noexcept {
  if (this != &o) {
    // Cancel the previous task first: destroying a suspended coroutine without
    // resuming it would skip its cancellation path and local cleanup.
    if (handle_) {
      if (!handle_.done())
        cancel();
      if (handle_) {
        handle_.destroy();
        handle_ = nullptr;
      }
    }
    handle_ = std::exchange(o.handle_, {});
  }
  return *this;
}

} // namespace runtime
} // namespace cyberverse
