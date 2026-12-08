/**
 * @file atomic_shared_ptr.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Atomic shared ptr
 * @version 0.1
 * @date 2026-12-04
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <atomic>
#include <memory>
#include <utility>
#include <version>

// Prefer the standard atomic<shared_ptr> specialization when the library
// provides it. Keep the macro private to this header.
#if defined(__cpp_lib_atomic_shared_ptr) && __cpp_lib_atomic_shared_ptr >= 201711L
#define CYBERVERSE_RUNTIME_HAS_ATOMIC_SHARED_PTR 1
#else
#define CYBERVERSE_RUNTIME_HAS_ATOMIC_SHARED_PTR 0
#endif

namespace cyberverse {
namespace runtime {
namespace detail {

#if CYBERVERSE_RUNTIME_HAS_ATOMIC_SHARED_PTR

/**
 * @brief Atomic holder for one `std::shared_ptr<T>`.
 *
 * With a C++20 library that provides the `atomic<shared_ptr>` specialization,
 * operations use it directly. Otherwise the implementation falls back to the
 * standard atomic shared-pointer free functions. The fallback is not
 * guaranteed to be lock-free.
 *
 * The holder is neither copyable nor movable, matching `std::atomic`. All
 * operations are thread-safe; loaded and exchanged pointers keep their values
 * alive for as long as the returned `shared_ptr` exists.
 */
template <class T>
class atomic_shared_ptr_impl {
public:
  /** @brief Value type stored by the holder. */
  using value_type = T;

  atomic_shared_ptr_impl() noexcept = default;
  explicit atomic_shared_ptr_impl(std::shared_ptr<T> p) noexcept : p_(std::move(p)) {}

  atomic_shared_ptr_impl(const atomic_shared_ptr_impl&) = delete;
  atomic_shared_ptr_impl& operator=(const atomic_shared_ptr_impl&) = delete;
  atomic_shared_ptr_impl(atomic_shared_ptr_impl&&) = delete;
  atomic_shared_ptr_impl& operator=(atomic_shared_ptr_impl&&) = delete;

  /** @brief Atomically load the current pointer. */

  std::shared_ptr<T> load(std::memory_order mo = std::memory_order_seq_cst) const noexcept { return p_.load(mo); }

  void store(std::shared_ptr<T> p, std::memory_order mo = std::memory_order_seq_cst) noexcept {
    p_.store(std::move(p), mo);
  }

  std::shared_ptr<T> exchange(std::shared_ptr<T> p, std::memory_order mo = std::memory_order_seq_cst) noexcept {
    return p_.exchange(std::move(p), mo);
  }

  bool compare_exchange_strong(std::shared_ptr<T>& expected,
                               std::shared_ptr<T> desired,
                               std::memory_order success,
                               std::memory_order failure) noexcept {
    return p_.compare_exchange_strong(expected, std::move(desired), success, failure);
  }

  bool compare_exchange_strong(std::shared_ptr<T>& expected,
                               std::shared_ptr<T> desired,
                               std::memory_order mo = std::memory_order_seq_cst) noexcept {
    return p_.compare_exchange_strong(expected, std::move(desired), mo);
  }

  bool compare_exchange_weak(std::shared_ptr<T>& expected,
                             std::shared_ptr<T> desired,
                             std::memory_order success,
                             std::memory_order failure) noexcept {
    return p_.compare_exchange_weak(expected, std::move(desired), success, failure);
  }

  bool compare_exchange_weak(std::shared_ptr<T>& expected,
                             std::shared_ptr<T> desired,
                             std::memory_order mo = std::memory_order_seq_cst) noexcept {
    return p_.compare_exchange_weak(expected, std::move(desired), mo);
  }

  /** @brief Load the current value through the implicit conversion operator. */
  operator std::shared_ptr<T>() const noexcept { return load(); }

  /** @brief Store a new value through assignment. */
  atomic_shared_ptr_impl& operator=(std::shared_ptr<T> p) noexcept {
    store(std::move(p));
    return *this;
  }

  /** @brief Whether this implementation's operations are lock-free. */
  bool is_lock_free() const noexcept { return p_.is_lock_free(); }

private:
  std::atomic<std::shared_ptr<T>> p_{};
};

#else // 回退到自由函数

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

