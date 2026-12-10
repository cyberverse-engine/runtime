/**
 * @file handle_impl.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Internal observer base and completion-tracking adaptors for handle
 * @version 0.2
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <atomic>
#include <chrono>
#include <exception>
#include <expected>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <stdexec/execution.hpp>

namespace cyberverse {
namespace runtime {
namespace execution {

/*
 * Forward declarations. handle.hpp declares these with the public default
 * template arguments before including this header, and this header must not
 * include handle.hpp because handle.hpp includes it before the public types are
 * defined. Repeating the declarations without default arguments is valid.
 */
template <typename R, typename E>
class handle;
template <typename R, typename E>
class handle_state;

namespace detail {

/**
 * @brief Marks a state as expecting a terminal report from a tracking adaptor.
 *
 * The tracking adaptors mark the state when their receiver is connected, which
 * is the moment the operation is about to be started. handle_state can then
 * report a state that is destroyed without a terminal outcome in debug builds.
 * States that are never connected (for example because submission failed before
 * the operation was spawned) are not marked and stay silent.
 */
struct completion_marker {
  /**
   * @brief Mark @p state as expecting exactly one terminal report.
   *
   * @tparam R Result type of the state.
   * @tparam E Error type of the state.
   * @param state State owned by the tracking operation; must be non-null.
   */
  template <typename R, typename E>
  static void mark(handle_state<R, E>& state) noexcept {
    state.completion_expected_.store(true, std::memory_order_release);
  }
};

/**
 * @brief Result slot of a handle_state.
 *
 * The primary template stores a non-void result value. The void
 * specialization stores nothing, so handle_state<void, E> carries no result
 * payload. Keeping the slot in one helper lets handle_state stay a single
 * class template instead of an additional specialization.
 *
 * @tparam R Stored result type; void is supported by the specialization.
 */
template <typename R>
struct value_slot {
  /** @brief Result value; engaged once success has been published. */
  std::optional<R> value;

  /** @brief Whether take_value() already moved the value out. */
  std::atomic<bool> taken{ false };
};

/** @brief void result slot: handle_state<void, E> stores no value. */
template <>
struct value_slot<void> {};

/**
 * @brief Payload writer for a terminal outcome that stores no payload.
 *
 * handle_state::publish_terminal() takes a payload writer; a void result and a
 * stopped outcome use this writer so both paths share one publication routine.
 */
struct no_payload {
  void operator()() const noexcept {}
};

/**
 * @brief Construction seam for handle.
 *
 * handle has no public state-taking constructor so that every non-empty handle
 * is paired with the shared state created by create_handle_and_state() or
 * spawn_scope_handle().
 *
 * @tparam R Result type of the observed operation.
 * @tparam E Error type of the observed operation.
 */
template <typename R, typename E>
struct handle_access;

/**
 * @brief Observation implementation shared by handle<R, E> and handle<void, E>.
 *
 * This class owns the only data member of a handle: a shared_ptr to the
 * task-side state. It implements every observer that does not depend on the
 * result type, so the two public handle specializations only add value
 * accessors and the construction seam.
 *
 * Empty-handle semantics: with a null state status() reports
 * handle_status::unattached, progress() is 0, cancel() is a no-op, wait()
 * returns false immediately, wait_timeout() returns false, and the payload
 * accessors throw std::logic_error. This is the behavior of a
 * default-constructed or moved-from handle.
 *
 * All observers are safe to call concurrently from different threads on
 * distinct handle copies. Result and error access is not synchronized among
 * concurrent readers or movers: the caller must not move a payload out of the
 * shared state while another thread is reading it.
 *
 * @tparam State handle_state specialization observed by this view.
 */
template <typename State>
class handle_view {
public:
  /** @brief Error type reported by the observed state. */
  using error_type = typename State::error_type;

  /** @brief Construct an empty view associated with no task state. */
  handle_view() noexcept = default;

  handle_view(const handle_view&) = default;
  handle_view(handle_view&&) noexcept = default;
  handle_view& operator=(const handle_view&) = default;
  handle_view& operator=(handle_view&&) noexcept = default;
  ~handle_view() = default;

  /**
   * @brief Current observation status; never throws.
   *
   * Returns handle_status::unattached for an empty handle, so a poll loop such
   * as `while (handle.status() == handle_status::running)` terminates instead
   * of spinning forever. A caller that later reads the payload must still
   * distinguish unattached from a terminal outcome, which the payload
   * accessors enforce by throwing.
   */
  [[nodiscard]] handle_status status() const noexcept { return state_ ? state_->status() : handle_status::unattached; }

