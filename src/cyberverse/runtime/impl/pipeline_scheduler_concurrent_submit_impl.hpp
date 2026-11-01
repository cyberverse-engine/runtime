/**
 * @file pipeline_scheduler_concurrent_submit_impl.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief concurrent_submit pipeline scheduler placeholder
 * @version 0.3
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include "cyberverse/runtime/impl/pipeline_scheduler_common.hpp"

namespace cyberverse {
namespace runtime {

/**
 * @brief Unsupported concurrent_submit scheduler specialization.
 *
 * The specialization exists so mode selection is exhaustive; instantiating it
 * fails with a clear compile-time error until the mode is implemented.
 */
template <PipelineBundle Bundle>
class pipeline_scheduler_impl<pipeline_schedule_policy::concurrent_submit, Bundle> {
  static_assert(detail::always_false_v<Bundle>, "pipeline_schedule_policy::concurrent_submit is not implemented");
};

} // namespace runtime
} // namespace cyberverse
