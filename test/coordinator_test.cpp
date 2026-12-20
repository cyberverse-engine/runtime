#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <barrier>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "cyberverse/runtime/frame/coordinator.hpp"

using cyberverse::runtime::frame::coordinator;
using cyberverse::runtime::frame::execution_mode;
using cyberverse::runtime::frame::quiescence_barrier;
using cyberverse::runtime::frame::run_result;
using cyberverse::runtime::frame::runner;
using cyberverse::runtime::frame::start_result;

namespace {
void start_ready(coordinator& coordinator) { CHECK(coordinator.start() == start_result::ready); }
} // namespace

TEST_CASE("coordinator serial mode runs logic then render", "[runtime][coordinator]") {
  std::vector<std::string> order;
  int logic_calls = 0;
  int render_calls = 0;
  int logic_stop_calls = 0;
  int render_stop_calls = 0;

  runner logic{
    .run_frame =
        [&] {
          ++logic_calls;
          order.emplace_back("logic");
          return logic_calls < 3;
        },
    .request_stop =
        [&] {
          ++logic_stop_calls;
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++render_calls;
          order.emplace_back("render");
          return true;
        },
    .request_stop =
        [&] {
          ++render_stop_calls;
        },
  };

  coordinator coordinator(std::move(logic), std::move(render), execution_mode::serial);
  start_ready(coordinator);
  coordinator.run();

  CHECK(logic_calls == 3);
  CHECK(render_calls == 2);
  CHECK(order == std::vector<std::string>{ "logic", "render", "logic", "render", "logic" });
  CHECK(logic_stop_calls == 1);
  CHECK(render_stop_calls == 1);
  CHECK(coordinator.stop_requested());
  CHECK(coordinator.mode() == execution_mode::serial);
}

TEST_CASE("coordinator rejects invalid runner contracts", "[runtime][coordinator]") {
  CHECK_THROWS_AS(coordinator(runner{}), std::invalid_argument);

  runner logic{
    .run_frame =
        [] {
          return false;
        },
  };
  runner invalid_render{
    .request_stop =
        [] {
        },
  };
  CHECK_THROWS_AS(coordinator(logic, invalid_render), std::invalid_argument);

  runner invalid_initialize{
    .initialize =
        [] {
        },
  };
  CHECK_THROWS_AS(coordinator(logic, invalid_initialize), std::invalid_argument);
}

TEST_CASE("coordinator supports a headless logic-only runner", "[runtime][coordinator]") {
  int calls = 0;
  runner logic{
    .run_frame =
        [&] {
          ++calls;
          return calls < 2;
        },
  };

  coordinator coordinator(logic, runner{}, execution_mode::serial);
  start_ready(coordinator);
  coordinator.run();
  CHECK(calls == 2);
}

TEST_CASE("coordinator request_stop before start is sticky and skips initialization", "[runtime][coordinator]") {
  int calls = 0;
  int initialize_calls = 0;
  int logic_stop_calls = 0;
  int render_stop_calls = 0;

  runner logic{
    .run_frame =
        [&] {
          ++calls;
          return true;
        },
    .request_stop =
        [&] {
          ++logic_stop_calls;
        },
    .initialize =
        [&] {
          ++initialize_calls;
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++calls;
          return true;
        },
    .request_stop =
        [&] {
          ++render_stop_calls;
        },
    .initialize =
        [&] {
          ++initialize_calls;
        },
  };

  coordinator coordinator(std::move(logic), std::move(render), execution_mode::parallel);
  coordinator.request_stop();
  coordinator.request_stop();
  CHECK(coordinator.stop_requested());
  CHECK(coordinator.start() == start_result::stopped);

  CHECK(calls == 0);
  CHECK(initialize_calls == 0);
  // Runners have not been initialized yet, so cooperative-stop callbacks are
  // not invoked for a request made before startup.
  CHECK(logic_stop_calls == 0);
  CHECK(render_stop_calls == 0);
  CHECK_THROWS_AS(coordinator.run(), std::logic_error);
  CHECK_THROWS_AS(coordinator.start(), std::logic_error);
}

