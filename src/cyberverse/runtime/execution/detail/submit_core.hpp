/**
 * @file submit_core.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Shared sender-composition core for scheduler and task_scope submissions
 * @version 0.1
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */

#pragma once

#include <memory>
#include <system_error>
#include <utility>

#include <exec/static_thread_pool.hpp>
#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/detail/stop_source.hpp"
#include "cyberverse/runtime/execution/error.hpp"
#include "cyberverse/runtime/execution/handle.hpp"

/*
 * This header is included after schedule_options is visible (scheduler.hpp
 * defines it before including its detail headers); the error symbols come from
 * execution/error.hpp, which this header includes directly. It holds everything
 * that is identical between a
 * scheduler and a task_scope submission: wrapping the user sender with the
 * owner's stop token, scheduling it on the pool, tracking/mapping its
 * completion, and building the expected-returning public wrappers.
 *
 * The owner keeps its own lifecycle state, lock, counting scope, and pool
 * ownership; it only provides:
 *
 *   template <class Build>
 *   std::error_code submit_with(Build&& build);
 *
 * which must serialize the call with its own close(), reject the submission
 * with its lifecycle error, hand build() the pool scheduler, a base
 * environment, and the owner-wide stop token, adapt the returned sender to the
 * spawnable form, and associate it with the owner's counting scope.
 */

namespace cyberverse {
namespace runtime {
namespace execution {
namespace detail {

/**
 * @brief Adapt an arbitrary sender into a spawnable terminal sender.
 *
 * Values are discarded, errors are consumed, and stopped completions become
 * successful values. The resulting sender has only a set_value_t() completion,
 * which is what stdexec::spawn requires because it has no receiver to deliver
 * values or errors to.
 */
template <stdexec::sender Sender>
[[nodiscard]] auto make_spawnable(Sender&& sender) {
  return stdexec::upon_stopped(stdexec::upon_error(stdexec::then(std::forward<Sender>(sender),
                                                                 [](auto&&...) noexcept {
                                                                 }),
                                                   [](auto&&) noexcept {
                                                   }),
                               []() noexcept {
                               });
}

/**
 * @brief Stop token that reports stop when either of two tokens is stopped.
 *
 * Tracked submissions need to observe two independent cancellation sources:
 * the scheduler-wide token requested by close() and the per-task token owned by
 * the observing handle state. stdexec can only answer one get_stop_token()
 * query per operation, so the two tokens are fused into this adaptor and
 * installed together through make_stop_env().
 *
 * Both underlying tokens are inplace_stop_token values borrowed from sources
 * that must outlive the token. For the scheduler-wide source that is the
 * scheduler itself; for the per-task source it is the handle_state kept alive
 * by the tracked receiver.
 *
 * The type satisfies stdexec's stoppable_token concept: it is copyable,
 * equality comparable, reports stop_requested()/stop_possible() without
 * throwing, and exposes a callback_type that registers a single callback on
 * both sources and invokes it at most once.
 */
class fused_stop_token {
public:
  /** @brief Create a token that is not stopped and cannot be stopped. */
  fused_stop_token() noexcept = default;

  /** @brief Fuse two borrowed tokens. */
  fused_stop_token(stdexec::inplace_stop_token first, stdexec::inplace_stop_token second) noexcept
      : first_(first), second_(second) {}

  fused_stop_token(const fused_stop_token&) noexcept = default;
  fused_stop_token& operator=(const fused_stop_token&) noexcept = default;
  ~fused_stop_token() = default;

  /** @brief Whether either underlying source has been stopped. */
  [[nodiscard]] bool stop_requested() const noexcept { return first_.stop_requested() || second_.stop_requested(); }

  /** @brief Whether either underlying source can ever be stopped. */
  [[nodiscard]] bool stop_possible() const noexcept { return first_.stop_possible() || second_.stop_possible(); }

  friend bool operator==(const fused_stop_token&, const fused_stop_token&) noexcept = default;