  /** @brief Last accepted progress in [0, 1]; 0 when empty. */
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
    return state_ && state_->status() == handle_status::running && !state_->stop_requested();
  }

  /**
   * @brief Request cooperative cancellation.
   *
   * Idempotent and non-blocking. No-op for an empty handle or a completed task.
   * The task must observe the shared stop token for this to have any effect.
   */
  void cancel() noexcept {
    if (state_ && state_->status() == handle_status::running) {
      (void)state_->request_stop();
    }
  }

  /**
   * @brief Block until a terminal outcome is reported.
   *
   * @return true if the handle was attached and the operation reached a
   * terminal outcome; false for an empty handle, which returns immediately.
   * The return value is the only way to tell "waited for a real operation" from
   * "waited for nothing", so callers must not ignore it.
   */
  [[nodiscard]] bool wait() const {
    if (!state_) {
      return false;
    }
    state_->wait();
    return true;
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

  /**
   * @brief Borrow the error reported by a failed completion.
   *
   * @throws std::logic_error if the handle is empty, if the operation did not
   * fail with an error, or if another observer already took the error.
   * The reference remains valid while the shared state is alive.
   */
  [[nodiscard]] const error_type& error() const {
    check_error_readable();
    return *state_->error_;
  }

  /**
   * @brief Move the error out of a failed completion.
   *
   * @throws std::logic_error if the handle is empty, if the operation did not
   * fail with an error, or if the error was already taken. The first caller
   * wins; a concurrent second caller throws instead of observing a moved-from
   * value. Other handle copies observe the moved-from error slot afterwards.
   */
  [[nodiscard]] error_type&& take_error() {
    check_error_readable();
    if (state_->error_taken_.exchange(true, std::memory_order_acq_rel)) {
      throw std::logic_error("handle error was already taken");
    }
    return std::move(*state_->error_);
  }

private:
  /** @brief Validate that error()/take_error() may read the error payload. */
  void check_error_readable() const {
    if (!state_) {
      throw std::logic_error("handle::error() on an unattached handle");
    }
    if (state_->status() != handle_status::error) {
      throw std::logic_error("handle::error() requires a failed operation");
    }
    if (state_->error_taken_.load(std::memory_order_acquire)) {
      throw std::logic_error("handle error was already taken");
    }
  }

protected:
  /**
   * @brief Attach the view to a shared task state.
   *
   * Precondition: @p state is non-null. Only the public handle specializations
   * construct this view, through detail::handle_access.
   */
  explicit handle_view(std::shared_ptr<State> state) noexcept : state_(std::move(state)) {}

  /** @brief Shared task state, null for an empty view. */
  std::shared_ptr<State> state_;
};

/**
 * @brief Receiver adaptor that records completion in a handle_state.
 *
 * @tparam Terminal When true, downstream only sees set_value() for success and
 * set_stopped() for failure/error/stopped. This makes the connected sender
 * suitable for stdexec::spawn(), whose receiver accepts no value arguments and
 * no errors. When false, the original value and error completions are
 * forwarded unchanged.
 * @tparam Receiver Downstream receiver.
 * @tparam State handle_state specialization updated on completion.
 */
template <bool Terminal, typename Receiver, typename State>
struct tracked_receiver {
  using receiver_concept = stdexec::receiver_t;

  /** @brief State updated on completion and kept alive for the operation. */
  std::shared_ptr<State> state;

  /** @brief Downstream receiver. */
  Receiver inner;

  /**
   * @brief Attach the state and mark it as expecting a terminal report.
   *
   * The marking happens here, at connect time, rather than when the sender is
   * built: a tracking sender that is never connected (for example because a
   * submission failed before spawning) must not make handle_state report an
   * abandoned operation.
   *
   * @param state_ State updated on completion; must be non-null.
   * @param inner_ Downstream receiver.
   */
  tracked_receiver(std::shared_ptr<State> state_, Receiver&& inner_) noexcept
      : state(std::move(state_)), inner(std::move(inner_)) {
    if constexpr (Terminal) {
      completion_marker::mark(*state);
    }
  }

