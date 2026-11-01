/**
 * @file frame_context.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Per-frame render targets and timing
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstdint>

#include <RenderDevice.h>

#include "cyberverse/runtime/frame_budget.hpp"

namespace cyberverse {
namespace runtime {

/**
 * @brief Non-owning render state for one recorded frame.
 *
 * The Diligent texture views and viewport are supplied by the renderer and
 * remain valid for the duration of record_pipeline::record. The context does
 * not own any GPU object. The budget is bound to the scheduler's pacing clock
 * and is valid only for the current frame.
 */
struct frame_context {
  Diligent::ITextureView* color_target = nullptr;
  Diligent::ITextureView* depth_target = nullptr;
  Diligent::Viewport viewport{};
  std::uint64_t frame_index = 0;
  double frame_delta = 0.0;
  frame_budget budget = frame_budget::unlimited();
};

} // namespace runtime
} // namespace cyberverse
