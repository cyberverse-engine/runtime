/**
 * @file diligent_recorder.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Diligent command-recording policy
 * @version 0.2
 * @date 2026-11-01
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <concepts>
#include <cstdint>
#include <optional>

#include <CommandList.h>
#include <DeviceContext.h>
#include <RefCntAutoPtr.hpp>

namespace cyberverse {
namespace runtime {

/**
 * @brief Default command recorder backed by a Diligent deferred context.
 *
 * The policy is a compile-time seam: runtime templates default to it, while
 * tests can supply a fake recorder without a GPU.
 */
struct diligent_recorder {
  using deferred_context = Diligent::IDeviceContext;
  using immediate_context_id_type = Diligent::Uint32;
  using command_list = Diligent::RefCntAutoPtr<Diligent::ICommandList>;

  static void begin_record(deferred_context& ddc, immediate_context_id_type immediate_context_id) {
    ddc.Begin(immediate_context_id);
  }

  static std::optional<command_list> finish_record(deferred_context& ddc) {
    Diligent::ICommandList* raw = nullptr;
    ddc.FinishCommandList(&raw);
    if (raw == nullptr) {
      return std::nullopt;
    }
    command_list commands;
    commands.Attach(raw);
    return commands;
  }
};

/**
 * @brief Compile-time command-recording backend requirements.
 */
template <typename Recorder>
concept CommandRecorder = requires(typename Recorder::deferred_context& ddc,
                                   typename Recorder::command_list&,
                                   typename Recorder::immediate_context_id_type immediate_context_id) {
  typename Recorder::deferred_context;
  typename Recorder::immediate_context_id_type;
  typename Recorder::command_list;

  { Recorder::begin_record(ddc, immediate_context_id) } -> std::same_as<void>;
  { Recorder::finish_record(ddc) } -> std::same_as<std::optional<typename Recorder::command_list>>;
};

} // namespace runtime
} // namespace cyberverse
