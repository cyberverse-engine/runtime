/**
 * @file scope_state.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Implementation of the shared state of one task_scope
 * @version 0.1
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
// scope_state.hpp includes detail/submit_core.hpp, whose wrappers are typed in
// terms of schedule_options; scheduler.hpp must define it before the detail
// header is parsed.
#include "cyberverse/runtime/execution/scheduler.hpp"

#include "cyberverse/runtime/execution/detail/scope_state.hpp"

#include <memory>
#include <mutex>
#include <optional>
#include <utility>

namespace cyberverse {
namespace runtime {
namespace execution {
namespace detail {

scope_state::scope_state(std::shared_ptr<scope_registry> registry, exec::static_thread_pool::scheduler scheduler)
    : registry(std::move(registry))
    , counting(std::make_unique<stdexec::simple_counting_scope>())
    , scheduler(std::move(scheduler)) {}

scope_state::~scope_state() {
  if (registry) {
    registry->remove(this);
  }
}

std::optional<exec::static_thread_pool::scheduler> scope_state::scheduler_if_open() const {
  if (!registry || registry->closing()) {
    return std::nullopt;
  }

  std::lock_guard lock(mutex);
  if (closed) {
    return std::nullopt;
  }
  return scheduler;
}

void scope_state::request_stop() noexcept { (void)stop.request_stop(); }

void scope_state::close() noexcept {
  std::lock_guard lock(mutex);
  if (closed) {
    return;
  }
  closed = true;
  counting->close();
}

void scope_state::join() {
  if (!counting) {
    return;
  }
  (void)stdexec::sync_wait(counting->join());
}

} // namespace detail
} // namespace execution
} // namespace runtime
} // namespace cyberverse
