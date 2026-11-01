#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <memory>
#include <vector>

#include "cyberverse/runtime/fence_pool.hpp"

namespace test_support {

class fake_fence_pool final {
public:
  [[nodiscard]] std::shared_ptr<cyberverse::runtime::fence_timeline> timeline() const noexcept { return timeline_; }

  bool acquire(std::uint64_t value) {
    poll_completed();
    auto free_entry = std::find_if(entries_.begin(), entries_.end(), [](const entry& candidate) {
      return !candidate.in_use;
    });
    if (free_entry == entries_.end()) {
      entries_.push_back(entry{});
      ++fence_pool_expansions_;
      free_entry = std::prev(entries_.end());
    }
    free_entry->value = value;
    free_entry->in_use = true;
    free_entry->signaled = false;
    free_entry->complete = false;
    return true;
  }

  static inline bool fail_signal = false;

  bool signal(std::uint64_t value) {
    if (fail_signal) {
      return false;
    }
    const auto found = std::find_if(entries_.begin(), entries_.end(), [value](const entry& candidate) {
      return candidate.in_use && candidate.value == value;
    });
    if (found == entries_.end()) {
      return false;
    }
    found->signaled = true;
    return true;
  }

  void poll_completed() noexcept {
    for (entry& candidate : entries_) {
      if (!candidate.in_use || !candidate.signaled || !candidate.complete) {
        continue;
      }
      advance_timeline(candidate.value);
      candidate.in_use = false;
      candidate.signaled = false;
    }
  }

  void cancel(std::uint64_t value) noexcept {
    const auto found = std::find_if(entries_.begin(), entries_.end(), [value](const entry& candidate) {
      return candidate.in_use && candidate.value == value;
    });
    if (found != entries_.end()) {
      found->in_use = false;
      found->signaled = false;
      found->complete = false;
    }
  }

  [[nodiscard]] std::uint32_t fence_pool_expansions() const noexcept { return fence_pool_expansions_; }

  void reset_fence_pool_expansions() noexcept { fence_pool_expansions_ = 0; }

  void complete(std::uint64_t value) noexcept {
    const auto found = std::find_if(entries_.begin(), entries_.end(), [value](const entry& candidate) {
      return candidate.in_use && candidate.value == value;
    });
    if (found != entries_.end()) {
      found->complete = true;
    }
  }

private:
  struct entry {
    std::uint64_t value = 0;
    bool in_use = false;
    bool signaled = false;
    bool complete = false;
  };

  void advance_timeline(std::uint64_t value) noexcept {
    std::uint64_t current = timeline_->completed.load(std::memory_order_relaxed);
    while (current < value && !timeline_->completed.compare_exchange_weak(
                                  current, value, std::memory_order_release, std::memory_order_relaxed)) {
    }
  }

  std::shared_ptr<cyberverse::runtime::fence_timeline> timeline_{
    std::make_shared<cyberverse::runtime::fence_timeline>()
  };
  std::vector<entry> entries_;
  std::uint32_t fence_pool_expansions_ = 0;
};

} // namespace test_support
