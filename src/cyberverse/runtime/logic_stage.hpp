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

namespace cyberverse {
namespace runtime {

/**
 * @brief Compile-time stage bundle requirements for logic_pipeline.
 *
 * The bundle must expose stage counts, both for_each visitor hooks, and
 * extract(); the concept validates the hooks so a missing visitor fails at the
 * constraint boundary instead of inside logic_pipeline.
 */
template <typename T>
concept LogicStageBundle = requires(T& t) {
  typename T::payload_type;

  { t.fixed_step_stage_size() } -> std::convertible_to<std::size_t>;
  { t.variable_step_stage_size() } -> std::convertible_to<std::size_t>;
  {
    t.for_each_fixed_step_stages([](auto&) {
    })
  } -> std::same_as<void>;
  {
    t.for_each_variable_step_stages([](auto&) {
    })
  } -> std::same_as<void>;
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
  using payload_type = Payload;

  static constexpr bool fixed_step = FixedStep;

  void update(double dt) { static_cast<Derived*>(this)->update_impl(dt); }
};

} // namespace runtime
} // namespace cyberverse
