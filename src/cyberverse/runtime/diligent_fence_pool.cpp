/**
 * @file diligent_fence_pool.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Diligent fence pool implementation
 * @version 0.3
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/diligent_fence_pool.hpp"

#include <algorithm>
#include <iterator>
#include <stdexcept>

namespace cyberverse {
namespace runtime {

diligent_fence_pool::diligent_fence_pool(Diligent::IRenderDevice& device,
                                         Diligent::IDeviceContext& immediate,
                                         std::uint32_t initial_size)
    : device_(device), immediate_(immediate) {
  const std::uint32_t count = std::max<std::uint32_t>(1, initial_size);
  slots_.reserve(count);
  for (std::uint32_t index = 0; index < count; ++index) {
    add_fence();
  }
}

std::shared_ptr<fence_timeline> diligent_fence_pool::timeline() const noexcept { return timeline_; }

bool diligent_fence_pool::acquire(std::uint64_t value) {
  poll_completed();

  auto free_slot = std::find_if(slots_.begin(), slots_.end(), [](const slot& candidate) {
    return !candidate.in_use;
  });
  if (free_slot == slots_.end()) {
    try {
      add_fence();
    } catch (...) {
      return false;
    }
    ++fence_pool_expansions_;
    free_slot = std::prev(slots_.end());
  }

  free_slot->value = value;
  free_slot->in_use = true;
  return true;
}

bool diligent_fence_pool::signal(std::uint64_t value) {
  const auto found = std::find_if(slots_.begin(), slots_.end(), [value](const slot& candidate) {
    return candidate.in_use && candidate.value == value;
  });
  if (found == slots_.end() || found->fence == nullptr) {
    return false;
  }

  immediate_.EnqueueSignal(found->fence, value);
  immediate_.Flush();
  return true;
}

void diligent_fence_pool::poll_completed() noexcept {
  for (slot& candidate : slots_) {
    if (!candidate.in_use || candidate.fence == nullptr) {
      continue;
    }
    if (candidate.fence->GetCompletedValue() >= candidate.value) {
      advance_timeline(candidate.value);
      candidate.in_use = false;
      candidate.value = 0;
    }
  }
}

void diligent_fence_pool::cancel(std::uint64_t value) noexcept {
  const auto found = std::find_if(slots_.begin(), slots_.end(), [value](const slot& candidate) {
    return candidate.in_use && candidate.value == value;
  });
  if (found != slots_.end()) {
    found->in_use = false;
    found->value = 0;
  }
}

std::uint32_t diligent_fence_pool::fence_pool_expansions() const noexcept { return fence_pool_expansions_; }

void diligent_fence_pool::reset_fence_pool_expansions() noexcept { fence_pool_expansions_ = 0; }

void diligent_fence_pool::add_fence() {
  Diligent::FenceDesc desc;
  desc.Type = Diligent::FENCE_TYPE_GENERAL;
  Diligent::IFence* raw = nullptr;
  device_.CreateFence(desc, &raw);
  if (raw == nullptr) {
    throw std::runtime_error("diligent_fence_pool: failed to create fence");
  }

  slot created;
  created.fence.Attach(raw);
  slots_.push_back(std::move(created));
}

void diligent_fence_pool::advance_timeline(std::uint64_t value) noexcept {
  std::uint64_t current = timeline_->completed.load(std::memory_order_relaxed);
  while (current < value && !timeline_->completed.compare_exchange_weak(
                                current, value, std::memory_order_release, std::memory_order_relaxed)) {
  }
}

} // namespace runtime
} // namespace cyberverse
