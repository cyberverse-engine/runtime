/**
 * @file handle.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Non-owning observation handle for an stdexec task
 * @version 0.1
 * @date 2026-12-06
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/stop_source.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {

class handle;
class handle_state;

namespace detail {

/** @brief Terminal status stored in handle_state. */
enum class handle_status : unsigned char {
  running,
  success,
  failure,
};

/**
 * @brief Construction seam for handle.
 *
 * handle has no public state-taking constructor so that every non-empty handle
 * is paired with the state and stop source created by
 * create_handle_and_state().
 */
struct handle_access {
  static handle make(std::shared_ptr<handle_state> state);
};

} // namespace detail

/**
 * @brief Shared task-side state observed by one or more handles.
 *
 * This is the default adaptation for an asynchronous stdexec operation. The
 * task holds a shared_ptr to this object, reports progress at convenient
 * points, and reports exactly one terminal outcome. A handle observes the same
 * object and provides polling, waiting, and cooperative cancellation.
 *
 * The state does not own the operation or the task. It only holds the shared
 * progress/status fields and the aggregate stop source used by cancellation.
 * The task must keep a shared_ptr alive for as long as it updates the state;
 * track() does that automatically for the operation it wraps.
 *
 * Status and progress are atomic, so the query methods are safe to call from
 * any thread. Terminal transitions and waiters are serialized through a mutex
 * and condition variable. The first terminal outcome wins; later terminal or
 * progress updates are ignored. A successful terminal update forces progress
 * to 1.0f, while a failure keeps the last reported progress.
 */
class handle_state {
public:
  /** @brief Create an independent state with its own aggregate stop source. */
  handle_state() = default;

  handle_state(const handle_state&) = delete;
  handle_state& operator=(const handle_state&) = delete;
  handle_state(handle_state&&) = delete;
  handle_state& operator=(handle_state&&) = delete;
  ~handle_state() = default;

  /**
   * @brief Report progress.
   *
   * The value is clamped to [0, 1]. Non-finite values are ignored. Updates
   * after the first terminal outcome are ignored. Progress is not required to
   * be monotonic; the last accepted value wins.
   */
  void set_progress(float value) noexcept {
    std::lock_guard lock(mutex_);
    if (status_.load(std::memory_order_relaxed) != detail::handle_status::running) {
      return;
    }
    if (!std::isfinite(value)) {
      return;
    }
    progress_.store(std::clamp(value, 0.0f, 1.0f), std::memory_order_release);
  }

  /**
   * @brief Report successful completion.
   *
   * The first terminal report wins. Progress is forced to 1.0f and all
   * waiters are woken.
   */
  void set_success() noexcept {
    {
      std::lock_guard lock(mutex_);
      if (status_.load(std::memory_order_relaxed) != detail::handle_status::running) {
        return;
      }
      progress_.store(1.0f, std::memory_order_relaxed);
      status_.store(detail::handle_status::success, std::memory_order_release);
    }
    condition_.notify_all();
  }

  /**
   * @brief Report failed completion.
   *
   * The first terminal report wins. The last reported progress is retained and
   * all waiters are woken. A stopped completion is also reported through this
   * method by the default completion tracker.
   */
  void set_failure() noexcept {
    {
      std::lock_guard lock(mutex_);
      if (status_.load(std::memory_order_relaxed) != detail::handle_status::running) {
        return;
      }
      status_.store(detail::handle_status::failure, std::memory_order_release);
    }
    condition_.notify_all();
  }

  /** @brief Whether cancellation was requested on the shared stop source. */
  [[nodiscard]] bool stop_requested() const noexcept { return stop_source_.stop_requested(); }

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

  /** @brief Whether a success or failure outcome has been reported. */
  [[nodiscard]] bool done() const noexcept {
    return status_.load(std::memory_order_acquire) != detail::handle_status::running;
  }

  /** @brief Whether successful completion was reported. */
  [[nodiscard]] bool success() const noexcept {
    return status_.load(std::memory_order_acquire) == detail::handle_status::success;
  }

  /** @brief Whether failed completion was reported. */
  [[nodiscard]] bool failed() const noexcept {
    return status_.load(std::memory_order_acquire) == detail::handle_status::failure;
  }

  /** @brief Last accepted progress in [0, 1]; 0 before the first report. */
  [[nodiscard]] float progress() const noexcept { return progress_.load(std::memory_order_acquire); }

private:
  friend class handle;