TEST_CASE("coordinator parallel mode runs the render runner on another thread", "[runtime][coordinator]") {
  std::barrier rendezvous{ 2 };
  std::thread::id logic_thread;
  std::thread::id render_thread;
  std::atomic<int> logic_calls = 0;
  std::atomic<int> render_calls = 0;

  runner logic{
    .run_frame =
        [&] {
          logic_thread = std::this_thread::get_id();
          rendezvous.arrive_and_wait();
          ++logic_calls;
          return false;
        },
  };
  runner render{
    .run_frame =
        [&] {
          render_thread = std::this_thread::get_id();
          rendezvous.arrive_and_wait();
          ++render_calls;
          return false;
        },
  };

  coordinator coordinator(std::move(logic), std::move(render), execution_mode::parallel);
  start_ready(coordinator);
  coordinator.run();

  CHECK(logic_calls.load() == 1);
  CHECK(render_calls.load() == 1);
  CHECK(render_thread != std::thread::id{});
  CHECK(render_thread != logic_thread);
}

TEST_CASE("coordinator propagates a parallel runner exception after joining", "[runtime][coordinator]") {
  std::atomic<bool> stop_logic{ false };

  runner logic{
    .run_frame =
        [&] {
          return !stop_logic.load();
        },
    .request_stop =
        [&] {
          stop_logic.store(true);
        },
  };
  runner render{
    .run_frame = [] -> bool {
      throw std::runtime_error("render failure");
    },
    .request_stop =
        [] {
        },
  };

  coordinator coordinator(std::move(logic), std::move(render), execution_mode::parallel);
  start_ready(coordinator);
  bool caught = false;
  try {
    coordinator.run();
  } catch (const std::runtime_error& error) {
    caught = std::string_view{ error.what() } == "render failure";
  }

  CHECK(caught);
  CHECK(coordinator.stop_requested());
  CHECK(stop_logic.load());
}

TEST_CASE("coordinator serial quiescence finishes the iteration and resumes", "[runtime][coordinator]") {
  coordinator* coordinator_ptr = nullptr;
  int logic_calls = 0;
  int render_calls = 0;
  int barrier_calls = 0;

  runner logic{
    .run_frame =
        [&] {
          ++logic_calls;
          if (logic_calls == 1) {
            coordinator_ptr->request_quiescence();
            return true;
          }
          // The second logic frame only runs after resume().
          return false;
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++render_calls;
          return true;
        },
  };
  quiescence_barrier barrier{
    .wait_for_drain =
        [&] {
          ++barrier_calls;
        },
  };

  coordinator value(std::move(logic), std::move(render), execution_mode::serial, std::move(barrier));
  coordinator_ptr = &value;
  start_ready(value);

  const auto first = coordinator_ptr->run();
  CHECK(first == run_result::quiescent);
  CHECK(logic_calls == 1);
  // The current serial iteration still finishes its render half before parking.
  CHECK(render_calls == 1);
  CHECK(barrier_calls == 1);
  CHECK(coordinator_ptr->quiescence_requested());
  CHECK_FALSE(coordinator_ptr->stop_requested());

  const auto second = coordinator_ptr->resume();
  CHECK(second == run_result::stopped);
  CHECK(logic_calls == 2);
  CHECK(render_calls == 1);
  CHECK(barrier_calls == 1);
}

