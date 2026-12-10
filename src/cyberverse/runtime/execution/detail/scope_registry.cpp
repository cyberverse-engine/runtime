/**
 * @file scope_registry.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Implementation of the scheduler-owned scope registry
 * @version 0.1
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/execution/detail/scope_registry.hpp"

#include <memory>
#include <mutex>
#include <vector>

namespace cyberverse {
namespace runtime {
namespace execution {
namespace detail {

bool scope_registry::add(const std::shared_ptr<scope_state>& state) {
  std::lock_guard lock(mutex_);
  if (closing_.load(std::memory_order_relaxed)) {
    return false;
  }
  scopes_.push_back(state);
  return true;
}

void scope_registry::remove(scope_state* state) noexcept {
  std::lock_guard lock(mutex_);
  std::erase_if(scopes_, [state](const std::weak_ptr<scope_state>& entry) {
    const auto locked = entry.lock();
    return !locked || locked.get() == state;
  });
}

std::vector<std::shared_ptr<scope_state>> scope_registry::begin_close() {
  std::lock_guard lock(mutex_);
  closing_.store(true, std::memory_order_release);

  std::vector<std::shared_ptr<scope_state>> live;
  live.reserve(scopes_.size());
  for (const auto& entry : scopes_) {
    if (auto state = entry.lock()) {
      live.push_back(std::move(state));
    }
  }
  scopes_.clear();
  return live;
}

} // namespace detail
} // namespace execution
} // namespace runtime
} // namespace cyberverse
