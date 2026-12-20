/**
 * @file execution_mode.hpp
 * @brief Execution deployment selection shared by frame components
 * @version 0.1
 * @date 2026-12-20
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

namespace cyberverse {
namespace runtime {
namespace frame {

/** @brief Thread deployment selected for a coordinator or frame bridge. */
enum class execution_mode {
  /** @brief Run logic then render on the calling thread, one after the other. */
  serial,

  /** @brief Run logic on the calling thread and render on a dedicated thread. */
  parallel,
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
