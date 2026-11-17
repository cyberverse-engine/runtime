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

#include "cyberverse/runtime/frame/detail/logic_pipeline_impl.hpp"
#include "cyberverse/runtime/frame/fixed_step_scheduler.hpp"
#include "cyberverse/runtime/frame/snapshot.hpp"
#include "cyberverse/runtime/frame/stage_timing.hpp"
#include "cyberverse/runtime/frame/time_domain.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {

/**
 * @brief Runs one compile-time stage bundle and produces a payload snapshot.
 *
 * The time domain tree must be updated before run(); logic_pipeline reads the
 * bound time domain's delta and does not take a frame delta. Stage grouping is
 * compile-time; no stage is virtual.
 */
template <LogicStageBundle Stages>
class logic_pipeline final {
public:
  /** @brief Payload type produced by the bundle's extract() hook. */
  using payload_type = typename Stages::payload_type;

  /**
   * @brief Construct a pipeline around a time domain and stage bundle.
   *
   * @param domain Time domain whose delta drives this pipeline. Must not be
   * null and must outlive the pipeline.
   * @param args Arguments forwarded to the Stages bundle constructor.
   *
   * @throws std::invalid_argument when @p domain is null.
   */
  template <typename... Ts>
  explicit logic_pipeline(std::shared_ptr<time_domain> domain, Ts&&... args)
      : impl_(std::move(domain), std::forward<Ts>(args)...) {}

  /**
   * @brief Run the optional pre-logic synchronization hook.
   *
   * Called once by the scheduler before all logic stages; never on a worker.
   */
  void prepare() { impl_.prepare(); }

  /**
   * @brief Advance logic and produce one snapshot.
   *
   * Reads the time domain's already-updated delta, executes the fixed-step
   * group zero or more times, executes the variable-step group at most once,
   * and then calls the bundle's extract() hook exactly once.
   */
  snapshot<payload_type> run() { return impl_.run(); }

  /** @brief Mutable access to the owned stage bundle. */
  Stages& stages() noexcept { return impl_.stages(); }

  /** @brief Read-only access to the owned stage bundle. */
  const Stages& stages() const noexcept { return impl_.stages(); }

  /** @brief Mutable access to this pipeline's fixed-step scheduler. */
  fixed_step_scheduler& scheduler() noexcept { return impl_.scheduler(); }

  /** @brief Read-only access to this pipeline's fixed-step scheduler. */
  const fixed_step_scheduler& scheduler() const noexcept { return impl_.scheduler(); }

  /** @brief Mutable access to the bound time domain. */
  time_domain& domain() noexcept { return impl_.domain(); }

  /** @brief Read-only access to the bound time domain. */
  const time_domain& domain() const noexcept { return impl_.domain(); }

  /** @brief Mutable access to the current-frame stage timings. */
  stage_timing_group& stage_timings() noexcept { return impl_.stage_timings(); }

  /** @brief Read-only access to the current-frame stage timings. */
  const stage_timing_group& stage_timings() const noexcept { return impl_.stage_timings(); }

  /** @brief Number of logic iterations completed by this pipeline. */
  std::uint64_t logic_tick() const noexcept { return impl_.logic_tick(); }

private:
  /** @brief Owned implementation containing stages, time domain, and scheduler. */
  detail::logic_pipeline_impl<Stages> impl_;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
