/**
 * @file parallel_execution.hpp
 * @brief Parallel execution implementation for coordinator
 * @version 0.1
 * @date 2026-12-20
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <atomic>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>

#include "execution_context.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {
namespace detail {

/**
 * @brief Mode-specific implementation with a persistent dedicated render thread.
 *
 * parallel_execution owns every field required by the parallel deployment:
 * the render worker, its initialization handshake, ready/quiescent parking gate,
 * wake-up and join synchronization, and render-thread error capture. The public
 * coordinator owns runner callbacks, request flags, lifecycle state and
 * public result handling. This class reports runner-initiated stop through
 * execution_context::owner and never changes the public lifecycle state.
 *
 * The render worker is created by start() and retained across quiescence. This
 * object is neither copyable nor movable.
 */
class parallel_execution final {
public:
  /** @brief Bind this execution to the coordinator's shared state. */
  explicit parallel_execution(execution_context& context) noexcept;

  /** @brief Stop and join an unfinished worker, then release resources. */
  ~parallel_execution();

  parallel_execution(const parallel_execution&) = delete;
  parallel_execution& operator=(const parallel_execution&) = delete;
  parallel_execution(parallel_execution&&) = delete;
  parallel_execution& operator=(parallel_execution&&) = delete;

  /**
   * @brief Create the render worker and initialize render then logic.
   *
   * Returns ready with both runners initialized and the render worker parked at
   * the ready gate, or stopped after cleanup at a startup boundary. Initialize
   * and worker failures propagate to the caller; the public coordinator performs
   * terminal abort cleanup.
   */
  start_result start();

  /**
   * @brief Release the ready/quiescent gate and run until quiescent or stopped.
   *
   * Called in running state from both run() and resume(). The logic runner runs
   * on the calling thread; the retained render worker runs on its own thread.
   * The method returns quiescent after drain and parking, or stopped after
   * cleanup (and rethrows a captured render exception). Public lifecycle state
   * is not modified here.
   */
  run_result run();

  /** @brief Wake the render worker when the public stop request is set. */
  void notify_stop_requested() noexcept;

  /**
   * @brief Terminal cleanup: stop the worker, run shutdown, and join.
   *
   * Idempotent and noexcept. The caller has set the public stop request and no
   * frame runs on the control thread. This includes startup failure and
   * exception cleanup paths.
   */
  void abort() noexcept;

private:
  /** @brief Create the render worker and reset its lifecycle fields. */
  void start_render_worker();

  /** @brief Wait for initialize to finish and rethrow its failure. */
  void wait_for_render_initialization();

  /** @brief Wait until the render worker parks or stop is requested. */
  bool wait_for_render_parked();

  /** @brief Release the ready/quiescent gate; false when stop won the wait. */
  bool release_render_worker();

  /** @brief Finish a frame boundary once quiescence has been requested. */
  run_result enter_quiescence();

  /** @brief Complete terminal cleanup and rethrow a captured render error if any. */
  run_result finish_stopped();

  /** @brief Join the persistent render worker if it exists. */
  void join_render_thread();

  /** @brief Render worker loop and its initialize/shutdown phases. */
  void render_worker();

  /** @brief Shared facade-owned state. */
  execution_context& context_;

  /** @brief Set once the bridge has drained and the render worker should park. */
  std::atomic<bool> render_pause_requested_{ false };

  /** @brief Protects render lifecycle flags and the render worker's sleep path. */
  std::mutex render_mutex_;

  /** @brief Wakes the render worker between initialization, parking and shutdown. */
  std::condition_variable render_cv_;

  /** @brief True while the render worker is parked at a ready/quiescent boundary. */
  bool render_parked_ = false;

  /** @brief True after the render runner's initialize callback returned normally. */
  bool render_initialized_ = false;

  /** @brief True after the render initialize attempt finished (success or failure). */
  bool render_initialization_finished_ = false;

  /** @brief Exception raised by the render initialize callback, if any. */
  std::exception_ptr render_initialization_error_;

  /** @brief True after the render frame loop has exited and waits for shutdown. */
  bool render_frame_loop_exited_ = false;

  /** @brief Set on the control thread after logic shutdown; releases render cleanup. */
  bool render_shutdown_requested_ = false;

  /** @brief First exception raised by the render worker, rethrown by the control thread. */
  std::exception_ptr render_error_;

  /** @brief Persistent render worker; created by start() and joined at terminal cleanup. */
  std::thread render_thread_;

  /** @brief True after logic.initialize returned normally. */
  bool logic_initialized_ = false;

  /** @brief Guards the one-time terminal cleanup path. */
  bool cleanup_done_ = false;
};

} // namespace detail
} // namespace frame
} // namespace runtime
} // namespace cyberverse
