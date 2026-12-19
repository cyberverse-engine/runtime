/**
 * @file logic_module.cpp
 * @brief logic_module control and callback registration
 * @version 0.1
 * @date 2026-12-18
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/logic_module.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "cyberverse/runtime/logic_runtime.hpp"

namespace cyberverse {
namespace runtime {

logic_module::logic_module(logic_runtime& runtime,
                           std::uint64_t id,
                           std::string name,
                           std::shared_ptr<frame::time_domain> time_domain,
                           const frame::fixed_step_config& fixed_step_config)
    : runtime_(&runtime)
    , id_(id)
    , name_(std::move(name))
    , time_domain_(std::move(time_domain))
    , fixed_step_scheduler_(fixed_step_config) {}

logic_module::~logic_module() = default;

void logic_module::ensure_control_allowed() const {
  if (runtime_ != nullptr) {
    runtime_->ensure_control_allowed();
  }
}

void logic_module::set_active(bool active) {
  ensure_control_allowed();
  active_ = active;
}

void logic_module::set_fixed_step_config(const frame::fixed_step_config& config) {
  ensure_control_allowed();
  fixed_step_scheduler_.set_config(config);
}

void logic_module::reset_fixed_step_accumulator() {
  ensure_control_allowed();
  fixed_step_scheduler_.reset();
}

std::vector<logic_module::callback_entry>& logic_module::callbacks(logic_phase phase) noexcept {
  switch (phase) {
  case logic_phase::fixed_step:
    return fixed_callbacks_;
  case logic_phase::variable_step:
    return variable_callbacks_;
  case logic_phase::finalize:
    return finalize_callbacks_;
  }
  // Every enumerator is handled above; this return only keeps the compiler
  // from warning about a missing path after the exhaustive switch.
  return finalize_callbacks_;
}

logic_module::callback_handle logic_module::add_callback(logic_phase phase, callback_type callback) {
  if (!callback) {
    throw std::invalid_argument("logic_module cannot register an empty callback");
  }
  ensure_control_allowed();

  const std::uint64_t id = next_callback_id_++;
  callbacks(phase).push_back(callback_entry{ .id = id, .callback = std::move(callback) });
  return callback_handle{ .value = id };
}

logic_module::callback_handle logic_module::add_fixed(callback_type callback) {
  return add_callback(logic_phase::fixed_step, std::move(callback));
}

logic_module::callback_handle logic_module::add_variable(callback_type callback) {
  return add_callback(logic_phase::variable_step, std::move(callback));
}

logic_module::callback_handle logic_module::add_finalize(callback_type callback) {
  return add_callback(logic_phase::finalize, std::move(callback));
}

bool logic_module::remove_callback(callback_handle handle) {
  ensure_control_allowed();
  if (!handle.is_valid()) {
    return false;
  }

  for (std::vector<callback_entry>* entries : { &fixed_callbacks_, &variable_callbacks_, &finalize_callbacks_ }) {
    const auto it = std::ranges::find(*entries, handle.value, &callback_entry::id);
    if (it != entries->end()) {
      entries->erase(it);
      return true;
    }
  }
  return false;
}

} // namespace runtime
} // namespace cyberverse
