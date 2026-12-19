/**
 * @file frame_coordinator.hpp
 * @brief Generic serial/parallel coordination for two frame runners
 * @version 0.1
 * @date 2026-12-19
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <atomic>
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>

namespace cyberverse {
namespace runtime {
namespace frame {

/**
 * @brief Minimal execution contract accepted by frame_coordinator.
 *
 * A runner is any application-owned object capable of advancing one frame and
 * receiving cooperative stop/quiescence notifications. The coordinator does
 * not own the runner or its data; callbacks commonly capture a runtime
 * reference and a time source.
 *
 * run_frame must execute one frame and return true to continue or false when
 * it has finished. request_stop and request_quiescence may be invoked from a
 * frame_coordinator thread other than the runner's own thread and must
 * therefore be safe to call concurrently. They must be idempotent and
 * non-blocking. request_stop asks the runner to finish current work and stop;
 * request_quiescence is only a non-terminal wake-up used before the coordinator
 * stops launching frames. It must not make run_frame return false, discard a
 * frame, or release resources. It may be called more than once for one
 * quiescence request. An empty request_stop or request_quiescence means that
 * the corresponding runner does not need an asynchronous wake-up.
 *
 * An empty run_frame denotes an absent runner. A render runner that has any
 * auxiliary callback but no run_frame is invalid.
 */
struct frame_runner {
  /** @brief Advance one frame; false requests an orderly stop. */
  std::function<bool()> run_frame;

  /** @brief Ask the runner to finish its current work cooperatively. */
  std::function<void()> request_stop;

  /**
   * @brief Wake the runner so it can reach the next frame boundary.
   *
   * This notification is independent from request_stop. It must be safe to
   * call from any thread, including while that runner is sleeping, and must
   * not abort the current frame. The coordinator calls it when quiescence is
   * requested and again, for the render runner, after bridge batches have
   * drained. It may therefore be called more than once per request.
   */
  std::function<void()> request_quiescence;

  /**
   * @brief Optional startup hook called once on the runner's execution thread.
   *
   * It runs after the runner thread exists and before any run_frame call.
   * Throwing reports startup failure. On failure the runner must clean up its
   * own partially initialized state; the coordinator will call shutdown() only
   * for runners whose initialize returned normally.
   */
  std::function<void()> initialize;

  /**
   * @brief Optional teardown hook called once on the runner's execution thread.
   *
   * It runs during terminal cleanup, after the runner's frame loop is no
   * longer active (or was never started), and before its thread exits. It is
   * not called for a quiescent pause. Failures are swallowed like notification
   * failures. This callback should release thread-affine resources but does
   * not destroy the runner object.
   */
  std::function<void()> shutdown;
};

/**
 * @brief Optional barrier used while entering quiescence.
 *
 * wait_for_drain is called on the coordinator control thread after the logic
 * runner has stopped at a frame boundary and before the render runner is
 * asked to stop at its next boundary. It must block until every bridge batch
 * published before the call has been applied by the render side. The
 * coordinator deliberately does not know bridge payloads or sequence numbers;
 * the engine-layer bridge implementation supplies this wait.
 *
 * If wait_for_drain is empty, the coordinator assumes there are no pending
 * batches. In serial mode there is no render worker that can make progress in
 * the background, so a supplied barrier must return immediately (the serial
 * bridge applies batches synchronously). If request_stop() is called while
 * waiting, the barrier must return promptly; the coordinator then takes the
 * stop path. It must not call back into the coordinator.
 */
struct frame_quiescence_barrier {
  std::function<void()> wait_for_drain;
};

/** @brief Outcome of frame_coordinator::start(). */
enum class frame_start_result {
  /** @brief Stop was requested before startup completed; no runner was left active. */
  stopped,

  /** @brief Both runners completed initialization and no frame has run yet. */
  ready,
};

/** @brief Why a frame_coordinator run operation returned. */
enum class frame_run_result {
  /** @brief A runner finished or stop was requested; the coordinator is terminal. */
  stopped,

