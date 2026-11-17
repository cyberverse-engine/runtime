/**
 * @file time_domain_tree.cpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Time domain tree implementation
 * @version 0.1
 * @date 2026-10-23
 *
 * @copyright Copyright (c) 2026
 *
 */
#include "cyberverse/runtime/frame/time_domain_tree.hpp"

#include <algorithm>
#include <iomanip>
#include <sstream>
#include <string>
#include <vector>

namespace cyberverse::runtime::frame {
namespace {

// Split a path into non-empty segments. Callers validate the path separately;
// repeated and trailing separators are intentionally ignored here.
std::vector<std::string_view> split_path(std::string_view path) {
  std::vector<std::string_view> parts;
  std::size_t begin = 0;

  while (begin <= path.size()) {
    const std::size_t end = path.find('/', begin);
    const std::size_t length = (end == std::string_view::npos ? path.size() : end) - begin;
    if (length > 0) {
      parts.push_back(path.substr(begin, length));
    }
    if (end == std::string_view::npos) {
      break;
    }
    begin = end + 1;
  }

  return parts;
}

// Append one segment without creating a leading or doubled separator.
std::string child_path(std::string_view parent, std::string_view name) {
  if (parent.empty()) {
    return std::string(name);
  }
  std::string result(parent);
  result.push_back('/');
  result.append(name);
  return result;
}

// Split a path into its leaf and parent portions for erase(). Trailing slashes
// are ignored and the root path yields false.
bool last_segment(std::string_view path, std::string_view& leaf, std::string_view& parent) {
  std::size_t end = path.size();
  while (end > 0 && path[end - 1] == '/') {
    --end;
  }
  if (end == 0) {
    return false;
  }

  const std::size_t slash = path.rfind('/', end - 1);
  const std::size_t start = slash == std::string_view::npos ? 0 : slash + 1;
  leaf = path.substr(start, end - start);
  parent = path.substr(0, start);
  return true;
}

// Escape only the characters needed for a JSON string; control bytes become
// \u00xx sequences so snapshots remain valid JSON.
std::string json_escape(std::string_view text) {
  std::string result;
  result.reserve(text.size());
  for (const char character : text) {
    switch (character) {
    case '"':
      result += "\\\"";
      break;
    case '\\':
      result += "\\\\";
      break;
    case '\n':
      result += "\\n";
      break;
    case '\r':
      result += "\\r";
      break;
    case '\t':
      result += "\\t";
      break;
    default:
      if (static_cast<unsigned char>(character) < 0x20u) {
        constexpr char hex[] = "0123456789abcdef";
        result += "\\u00";
        result.push_back(hex[(static_cast<unsigned char>(character) >> 4) & 0x0fu]);
        result.push_back(hex[static_cast<unsigned char>(character) & 0x0fu]);
      } else {
        result.push_back(character);
      }
      break;
    }
  }
  return result;
}

} // namespace

time_domain_tree::time_domain_tree() : root_(std::make_shared<time_domain>("root")) {}

std::shared_ptr<time_domain> time_domain_tree::root() const noexcept { return root_; }

bool time_domain_tree::is_valid_path(std::string_view path) noexcept {
  // Embedded NULs are rejected because the public API also accepts C strings.
  if (path.find('\0') != std::string_view::npos) {
    return false;
  }

  std::size_t begin = 0;
  while (begin <= path.size()) {
    const std::size_t end = path.find('/', begin);
    const std::size_t length = (end == std::string_view::npos ? path.size() : end) - begin;
    if (length > 0) {
      const std::string_view part = path.substr(begin, length);
      if (part == "." || part == "..") {
        return false;
      }
    }
    if (end == std::string_view::npos) {
      break;
    }
    begin = end + 1;
  }
  return true;
}

void time_domain_tree::set_paused(bool paused) noexcept { root_->set_paused(paused); }

bool time_domain_tree::is_paused() const noexcept { return root_->is_paused(); }

std::shared_ptr<time_domain> time_domain_tree::lookup(std::string_view path) const noexcept {
  // Lookup is read-only and returns null on the first missing segment.
  if (!is_valid_path(path)) {
    return nullptr;
  }

  std::shared_ptr<time_domain> current = root_;
  std::size_t begin = 0;
  while (begin <= path.size()) {
    const std::size_t end = path.find('/', begin);
    const std::size_t length = (end == std::string_view::npos ? path.size() : end) - begin;
    if (length > 0) {
      current = current->find_child(path.substr(begin, length));
      if (!current) {
        return nullptr;
      }
    }
    if (end == std::string_view::npos) {
      break;
    }
    begin = end + 1;
  }
  return current;
}

std::shared_ptr<time_domain> time_domain_tree::ensure(std::string_view path) {
  // Create each missing segment in order; invalid paths do not mutate the tree.
  if (!is_valid_path(path)) {
    return nullptr;
  }

  std::shared_ptr<time_domain> current = root_;
  for (const std::string_view part : split_path(path)) {
    current = current->ensure_child(part);
  }
  return current;
}

bool time_domain_tree::contains(std::string_view path) const noexcept { return lookup(path) != nullptr; }

void time_domain_tree::erase(std::string_view path) noexcept {
  // The root cannot be erased; an empty or missing leaf is a no-op.
  if (!is_valid_path(path)) {
    return;
  }

  std::string_view leaf;
  std::string_view parent_path;
  if (!last_segment(path, leaf, parent_path)) {
    return;
  }

  std::shared_ptr<time_domain> parent = lookup(parent_path);
  if (parent) {
    parent->erase(leaf);
  }
}

void time_domain_tree::clear() noexcept { root_->clear(); }

void time_domain_tree::update(double delta) noexcept { root_->update(delta); }

std::expected<void, std::error_code> time_domain_tree::reparent(std::string_view path,
                                                                std::string_view new_parent_path) {
  // Reparenting is intentionally conservative: reject invalid paths, missing
  // nodes, cycles, and name collisions before mutating either parent.
  if (!is_valid_path(path) || !is_valid_path(new_parent_path)) {
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));
  }

  const std::vector<std::string_view> parts = split_path(path);
  if (parts.empty()) {
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));
  }

  std::shared_ptr<time_domain> old_parent = root_;
  for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
    old_parent = old_parent->find_child(parts[i]);
    if (!old_parent) {
      return std::unexpected(std::make_error_code(std::errc::invalid_argument));
    }
  }

  const std::shared_ptr<time_domain> source = old_parent->find_child(parts.back());
  const std::shared_ptr<time_domain> new_parent = lookup(new_parent_path);
  if (!source || !new_parent) {
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));
  }

  for (std::shared_ptr<time_domain> ancestor = new_parent; ancestor; ancestor = ancestor->parent_.lock()) {
    if (ancestor == source) {
      return std::unexpected(std::make_error_code(std::errc::invalid_argument));
    }
  }

  if (old_parent == new_parent) {
    return {};
  }
  if (new_parent->contains(source->name())) {
    return std::unexpected(std::make_error_code(std::errc::file_exists));
  }

  const auto it = std::find(old_parent->children_.begin(), old_parent->children_.end(), source);
  if (it != old_parent->children_.end()) {
    old_parent->children_.erase(it);
  }
  source->parent_.reset();

  new_parent->children_.push_back(source);
  source->parent_ = new_parent->weak_from_this();
  return {};
}

