/**
 * @file fence.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Completion fence token implementation
 * @version 0.3
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/fence.hpp"

namespace cyberverse {
namespace runtime {

// Every token starts with owned shared state so copies can observe the same
// completion status, including a token copied by a record stage.
fence_token::fence_token() : state_(std::make_shared<state>()) {}

bool fence_token::has_state() const noexcept { return state_ != nullptr; }

fence_status fence_token::status() const noexcept {
  if (!state_) {
    return fence_status::none;
  }

  const fence_status current = state_->status.load(std::memory_order_acquire);
  if (current != fence_status::pending) {
    return current;
  }

  // Resolve pending against the monotonic completed-value watermark. A value
  // of zero means the token has not been bound to a submission yet.
  const std::uint64_t submit_value = state_->value.load(std::memory_order_acquire);
  const std::shared_ptr<fence_timeline> timeline = state_->timeline;
  if (timeline != nullptr && submit_value != 0 && timeline->completed.load(std::memory_order_acquire) >= submit_value) {
    return fence_status::complete;
  }
  return fence_status::pending;
}

bool fence_token::is_complete() const noexcept {
  const fence_status current = status();
  return current == fence_status::none || current == fence_status::complete;
}

bool fence_token::is_terminal() const noexcept {
  switch (status()) {
  case fence_status::none:
  case fence_status::complete:
  case fence_status::cancelled:
  case fence_status::failed:
    return true;
  case fence_status::unsubmitted:
  case fence_status::pending:
    return false;
  }
  return false;
}

bool fence_token::is_releasable() const noexcept {
  const fence_status current = status();
  return current == fence_status::none || current == fence_status::complete || current == fence_status::cancelled;
}

std::uint64_t fence_token::value() const noexcept {
  return state_ != nullptr ? state_->value.load(std::memory_order_acquire) : 0;
}

void fence_token::bind(std::shared_ptr<fence_timeline> timeline, std::uint64_t submit_value) noexcept {
  // A moved-from token has no state; recreate it before binding so the submit
  // path never needs a separate null check.
  if (!state_) {
    state_ = std::make_shared<state>();
  }
  state_->value.store(submit_value, std::memory_order_release);
  state_->timeline = std::move(timeline);
  state_->status.store(fence_status::pending, std::memory_order_release);
}

void fence_token::mark_none() noexcept {
  if (state_) {
    state_->status.store(fence_status::none, std::memory_order_release);
  }
}

void fence_token::cancel() noexcept {
  if (state_) {
    state_->status.store(fence_status::cancelled, std::memory_order_release);
  }
}

void fence_token::fail() noexcept {
  if (state_) {
    state_->status.store(fence_status::failed, std::memory_order_release);
  }
}

void fence_token::cancel_if_unsubmitted() noexcept {
  // A recorded pass destroyed before submission must be marked cancelled, not
  // failed; submitted passes keep their fence state for later release.
  if (state_ && state_->status.load(std::memory_order_acquire) == fence_status::unsubmitted) {
    state_->status.store(fence_status::cancelled, std::memory_order_release);
  }
}

} // namespace runtime
} // namespace cyberverse
