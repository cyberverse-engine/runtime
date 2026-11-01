/**
 * @file frame_backend.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Frame submission backend policy
 * @version 0.4
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <concepts>
#include <cstdint>
#include <utility>

#include <CommandList.h>
#include <DeviceContext.h>
#include <RefCntAutoPtr.hpp>
#include <SwapChain.h>

namespace cyberverse {
namespace runtime {

/**
 * @brief Compile-time frame backend type requirements.
 *
 * The backend owns the immediate context, swap chain, and immediate-context id
 * type. Command recording itself is supplied by a separate CommandRecorder.
 */
template <typename Backend>
concept FrameBackend = requires(typename Backend::immediate_context& immediate) {
  typename Backend::immediate_context;
  typename Backend::swap_chain;
  typename Backend::immediate_context_id_type;
  { Backend::wait_idle(immediate) } -> std::same_as<void>;
};

/**
 * @brief Frame backend requirements specialized for one command-list type.
 */
template <typename Backend, typename CommandList>
concept FrameBackendFor =
    FrameBackend<Backend> && requires(typename Backend::immediate_context& immediate, CommandList& commands) {
      { Backend::execute(immediate, commands) } -> std::convertible_to<bool>;
    };

/**
 * @brief Diligent frame backend: immediate context, swap chain, and execution.
 */
struct diligent_frame_backend {
  using immediate_context = Diligent::IDeviceContext;
  using swap_chain = Diligent::ISwapChain;
  using immediate_context_id_type = Diligent::Uint32;

  static bool execute(immediate_context& immediate, Diligent::RefCntAutoPtr<Diligent::ICommandList>& commands) {
    Diligent::ICommandList* raw = commands.RawPtr();
    if (raw == nullptr) {
      return false;
    }
    immediate.ExecuteCommandLists(1, &raw);
    return true;
  }

  static void wait_idle(immediate_context& immediate) { immediate.WaitForIdle(); }
};

} // namespace runtime
} // namespace cyberverse
