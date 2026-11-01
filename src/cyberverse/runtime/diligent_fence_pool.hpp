/**
 * @file diligent_fence_pool.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Diligent fence pool
 * @version 0.3
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <DeviceContext.h>
#include <Fence.h>
#include <RefCntAutoPtr.hpp>
#include <RenderDevice.h>

#include "cyberverse/runtime/fence_pool.hpp"

namespace cyberverse {
namespace runtime {

/**
 * @brief Diligent fence pool with dynamic growth.
 *
 * The pool is single-writer (submit runner); no locking is required. When no
 * slot is free it creates a new general fence and appends it to the pool.
 */
class diligent_fence_pool final {
public:
  /**
   * @brief Create an initial fence pool.
   *
   * @param device Device used to create general fences
   * @param initial_size Number of fences created eagerly; at least 1
   * @throws std::runtime_error If fence creation fails
   */
  explicit diligent_fence_pool(Diligent::IRenderDevice& device,
                               Diligent::IDeviceContext& immediate,
                               std::uint32_t initial_size = 8);

  [[nodiscard]] std::shared_ptr<fence_timeline> timeline() const noexcept;

  bool acquire(std::uint64_t value);
  bool signal(std::uint64_t value);
  void poll_completed() noexcept;
  void cancel(std::uint64_t value) noexcept;

  [[nodiscard]] std::uint32_t fence_pool_expansions() const noexcept;
  void reset_fence_pool_expansions() noexcept;

private:
  struct slot {
    Diligent::RefCntAutoPtr<Diligent::IFence> fence;
    std::uint64_t value = 0;
    bool in_use = false;
  };

  void add_fence();
  void advance_timeline(std::uint64_t value) noexcept;

  Diligent::IRenderDevice& device_;
  Diligent::IDeviceContext& immediate_;
  std::shared_ptr<fence_timeline> timeline_ = std::make_shared<fence_timeline>();
  std::vector<slot> slots_;
  std::uint32_t fence_pool_expansions_ = 0;
};

} // namespace runtime
} // namespace cyberverse
