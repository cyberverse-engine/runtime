/**
 * @file logic_pipeline.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Logic pipeline
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstdint>
#include <memory>
#include <utility>

#include "cyberverse/runtime/clock_node.hpp"
#include "cyberverse/runtime/impl/logic_pipeline_impl.hpp"
#include "cyberverse/runtime/snapshot.hpp"

namespace cyberverse {
namespace runtime {

/**
 * @brief Runs one compile-time stage bundle and produces a payload snapshot.
 *
 * The clock tree must be updated before run(); logic_pipeline reads the bound
 * clock node's delta and does not take a frame delta. Stage grouping is
 * compile-time; no stage is virtual.
 */
template <LogicStageBundle Stages>
class logic_pipeline final {
public:
  using payload_type = typename Stages::payload_type;

  template <typename... Ts>
  explicit logic_pipeline(std::shared_ptr<clock_node> clock, Ts&&... args)
      : impl_(std::move(clock), std::forward<Ts>(args)...) {}

  /**
   * @brief Run the optional pre-logic synchronization hook.
   *
   * Called once by the scheduler before all logic stages; never on a worker.
   */
  void prepare() { impl_.prepare(); }

  snapshot<payload_type> run() { return impl_.run(); }

  Stages& stages() noexcept { return impl_.stages(); }
  const Stages& stages() const noexcept { return impl_.stages(); }
  frame_schedule& schedule() noexcept { return impl_.schedule(); }
  const frame_schedule& schedule() const noexcept { return impl_.schedule(); }
  clock_node& clock() noexcept { return impl_.clock(); }
  const clock_node& clock() const noexcept { return impl_.clock(); }
  std::uint64_t logic_tick() const noexcept { return impl_.logic_tick(); }

private:
  logic_pipeline_impl<Stages> impl_;
};

} // namespace runtime
} // namespace cyberverse