  /** @brief Block until the first terminal outcome is reported. */
  void wait() const {
    std::unique_lock lock(mutex_);
    condition_.wait(lock, [this] {
      return status_.load(std::memory_order_acquire) != detail::handle_status::running;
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
      return status_.load(std::memory_order_acquire) != detail::handle_status::running;
    });
  }

  /** @brief Synchronizes progress/terminal updates with waiters. */
  mutable std::mutex mutex_;

  /** @brief Wakes wait()/wait_timeout() on the first terminal outcome. */
  mutable std::condition_variable condition_;

  /** @brief Terminal status; running until the first terminal report. */
  std::atomic<detail::handle_status> status_{ detail::handle_status::running };

  /** @brief Last accepted progress, always in [0, 1]. */
  std::atomic<float> progress_{ 0.0f };

  /** @brief Shared cancellation source copied into every handle. */
  aggregate_stop_source stop_source_;
};

/**
 * @brief Non-owning observation handle for one asynchronous stdexec task.
 *
 * A handle can be copied, moved, and destroyed independently of the task. It
 * holds only a shared_ptr to the task-side handle_state plus a shared aggregate
 * stop source; it never owns an operation state, a scope, or a coroutine frame.
 * Destroying a handle therefore never cancels or destroys the operation.
 *
 * A default-constructed handle is empty: it is associated with no
 * handle_state and every operation is a safe no-op. An empty handle reports
 * done()/success()/failed() as false, progress() as 0, cannot be cancelled,
 * wait() returns immediately, and wait_timeout() returns false. A moved-from
 * handle has the same semantics.
 *
 * Cancellation is cooperative. cancel() requests stop on the shared source;
 * it does not force completion. The task must be started or spawned with
 * handle_state::make_env() (or otherwise observe stop_token()) and must react
 * to the token at a suspension point. can_cancel() only says that the shared
 * source can still accept a request; it does not prove that the task observes
 * it.
 *
 * Waits use a condition variable. wait() blocks until the first terminal
 * outcome; wait_timeout() bounds the wait. If a task is abandoned without
 * reporting an outcome, a non-empty handle never becomes done and wait() can
 * block indefinitely.
 *
 * Distinct handle copies may be queried, waited on, and cancelled concurrently
 * from different threads. Assignment to the same handle object is not
 * synchronized.
 */
class handle {
public:
  /** @brief Construct an empty handle associated with no task state. */
  handle() noexcept = default;

  handle(const handle&) = default;
  handle(handle&&) noexcept = default;
  handle& operator=(const handle&) = default;
  handle& operator=(handle&&) noexcept = default;
  ~handle() = default;

  /** @brief Whether a terminal outcome was reported; false for an empty handle. */
  [[nodiscard]] bool done() const noexcept { return state_ && state_->done(); }

  /** @brief Whether successful completion was reported; false for an empty handle. */
  [[nodiscard]] bool success() const noexcept { return state_ && state_->success(); }

  /** @brief Whether failed completion was reported; false for an empty handle. */
  [[nodiscard]] bool failed() const noexcept { return state_ && state_->failed(); }

  /** @brief Last accepted progress in [0, 1]; 0 for an empty handle. */
  [[nodiscard]] float progress() const noexcept { return state_ ? state_->progress() : 0.0f; }

  /**
   * @brief Whether this handle is associated with a task state.
   *
   * A handle returned by create_handle_and_state() stays attached after the
   * task reaches a terminal outcome. A default-constructed or moved-from handle
   * is not attached.
   */
  [[nodiscard]] bool is_attached() const noexcept { return state_ != nullptr; }

  /**
   * @brief Whether cancel() can still request stop.
   *
   * False for an empty handle, a completed task, or a task whose cancellation
   * was already requested.
   */
  [[nodiscard]] bool can_cancel() const noexcept {
    return state_ && stop_source_ && !state_->done() && !stop_source_->stop_requested();
  }

  /**
   * @brief Request cooperative cancellation.
   *
   * Idempotent and non-blocking. No-op for an empty handle or a completed
   * task. The task must observe the shared stop token for this to have any
   * effect.
   */
  void cancel() noexcept {
    if (!state_ || !stop_source_ || state_->done()) {
      return;
    }
    stop_source_->request_stop();
  }

  /** @brief Block until the task reports a terminal outcome; no-op when empty. */
  void wait() const {
    if (state_) {
      state_->wait();
    }
  }

  /**
   * @brief Wait for a terminal outcome for at most @p timeout.
   *
   * @return true if the task is terminal, false on timeout or for an empty
   * handle.
   */
  template <typename Rep, typename Period>
  [[nodiscard]] bool wait_timeout(std::chrono::duration<Rep, Period> timeout) const {
    return state_ && state_->wait_timeout(timeout);
  }

private:
  friend struct detail::handle_access;

