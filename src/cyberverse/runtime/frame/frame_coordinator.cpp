/**
 * @file frame_coordinator.cpp
 * @brief Generic serial/parallel frame runner coordination
 * @version 0.1
 * @date 2026-12-19
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/frame/frame_coordinator.hpp"

#include <exception>
#include <stdexcept>
#include <thread>
#include <utility>

#include "cyberverse/runtime/this_thread.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {
namespace {

/**
 * @brief Invoke a notification callback without letting its failure escape a noexcept path.
 *
 * Runner notifications and shutdown callbacks are best effort. Fatal runner
 * errors are reported through run_frame, where run()/resume() can propagate
 * them after joining the other side.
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

} // namespace

frame_coordinator::frame_coordinator(frame_runner logic,
                                     frame_runner render,
                                     frame_execution_mode mode,
                                     frame_quiescence_barrier barrier)
    : logic_(std::move(logic)), render_(std::move(render)), mode_(mode), barrier_(std::move(barrier)) {
  if (!logic_.run_frame) {
    throw std::invalid_argument("frame_coordinator requires a logic runner with run_frame");
  }
  const bool render_has_auxiliary =
      render_.request_stop || render_.request_quiescence || render_.initialize || render_.shutdown;
  if (!render_.run_frame && render_has_auxiliary) {
    throw std::invalid_argument("frame_coordinator render auxiliary callbacks require render run_frame");
  }
}

frame_coordinator::~frame_coordinator() {
  if (state_ == lifecycle_state::idle || state_ == lifecycle_state::stopped) {
    // Defensive cleanup for an abnormal state left by an earlier contract
    // failure. No initialized runner is expected here.
    if (render_thread_.joinable()) {
      request_stop();
      join_render_thread();
    }
    return;
  }

  // Destructors must run on the control thread and cannot overlap a live
  // start()/run()/resume() call. From ready or quiescent, perform the same
  // terminal cleanup a stop request would.
  request_stop();
  shutdown_and_join();
}

frame_start_result frame_coordinator::start() {
  bool expected = false;
  if (!operation_active_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
    throw std::logic_error("frame_coordinator::start cannot be called concurrently or recursively");
  }
  operation_guard active{ operation_active_ };

  if (state_ != lifecycle_state::idle) {
    throw std::logic_error("frame_coordinator::start requires an idle coordinator");
  }
  if (stop_requested_.load(std::memory_order_acquire)) {
    state_ = lifecycle_state::stopped;
    return frame_start_result::stopped;
  }

  state_ = lifecycle_state::starting;
  try {
    const bool parallel_render_worker = mode_ == frame_execution_mode::parallel && static_cast<bool>(render_.run_frame);

    if (parallel_render_worker) {
      start_render_worker();
      wait_for_render_initialization();
    } else if (render_.run_frame) {
      // Serial render work runs on this thread. Set the renderer thread role
      // before initialize, matching the role used for its run_frame calls.
      set_this_as_render_thread();
      if (render_.initialize) {
        render_.initialize();
      }
      render_initialized_ = true;
    }

    if (stop_requested_.load(std::memory_order_acquire)) {
      stop_after_error();
      return frame_start_result::stopped;
    }

    if (logic_.initialize) {
      logic_.initialize();
    }
    logic_initialized_ = true;

    if (stop_requested_.load(std::memory_order_acquire)) {
      stop_after_error();
      return frame_start_result::stopped;
    }

    if (parallel_render_worker && !wait_for_render_parked()) {
      stop_after_error();
      return frame_start_result::stopped;
    }

    state_ = lifecycle_state::ready;
    runners_ready_.store(true, std::memory_order_release);
    if (stop_requested_.load(std::memory_order_acquire)) {
      stop_after_error();
      return frame_start_result::stopped;
    }
    return frame_start_result::ready;
  } catch (...) {
    std::exception_ptr error = std::current_exception();
    stop_after_error();
    std::rethrow_exception(error);
  }
}

frame_run_result frame_coordinator::run() {
  bool expected = false;
  if (!operation_active_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
    throw std::logic_error("frame_coordinator::run cannot be called concurrently or recursively");
  }
  operation_guard active{ operation_active_ };

  if (state_ != lifecycle_state::ready) {
    throw std::logic_error("frame_coordinator::run requires the ready state; call start() first");
  }

  try {
    if (stop_requested_.load(std::memory_order_acquire)) {
      return finish_stopped();
    }
    if (!release_render_worker()) {
      return finish_stopped();
    }

    state_ = lifecycle_state::running;
    return continue_run();
  } catch (...) {
    std::exception_ptr error = std::current_exception();
    stop_after_error();
    std::rethrow_exception(error);
  }
}

frame_run_result frame_coordinator::resume() {
  bool expected = false;
  if (!operation_active_.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
    throw std::logic_error("frame_coordinator::resume cannot be called concurrently or recursively");
  }
  operation_guard active{ operation_active_ };

  if (state_ != lifecycle_state::quiescent) {
    throw std::logic_error("frame_coordinator::resume requires a quiescent coordinator");
  }

  try {
    if (stop_requested_.load(std::memory_order_acquire)) {
      return finish_stopped();
    }

    quiescence_requested_.store(false, std::memory_order_release);
    if (!release_render_worker()) {
      return finish_stopped();
    }

    state_ = lifecycle_state::running;
    return continue_run();
  } catch (...) {
    std::exception_ptr error = std::current_exception();
    stop_after_error();
    std::rethrow_exception(error);
  }
}

void frame_coordinator::request_stop() noexcept {
  const bool first_request = !stop_requested_.exchange(true, std::memory_order_acq_rel);
  if (first_request && runners_ready_.load(std::memory_order_acquire)) {
    notify_callback(logic_.request_stop);
    notify_callback(render_.request_stop);
  }

  // A render worker may be parked at a ready or quiescent boundary. Wake it
  // so that it observes the sticky stop; the control thread joins it after
  // run()/resume() or from the destructor.
  render_cv_.notify_all();
}

void frame_coordinator::request_quiescence() noexcept {
  if (quiescence_requested_.exchange(true, std::memory_order_acq_rel)) {
    return;
  }

  // Before startup completes, runners may not yet be initialized and cannot
  // safely accept wake-up callbacks. The flag is still recorded and run() will
  // observe it once the coordinator becomes running.
  if (!runners_ready_.load(std::memory_order_acquire)) {
    return;
  }

  // Both runners may be sleeping in pacing or queue waits. The callback is a
  // pure wake-up: it must not turn into an early stop. The render runner is
  // notified again when the bridge drain has completed and it is time to park.
  notify_callback(logic_.request_quiescence);
  notify_callback(render_.request_quiescence);
}

frame_run_result frame_coordinator::continue_run() {
  if (mode_ == frame_execution_mode::parallel && render_thread_.joinable()) {
    return run_parallel();
  }
  return run_serial();
}

frame_run_result frame_coordinator::run_serial() {
  if (render_.run_frame) {
    // The serial render segment runs on this thread, matching the old frame
    // loop's convention for renderer thread-role checks.
    set_this_as_render_thread();
  }

  for (;;) {
    if (stop_requested_.load(std::memory_order_acquire)) {
      return finish_stopped();
    }
    if (quiescence_requested_.load(std::memory_order_acquire)) {
      return enter_quiescence();
    }

    if (!logic_.run_frame()) {
      request_stop();
      return finish_stopped();
    }
    if (stop_requested_.load(std::memory_order_acquire)) {
      return finish_stopped();
    }

    // A quiescence request raised by the logic callback does not cut the
    // serial iteration in half: render still completes the matching frame.
    if (render_.run_frame && !render_.run_frame()) {
      request_stop();
      return finish_stopped();
    }
  }
}

frame_run_result frame_coordinator::run_parallel() {
  for (;;) {
    if (stop_requested_.load(std::memory_order_acquire)) {
      return finish_stopped();
    }
    if (quiescence_requested_.load(std::memory_order_acquire)) {
      return enter_quiescence();
    }

    if (!logic_.run_frame()) {
      request_stop();
      return finish_stopped();
    }

    // The loop checks quiescence at its top after this logic frame completes.
    // It never blocks the currently running logic frame on the render worker.
  }
}

frame_run_result frame_coordinator::enter_quiescence() {
  // The bridge barrier runs while the render worker is still allowed to
  // advance. It waits only for batches that were published before this
  // boundary; the render runner can drain several render frames here.
  if (stop_requested_.load(std::memory_order_acquire)) {
    return finish_stopped();
  }
  if (barrier_.wait_for_drain) {
    barrier_.wait_for_drain();
  }

  if (stop_requested_.load(std::memory_order_acquire)) {
    return finish_stopped();
  }

  if (render_thread_.joinable()) {
    // The bridge has drained through the logic side's last batch. The render
    // worker may now finish its current frame and park instead of starting a
    // new one.
    render_pause_requested_.store(true, std::memory_order_release);
    notify_callback(render_.request_quiescence);

    std::unique_lock lock{ render_mutex_ };
    render_cv_.notify_all();
    render_cv_.wait(lock, [this] {
      return render_parked_ || stop_requested_.load(std::memory_order_acquire);
    });
  }

  if (stop_requested_.load(std::memory_order_acquire)) {
    return finish_stopped();
  }

  state_ = lifecycle_state::quiescent;
  return frame_run_result::quiescent;
}

frame_run_result frame_coordinator::finish_stopped() {
  request_stop();
  shutdown_and_join();

  if (render_error_) {
    std::exception_ptr error = render_error_;
    render_error_ = nullptr;
    std::rethrow_exception(error);
  }
  return frame_run_result::stopped;
}

void frame_coordinator::stop_after_error() noexcept {
  request_stop();
  shutdown_and_join();
  render_error_ = nullptr;
}

void frame_coordinator::start_render_worker() {
  render_error_ = nullptr;
  {
    std::lock_guard lock{ render_mutex_ };
    render_initialization_error_ = nullptr;
    render_initialization_finished_ = false;
    render_initialized_ = false;
    render_frame_loop_exited_ = false;
    render_shutdown_requested_ = false;
    render_parked_ = false;
  }
  render_pause_requested_.store(true, std::memory_order_release);
  render_thread_ = std::thread([this] {
    render_worker();
  });
}

void frame_coordinator::wait_for_render_initialization() {
  std::exception_ptr error;
  {
    std::unique_lock lock{ render_mutex_ };
    render_cv_.wait(lock, [this] {
      return render_initialization_finished_;
    });
    error = render_initialization_error_;
    render_initialization_error_ = nullptr;
  }
  if (error) {
    std::rethrow_exception(error);
  }
}

bool frame_coordinator::wait_for_render_parked() {
  if (!render_thread_.joinable()) {
    return true;
  }

  std::unique_lock lock{ render_mutex_ };
  render_cv_.wait(lock, [this] {
    return render_parked_ || stop_requested_.load(std::memory_order_acquire);
  });
  return !stop_requested_.load(std::memory_order_acquire);
}

bool frame_coordinator::release_render_worker() {
  if (!render_thread_.joinable()) {
    return true;
  }

  {
    std::unique_lock lock{ render_mutex_ };
    render_pause_requested_.store(false, std::memory_order_release);
    render_cv_.notify_all();
    render_cv_.wait(lock, [this] {
      return stop_requested_.load(std::memory_order_acquire) || !render_parked_;
    });
  }
  return !stop_requested_.load(std::memory_order_acquire);
}

void frame_coordinator::shutdown_and_join() noexcept {
  if (state_ == lifecycle_state::stopped) {
    return;
  }

  // Callers reach this path only after a terminal stop or an exception. Make
  // sure the stop flag is set so the worker can leave its gate/frame loop.
  if (!stop_requested_.load(std::memory_order_acquire)) {
    request_stop();
  }

  if (mode_ == frame_execution_mode::parallel && render_thread_.joinable()) {
    bool render_was_initialized = false;
    {
      std::lock_guard lock{ render_mutex_ };
      render_was_initialized = render_initialized_;
    }

    if (render_was_initialized) {
      // Wait until the render worker has stopped launching frames and is
      // waiting for its shutdown turn. Then invoke shutdown in the agreed
      // reverse initialization order: logic first, render second.
      {
        std::unique_lock lock{ render_mutex_ };
        render_cv_.notify_all();
        render_cv_.wait(lock, [this] {
          return render_frame_loop_exited_;
        });
      }
    }

    if (logic_initialized_) {
      notify_callback(logic_.shutdown);
      logic_initialized_ = false;
    }

    if (render_was_initialized) {
      {
        std::lock_guard lock{ render_mutex_ };
        render_shutdown_requested_ = true;
      }
      render_cv_.notify_all();
    }

    try {
      join_render_thread();
    } catch (...) {
      // The terminal path must stay no-throw. A join contract violation is
      // left for destruction/termination diagnostics rather than replacing the
      // original error.
    }
  } else {
    if (logic_initialized_) {
      notify_callback(logic_.shutdown);
      logic_initialized_ = false;
    }
    if (render_initialized_) {
      if (render_.run_frame) {
        set_this_as_render_thread();
      }
      notify_callback(render_.shutdown);
    }
  }

  {
    std::lock_guard lock{ render_mutex_ };
    render_initialized_ = false;
    render_initialization_finished_ = false;
    render_frame_loop_exited_ = false;
    render_shutdown_requested_ = false;
    render_parked_ = false;
  }
  render_pause_requested_.store(false, std::memory_order_release);
  logic_initialized_ = false;
  runners_ready_.store(false, std::memory_order_release);
  state_ = lifecycle_state::stopped;
}

void frame_coordinator::join_render_thread() {
  if (render_thread_.joinable()) {
    render_thread_.join();
  }
}

void frame_coordinator::render_worker() {
  set_this_as_render_thread();

  try {
    if (render_.initialize) {
      render_.initialize();
    }
  } catch (...) {
    {
      std::lock_guard lock{ render_mutex_ };
      render_initialization_error_ = std::current_exception();
      render_initialization_finished_ = true;
    }
    render_cv_.notify_all();
    return;
  }

  {
    std::lock_guard lock{ render_mutex_ };
    render_initialized_ = true;
    render_initialization_finished_ = true;
  }
  render_cv_.notify_all();

  for (;;) {
    if (stop_requested_.load(std::memory_order_acquire)) {
      break;
    }

    if (render_pause_requested_.load(std::memory_order_acquire)) {
      std::unique_lock lock{ render_mutex_ };
      render_parked_ = true;
      render_cv_.notify_all();
      render_cv_.wait(lock, [this] {
        return stop_requested_.load(std::memory_order_acquire) ||
               !render_pause_requested_.load(std::memory_order_acquire);
      });
      render_parked_ = false;
      render_cv_.notify_all();
      continue;
    }

    try {
      if (!render_.run_frame()) {
        request_stop();
        break;
      }
    } catch (...) {
      {
        std::lock_guard lock{ render_mutex_ };
        render_error_ = std::current_exception();
      }
      request_stop();
      break;
    }
  }

  {
    std::unique_lock lock{ render_mutex_ };
    render_frame_loop_exited_ = true;
    render_cv_.notify_all();
    render_cv_.wait(lock, [this] {
      return render_shutdown_requested_;
    });
  }

  notify_callback(render_.shutdown);
}

} // namespace frame
} // namespace runtime
} // namespace cyberverse
