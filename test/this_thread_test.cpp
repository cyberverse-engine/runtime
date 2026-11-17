#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_test_macros.hpp>

#include <thread>

#include "cyberverse/runtime/this_thread.hpp"

using cyberverse::runtime::is_this_render_thread;
using cyberverse::runtime::set_this_as_render_thread;

TEST_CASE("this_thread tracks the render role per thread", "[runtime][thread]") {
  bool initial = true;
  bool after_set = false;

  std::thread worker([&] {
    initial = is_this_render_thread();
    set_this_as_render_thread();
    after_set = is_this_render_thread();
  });
  worker.join();

  CHECK_FALSE(initial);
  CHECK(after_set);
}
