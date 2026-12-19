#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cyberverse/runtime/frame/time_domain.hpp"
#include "cyberverse/runtime/logic_runtime.hpp"

using Catch::Approx;
using cyberverse::runtime::logic_frame_context;
using cyberverse::runtime::logic_module;
using cyberverse::runtime::logic_phase;
using cyberverse::runtime::logic_runtime;
using cyberverse::runtime::frame::fixed_step_config;
using cyberverse::runtime::frame::make_time_domain;
using cyberverse::runtime::frame::time_domain;

namespace {

fixed_step_config ten_hz_config() {
  return fixed_step_config{
    .target_logic_hz = 10.0,
    .max_frame_time = 0.25,
    .max_logic_steps_per_frame = 5,
  };
}

struct recorded_callback {
  logic_phase phase = logic_phase::variable_step;
  std::uint64_t frame_index = 0;
  std::uint64_t module_id = 0;
  std::string module_name;
  double delta = 0.0;
  double time = 0.0;
  std::optional<std::uint64_t> fixed_step_index;
  double fixed_step_delta = 0.0;
  double alpha = 0.0;
};

recorded_callback record(const logic_frame_context& context) {
  return recorded_callback{
    .phase = context.phase(),
    .frame_index = context.frame_index(),
    .module_id = context.module_id(),
    .module_name = std::string{ context.module_name() },
    .delta = context.delta(),
    .time = context.time(),
    .fixed_step_index = context.fixed_step_index(),
    .fixed_step_delta = context.fixed_step_delta(),
    .alpha = context.alpha(),
  };
}

} // namespace

TEST_CASE("logic_runtime executes fixed, variable, and finalize phases in order", "[runtime][logic]") {
  logic_runtime runtime;
  logic_module& module = runtime.create_module("game", ten_hz_config());
  std::vector<std::string> trace;
  std::vector<recorded_callback> contexts;

  module.add_fixed([&](logic_frame_context& context) {
    trace.emplace_back("fixed");
    contexts.push_back(record(context));
  });
  module.add_variable([&](logic_frame_context& context) {
    trace.emplace_back("variable");
    contexts.push_back(record(context));
  });
  module.add_finalize([&](logic_frame_context& context) {
    trace.emplace_back("finalize");
    contexts.push_back(record(context));
  });

  runtime.run_frame(0.25);

  REQUIRE(trace == std::vector<std::string>{ "fixed", "fixed", "variable", "finalize" });
  REQUIRE(contexts.size() == 4);

  CHECK(contexts[0].phase == logic_phase::fixed_step);
  CHECK(contexts[0].frame_index == 0);
  CHECK(contexts[0].module_id == module.id());
  CHECK(contexts[0].module_name == "game");
  CHECK(contexts[0].delta == Approx(0.25));
  CHECK(contexts[0].time == Approx(0.25));
  CHECK(contexts[0].fixed_step_index == std::optional<std::uint64_t>{ 0 });
  CHECK(contexts[0].fixed_step_delta == Approx(0.1));
  CHECK(contexts[0].alpha == Approx(0.5));

  CHECK(contexts[1].phase == logic_phase::fixed_step);
  CHECK(contexts[1].fixed_step_index == std::optional<std::uint64_t>{ 1 });
  CHECK(contexts[1].frame_index == 0);
  CHECK(contexts[1].time == Approx(0.25));

  CHECK(contexts[2].phase == logic_phase::variable_step);
  CHECK_FALSE(contexts[2].fixed_step_index.has_value());
  CHECK(contexts[2].delta == Approx(0.25));

  CHECK(contexts[3].phase == logic_phase::finalize);
  CHECK_FALSE(contexts[3].fixed_step_index.has_value());
  CHECK(contexts[3].delta == Approx(0.25));

  CHECK(runtime.frame_index() == 1);
  CHECK(runtime.module_count() == 1);
  CHECK(runtime.module_at(0) == &module);
  CHECK(runtime.find_module(module.id()) == &module);
}