  /**
   * @brief Callback registered on both underlying tokens.
   *
   * The callback is invoked at most once even when both sources stop. The
   * atomic guard is required because the two sources may be stopped from
   * different threads.
   */
  template <typename Callback>
  class callback_type {
  public:
    /** @brief Register @p callback on both tokens. */
    template <typename Cb>
    callback_type(fused_stop_token token, Cb&& callback)
        : callback_(std::forward<Cb>(callback))
        , first_(token.first_, notify{ this })
        , second_(token.second_, notify{ this }) {}

    callback_type(const callback_type&) = delete;
    callback_type& operator=(const callback_type&) = delete;
    callback_type(callback_type&&) = delete;
    callback_type& operator=(callback_type&&) = delete;
    ~callback_type() = default;

  private:
    /** @brief Shared callback trampoline bound to the owning callback_type. */
    struct notify {
      callback_type* self;

      void operator()() noexcept {
        if (!self->called_.exchange(true, std::memory_order_relaxed)) {
          self->callback_();
        }
      }
    };

    Callback callback_;

    /** @brief Ensures the callback runs once when both sources stop. */
    std::atomic<bool> called_{ false };

    stdexec::inplace_stop_callback<notify> first_;
    stdexec::inplace_stop_callback<notify> second_;
  };

private:
  stdexec::inplace_stop_token first_;
  stdexec::inplace_stop_token second_;
};

/**
 * @brief Submit an arbitrary sender through an owner.
 *
 * The owner's stop token is installed in the operation environment inside the
 * starts_on hop, so a queued operation is still started and can observe
 * cancellation instead of being dropped by the pool.
 *
 * @tparam Owner Owner providing submit_with(); see the file comment.
 * @tparam Sender Sender to execute.
 * @param owner Owner that spawns and tracks the operation.
 * @param sender Sender to execute.
 * @param options Reserved scheduling preferences.
 * @return The owner's submission error, or an empty error code.
 */
template <typename Owner, stdexec::sender Sender>
std::error_code submit_on(Owner& owner, Sender&& sender, schedule_options options) {
  (void)options;
  return owner.submit_with([&sender](exec::static_thread_pool::scheduler pool_scheduler,
                                     auto& base_env,
                                     stdexec::inplace_stop_token owner_stop_token) {
    return stdexec::starts_on(
        pool_scheduler, stdexec::write_env(std::forward<Sender>(sender), make_stop_env(base_env, owner_stop_token)));
  });
}

/**
 * @brief Submit a sender and record its terminal outcome in a handle_state.
 *
 * The state's stop token is fused with the owner-wide token, so the observing
 * handle can request cancellation of this operation only.
 *
 * @tparam Owner Owner providing submit_with(); see the file comment.
 * @tparam R Result type observed on success.
 * @tparam E Error type observed on failure.
 * @tparam Sender Sender to execute.
 * @param owner Owner that spawns and tracks the operation.
 * @param sender Sender to execute.
 * @param state Shared task state; must be non-null.
 * @param options Reserved scheduling preferences.
 * @return The owner's submission error, or an empty error code.
 */
template <typename Owner, typename R, typename E, stdexec::sender Sender>
std::error_code
submit_tracked_on(Owner& owner, Sender&& sender, std::shared_ptr<handle_state<R, E>> state, schedule_options options) {
  (void)options;
  if (!state) {
    return make_error_code(scheduler_errc::invalid_argument);
  }

  // Capture the token before moving the state into the tracked receiver. The
  // tracked receiver keeps the state, and therefore the stop source behind this
  // token, alive for the lifetime of the operation.
  const stdexec::inplace_stop_token per_task_token = state->stop_token();
  return owner.submit_with(
      [&sender, state = std::move(state), per_task_token](exec::static_thread_pool::scheduler pool_scheduler,
                                                          auto& base_env,
                                                          stdexec::inplace_stop_token owner_stop_token) mutable {
        auto env = make_stop_env(base_env, fused_stop_token{ owner_stop_token, per_task_token });
        return track_spawnable(
            stdexec::starts_on(pool_scheduler, stdexec::write_env(std::forward<Sender>(sender), std::move(env))),
            std::move(state));
      });
}

/**
 * @brief Submit a sender and map its completion through a compile-time policy.
 *
 * Identical to submit_tracked_on(), except that the terminal sender is built
 * with track_mapped<Map>(): value completions become success or error payloads
 * through Map::from_value(), and error completions become E through
 * Map::from_error().
 *
 * @tparam Map Mapping policy accepted by track_mapped().
 * @tparam Owner Owner providing submit_with(); see the file comment.
 * @tparam R Result type observed on success; must equal Map::value_type.
 * @tparam E Error type observed on failure; must equal Map::error_type.
 * @tparam Sender Sender to execute.
 * @param owner Owner that spawns and tracks the operation.
 * @param sender Sender to execute.
 * @param state Shared task state; must be non-null.
 * @param options Reserved scheduling preferences.
 * @return The owner's submission error, or an empty error code.
 */
template <typename Map, typename Owner, typename R, typename E, stdexec::sender Sender>
std::error_code
submit_mapped_on(Owner& owner, Sender&& sender, std::shared_ptr<handle_state<R, E>> state, schedule_options options) {
  (void)options;
  if (!state) {
    return make_error_code(scheduler_errc::invalid_argument);
  }

  const stdexec::inplace_stop_token per_task_token = state->stop_token();
  return owner.submit_with(
      [&sender, state = std::move(state), per_task_token](exec::static_thread_pool::scheduler pool_scheduler,
                                                          auto& base_env,
                                                          stdexec::inplace_stop_token owner_stop_token) mutable {
        auto env = make_stop_env(base_env, fused_stop_token{ owner_stop_token, per_task_token });
        return track_mapped<Map>(
            stdexec::starts_on(pool_scheduler, stdexec::write_env(std::forward<Sender>(sender), std::move(env))),
            std::move(state));
      });
}

/**
 * @brief Create the state for a tracked submission and return the observer.
 *
 * @tparam Owner Owner providing submit_tracked().
 * @tparam R Result type observed on success; void discards values.
 * @tparam E Error type observed on failure.
 * @tparam Sender Sender to execute.
 * @param owner Owner that spawns and tracks the operation.
 * @param sender Sender to execute.
 * @param options Reserved scheduling preferences.
 * @return The observing handle on success; the submission error otherwise.
 */
template <typename R = void, typename E = std::exception_ptr, typename Owner, stdexec::sender Sender>
[[nodiscard]] std::expected<handle<R, E>, std::error_code>
submit_tracked_expected(Owner& owner, Sender&& sender, schedule_options options) {
  try {
    auto [observer, state] = create_handle_and_state<R, E>();
    const std::error_code error = submit_tracked_on(owner, std::forward<Sender>(sender), std::move(state), options);
    if (error) {
      return std::unexpected(error);
    }
    return observer;
  } catch (...) {
    return std::unexpected(make_error_code(scheduler_errc::submit_failed));
  }
}

/**
 * @brief Create the state for a mapped submission and return the observer.
 *
 * @tparam Map Mapping policy accepted by track_mapped().
 * @tparam Owner Owner providing submit_mapped().
 * @tparam Sender Sender to execute.
 * @param owner Owner that spawns and tracks the operation.
 * @param sender Sender to execute.
 * @param options Reserved scheduling preferences.
 * @return The observing handle on success; the submission error otherwise.
 */
template <typename Map, typename Owner, stdexec::sender Sender>
[[nodiscard]] std::expected<handle<typename Map::value_type, typename Map::error_type>, std::error_code>
submit_mapped_expected(Owner& owner, Sender&& sender, schedule_options options) {
  using value_type = typename Map::value_type;
  using error_type = typename Map::error_type;
  try {
    auto [observer, state] = create_handle_and_state<value_type, error_type>();
    const std::error_code error = submit_mapped_on<Map>(owner, std::forward<Sender>(sender), std::move(state), options);
    if (error) {
      return std::unexpected(error);
    }
    return observer;
  } catch (...) {
    return std::unexpected(make_error_code(scheduler_errc::submit_failed));
  }
}

} // namespace detail
} // namespace execution
} // namespace runtime
} // namespace cyberverse
