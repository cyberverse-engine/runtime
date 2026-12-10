/**
 * @file scope_handle.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Owning scope handle for a typed stdexec task
 * @version 0.3
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <chrono>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/handle.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {

namespace detail {

/**
 * @brief Construction seam for scope_handle.
 *
 * scope_handle has no public owner-taking constructor so that every attached
 * scope_handle is paired with the observer and counting scope created by
 * spawn_scope_handle().
 */
template <typename R, typename E>
struct scope_handle_access;

} // namespace detail

/**
 * @brief Owning handle for one typed stdexec task.
 *
 * scope_handle combines a non-owning handle<R, E> observer with ownership of an
 * stdexec counting scope. The task is spawned into that scope, so destroying
 * the scope_handle requests cancellation, closes the scope, joins the
 * operation, and only then destroys the operation state.
 *
 * The observation API is the same as for handle<R, E>: status() reports
 * running followed by exactly one of success (value()/take_value()),
 * error (error()/take_error()), or stopped. The result storage lives in the
 * shared handle_state<R, E>, not in the scope_handle itself.
 *
 * The task itself must not depend on the scope_handle. It receives the shared
 * handle_state and is driven entirely by the stdexec environment; the scope
 * handle only owns the operation and exposes its status and payload.
 *
 * A scope_handle is movable and non-copyable. A default-constructed or
 * moved-from object is unattached: is_attached() is false and every observer
 * operation is a safe no-op. Destruction and move assignment can block until
 * the operation finishes; do not destroy a scope_handle from its own task
 * thread.
 *
 * @tparam R Task result type; void stores no result.
 * @tparam E Task error type reported on failure; defaults to std::exception_ptr.
 */
template <typename R = void, typename E = std::exception_ptr>
class scope_handle {
public:
  /** @brief Result type reported on success. */
  using value_type = R;

  /** @brief Error type reported on failure. */
  using error_type = E;

  /** @brief Construct an unattached scope handle. */
  scope_handle() noexcept = default;

  scope_handle(const scope_handle&) = delete;
  scope_handle& operator=(const scope_handle&) = delete;

  /** @brief Transfer ownership and observation to @p other. */
  scope_handle(scope_handle&&) noexcept = default;

  /**
   * @brief Replace this handle with @p other.
   *
   * The previously owned operation, if any, is cancelled and joined before the
   * move. This operation can block until the old task finishes.
   */
  scope_handle& operator=(scope_handle&& other) {
    if (this != &other) {
      reset();
      observer_ = std::move(other.observer_);
      scope_ = std::move(other.scope_);
    }
    return *this;
  }

  /**
   * @brief Cancel and join the owned operation, then release it.
   *
   * Blocks until the operation finishes. The task must observe the shared stop
   * token or finish naturally; cancellation is cooperative.
   */
  ~scope_handle() { reset(); }

  /**
   * @brief Current observation status; handle_status::unattached when empty.
   *
   * Same state machine as handle<R, E>. The owned operation reaches exactly one
   * of success, error, or stopped; destruction does not change it.
   */
  [[nodiscard]] handle_status status() const noexcept { return observer_.status(); }

  /** @brief Last accepted progress in [0, 1]; 0 when unattached. */
  [[nodiscard]] float progress() const noexcept { return observer_.progress(); }

  /**
   * @brief Whether cancel() can still request stop.
   *
   * False when unattached, completed, or already cancelled.
   */
  [[nodiscard]] bool can_cancel() const noexcept { return observer_.can_cancel(); }

  /**
   * @brief Request cooperative cancellation of the owned operation.
   *
   * Requests stop on both the shared handle state and the owning counting
   * scope. It does not block or wait for completion. No-op when unattached.
   */
  void cancel() noexcept {
    observer_.cancel();
    if (scope_) {
      scope_->request_stop();
    }
  }

  /**
   * @brief Block until the task reports a terminal outcome.
   *
   * @return true if this handle owns an operation and it reached a terminal
   * outcome; false when unattached, which returns immediately.
   */
  [[nodiscard]] bool wait() const { return observer_.wait(); }

  /**
   * @brief Wait for a terminal outcome for at most @p timeout.
   *
   * @return true if terminal before the timeout, false on timeout or when
   * unattached.
   */
  template <typename Rep, typename Period>
  [[nodiscard]] bool wait_timeout(std::chrono::duration<Rep, Period> timeout) const {
    return observer_.wait_timeout(timeout);
  }

  /**
   * @brief Whether this object owns an associated operation.
   *
   * True from spawn_scope_handle() until the object is moved from or destroyed;
   * it remains true after the operation reaches a terminal outcome.
   */
  [[nodiscard]] bool is_attached() const noexcept { return scope_ != nullptr; }

  /**
   * @brief Borrow the successful result.
   *
   * @throws std::logic_error if the operation did not succeed or the result was
   * already taken. This function is not available for scope_handle<void, E>.
   * The reference remains valid while the shared result slot is alive;
   * move-assigning or destroying the owning scope_handle releases it.
   */
  template <typename U = R>
    requires(!std::is_void_v<U>)
  [[nodiscard]] const U& value() const {
    return observer_.value();
  }

