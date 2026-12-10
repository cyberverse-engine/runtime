/**
 * @file handle.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Non-owning typed observation handle for an stdexec task
 * @version 0.3
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <concepts>
#include <condition_variable>
#include <exception>
#include <memory>
#include <mutex>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/detail/stop_source.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {

/**
 * @brief Observation status of a handle or of the task-side state.
 *
 * The five values are mutually exclusive. A handle is either associated with a
 * task state or not:
 * - unattached: the handle is empty (default-constructed or moved-from) and no
 *   operation will ever complete it. Only handles report this value.
 * - running: the state exists and no terminal outcome has been reported yet.
 * - success / error / stopped: the terminal outcome, mirroring stdexec's
 *   set_value / set_error / set_stopped completions.
 *
 * handle_state never reports unattached. Switch on this enum without a default
 * branch so a new value becomes a compile-time diagnostic when switch warnings
 * are enabled.
 */
enum class handle_status : unsigned char {
  unattached,
  running,
  success,
  error,
  stopped,
};

/*
 * Public forward declarations. These carry the default template arguments, so
 * the declaration inside detail/handle_impl.hpp must not repeat them.
 */
template <typename R = void, typename E = std::exception_ptr>
class handle_state;
template <typename R = void, typename E = std::exception_ptr>
class handle;

} // namespace execution
} // namespace runtime
} // namespace cyberverse

// The internal observer base and completion-tracking adaptors. Included after
// the public declarations so detail::handle_view can be named as a friend and
// as the private base of handle.
#include "cyberverse/runtime/execution/detail/handle_impl.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {

/**
 * @brief Shared task-side state observed by one or more typed handles.
 *
 * This is the default adaptation for an asynchronous stdexec operation. The
 * task holds a shared_ptr to this object, reports progress at convenient
 * points, and reports exactly one terminal outcome. A handle observes the same
 * object and provides polling, waiting, the typed result or error, and
 * cooperative cancellation.
 *
 * The state reports one of three terminal outcomes, matching the stdexec
 * completion model:
 * - set_value() stores the R result and reports success. For R = void use the
 *   no-argument set_value() overload, which stores no payload.
 * - set_error() stores the E error and reports failure.
 * - set_stopped() reports a stopped (typically cancelled) completion. It
 *   carries no error value, which is why stopped is distinct from failure.
 *
 * The first terminal outcome wins; later terminal or progress updates are
 * ignored. A successful terminal update forces progress to 1.0f, while a
 * failure or stopped update keeps the last reported progress. A success that
 * publishes a result writes the payload under the state mutex before the
 * release store of the terminal status, so a reader that observes
 * handle_status::success with acquire semantics can then read the result
 * without an additional lock.
 *
 * The state does not own the operation or the task. It only holds the shared
 * progress/status/payload fields and the aggregate stop source used by
 * cancellation. The task must keep a shared_ptr alive for as long as it
 * updates the state; the tracking adaptors in this header do that
 * automatically for the senders they wrap.
 *
 * Status and progress are atomic, so the query methods are safe to call from
 * any thread. Terminal transitions and waiters are serialized through a mutex
 * and condition variable. The state is not copyable or movable; every observer
 * shares one state through shared_ptr.
 *
 * @tparam R Result type stored on success; void stores no result.
 * @tparam E Error type stored on failure.
 */
template <typename R, typename E>
class handle_state {
  static_assert(!std::is_reference_v<R>, "handle_state<R, E> does not support reference results");
  static_assert(std::is_void_v<R> || std::is_object_v<R>, "handle_state<R, E> requires a void or object result type");
  static_assert(!std::is_array_v<R>, "handle_state<R, E> does not support array result types");
  static_assert(!std::is_const_v<R> && !std::is_volatile_v<R>,
                "handle_state<R, E> requires a cv-unqualified result type");

