/**
 * @file execution_scope_handle.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Example of owning and observing a typed stdexec task with scope_handle
 * @version 0.2
 * @date 2026-12-09
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <atomic>
#include <chrono>
#include <cstddef>
#include <exception>
#include <iostream>
#include <memory>
#include <stdexcept>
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
 * The task holds only the shared typed handle_state. It never refers to the
 * scope_handle that owns its operation. track_spawnable() stores the returned
 * value before publishing success, so scope.value() is valid once success() is
 * true.
 *
 * @param state Task-side state created before the task was constructed.
 * @return The task result stored by the owning scope_handle.
 */
stdexec::task<int> compute(std::shared_ptr<execution::handle_state<int>> state) {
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
 * @brief Task that waits for cooperative cancellation and reports it as stopped.
 *
 * The task is owned by a local scope_handle. When that scope_handle leaves its
 * scope, its destructor requests stop, closes the counting scope, and joins
 * this task. The atomic flag lets main verify that cancellation was observed
 * after the join completes.
 *
 * @param state Task-side state used to observe the stop request.
 * @param observed Set to true after cancellation is observed.
 */
stdexec::task<void> cancellable(std::shared_ptr<execution::handle_state<void>> state, std::atomic<bool>* observed) {
  while (!state->stop_requested()) {
    std::this_thread::sleep_for(cancel_check_delay);
  }

  *observed = true;
  state->set_stopped();
  co_return;
}

/**
 * @brief Task that fails with an exception and reports the error payload.
 *
 * The task never returns a value; track_spawnable() stores the exception_ptr
 * error and publishes failure, so the scope_handle exposes failed() and
 * error().
 */
stdexec::task<int> throwing_task() {
  throw std::runtime_error("scope handle failure");
  co_return 0;
}

} // namespace

int main() {
  // The pool and environment must outlive every scope_handle that uses them.
  exec::static_thread_pool pool{ 2 };
  auto env = stdexec::env{ stdexec::prop{ stdexec::get_start_scheduler, pool.get_scheduler() },
                           stdexec::prop{ stdexec::get_allocator, std::allocator<std::byte>{} } };

  // The state is created first so the task can hold it and report progress.
  // spawn_scope_handle() owns the operation through an internal counting scope.
  auto state = std::make_shared<execution::handle_state<int>>();
  auto scope = execution::spawn_scope_handle(compute(state), state, env);

  std::cout << std::boolalpha;
  std::cout << "scope attached: " << scope.is_attached() << '\n';

  int last_percent = 0;
  while (scope.status() == execution::handle_status::running) {
    const int percent = static_cast<int>(scope.progress() * 100.0f + 0.5f);
    if (percent != last_percent) {
      std::cout << "progress: " << percent << "%\n";
      last_percent = percent;
    }
    std::this_thread::sleep_for(poll_delay);
  }

  (void)scope.wait();

  const int result = scope.value();
  std::cout << "completed: success=" << (scope.status() == execution::handle_status::success) << ", result=" << result
            << '\n';

  // Destroying an attached scope_handle cancels its operation and joins it. The
  // cancelled task reports a stopped completion, which carries no error value.
  std::atomic<bool> cancelled{ false };
  {
    auto cancel_state = std::make_shared<execution::handle_state<void>>();
    auto cancel_scope = execution::spawn_scope_handle(cancellable(cancel_state, &cancelled), cancel_state, env);

    std::this_thread::sleep_for(std::chrono::milliseconds{ 150 });
    std::cout << "destroying scope_handle; cancellation will be requested\n";
  }

  std::cout << "cancellation observed: " << cancelled.load() << '\n';

  // A throwing task reports failure with the E payload; the default error type
  // is std::exception_ptr, so the original exception can be rethrown.
  auto failure_state = std::make_shared<execution::handle_state<int>>();
  auto failure_scope = execution::spawn_scope_handle(throwing_task(), failure_state, env);
  (void)failure_scope.wait();

  std::cout << "failure: failed=" << (failure_scope.status() == execution::handle_status::error);
  if (failure_scope.status() == execution::handle_status::error) {
    try {
      std::rethrow_exception(failure_scope.error());
    } catch (const std::exception& error) {
      std::cout << ", error=" << error.what();
    }
  }
  std::cout << '\n';

  return 0;
}
