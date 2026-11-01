/**
 * @file record_context.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Context passed to one record stage
 * @version 0.4
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstddef>
#include <memory>
#include <utility>
#include <vector>

#include "cyberverse/runtime/fence.hpp"
#include "cyberverse/runtime/frame_context.hpp"

namespace cyberverse {
namespace runtime {

namespace detail {

/**
 * @brief Resources retained by one recorded pass until its fence completes.
 *
 * Resource owners are type-erased. A renderer can retain a copied
 * texture_data_ref, buffer_data_ref, or any other shared ownership handle.
 */
class pass_resources {
public:
  void retain(std::shared_ptr<const void> owner) { owners_.push_back(std::move(owner)); }

  [[nodiscard]] std::size_t size() const noexcept { return owners_.size(); }

private:
  std::vector<std::shared_ptr<const void>> owners_;
};

} // namespace detail

/**
 * @brief Frame data, completion token, and resource leases for one pass.
 *
 * Every stage in a record pipeline receives the same completion token and
 * resource set. A stage that binds a GPU resource call retain() so the
 * resource stays alive until the pass fence is complete.
 */
struct record_context {
  const frame_context& frame;
  fence_token completion;
  detail::pass_resources& resources;

  /** @brief Keep a resource owner alive until this pass is released. */
  void retain(std::shared_ptr<const void> owner) const { resources.retain(std::move(owner)); }
};

} // namespace runtime
} // namespace cyberverse