  static_assert(!std::is_void_v<E>, "handle_state<R, E> requires a non-void error type");
  static_assert(std::is_object_v<E> && !std::is_array_v<E>, "handle_state<R, E> requires an object error type");
  static_assert(!std::is_reference_v<E>, "handle_state<R, E> does not support reference error types");
  static_assert(!std::is_const_v<E> && !std::is_volatile_v<E>,
                "handle_state<R, E> requires a cv-unqualified error type");

public:
  /** @brief Result type stored on success. */
  using value_type = R;

  /** @brief Error type stored on failure. */
  using error_type = E;

  /** @brief Create an independent state with its own aggregate stop source. */
  handle_state() = default;

  handle_state(const handle_state&) = delete;
  handle_state& operator=(const handle_state&) = delete;
  handle_state(handle_state&&) = delete;
  handle_state& operator=(handle_state&&) = delete;

  /**
   * @brief Destroy the state.
   *
   * In debug builds, asserts that a state whose operation was connected through
   * a tracking adaptor reports a terminal outcome before it is destroyed. A
   * running state at destruction means the operation was abandoned: an observer
   * that waits would never wake, and a scope handle would join without ever
   * seeing a result. States that were never connected (a failed submission, a
   * tracking sender that was built but never spawned) are not marked and stay
   * silent.
   */
  ~handle_state() {
#ifndef NDEBUG
    assert(!completion_expected_.load(std::memory_order_acquire) ||
           status_.load(std::memory_order_acquire) != handle_status::running);
#endif
  }

  /**
   * @brief Report progress.
   *
   * The value is clamped to [0, 1]. Non-finite values are ignored. Updates
   * after the first terminal outcome are ignored. Progress is not required to
   * be monotonic; the last accepted value wins.
   */
  void set_progress(float value) noexcept {
    std::lock_guard lock(mutex_);
    if (status_.load(std::memory_order_relaxed) != handle_status::running) {
      return;
    }
    if (!std::isfinite(value)) {
      return;
    }
    progress_.store(std::clamp(value, 0.0f, 1.0f), std::memory_order_release);
  }

  /**
   * @brief Report a successful completion for a void result.
   *
   * The first terminal report wins. Progress is forced to 1.0f and all
   * waiters are woken.
   */
  template <typename U = R>
    requires std::is_void_v<U>
  void set_value() noexcept {
    publish_terminal(handle_status::success, detail::no_payload{});
  }

  /**
   * @brief Store the result value and report a successful completion.
   *
   * The value is constructed in the state's result slot, so R must be
   * constructible from @p value. The first terminal report wins. Progress is
   * forced to 1.0f and all waiters are woken.
   *
   * Supports both the task-side manual reporting path and the tracked
   * adaptors. Manual reporting may throw while constructing R; in that case
   * the exception propagates and the state stays running.
   */
  template <typename U = R>
    requires(!std::is_void_v<U>)
  void set_value(U&& value) noexcept(std::is_nothrow_constructible_v<R, U>) {
    publish_terminal(handle_status::success, [this, &value]() {
      value_.value.emplace(std::forward<U>(value));
    });
  }

  /**
   * @brief Store the error value and report a failed completion.
   *
   * The first terminal report wins. The last reported progress is retained and
   * all waiters are woken. A cancelled operation reports set_stopped() instead.
   */
  template <typename U = E>
  void set_error(U&& error) noexcept(std::is_nothrow_constructible_v<E, U>) {
    publish_terminal(handle_status::error, [this, &error]() {
      error_.emplace(std::forward<U>(error));
    });
  }

  /**
   * @brief Report a stopped completion without an error payload.
   *
   * The first terminal report wins. The last reported progress is retained and
   * all waiters are woken.
   */
  void set_stopped() noexcept { publish_terminal(handle_status::stopped, detail::no_payload{}); }

  /**
   * @brief Whether cancellation was requested on the shared stop source.
   *
   * This is the task-side view of handle::cancel(). It is the right check
   * before starting expensive or irreversible work: a dispatcher can skip
   * starting an operation that is already cancelled, and a running task can
   * bail out between steps without observing an stdexec stop token.
   *
   * The check is advisory. Cancellation can be requested at any time, so a
   * false result does not prove the operation will run to completion; tasks
   * that suspend must additionally observe stop_token() through make_env().
   */
  [[nodiscard]] bool stop_requested() const noexcept { return stop_source_.stop_requested(); }

