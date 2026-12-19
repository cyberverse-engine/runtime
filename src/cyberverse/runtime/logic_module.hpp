/**
 * @file logic_module.hpp
 * @brief Lifecycle-scoped collection of scheduled logic callbacks
 * @version 0.1
 * @date 2026-12-18
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "cyberverse/runtime/frame/fixed_step_scheduler.hpp"
#include "cyberverse/runtime/frame/time_domain.hpp"
#include "cyberverse/runtime/logic_frame_context.hpp"

namespace cyberverse {
namespace runtime {

class logic_runtime;

/**
 * @brief Application-defined integer key for module execution order.
 *
 * Modules execute in ascending (key, module id) order. Keys may be negative;
 * equal keys are resolved by module id so unconfigured modules retain
 * creation order.
 */
using module_order_key = std::int64_t;

/**
 * @brief An independently activated, complete logic run set.
 *
 * A logic_module owns callback registrations and scheduling state for one
 * logical part of an application (for example a game world, menu, input
 * router, or debug console). It owns a private time domain created with the
 * runtime root as parent; it does not own callback captures, ECS worlds,
 * scenes, or render resources, which remain owned by the application. The
 * module can be deactivated or destroyed without affecting other modules or
 * the owning logic_runtime.
 *
 * Callback registration order is the execution order within a phase. The
 * runtime executes fixed_step callbacks first (zero or more times), then
 * variable_step callbacks once, then finalize callbacks once. All three groups
 * use the module's owned time domain and fixed-step scheduler.
 *
 * Control methods must run on the logic thread outside logic_runtime::run_frame
 * and are not synchronized. Their effects take effect at the next frame;
 * calling them during callback execution throws std::logic_error. The module
 * itself is not thread-safe.
 */
class logic_module final {
public:
  /**
   * @brief Type-erased callback registered for one logic phase.
   *
   * The callback receives a context valid only for the duration of the call.
   */
  using callback_type = std::function<void(logic_frame_context&)>;

  /** @brief Opaque identifier returned by a successful callback registration. */
  struct callback_handle {
    /** @brief Module-local identifier; zero is invalid. */
    std::uint64_t value = 0;

    /** @brief Whether this handle refers to a possible registration. */
    [[nodiscard]] bool is_valid() const noexcept { return value != 0; }

    /** @brief Whether this handle refers to a possible registration. */
    explicit operator bool() const noexcept { return is_valid(); }

    /** @brief Handles with the same value identify the same registration. */
    friend bool operator==(const callback_handle&, const callback_handle&) = default;
  };

  logic_module(const logic_module&) = delete;
  logic_module& operator=(const logic_module&) = delete;
  logic_module(logic_module&&) = delete;
  logic_module& operator=(logic_module&&) = delete;
  ~logic_module();

  /** @brief Stable identifier unique within the owning runtime. */
  [[nodiscard]] std::uint64_t id() const noexcept { return id_; }

  /** @brief Debug name copied at creation; stable for the module's lifetime. */
  [[nodiscard]] std::string_view name() const noexcept { return name_; }

  /** @brief Whether this module takes part in the next logic frame. */
  [[nodiscard]] bool is_active() const noexcept { return active_; }

  /**
   * @brief Activate or deactivate this module.
   *
   * Inactive modules are not invoked. Their time-domain subtree is still
   * advanced by the runtime, and their fixed-step accumulator retains its
   * previous remainder; pause the time domain explicitly if logical time must
   * stop.
   *
   * @throws std::logic_error when called while a logic frame is running.
   */
  void set_active(bool active);

  /** @brief Private time domain owned by this module; never null after creation. */
  [[nodiscard]] std::shared_ptr<frame::time_domain> time_domain() const noexcept { return time_domain_; }

  /** @brief Read-only fixed-step accumulator owned by this module. */
  [[nodiscard]] const frame::fixed_step_scheduler& fixed_step_scheduler() const noexcept {
    return fixed_step_scheduler_;
  }

