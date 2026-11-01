#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_test_macros.hpp>

#include <memory>

#include "cyberverse/runtime/fence.hpp"

using cyberverse::runtime::fence_status;
using cyberverse::runtime::fence_timeline;
using cyberverse::runtime::fence_token;
using cyberverse::runtime::detail::fence_token_access;

TEST_CASE("fence_token starts unsubmitted and completes through a timeline", "[runtime][fence]") {
  fence_token token;
  CHECK(token.has_state());
  CHECK(token.status() == fence_status::unsubmitted);
  CHECK_FALSE(token.is_complete());
  CHECK(token.value() == 0);

  auto timeline = std::make_shared<fence_timeline>();
  fence_token_access::bind(token, timeline, 3);
  CHECK(token.status() == fence_status::pending);
  CHECK_FALSE(token.is_complete());

  timeline->completed.store(2);
  CHECK(token.status() == fence_status::pending);

  timeline->completed.store(3);
  CHECK(token.status() == fence_status::complete);
  CHECK(token.is_complete());
}

TEST_CASE("fence_token copies share completion state", "[runtime][fence]") {
  fence_token token;
  fence_token copy = token;
  auto timeline = std::make_shared<fence_timeline>();

  fence_token_access::bind(token, timeline, 7);
  CHECK(copy.status() == fence_status::pending);

  timeline->completed.store(7);
  CHECK(copy.is_complete());
}

TEST_CASE("fence_token supports none, cancelled, and failed states", "[runtime][fence]") {
  fence_token none;
  fence_token_access::mark_none(none);
  CHECK(none.status() == fence_status::none);
  CHECK(none.is_complete());

  fence_token cancelled;
  fence_token_access::cancel(cancelled);
  CHECK(cancelled.status() == fence_status::cancelled);
  CHECK_FALSE(cancelled.is_complete());

  fence_token failed;
  fence_token_access::fail(failed);
  CHECK(failed.status() == fence_status::failed);
  CHECK_FALSE(failed.is_complete());
}

TEST_CASE("fence_token cancellation only applies to unsubmitted state", "[runtime][fence]") {
  fence_token token;
  fence_token_access::cancel_if_unsubmitted(token);
  CHECK(token.status() == fence_status::cancelled);

  fence_token submitted;
  auto timeline = std::make_shared<fence_timeline>();
  fence_token_access::bind(submitted, timeline, 1);
  fence_token_access::cancel_if_unsubmitted(submitted);
  CHECK(submitted.status() == fence_status::pending);

  timeline->completed.store(1);
  CHECK(submitted.is_complete());
}

TEST_CASE("fence_token reports terminal and releasable states", "[runtime][fence]") {
  fence_token token;
  CHECK_FALSE(token.is_terminal());
  CHECK_FALSE(token.is_releasable());

  auto timeline = std::make_shared<fence_timeline>();
  fence_token_access::bind(token, timeline, 5);
  CHECK_FALSE(token.is_terminal());
  CHECK_FALSE(token.is_releasable());

  timeline->completed.store(5);
  CHECK(token.is_terminal());
  CHECK(token.is_releasable());

  fence_token cancelled;
  fence_token_access::cancel(cancelled);
  CHECK(cancelled.is_terminal());
  CHECK(cancelled.is_releasable());

  fence_token failed;
  fence_token_access::fail(failed);
  CHECK(failed.is_terminal());
  CHECK_FALSE(failed.is_releasable());
}
