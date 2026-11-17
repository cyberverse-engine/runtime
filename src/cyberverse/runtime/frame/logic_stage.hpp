/**
 * @file logic_stage.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief CRTP logic stage
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <concepts>
#include <cstddef>
#include <string_view>

namespace cyberverse {
namespace runtime {

/**
 * @brief Compile-time stage bundle requirements for logic_pipeline.
 *
 * A bundle owns the stage objects and exposes:
 * - its payload type;
 * - the number of fixed-step and variable-step stages;
 * - visitor hooks that expose both stage groups without heap storage;
 * - extract() to build the payload after advancement.
 *
 * The concept validates every hook at the template boundary so a missing or
 * mismatched member fails before logic_pipeline implementation is instantiated.
 */
template <typename T>
concept LogicStageBundle = requires(T& t) {
  /** Payload type returned by extract() and stored in snapshot<Payload>. */
  typename T::payload_type;

  /** Number of stages in the fixed-step group. */
  { t.fixed_step_stage_size() } -> std::convertible_to<std::size_t>;

  /** Number of stages in the variable-step group. */
  { t.variable_step_stage_size() } -> std::convertible_to<std::size_t>;

  /** Visit every fixed-step stage in deterministic order. */
  {
    t.for_each_fixed_step_stages([](auto&) {
    })
  } -> std::same_as<void>;

  /** Visit every variable-step stage in deterministic order. */
  {
    t.for_each_variable_step_stages([](auto&) {
    })
  } -> std::same_as<void>;

  /** Build the payload exactly once after all fixed and variable steps. */
  { t.extract() } -> std::same_as<typename T::payload_type>;
};

/**
 * @brief CRTP base for one fixed- or variable-step logic stage.
 *
 * Derived types implement `void update_impl(double dt)`. The fixed/variable
 * choice is a compile-time constant; logic_pipeline groups stages at compile
 * time and never performs a virtual call.
 */
template <typename Derived, typename Payload, bool FixedStep>
class logic_stage {
public:
  /** @brief Payload type produced by the owning stage bundle. */
  using payload_type = Payload;

  /**
   * @brief Display name registered once by the owning pipeline.
   *
   * Derived stages may hide this with their own static constexpr string_view.
   * The lifetime must be static; use a string literal.
   */
  static constexpr std::string_view stage_name = "logic_stage";

  /** @brief Whether this stage runs on the fixed-step or variable-step channel. */
  static constexpr bool fixed_step = FixedStep;

  /**
   * @brief Advance the derived stage by one step.
   *
   * @param dt Effective delta in seconds: the fixed logic step for fixed
   * stages, or the frame's time-domain delta for variable stages.
   */
  void update(double dt) { static_cast<Derived*>(this)->update_impl(dt); }
};

} // namespace runtime
} // namespace cyberverse
