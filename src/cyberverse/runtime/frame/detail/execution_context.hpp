/**
 * @file execution_context.hpp
 * @brief Non-owning state shared between coordinator and its execution
 * @version 0.1
 * @date 2026-12-20
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <atomic>

namespace cyberverse {
namespace runtime {
namespace frame {

struct runner;
struct quiescence_barrier;
class coordinator;
enum class start_result;
enum class run_result;

namespace detail {

/**
 * @brief References to the public coordinator state used by a mode-specific execution.
 *
 * The public coordinator owns all objects referred to here. The context is
 * declared before the execution variant in coordinator, so its references
 * remain valid for the complete lifetime of either serial_execution or
 * parallel_execution. Execution implementations do not copy runner callbacks or
 * request flags; they observe and signal the shared state through this context.
 */
struct execution_context {
  /** @brief Shared logic and render runner callback sets. */
  runner& logic;
  runner& render;

  /** @brief Optional bridge drain barrier invoked at a quiescence boundary. */
  quiescence_barrier& barrier;

  /** @brief Shared sticky terminal stop request. */
  std::atomic<bool>& stop_requested;

  /** @brief Shared recoverable quiescence request. */
  std::atomic<bool>& quiescence_requested;

  /**
   * @brief Public coordinator used to report a runner-initiated stop.
   *
   * Runner callbacks may cause a terminal stop by returning false or throwing.
   * The execution calls owner.request_stop() so callback notification and the
   * public request semantics stay in the facade rather than being duplicated.
   */
  coordinator& owner;
};

} // namespace detail
} // namespace frame
} // namespace runtime
} // namespace cyberverse