TEST_CASE("logic_runtime preserves module order and skips inactive modules", "[runtime][logic]") {
  logic_runtime runtime;
  auto& first = runtime.create_module("first");
  auto& second = runtime.create_module("second");
  auto& paused = runtime.create_module("paused");
  std::vector<std::string> trace;

  first.add_variable([&](logic_frame_context&) {
    trace.emplace_back("first");
  });
  second.add_variable([&](logic_frame_context&) {
    trace.emplace_back("second");
  });
  paused.add_variable([&](logic_frame_context&) {
    trace.emplace_back("paused");
  });
  paused.set_active(false);

  runtime.run_frame(0.0);

  CHECK(trace == std::vector<std::string>{ "first", "second" });
  CHECK(second.id() > first.id());
  CHECK(runtime.frame_index() == 1);

  // Inactive modules are not called, but the root time domain still advances.
  CHECK(runtime.root_time_domain()->total_time() == Approx(0.0));
  runtime.run_frame(0.25);
  CHECK(trace == std::vector<std::string>{ "first", "second", "first", "second" });
  CHECK(paused.time_domain()->total_time() == Approx(0.25));

  paused.set_active(true);
  runtime.run_frame(0.0);
  CHECK(trace.back() == "paused");
}

TEST_CASE("logic_runtime orders modules by key and then module id", "[runtime][logic]") {
  logic_runtime runtime;
  auto& first = runtime.create_module("first");
  auto& second = runtime.create_module("second");
  auto& third = runtime.create_module("third");
  auto& fourth = runtime.create_module("fourth");
  std::vector<std::string> trace;

  auto record_name = [&trace](std::string name) {
    return [&trace, name = std::move(name)](logic_frame_context&) {
      trace.push_back(name);
    };
  };

  runtime.set_module_order(first, 100);
  runtime.set_module_order(second, -5);
  runtime.set_module_order(third, 100);
  runtime.set_module_order(fourth, 0);

  // A later module with the default key sorts before keyed modules and after
  // an earlier module with the same key.
  auto& late = runtime.create_module("late");

  first.add_variable(record_name("first"));
  second.add_variable(record_name("second"));
  third.add_variable(record_name("third"));
  fourth.add_variable(record_name("fourth"));
  late.add_variable(record_name("late"));

  CHECK(runtime.module_order(first) == 100);
  CHECK(runtime.module_order(second) == -5);
  CHECK(runtime.module_order(late) == 0);
  CHECK(runtime.module_at(0) == &second);
  CHECK(runtime.module_at(1) == &fourth);
  CHECK(runtime.module_at(2) == &late);
  CHECK(runtime.module_at(3) == &first);
  CHECK(runtime.module_at(4) == &third);
  CHECK(runtime.module_at(5) == nullptr);

  runtime.run_frame(0.0);
  CHECK(trace == std::vector<std::string>{ "second", "fourth", "late", "first", "third" });
}

TEST_CASE("logic_runtime set_module_order validates ownership and frame timing", "[runtime][logic]") {
  logic_runtime runtime;
  logic_runtime other;
  logic_module& module = runtime.create_module("module");
  logic_module& foreign = other.create_module("foreign");

  CHECK_THROWS_AS(runtime.set_module_order(foreign, 10), std::invalid_argument);
  CHECK(runtime.module_order(module) == 0);

  bool rejected_during_frame = false;
  module.add_variable([&](logic_frame_context&) {
    try {
      runtime.set_module_order(module, 10);
    } catch (const std::logic_error&) {
      rejected_during_frame = true;
    }
  });

  runtime.run_frame(0.0);
  CHECK(rejected_during_frame);
  CHECK(runtime.module_order(module) == 0);
  CHECK(runtime.module_at(0) == &module);
}

