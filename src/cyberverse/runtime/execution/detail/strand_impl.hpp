/**
 * @file strand_impl.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Internal serial execution state for strand
 * @version 0.3
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <memory>
#include <mutex>
#include <system_error>
#include <utility>

#include <exec/static_thread_pool.hpp>
#include <stdexec/execution.hpp>

// scheduler.hpp defines schedule_options and error.hpp defines the execution
// error symbols; both are needed below.
#include "cyberverse/runtime/execution/error.hpp"
#include "cyberverse/runtime/execution/scheduler.hpp"

#include "cyberverse/runtime/execution/detail/scope_state.hpp"
#include "cyberverse/runtime/execution/detail/stop_source.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {
namespace detail {

/**
 * @brief One-shot FIFO handoff between two consecutive strand submissions.
 *
 * A gate is created for every accepted submission. The submission spawned
 * before it waits on this gate, and the submission itself opens the gate on
 * every completion path (value, error, or stopped). A gate can be opened only
 * once; open() is idempotent.
 *
 * The gate stores waiters as an intrusive singly-linked list. A strand chains
 * exactly one successor per submission, so a gate normally has at most one
 * waiter, but the list keeps the implementation independent of that invariant.
 *
 * Thread safety: wait_or_open() and open() may be called concurrently.
 */
class strand_gate {
public:
  /**
   * @brief Intrusive waiter registered with a gate.
   *
   * Waiter storage belongs to the waiting operation state; the gate only
   * stores a pointer. The waiter must remain alive and registered until the
   * gate notifies it or the gate is destroyed. A strand gate is kept alive by
   * the chain that owns it, so a registered waiter always outlives the gate.
   */
  struct waiter {
    /** @brief Next waiter in the gate FIFO. */
    waiter* next = nullptr;

    /** @brief Completes the waiting operation. Must be noexcept. */
    void (*notify)(waiter&) noexcept = nullptr;
  };

  strand_gate() = default;

  strand_gate(const strand_gate&) = delete;
  strand_gate& operator=(const strand_gate&) = delete;
  strand_gate(strand_gate&&) = delete;
  strand_gate& operator=(strand_gate&&) = delete;

  ~strand_gate() = default;

  /**
   * @brief Register a waiter, or report that the gate is already open.
   *
   * @param waiter Waiter to register; notify must already be set.
   * @return true when the gate is already open and the caller must complete
   *         immediately; false when the waiter was appended to the FIFO.
   */
  [[nodiscard]] bool wait_or_open(waiter& waiter) noexcept {
    std::lock_guard lock(mutex_);
    if (open_) {
      return true;
    }

    waiter.next = nullptr;
    if (tail_ == nullptr) {
      head_ = &waiter;
    } else {
      tail_->next = &waiter;
    }
    tail_ = &waiter;
    return false;
  }

  /**
   * @brief Open the gate and notify every registered waiter.
   *
   * The notification runs outside the internal lock because a waiter resumes
   * user work. Notifying may destroy the waiter's operation state, so the
   * notification loop reads the next link before invoking notify.
   */
  void open() noexcept {
    waiter* waiters = nullptr;
    {
      std::lock_guard lock(mutex_);
      if (open_) {
        return;
      }
      open_ = true;
      waiters = head_;
      head_ = nullptr;
      tail_ = nullptr;
    }

    for (waiter* current = waiters; current != nullptr;) {
      waiter* next = current->next;
      current->notify(*current);
      current = next;
    }
  }

private:
  /** @brief Serializes open() with waiter registration. */
  std::mutex mutex_;

  /** @brief Whether the gate has been opened. */
  bool open_ = false;

  /** @brief Head of the waiter FIFO. */
  waiter* head_ = nullptr;

  /** @brief Tail of the waiter FIFO. */
  waiter* tail_ = nullptr;
};

/**
 * @brief Sender that completes once its predecessor gate opens.
 *
 * A null gate means there is no predecessor, so the sender completes in
 * start(). The sender only ever completes with set_value_t(); a strand
 * submission is not cancelled, and the gate is opened on every completion path
 * of the predecessor.
 *
 * The operation state derives from strand_gate::waiter so registering with the
 * gate does not need a separate allocation or type-erased callback.
 */
struct strand_turn {
  using sender_concept = stdexec::sender_tag;
  using completion_signatures = stdexec::completion_signatures<stdexec::set_value_t()>;

  /** @brief Predecessor gate; null for the first submission of a strand. */
  std::shared_ptr<strand_gate> gate_;

  /** @brief Sender attributes are environment-independent. */
  [[nodiscard]] stdexec::env<> get_env() const noexcept { return {}; }

  template <class Receiver>
  class operation : public strand_gate::waiter {
  public:
    operation(Receiver receiver, std::shared_ptr<strand_gate> gate)
        : receiver_(std::move(receiver)), gate_(std::move(gate)) {
      this->notify = &operation::notify_waiter;
    }

