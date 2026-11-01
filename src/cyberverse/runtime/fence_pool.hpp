/**
 * @file fence_pool.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Compile-time fence pool policy
 * @version 0.4
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <concepts>
#include <cstdint>
#include <memory>

#include "cyberverse/runtime/fence.hpp"

namespace cyberverse {
namespace runtime {

/**
 * @brief Compile-time completion fence pool policy.
 *
 * A pool is owned by one submit runner. It is not a runtime-polymorphic base:
 * the concrete type is selected by the submit_runner template. The pool is
 * single-writer (the submit stream); implementations do not need locking.
 */
template <typename Pool>
concept FencePool = requires(Pool& pool, const Pool& const_pool, std::uint64_t value) {
  { pool.timeline() } -> std::same_as<std::shared_ptr<fence_timeline>>;
  { pool.acquire(value) } -> std::convertible_to<bool>;
  { pool.signal(value) } -> std::convertible_to<bool>;
  { pool.poll_completed() } noexcept;
  { pool.cancel(value) } noexcept;
  { const_pool.fence_pool_expansions() } -> std::same_as<std::uint32_t>;
  { pool.reset_fence_pool_expansions() } noexcept;
};

} // namespace runtime
} // namespace cyberverse