  /**
   * @brief Request cooperative cancellation on the shared stop source.
   *
   * @return true if this call changed the source to the stop-requested state;
   * false if stop was already requested.
   */
  [[nodiscard]] bool request_stop() noexcept { return stop_source_.request_stop(); }

  /**
   * @brief Token for cooperative cancellation.
   *
   * The token is valid only while this state is alive. Start or spawn the task
   * with make_env() so the operation receives this token.
   */
  [[nodiscard]] stdexec::inplace_stop_token stop_token() const noexcept { return stop_source_.get_token(); }

  /**
   * @brief Wrap an environment so the task observes this state's stop token.
   *
   * @tparam Env Caller environment type; references are decayed.
   * @param env Environment whose non-stop queries are forwarded.
   * @return Environment adaptor carrying stop_token().
   */
  template <typename Env>
  [[nodiscard]] auto make_env(Env&& env) const -> stop_env<std::decay_t<Env>> {
    return make_stop_env(std::forward<Env>(env), stop_token());
  }

  /**
   * @brief Current observation status.
   *
   * Never reports handle_status::unattached: a state always describes a real
   * operation. The status only moves from running to one terminal value; later
   * terminal reports are ignored.
   */
  [[nodiscard]] handle_status status() const noexcept { return status_.load(std::memory_order_acquire); }

  /** @brief Last accepted progress in [0, 1]; 0 before the first report. */
  [[nodiscard]] float progress() const noexcept { return progress_.load(std::memory_order_acquire); }

private:
  template <typename>
  friend class detail::handle_view;
  template <typename, typename>
  friend class handle;
  friend struct detail::completion_marker;

  /**
   * @brief Publish the first terminal outcome under the state mutex.
   *
   * @p store writes the terminal payload before the status release store, so
   * observers that acquire the status also see the payload. The store runs
   * while the mutex is held; if it throws, the mutex is released and the status
   * stays running.
   *
   * @param terminal Terminal status to publish.
   * @param store Payload writer; must not notify or block.
   */
  template <typename Store>
  void publish_terminal(handle_status terminal, Store&& store) {
    {
      std::lock_guard lock(mutex_);
      if (status_.load(std::memory_order_relaxed) != handle_status::running) {
        return;
      }
      static_cast<Store&&>(store)();
      if (terminal == handle_status::success) {
        progress_.store(1.0f, std::memory_order_relaxed);
      }
      status_.store(terminal, std::memory_order_release);
    }
    condition_.notify_all();
  }

  /** @brief Block until the first terminal outcome is reported. */
  void wait() const {
    std::unique_lock lock(mutex_);
    condition_.wait(lock, [this] {
      return status_.load(std::memory_order_acquire) != handle_status::running;
    });
  }

  /**
   * @brief Wait for a terminal outcome for at most @p timeout.
   *
   * @return true if terminal before the timeout, false on timeout.
   */
  template <typename Rep, typename Period>
  [[nodiscard]] bool wait_timeout(std::chrono::duration<Rep, Period> timeout) const {
    std::unique_lock lock(mutex_);
    return condition_.wait_for(lock, timeout, [this] {
      return status_.load(std::memory_order_acquire) != handle_status::running;
    });
  }

  /** @brief Synchronizes terminal payload updates with waiters. */
  mutable std::mutex mutex_;

  /** @brief Wakes wait()/wait_timeout() on the first terminal outcome. */
  mutable std::condition_variable condition_;

  /** @brief Terminal status; running until the first terminal report. */
  std::atomic<handle_status> status_{ handle_status::running };

  /** @brief Last accepted progress, always in [0, 1]. */
  std::atomic<float> progress_{ 0.0f };

  /** @brief Result payload; empty for a void result. */
  detail::value_slot<R> value_;

  /** @brief Error payload; engaged once failure has been published. */
  std::optional<E> error_;

  /** @brief Shared cancellation source copied into every handle. */
  aggregate_stop_source stop_source_;