std::expected<std::shared_ptr<time_domain>, std::error_code> time_domain_tree::clone(std::string_view source_path,
                                                                                     std::string_view target_path) {
  // Deep-clone local pause/scale and topology, but reset accumulated time so
  // the copy starts its own timeline. Reject cloning into the source subtree.
  if (!is_valid_path(source_path) || !is_valid_path(target_path)) {
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));
  }

  const std::shared_ptr<time_domain> source = lookup(source_path);
  if (!source) {
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));
  }

  const std::vector<std::string_view> source_parts = split_path(source_path);
  const std::vector<std::string_view> target_parts = split_path(target_path);
  if (!source_parts.empty() && target_parts.size() > source_parts.size() &&
      std::equal(source_parts.begin(), source_parts.end(), target_parts.begin())) {
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));
  }
  if (target_parts.empty()) {
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));
  }

  std::string parent_path;
  for (std::size_t i = 0; i + 1 < target_parts.size(); ++i) {
    parent_path = child_path(parent_path, target_parts[i]);
  }

  const std::shared_ptr<time_domain> target_parent = ensure(parent_path);
  if (!target_parent) {
    return std::unexpected(std::make_error_code(std::errc::invalid_argument));
  }
  for (std::shared_ptr<time_domain> ancestor = target_parent; ancestor; ancestor = ancestor->parent_.lock()) {
    if (ancestor == source) {
      return std::unexpected(std::make_error_code(std::errc::invalid_argument));
    }
  }
  const std::string_view target_name = target_parts.back();
  if (target_parent->contains(target_name)) {
    return std::unexpected(std::make_error_code(std::errc::file_exists));
  }

  std::shared_ptr<time_domain> copy = clone_subtree(source);
  copy->name_ = std::string(target_name);
  copy->parent_ = target_parent->weak_from_this();
  target_parent->children_.push_back(copy);
  return copy;
}