TEST_CASE("coordinator parallel quiescence drains the bridge and reuses the render thread", "[runtime][coordinator]") {
  std::mutex mutex;
  std::condition_variable cv;
  std::uint64_t published = 0;
  std::uint64_t applied = 0;
  std::uint64_t render_calls_after_resume = 0;
  std::thread::id render_thread_before;
  std::thread::id render_thread_after;
  std::atomic<int> logic_calls{ 0 };
  std::atomic<int> render_calls{ 0 };
  std::atomic<int> logic_quiescence_wakes{ 0 };
  std::atomic<int> render_quiescence_wakes{ 0 };
  coordinator* coordinator_ptr = nullptr;
  int barrier_calls = 0;

  runner logic{
    .run_frame =
        [&] {
          const int call = ++logic_calls;
          if (call == 1) {
            {
              std::lock_guard lock{ mutex };
              ++published;
            }
            cv.notify_all();
            coordinator_ptr->request_quiescence();
            return true;
          }

          // Wait until a render frame has actually run after resume, then
          // let the control thread take the terminal stop path.
          std::unique_lock lock{ mutex };
          const bool rendered = cv.wait_for(lock, std::chrono::seconds{ 5 }, [&] {
            return render_calls_after_resume > 0;
          });
          CHECK(rendered);
          return false;
        },
    .request_quiescence =
        [&] {
          ++logic_quiescence_wakes;
        },
  };
  runner render{
    .run_frame =
        [&] {
          const auto thread_id = std::this_thread::get_id();
          {
            std::lock_guard lock{ mutex };
            if (applied < published) {
              ++applied;
            }
            if (logic_calls.load() >= 2) {
              render_thread_after = thread_id;
              ++render_calls_after_resume;
            } else {
              render_thread_before = thread_id;
            }
            ++render_calls;
          }
          cv.notify_all();
          return true;
        },
    .request_quiescence =
        [&] {
          ++render_quiescence_wakes;
        },
  };
  quiescence_barrier barrier{
    .wait_for_drain =
        [&] {
          ++barrier_calls;
          std::unique_lock lock{ mutex };
          const bool drained = cv.wait_for(lock, std::chrono::seconds{ 5 }, [&] {
            return applied >= published;
          });
          // If the bridge waiter fails, let the coordinator proceed so the
          // test can report the failed CHECK rather than hang forever.
          if (!drained) {
            applied = published;
          }
          CHECK(drained);
        },
  };

  coordinator value(std::move(logic), std::move(render), execution_mode::parallel, std::move(barrier));
  coordinator_ptr = &value;
  start_ready(value);

  const auto first = coordinator_ptr->run();
  CHECK(first == run_result::quiescent);
  CHECK(logic_calls.load() == 1);
  CHECK(barrier_calls == 1);
  CHECK(coordinator_ptr->quiescence_requested());
  CHECK(logic_quiescence_wakes.load() >= 1);
  CHECK(render_quiescence_wakes.load() >= 1);

  const int calls_at_boundary = render_calls.load();
  {
    std::lock_guard lock{ mutex };
    CHECK(applied == published);
    CHECK(render_thread_before != std::thread::id{});
  }
  std::this_thread::sleep_for(std::chrono::milliseconds{ 20 });
  CHECK(render_calls.load() == calls_at_boundary);

  const auto second = coordinator_ptr->resume();
  CHECK(second == run_result::stopped);
  CHECK(render_calls_after_resume >= 1);
  {
    std::lock_guard lock{ mutex };
    CHECK(render_thread_after == render_thread_before);
  }
}

TEST_CASE("coordinator stop during quiescence wakes the parked render thread", "[runtime][coordinator]") {
  coordinator* coordinator_ptr = nullptr;
  std::atomic<int> logic_calls{ 0 };
  std::atomic<int> render_calls{ 0 };
  std::atomic<int> logic_stop_calls{ 0 };
  std::atomic<int> render_stop_calls{ 0 };

  runner logic{
    .run_frame =
        [&] {
          ++logic_calls;
          coordinator_ptr->request_quiescence();
          return true;
        },
    .request_stop =
        [&] {
          ++logic_stop_calls;
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++render_calls;
          return true;
        },
    .request_stop =
        [&] {
          ++render_stop_calls;
        },
  };

  coordinator value(std::move(logic), std::move(render), execution_mode::parallel);
  coordinator_ptr = &value;
  start_ready(value);

  CHECK(coordinator_ptr->run() == run_result::quiescent);
  CHECK(logic_calls.load() == 1);

  coordinator_ptr->request_stop();
  CHECK(coordinator_ptr->stop_requested());
  CHECK(coordinator_ptr->resume() == run_result::stopped);

  CHECK(logic_calls.load() == 1);
  CHECK(logic_stop_calls.load() == 1);
  CHECK(render_stop_calls.load() == 1);
}