  /**
   * @brief Attach the handle to a state and its stop source.
   *
   * Precondition: @p state is non-null. Only create_handle_and_state() and the
   * access seam use this constructor.
   */
  explicit handle(std::shared_ptr<handle_state> state) noexcept
      : state_(std::move(state)), stop_source_(state_->stop_source_) {}

  /** @brief Shared task state, null for an empty handle. */
  std::shared_ptr<handle_state> state_;

  /** @brief Shared cancellation source, disengaged for an empty handle. */
  std::optional<aggregate_stop_source> stop_source_;
};

namespace detail {

inline handle handle_access::make(std::shared_ptr<handle_state> state) { return handle{ std::move(state) }; }

/**
 * @brief Receiver adaptor that records completion in handle_state.
 *
 * @tparam Terminal When true, downstream only sees set_value() for success and
 * set_stopped() for failure/error/stopped. This makes the connected sender
 * suitable for stdexec::spawn(), whose receiver accepts no value arguments and
 * no errors. When false, the original value and error completions are
 * forwarded unchanged.
 * @tparam Receiver Downstream receiver.
 */
template <bool Terminal, typename Receiver>
struct tracked_receiver {
  using receiver_concept = stdexec::receiver_t;

  /** @brief State updated on completion and kept alive for the operation. */
  std::shared_ptr<handle_state> state;

  /** @brief Downstream receiver. */
  Receiver inner;

  /** @brief Mark success, then forward value completion. */
  template <typename... Args>
  void set_value([[maybe_unused]] Args&&... args) && noexcept {
    state->set_success();
    if constexpr (Terminal) {
      stdexec::set_value(std::move(inner));
    } else {
      stdexec::set_value(std::move(inner), static_cast<Args&&>(args)...);
    }
  }

  /** @brief Mark failure, then forward the error or a stopped completion. */
  template <typename Error>
  void set_error([[maybe_unused]] Error&& error) && noexcept {
    state->set_failure();
    if constexpr (Terminal) {
      stdexec::set_stopped(std::move(inner));
    } else {
      stdexec::set_error(std::move(inner), static_cast<Error&&>(error));
    }
  }

  /** @brief Mark failure, then forward the stopped completion. */
  void set_stopped() && noexcept {
    state->set_failure();
    stdexec::set_stopped(std::move(inner));
  }

  /** @brief Forward the downstream environment. */
  [[nodiscard]] auto get_env() const noexcept -> decltype(auto) { return stdexec::get_env(inner); }
};

/**
 * @brief Sender adaptor that records completion in handle_state.
 *
 * @tparam Sender Wrapped sender.
 * @tparam Terminal When true, advertise only set_value() and set_stopped() and
 * consume value arguments, making the sender spawnable. When false, preserve
 * the wrapped sender's completion signatures unchanged.
 */
template <typename Sender, bool Terminal>
struct tracked_sender {
  using sender_concept = stdexec::sender_t;

  /** @brief Wrapped sender. */
  Sender inner;

  /** @brief State updated on completion and kept alive by the receiver. */
  std::shared_ptr<handle_state> state;

  /** @brief Compute the completion signatures implied by the tracking mode. */
  template <typename, typename... Env>
  static consteval auto get_completion_signatures() noexcept {
    if constexpr (Terminal) {
      return stdexec::completion_signatures<stdexec::set_value_t(), stdexec::set_stopped_t()>{};
    } else {
      return stdexec::completion_signatures_of_t<Sender, Env...>{};
    }
  }

  /** @brief Connect the wrapped sender through the tracking receiver. */
  template <typename Receiver>
  auto connect(Receiver&& receiver) && {
    using receiver_type = std::remove_cvref_t<Receiver>;
    return stdexec::connect(
        std::move(inner),
        tracked_receiver<Terminal, receiver_type>{ std::move(state), std::forward<Receiver>(receiver) });
  }

  /** @brief Forward the wrapped sender attributes. */
  [[nodiscard]] auto get_env() const noexcept -> decltype(auto) { return stdexec::get_env(inner); }
};

} // namespace detail