std::vector<time_domain_snapshot> time_domain_tree::snapshot() const {
  std::vector<time_domain_snapshot> result;
  snapshot_subtree(root_, std::string_view{}, result);
  return result;
}

std::string time_domain_tree::to_text() const {
  std::ostringstream output;
  output << std::setprecision(9);
  for (const time_domain_snapshot& node : snapshot()) {
    output << "path=" << (node.path.empty() ? "/" : node.path) << " name=" << node.name
           << " local_paused=" << (node.local_paused ? 1 : 0) << " paused=" << (node.paused ? 1 : 0)
           << " local_scale=" << node.local_time_scale << " effective_scale=" << node.effective_time_scale
           << " delta=" << node.delta << " total=" << node.total_time << '\n';
  }
  return output.str();
}

std::string time_domain_tree::to_json() const {
  std::ostringstream output;
  output << std::setprecision(17) << "{\"nodes\":[";
  bool first = true;
  for (const time_domain_snapshot& node : snapshot()) {
    if (!first) {
      output << ',';
    }
    first = false;
    output << "{\"path\":\"" << json_escape(node.path) << "\",\"name\":\"" << json_escape(node.name)
           << "\",\"local_paused\":" << (node.local_paused ? "true" : "false")
           << ",\"paused\":" << (node.paused ? "true" : "false") << ",\"local_time_scale\":" << node.local_time_scale
           << ",\"effective_time_scale\":" << node.effective_time_scale << ",\"delta\":" << node.delta
           << ",\"total_time\":" << node.total_time << '}';
  }
  output << "]}";
  return output.str();
}

// Copy one node and all descendants; parent links are rebuilt to point at the
// copied parent rather than the original tree.
std::shared_ptr<time_domain> time_domain_tree::clone_subtree(const std::shared_ptr<time_domain>& source) {
  auto copy = std::make_shared<time_domain>(source->name_);
  copy->local_paused_ = source->local_paused_;
  copy->local_time_scale_ = source->local_time_scale_;

  for (const std::shared_ptr<time_domain>& child : source->children_) {
    std::shared_ptr<time_domain> child_copy = clone_subtree(child);
    child_copy->parent_ = copy->weak_from_this();
    copy->children_.push_back(child_copy);
  }
  return copy;
}

// Depth-first snapshot preserves child order and records normalized paths.
void time_domain_tree::snapshot_subtree(const std::shared_ptr<time_domain>& node,
                                        std::string_view path,
                                        std::vector<time_domain_snapshot>& out) {
  out.push_back(time_domain_snapshot{ std::string(path),
                                      std::string(node->name_),
                                      node->local_paused_,
                                      node->is_paused(),
                                      node->local_time_scale_,
                                      node->effective_time_scale(),
                                      node->frame_delta_,
                                      node->total_time_ });
  for (const std::shared_ptr<time_domain>& child : node->children_) {
    snapshot_subtree(child, child_path(path, child->name_), out);
  }
}

} // namespace cyberverse::runtime::frame
