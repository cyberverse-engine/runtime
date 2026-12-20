/**
 * @file parallel_execution.cpp
 * @brief Parallel execution implementation for coordinator
 * @version 0.1
 * @date 2026-12-20
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/frame/detail/parallel_execution.hpp"

#include <exception>
#include <functional>
#include <thread>

#include "cyberverse/runtime/frame/coordinator.hpp"
#include "cyberverse/runtime/this_thread.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {
namespace detail {
namespace {

/**
 * @brief Invoke an optional runner callback without letting its failure escape.
 *
 * Runner notifications and shutdown callbacks are best effort. Fatal runner
 * errors are reported through run_frame and rethrown by the public coordinator.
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

} // namespace

parallel_execution::parallel_execution(execution_context& context) noexcept : context_(context) {}

parallel_execution::~parallel_execution() { abort(); }

start_result parallel_execution::start() {
  start_render_worker();
  wait_for_render_initialization();

  if (context_.stop_requested.load(std::memory_order_acquire)) {
    abort();
    return start_result::stopped;
  }

  if (context_.logic.initialize) {
    context_.logic.initialize();
  }
  logic_initialized_ = true;

  if (context_.stop_requested.load(std::memory_order_acquire)) {
    abort();
    return start_result::stopped;
  }

  if (!wait_for_render_parked()) {
    abort();
    return start_result::stopped;
  }

  return start_result::ready;
}

run_result parallel_execution::run() {
  if (context_.stop_requested.load(std::memory_order_acquire)) {
    return finish_stopped();
  }
  if (!release_render_worker()) {
    return finish_stopped();
  }

  for (;;) {
    if (context_.stop_requested.load(std::memory_order_acquire)) {
      return finish_stopped();
    }
    if (context_.quiescence_requested.load(std::memory_order_acquire)) {
      return enter_quiescence();
    }

    if (!context_.logic.run_frame()) {
      context_.owner.request_stop();
      return finish_stopped();
    }

    // The loop checks stop and quiescence at its top after this logic frame
    // completes. It never blocks the current logic frame on the render worker.
  }
}

void parallel_execution::notify_stop_requested() noexcept {
  // A worker may be sleeping in pacing, draining, or parked at a gate. Every
  // stop request wakes it so the execution can observe the sticky stop flag.
  render_cv_.notify_all();
}

void parallel_execution::abort() noexcept {
  if (cleanup_done_) {
    return;
  }
  cleanup_done_ = true;

  bool render_was_initialized = false;
  {
    std::lock_guard lock{ render_mutex_ };
    render_was_initialized = render_initialized_;
  }

  if (render_was_initialized) {
    // Wait until the render worker has stopped launching frames and is waiting
    // for its shutdown turn. Then invoke shutdown in the agreed reverse
    // initialization order: logic first, render second.
    {
      std::unique_lock lock{ render_mutex_ };
      render_cv_.notify_all();
      render_cv_.wait(lock, [this] {
        return render_frame_loop_exited_;
      });
    }
  }

  if (logic_initialized_) {
    notify_callback(context_.logic.shutdown);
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
    // Terminal cleanup must stay no-throw. A join contract violation cannot
    // replace the original runner error here.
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
}

void parallel_execution::start_render_worker() {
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

void parallel_execution::wait_for_render_initialization() {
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

bool parallel_execution::wait_for_render_parked() {
  std::unique_lock lock{ render_mutex_ };
  render_cv_.wait(lock, [this] {
    return render_parked_ || context_.stop_requested.load(std::memory_order_acquire);
  });
  return !context_.stop_requested.load(std::memory_order_acquire);
}

bool parallel_execution::release_render_worker() {
  if (!render_thread_.joinable()) {
    return true;
  }

  {
    std::unique_lock lock{ render_mutex_ };
    render_pause_requested_.store(false, std::memory_order_release);
    render_cv_.notify_all();
    render_cv_.wait(lock, [this] {
      return context_.stop_requested.load(std::memory_order_acquire) || !render_parked_;
    });
  }
  return !context_.stop_requested.load(std::memory_order_acquire);
}

run_result parallel_execution::enter_quiescence() {
  // The bridge barrier runs while the render worker is still allowed to
  // advance. It waits only for batches published before this boundary; the
  // render runner can drain several render frames here.
  if (context_.stop_requested.load(std::memory_order_acquire)) {
    return finish_stopped();
  }
  if (context_.barrier.wait_for_drain) {
    context_.barrier.wait_for_drain();
  }

  if (context_.stop_requested.load(std::memory_order_acquire)) {
    return finish_stopped();
  }

  if (render_thread_.joinable()) {
    // The bridge has drained through the logic side's last batch. The render
    // worker may now finish its current frame and park instead of starting a
    // new one.
    render_pause_requested_.store(true, std::memory_order_release);
    notify_callback(context_.render.request_quiescence);

    std::unique_lock lock{ render_mutex_ };
    render_cv_.notify_all();
    render_cv_.wait(lock, [this] {
      return render_parked_ || context_.stop_requested.load(std::memory_order_acquire);
    });
  }

  if (context_.stop_requested.load(std::memory_order_acquire)) {
    return finish_stopped();
  }

  return run_result::quiescent;
}

run_result parallel_execution::finish_stopped() {
  abort();

  if (render_error_) {
    std::exception_ptr error = render_error_;
    render_error_ = nullptr;
    std::rethrow_exception(error);
  }
  return run_result::stopped;
}

void parallel_execution::join_render_thread() {
  if (render_thread_.joinable()) {
    render_thread_.join();
  }
}

void parallel_execution::render_worker() {
  set_this_as_render_thread();

  try {
    if (context_.render.initialize) {
      context_.render.initialize();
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
    if (context_.stop_requested.load(std::memory_order_acquire)) {
      break;
    }

    if (render_pause_requested_.load(std::memory_order_acquire)) {
      std::unique_lock lock{ render_mutex_ };
      render_parked_ = true;
      render_cv_.notify_all();
      render_cv_.wait(lock, [this] {
        return context_.stop_requested.load(std::memory_order_acquire) ||
               !render_pause_requested_.load(std::memory_order_acquire);
      });
      render_parked_ = false;
      render_cv_.notify_all();
      continue;
    }

    try {
      if (!context_.render.run_frame()) {
        context_.owner.request_stop();
        break;
      }
    } catch (...) {
      {
        std::lock_guard lock{ render_mutex_ };
        render_error_ = std::current_exception();
      }
      context_.owner.request_stop();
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

  notify_callback(context_.render.shutdown);
}

} // namespace detail
} // namespace frame
} // namespace runtime
} // namespace cyberverse