    operation(const operation&) = delete;
    operation& operator=(const operation&) = delete;
    operation(operation&&) = delete;
    operation& operator=(operation&&) = delete;

    ~operation() = default;

    void start() noexcept {
      if (gate_ == nullptr || gate_->wait_or_open(*this)) {
        stdexec::set_value(std::move(receiver_));
      }
    }

  private:
    static void notify_waiter(strand_gate::waiter& waiter) noexcept {
      auto& self = static_cast<operation&>(waiter);
      stdexec::set_value(std::move(self.receiver_));
    }

    Receiver receiver_;
    std::shared_ptr<strand_gate> gate_;
  };

  template <class Receiver>
  [[nodiscard]] operation<Receiver> connect(Receiver receiver) && {
    return operation<Receiver>{ std::move(receiver), std::move(gate_) };
  }
};

/**
 * @brief Build one serialized strand step.
 *
 * The returned sender waits for @p previous, runs @p body, and then opens
 * @p next on every completion path. The body is dispatched with starts_on
 * instead of running inline in the predecessor's completion: the thread pool
 * worker stacks can be small, so running an arbitrarily long backlog inline
 * would nest one completion per queued task.
 *
 * @param previous Gate of the previous submission; null for the first one.
 * @param body Sender submitted by the caller.
 * @param pool_scheduler Scheduler of the owning pool.
 * @param next Gate of this submission.
 * @return Sender that completes with set_value_t() only.
 */
template <stdexec::sender Sender>
[[nodiscard]] auto make_serialized_step(std::shared_ptr<strand_gate> previous,
                                        Sender&& body,
                                        exec::static_thread_pool::scheduler pool_scheduler,
                                        std::shared_ptr<strand_gate> next) {
  auto step = stdexec::let_value(strand_turn{ std::move(previous) },
                                 [body = std::forward<Sender>(body), pool_scheduler]() mutable {
                                   return stdexec::starts_on(pool_scheduler, std::move(body));
                                 });

  auto opened = stdexec::then(std::move(step), [next](auto&&...) noexcept {
    next->open();
  });
  auto recovered = stdexec::upon_error(std::move(opened), [next](auto&&) noexcept {
    next->open();
  });
  return stdexec::upon_stopped(std::move(recovered), [next]() noexcept {
    next->open();
  });
}

/**
 * @brief Serial execution state for one strand.
 *
 * The state only stores the tail gate of the submission chain. Every submission
 * is spawned into the owning scope state immediately, so the scope's
 * close()/join() waits for queued strand work as well. The chain itself is
 * self-contained: gates are reference counted by the operations that use them,
 * so submitted tasks keep running even if the user destroys the strand.
 */
class strand_impl {
public:
  explicit strand_impl(scope_state& target) noexcept : target_(target) {}

  strand_impl(const strand_impl&) = delete;
  strand_impl& operator=(const strand_impl&) = delete;
  strand_impl(strand_impl&&) = delete;
  strand_impl& operator=(strand_impl&&) = delete;

  ~strand_impl() = default;

  /**
   * @brief Append a sender to the strand's serial chain.
   *
   * The strand lock is held until the scheduler has spawned the operation, so
   * concurrent submissions and close() observe a consistent tail. On failure
   * the tail is left untouched and the chain order is preserved.
   *
   * @param sender Sender to run after every previously accepted sender.
   * @param options Reserved scheduling preferences.
   * @return Empty error code if the submission was spawned.
   */
  template <stdexec::sender Sender>
  std::error_code submit(Sender&& sender, schedule_options options) {
    (void)options;
    std::lock_guard lock(mutex_);

    try {
      auto previous = tail_;
      auto next = std::make_shared<strand_gate>();
      const std::error_code result = target_.submit_with([&](exec::static_thread_pool::scheduler pool_scheduler,
                                                             auto& base_env,
                                                             stdexec::inplace_stop_token scope_stop_token) {
        // Install the scope stop token on the body only. The strand's own
        // scheduling and gate machinery must not observe cancellation,
        // otherwise a stopped step could fail to open the next gate. The body
        // itself is wrapped before make_serialized_step() puts it behind its
        // starts_on hop, so the body still starts and observes the token when
        // its turn comes.
        auto body = stdexec::write_env(std::forward<Sender>(sender), make_stop_env(base_env, scope_stop_token));
        return stdexec::starts_on(pool_scheduler,
                                  make_serialized_step(std::move(previous), std::move(body), pool_scheduler, next));
      });
      if (!result) {
        tail_ = std::move(next);
      }
      return result;
    } catch (...) {
      return make_error_code(scheduler_errc::submit_failed);
    }
  }

private:
  /** @brief Scope that schedules and tracks every spawned step. */
  scope_state& target_;

  /** @brief Serializes concurrent submissions. */
  std::mutex mutex_;

  /** @brief Gate of the last accepted submission; null when idle. */
  std::shared_ptr<strand_gate> tail_;
};

} // namespace detail
} // namespace execution
} // namespace runtime
} // namespace cyberverse
