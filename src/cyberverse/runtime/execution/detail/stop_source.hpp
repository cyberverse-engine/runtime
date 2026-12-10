/**
 * @file detail/stop_source.hpp
 * @author simon2077s (simon2077s@gmail.com)
 * @brief Shared-ownership stop source and stop-token environment adaptor
 * @version 0.2
 * @date 2026-12-06
 *
 * @copyright Copyright (c) 2026
 *
 */
#pragma once

#include <concepts>
#include <memory>
#include <type_traits>
#include <utility>

#include <stdexec/execution.hpp>

namespace cyberverse {
namespace runtime {
namespace execution {

/**
 * @brief Copyable aggregate that owns one inplace stop source by shared_ptr.
 *
 * stdexec's inplace_stop_source is neither copyable nor movable and must
 * outlive every token obtained from it. This wrapper keeps the source in a
 * shared_ptr so that a handle, the shared task state, and any copied observers
 * can all refer to the same cancellation state without owning the asynchronous
 * operation.
 *
 * Copies share one source. A default-constructed object owns a fresh source.
 * A moved-from object is the empty state: stop_possible() is false,
 * request_stop() returns false, and get_token() returns a default token whose
 * stop_possible() is false.
 *
 * The inplace source itself is thread-safe. Copies of distinct wrapper objects
 * may request stop and query the token concurrently; concurrent access to the
 * same wrapper object still follows the normal C++ object rules.
 */
class aggregate_stop_source {
public:
  /** @brief Create a wrapper that owns a new inplace stop source. */
  aggregate_stop_source() : source_(std::make_shared<stdexec::inplace_stop_source>()) {}

  /** @brief Share the source owned by @p other. */
  aggregate_stop_source(const aggregate_stop_source&) noexcept = default;
  aggregate_stop_source& operator=(const aggregate_stop_source&) noexcept = default;

  /** @brief Transfer the source owned by @p other, leaving @p other empty. */
  aggregate_stop_source(aggregate_stop_source&&) noexcept = default;
  aggregate_stop_source& operator=(aggregate_stop_source&&) noexcept = default;

  ~aggregate_stop_source() = default;

  /**
   * @brief Request stop on the shared source.
   *
   * @return true if this call changed the source to the stop-requested state;
   * false if stop was already requested or this object is empty.
   */
  bool request_stop() noexcept { return source_ && source_->request_stop(); }

  /** @brief Whether stop has been requested on the shared source. */
  [[nodiscard]] bool stop_requested() const noexcept { return source_ && source_->stop_requested(); }

  /** @brief Whether this object still owns a shared source. */
  [[nodiscard]] bool stop_possible() const noexcept { return source_ != nullptr; }

  /**
   * @brief Token for the shared source.
   *
   * The token remains valid only while at least one aggregate_stop_source copy
   * owning that source is alive. Callers that keep a token, such as an stdexec
   * environment, must also keep the owning handle_state alive.
   *
   * @return Token for the shared source, or a default token for an empty
   * wrapper.
   */
  [[nodiscard]] stdexec::inplace_stop_token get_token() const noexcept {
    return source_ ? source_->get_token() : stdexec::inplace_stop_token{};
  }

private:
  /** @brief Shared ownership of the real inplace stop source. */
  std::shared_ptr<stdexec::inplace_stop_source> source_;
};

/**
 * @brief Environment adaptor that replaces the stop token and forwards every
 * other query to an inner environment.
 *
 * Start/spawn algorithms take an environment separately from the sender. This
 * adaptor lets a task observe a handle's cancellation token while retaining
 * the caller's start scheduler, allocator, and all other environment queries.
 *
 * The wrapped environment is stored by value. The token must outlive the
 * environment; in handle usage that means the owning handle_state must be kept
 * alive, which the tracked sender does for the operation.
 *
 * @tparam Env Inner environment type.
 * @tparam Token Stop token type returned for get_stop_token queries. The
 *               default is stdexec::inplace_stop_token; callers that need to
 *               combine several sources can supply their own stoppable token.
 */
template <typename Env, typename Token = stdexec::inplace_stop_token>
struct stop_env {
  /** @brief Environment whose non-stop queries are forwarded. */
  Env env;

  /** @brief Token returned for get_stop_token queries. */
  Token token;

  /**
   * @brief Forward a query other than get_stop_token to the inner environment.
   */
  template <typename Query>
    requires(!std::same_as<std::remove_cvref_t<Query>, stdexec::get_stop_token_t>)
  auto query(Query query) const noexcept -> decltype(query(env)) {
    return query(env);
  }

  /** @brief Return the injected stop token. */
  [[nodiscard]] auto query(stdexec::get_stop_token_t) const noexcept { return token; }
};

/**
 * @brief Build a stop_env from an environment and a stop token.
 *
 * @tparam Env Environment type; references and cv qualifiers are decayed.
 * @tparam Token Stop token type; references and cv qualifiers are decayed.
 * @param env Environment to wrap.
 * @param token Token returned for get_stop_token queries.
 * @return Environment adaptor owning decayed copies of @p env and @p token.
 */
template <typename Env, typename Token>
[[nodiscard]] auto make_stop_env(Env&& env, Token token) -> stop_env<std::decay_t<Env>, std::decay_t<Token>> {
  return stop_env<std::decay_t<Env>, std::decay_t<Token>>{ std::forward<Env>(env), std::move(token) };
}

} // namespace execution
} // namespace runtime
} // namespace cyberverse