TEST_CASE("logic_module structural controls reject calls during callbacks", "[runtime][logic]") {
  logic_runtime runtime;
  logic_module& module = runtime.create_module("game", ten_hz_config());
  logic_module& other = runtime.create_module("other");
  int callback_calls = 0;
  bool read_access_ok = false;

  auto removable = module.add_variable([](logic_frame_context&) {
  });

  module.add_variable([&](logic_frame_context&) {
    ++callback_calls;
    const auto rejects = [](auto&& action) {
      CHECK_THROWS_AS(action(), std::logic_error);
    };

    rejects([&] {
      runtime.create_module("blocked");
    });
    rejects([&] {
      runtime.destroy_module(other);
    });
    rejects([&] {
      runtime.set_module_order(module, 10);
    });
    rejects([&] {
      module.set_active(false);
    });
    rejects([&] {
      module.add_fixed([](logic_frame_context&) {
      });
    });
    rejects([&] {
      module.add_variable([](logic_frame_context&) {
      });
    });
    rejects([&] {
      module.add_finalize([](logic_frame_context&) {
      });
    });
    rejects([&] {
      module.remove_callback(removable);
    });
    rejects([&] {
      module.set_fixed_step_config(ten_hz_config());
    });
    rejects([&] {
      module.reset_fixed_step_accumulator();
    });

    // Read-only access during a callback is allowed.
    read_access_ok = module.time_domain() != nullptr &&
                     module.fixed_step_scheduler().config().target_logic_hz == Approx(10.0) &&
                     runtime.module_count() == 2;
  });

  runtime.run_frame(0.0);

  CHECK(callback_calls == 1);
  CHECK(read_access_ok);
  CHECK(runtime.module_count() == 2);
  CHECK(module.is_active());
  // The removable callback was not removed by the rejected call.
  CHECK(module.remove_callback(removable));
  CHECK_FALSE(module.remove_callback(removable));

  // Outside a frame the same controls are valid again.
  module.set_fixed_step_config(fixed_step_config{
      .target_logic_hz = 2.0,
      .max_frame_time = 0.25,
      .max_logic_steps_per_frame = 5,
  });
  CHECK(module.fixed_step_scheduler().config().target_logic_hz == Approx(2.0));
  module.reset_fixed_step_accumulator();
  module.set_active(false);
  CHECK_FALSE(module.is_active());
}

TEST_CASE("logic_module fixed-step configuration changes take effect outside a frame", "[runtime][logic]") {
  logic_runtime runtime;
  logic_module& module = runtime.create_module("game", ten_hz_config());
  int fixed_calls = 0;
  module.add_fixed([&](logic_frame_context&) {
    ++fixed_calls;
  });

  runtime.run_frame(0.25); // 10 Hz: two fixed steps, remainder 0.05
  CHECK(fixed_calls == 2);

  module.set_fixed_step_config(fixed_step_config{
      .target_logic_hz = 4.0,
      .max_frame_time = 0.25,
      .max_logic_steps_per_frame = 5,
  });
  runtime.run_frame(0.0); // config changes but accumulator remains
  CHECK(fixed_calls == 2);

  module.reset_fixed_step_accumulator();
  runtime.run_frame(0.25); // 4 Hz: one fixed step, remainder 0.0
  CHECK(fixed_calls == 3);
}

TEST_CASE("time_domain changes from callbacks take effect on the next frame", "[runtime][logic]") {
  logic_runtime runtime;
  logic_module& module = runtime.create_module("game");
  std::shared_ptr<time_domain> child;
  int calls = 0;

  module.add_variable([&](logic_frame_context&) {
    ++calls;
    if (calls == 1) {
      module.time_domain()->set_time_scale(0.5);
      child = make_time_domain(*module.time_domain());
    } else if (calls == 2) {
      module.time_domain()->set_paused(true);
    }
  });

  runtime.run_frame(1.0);
  CHECK(calls == 1);
  CHECK(module.time_domain()->delta() == Approx(1.0));
  REQUIRE(child != nullptr);
  CHECK(child->delta() == Approx(0.0));

  runtime.run_frame(1.0);
  CHECK(calls == 2);
  CHECK(module.time_domain()->delta() == Approx(0.5));
  CHECK(child->delta() == Approx(0.5));

  runtime.run_frame(1.0);
  CHECK(calls == 3);
  CHECK(module.time_domain()->delta() == Approx(0.0));
  CHECK(child->delta() == Approx(0.0));
  CHECK(child->total_time() == Approx(0.5));
}

