/**
 * @file scheduler_impl.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Lifecycle, worker pool, root scope, and registry implementation for scheduler
 * @version 0.1
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/execution/scheduler.hpp"

#include "cyberverse/runtime/execution/detail/scope_state.hpp"

#include <memory>
#include <system_error>
#include <thread>
#include <utility>

namespace cyberverse {
namespace runtime {
namespace execution {
namespace detail {

std::error_code scheduler_impl::init(scheduler_init_options options) {
  std::unique_lock lock(mutex_);
  if (state_ == state::initialized) {
    return make_error_code(scheduler_errc::already_initialized);
  }
  if (state_ == state::closing || state_ == state::closed) {
    return make_error_code(scheduler_errc::closed);
  }

  std::uint32_t thread_count = options.thread_count;
  if (thread_count == 0) {
    thread_count = std::thread::hardware_concurrency();
    if (thread_count == 0) {
      thread_count = 1;
    }
  }

  try {
    auto pool = std::make_unique<exec::static_thread_pool>(thread_count);
    // The root scope owns every scheduler-direct operation and its stop source.
    // It is registered like any child scope, so close() has one drain path.
    auto root = std::make_shared<scope_state>(registry_, pool->get_scheduler());
    if (!registry_->add(root)) {
      return make_error_code(scheduler_errc::init_failed);
    }
    pool_ = std::move(pool);
    root_ = std::move(root);
    state_ = state::initialized;
  } catch (...) {
    pool_.reset();
    root_.reset();
    return make_error_code(scheduler_errc::init_failed);
  }

  return {};
}

void scheduler_impl::require_initialized() {
  std::lock_guard lock(mutex_);
  if (state_ == state::uninitialized) {
    throw std::system_error{ make_error_code(scheduler_errc::not_initialized) };
  }
}

std::shared_ptr<scope_state> scheduler_impl::root() {
  std::lock_guard lock(mutex_);
  if (state_ == state::uninitialized || !root_) {
    throw std::system_error{ make_error_code(scheduler_errc::not_initialized) };
  }
  return root_;
}

void scheduler_impl::close_if_initialized() noexcept {
  {
    std::lock_guard lock(mutex_);
    if (state_ == state::uninitialized) {
      return;
    }
  }
  try {
    (void)close();
  } catch (...) {
    // A destructor must not throw; close() already drained everything it could.
  }
}

std::shared_ptr<scope_state> scheduler_impl::make_scope_state() {
  std::lock_guard lock(mutex_);
  if (state_ != state::initialized || !pool_) {
    return nullptr;
  }

  auto scope = std::make_shared<scope_state>(registry_, pool_->get_scheduler());
  if (!registry_->add(scope)) {
    return nullptr;
  }
  return scope;
}

std::error_code scheduler_impl::close() {
  std::unique_lock lock(mutex_);
  if (state_ == state::uninitialized) {
    return make_error_code(scheduler_errc::not_initialized);
  }
  if (state_ == state::closing) {
    close_condition_.wait(lock, [this] {
      return state_ == state::closed;
    });
    return close_error_;
  }
  if (state_ == state::closed) {
    return close_error_;
  }

  // Move the pool out before waiting. New submissions observe closing and fail,
  // while operations already associated with a scope keep running.
  state_ = state::closing;
  auto pool = std::move(pool_);
  lock.unlock();

  std::error_code error;

  // The registry holds the root scope and every child scope created by
  // make_scope(); there is no separate root drain path. Cancel every scope
  // first so cancellation is not serialized behind another scope's drain, then
  // close and join them before the pool is released. The snapshot keeps each
  // scope state alive even if its owner is destroyed concurrently.
  auto scopes = registry_->begin_close();
  for (const auto& scope : scopes) {
    scope->request_stop();
  }
  for (const auto& scope : scopes) {
    scope->close();
  }
  for (const auto& scope : scopes) {
    try {
      scope->join();
    } catch (...) {
      error = make_error_code(scheduler_errc::close_failed);
    }
  }

  // join() guarantees that no operation still references a scope. The pool
  // destructor can now stop its worker threads without abandoning queued work.
  pool.reset();

  lock.lock();
  state_ = state::closed;
  close_error_ = error;
  lock.unlock();
  close_condition_.notify_all();
  return error;
}

} // namespace detail
} // namespace execution
} // namespace runtime
} // namespace cyberverse
