/**
 * @file execution_scope_handle.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Example of owning and observing an stdexec task with scope_handle
 * @version 0.1
 * @date 2026-12-06
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <atomic>
#include <chrono>
#include <cstddef>
#include <iostream>
#include <memory>
#include <thread>

#include <exec/static_thread_pool.hpp>
#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/scope_handle.hpp"

namespace execution = cyberverse::runtime::execution;

namespace {

/** @brief Number of progress steps reported by the successful task. */
constexpr int step_count = 10;

/** @brief Delay between progress steps of the successful task. */
constexpr auto step_delay = std::chrono::milliseconds{ 75 };

/** @brief Delay between progress polls in the main thread. */
constexpr auto poll_delay = std::chrono::milliseconds{ 25 };

/** @brief Poll interval of the cancellable task. */
constexpr auto cancel_check_delay = std::chrono::milliseconds{ 25 };

/**
 * @brief Successful task that reports progress and returns a result.
 *
 * The task holds only the shared handle_state. It never refers to the
 * scope_handle that owns its operation.
 *
 * @param state Task-side state created before the task was constructed.
 * @return The task result stored by the scope_handle completion chain.
 */
stdexec::task<int> compute(std::shared_ptr<execution::handle_state> state) {
  for (int step = 1; step <= step_count; ++step) {
    std::this_thread::sleep_for(step_delay);

    if (state->stop_requested()) {
      co_return -1;
    }

    state->set_progress(static_cast<float>(step) / static_cast<float>(step_count));
  }

  co_return 42;
}

/**
 * @brief Task that waits for cooperative cancellation and records it.
 *
 * The task is owned by a local scope_handle. When that scope_handle leaves its
 * scope, its destructor requests stop, closes the counting scope, and joins
 * this task. The atomic flag lets main verify that cancellation was observed
 * after the join completes.
 *
 * @param state Task-side state used to observe the stop request.
 * @param observed Set to true after cancellation is observed.
 */
stdexec::task<void> cancellable(std::shared_ptr<execution::handle_state> state, std::atomic<bool>* observed) {
  while (!state->stop_requested()) {
    std::this_thread::sleep_for(cancel_check_delay);
  }

  *observed = true;
  state->set_failure();
  co_return;
}

} // namespace

int main() {
  // The pool and environment must outlive every scope_handle that uses them.
  exec::static_thread_pool pool{ 2 };
  auto env = stdexec::env{ stdexec::prop{ stdexec::get_start_scheduler, pool.get_scheduler() },
                           stdexec::prop{ stdexec::get_allocator, std::allocator<std::byte>{} } };

  // The state is created first so the task can hold it and report progress.
  // spawn_scope_handle() owns the operation through an internal counting scope.
  auto state = std::make_shared<execution::handle_state>();
  auto scope = execution::spawn_scope_handle(compute(state), state, env);

  std::cout << std::boolalpha;
  std::cout << "scope attached: " << scope.is_attached() << '\n';

  int last_percent = 0;
  while (!scope.done()) {
    const int percent = static_cast<int>(scope.progress() * 100.0f + 0.5f);
    if (percent != last_percent) {
      std::cout << "progress: " << percent << "%\n";
      last_percent = percent;
    }
    std::this_thread::sleep_for(poll_delay);
  }

  scope.wait();

  const int result = scope.result();
  std::cout << "completed: success=" << scope.success() << ", result=" << result << '\n';

  // Destroying an attached scope_handle cancels its operation and joins it.
  std::atomic<bool> cancelled{ false };
  {
    auto cancel_state = std::make_shared<execution::handle_state>();
    auto cancel_scope = execution::spawn_scope_handle(cancellable(cancel_state, &cancelled), cancel_state, env);

    std::this_thread::sleep_for(std::chrono::milliseconds{ 150 });
    std::cout << "destroying scope_handle; cancellation will be requested\n";
  }

  std::cout << "cancellation observed: " << cancelled.load() << '\n';
  return 0;
}
