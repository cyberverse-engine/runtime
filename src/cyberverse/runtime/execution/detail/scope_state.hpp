/**
 * @file scope_state.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Shared state of one task_scope
 * @version 0.1
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <memory>
#include <mutex>
#include <optional>
#include <system_error>
#include <utility>

#include <exec/static_thread_pool.hpp>
#include <stdexec/execution.hpp>

#include "cyberverse/runtime/execution/detail/scope_registry.hpp"
#include "cyberverse/runtime/execution/detail/stop_source.hpp"
#include "cyberverse/runtime/execution/detail/submit_core.hpp"
#include "cyberverse/runtime/execution/error.hpp"

/*
 * This header is included after schedule_options is visible (scheduler.hpp
 * defines it before including its detail headers); the error symbols come from
 * execution/error.hpp, which this header includes directly.
 */

namespace cyberverse {
namespace runtime {
namespace execution {
namespace detail {

/**
 * @brief Shared state of one task_scope.
 *
 * The state owns the counting scope, the scope-wide stop source, and a
 * non-owning pool scheduler handle. It is held through shared_ptr by the
 * task_scope (and by a strand that must keep the state alive),
 * so its address is stable across task_scope moves.
 *
 * submit_with() is the owner contract shared with scheduler_impl: it serializes
 * the submission with close(), rejects it with the lifecycle error, hands the
 * builder the pool scheduler, a base environment, and the scope-wide stop
 * token, adapts the returned sender to the spawnable form, and associates it
 * with the counting scope.
 */
struct scope_state {
  /**
   * @brief Create an open scope state bound to @p scheduler.
   *
   * @param registry Scheduler-owned registry used to unregister on destruction.
   * @param scheduler Pool scheduler the scope submits to.
   */
  scope_state(std::shared_ptr<scope_registry> registry, exec::static_thread_pool::scheduler scheduler);

  scope_state(const scope_state&) = delete;
  scope_state& operator=(const scope_state&) = delete;
  scope_state(scope_state&&) = delete;
  scope_state& operator=(scope_state&&) = delete;

  /** @brief Unregister from the owning registry. */
  ~scope_state();

  /**
   * @brief Spawn one operation into this scope through @p build.
   *
   * Calls to submit_with() and close() are serialized by the state mutex, so a
   * submission either spawns before the close and is joined, or observes the
   * close and fails with `closed`.
   *
   * @tparam Build Callable `(pool_scheduler, env const&, stop_token) -> sender`.
   * @param build Builder producing the sender to spawn.
   * @return Empty error code if spawned; `closed` or `submit_failed` otherwise.
   */
  template <typename Build>
  std::error_code submit_with(Build&& build) {
    std::lock_guard lock(mutex);
    if (closed || registry->closing()) {
      return make_error_code(scheduler_errc::closed);
    }

    try {
      auto base_env = stdexec::env{ stdexec::prop{ stdexec::get_start_scheduler, scheduler },
                                    stdexec::prop{ stdexec::get_allocator, std::allocator<std::byte>{} } };
      auto work = make_spawnable(build(scheduler, base_env, stop.get_token()));
      stdexec::spawn(std::move(work), counting->get_token(), std::move(base_env));
    } catch (...) {
      return make_error_code(scheduler_errc::submit_failed);
    }
    return {};
  }

  /**
   * @brief Pool scheduler handle while the scope and its owner are open.
   *
   * @return Copyable scheduler, or `std::nullopt` once the scope is closed or
   *         the owning scheduler has begun closing.
   */
  [[nodiscard]] std::optional<exec::static_thread_pool::scheduler> scheduler_if_open() const;

  /** @brief Request cooperative cancellation of every operation in the scope. */
  void request_stop() noexcept;

  /** @brief Close the scope so no new operation is accepted; idempotent. */
  void close() noexcept;

  /** @brief Block until every accepted operation has finished; idempotent. */
  void join();

  /** @brief Serializes submit_with() and close(). */
  mutable std::mutex mutex;

  /** @brief Registry that must outlive this state; used for unregistration. */
  std::shared_ptr<scope_registry> registry;

  /** @brief Counting scope tracking every accepted operation. */
  std::unique_ptr<stdexec::simple_counting_scope> counting;

  /** @brief Scope-wide cooperative cancellation source. */
  aggregate_stop_source stop;

  /** @brief Non-owning handle to the pool the scope submits to. */
  exec::static_thread_pool::scheduler scheduler;

  /** @brief Whether the scope no longer accepts operations. */
  bool closed = false;
};

} // namespace detail
} // namespace execution
} // namespace runtime
} // namespace cyberverse