  /**
   * @brief Whether a tracking adaptor expects this state to be completed.
   *
   * Set by detail::completion_marker when a tracked/mapped receiver is
   * connected, that is, when the operation is about to start. Debug builds use
   * it to report states destroyed without a terminal outcome.
   */
  std::atomic<bool> completion_expected_{ false };

  /** @brief Whether the error payload was moved out by take_error(). */
  std::atomic<bool> error_taken_{ false };
};

/**
 * @brief Non-owning observation handle for one typed asynchronous task.
 *
 * A handle can be copied, moved, and destroyed independently of the task. It
 * holds only a shared_ptr to the task-side handle_state<R, E>; it never owns an
 * operation state, a scope, or a coroutine frame. Destroying a handle therefore
 * never cancels or destroys the operation.
 *
 * A handle reports one of four observation states, see handle_status:
 * running, then exactly one of success (value()/take_value()), error
 * (error()/take_error()), or stopped (no payload), or unattached for an empty
 * handle. The terminal outcomes are mutually exclusive and mirror stdexec's
 * completion model. Switch on status() without a default branch so a future
 * value becomes a compile-time diagnostic.
 *
 * A default-constructed handle is empty: it is associated with no state.
 * status() reports handle_status::unattached, progress() is 0, cancel() is a
 * no-op, wait() returns false immediately, wait_timeout() returns false, and the
 * payload accessors throw std::logic_error. A moved-from handle has the same
 * semantics.
 *
 * Cancellation is cooperative. cancel() requests stop on the shared source; it
 * does not force completion. The task must be started or spawned with
 * handle_state::make_env() (or otherwise observe stop_token()) and must react
 * to the token at a suspension point. can_cancel() only says that the shared
 * source can still accept a request; it does not prove that the task observes
 * it. Checking stop_requested() before starting expensive or irreversible work
 * is the task-side counterpart; it is advisory, because cancellation can arrive
 * at any time.
 *
 * Waits use a condition variable. wait() blocks until the first terminal
 * outcome and returns whether a real operation was observed; wait_timeout()
 * bounds the wait. If a task is abandoned without reporting an outcome, a
 * non-empty handle stays running and wait() can block indefinitely.
 *
 * Distinct handle copies may be queried, waited on, and cancelled concurrently
 * from different threads. Result and error access is not synchronized among
 * concurrent readers or movers; do not move a payload out while another thread
 * reads it. Assignment to the same handle object is not synchronized either.
 *
 * @tparam R Result type reported on success.
 * @tparam E Error type reported on failure.
 */
template <typename R, typename E>
class handle : private detail::handle_view<handle_state<R, E>> {
  using base = detail::handle_view<handle_state<R, E>>;

  template <typename, typename>
  friend struct detail::handle_access;

public:
  /** @brief Result type reported on success. */
  using value_type = R;

  /** @brief Error type reported on failure. */
  using error_type = E;

  /** @brief Construct an empty handle associated with no task state. */
  handle() noexcept = default;

  handle(const handle&) = default;
  handle(handle&&) noexcept = default;
  handle& operator=(const handle&) = default;
  handle& operator=(handle&&) noexcept = default;
  ~handle() = default;

  using base::can_cancel;
  using base::cancel;
  using base::error;
  using base::is_attached;
  using base::progress;
  using base::status;
  using base::take_error;
  using base::wait;
  using base::wait_timeout;

  /**
   * @brief Borrow the result reported by a successful completion.
   *
   * @throws std::logic_error if the handle is empty, if status() is not
   * handle_status::success, or if another observer already moved the result out
   * with take_value().
   *
   * The reference remains valid while the shared state is alive.
   */
  [[nodiscard]] const R& value() const {
    check_value_readable();
    return *this->state_->value_.value;
  }