  /**
   * @brief Both runners are parked at their frame boundary and the bridge is
   *        drained. The caller may commit a transition and call resume().
   */
  quiescent,
};

/** @brief Thread deployment selected for a frame_coordinator instance. */
enum class frame_execution_mode {
  /** @brief Run logic then render on the calling thread, one after the other. */
  serial,

  /** @brief Run logic on the calling thread and render on a dedicated thread. */
  parallel,
};

/**
 * @brief Execute two frame runners serially or on separate threads.
 *
 * The coordinator is independent of logic_runtime and render-core: it only
 * invokes frame_runner callbacks. The engine layer owns the concrete runtime
 * objects and supplies their step/stop closures.
 *
 * Lifecycle: idle -> starting -> ready -> running <-> quiescent; stopped is
 * terminal. start() is required before run().
 *
 * start() runs the optional runner initialize callbacks on their execution
 * threads in render-then-logic order, creates the parallel render thread, and
 * returns ready with both runners initialized and no frame yet executed. In
 * parallel mode the render thread stays parked across ready and quiescence.
 * Startup failure invokes shutdown on successfully initialized runners in
 * logic-then-render order, joins the render thread, becomes terminal and
 * rethrows. A stop requested during startup follows the same cleanup path and
 * start() returns stopped.
 *
 * run() blocks from ready until stop or a quiescent barrier. In serial mode
 * the calling thread invokes logic.run_frame() and then render.run_frame() for
 * each iteration. In parallel mode a dedicated thread runs the render runner
 * while the calling thread runs the logic runner. A runner returning false
 * requests the same stop for the other side.
 *
 * Quiescence is a recoverable boundary separate from stop:
 *
 * - request_quiescence() asks both sides to stop starting new frames. The
 *   current logic frame finishes; the bridge is then drained through the last
 *   published logic batch; the render side finishes its current frame and
 *   parks. run() returns quiescent.
 * - The engine loop commits its transition while both sides are parked, then
 *   calls resume(), which blocks until the next quiescent/stopped result.
 * - The parallel render thread is retained while quiescent. It is not joined
 *   or recreated, so thread-affine GPU resources remain valid.
 * - request_stop() remains terminal and takes precedence over quiescence. It
 *   does not drain the bridge: callers that need graceful consumption first
 *   use request_quiescence(). A stop during quiescence wakes the parked render
 *   thread; resume() then joins it and returns stopped.
 * - shutdown callbacks run once for each successfully initialized runner
 *   after a terminal stop (not for quiescence), in logic-then-render order.
 *   Requesting stop is the only terminal trigger; the engine loop destroys
 *   runner objects after the coordinator reports stopped.
 * - Frame indices and frame numbers of the two runners do not have to match.
 *   Each side only has to finish its current frame; the bridge barrier provides
 *   the ordering point between them.
 *
 * run() may be called once from ready. After it returns quiescent, call
 * resume(); run() itself is invalid while quiescent. After a stopped result
 * (or a propagated exception) the coordinator cannot be restarted.
 * request_quiescence() and request_stop() may be called from any thread,
 * including from a runner callback. start()/run()/resume() must not be called
 * concurrently or recursively. request_stop() before or during startup only
 * records the request; runner request_stop callbacks are not called before
 * both runners have completed initialization.
 *
 * Exceptions from either runner, initialize, or the quiescence barrier
 * propagate after the other side has been stopped and, in parallel mode, the
 * render thread has been joined. Runner state is not rolled back and the
 * coordinator becomes terminal. Exceptions from notification callbacks and
 * shutdown callbacks are swallowed.
 */
class frame_coordinator final {
public:
  /**
   * @brief Construct a coordinator around two runner callback sets.
   *
   * @param logic Logic-side runner. Must provide run_frame.
   * @param render Render-side runner; an empty run_frame creates a headless
   *        coordinator with no render thread.
   * @param mode Thread deployment; the value is fixed for this object.
   * @param barrier Optional engine-loop hook waiting for the old bridge batches
   *        to drain before quiescence is reported.
   *
   * @throws std::invalid_argument when the logic runner has no run_frame, or
   *         when a render auxiliary callback (request callbacks, initialize
   *         or shutdown) is supplied without render run_frame.
   */
  explicit frame_coordinator(frame_runner logic,
                             frame_runner render = {},
                             frame_execution_mode mode = frame_execution_mode::serial,
                             frame_quiescence_barrier barrier = {});

