/**
 * @file scope_handle.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Owning scope handle for an stdexec task
 * @version 0.1
 * @date 2026-12-06
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <chrono>
#include <memory>
#include <optional>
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
 * @brief Storage for a scope task's result value.
 *
 * The completion chain writes the value before track_spawnable() publishes
 * success. A reader that first observes success() with acquire semantics may
 * therefore read the engaged optional without an additional lock.
 *
 * void tasks use the empty specialization; they have no result() API.
 */
template <typename T>
struct scope_result {
  std::optional<T> value;
};

template <>
struct scope_result<void> {};

template <typename T>
struct scope_handle_access;

} // namespace detail

/**
 * @brief Owning handle for one stdexec task.
 *
 * scope_handle combines a non-owning handle observer with ownership of an
 * stdexec counting scope. The task is spawned into that scope, so destroying
 * the scope_handle requests cancellation, closes the scope, joins the
 * operation, and only then destroys the operation state.
 *
 * The task itself must not depend on the scope_handle. It receives the shared
 * handle_state and is driven entirely by the stdexec environment; the scope
 * handle only owns the operation and exposes its status and result.
 *
 * A scope_handle is movable and non-copyable. A default-constructed or
 * moved-from object is unattached: is_attached() is false and every observer
 * operation is a safe no-op. Destruction and move assignment can block until
 * the operation finishes; do not destroy a scope_handle from its own task
 * thread.
 *
 * @tparam T Task result type. T must be void or a non-reference,
 * move-constructible object type.
 */
template <typename T>
class scope_handle {
  static_assert(!std::is_reference_v<T>, "scope_handle<T> does not support reference values");
  static_assert(std::is_void_v<T> || std::is_object_v<T>, "scope_handle<T> requires an object type");
  static_assert(std::is_void_v<T> || std::is_move_constructible_v<T>,
                "scope_handle<T> requires a move-constructible result type");

public:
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
      result_ = std::move(other.result_);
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

  /** @brief Whether a terminal outcome was reported; false when unattached. */
  [[nodiscard]] bool done() const noexcept { return observer_.done(); }

  /** @brief Whether successful completion was reported; false when unattached. */
  [[nodiscard]] bool success() const noexcept { return observer_.success(); }

  /** @brief Whether failed completion was reported; false when unattached. */
  [[nodiscard]] bool failed() const noexcept { return observer_.failed(); }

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

  /** @brief Block until the task reports a terminal outcome; no-op when unattached. */
  void wait() const { observer_.wait(); }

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
   * @brief Move the successful result out of the handle.
   *
   * Precondition: success() is true. This function is not available for
   * scope_handle<void>. The optional remains engaged after the move, so a
   * second call returns a moved-from value.
   */
  template <typename U = T>
    requires(!std::is_void_v<U>)
  [[nodiscard]] U&& result() noexcept {
    return std::move(*result_->value);
  }

  /**
   * @brief Borrow the successful result.
   *
   * Precondition: success() is true. This function is not available for
   * scope_handle<void>. The reference remains valid while the shared result
   * slot is alive; move-assigning or destroying the owning scope_handle
   * releases it.
   */
  template <typename U = T>
    requires(!std::is_void_v<U>)
  [[nodiscard]] const U& result() const noexcept {
    return *result_->value;
  }

private:
  friend struct detail::scope_handle_access<T>;

  /**
   * @brief Attach to the state, result slot, and owning counting scope.
   *
   * Precondition: all three arguments are non-null. Only
   * spawn_scope_handle() reaches this constructor through the access seam.
   */
  scope_handle(std::shared_ptr<handle_state> state,
               std::shared_ptr<detail::scope_result<T>> result,
               std::unique_ptr<stdexec::counting_scope> scope)
      : observer_(detail::handle_access::make(std::move(state)))
      , result_(std::move(result))
      , scope_(std::move(scope)) {}

  /**
   * @brief Cancel, close, and join the owned operation, then clear the handle.
   *
   * close() is idempotent; spawn_scope_handle() closes the scope immediately
   * after spawning so no additional operation can associate.
   */
  void reset() {
    if (!scope_) {
      observer_ = handle{};
      result_.reset();
      return;
    }

    cancel();
    scope_->close();
    (void)stdexec::sync_wait(scope_->join());

    scope_.reset();
    result_.reset();
    observer_ = handle{};
  }

  /** @brief Shared observation API. */
  handle observer_;

  /** @brief Shared result slot written by the completion chain. */
  std::shared_ptr<detail::scope_result<T>> result_;

  /** @brief Owns the spawned operation and provides join-on-destruction. */
  std::unique_ptr<stdexec::counting_scope> scope_;
};

namespace detail {

template <typename T>
struct scope_handle_access {
  static scope_handle<T> make(std::shared_ptr<handle_state> state,
                              std::shared_ptr<scope_result<T>> result,
                              std::unique_ptr<stdexec::counting_scope> scope) {
    return scope_handle<T>{ std::move(state), std::move(result), std::move(scope) };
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
 * The terminal sender records success on value completion and failure on error
 * or stopped completion. For non-void T, the result is captured before success
 * is published, so result() is valid after success() returns true.
 *
 * The task is wrapped in stdexec::starts_on(start_scheduler, task), so
 * spawn_scope_handle() returns without executing the task inline; the task
 * begins on the environment's start scheduler.
 *
 * A scope task should report progress only. The terminal status belongs to the
 * tracked sender; manually calling handle_state::set_success() before returning
 * can make success() visible before the result is captured, in which case
 * result() is not valid.
 *
 * The returned scope_handle owns the counting scope. Its destructor requests
 * stop on both the state and the scope, closes the scope, and joins the
 * operation. The task itself never needs to know that the scope_handle exists.
 *
 * @tparam T Task result type.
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
template <typename T, typename Env>
[[nodiscard]] scope_handle<T>
spawn_scope_handle(stdexec::task<T> task, std::shared_ptr<handle_state> state, Env&& env) {
  if (!state) {
    throw std::invalid_argument("spawn_scope_handle requires a non-null handle_state");
  }

  auto result = std::make_shared<detail::scope_result<T>>();
  auto scope = std::make_unique<stdexec::counting_scope>();
  auto start_scheduler = stdexec::get_start_scheduler(env);
  auto stop_environment = state->make_env(std::forward<Env>(env));

  if constexpr (std::is_void_v<T>) {
    stdexec::spawn(track_spawnable(stdexec::starts_on(start_scheduler, std::move(task)), state),
                   scope->get_token(),
                   std::move(stop_environment));
  } else {
    auto capture = stdexec::then(stdexec::starts_on(start_scheduler, std::move(task)), [result](auto&&... values) {
      static_assert(sizeof...(values) == 1, "scope_handle<T> expects one task value");
      result->value.emplace(static_cast<decltype(values)&&>(values)...);
    });
    stdexec::spawn(track_spawnable(std::move(capture), state), scope->get_token(), std::move(stop_environment));
  }

  scope->close();
  return detail::scope_handle_access<T>::make(std::move(state), std::move(result), std::move(scope));
}

} // namespace execution
} // namespace runtime
} // namespace cyberverse
