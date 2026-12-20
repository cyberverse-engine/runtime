/**
 * @file logic_runtime.cpp
 * @brief logic_runtime module scheduling and logic frame execution
 * @version 0.1
 * @date 2026-12-18
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/logic_runtime.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <utility>

#include "cyberverse/runtime/frame/detail/time_domain_access.hpp"

namespace cyberverse {
namespace runtime {
namespace {

/**
 * @brief Reset the runtime's reentrancy flag on every return and exception path.
 */
class frame_execution_guard {
public:
  explicit frame_execution_guard(bool& in_frame) noexcept : in_frame_(in_frame) { in_frame_ = true; }

  ~frame_execution_guard() { in_frame_ = false; }

  frame_execution_guard(const frame_execution_guard&) = delete;
  frame_execution_guard& operator=(const frame_execution_guard&) = delete;

private:
  bool& in_frame_;
};

} // namespace

logic_runtime::logic_runtime() : root_time_domain_(frame::detail::time_domain_access::make_root()) {}

logic_runtime::~logic_runtime() = default;

void logic_runtime::ensure_control_allowed() const {
  if (in_frame_) {
    throw std::logic_error("logic_runtime cannot change module state while a logic frame is running");
  }
}

logic_module& logic_runtime::create_module(std::string name, frame::fixed_step_config fixed_step_config) {
  ensure_control_allowed();

  // A module owns its time domain; the ancestor chain is kept alive from the
  // child rather than by the root or a registry.
  std::shared_ptr<frame::time_domain> time_domain = frame::make_time_domain(*root_time_domain_);

  // std::make_unique cannot name a private constructor even from a friend;
  // construct the object directly while this member has access.
  std::unique_ptr<logic_module> module(
      new logic_module(*this, next_module_id_++, std::move(name), std::move(time_domain), fixed_step_config));
  logic_module& reference = *module;
  modules_.push_back(std::move(module));
  sort_modules();
  return reference;
}

bool logic_runtime::destroy_module(logic_module& module) {
  ensure_control_allowed();

  const auto it = std::find_if(modules_.begin(), modules_.end(), [&module](const auto& candidate) {
    return candidate.get() == &module;
  });
  if (it == modules_.end()) {
    return false;
  }

  module.runtime_ = nullptr;
  modules_.erase(it);
  return true;
}

void logic_runtime::set_module_order(logic_module& module, module_order_key order) {
  ensure_control_allowed();

  const auto it = std::find_if(modules_.begin(), modules_.end(), [&module](const auto& candidate) {
    return candidate.get() == &module;
  });
  if (it == modules_.end()) {
    throw std::invalid_argument("logic_runtime::set_module_order requires a module owned by this runtime");
  }

  module.order_ = order;
  sort_modules();
}

void logic_runtime::sort_modules() {
  std::sort(modules_.begin(), modules_.end(), [](const auto& lhs, const auto& rhs) {
    if (lhs->order_ != rhs->order_) {
      return lhs->order_ < rhs->order_;
    }
    return lhs->id_ < rhs->id_;
  });
}

logic_module* logic_runtime::find_module(std::uint64_t id) const noexcept {
  const auto it = std::find_if(modules_.begin(), modules_.end(), [id](const auto& module) {
    return module->id() == id;
  });
  return it == modules_.end() ? nullptr : it->get();
}

void logic_runtime::run_frame(double frame_delta) {
  if (in_frame_) {
    throw std::logic_error("logic_runtime::run_frame cannot be called reentrantly");
  }

  frame_execution_guard guard{ in_frame_ };

  // Root is advanced as a single node. Each module's owned subtree is then
  // advanced exactly once; inactive modules still receive time so their
  // accumulator stays valid when re-activated. Do not call root->update():
  // that would traverse module children and advance them a second time.
  root_time_domain_->advance(frame_delta);
  for (std::unique_ptr<logic_module>& module_pointer : modules_) {
    module_pointer->time_domain_->advance_subtree(frame_delta);
  }
  // Root itself is intentionally advanced as a single node, so its own weak
  // child list is not visited by advance_subtree(). Keep it tidy separately;
  // module domains remain responsible for pruning their own subtrees.
  frame::detail::time_domain_access::prune_expired_children(*root_time_domain_);

  for (std::unique_ptr<logic_module>& module_pointer : modules_) {
    logic_module& module = *module_pointer;
    if (!module.active_) {
      continue;
    }

    const double delta = module.time_domain_->delta();
    const frame::fixed_step_result steps = module.fixed_step_scheduler_.step(delta);
    const double fixed_step_delta = module.fixed_step_scheduler_.logic_step();
    const double time = module.time_domain_->total_time();

    for (int step = 0; step < steps.logic_steps; ++step) {
      logic_frame_context context(frame_index_,
                                  module.id_,
                                  module.name_,
                                  logic_phase::fixed_step,
                                  delta,
                                  time,
                                  static_cast<std::uint64_t>(step),
                                  fixed_step_delta,
                                  steps.alpha);
      for (logic_module::callback_entry& entry : module.fixed_callbacks_) {
        entry.callback(context);
      }
    }

    logic_frame_context variable_context(frame_index_,
                                         module.id_,
                                         module.name_,
                                         logic_phase::variable_step,
                                         delta,
                                         time,
                                         std::nullopt,
                                         fixed_step_delta,
                                         steps.alpha);
    for (logic_module::callback_entry& entry : module.variable_callbacks_) {
      entry.callback(variable_context);
    }

    logic_frame_context finalize_context(frame_index_,
                                         module.id_,
                                         module.name_,
                                         logic_phase::finalize,
                                         delta,
                                         time,
                                         std::nullopt,
                                         fixed_step_delta,
                                         steps.alpha);
    for (logic_module::callback_entry& entry : module.finalize_callbacks_) {
      entry.callback(finalize_context);
    }
  }

  // TODO(logic-bridge): publish the completed frame's generic batch through the
  // engine-owned bridge<Payload> once the runner adapter is wired. The bridge
  // transport itself is available in frame/bridge.hpp.
  ++frame_index_;
}

} // namespace runtime
} // namespace cyberverse