TEST_CASE("coordinator validates quiescence state transitions and render wake contract", "[runtime][coordinator]") {
  coordinator* coordinator_ptr = nullptr;
  std::atomic<int> logic_calls{ 0 };
  std::atomic<int> render_calls{ 0 };

  runner logic{
    .run_frame =
        [&] {
          ++logic_calls;
          coordinator_ptr->request_quiescence();
          return true;
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++render_calls;
          return true;
        },
  };

  coordinator value(std::move(logic), std::move(render), execution_mode::serial);
  coordinator_ptr = &value;

  CHECK_THROWS_AS(coordinator_ptr->resume(), std::logic_error);
  CHECK_THROWS_AS(coordinator_ptr->run(), std::logic_error);
  start_ready(value);
  CHECK(coordinator_ptr->run() == run_result::quiescent);
  CHECK_THROWS_AS(coordinator_ptr->run(), std::logic_error);
  coordinator_ptr->request_stop();
  CHECK(coordinator_ptr->resume() == run_result::stopped);
  CHECK_THROWS_AS(coordinator_ptr->resume(), std::logic_error);

  runner valid_logic{
    .run_frame =
        [] {
          return false;
        },
  };
  runner no_run{
    .request_quiescence =
        [] {
        },
  };
  CHECK_THROWS_AS(coordinator(std::move(valid_logic), std::move(no_run)), std::invalid_argument);
}

TEST_CASE("coordinator propagates a quiescence barrier failure after stopping the render thread",
          "[runtime][coordinator]") {
  std::atomic<int> logic_calls{ 0 };
  std::atomic<int> render_calls{ 0 };
  coordinator* coordinator_ptr = nullptr;

  runner logic{
    .run_frame =
        [&] {
          ++logic_calls;
          coordinator_ptr->request_quiescence();
          return true;
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++render_calls;
          return true;
        },
  };
  quiescence_barrier barrier{
    .wait_for_drain =
        [] {
          throw std::runtime_error("bridge drain failed");
        },
  };

  coordinator value(std::move(logic), std::move(render), execution_mode::parallel, std::move(barrier));
  coordinator_ptr = &value;
  start_ready(value);

  bool caught = false;
  try {
    coordinator_ptr->run();
  } catch (const std::runtime_error& error) {
    caught = std::string_view{ error.what() } == "bridge drain failed";
  }

  CHECK(caught);
  CHECK(coordinator_ptr->stop_requested());
  CHECK_THROWS_AS(coordinator_ptr->resume(), std::logic_error);
  CHECK(logic_calls.load() == 1);
}

TEST_CASE("coordinator rejects recursive run calls from a callback", "[runtime][coordinator]") {
  coordinator* coordinator_ptr = nullptr;
  std::atomic<int> logic_calls{ 0 };

  runner logic{
    .run_frame =
        [&] {
          ++logic_calls;
          CHECK_THROWS_AS(coordinator_ptr->run(), std::logic_error);
          coordinator_ptr->request_quiescence();
          return true;
        },
  };

  coordinator value(std::move(logic), runner{}, execution_mode::serial);
  coordinator_ptr = &value;
  start_ready(value);

  CHECK(coordinator_ptr->run() == run_result::quiescent);
  CHECK(logic_calls.load() == 1);
  coordinator_ptr->request_stop();
  CHECK(coordinator_ptr->resume() == run_result::stopped);
  CHECK(logic_calls.load() == 1);
}

