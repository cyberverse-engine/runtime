/**
 * @file time_domain.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Node in a hierarchical logical time tree
 * @version 0.2
 * @date 2026-12-15
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <deque>
#include <memory>

namespace cyberverse {
namespace runtime {
namespace frame {

namespace detail {
struct time_domain_access;
}

class time_domain_tree;

/**
 * @brief One logical time domain in a parent/child tree.
 *
 * A node owns a local pause flag and a local time scale. The effective state is
 * the combination of the node and all of its ancestors:
 * - a node is paused when it or any ancestor is paused;
 * - the effective time scale is the product of all local time scales.
 *
 * Advance operations store the effective delta (@ref delta) and accumulate it
 * into @ref total_time. Paused nodes report a zero delta and do not advance
 * their total time. A node can be advanced by itself (@ref advance) or with
 * its live descendants (@ref advance_subtree).
 *
 * Nodes have no names or paths. The root is owned by logic_runtime (or by the
 * legacy @ref time_domain_tree root owner), and children are created only
 * through @ref make_time_domain. A child holds a strong reference to its
 * parent, keeping the ancestor chain alive while the child exists. A parent
 * keeps only weak references to its children for traversal; it does not own
 * them and does not include their state in its own delta or total time.
 *
 * This class is not thread-safe. Create and update nodes on the logic thread.
 */
class time_domain : public std::enable_shared_from_this<time_domain> {
public:
  /** @brief Destroy this node; live children hold a strong parent reference. */
  ~time_domain() = default;

  /** @brief Time domains are identity-bearing tree nodes and are not copyable. */
  time_domain(const time_domain&) = delete;
  time_domain& operator=(const time_domain&) = delete;
  time_domain(time_domain&&) = delete;
  time_domain& operator=(time_domain&&) = delete;

  /** @brief Return whether this node has no parent time domain. */
  [[nodiscard]] bool is_root() const noexcept;

  /**
   * @brief Pause or resume this node locally.
   *
   * The pause is inherited by all descendants. A paused node can still be
   * advanced, but its delta is zero.
   *
   * This state may be changed from a logic callback. The runtime computes a
   * frame's deltas before invoking callbacks, so the new pause state takes
   * effect on the next frame rather than changing the already-recorded delta.
   */
  void set_paused(bool paused) noexcept;

  /**
   * @brief Set the local time scale.
   *
   * The value is clamped to `[0, 100]`; NaN falls back to 1. A scale of zero
   * freezes this node without marking it paused. The effective scale is the
   * product of all local scales on the ancestor chain.
   *
   * Like set_paused(), this may be called from a logic callback and affects
   * the next advance; the current frame's delta has already been recorded.
   */
  void set_time_scale(double scale) noexcept;

  /** @brief Return whether this node is paused locally (ignoring ancestors). */
  [[nodiscard]] bool is_paused_locally() const noexcept;

  /** @brief Return this node's local time scale. */
  [[nodiscard]] double local_time_scale() const noexcept;

  /** @brief Return whether this node or any ancestor is paused. */
  [[nodiscard]] bool is_paused() const noexcept;

  /** @brief Return the product of this node's and all ancestors' time scales. */
  [[nodiscard]] double effective_time_scale() const noexcept;

  /** @brief Effective delta of the last advance, in seconds. */
  [[nodiscard]] double delta() const noexcept;

  /** @brief Accumulated effective time since creation, in seconds. */
  [[nodiscard]] double total_time() const noexcept;

  /**
   * @brief Apply one real frame delta to this node only.
   *
   * Negative and non-finite deltas are treated as zero. The node computes its
   * effective delta from its own pause/scale state and its parent chain. This
   * does not traverse children; use advance_subtree() when a subtree root is
   * being driven. This is a scheduler-facing operation: only the owning
   * runtime or standalone time_domain_tree should call it, never a logic
   * callback.
   */
  void advance(double frame_delta) noexcept;

  /**
   * @brief Apply one real frame delta to this node and its live descendants.
   *
   * Expired weak child entries are discarded. The children are visited in
   * insertion order and each receives the original sanitized frame delta, not
   * this node's effective delta. This is the operation used for a
   * module-owned time domain subtree. Only the scheduling owner may drive it;
   * logic callbacks must not call it.
   */
  void advance_subtree(double frame_delta) noexcept;

  /**
   * @brief Compatibility name for @ref advance_subtree.
   *
   * Standalone time_domain_tree owners can still call update() on their root.
   * logic_runtime advances its root with advance() and each module-owned
   * domain with advance_subtree(), so it must not also call update() on root.
   */
  void update(double frame_delta) noexcept;

private:
  friend struct detail::time_domain_access;
  friend class time_domain_tree;

  /** @brief Nodes can only be created as a root owner's root or via the factory. */
  time_domain() = default;

  /**
   * @brief Weak direct children ordered for deterministic subtree traversal.
   *
   * The parent does not keep children alive. Expired entries are discarded by
   * advance_subtree().
   */
  std::deque<std::weak_ptr<time_domain>> children_;

  /** @brief Strong parent link; empty for a root node. */
  std::shared_ptr<time_domain> parent_;

  /** @brief Pause state local to this node; inherited by descendants. */
  bool local_paused_ = false;

  /** @brief Time scale local to this node, clamped to `[0, 100]`. */
  double local_time_scale_ = 1.0;

  /** @brief Effective delta recorded by the last advance. */
  double frame_delta_ = 0.0;

  /** @brief Accumulated effective time since creation. */
  double total_time_ = 0.0;
};

/**
 * @brief Create a child time domain under @p parent.
 *
 * The parent records a weak reference to the child for subtree traversal but
 * does not own it. The child holds a strong reference to the parent. The new
 * node inherits the parent's pause and time scale through normal ancestor
 * traversal and starts at zero delta/total_time. The factory may be called
 * from a logic callback; a child created after the frame's time-domain pass
 * starts at zero and is first advanced by the next subtree-advance call.
 *
 * This function is not thread-safe and must be called from the loop thread.
 * The returned shared_ptr is the child's owner. If it is discarded, the child
 * is destroyed and the parent's weak entry expires. A live child keeps its
 * ancestors alive.
 *
 * @param parent Node that becomes the new child's parent.
 * @return Shared ownership of the newly created child.
 */
[[nodiscard]] std::shared_ptr<time_domain> make_time_domain(time_domain& parent);

} // namespace frame
} // namespace runtime
} // namespace cyberverse
