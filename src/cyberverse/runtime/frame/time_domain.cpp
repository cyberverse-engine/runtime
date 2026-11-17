/**
 * @file time_domain.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Time domain implementation
 * @version 0.1
 * @date 2026-10-23
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/frame/time_domain.hpp"

#include <algorithm>
#include <cmath>

#include "cyberverse/runtime/frame/detail/timing.hpp"

namespace cyberverse::runtime::frame {

time_domain::time_domain(std::string_view name) : name_(name) {}

std::string_view time_domain::name() const noexcept { return name_; }

bool time_domain::is_root() const noexcept { return parent_.expired(); }

void time_domain::set_paused(bool paused) noexcept { local_paused_ = paused; }

void time_domain::set_time_scale(double scale) noexcept {
  // NaN/inf fall back to normal speed; valid scales are clamped to the
  // documented [0, 100] range so inheritance cannot overflow.
  if (!std::isfinite(scale)) {
    scale = 1.0;
  }
  local_time_scale_ = std::clamp(scale, 0.0, 100.0);
}

bool time_domain::is_paused_locally() const noexcept { return local_paused_; }

double time_domain::local_time_scale() const noexcept { return local_time_scale_; }

bool time_domain::is_paused() const noexcept {
  // Pause is inherited: a node is paused if it or any live ancestor is paused.
  if (local_paused_) {
    return true;
  }
  const std::shared_ptr<time_domain> parent = parent_.lock();
  return parent ? parent->is_paused() : false;
}

double time_domain::effective_time_scale() const noexcept {
  // The effective scale is the product along the live ancestor chain. Detached
  // nodes stop inheriting immediately because the weak parent link expires.
  const std::shared_ptr<time_domain> parent = parent_.lock();
  const double parent_scale = parent ? parent->effective_time_scale() : 1.0;
  return local_time_scale_ * parent_scale;
}

double time_domain::delta() const noexcept { return frame_delta_; }

double time_domain::total_time() const noexcept { return total_time_; }

void time_domain::update(double frame_delta) noexcept {
  // Children receive the already-sanitized real delta so each branch can apply
  // its own accumulated pause/scale state.
  const double delta = detail::sanitize_delta(frame_delta);
  frame_delta_ = is_paused() ? 0.0 : delta * effective_time_scale();
  total_time_ += frame_delta_;

  for (const std::shared_ptr<time_domain>& child : children_) {
    child->update(delta);
  }
}

bool time_domain::contains(std::string_view name) const noexcept { return find_child(name) != nullptr; }

std::shared_ptr<time_domain>& time_domain::ensure(std::string_view name) {
  // Direct children have flat names; path parsing is the tree's responsibility.
  if (name.empty() || name.find('/') != std::string_view::npos) {
    throw std::invalid_argument("time_domain::ensure: invalid child name");
  }

  const auto it = std::find_if(children_.begin(), children_.end(), [name](const std::shared_ptr<time_domain>& child) {
    return child->name() == name;
  });
  if (it != children_.end()) {
    return *it;
  }

  // Store a weak parent link so a child can outlive a detached parent safely.
  children_.push_back(std::make_shared<time_domain>(name));
  children_.back()->parent_ = weak_from_this();
  return children_.back();
}

std::shared_ptr<time_domain> time_domain::ensure_child(std::string_view name) {
  if (name.empty()) {
    return nullptr;
  }
  return ensure(name);
}

void time_domain::erase(std::string_view name) noexcept {
  const auto it = std::find_if(children_.begin(), children_.end(), [name](const std::shared_ptr<time_domain>& child) {
    return child->name() == name;
  });
  if (it == children_.end()) {
    return;
  }

  // Detach before erasing so a caller-held shared_ptr becomes parentless.
  (*it)->parent_.reset();
  children_.erase(it);
}

void time_domain::clear() noexcept {
  // Detach every child; external owners keep valid standalone domains.
  for (const std::shared_ptr<time_domain>& child : children_) {
    child->parent_.reset();
  }
  children_.clear();
}

std::shared_ptr<time_domain> time_domain::find_child(std::string_view name) const noexcept {
  for (const std::shared_ptr<time_domain>& child : children_) {
    if (child->name() == name) {
      return child;
    }
  }
  return nullptr;
}

} // namespace cyberverse::runtime::frame