  frame_coordinator(const frame_coordinator&) = delete;
  frame_coordinator& operator=(const frame_coordinator&) = delete;
  frame_coordinator(frame_coordinator&&) = delete;
  frame_coordinator& operator=(frame_coordinator&&) = delete;

  /**
   * @brief Stop a parked render thread, if any, and release coordinator state.
   *
   * Calling the destructor while run()/resume() is executing on another thread
   * is invalid. From ready or quiescent, the destructor requests terminal stop,
   * runs the runner shutdown callbacks in lifecycle order and joins any
   * retained render thread. It must run on the control thread.
   */
  ~frame_coordinator();

  /**
   * @brief Initialize the runners and enter the ready state.
   *
   * Valid only from idle. Initializes the render runner first and the logic
   * runner second, each on its eventual execution thread. On success no frame
   * has run yet, the parallel render thread is parked, and the engine loop may
   * prepare bridges or resources before calling run().
   *
   * Returns stopped when stop was requested before startup (nothing is
   * initialized) or during startup (runners already initialized receive normal
   * shutdown cleanup). In either case no frame runs. Initialization exceptions
   * propagate after any successfully initialized runners receive shutdown() in
   * reverse order and the render thread is joined. Failed initialization makes
   * the coordinator terminal and cannot be retried. A stop request cannot
   * interrupt an initialize callback that is currently blocking.
   *
   * @throws std::logic_error if called concurrently/recursively or from a
   *         state other than idle.
   * @throws any exception from a runner initialize callback.
   */
  frame_start_result start();

  /**
   * @brief Drive the selected execution strategy from ready until stop or quiescence.
   *
   * Returns stopped when a runner returned false, request_stop() was issued or
   * one side requested stop: in parallel mode the render thread is joined and
   * shutdown callbacks have completed before returning. Returns quiescent after
   * both runners are parked at a frame boundary and
   * frame_quiescence_barrier::wait_for_drain has completed.
   *
   * @throws std::logic_error if called while not in the ready state.
   * @throws any exception from a runner or the barrier after cooperative stop,
   *         runner shutdown and render-thread join.
   */
  frame_run_result run();

  /**
   * @brief Continue from quiescence until the next quiescent/stopped result.
   *
   * Clears the quiescence request and restarts logic and render frame launches.
   * The caller normally commits its transition before this call. If stop was
   * requested while quiescent, the coordinator shuts runners down and joins
   * without starting another frame and returns stopped.
   *
   * @throws std::logic_error unless the coordinator is quiescent.
   * @throws any exception from a runner or the barrier after cooperative stop
   *         and render-thread join.
   */
  frame_run_result resume();

  /**
   * @brief Request quiescence at the next safe frame boundary.
   *
   * The first request sets the quiescence flag. The current logic frame is
   * allowed to finish; no new logic frame is launched; after bridge drain the
   * render runner is allowed to finish its current frame and park. Subsequent
   * calls while the request is pending are no-ops. Requests are cleared only
   * by resume().
   *
   * This function is thread-safe. It invokes the runner request_quiescence
   * wake-up callbacks (which must be thread-safe); exceptions from those
   * callbacks are swallowed. Before start() completes and enters ready it only
   * records the request and does not call runner callbacks. If request_stop()
   * is also requested, stop takes precedence.
   */
  void request_quiescence() noexcept;

  /**
   * @brief Request cooperative terminal stop.
   *
   * The first call flips the sticky stop request. Once start() has returned
   * ready, it invokes both runners' request_stop callbacks exactly once; before
   * that it only records the request because startup has not completed. Safe
   * from any thread. Every call also wakes a render worker parked at a
   * ready/quiescent boundary.
   */
  void request_stop() noexcept;

