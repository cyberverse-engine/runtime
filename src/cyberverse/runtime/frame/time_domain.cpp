/**
 * @file time_domain.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Time domain implementation
 * @version 0.2
 * @date 2026-12-15
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/frame/time_domain.hpp"

#include <algorithm>
#include <cmath>

#include "cyberverse/runtime/frame/detail/time_domain_access.hpp"
#include "cyberverse/runtime/frame/detail/timing.hpp"

namespace cyberverse::runtime::frame {

bool time_domain::is_root() const noexcept { return !parent_; }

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
  // Pause is inherited: a node is paused if it or any ancestor is paused.
  if (local_paused_) {
    return true;
  }
  return parent_ ? parent_->is_paused() : false;
}

double time_domain::effective_time_scale() const noexcept {
  // The strong parent link keeps the ancestor chain alive while this node
  // exists, so inherited pause/scale is always well defined.
  const double parent_scale = parent_ ? parent_->effective_time_scale() : 1.0;
  return local_time_scale_ * parent_scale;
}

double time_domain::delta() const noexcept { return frame_delta_; }

double time_domain::total_time() const noexcept { return total_time_; }

void time_domain::advance(double frame_delta) noexcept {
  const double delta = detail::sanitize_delta(frame_delta);
  frame_delta_ = is_paused() ? 0.0 : delta * effective_time_scale();
  total_time_ += frame_delta_;
}

void time_domain::advance_subtree(double frame_delta) noexcept {
  // Children receive the already-sanitized real delta so each branch can apply
  // its own accumulated pause/scale state. Weak entries whose owner has gone
  // away are pruned during the same pass.
  const double delta = detail::sanitize_delta(frame_delta);
  advance(delta);

  for (auto it = children_.begin(); it != children_.end();) {
    if (const std::shared_ptr<time_domain> child = it->lock()) {
      child->advance_subtree(delta);
      ++it;
    } else {
      it = children_.erase(it);
    }
  }
}

void time_domain::update(double frame_delta) noexcept { advance_subtree(frame_delta); }

namespace detail {

std::shared_ptr<time_domain> time_domain_access::make_root() { return std::shared_ptr<time_domain>(new time_domain()); }

std::shared_ptr<time_domain> time_domain_access::make_child(time_domain& parent) {
  // The child keeps the ancestor chain alive; the parent only keeps a weak
  // reference so it can traverse live descendants.
  const std::shared_ptr<time_domain> owner = parent.shared_from_this();
  auto child = std::shared_ptr<time_domain>(new time_domain());
  child->parent_ = owner;
  parent.children_.push_back(child);
  return child;
}

void time_domain_access::prune_expired_children(time_domain& parent) noexcept {
  auto& children = parent.children_;
  children.erase(std::remove_if(children.begin(),
                                children.end(),
                                [](const std::weak_ptr<time_domain>& child) {
                                  return child.expired();
                                }),
                 children.end());
}

} // namespace detail

std::shared_ptr<time_domain> make_time_domain(time_domain& parent) {
  return detail::time_domain_access::make_child(parent);
}

} // namespace cyberverse::runtime::frame