TEST_CASE("coordinator quiescence can be requested from another thread", "[runtime][coordinator]") {
  std::mutex mutex;
  std::condition_variable cv;
  bool logic_entered = false;
  bool logic_can_return = false;
  std::atomic<int> logic_calls{ 0 };
  std::atomic<int> render_calls{ 0 };
  coordinator* coordinator_ptr = nullptr;

  runner logic{
    .run_frame =
        [&] {
          ++logic_calls;
          std::unique_lock lock{ mutex };
          logic_entered = true;
          cv.notify_all();
          cv.wait(lock, [&] {
            return logic_can_return;
          });
          return true;
        },
    .request_quiescence =
        [&] {
          {
            std::lock_guard lock{ mutex };
            logic_can_return = true;
          }
          cv.notify_all();
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++render_calls;
          return true;
        },
  };

  coordinator value(std::move(logic), std::move(render), execution_mode::serial);
  coordinator_ptr = &value;
  start_ready(value);

  std::thread requester([&] {
    {
      std::unique_lock lock{ mutex };
      cv.wait(lock, [&] {
        return logic_entered;
      });
    }
    coordinator_ptr->request_quiescence();
  });

  const auto result = coordinator_ptr->run();
  requester.join();

  CHECK(result == run_result::quiescent);
  CHECK(logic_calls.load() == 1);
  CHECK(render_calls.load() == 1);
  CHECK(coordinator_ptr->quiescence_requested());

  coordinator_ptr->request_stop();
  CHECK(coordinator_ptr->resume() == run_result::stopped);
}

TEST_CASE("coordinator start initializes render then logic and shutdown reverses the order", "[runtime][coordinator]") {
  std::vector<std::string> events;
  int logic_calls = 0;

  runner logic{
    .run_frame =
        [&] {
          ++logic_calls;
          events.emplace_back("logic-frame");
          return logic_calls < 2;
        },
    .initialize =
        [&] {
          events.emplace_back("logic-init");
        },
    .shutdown =
        [&] {
          events.emplace_back("logic-shutdown");
        },
  };
  runner render{
    .run_frame =
        [&] {
          events.emplace_back("render-frame");
          return true;
        },
    .initialize =
        [&] {
          events.emplace_back("render-init");
        },
    .shutdown =
        [&] {
          events.emplace_back("render-shutdown");
        },
  };

  coordinator coordinator(std::move(logic), std::move(render), execution_mode::serial);
  CHECK(coordinator.start() == start_result::ready);
  CHECK(events == std::vector<std::string>{ "render-init", "logic-init" });

  CHECK(coordinator.run() == run_result::stopped);
  CHECK(events == std::vector<std::string>{
                      "render-init",
                      "logic-init",
                      "logic-frame",
                      "render-frame",
                      "logic-frame",
                      "logic-shutdown",
                      "render-shutdown",
                  });
}

TEST_CASE("coordinator parallel start exposes readiness only after both initialized", "[runtime][coordinator]") {
  std::mutex mutex;
  std::vector<std::string> lifecycle_events;
  std::thread::id logic_init_thread;
  std::thread::id render_init_thread;
  std::thread::id logic_shutdown_thread;
  std::thread::id render_shutdown_thread;
  std::atomic<int> logic_calls{ 0 };
  std::atomic<int> render_calls{ 0 };

  runner logic{
    .run_frame =
        [&] {
          ++logic_calls;
          return false;
        },
    .initialize =
        [&] {
          std::lock_guard lock{ mutex };
          logic_init_thread = std::this_thread::get_id();
          lifecycle_events.emplace_back("logic-init");
        },
    .shutdown =
        [&] {
          std::lock_guard lock{ mutex };
          logic_shutdown_thread = std::this_thread::get_id();
          lifecycle_events.emplace_back("logic-shutdown");
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++render_calls;
          return true;
        },
    .initialize =
        [&] {
          std::lock_guard lock{ mutex };
          render_init_thread = std::this_thread::get_id();
          lifecycle_events.emplace_back("render-init");
        },
    .shutdown =
        [&] {
          std::lock_guard lock{ mutex };
          render_shutdown_thread = std::this_thread::get_id();
          lifecycle_events.emplace_back("render-shutdown");
        },
  };

  const auto caller_thread = std::this_thread::get_id();
  coordinator coordinator(std::move(logic), std::move(render), execution_mode::parallel);
  CHECK(coordinator.start() == start_result::ready);

  {
    std::lock_guard lock{ mutex };
    CHECK(lifecycle_events == std::vector<std::string>{ "render-init", "logic-init" });
    CHECK(logic_init_thread == caller_thread);
    CHECK(render_init_thread != caller_thread);
  }
  CHECK(logic_calls.load() == 0);
  CHECK(render_calls.load() == 0);

  CHECK(coordinator.run() == run_result::stopped);
  CHECK(logic_calls.load() == 1);
  {
    std::lock_guard lock{ mutex };
    CHECK(lifecycle_events ==
          std::vector<std::string>{ "render-init", "logic-init", "logic-shutdown", "render-shutdown" });
    CHECK(logic_shutdown_thread == logic_init_thread);
    CHECK(render_shutdown_thread == render_init_thread);
  }
}

