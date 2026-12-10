/**
 * @file error.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Error codes shared by the runtime execution facilities
 * @version 0.1
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <system_error>

namespace cyberverse {
namespace runtime {
namespace execution {

/**
 * @brief Logical errors reported by scheduler, task_scope, and strand operations.
 *
 * The enum lives next to the facilities that share it rather than in
 * scheduler.hpp: task_scope and strand report the same submission and lifecycle
 * codes (closed, submit_failed, invalid_argument) even though only the
 * scheduler owns a pool and can report not_initialized / init_failed /
 * close_failed.
 */
enum class scheduler_errc : int {
  not_initialized = 1, ///< Scheduler has not been initialized
  already_initialized, ///< init() was already called successfully
  closed,              ///< Scheduler or scope is closing or closed
  init_failed,         ///< Worker pool or internal scope creation failed
  submit_failed,       ///< A sender could not be spawned
  close_failed,        ///< Waiting for submitted tasks failed
  invalid_argument,    ///< A required argument was null or otherwise invalid
};

/** @brief Error category for scheduler_errc. */
[[nodiscard]] const std::error_category& scheduler_error_category() noexcept;

/** @brief Create std::error_code from scheduler_errc. */
[[nodiscard]] std::error_code make_error_code(scheduler_errc error) noexcept;

} // namespace execution
} // namespace runtime
} // namespace cyberverse

namespace std {
template <>
struct is_error_code_enum<cyberverse::runtime::execution::scheduler_errc> : true_type {};
} // namespace std
