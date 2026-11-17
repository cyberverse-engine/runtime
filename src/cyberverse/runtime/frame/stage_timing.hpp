/**
 * @file stage_timing.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Indexed per-stage timing storage
 * @version 0.1
 * @date 2026-11-17
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cassert>
#include <cmath>
#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace cyberverse {
namespace runtime {
namespace frame {

/**
 * @brief Timing for one compile-time stage.
 *
 * The name is registered once during pipeline construction. Per-frame updates
 * only touch seconds by index; names are never used as lookup keys.
 */
struct stage_timing {
  /** @brief Static display name registered during pipeline construction. */
  std::string_view name;

  /** @brief Accumulated seconds for the current frame. */
  double seconds = 0.0;
};

/**
 * @brief Timing storage for stages of one pipeline.
 *
 * A group is sized once during pipeline construction and then accessed only by
 * index. It intentionally has no dynamic-name map; runtime-registered/mod
 * stages are outside the current API.
 */
class stage_timing_group {
public:
  /**
   * @brief Register one static stage and return its stable index.
   *
   * Call this only while constructing a pipeline. The returned index remains
   * valid for the group's lifetime because the vector is not resized during
   * frame execution.
   */
  std::size_t add_stage(std::string_view name) {
    stages_.push_back(stage_timing{ name, 0.0 });
    return stages_.size() - 1;
  }

  /** @brief Zero every stage's time for a new frame. */
  void begin_frame() noexcept {
    for (stage_timing& stage : stages_) {
      stage.seconds = 0.0;
    }
  }

  /**
   * @brief Add elapsed seconds to one stage by index.
   *
   * Invalid or non-positive values are ignored. Index bounds are checked in
   * debug builds; a release build must only pass registered indices.
   */
  void add(std::size_t index, double seconds) noexcept {
    assert(index < stages_.size());
    if (index >= stages_.size() || !std::isfinite(seconds) || seconds <= 0.0) {
      return;
    }
    stages_[index].seconds += seconds;
  }

  /** @brief Current-frame timings in registration order. */
  [[nodiscard]] std::span<const stage_timing> stages() const noexcept { return stages_; }

private:
  /** @brief Static stage entries in compile-time execution order. */
  std::vector<stage_timing> stages_;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
