/**
 * @file scheduler.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Explicit stdexec multithread task scheduler
 * @version 0.1
 * @date 2026-12-06
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/execution/scheduler.hpp"

#include <string>
#include <thread>
#include <utility>

namespace cyberverse {
namespace runtime {
namespace execution {

namespace {

/** @brief Error category for scheduler lifecycle and submission failures. */
class scheduler_error_category_impl final : public std::error_category {
public:
  [[nodiscard]] const char* name() const noexcept override { return "cyberverse.runtime.execution.scheduler"; }

  [[nodiscard]] std::string message(int value) const override {
    switch (static_cast<scheduler_errc>(value)) {
    case scheduler_errc::not_initialized:
      return "scheduler is not initialized";
    case scheduler_errc::already_initialized:
      return "scheduler is already initialized";
    case scheduler_errc::closed:
      return "scheduler is closing or closed";
    case scheduler_errc::init_failed:
      return "scheduler initialization failed";
    case scheduler_errc::submit_failed:
      return "scheduler could not submit the task";
    case scheduler_errc::close_failed:
      return "scheduler could not drain its tasks";
    }
    return "unknown scheduler error";
  }
};

} // namespace

const std::error_category& scheduler_error_category() noexcept {
  static const scheduler_error_category_impl category;
  return category;
}

std::error_code make_error_code(scheduler_errc error) noexcept {
  return std::error_code{ static_cast<int>(error), scheduler_error_category() };
}

scheduler::scheduler() : impl_(std::make_unique<detail::scheduler_impl>()) {}

scheduler::~scheduler() {
  if (impl_) {
    (void)impl_->close();
  }
}

std::error_code scheduler::init(scheduler_init_options options) { return impl_->init(options); }

std::error_code scheduler::close() { return impl_->close(); }

scheduler& default_scheduler() {
  static scheduler instance;
  return instance;
}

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
    auto scope = std::make_unique<stdexec::simple_counting_scope>();
    pool_ = std::move(pool);
    scope_ = std::move(scope);
    state_ = state::initialized;
  } catch (...) {
    pool_.reset();
    scope_.reset();
    return make_error_code(scheduler_errc::init_failed);
  }

  return {};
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

  // Move the pool and scope out before waiting. New submissions observe
  // closing and fail, while tasks already associated with the scope keep
  // running and are tracked by join().
  state_ = state::closing;
  auto scope = std::move(scope_);
  auto pool = std::move(pool_);
  lock.unlock();

  std::error_code error;
  if (scope) {
    scope->close();
    try {
      (void)stdexec::sync_wait(scope->join());
    } catch (...) {
      error = make_error_code(scheduler_errc::close_failed);
    }
  }

  // join() guarantees that no submitted operation still references the scope.
  // The pool destructor can now stop its worker threads without abandoning
  // queued operations.
  scope.reset();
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
