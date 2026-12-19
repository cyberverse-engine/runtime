/**
 * @file logic_runtime.hpp
 * @brief Portable logic execution domain and module scheduler
 * @version 0.1
 * @date 2026-12-18
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "cyberverse/runtime/frame/fixed_step_scheduler.hpp"
#include "cyberverse/runtime/frame/time_domain.hpp"
#include "cyberverse/runtime/logic_module.hpp"

namespace cyberverse {
namespace runtime {

/**
 * @brief Logic execution-domain service and module scheduler.
 *
 * logic_runtime owns an ordered set of logic_module objects, a root time
 * domain, and the per-frame loop that advances those modules. It knows nothing
 * about scene data, ECS worlds, render worlds, or callback captures: those are
 * owned by the application and enter only through the callbacks registered on
 * a module.
 *
 * The runtime is not thread-safe. Create, change, or destroy modules on the
 * logic thread outside run_frame(). run_frame() is not reentrant; control
 * changes from inside a callback throw std::logic_error.
 *
 * A frame advances the root time domain once as a single node, then advances
 * each module-owned time-domain subtree. It visits active modules in ascending
 * (module order key, module id) order. For each module it schedules zero or
 * more fixed steps, one variable step, and one finalize step using that
 * module's owned time domain. There is no frame snapshot and no payload
 * extracted from a frame: callbacks act directly on application-owned state.
 */
class logic_runtime final {
public:
  /** @brief Create a runtime with a fresh root time domain and no modules. */
  logic_runtime();

  /** @brief Destroy the runtime and all of its modules. */
  ~logic_runtime();

  logic_runtime(const logic_runtime&) = delete;
  logic_runtime& operator=(const logic_runtime&) = delete;
  logic_runtime(logic_runtime&&) = delete;
  logic_runtime& operator=(logic_runtime&&) = delete;

  /**
   * @brief Root time domain owned by this runtime.
   *
   * Every module created by this runtime automatically owns a new child
   * time_domain whose parent is this root. Use logic_module::time_domain() to
   * access it, or frame::make_time_domain(*module.time_domain()) to create a
   * user-owned child below the module domain. The root is advanced as a single
   * node; module domains are advanced separately with their subtrees.
   */
  [[nodiscard]] std::shared_ptr<frame::time_domain> root_time_domain() const noexcept { return root_time_domain_; }

  /**
   * @brief Create a module and insert it in execution order.
   *
   * Modules execute in ascending (module order key, module id) order. A new
   * module starts with key 0, is active, and owns a newly created time domain
   * whose parent is this runtime's root. The returned reference is valid until
   * destroy_module() is called for it or the runtime is destroyed.
   *
   * @param name Debug name copied into the module.
   * @param fixed_step_config Normalized configuration for this module's own
   *        fixed-step accumulator.
   *
   * @return The created module.
   * @throws std::logic_error when called while a logic frame is running.
   */
  logic_module& create_module(std::string name, frame::fixed_step_config fixed_step_config = {});

  /**
   * @brief Remove and destroy one of this runtime's modules.
   *
   * Other modules, their callbacks, and the runtime remain unchanged. The
   * module reference becomes invalid immediately.
   *
   * @return True when @p module belonged to this runtime and was removed.
   * @throws std::logic_error when called while a logic frame is running.
   */
  bool destroy_module(logic_module& module);

  /**
   * @brief Set a module's execution-order key.
   *
   * Modules execute in ascending (key, module id) order. Equal keys are
   * ordered by module id, which preserves creation order for modules without
   * explicit keys. The order change affects the next run_frame() and does not
   * change the module's active state or callback order.
   *
   * @throws std::invalid_argument when @p module does not belong to this
   *         runtime.
   * @throws std::logic_error when called while a logic frame is running.
   */
  void set_module_order(logic_module& module, module_order_key order);

  /** @brief Current execution-order key for a module. */
  [[nodiscard]] module_order_key module_order(const logic_module& module) const noexcept { return module.order_; }

  /** @brief Number of modules currently owned by this runtime. */
  [[nodiscard]] std::size_t module_count() const noexcept { return modules_.size(); }

  /**
   * @brief Module at an execution-order index, or null when out of range.
   *
   * The pointer is invalidated by destroy_module() or runtime destruction.
   */
  [[nodiscard]] logic_module* module_at(std::size_t index) const noexcept {
    return index < modules_.size() ? modules_[index].get() : nullptr;
  }

  /** @brief Find a module by its stable id, or null when it does not exist. */
  [[nodiscard]] logic_module* find_module(std::uint64_t id) const noexcept;

  /** @brief Zero-based index of the next frame to execute. */
  [[nodiscard]] std::uint64_t frame_index() const noexcept { return frame_index_; }

  /**
   * @brief Advance the runtime by one logic frame.
   *
   * The root time domain is advanced first as a single node. Every module's
   * owned time-domain subtree is then advanced once, including inactive
   * modules, in ascending (module order key, module id) order. Active modules
   * are then visited in that order. Each uses its module-owned domain's
   * current delta: its fixed-step scheduler produces 0..N fixed steps,
   * followed by one variable step and one finalize step. Inactive modules'
   * callbacks are not called.
   *
   * A callback's exception propagates to the caller. The reentrancy guard is
   * always reset, but the runtime does not roll back time-domain advancement,
   * fixed-step accumulation, or earlier callback effects. On success the frame
   * index advances by one.
   *
   * @throws std::logic_error when called reentrantly from a callback.
   */
  void run_frame(double frame_delta);

private:
  friend class logic_module;

  /** @brief Restore ordering by (order key, module id). */
  void sort_modules();

  /** @brief Reject module-control operations during a running frame. */
  void ensure_control_allowed() const;

  /** @brief Root domain advanced as a single node at the beginning of every frame. */
  std::shared_ptr<frame::time_domain> root_time_domain_;

  /** @brief Modules sorted by (order key, module id). */
  std::vector<std::unique_ptr<logic_module>> modules_;

  /** @brief Next module id; zero is reserved as an invalid id. */
  std::uint64_t next_module_id_ = 1;

  /** @brief Next frame index; advanced only after a successful frame. */
  std::uint64_t frame_index_ = 0;

  /** @brief Reentrancy and in-frame control-change guard. */
  bool in_frame_ = false;
};

} // namespace runtime
} // namespace cyberverse
