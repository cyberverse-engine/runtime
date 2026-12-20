/**
 * @file coordinator.cpp
 * @brief Generic serial/parallel frame runner coordination
 * @version 0.1
 * @date 2026-12-19
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/frame/coordinator.hpp"

#include <exception>
#include <stdexcept>
#include <utility>
#include <variant>

namespace cyberverse {
namespace runtime {
namespace frame {
namespace {

/**
 * @brief Invoke a notification callback without letting its failure escape a noexcept path.
 *
 * Runner notifications are best effort. Fatal runner errors are reported through
 * run_frame, where run()/resume() can propagate them after joining the other side.
 */
void notify_callback(const std::function<void()>& callback) noexcept {
  if (!callback) {
    return;
  }
  try {
    callback();
  } catch (...) {
  }
}

/**
 * @brief Reset the control-operation guard on every start/run/resume exit path.
 */
class operation_guard {
public:
  explicit operation_guard(std::atomic<bool>& active) noexcept : active_(active) {}

  ~operation_guard() { active_.store(false, std::memory_order_release); }

  operation_guard(const operation_guard&) = delete;
  operation_guard& operator=(const operation_guard&) = delete;

private:
  std::atomic<bool>& active_;
};

using execution_variant = std::variant<detail::serial_execution, detail::parallel_execution>;

/**
 * @brief Choose the execution alternative from the effective execution path.
 *
 * A configured parallel coordinator only gets a dedicated render worker when a
 * render runner exists. A headless parallel configuration therefore uses the
 * serial execution implementation; mode() still reports the configured mode.
 */
execution_variant make_execution(execution_mode mode, const runner& render, detail::execution_context& context) {
  if (mode == execution_mode::parallel && render.run_frame) {
    return execution_variant{ std::in_place_type<detail::parallel_execution>, context };
  }
  return execution_variant{ std::in_place_type<detail::serial_execution>, context };
}

} // namespace

coordinator::coordinator(runner logic, runner render, execution_mode mode, quiescence_barrier barrier)
    : logic_(std::move(logic))
    , render_(std::move(render))
    , barrier_(std::move(barrier))
    , mode_(mode)
    , context_{ logic_, render_, barrier_, stop_requested_, quiescence_requested_, *this }
    , execution_(make_execution(mode_, render_, context_)) {
  if (!logic_.run_frame) {
    throw std::invalid_argument("coordinator requires a logic runner with run_frame");
  }
  const bool render_has_auxiliary =
      render_.request_stop || render_.request_quiescence || render_.initialize || render_.shutdown;
  if (!render_.run_frame && render_has_auxiliary) {
    throw std::invalid_argument("coordinator render auxiliary callbacks require render run_frame");
  }
}

coordinator::~coordinator() {
  if (state_ == lifecycle_state::idle || state_ == lifecycle_state::stopped) {
    return;
  }

  // Destructors must run on the control thread and cannot overlap a live
  // start()/run()/resume() call. From ready or quiescent, perform the same
  // terminal cleanup a stop request would.
  terminate_after_failure();
}

start_result coordinator::start() {
  bool expected = false;
  if (!operation_active_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
    throw std::logic_error("coordinator::start cannot be called concurrently or recursively");
  }
  operation_guard active{ operation_active_ };

  if (state_ != lifecycle_state::idle) {
    throw std::logic_error("coordinator::start requires an idle coordinator");
  }
  if (stop_requested_.load(std::memory_order_acquire)) {
    state_ = lifecycle_state::stopped;
    return start_result::stopped;
  }

  state_ = lifecycle_state::starting;
  try {
    const start_result result = std::visit(
        [](auto& execution) {
          return execution.start();
        },
        execution_);
    if (result != start_result::ready) {
      state_ = lifecycle_state::stopped;
      return result;
    }

    state_ = lifecycle_state::ready;
    runners_ready_.store(true, std::memory_order_release);
    if (stop_requested_.load(std::memory_order_acquire)) {
      terminate_after_failure();
      return start_result::stopped;
    }
    return start_result::ready;
  } catch (...) {
    std::exception_ptr error = std::current_exception();
    terminate_after_failure();
    std::rethrow_exception(error);
  }
}

run_result coordinator::run() {
  bool expected = false;
  if (!operation_active_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
    throw std::logic_error("coordinator::run cannot be called concurrently or recursively");
  }
  operation_guard active{ operation_active_ };

  if (state_ != lifecycle_state::ready) {
    throw std::logic_error("coordinator::run requires the ready state; call start() first");
  }

  try {
    state_ = lifecycle_state::running;
    const run_result result = std::visit(
        [](auto& execution) {
          return execution.run();
        },
        execution_);
    if (result == run_result::quiescent) {
      state_ = lifecycle_state::quiescent;
    } else {
      runners_ready_.store(false, std::memory_order_release);
      state_ = lifecycle_state::stopped;
    }
    return result;
  } catch (...) {
    std::exception_ptr error = std::current_exception();
    terminate_after_failure();
    std::rethrow_exception(error);
  }
}

run_result coordinator::resume() {
  bool expected = false;
  if (!operation_active_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
    throw std::logic_error("coordinator::resume cannot be called concurrently or recursively");
  }
  operation_guard active{ operation_active_ };

  if (state_ != lifecycle_state::quiescent) {
    throw std::logic_error("coordinator::resume requires a quiescent coordinator");
  }

  try {
    if (!stop_requested_.load(std::memory_order_acquire)) {
      quiescence_requested_.store(false, std::memory_order_release);
    }
    state_ = lifecycle_state::running;
    const run_result result = std::visit(
        [](auto& execution) {
          return execution.run();
        },
        execution_);
    if (result == run_result::quiescent) {
      state_ = lifecycle_state::quiescent;
    } else {
      runners_ready_.store(false, std::memory_order_release);
      state_ = lifecycle_state::stopped;
    }
    return result;
  } catch (...) {
    std::exception_ptr error = std::current_exception();
    terminate_after_failure();
    std::rethrow_exception(error);
  }
}

void coordinator::request_stop() noexcept {
  const bool first_request = !stop_requested_.exchange(true, std::memory_order_acq_rel);
  if (first_request && runners_ready_.load(std::memory_order_acquire)) {
    notify_callback(logic_.request_stop);
    notify_callback(render_.request_stop);
  }

  // Wake the active execution's internal waiters even when this is a repeated
  // request: a worker can be parked while the flag was set through another path.
  if (execution_.index() == 0) {
    std::get<detail::serial_execution>(execution_).notify_stop_requested();
  } else {
    std::get<detail::parallel_execution>(execution_).notify_stop_requested();
  }
}

void coordinator::request_quiescence() noexcept {
  if (quiescence_requested_.exchange(true, std::memory_order_acq_rel)) {
    return;
  }

  // Before startup completes, runners may not yet be initialized and cannot
  // safely accept wake-up callbacks. The flag is still recorded and the
  // execution observes it once start() enters ready.
  if (!runners_ready_.load(std::memory_order_acquire)) {
    return;
  }

  // Both runners may be sleeping in pacing or queue waits. The callback is a
  // pure wake-up: it must not turn into an early stop. The render runner is
  // notified again when the bridge drain has completed and it is time to park.
  notify_callback(logic_.request_quiescence);
  notify_callback(render_.request_quiescence);
}

void coordinator::terminate_after_failure() noexcept {
  request_stop();
  std::visit(
      [](auto& execution) {
        execution.abort();
      },
      execution_);
  runners_ready_.store(false, std::memory_order_release);
  state_ = lifecycle_state::stopped;
}

} // namespace frame
} // namespace runtime
} // namespace cyberverse
