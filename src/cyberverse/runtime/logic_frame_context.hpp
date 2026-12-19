/**
 * @file logic_frame_context.hpp
 * @brief Per-callback execution facts for the logic runtime
 * @version 0.1
 * @date 2026-12-18
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace cyberverse {
namespace runtime {

/**
 * @brief Stage of a logic frame in which a callback is being invoked.
 */
enum class logic_phase : std::uint8_t {
  /** @brief Fixed-step callback; fixed_step_index() is engaged. */
  fixed_step,

  /** @brief Variable-step callback; runs once per logic frame. */
  variable_step,

  /** @brief Finalization callback; runs once after the variable-step phase. */
  finalize,
};

/**
 * @brief Read-only execution context passed to one logic callback.
 *
 * A context is created by logic_runtime for each callback invocation and is
 * valid only during that invocation. It carries scheduling facts, not game
 * state, and it is not a snapshot of any ECS world or scene. Callbacks that
 * need persistent state must capture their owning objects; those objects must
 * remain alive for as long as their callbacks are registered.
 *
 * The object holds only values and a non-owning name view. A copy of
 * module_name() is valid only while the owning logic_module is alive. Contexts
 * must not be stored beyond the callback.
 */
class logic_frame_context final {
public:
  logic_frame_context(const logic_frame_context&) = default;
  logic_frame_context& operator=(const logic_frame_context&) = default;

  /** @brief Zero-based index of the logic frame being executed. */
  [[nodiscard]] std::uint64_t frame_index() const noexcept { return frame_index_; }

  /** @brief Stable identity of the module executing this callback. */
  [[nodiscard]] std::uint64_t module_id() const noexcept { return module_id_; }

  /**
   * @brief Debug name of the executing module.
   *
   * The view refers to storage owned by the module. It must not outlive the
   * module or the callback invocation.
   */
  [[nodiscard]] std::string_view module_name() const noexcept { return module_name_; }

  /** @brief Phase whose callback is currently executing. */
  [[nodiscard]] logic_phase phase() const noexcept { return phase_; }

  /**
   * @brief Effective time-domain delta of this logic frame, in seconds.
   *
   * This value already reflects pause and time scale. It is the frame's
   * variable-step delta and is also reported to fixed-step callbacks as the
   * frame delta; those callbacks use fixed_step_delta() for one fixed step.
   */
  [[nodiscard]] double delta() const noexcept { return delta_; }

  /**
   * @brief Logical time accumulated by the module's time domain, in seconds.
   *
   * The value is sampled after the runtime advanced the time domain for this
   * frame and does not change during the frame.
   */
  [[nodiscard]] double time() const noexcept { return time_; }

  /**
   * @brief Zero-based fixed-step index for a fixed-step callback.
   *
   * Empty for variable-step and finalize callbacks.
   */
  [[nodiscard]] std::optional<std::uint64_t> fixed_step_index() const noexcept { return fixed_step_index_; }

  /** @brief Duration of one fixed logic step, in seconds. */
  [[nodiscard]] double fixed_step_delta() const noexcept { return fixed_step_delta_; }

  /**
   * @brief Fraction in `[0, 1)` between the previous and next fixed step.
   *
   * This is the accumulator result after scheduling this frame's fixed steps.
   * It is available in every phase and does not itself advance logic.
   */
  [[nodiscard]] double alpha() const noexcept { return alpha_; }

private:
  friend class logic_runtime;

  logic_frame_context(std::uint64_t frame_index,
                      std::uint64_t module_id,
                      std::string_view module_name,
                      logic_phase phase,
                      double delta,
                      double time,
                      std::optional<std::uint64_t> fixed_step_index,
                      double fixed_step_delta,
                      double alpha) noexcept
      : frame_index_(frame_index)
      , module_id_(module_id)
      , module_name_(module_name)
      , phase_(phase)
      , delta_(delta)
      , time_(time)
      , fixed_step_index_(fixed_step_index)
      , fixed_step_delta_(fixed_step_delta)
      , alpha_(alpha) {}

  /** @brief Logic frame currently being executed. */
  std::uint64_t frame_index_ = 0;

  /** @brief Module identity at registration time. */
  std::uint64_t module_id_ = 0;

  /** @brief Non-owning view of the module's name. */
  std::string_view module_name_{};

  /** @brief Phase of the callback being invoked. */
  logic_phase phase_ = logic_phase::variable_step;

  /** @brief Effective frame delta for the module's time domain. */
  double delta_ = 0.0;

  /** @brief Module time-domain total time after the frame update. */
  double time_ = 0.0;

  /** @brief Fixed-step index when phase() is logic_phase::fixed_step. */
  std::optional<std::uint64_t> fixed_step_index_{};

  /** @brief Duration of one fixed step. */
  double fixed_step_delta_ = 0.0;

  /** @brief Fixed-step accumulator fraction after this frame's steps. */
  double alpha_ = 0.0;
};

} // namespace runtime
} // namespace cyberverse