/**
 * @brief Create a handle and the task-side state it observes.
 *
 * The returned tuple is designed for structured bindings:
 *
 * @code
 * auto [observer, state] = execution::create_handle_and_state();
 * @endcode
 *
 * The task should hold @c state, report progress through it, and be started or
 * spawned with @c state->make_env(env) so cancellation reaches it. Wrapping the
 * sender in track(sender, state) records success on value completion and
 * failure on error or stopped completion while preserving the sender's
 * completions. Use track_spawnable(sender, state) for stdexec::spawn(), which
 * requires an infallible sender and accepts no value arguments.
 *
 * Typical fire-and-forget use:
 * @code
 * auto [observer, state] = execution::create_handle_and_state();
 * stdexec::spawn(
 *     execution::track_spawnable(work(state), state),
 *     scope.get_token(),
 *     state->make_env(env));
 * @endcode
 * Here @c work is an stdexec::task that co_awaits report_progress() at
 * convenient points and co_returns normally. The handle reports the terminal
 * outcome; the scope owns the operation.
 *
 * @return Tuple of the observation handle and its shared task state.
 */
[[nodiscard]] inline std::tuple<handle, std::shared_ptr<handle_state>> create_handle_and_state() {
  auto state = std::make_shared<handle_state>();
  auto observer = detail::handle_access::make(state);
  return { std::move(observer), std::move(state) };
}

/**
 * @brief Record the completion of @p sender in a handle_state.
 *
 * The adaptor preserves the wrapped sender's value, error, and stopped
 * completions unchanged. Value completion marks success; error and stopped
 * completions mark failure and continue to propagate. The state is held by the
 * connected receiver for the lifetime of the operation, so the operation can
 * outlive every handle.
 *
 * The recorded status describes the completion observed at this adaptor. If a
 * downstream algorithm recovers an error, the handle still reports the failure
 * unless the adaptor is placed outside the recovery.
 *
 * @param sender Sender to wrap.
 * @param state Task-side state; must be non-null.
 * @return Sender that forwards @p sender's completions and updates @p state.
 */
template <stdexec::sender Sender>
[[nodiscard]] auto track(Sender&& sender, std::shared_ptr<handle_state> state) {
  return detail::tracked_sender<std::remove_cvref_t<Sender>, false>{ std::forward<Sender>(sender), std::move(state) };
}

/**
 * @brief Record completion in a handle_state with a spawnable sender.
 *
 * This is the terminal variant of track(). The resulting sender advertises
 * only set_value() and set_stopped(): successful completion reports success and
 * discards the wrapped sender's value arguments; error and stopped completions
 * report failure and complete downstream as stopped. It has no set_error
 * completion, so stdexec::spawn() accepts it, and it matches the no-value
 * receiver that spawn() uses.
 *
 * Prefer track() when value or error propagation matters. Use this adaptor
 * when the operation is launched fire-and-forget into a scope and the handle
 * alone reports the outcome.
 *
 * @param sender Sender to wrap.
 * @param state Task-side state; must be non-null.
 * @return Spawnable sender that updates @p state.
 */
template <stdexec::sender Sender>
[[nodiscard]] auto track_spawnable(Sender&& sender, std::shared_ptr<handle_state> state) {
  return detail::tracked_sender<std::remove_cvref_t<Sender>, true>{ std::forward<Sender>(sender), std::move(state) };
}

/**
 * @brief Sender that reports progress to @p state and then completes with void.
 *
 * Intended for @c co_await inside an stdexec task or for composition in a
 * pipeline. The sender always completes successfully; it does not fail the
 * surrounding operation when the state is already terminal.
 */
[[nodiscard]] inline stdexec::sender auto report_progress(std::shared_ptr<handle_state> state, float value) {
  return stdexec::then(stdexec::just(), [state = std::move(state), value]() noexcept {
    if (state) {
      state->set_progress(value);
    }
  });
}

/**
 * @brief Sender that reports success to @p state and then completes with void.
 *
 * The first terminal report wins, so this is a no-op if the state already
 * completed with failure.
 */
[[nodiscard]] inline stdexec::sender auto report_success(std::shared_ptr<handle_state> state) {
  return stdexec::then(stdexec::just(), [state = std::move(state)]() noexcept {
    if (state) {
      state->set_success();
    }
  });
}

/**
 * @brief Sender that reports failure to @p state and then completes with void.
 *
 * The sender still completes successfully so it can be used to record a
 * failure without short-circuiting the surrounding sender chain. Use track()
 * when the error must also propagate to downstream receivers.
 */
[[nodiscard]] inline stdexec::sender auto report_failure(std::shared_ptr<handle_state> state) {
  return stdexec::then(stdexec::just(), [state = std::move(state)]() noexcept {
    if (state) {
      state->set_failure();
    }
  });
}

} // namespace execution
} // namespace runtime
} // namespace cyberverse