  /**
   * @brief Move the successful result out of the handle.
   *
   * @throws std::logic_error if the operation did not succeed or the result was
   * already taken. This function is not available for scope_handle<void, E>.
   * The shared result slot remains engaged, so other observers see a
   * moved-from value afterwards.
   */
  template <typename U = R>
    requires(!std::is_void_v<U>)
  [[nodiscard]] U&& take_value() {
    return observer_.take_value();
  }

  /**
   * @brief Borrow the error reported by a failed completion.
   *
   * @throws std::logic_error if the operation did not fail with an error or the
   * error was already taken. A stopped completion carries no error value.
   */
  [[nodiscard]] const E& error() const { return observer_.error(); }

  /**
   * @brief Move the error out of a failed completion.
   *
   * @throws std::logic_error if the operation did not fail with an error or the
   * error was already taken. The shared error slot remains engaged, so other
   * observers see a moved-from value afterwards.
   */
  [[nodiscard]] E&& take_error() { return observer_.take_error(); }

private:
  friend struct detail::scope_handle_access<R, E>;

  /**
   * @brief Attach to the observer and owning counting scope.
   *
   * Precondition: both arguments are valid. Only spawn_scope_handle() reaches
   * this constructor through the access seam.
   */
  scope_handle(handle<R, E> observer, std::unique_ptr<stdexec::counting_scope> scope) noexcept
      : observer_(std::move(observer)), scope_(std::move(scope)) {}

  /**
   * @brief Cancel, close, and join the owned operation, then clear the handle.
   *
   * close() is idempotent; spawn_scope_handle() closes the scope immediately
   * after spawning so no additional operation can associate.
   */
  void reset() {
    if (!scope_) {
      observer_ = handle<R, E>{};
      return;
    }

    cancel();
    scope_->close();
    (void)stdexec::sync_wait(scope_->join());

    scope_.reset();
    observer_ = handle<R, E>{};
  }

  /** @brief Shared observation API and result/error access. */
  handle<R, E> observer_;

  /** @brief Owns the spawned operation and provides join-on-destruction. */
  std::unique_ptr<stdexec::counting_scope> scope_;
};

namespace detail {

template <typename R, typename E>
struct scope_handle_access {
  static scope_handle<R, E> make(handle<R, E> observer, std::unique_ptr<stdexec::counting_scope> scope) {
    return scope_handle<R, E>{ std::move(observer), std::move(scope) };
  }
};

} // namespace detail

/**
 * @brief Spawn a task into a new owned counting scope and return its handle.
 *
 * The caller creates @p state before the task so the task can hold it, report
 * progress, and observe cancellation. The state is shared by the task, the
 * returned observer, and the terminal sender; it must be non-null.
 *
 * The task is wrapped in track_spawnable(), so success stores the result value
 * in @p state before reporting success, error stores E and reports failure, and
 * stopped reports stopped. The result is therefore readable through value()
 * once status() reports handle_status::success.
 *
 * The task is wrapped in stdexec::starts_on(start_scheduler, task), so
 * spawn_scope_handle() returns without executing the task inline; the task
 * begins on the environment's start scheduler.
 *
 * A scope task should report progress only; the terminal status belongs to the
 * tracked sender. Manually reporting a terminal outcome before returning can
 * make a terminal status visible before the tracked sender finishes, and later
 * tracked reports are then ignored.
 *
 * The returned scope_handle owns the counting scope. Its destructor requests
 * stop on both the state and the scope, closes the scope, and joins the
 * operation. The task itself never needs to know that the scope_handle exists.
 *
 * @tparam R Task result type; deduced from @p task.
 * @tparam E Task error type; deduced from @p state and defaults to
 * std::exception_ptr. E must be nothrow constructible from every error
 * completion of the spawned operation.
 * @tparam Env Environment providing at least a start scheduler; usually also an
 * allocator. It is wrapped by state->make_env() so all other queries are
 * forwarded and the stop token is replaced with the handle's token.
 * @param task Task to spawn. Its coroutine starts on the environment's start
 * scheduler.
 * @param state Shared task state created by the caller. Must be non-null.
 * @param env Environment for the spawned operation. A decayed copy is stored in
 * the operation; referenced schedulers or other objects must outlive it.
 * @return Attached scope handle.
 * @throws std::invalid_argument if @p state is null.
 */
template <typename R, typename E, typename Env>
[[nodiscard]] scope_handle<R, E>
spawn_scope_handle(stdexec::task<R> task, std::shared_ptr<handle_state<R, E>> state, Env&& env) {
  if (!state) {
    throw std::invalid_argument("spawn_scope_handle requires a non-null handle_state");
  }

  auto scope = std::make_unique<stdexec::counting_scope>();
  auto observer = detail::handle_access<R, E>::make(state);
  auto start_scheduler = stdexec::get_start_scheduler(env);
  auto stop_environment = state->make_env(std::forward<Env>(env));

  stdexec::spawn(track_spawnable(stdexec::starts_on(start_scheduler, std::move(task)), std::move(state)),
                 scope->get_token(),
                 std::move(stop_environment));

  scope->close();
  return detail::scope_handle_access<R, E>::make(std::move(observer), std::move(scope));
}

} // namespace execution
} // namespace runtime
} // namespace cyberverse
