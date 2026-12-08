/**
 * @file execution_handle.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Example of observing an stdexec task through execution::handle
 * @version 0.1
 * @date 2026-12-06
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <chrono>
#include <iostream>
#include <memory>
#include <thread>

#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/handle.hpp"

namespace execution = cyberverse::runtime::execution;

namespace {

/** @brief Number of progress steps reported by the asynchronous task. */
constexpr int step_count = 10;

/** @brief Delay between progress steps, so the observer can poll visibly. */
constexpr auto step_delay = std::chrono::milliseconds{ 75 };

/** @brief Delay between handle polls in the main thread. */
constexpr auto poll_delay = std::chrono::milliseconds{ 25 };

/**
 * @brief Simulated asynchronous work that writes progress and a terminal state.
 *
 * The task owns a shared_ptr to the handle_state, not the handle. For a real
 * operation the task would be driven by an stdexec scheduler or an external
 * event source; this example uses a short sleep so the polling output is
 * visible.
 *
 * Cancellation is cooperative: the task checks stop_requested() between steps.
 * Call observer.cancel() from another thread to request it.
 *
 * @param state Task-side state created by create_handle_and_state().
 */
stdexec::task<void> produce_progress(std::shared_ptr<execution::handle_state> state) {
  for (int step = 1; step <= step_count; ++step) {
    std::this_thread::sleep_for(step_delay);

    if (state->stop_requested()) {
      state->set_failure();
      co_return;
    }

    state->set_progress(static_cast<float>(step) / static_cast<float>(step_count));
  }

  state->set_success();
}

} // namespace

int main() {
  // create_handle_and_state() returns the non-owning observer and the shared
  // task-side state. The handle never owns the operation; the jthread below
  // does. Destroying the handle would therefore not cancel the work.
  auto [observer, state] = execution::create_handle_and_state();

  std::jthread worker([state] {
    try {
      const auto result = stdexec::sync_wait(produce_progress(state));
      if (!result.has_value()) {
        state->set_failure();
      }
    } catch (...) {
      state->set_failure();
    }
  });

  std::cout << std::boolalpha;
  std::cout << "initial: done=" << observer.done() << ", progress=0%\n";

  // Poll the handle while the task runs. The handle is independent of the
  // operation: it only reads the shared status and progress fields.
  int last_percent = 0;
  while (!observer.done()) {
    const int percent = static_cast<int>(observer.progress() * 100.0f + 0.5f);
    if (percent != last_percent) {
      std::cout << "progress: " << percent << "%\n";
      last_percent = percent;
    }
    std::this_thread::sleep_for(poll_delay);
  }

  // Join before reading the final state. wait() is also valid here and would
  // block until the task reports its terminal outcome.
  worker.join();
  observer.wait();

  std::cout << "completed: success=" << observer.success() << ", failed=" << observer.failed()
            << ", progress=" << observer.progress() << '\n';

  return observer.success() ? 0 : 1;
}
