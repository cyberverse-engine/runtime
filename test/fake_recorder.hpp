#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "cyberverse/runtime/diligent_recorder.hpp"
#include "cyberverse/runtime/frame_backend.hpp"

namespace test_support {

struct fake_command_list {
  std::vector<int> commands;
};

using fake_command_list_ptr = std::shared_ptr<fake_command_list>;

struct fake_deferred_context {
  std::vector<int> commands;
  bool begun = false;
  int finish_frames = 0;

  void FinishFrame() { ++finish_frames; }
};

struct fake_immediate_context {
  std::vector<std::vector<int>> executed;
};

struct fake_swap_chain {
  int presents = 0;
  bool last_vsync = true;
};

struct fake_recorder {
  using deferred_context = fake_deferred_context;
  using immediate_context_id_type = std::uint32_t;
  using command_list = fake_command_list_ptr;

  static inline bool fail_finish = false;

  static void begin_record(deferred_context& ddc, immediate_context_id_type) {
    ddc.begun = true;
    ddc.commands.clear();
  }

  static std::optional<command_list> finish_record(deferred_context& ddc) {
    if (fail_finish) {
      return std::nullopt;
    }
    auto commands = std::make_shared<fake_command_list>();
    commands->commands = ddc.commands;
    return commands;
  }
};

struct fake_frame_backend {
  using immediate_context = fake_immediate_context;
  using swap_chain = fake_swap_chain;
  using immediate_context_id_type = std::uint32_t;

  static inline bool fail_execute = false;
  static inline int wait_idle_count = 0;

  static bool execute(immediate_context& immediate, fake_command_list_ptr& commands) {
    if (fail_execute) {
      return false;
    }
    immediate.executed.push_back(commands->commands);
    return true;
  }

  static void wait_idle(immediate_context&) { ++wait_idle_count; }
};

struct fake_presenter {
  static inline bool fail_present = false;

  bool operator()(fake_swap_chain& swap_chain, bool vsync) const {
    if (fail_present) {
      return false;
    }
    ++swap_chain.presents;
    swap_chain.last_vsync = vsync;
    return true;
  }
};

} // namespace test_support
