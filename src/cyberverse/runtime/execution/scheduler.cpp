/**
 * @file scheduler.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Explicit stdexec multithread task scheduler
 * @version 0.4
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/execution/scheduler.hpp"

#include <memory>
#include <utility>

#include "cyberverse/runtime/execution/strand.hpp"
#include "cyberverse/runtime/execution/task_scope.hpp"

namespace cyberverse {
namespace runtime {
namespace execution {

scheduler::scheduler() : impl_(std::make_unique<detail::scheduler_impl>()) {}

scheduler::~scheduler() {
  if (impl_) {
    impl_->close_if_initialized();
  }
}

std::error_code scheduler::init(scheduler_init_options options) { return impl_->init(options); }

std::error_code scheduler::close() {
  impl_->require_initialized();
  return impl_->close();
}

std::optional<task_scope> scheduler::make_scope() {
  impl_->require_initialized();
  auto state = impl_->make_scope_state();
  if (!state) {
    return std::nullopt;
  }
  return task_scope{ std::move(state) };
}

strand scheduler::make_strand() { return strand{ impl_->root() }; }

scheduler& default_scheduler() {
  static scheduler instance;
  return instance;
}

} // namespace execution
} // namespace runtime
} // namespace cyberverse