  /**
   * @brief Move the result out of a successful completion.
   *
   * @throws std::logic_error if the handle is empty, if status() is not
   * handle_status::success, or if the result was already taken. The first
   * caller wins; a concurrent second caller throws instead of observing a
   * moved-from value. Other handle copies observe the moved-from result slot
   * afterwards.
   */
  [[nodiscard]] R&& take_value() {
    check_value_readable();
    if (this->state_->value_.taken.exchange(true, std::memory_order_acq_rel)) {
      throw std::logic_error("handle result was already taken");
    }
    return std::move(*this->state_->value_.value);
  }

private:
  /** @brief Validate that value()/take_value() may read the result payload. */
  void check_value_readable() const {
    if (!this->state_) {
      throw std::logic_error("handle::value() on an unattached handle");
    }
    if (this->state_->status() != handle_status::success) {
      throw std::logic_error("handle::value() requires a successful operation");
    }
    if (this->state_->value_.taken.load(std::memory_order_acquire)) {
      throw std::logic_error("handle result was already taken");
    }
  }

  /**
   * @brief Attach the handle to a shared state.
   *
   * Precondition: @p state is non-null. Only create_handle_and_state() and the
   * spawn helpers reach this constructor through detail::handle_access.
   */
  explicit handle(std::shared_ptr<handle_state<R, E>> state) noexcept : base(std::move(state)) {}
};

/**
 * @brief Non-owning observation handle for an operation without a result.
 *
 * This partial specialization drops the value()/take_value() accessors so a
 * void operation cannot be asked for a result. Everything else matches
 * handle<R, E>: the status() state machine, progress, cancellation, waiting,
 * and the typed error payload.
 *
 * @tparam E Error type reported on failure.
 */
template <typename E>
class handle<void, E> : private detail::handle_view<handle_state<void, E>> {
  using base = detail::handle_view<handle_state<void, E>>;

  template <typename, typename>
  friend struct detail::handle_access;

public:
  /** @brief Result type; always void for this specialization. */
  using value_type = void;

  /** @brief Error type reported on failure. */
  using error_type = E;

  /** @brief Construct an empty handle associated with no task state. */
  handle() noexcept = default;

  handle(const handle&) = default;
  handle(handle&&) noexcept = default;
  handle& operator=(const handle&) = default;
  handle& operator=(handle&&) noexcept = default;
  ~handle() = default;

  using base::can_cancel;
  using base::cancel;
  using base::error;
  using base::is_attached;
  using base::progress;
  using base::status;
  using base::take_error;
  using base::wait;
  using base::wait_timeout;

private:
  /**
   * @brief Attach the handle to a shared state.
   *
   * Precondition: @p state is non-null. Only create_handle_and_state() and the
   * spawn helpers reach this constructor through detail::handle_access.
   */
  explicit handle(std::shared_ptr<handle_state<void, E>> state) noexcept : base(std::move(state)) {}
};

namespace detail {

template <typename R, typename E>
struct handle_access {
  static handle<R, E> make(std::shared_ptr<handle_state<R, E>> state) { return handle<R, E>{ std::move(state) }; }
};

} // namespace detail

/**
 * @brief Create a handle and the task-side state it observes.
 *
 * The returned tuple is designed for structured bindings:
 *
 * @code
 * auto [observer, state] = execution::create_handle_and_state<int>();
 * @endcode
 *
 * The task should hold @c state, report progress through it, and report its
 * terminal outcome through it, or be wrapped in
 * track()/track_spawnable()/track_mapped() so the adaptor reports the outcome.
 * Start or spawn the operation with @c state->make_env(env) so cancellation
 * reaches it.
 *
 * Prefer the tracking adaptors: they guarantee exactly one terminal report.
 * When the operation must complete the state by hand, all three completion
 * branches are mandatory, the payload stores must be noexcept, and exactly one
 * branch must run:
 *
 * @code
 * auto [observer, state] = execution::create_handle_and_state<void, load_error>();
 * auto work = async_load(uri)
 *           | stdexec::then([state](load_result result) noexcept {
 *               if (result) state->set_value();
 *               else        state->set_error(load_error{ result.error() });
 *             })
 *           | stdexec::upon_error([state](std::exception_ptr error) noexcept {
 *               state->set_error(load_error{ error });
 *             })
 *           | stdexec::upon_stopped([state]() noexcept { state->set_stopped(); });
 * scheduler.submit(std::move(work));
 * @endcode
 *
 * A missing branch leaves the observer running and wait() blocked forever;
 * debug builds assert when a tracked operation destroys an unfinished state.
 *
 * @tparam R Result type reported on success; void stores no result.
 * @tparam E Error type reported on failure; defaults to std::exception_ptr.
 * @return Tuple of the observation handle and its shared task state.
 */