/**
 * @brief Atomic holder for one `std::shared_ptr<T>`.
 *
 * With a C++20 library that provides the `atomic<shared_ptr>` specialization,
 * operations use it directly. Otherwise the implementation falls back to the
 * standard atomic shared-pointer free functions. The fallback is not
 * guaranteed to be lock-free.
 *
 * The holder is neither copyable nor movable, matching `std::atomic`. All
 * operations are thread-safe; loaded and exchanged pointers keep their values
 * alive for as long as the returned `shared_ptr` exists.
 */
template <class T>
class atomic_shared_ptr_impl {
public:
  /** @brief Value type stored by the holder. */
  using value_type = T;

  atomic_shared_ptr_impl() noexcept = default;
  explicit atomic_shared_ptr_impl(std::shared_ptr<T> p) noexcept : p_(std::move(p)) {}

  atomic_shared_ptr_impl(const atomic_shared_ptr_impl&) = delete;
  atomic_shared_ptr_impl& operator=(const atomic_shared_ptr_impl&) = delete;
  atomic_shared_ptr_impl(atomic_shared_ptr_impl&&) = delete;
  atomic_shared_ptr_impl& operator=(atomic_shared_ptr_impl&&) = delete;

  /** @brief Atomically load the current pointer. */

  std::shared_ptr<T> load(std::memory_order mo = std::memory_order_seq_cst) const noexcept {
    return std::atomic_load_explicit(&p_, mo);
  }

  void store(std::shared_ptr<T> p, std::memory_order mo = std::memory_order_seq_cst) noexcept {
    std::atomic_store_explicit(&p_, std::move(p), mo);
  }

  std::shared_ptr<T> exchange(std::shared_ptr<T> p, std::memory_order mo = std::memory_order_seq_cst) noexcept {
    return std::atomic_exchange_explicit(&p_, std::move(p), mo);
  }

  bool compare_exchange_strong(std::shared_ptr<T>& expected,
                               std::shared_ptr<T> desired,
                               std::memory_order success,
                               std::memory_order failure) noexcept {
    return std::atomic_compare_exchange_strong_explicit(&p_, &expected, std::move(desired), success, failure);
  }

  bool compare_exchange_strong(std::shared_ptr<T>& expected,
                               std::shared_ptr<T> desired,
                               std::memory_order mo = std::memory_order_seq_cst) noexcept {
    return std::atomic_compare_exchange_strong_explicit(&p_, &expected, std::move(desired), mo, failure_order(mo));
  }

  bool compare_exchange_weak(std::shared_ptr<T>& expected,
                             std::shared_ptr<T> desired,
                             std::memory_order success,
                             std::memory_order failure) noexcept {
    return std::atomic_compare_exchange_weak_explicit(&p_, &expected, std::move(desired), success, failure);
  }

  bool compare_exchange_weak(std::shared_ptr<T>& expected,
                             std::shared_ptr<T> desired,
                             std::memory_order mo = std::memory_order_seq_cst) noexcept {
    return std::atomic_compare_exchange_weak_explicit(&p_, &expected, std::move(desired), mo, failure_order(mo));
  }

  /** @brief Load the current value through the implicit conversion operator. */
  operator std::shared_ptr<T>() const noexcept { return load(); }

  /** @brief Store a new value through assignment. */
  atomic_shared_ptr_impl& operator=(std::shared_ptr<T> p) noexcept {
    store(std::move(p));
    return *this;
  }

  /** @brief The fallback is not guaranteed to be lock-free. */
  bool is_lock_free() const noexcept { return false; }

private:
  /** @brief Derive a valid failure order for the single-order CAS overload. */
  static constexpr std::memory_order failure_order(std::memory_order success) noexcept {
    return success == std::memory_order_release   ? std::memory_order_relaxed
           : success == std::memory_order_acq_rel ? std::memory_order_acquire
           : success == std::memory_order_consume ? std::memory_order_acquire
                                                  : success;
  }

  mutable std::shared_ptr<T> p_{};
};

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#endif

} // namespace detail

template <class T>
using atomic_shared_ptr = detail::atomic_shared_ptr_impl<T>;

} // namespace runtime
} // namespace cyberverse

#undef CYBERVERSE_RUNTIME_HAS_ATOMIC_SHARED_PTR