TEST_CASE("coordinator startup failure after render init invokes render shutdown only", "[runtime][coordinator]") {
  std::atomic<int> logic_init_calls{ 0 };
  std::atomic<int> logic_shutdown_calls{ 0 };
  std::atomic<int> render_shutdown_calls{ 0 };
  std::atomic<int> logic_calls{ 0 };
  std::atomic<int> render_calls{ 0 };
  bool threw = false;

  runner logic{
    .run_frame =
        [&] {
          ++logic_calls;
          return true;
        },
    .initialize =
        [&] {
          ++logic_init_calls;
          throw std::runtime_error("logic init failure");
        },
    .shutdown =
        [&] {
          ++logic_shutdown_calls;
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++render_calls;
          return true;
        },
    .shutdown =
        [&] {
          ++render_shutdown_calls;
        },
  };

  coordinator coordinator(std::move(logic), std::move(render), execution_mode::parallel);
  try {
    coordinator.start();
  } catch (const std::runtime_error& error) {
    threw = std::string_view{ error.what() } == "logic init failure";
  }

  CHECK(threw);
  CHECK(logic_init_calls.load() == 1);
  CHECK(render_shutdown_calls.load() == 1);
  CHECK(logic_shutdown_calls.load() == 0);
  CHECK(logic_calls.load() == 0);
  CHECK(render_calls.load() == 0);
  CHECK_THROWS_AS(coordinator.start(), std::logic_error);
}

TEST_CASE("coordinator render initialize failure skips logic initialization and shutdown", "[runtime][coordinator]") {
  std::atomic<int> logic_init_calls{ 0 };
  std::atomic<int> shutdown_calls{ 0 };
  std::atomic<int> frame_calls{ 0 };
  bool threw = false;

  runner logic{
    .run_frame =
        [&] {
          ++frame_calls;
          return true;
        },
    .initialize =
        [&] {
          ++logic_init_calls;
        },
    .shutdown =
        [&] {
          ++shutdown_calls;
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++frame_calls;
          return true;
        },
    .initialize =
        [] {
          throw std::runtime_error("render init failure");
        },
    .shutdown =
        [&] {
          ++shutdown_calls;
        },
  };

  coordinator coordinator(std::move(logic), std::move(render), execution_mode::parallel);
  try {
    coordinator.start();
  } catch (const std::runtime_error& error) {
    threw = std::string_view{ error.what() } == "render init failure";
  }

  CHECK(threw);
  CHECK(logic_init_calls.load() == 0);
  CHECK(shutdown_calls.load() == 0);
  CHECK(frame_calls.load() == 0);
}

TEST_CASE("coordinator stop during startup returns stopped and shuts down initialized runners",
          "[runtime][coordinator]") {
  coordinator* coordinator_ptr = nullptr;
  std::vector<std::string> events;
  std::atomic<int> frame_calls{ 0 };

  runner logic{
    .run_frame =
        [&] {
          ++frame_calls;
          return true;
        },
    .initialize =
        [&] {
          events.emplace_back("logic-init");
          coordinator_ptr->request_stop();
        },
    .shutdown =
        [&] {
          events.emplace_back("logic-shutdown");
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++frame_calls;
          return true;
        },
    .initialize =
        [&] {
          events.emplace_back("render-init");
        },
    .shutdown =
        [&] {
          events.emplace_back("render-shutdown");
        },
  };

  coordinator value(std::move(logic), std::move(render), execution_mode::serial);
  coordinator_ptr = &value;

  CHECK(value.start() == start_result::stopped);
  CHECK(frame_calls.load() == 0);
  CHECK(events == std::vector<std::string>{ "render-init", "logic-init", "logic-shutdown", "render-shutdown" });
  CHECK_THROWS_AS(value.run(), std::logic_error);
}