template <typename R = void, typename E = std::exception_ptr>
[[nodiscard]] std::tuple<handle<R, E>, std::shared_ptr<handle_state<R, E>>> create_handle_and_state() {
  auto state = std::make_shared<handle_state<R, E>>();
  auto observer = detail::handle_access<R, E>::make(state);
  return { std::move(observer), std::move(state) };
}

/**
 * @brief Record the completion of @p sender in a handle_state.
 *
 * The adaptor preserves the wrapped sender's value, error, and stopped
 * completions unchanged. Value completion stores a copy of the value and marks
 * success; error completion constructs and stores E and marks failure; stopped
 * completion marks stopped. The state is held by the connected receiver for
 * the lifetime of the operation, so the operation can outlive every handle.
 *
 * Because the original value and error are forwarded downstream, the tracked
 * value and error are copies, so R must be nothrow copy constructible for every
 * value completion and E must be nothrow copy constructible for every error
 * completion. Use track_spawnable() for move-only results or errors, or for
 * payloads whose copy can throw.
 *
 * The recorded status describes the completion observed at this adaptor. If a
 * downstream algorithm recovers an error, the handle still reports the failure
 * unless the adaptor is placed outside the recovery.
 *
 * @param sender Sender to wrap.
 * @param state Task-side state; must be non-null.
 * @return Sender that forwards @p sender's completions and updates @p state.
 */
template <stdexec::sender Sender, typename R, typename E>
[[nodiscard]] auto track(Sender&& sender, std::shared_ptr<handle_state<R, E>> state) {
  return detail::tracked_sender<std::remove_cvref_t<Sender>, false, handle_state<R, E>>{ std::forward<Sender>(sender),
                                                                                         std::move(state) };
}

/**
 * @brief Record completion in a handle_state with a spawnable sender.
 *
 * This is the terminal variant of track(). The resulting sender advertises
 * only set_value() and set_stopped(): successful completion moves the value into
 * the state and reports success; error completion moves E into the state and
 * reports failure while completing downstream as stopped; stopped completion
 * reports stopped. It has no set_error completion, so stdexec::spawn() accepts
 * it, and it matches the no-value receiver that spawn() uses.
 *
 * Prefer track() when downstream value or error propagation matters. Use this
 * adaptor when the operation is launched fire-and-forget into a scope and the
 * handle alone reports the outcome.
 *
 * @param sender Sender to wrap.
 * @param state Task-side state; must be non-null.
 * @return Spawnable sender that updates @p state.
 */
template <stdexec::sender Sender, typename R, typename E>
[[nodiscard]] auto track_spawnable(Sender&& sender, std::shared_ptr<handle_state<R, E>> state) {
  return detail::tracked_sender<std::remove_cvref_t<Sender>, true, handle_state<R, E>>{ std::forward<Sender>(sender),
                                                                                        std::move(state) };
}

/**
 * @brief Record completion in a handle_state through a mapping policy.
 *
 * The terminal counterpart of track() with a caller-defined completion shape.
 * The wrapped sender's value completion is passed to Map::from_value, which
 * returns std::expected<R, E>: an engaged expected stores the value and reports
 * success, an unengaged one stores the error and reports failure. An error
 * completion is passed to Map::from_error and stored as E. A stopped completion
 * reports stopped.
 *
 * This is the only tracker that can turn a value completion (for example the
 * std::expected returned by a coroutine) into a failed handle. Use it when the
 * operation's natural result carries a domain error that must be observed
 * through error() instead of being nested inside R.
 *
 * The adaptor advertises only set_value() and set_stopped(), so the result is
 * suitable for stdexec::spawn(). Both map operations must be noexcept, because
 * a receiver completion cannot throw.
 *
 * @tparam Map Compile-time mapping policy. It must define value_type,
 *             error_type, a static from_value() returning
 *             std::expected<value_type, error_type>, and a static from_error()
 *             returning error_type.
 * @tparam Sender Sender to wrap.
 * @tparam R Result type of the observed state; must equal Map::value_type.
 * @tparam E Error type of the observed state; must equal Map::error_type.
 * @param sender Sender to wrap.
 * @param state Task-side state; must be non-null.
 * @return Spawnable sender that updates @p state.
 */
