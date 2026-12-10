/**
 * @file error.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Error category for the runtime execution facilities
 * @version 0.1
 * @date 2026-12-10
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/execution/error.hpp"

#include <string>
#include <system_error>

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
    case scheduler_errc::invalid_argument:
      return "scheduler received an invalid argument";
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

} // namespace execution
} // namespace runtime
} // namespace cyberverse
