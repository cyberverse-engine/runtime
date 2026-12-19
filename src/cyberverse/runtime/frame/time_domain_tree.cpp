/**
 * @file time_domain_tree.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Legacy root owner for the time-domain tree
 * @version 0.2
 * @date 2026-12-15
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/frame/time_domain_tree.hpp"

#include "cyberverse/runtime/frame/detail/time_domain_access.hpp"

namespace cyberverse::runtime::frame {

time_domain_tree::time_domain_tree() : root_(detail::time_domain_access::make_root()) {}

std::shared_ptr<time_domain> time_domain_tree::root() const noexcept { return root_; }

void time_domain_tree::update(double delta) noexcept { root_->update(delta); }

} // namespace cyberverse::runtime::frame
