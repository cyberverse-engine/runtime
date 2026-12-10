/**
 * @file execution_handle.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Example of observing an stdexec task through execution::handle
 * @version 0.2
 * @date 2026-12-09
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <chrono>
#include <exception>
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
 * The task owns a shared_ptr to the typed handle_state, not the handle. For a
 * real operation the task would be driven by an stdexec scheduler or an
 * external event source; this example uses a short sleep so the polling output
 * is visible.
 *
 * Cancellation is cooperative: the task checks stop_requested() between steps.
 * Call observer.cancel() from another thread to request it. A cancelled run
 * reports a stopped completion, which keeps the result slot empty; a completed
 * run reports success and stores the final step count as the result.
 *
 * @param state Task-side state created by create_handle_and_state<int>().
 */
stdexec::task<void> produce_progress(std::shared_ptr<execution::handle_state<int>> state) {
  for (int step = 1; step <= step_count; ++step) {
    std::this_thread::sleep_for(step_delay);

    if (state->stop_requested()) {
      state->set_stopped();
      co_return;
    }

    state->set_progress(static_cast<float>(step) / static_cast<float>(step_count));
  }

  state->set_value(step_count);
}

} // namespace

int main() {
  // create_handle_and_state() returns the non-owning observer and the shared
  // task-side state. The handle never owns the operation; the jthread below
  // does. Destroying the handle would therefore not cancel the work. R=int is
  // the result stored on success, E defaults to std::exception_ptr.
  auto [observer, state] = execution::create_handle_and_state<int>();

  std::jthread worker([state] {
    try {
      (void)stdexec::sync_wait(produce_progress(state));
    } catch (...) {
      state->set_error(std::current_exception());
    }
  });

  std::cout << std::boolalpha;
  std::cout << "initial: running=" << (observer.status() == execution::handle_status::running) << ", progress=0%\n";

  // Poll the handle while the task runs. The handle is independent of the
  // operation: it only reads the shared status and progress fields.
  int last_percent = 0;
  while (observer.status() == execution::handle_status::running) {
    const int percent = static_cast<int>(observer.progress() * 100.0f + 0.5f);
    if (percent != last_percent) {
      std::cout << "progress: " << percent << "%\n";
      last_percent = percent;
    }
    std::this_thread::sleep_for(poll_delay);
  }

  // Join before reading the final payload. wait() is also valid here and would
  // block until the task reports its terminal outcome.
  worker.join();
  (void)observer.wait();

  std::cout << "completed: success=" << (observer.status() == execution::handle_status::success)
            << ", failed=" << (observer.status() == execution::handle_status::error)
            << ", stopped=" << (observer.status() == execution::handle_status::stopped)
            << ", progress=" << observer.progress();
  if (observer.status() == execution::handle_status::success) {
    // The value slot is engaged before success is published, so reading it
    // once status() reports success is safe without an extra lock.
    std::cout << ", value=" << observer.value();
  }
  std::cout << '\n';

  return observer.status() == execution::handle_status::success ? 0 : 1;
}