  /**
   * @brief Replace this module's fixed-step configuration.
   *
   * The configuration is normalized with the same rules as creation. The
   * accumulator is not cleared; call reset_fixed_step_accumulator() separately
   * when a fresh accumulator is required.
   *
   * @throws std::logic_error when called while a logic frame is running.
   */
  void set_fixed_step_config(const frame::fixed_step_config& config);

  /** @brief Clear this module's fixed-step accumulator.
   *
   * @throws std::logic_error when called while a logic frame is running.
   */
  void reset_fixed_step_accumulator();

  /**
   * @brief Register a callback for the fixed-step phase.
   *
   * The callback runs once for every fixed step scheduled for this module. Use
   * logic_frame_context::fixed_step_delta() for the step duration and
   * fixed_step_index() for its zero-based index.
   *
   * @return A handle that can be passed to remove_callback().
   * @throws std::invalid_argument when @p callback is empty.
   * @throws std::logic_error when called while a logic frame is running.
   */
  callback_handle add_fixed(callback_type callback);

  /**
   * @brief Register a callback for the variable-step phase.
   *
   * The callback runs once per logic frame, even when the frame delta is zero.
   *
   * @return A handle that can be passed to remove_callback().
   * @throws std::invalid_argument when @p callback is empty.
   * @throws std::logic_error when called while a logic frame is running.
   */
  callback_handle add_variable(callback_type callback);

  /**
   * @brief Register a callback for the finalize phase.
   *
   * The callback runs once per logic frame after all variable-step callbacks.
   *
   * @return A handle that can be passed to remove_callback().
   * @throws std::invalid_argument when @p callback is empty.
   * @throws std::logic_error when called while a logic frame is running.
   */
  callback_handle add_finalize(callback_type callback);

  /**
   * @brief Remove one previously registered callback.
   *
   * @return True when a callback with the handle existed and was removed;
   *         false for an invalid or unknown handle.
   * @throws std::logic_error when called while a logic frame is running.
   */
  bool remove_callback(callback_handle handle);

private:
  friend class logic_runtime;

  struct callback_entry {
    /** @brief Module-local registration identity. */
    std::uint64_t id = 0;

    /** @brief Type-erased target invoked by the runtime. */
    callback_type callback;
  };

  logic_module(logic_runtime& runtime,
               std::uint64_t id,
               std::string name,
               std::shared_ptr<frame::time_domain> time_domain,
               const frame::fixed_step_config& fixed_step_config);

  /** @brief Throw when the owning runtime is currently executing a frame. */
  void ensure_control_allowed() const;

  /** @brief Append one callback to the phase vector and return its handle. */
  callback_handle add_callback(logic_phase phase, callback_type callback);

  /** @brief Look up the mutable callback vector for a phase. */
  [[nodiscard]] std::vector<callback_entry>& callbacks(logic_phase phase) noexcept;

  /** @brief Owning runtime; cleared indirectly when the runtime destroys us. */
  logic_runtime* runtime_ = nullptr;

  /** @brief Stable module identity assigned by the runtime. */
  std::uint64_t id_ = 0;

  /** @brief Debug name; copied at creation and never changed. */
  std::string name_;

  /** @brief Whether this module participates in the next logic frame. */
  bool active_ = true;

  /** @brief Execution-order key; lower values run earlier. */
  module_order_key order_ = 0;

  /** @brief Private time domain owned by this module. */
  std::shared_ptr<frame::time_domain> time_domain_;

  /** @brief Per-module fixed-step accumulator and normalized configuration. */
  frame::fixed_step_scheduler fixed_step_scheduler_{};

  /** @brief Fixed-step callbacks in registration order. */
  std::vector<callback_entry> fixed_callbacks_;

  /** @brief Variable-step callbacks in registration order. */
  std::vector<callback_entry> variable_callbacks_;

  /** @brief Finalize callbacks in registration order. */
  std::vector<callback_entry> finalize_callbacks_;

  /** @brief Next module-local callback identifier. */
  std::uint64_t next_callback_id_ = 1;
};

} // namespace runtime
} // namespace cyberverse