TEST_CASE("logic_runtime uses each module's private time domain", "[runtime][logic]") {
  logic_runtime runtime;
  auto root = runtime.root_time_domain();
  logic_module& game = runtime.create_module("game", ten_hz_config());
  logic_module& menu = runtime.create_module("menu", ten_hz_config());
  auto game_domain = game.time_domain();
  auto menu_domain = menu.time_domain();

  CHECK(game_domain != root);
  CHECK(menu_domain != root);
  CHECK(game_domain != menu_domain);
  CHECK_FALSE(game_domain->is_root());
  CHECK_FALSE(menu_domain->is_root());
  game_domain->set_time_scale(0.5);

  std::vector<recorded_callback> game_calls;
  std::vector<recorded_callback> menu_calls;
  game.add_variable([&](logic_frame_context& context) {
    game_calls.push_back(record(context));
  });
  menu.add_variable([&](logic_frame_context& context) {
    menu_calls.push_back(record(context));
  });

  runtime.run_frame(0.5);

  REQUIRE(game_calls.size() == 1);
  REQUIRE(menu_calls.size() == 1);
  CHECK(game_calls[0].delta == Approx(0.25));
  CHECK(game_calls[0].time == Approx(0.25));
  CHECK(menu_calls[0].delta == Approx(0.5));
  CHECK(root->delta() == Approx(0.5));
  CHECK(root->total_time() == Approx(0.5));
  CHECK(game_domain->total_time() == Approx(0.25));
  CHECK(menu_domain->total_time() == Approx(0.5));

  game_domain->set_paused(true);
  runtime.run_frame(0.5);
  REQUIRE(game_calls.size() == 2);
  CHECK(game_calls[1].delta == Approx(0.0));
  CHECK(game_calls[1].time == Approx(0.25));
  CHECK(game_domain->total_time() == Approx(0.25));
  CHECK(menu_calls.back().delta == Approx(0.5));
  CHECK(menu_domain->total_time() == Approx(1.0));
}

TEST_CASE("logic_module owns a time-domain subtree below the runtime root", "[runtime][logic]") {
  logic_runtime runtime;
  auto root = runtime.root_time_domain();
  root->set_time_scale(0.5);

  logic_module& module = runtime.create_module("game");
  auto module_domain = module.time_domain();
  CHECK(module_domain->effective_time_scale() == Approx(0.5));
  auto child = make_time_domain(*module_domain);
  child->set_time_scale(0.5);
  CHECK(child->effective_time_scale() == Approx(0.25));

  runtime.run_frame(1.0);
  CHECK(module_domain->delta() == Approx(0.5));
  CHECK(module_domain->total_time() == Approx(0.5));
  CHECK(child->delta() == Approx(0.25));
  CHECK(child->total_time() == Approx(0.25));

  std::weak_ptr<time_domain> module_domain_weak = module_domain;
  module_domain.reset();
  CHECK(runtime.destroy_module(module));
  // The user-owned child keeps its strong parent reference alive.
  CHECK_FALSE(module_domain_weak.expired());
  child.reset();
  CHECK(module_domain_weak.expired());
}

TEST_CASE("logic_runtime advances module subtrees once and new modules start at zero", "[runtime][logic]") {
  logic_runtime runtime;
  runtime.run_frame(1.0);

  logic_module& late = runtime.create_module("late");
  auto child = make_time_domain(*late.time_domain());
  child->set_time_scale(0.5);
  double observed_delta = 0.0;
  double observed_time = 0.0;
  late.add_variable([&](logic_frame_context& context) {
    observed_delta = context.delta();
    observed_time = context.time();
  });

  runtime.run_frame(0.5);

  CHECK(late.time_domain()->delta() == Approx(0.5));
  CHECK(late.time_domain()->total_time() == Approx(0.5));
  CHECK(child->delta() == Approx(0.25));
  CHECK(child->total_time() == Approx(0.25));
  CHECK(observed_delta == Approx(0.5));
  CHECK(observed_time == Approx(0.5));
  CHECK(runtime.root_time_domain()->total_time() == Approx(1.5));
}

TEST_CASE("logic_module callbacks can be removed and reject empty callables", "[runtime][logic]") {
  logic_runtime runtime;
  logic_module& module = runtime.create_module("game");
  int first_calls = 0;
  int second_calls = 0;

  auto first = module.add_variable([&](logic_frame_context&) {
    ++first_calls;
  });
  auto second = module.add_variable([&](logic_frame_context&) {
    ++second_calls;
  });
  CHECK(module.remove_callback(first));
  CHECK_FALSE(module.remove_callback(first));
  CHECK_FALSE(module.remove_callback(logic_module::callback_handle{}));

  runtime.run_frame(0.0);
  CHECK(first_calls == 0);
  CHECK(second_calls == 1);
  CHECK(module.remove_callback(second));

  CHECK_THROWS_AS(module.add_variable(logic_module::callback_type{}), std::invalid_argument);
  CHECK_THROWS_AS(module.add_fixed(logic_module::callback_type{}), std::invalid_argument);
  CHECK_THROWS_AS(module.add_finalize(logic_module::callback_type{}), std::invalid_argument);
}

