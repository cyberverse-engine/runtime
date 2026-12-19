/**
 * @file time_source.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Monotonic physical time source abstraction
 * @version 0.2
 * @date 2026-11-16
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <chrono>

namespace cyberverse {
namespace runtime {

/**
 * @brief Monotonic physical time source used for pacing and wait deadlines.
 *
 * The frame delta itself is passed explicitly to logic_runtime::run_frame by
 * the application's runner so callers can inject synthetic time. A time_source
 * only answers "what time is it now" and "sleep until this deadline"; it lets
 * tests provide deterministic pacing (including logic_pacer) without touching
 * the real system clock.
 *
 * This type is deliberately separate from `frame::time_domain`: a time source
 * is physical and unmodifiable, while a time domain is a logical clock that can
 * be paused, scaled, and nested.
 */
class time_source {
public:
  virtual ~time_source() = default;

  time_source(const time_source&) = delete;
  time_source& operator=(const time_source&) = delete;
  time_source(time_source&&) = delete;
  time_source& operator=(time_source&&) = delete;

  /** @brief Monotonic time in seconds. The origin is implementation-defined. */
  virtual double now() noexcept = 0;

  /**
   * @brief Sleep until the monotonic deadline, in seconds.
   *
   * A deadline at or before @ref now may return immediately.
   */
  virtual void sleep_until(double deadline) = 0;

protected:
  time_source() = default;
};

/**
 * @brief Default physical time source backed by `std::chrono::steady_clock`.
 */
class steady_time_source final : public time_source {
public:
  steady_time_source() noexcept = default;

  double now() noexcept override;

  void sleep_until(double deadline) override;

private:
  /** @brief Monotonic origin used to expose zero-based seconds. */
  std::chrono::steady_clock::time_point origin_ = std::chrono::steady_clock::now();
};

} // namespace runtime
} // namespace cyberverse
