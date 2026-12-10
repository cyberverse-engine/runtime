/**
 * @file task_scope.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Implementation of task_scope
 * @version 0.3
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/execution/task_scope.hpp"

#include <memory>
#include <optional>
#include <utility>

#include "cyberverse/runtime/execution/detail/scope_state.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {

namespace {

/**
 * @brief Cancel, close, and join @p state; never throws.
 *
 * Used by the destructor and by move assignment, both of which must release the
 * previously owned scope without propagating a join failure.
 */
void release_scope(const std::shared_ptr<detail::scope_state>& state) noexcept {
  if (!state) {
    return;
  }

  state->request_stop();
  state->close();
  try {
    state->join();
  } catch (...) {
    // A destructor must not throw. The counting scope is closed either way, so
    // no operation can still be associated with it.
  }
}

} // namespace

task_scope::task_scope(std::shared_ptr<detail::scope_state> state) noexcept : state_(std::move(state)) {}

task_scope::task_scope(task_scope&&) noexcept = default;

task_scope& task_scope::operator=(task_scope&& other) noexcept {
  if (this != &other) {
    release_scope(state_);
    state_ = std::move(other.state_);
  }
  return *this;
}

task_scope::~task_scope() { release_scope(state_); }

std::optional<pool_scheduler> task_scope::scheduler() const {
  if (!state_) {
    return std::nullopt;
  }
  return state_->scheduler_if_open();
}

void task_scope::request_stop() noexcept {
  if (state_) {
    state_->request_stop();
  }
}

void task_scope::close() noexcept {
  if (state_) {
    state_->close();
  }
}

void task_scope::join() {
  if (state_) {
    state_->join();
  }
}

} // namespace execution
} // namespace runtime
} // namespace cyberverse