  /**
   * @brief Record success and forward the value completion.
   *
   * The value is stored before any downstream completion is delivered, so an
   * observer that sees handle_status::success with acquire semantics can read
   * value().
   *
   * The terminal variant moves the tracked value into the state and discards
   * it downstream. The non-terminal variant copies the value so the wrapped
   * sender's completion is forwarded unchanged; a result type whose copy can
   * throw must be used with track_spawnable() instead.
   */
  template <typename... Args>
  void set_value(Args&&... args) && noexcept {
    using value_type = typename State::value_type;
    if constexpr (std::is_void_v<value_type>) {
      state->set_value();
    } else {
      static_assert(sizeof...(Args) == 1, "handle<R, E> expects a single value completion to store R");
      if constexpr (Terminal) {
        static_assert(std::is_nothrow_constructible_v<value_type, Args...>,
                      "track_spawnable() requires R to be nothrow constructible from the completion value");
        state->set_value(static_cast<Args&&>(args)...);
      } else {
        static_assert(std::is_nothrow_constructible_v<value_type, Args&...>,
                      "track() copies the value, so R must be nothrow copy constructible; use track_spawnable() "
                      "for move-only or throwing-copy results");
        state->set_value(args...);
      }
    }

    if constexpr (Terminal) {
      stdexec::set_value(std::move(inner));
    } else {
      stdexec::set_value(std::move(inner), static_cast<Args&&>(args)...);
    }
  }

  /**
   * @brief Record failure and forward the error or a stopped completion.
   *
   * The error is stored before the downstream completion is delivered, so an
   * observer that sees handle_status::error with acquire semantics can read
   * error().
   *
   * The terminal variant moves the tracked error into the state. The
   * non-terminal variant copies it so the wrapped sender's error completion is
   * forwarded unchanged; an error type whose copy can throw must be used with
   * track_spawnable() instead.
   */
  template <typename Error>
  void set_error(Error&& error) && noexcept {
    using error_type = typename State::error_type;
    if constexpr (Terminal) {
      static_assert(std::is_nothrow_constructible_v<error_type, Error>,
                    "track_spawnable() requires E to be nothrow constructible from the completion error");
      state->set_error(static_cast<Error&&>(error));
      stdexec::set_stopped(std::move(inner));
    } else {
      static_assert(std::is_nothrow_constructible_v<error_type, Error&>,
                    "track() copies the error, so E must be nothrow copy constructible; use track_spawnable() "
                    "for move-only or throwing-copy errors");
      state->set_error(error);
      stdexec::set_error(std::move(inner), static_cast<Error&&>(error));
    }
  }

  /** @brief Record stopped completion and forward the stopped completion. */
  void set_stopped() && noexcept {
    state->set_stopped();
    stdexec::set_stopped(std::move(inner));
  }

  /** @brief Forward the downstream environment. */
  [[nodiscard]] auto get_env() const noexcept -> decltype(auto) { return stdexec::get_env(inner); }
};

/**
 * @brief Sender adaptor that records completion in a handle_state.
 *
 * @tparam Sender Wrapped sender.
 * @tparam Terminal When true, advertise only set_value() and set_stopped() and
 * consume value arguments, making the sender spawnable. When false, preserve
 * the wrapped sender's completion signatures unchanged.
 * @tparam State handle_state specialization updated on completion.
 */
template <typename Sender, bool Terminal, typename State>
struct tracked_sender {
  using sender_concept = stdexec::sender_t;

  /** @brief Wrapped sender. */
  Sender inner;

  /** @brief State updated on completion and kept alive by the receiver. */
  std::shared_ptr<State> state;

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
        tracked_receiver<Terminal, receiver_type, State>{ std::move(state), std::forward<Receiver>(receiver) });
  }

  /** @brief Forward the wrapped sender attributes. */
  [[nodiscard]] auto get_env() const noexcept -> decltype(auto) { return stdexec::get_env(inner); }
};

/**
 * @brief Receiver adaptor that maps a completion into a handle_state.
 *
 * The wrapped sender's value completion is passed to Map::from_value, which
 * returns std::expected<R, E>: an engaged expected stores R and reports
 * success, an unengaged one stores E and reports failure. An error completion
 * is passed to Map::from_error and stored as E. A stopped completion reports
 * stopped without consulting the map.
 *
 * The adaptor advertises only set_value() and set_stopped() downstream, so the
 * resulting sender is spawnable by stdexec::spawn(). Both map operations must
 * be noexcept, because a receiver completion cannot throw.
 *
 * @tparam Map Compile-time mapping policy; see track_mapped().
 * @tparam Receiver Downstream receiver.
 * @tparam State handle_state specialization updated on completion.
 */
template <typename Map, typename Receiver, typename State>
struct mapped_receiver {
  using receiver_concept = stdexec::receiver_t;

  /** @brief State updated on completion and kept alive for the operation. */
  std::shared_ptr<State> state;

  /** @brief Downstream receiver. */
  Receiver inner;