template <typename Map, stdexec::sender Sender, typename R, typename E>
[[nodiscard]] auto track_mapped(Sender&& sender, std::shared_ptr<handle_state<R, E>> state) {
  static_assert(std::same_as<typename Map::value_type, R>,
                "track_mapped() requires Map::value_type to match the state result type");
  static_assert(std::same_as<typename Map::error_type, E>,
                "track_mapped() requires Map::error_type to match the state error type");
  return detail::mapped_sender<std::remove_cvref_t<Sender>, Map, handle_state<R, E>>{ std::forward<Sender>(sender),
                                                                                      std::move(state) };
}

/**
 * @brief Sender that reports progress to @p state and then completes with void.
 *
 * Intended for @c co_await inside an stdexec task or for composition in a
 * pipeline. The sender always completes successfully; it does not fail the
 * surrounding operation when the state is already terminal.
 */
template <typename R, typename E>
[[nodiscard]] auto report_progress(std::shared_ptr<handle_state<R, E>> state, float value) {
  return stdexec::then(stdexec::just(), [state = std::move(state), value]() noexcept {
    if (state) {
      state->set_progress(value);
    }
  });
}

/**
 * @brief Sender that reports success to a void-result @p state.
 *
 * The first terminal report wins, so this is a no-op if the state already
 * reported failure or stopped.
 */
template <typename R, typename E>
  requires std::is_void_v<R>
[[nodiscard]] auto report_value(std::shared_ptr<handle_state<R, E>> state) {
  return stdexec::then(stdexec::just(), [state = std::move(state)]() noexcept {
    if (state) {
      state->set_value();
    }
  });
}

/**
 * @brief Sender that stores @p value as the successful result.
 *
 * The stored value is moved into the state. The first terminal report wins, so
 * this is a no-op if the state already reported failure or stopped. If storing
 * the value throws, the exception is forwarded as an stdexec error completion.
 */
template <typename R, typename E>
  requires(!std::is_void_v<R>)
[[nodiscard]] auto report_value(std::shared_ptr<handle_state<R, E>> state, R value) {
  return stdexec::then(stdexec::just(), [state = std::move(state), value = std::move(value)]() mutable {
    if (state) {
      state->set_value(std::move(value));
    }
  });
}

/**
 * @brief Sender that stores @p error and reports failure.
 *
 * The first terminal report wins, so this is a no-op if the state already
 * reported success or stopped. The sender still completes successfully so it
 * can record a failure without short-circuiting the surrounding sender chain.
 * Use track() when the error must also propagate to downstream receivers. If
 * storing the error throws, the exception is forwarded as an stdexec error
 * completion.
 */
template <typename R, typename E>
[[nodiscard]] auto report_error(std::shared_ptr<handle_state<R, E>> state, E error) {
  return stdexec::then(stdexec::just(), [state = std::move(state), error = std::move(error)]() mutable {
    if (state) {
      state->set_error(std::move(error));
    }
  });
}

/**
 * @brief Sender that reports a stopped completion to @p state.
 *
 * The sender still completes successfully; it only records that the observed
 * operation was stopped. The first terminal report wins.
 */
template <typename R, typename E>
[[nodiscard]] auto report_stopped(std::shared_ptr<handle_state<R, E>> state) {
  return stdexec::then(stdexec::just(), [state = std::move(state)]() noexcept {
    if (state) {
      state->set_stopped();
    }
  });
}

} // namespace execution
} // namespace runtime
} // namespace cyberverse
