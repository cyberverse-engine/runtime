/**
 * @file record_stage.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief CRTP record stage
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <concepts>
#include <cstddef>

#include <DeviceContext.h>

#include "cyberverse/runtime/record_context.hpp"
#include "cyberverse/runtime/snapshot.hpp"

namespace cyberverse {
namespace runtime {

/**
 * @brief Compile-time record stage bundle requirements.
 */
template <typename T>
concept RecordStageBundle = requires(T& t) {
  typename T::payload_type;
  { t.stage_size() } -> std::convertible_to<std::size_t>;
  {
    t.for_each_stages([](auto&) {
    })
  } -> std::same_as<void>;
};

/**
 * @brief CRTP base for one record stage.
 *
 * Derived types implement
 * `void record_impl(const snapshot<Payload>&, const record_context&, Context&)`.
 * The default context is a Diligent deferred context; tests may substitute a
 * fake recorder context.
 */
template <typename Derived, typename Payload, typename Context = Diligent::IDeviceContext>
class record_stage {
public:
  using payload_type = Payload;

  void record(const snapshot<Payload>& snap, const record_context& context, Context& deferred_context) {
    static_cast<Derived*>(this)->record_impl(snap, context, deferred_context);
  }
};

} // namespace runtime
} // namespace cyberverse