  /**
   * @brief Attach the state and mark it as expecting a terminal report.
   *
   * @param state_ State updated on completion; must be non-null.
   * @param inner_ Downstream receiver.
   */
  mapped_receiver(std::shared_ptr<State> state_, Receiver&& inner_) noexcept
      : state(std::move(state_)), inner(std::move(inner_)) {
    completion_marker::mark(*state);
  }

  /**
   * @brief Map a value completion into a success or a failure.
   *
   * @tparam Args Value completion arguments.
   * @param args Value completion arguments forwarded to Map::from_value.
   */
  template <typename... Args>
  void set_value(Args&&... args) && noexcept {
    using value_type = typename State::value_type;
    using error_type = typename State::error_type;
    using mapped_type = std::remove_cvref_t<decltype(Map::from_value(static_cast<Args&&>(args)...))>;

    static_assert(std::same_as<mapped_type, std::expected<value_type, error_type>>,
                  "track_mapped() requires Map::from_value() to return std::expected<R, E>");
    static_assert(noexcept(Map::from_value(static_cast<Args&&>(args)...)),
                  "track_mapped() requires Map::from_value() to be noexcept");

    std::expected<value_type, error_type> mapped = Map::from_value(static_cast<Args&&>(args)...);
    if (mapped.has_value()) {
      if constexpr (std::is_void_v<value_type>) {
        state->set_value();
      } else {
        static_assert(std::is_nothrow_constructible_v<value_type, value_type&&>,
                      "track_mapped() requires R to be nothrow move constructible");
        state->set_value(std::move(*mapped));
      }
    } else {
      static_assert(std::is_nothrow_constructible_v<error_type, error_type&&>,
                    "track_mapped() requires E to be nothrow move constructible");
      state->set_error(std::move(mapped.error()));
    }
    stdexec::set_value(std::move(inner));
  }

  /**
   * @brief Map an error completion into the handle state error.
   *
   * @tparam Error Error completion type.
   * @param error Error completion forwarded to Map::from_error.
   */
  template <typename Error>
  void set_error(Error&& error) && noexcept {
    using error_type = typename State::error_type;
    using mapped_type = std::remove_cvref_t<decltype(Map::from_error(static_cast<Error&&>(error)))>;

    static_assert(std::same_as<mapped_type, error_type>, "track_mapped() requires Map::from_error() to return E");
    static_assert(noexcept(Map::from_error(static_cast<Error&&>(error))),
                  "track_mapped() requires Map::from_error() to be noexcept");

    state->set_error(Map::from_error(static_cast<Error&&>(error)));
    stdexec::set_stopped(std::move(inner));
  }

  /** @brief Record a stopped completion without consulting the map. */
  void set_stopped() && noexcept {
    state->set_stopped();
    stdexec::set_stopped(std::move(inner));
  }

  /** @brief Forward the downstream environment. */
  [[nodiscard]] auto get_env() const noexcept -> decltype(auto) { return stdexec::get_env(inner); }
};

/**
 * @brief Sender adaptor that maps completions into a handle_state.
 *
 * The terminal counterpart of tracked_sender: the wrapped sender's completions
 * are mapped by Map and the adaptor advertises only set_value_t() and
 * set_stopped_t(), so it can be passed to stdexec::spawn().
 *
 * @tparam Sender Wrapped sender.
 * @tparam Map Compile-time mapping policy.
 * @tparam State handle_state specialization updated on completion.
 */
template <typename Sender, typename Map, typename State>
struct mapped_sender {
  using sender_concept = stdexec::sender_t;

  /** @brief Wrapped sender. */
  Sender inner;

  /** @brief State updated on completion and kept alive by the receiver. */
  std::shared_ptr<State> state;

  /** @brief Advertise the terminal completion signatures produced by the map. */
  template <typename, typename... Env>
  static consteval auto get_completion_signatures() noexcept {
    return stdexec::completion_signatures<stdexec::set_value_t(), stdexec::set_stopped_t()>{};
  }

  /** @brief Connect the wrapped sender through the mapping receiver. */
  template <typename Receiver>
  auto connect(Receiver&& receiver) && {
    using receiver_type = std::remove_cvref_t<Receiver>;
    return stdexec::connect(
        std::move(inner),
        mapped_receiver<Map, receiver_type, State>{ std::move(state), std::forward<Receiver>(receiver) });
  }

  /** @brief Forward the wrapped sender attributes. */
  [[nodiscard]] auto get_env() const noexcept -> decltype(auto) { return stdexec::get_env(inner); }
};

} // namespace detail

} // namespace execution
} // namespace runtime
} // namespace cyberverse
