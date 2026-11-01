#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <thread>
#include <tuple>

#include "cyberverse/runtime/frame_clock.hpp"
#include "cyberverse/runtime/frame_context.hpp"
#include "cyberverse/runtime/pipeline_scheduler.hpp"
#include "cyberverse/runtime/submit_runner.hpp"
#include "cyberverse/runtime/this_thread.hpp"
#include "fake_fence_pool.hpp"
#include "fake_recorder.hpp"

using cyberverse::runtime::frame_context;
using cyberverse::runtime::frame_schedule;
using cyberverse::runtime::is_this_render_thread;
using cyberverse::runtime::pipeline_schedule_policy;
using cyberverse::runtime::pipeline_scheduler;
using cyberverse::runtime::record_context;
using cyberverse::runtime::set_this_as_render_thread;
using cyberverse::runtime::steady_frame_clock;
using cyberverse::runtime::submit_runner;
using test_support::fake_deferred_context;
using test_support::fake_fence_pool;
using test_support::fake_frame_backend;
using test_support::fake_immediate_context;
using test_support::fake_presenter;
using test_support::fake_recorder;
using test_support::fake_swap_chain;

namespace {

struct thread_bundle {
  using recorder_type = fake_recorder;
  using frame_backend_type = fake_frame_backend;
  using logic_pipeline_types = std::tuple<>;
  using record_pipeline_types = std::tuple<>;
  using submit_runner_type = submit_runner<fake_recorder, fake_presenter, fake_frame_backend, fake_fence_pool>;

  cyberverse::runtime::clock_tree clock_tree_instance;
  frame_schedule schedule_instance;
  steady_frame_clock pacing_instance;
  fake_deferred_context deferred;
  fake_immediate_context immediate;
  fake_swap_chain swap;
  submit_runner_type submit{ immediate, swap, std::make_unique<fake_fence_pool>() };
  bool prelude_saw_render_thread = false;

  logic_pipeline_types& logic_pipelines() noexcept { return logic; }
  record_pipeline_types& record_pipelines() noexcept { return record; }
  fake_deferred_context& deferred_context() noexcept { return deferred; }
  fake_frame_backend::immediate_context_id_type immediate_context_id() const noexcept { return 0; }
  submit_runner_type& submit_runner() noexcept { return submit; }
  frame_context make_frame_context(uint64_t frame_index, double frame_delta, cyberverse::runtime::frame_budget budget) {
    return frame_context{ nullptr, nullptr, {}, frame_index, frame_delta, budget };
  }
  cyberverse::runtime::clock_tree& clocks() noexcept { return clock_tree_instance; }
  frame_schedule& schedule() noexcept { return schedule_instance; }
  cyberverse::runtime::frame_clock& pacing_clock() noexcept { return pacing_instance; }
  void on_frame_prelude(double, const cyberverse::runtime::frame_budget&) {
    prelude_saw_render_thread = is_this_render_thread();
  }
  void poll() noexcept {}
  bool should_quit() const noexcept { return false; }
  double consume_frame_delta() noexcept { return 1.0 / 60.0; }

  logic_pipeline_types logic;
  record_pipeline_types record;
};

} // namespace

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

TEST_CASE("pipeline_scheduler marks the stepping thread as a render thread", "[runtime][thread]") {
  bool before_step = true;
  bool after_step = false;
  bool prelude_saw_render_thread = false;
  bool step_ok = false;

  std::thread worker([&] {
    pipeline_scheduler<pipeline_schedule_policy::serial, thread_bundle> scheduler;
    before_step = is_this_render_thread();
    auto result = scheduler.step_frame(1.0 / 60.0);
    after_step = is_this_render_thread();
    prelude_saw_render_thread = scheduler.bundle().prelude_saw_render_thread;
    step_ok = result.has_value();
  });
  worker.join();

  CHECK_FALSE(before_step);
  CHECK(after_step);
  CHECK(prelude_saw_render_thread);
  CHECK(step_ok);
}
