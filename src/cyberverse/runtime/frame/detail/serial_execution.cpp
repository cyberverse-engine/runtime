/**
 * @file serial_execution.cpp
 * @brief Serial execution implementation for coordinator
 * @version 0.1
 * @date 2026-12-20
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/frame/detail/serial_execution.hpp"

#include <functional>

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
 * Shutdown callbacks follow the same best-effort rule as the public
 * coordinator's notification callbacks. Exceptions must not replace the error
 * that stopped the coordinator.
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

serial_execution::serial_execution(execution_context& context) noexcept : context_(context) {}

serial_execution::~serial_execution() { abort(); }

start_result serial_execution::start() {
  if (context_.render.run_frame) {
    // Serial render work runs on this thread. Mark the role before initialize
    // to match its later run_frame and shutdown calls.
    set_this_as_render_thread();
    if (context_.render.initialize) {
      context_.render.initialize();
    }
    render_initialized_ = true;
  }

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

  return start_result::ready;
}

run_result serial_execution::run() {
  if (context_.render.run_frame) {
    set_this_as_render_thread();
  }

  for (;;) {
    if (context_.stop_requested.load(std::memory_order_acquire)) {
      abort();
      return run_result::stopped;
    }
    if (context_.quiescence_requested.load(std::memory_order_acquire)) {
      // A serial iteration is the unit of work: the render half for the
      // current logic frame was completed before this loop-top boundary.
      if (context_.barrier.wait_for_drain) {
        context_.barrier.wait_for_drain();
      }
      if (context_.stop_requested.load(std::memory_order_acquire)) {
        abort();
        return run_result::stopped;
      }
      return run_result::quiescent;
    }

    if (!context_.logic.run_frame()) {
      context_.owner.request_stop();
      abort();
      return run_result::stopped;
    }
    if (context_.stop_requested.load(std::memory_order_acquire)) {
      abort();
      return run_result::stopped;
    }

    // A quiescence request raised by the logic callback does not cut the
    // serial iteration in half: render still completes the matching frame.
    if (context_.render.run_frame && !context_.render.run_frame()) {
      context_.owner.request_stop();
      abort();
      return run_result::stopped;
    }
  }
}

void serial_execution::abort() noexcept {
  if (cleanup_done_) {
    return;
  }
  cleanup_done_ = true;

  if (logic_initialized_) {
    notify_callback(context_.logic.shutdown);
    logic_initialized_ = false;
  }
  if (render_initialized_) {
    if (context_.render.run_frame) {
      set_this_as_render_thread();
    }
    notify_callback(context_.render.shutdown);
    render_initialized_ = false;
  }
}

} // namespace detail
} // namespace frame
} // namespace runtime
} // namespace cyberverse