TEST_CASE("logic_module control changes are rejected during callbacks", "[runtime][logic]") {
  logic_runtime runtime;
  logic_module& module = runtime.create_module("game");
  bool control_threw = false;
  bool reentrant_threw = false;

  module.add_variable([&](logic_frame_context&) {
    try {
      module.set_active(false);
    } catch (const std::logic_error&) {
      control_threw = true;
    }
    try {
      runtime.run_frame(0.0);
    } catch (const std::logic_error&) {
      reentrant_threw = true;
    }
  });

  runtime.run_frame(0.0);
  CHECK(control_threw);
  CHECK(reentrant_threw);
  CHECK(module.is_active());
  CHECK(runtime.frame_index() == 1);

  module.set_active(false);
  CHECK_FALSE(module.is_active());
}

TEST_CASE("logic_runtime callback exceptions propagate and reset the frame guard", "[runtime][logic]") {
  logic_runtime runtime;
  logic_module& module = runtime.create_module("game");
  auto failing = module.add_variable([](logic_frame_context&) {
    throw std::runtime_error("boom");
  });

  CHECK_THROWS_AS(runtime.run_frame(0.0), std::runtime_error);
  CHECK(runtime.frame_index() == 0);

  // The frame guard resets on the exception path, so structural controls are
  // usable again before the next frame.
  logic_module& after_exception = runtime.create_module("after_exception");
  CHECK(runtime.module_at(1) == &after_exception);

  CHECK(module.remove_callback(failing));
  int calls = 0;
  module.add_variable([&](logic_frame_context&) {
    ++calls;
  });
  runtime.run_frame(0.0);
  CHECK(calls == 1);
  CHECK(runtime.frame_index() == 1);
}

TEST_CASE("destroying a module leaves other modules and the runtime intact", "[runtime][logic]") {
  logic_runtime runtime;
  logic_module& removed = runtime.create_module("removed");
  logic_module& kept = runtime.create_module("kept");
  int removed_calls = 0;
  int kept_calls = 0;
  removed.add_variable([&](logic_frame_context&) {
    ++removed_calls;
  });
  kept.add_variable([&](logic_frame_context&) {
    ++kept_calls;
  });

  CHECK(runtime.destroy_module(removed));
  CHECK(runtime.module_count() == 1);
  CHECK(runtime.module_at(0) == &kept);

  logic_runtime other;
  auto& foreign = other.create_module("foreign");
  CHECK_FALSE(runtime.destroy_module(foreign));

  runtime.run_frame(0.0);
  CHECK(removed_calls == 0);
  CHECK(kept_calls == 1);
  CHECK(runtime.frame_index() == 1);
}

TEST_CASE("logic_frame_context follows the module's fixed-step accumulator", "[runtime][logic]") {
  logic_runtime runtime;
  logic_module& module = runtime.create_module("game", ten_hz_config());
  std::vector<std::optional<std::uint64_t>> fixed_indices;
  std::vector<double> alpha_values;
  module.add_fixed([&](logic_frame_context& context) {
    fixed_indices.push_back(context.fixed_step_index());
  });
  module.add_variable([&](logic_frame_context& context) {
    alpha_values.push_back(context.alpha());
  });

  runtime.run_frame(0.25); // two fixed steps, remainder .05 s
  runtime.run_frame(0.05); // one more fixed step, no remainder

  CHECK(fixed_indices == std::vector<std::optional<std::uint64_t>>{
                             std::uint64_t{ 0 },
                             std::uint64_t{ 1 },
                             std::uint64_t{ 0 },
                         });
  REQUIRE(alpha_values.size() == 2);
  CHECK(alpha_values[0] == Approx(0.5));
  CHECK(alpha_values[1] == Approx(0.0));

  // The callback captures application state directly; runtime never needs to
  // know the type of that state.
  struct application_state {
    int value = 0;
  } state;
  module.add_variable([&state](logic_frame_context&) {
    ++state.value;
  });
  runtime.run_frame(0.0);
  CHECK(state.value == 1);
}

TEST_CASE("logic_runtime module_at and find_module are bounded and stable", "[runtime][logic]") {
  logic_runtime runtime;
  CHECK(runtime.module_at(0) == nullptr);
  CHECK(runtime.find_module(1) == nullptr);

  auto& module = runtime.create_module("game");
  CHECK(runtime.module_at(0) == &module);
  CHECK(runtime.module_at(1) == nullptr);
  CHECK(runtime.find_module(module.id()) == &module);
  CHECK(runtime.find_module(module.id() + 1) == nullptr);
}