  /** @brief Whether run() has observed or been given a stop request. */
  [[nodiscard]] bool stop_requested() const noexcept { return stop_requested_.load(std::memory_order_acquire); }

  /**
   * @brief Whether a quiescence request is pending or satisfied.
   *
   * The flag is set by request_quiescence(), stays true while run() is parked
   * in quiescent, and is cleared by resume().
   */
  [[nodiscard]] bool quiescence_requested() const noexcept {
    return quiescence_requested_.load(std::memory_order_acquire);
  }

  /** @brief Execution mode fixed at construction. */
  [[nodiscard]] frame_execution_mode mode() const noexcept { return mode_; }

private:
  enum class lifecycle_state {
    idle,
    starting,
    ready,
    running,
    quiescent,
    stopped,
  };

  /** @brief Run serial logic/render iterations on the calling thread. */
  frame_run_result run_serial();

  /** @brief Run logic on this thread and render on the dedicated thread. */
  frame_run_result run_parallel();

  /** @brief Dispatch to the selected runner deployment for the current phase. */
  frame_run_result continue_run();

  /**
   * @brief Finish the frame boundary after quiescence has been requested.
   *
   * Waits for the bridge barrier, then parks the render worker at its next
   * boundary. Sets the lifecycle state to quiescent when successful. A stop
   * that arrives while waiting takes the terminal path instead.
   */
  frame_run_result enter_quiescence();

  /** @brief Clean up after stop, set stopped state and rethrow a render error if any. */
  frame_run_result finish_stopped();

  /** @brief Stop, clean up and join after an exception, swallowing cleanup errors. */
  void stop_after_error() noexcept;

  /** @brief Create the persistent render worker for parallel mode. */
  void start_render_worker();

  /**
   * @brief Wait for the render worker's initialize callback to finish.
   *
   * Rethrows the initialization exception. Before returning it has marked the
   * render side initialized only when initialization succeeded.
   */
  void wait_for_render_initialization();

  /**
   * @brief Wait until the render worker is parked or stop was requested.
   *
   * @return True when parked; false when a stop request ended the wait.
   */
  bool wait_for_render_parked();

  /**
   * @brief Release the ready/quiescent render gate.
   *
   * @return True when the worker left the parked state without a stop request;
   *         false when stop was requested or no worker exists.
   */
  bool release_render_worker();

  /**
   * @brief Terminal cleanup: stop workers, invoke runner shutdown and join.
   *
   * Preconditions: stop_requested_ is set and no frame is executing on the
   * control thread. The method is best-effort and must not throw.
   */
  void shutdown_and_join() noexcept;

  /** @brief Join the persistent render worker if it exists. */
  void join_render_thread();

  /** @brief Persistent parallel render worker. */
  void render_worker();

  /** @brief Logic-side callbacks; run_frame is non-empty. */
  frame_runner logic_;

  /** @brief Render-side callbacks; empty when the coordinator is headless. */
  frame_runner render_;

  /** @brief Strategy fixed for the lifetime of this object. */
  frame_execution_mode mode_;

  /** @brief Optional engine-layer wait for pre-quiescence bridge drain. */
  frame_quiescence_barrier barrier_;

  /** @brief Sticky cooperative terminal stop request shared by both sides. */
  std::atomic<bool> stop_requested_{ false };

  /** @brief Recoverable quiescence request, cleared by resume(). */
  std::atomic<bool> quiescence_requested_{ false };

  /** @brief Reject concurrent or recursive start/run/resume calls. */
  std::atomic<bool> operation_active_{ false };

  /** @brief True after start() entered ready; guards runner notifications. */
  std::atomic<bool> runners_ready_{ false };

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

  /** @brief Whether the logic runner's initialize callback returned normally. */
  bool logic_initialized_ = false;

  /** @brief Control-thread lifecycle state; not accessed concurrently. */
  lifecycle_state state_ = lifecycle_state::idle;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