TEST_CASE("coordinator quiescence does not invoke shutdown callbacks", "[runtime][coordinator]") {
  coordinator* coordinator_ptr = nullptr;
  std::atomic<int> logic_shutdown_calls{ 0 };
  std::atomic<int> render_shutdown_calls{ 0 };

  runner logic{
    .run_frame =
        [&] {
          coordinator_ptr->request_quiescence();
          return true;
        },
    .shutdown =
        [&] {
          ++logic_shutdown_calls;
        },
  };
  runner render{
    .run_frame =
        [] {
          return true;
        },
    .shutdown =
        [&] {
          ++render_shutdown_calls;
        },
  };

  coordinator value(std::move(logic), std::move(render), execution_mode::serial);
  coordinator_ptr = &value;
  CHECK(value.start() == start_result::ready);
  CHECK(value.run() == run_result::quiescent);
  CHECK(logic_shutdown_calls.load() == 0);
  CHECK(render_shutdown_calls.load() == 0);

  value.request_stop();
  CHECK(value.resume() == run_result::stopped);
  CHECK(logic_shutdown_calls.load() == 1);
  CHECK(render_shutdown_calls.load() == 1);
}

TEST_CASE("coordinator destructor from ready shuts down initialized runners", "[runtime][coordinator]") {
  int logic_shutdown_calls = 0;
  int render_shutdown_calls = 0;
  int frame_calls = 0;

  runner logic{
    .run_frame =
        [&] {
          ++frame_calls;
          return true;
        },
    .shutdown =
        [&] {
          ++logic_shutdown_calls;
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++frame_calls;
          return true;
        },
    .shutdown =
        [&] {
          ++render_shutdown_calls;
        },
  };

  {
    coordinator coordinator(std::move(logic), std::move(render), execution_mode::serial);
    CHECK(coordinator.start() == start_result::ready);
    CHECK(frame_calls == 0);
  }

  CHECK(logic_shutdown_calls == 1);
  CHECK(render_shutdown_calls == 1);
  CHECK(frame_calls == 0);
}

TEST_CASE("coordinator stop after ready cleans up without starting a frame", "[runtime][coordinator]") {
  int logic_frames = 0;
  int render_frames = 0;
  int logic_stop_calls = 0;
  int render_stop_calls = 0;
  int logic_shutdown_calls = 0;
  int render_shutdown_calls = 0;

  runner logic{
    .run_frame =
        [&] {
          ++logic_frames;
          return true;
        },
    .request_stop =
        [&] {
          ++logic_stop_calls;
        },
    .shutdown =
        [&] {
          ++logic_shutdown_calls;
        },
  };
  runner render{
    .run_frame =
        [&] {
          ++render_frames;
          return true;
        },
    .request_stop =
        [&] {
          ++render_stop_calls;
        },
    .shutdown =
        [&] {
          ++render_shutdown_calls;
        },
  };

  coordinator coordinator(std::move(logic), std::move(render), execution_mode::parallel);
  CHECK(coordinator.start() == start_result::ready);

  coordinator.request_stop();
  CHECK(logic_stop_calls == 1);
  CHECK(render_stop_calls == 1);
  CHECK(coordinator.run() == run_result::stopped);

  CHECK(logic_frames == 0);
  CHECK(render_frames == 0);
  CHECK(logic_shutdown_calls == 1);
  CHECK(render_shutdown_calls == 1);
  CHECK_THROWS_AS(coordinator.run(), std::logic_error);
}

TEST_CASE("coordinator parallel configuration without render uses the serial path", "[runtime][coordinator]") {
  int logic_calls = 0;

  runner logic{
    .run_frame =
        [&] {
          ++logic_calls;
          return logic_calls < 3;
        },
  };

  coordinator coordinator(std::move(logic), runner{}, execution_mode::parallel);
  CHECK(coordinator.mode() == execution_mode::parallel);
  CHECK(coordinator.start() == start_result::ready);
  CHECK(coordinator.run() == run_result::stopped);
  CHECK(logic_calls == 3);
}
