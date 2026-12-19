/**
 * @file time_domain_access.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Internal operations on the anonymous time-domain tree
 * @version 0.1
 * @date 2026-12-15
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <memory>

#include "cyberverse/runtime/frame/time_domain.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {
namespace detail {

/**
 * @brief Narrow internal construction operations used by the frame loop and
 * compatibility owner.
 *
 * The public API creates children through make_time_domain; roots are only
 * created by runtime-owned or standalone time-domain owners.
 */
struct time_domain_access {
  /** @brief Create the root node owned by a loop or compatibility tree. */
  [[nodiscard]] static std::shared_ptr<time_domain> make_root();

  /** @brief Create and attach a child under an existing parent. */
  [[nodiscard]] static std::shared_ptr<time_domain> make_child(time_domain& parent);

  /** @brief Drop weak child entries whose referent has already expired. */
  static void prune_expired_children(time_domain& parent) noexcept;
};

} // namespace detail
} // namespace frame
} // namespace runtime
} // namespace cyberverse
