#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_test_macros.hpp>

#include "cyberverse/runtime/diligent_fence_pool.hpp"
#include "fake_fence_pool.hpp"

using cyberverse::runtime::diligent_fence_pool;
using cyberverse::runtime::FencePool;
using test_support::fake_fence_pool;

static_assert(FencePool<diligent_fence_pool>);
static_assert(FencePool<fake_fence_pool>);

TEST_CASE("fake fence pool grows and advances its timeline", "[runtime][fence-pool]") {
  fake_fence_pool pool;

  CHECK(pool.acquire(1));
  CHECK(pool.acquire(2));
  CHECK(pool.fence_pool_expansions() == 2);

  CHECK(pool.signal(1));
  CHECK(pool.signal(2));
  pool.complete(1);
  pool.poll_completed();
  CHECK(pool.timeline()->completed.load() == 1);

  pool.complete(2);
  pool.poll_completed();
  CHECK(pool.timeline()->completed.load() == 2);

  pool.reset_fence_pool_expansions();
  CHECK(pool.fence_pool_expansions() == 0);
}

TEST_CASE("fake fence pool can reuse a released slot", "[runtime][fence-pool]") {
  fake_fence_pool pool;
  CHECK(pool.acquire(1));
  CHECK(pool.signal(1));
  pool.complete(1);
  pool.poll_completed();
  CHECK(pool.fence_pool_expansions() == 1);

  CHECK(pool.acquire(2));
  CHECK(pool.fence_pool_expansions() == 1);
}

TEST_CASE("fake fence pool cancellation releases a value", "[runtime][fence-pool]") {
  fake_fence_pool pool;
  CHECK(pool.acquire(1));
  pool.cancel(1);
  CHECK(pool.acquire(2));
  CHECK(pool.timeline()->completed.load() == 0);
}
