/**
 * @file time_domain_tree.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Hierarchical logical time tree
 * @version 0.1
 * @date 2026-10-23
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "cyberverse/runtime/frame/time_domain.hpp"

namespace cyberverse {
namespace runtime {
namespace frame {

/**
 * @brief Read-only state of one time domain at snapshot time.
 */
struct time_domain_snapshot {
  /** Slash-separated path; empty for the root. */
  std::string path;

  /** Node debug name. */
  std::string name;

  /** Whether this node alone is paused. */
  bool local_paused = false;

  /** Whether this node or any ancestor is paused. */
  bool paused = false;

  /** Local time scale before inheriting ancestor scales. */
  double local_time_scale = 1.0;

  /** Product of this node's and all ancestors' time scales. */
  double effective_time_scale = 1.0;

  /** Effective delta captured by the last update. */
  double delta = 0.0;

  /** Accumulated effective time captured at snapshot time. */
  double total_time = 0.0;
};

/**
 * @brief Root-owned tree of hierarchical logical time domains.
 *
 * Paths are slash-separated names relative to the root (`"game"`,
 * `"game/ui"`, `"/game/ui"`). Empty path segments are ignored, so `""` and
 * `"/"` refer to the root. The root always exists and cannot be erased.
 *
 * The tree is the bridge between physical time and frame stages: call
 * @ref update once per frame with the real delta, then read each stage time domain's
 * @ref time_domain::delta. A game time domain may be paused or slowed while a UI
 * time domain keeps running at its own rate.
 *
 * This class is not thread-safe. Mutate and update it on the loop thread.
 */
class time_domain_tree {
public:
  /** @brief Construct a tree with a root node named `"root"`. */
  time_domain_tree();

  /** @brief Destroy the tree; externally owned nodes remain detached. */
  ~time_domain_tree() = default;

  /** @brief The tree owns node identity and is not copyable or movable. */
  time_domain_tree(const time_domain_tree&) = delete;
  time_domain_tree& operator=(const time_domain_tree&) = delete;
  time_domain_tree(time_domain_tree&&) = delete;
  time_domain_tree& operator=(time_domain_tree&&) = delete;

  /** @brief Return the root time domain. Never null. */
  std::shared_ptr<time_domain> root() const noexcept;

  /**
   * @brief Return whether a slash-separated path is valid.
   *
   * Empty segments are ignored. `.` and `..` segments and embedded NUL bytes
   * are rejected.
   */
  static bool is_valid_path(std::string_view path) noexcept;

  /** @brief Pause or resume the root time domain, and therefore every time domain. */
  void set_paused(bool paused) noexcept;

  /** @brief Return whether the root time domain is paused. */
  bool is_paused() const noexcept;

  /**
   * @brief Look up a path without creating nodes.
   *
   * @return The node, or `nullptr` when any segment is missing. `""` returns
   * the root.
   */
  std::shared_ptr<time_domain> lookup(std::string_view path) const noexcept;

  /**
   * @brief Get or create every node along a path.
   *
   * @return The leaf node. `""` returns the root. Returns `nullptr` when the
   * path is invalid.
   */
  std::shared_ptr<time_domain> ensure(std::string_view path);

  /** @brief Return whether a path exists. */
  bool contains(std::string_view path) const noexcept;

  /**
   * @brief Erase the leaf node at a path.
   *
   * The root cannot be erased; empty or missing paths are ignored. The erased
   * node is detached from its parent, so an external shared pointer keeps
   * working as a parentless time domain.
   */
  void erase(std::string_view path) noexcept;

  /** @brief Remove every node below the root. The root is kept. */
  void clear() noexcept;

  /**
   * @brief Update every time domain in the tree with one real frame delta.
   *
   * The root and each descendant compute their effective delta and total time.
   * Negative and non-finite deltas are treated as zero.
   */
  void update(double delta) noexcept;

  /**
   * @brief Move an existing node under a different parent.
   *
   * @return `std::errc::invalid_argument` for an invalid path, missing nodes,
   * an attempt to move the root, or a move into the node's own subtree;
   * `std::errc::file_exists` when the new parent already has a child with the
   * same name.
   */
  std::expected<void, std::error_code> reparent(std::string_view path, std::string_view new_parent_path);

  /**
   * @brief Deep-copy a node subtree to a new path.
   *
   * Missing target parents are created. Local pause, local time scale, and all
   * descendants are copied; deltas and total times start at zero.
   *
   * @return The cloned node, `std::errc::invalid_argument` for invalid or
   * missing source paths, or `std::errc::file_exists` when the target exists.
   */
  std::expected<std::shared_ptr<time_domain>, std::error_code> clone(std::string_view source_path,
                                                                     std::string_view target_path);

  /** @brief Read the whole tree in deterministic depth-first order. */
  std::vector<time_domain_snapshot> snapshot() const;

  /** @brief Human-readable dump of the tree, one node per line. */
  std::string to_text() const;

  /** @brief JSON dump of the tree snapshot. */
  std::string to_json() const;

private:
  /**
   * @brief Recursively clone a node and all of its descendants.
   *
   * The clone copies local pause state, local time scale, and child topology;
   * accumulated deltas and total times start at zero.
   */
  static std::shared_ptr<time_domain> clone_subtree(const std::shared_ptr<time_domain>& source);

  /**
   * @brief Append one subtree in deterministic depth-first order.
   *
   * @param node Subtree root to visit.
   * @param path Slash-separated path of @p node relative to the tree root.
   * @param out Destination snapshot vector.
   */
  static void snapshot_subtree(const std::shared_ptr<time_domain>& node,
                               std::string_view path,
                               std::vector<time_domain_snapshot>& out);

  /** @brief Root-owned root time domain. */
  std::shared_ptr<time_domain> root_;
};

} // namespace frame
} // namespace runtime
} // namespace cyberverse
