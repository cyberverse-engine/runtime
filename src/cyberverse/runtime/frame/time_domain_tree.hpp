/**
 * @file time_domain_tree.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Legacy root owner for the time-domain tree
 * @version 0.2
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

/**
 * @brief Minimal root owner kept for legacy executor consumers.
 *
 * The target time-domain API is the object tree rooted at
 * @ref logic_runtime::root_time_domain and extended with
 * @ref make_time_domain. This legacy owner exposes only root creation and
 * update so existing callers that only own a root, such as the old pipeline
 * executor, keep compiling. Named lookup, paths, reparenting, cloning, and
 * diagnostics are deliberately absent; new code should use logic_runtime's
 * root instead.
 */
class time_domain_tree {
public:
  /** @brief Construct an owner with a fresh anonymous root node. */
  time_domain_tree();

  /**
   * @brief Release this owner's reference to the root.
   *
   * Live descendants hold strong parent references, so they may keep the root
   * alive after the tree object is destroyed.
   */
  ~time_domain_tree() = default;

  /** @brief Root ownership is unique and cannot be copied or moved. */
  time_domain_tree(const time_domain_tree&) = delete;
  time_domain_tree& operator=(const time_domain_tree&) = delete;
  time_domain_tree(time_domain_tree&&) = delete;
  time_domain_tree& operator=(time_domain_tree&&) = delete;

  /** @brief Return the root time domain. Never null. */
  [[nodiscard]] std::shared_ptr<time_domain> root() const noexcept;

  /** @brief Update the root and therefore every attached descendant. */
  void update(double delta) noexcept;

private:
  /** @brief Root-owned root time domain. */
  std::shared_ptr<time_domain> root_;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
