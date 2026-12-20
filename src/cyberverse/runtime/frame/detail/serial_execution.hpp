/**
 * @file serial_execution.hpp
 * @brief Serial execution implementation for coordinator
 * @version 0.1
 * @date 2026-12-20
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include "execution_context.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {
namespace detail {

/**
 * @brief Mode-specific implementation that never creates a render thread.
 *
 * serial_execution owns only the serial initialization/cleanup facts and the
 * same-thread frame loop. The public coordinator owns runner callbacks,
 * request flags, lifecycle state and result handling. This class reports runner
 * initiated stop through execution_context::owner and never changes the
 * public lifecycle state.
 *
 * A serial_execution is created by coordinator and is not copied or
 * moved. Its destructor performs any cleanup that was not completed by an
 * earlier abort().
 */
class serial_execution final {
public:
  /** @brief Bind this execution to the coordinator's shared state. */
  explicit serial_execution(execution_context& context) noexcept;

  /** @brief Perform best-effort cleanup for an unfinished lifecycle. */
  ~serial_execution();

  serial_execution(const serial_execution&) = delete;
  serial_execution& operator=(const serial_execution&) = delete;
  serial_execution(serial_execution&&) = delete;
  serial_execution& operator=(serial_execution&&) = delete;

  /**
   * @brief Initialize the runners in render-then-logic order on this thread.
   *
   * Returns ready with both initialized, or stopped after stopping at a
   * boundary and cleaning up. Initialization exceptions propagate to the
   * caller; the public coordinator performs terminal abort cleanup.
   */
  start_result start();

  /**
   * @brief Run until quiescent or stopped.
   *
   * Called in running state from both run() and resume(). It calls the bridge
   * barrier on a quiescence boundary and returns without performing public
   * lifecycle-state transitions. A terminal boundary returns stopped with
   * cleanup already performed. Exceptions propagate to the caller.
   */
  run_result run();

  /** @brief Serial execution has no internal waiting state to wake. */
  void notify_stop_requested() noexcept {}

  /**
   * @brief Invoke shutdown for successfully initialized runners and finish cleanup.
   *
   * The operation is idempotent. The caller has already set the public stop
   * request and no frame is running on the control thread.
   */
  void abort() noexcept;

private:
  /** @brief Shared facade-owned state. */
  execution_context& context_;

  /** @brief True after logic.initialize returned normally. */
  bool logic_initialized_ = false;

  /** @brief True after render.initialize returned normally (or no callback). */
  bool render_initialized_ = false;

  /** @brief Guards the one-time terminal cleanup path. */
  bool cleanup_done_ = false;
};

} // namespace detail
} // namespace frame
} // namespace runtime
} // namespace cyberverse
