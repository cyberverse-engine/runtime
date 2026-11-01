#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <stdexcept>
#include <system_error>
#include <vector>

#include "cyberverse/runtime/record_pipeline.hpp"
#include "cyberverse/runtime/record_stage.hpp"
#include "fake_recorder.hpp"

using cyberverse::runtime::fence_status;
using cyberverse::runtime::fence_token;
using cyberverse::runtime::frame_context;
using cyberverse::runtime::record_context;
using cyberverse::runtime::record_pipeline;
using cyberverse::runtime::record_stage;
using cyberverse::runtime::recorded_pass;
using cyberverse::runtime::snapshot;
using test_support::fake_deferred_context;
using test_support::fake_frame_backend;
using test_support::fake_recorder;

namespace {

struct game_record_stage final : record_stage<game_record_stage, int, fake_deferred_context> {
  void record_impl(const snapshot<int>& snap, const record_context& context, fake_deferred_context& ddc) {
    observed = context.completion;
    ddc.commands.push_back(snap.payload);
    ddc.commands.push_back(static_cast<int>(context.frame.frame_index));
  }

  fence_token observed;
};

struct game_record {
  using payload_type = int;

  std::size_t stage_size() const noexcept { return 2; }

  template <typename Visitor>
  void for_each_stages(Visitor&& visitor) {
    visitor(first);
    visitor(second);
  }

  game_record_stage first;
  game_record_stage second;
};

struct retaining_stage final : record_stage<retaining_stage, int, fake_deferred_context> {
  void record_impl(const snapshot<int>&, const record_context& context, fake_deferred_context&) {
    context.retain(owner);
  }

  std::shared_ptr<const void> owner;
};

struct retaining_bundle {
  using payload_type = int;
  std::size_t stage_size() const noexcept { return 1; }
  template <typename Visitor>
  void for_each_stages(Visitor&& visitor) {
    visitor(stage);
  }
  retaining_stage stage;
};

struct throwing_stage final : record_stage<throwing_stage, int, fake_deferred_context> {
  void record_impl(const snapshot<int>&, const record_context&, fake_deferred_context&) {
    throw std::runtime_error("record failure");
  }
};

struct throwing_bundle {
  using payload_type = int;
  std::size_t stage_size() const noexcept { return 1; }
  template <typename Visitor>
  void for_each_stages(Visitor&& visitor) {
    visitor(stage);
  }
  throwing_stage stage;
};

struct missing_for_each_bundle {
  using payload_type = int;
  std::size_t stage_size() const noexcept { return 0; }
};

} // namespace

static_assert(cyberverse::runtime::RecordStageBundle<game_record>);
static_assert(!cyberverse::runtime::RecordStageBundle<missing_for_each_bundle>);

TEST_CASE("record_pipeline records through the configured recorder", "[runtime][record]") {
  fake_recorder::fail_finish = false;
  game_record base;
  record_pipeline<game_record, fake_recorder, fake_frame_backend> pipeline(std::move(base));
  fake_deferred_context ddc;
  frame_context context{ nullptr, nullptr, {}, 9, 0.016 };
  snapshot<int> snap{ { 4, 0.01, 0.5, 1.0, false }, 42, { 0.001, 1, 0 } };

  auto frame = pipeline.record(snap, context, ddc, 0);

  REQUIRE(frame.has_value());
  CHECK(ddc.begun);
  CHECK((*frame)->frame_index == 9);
  CHECK((*frame)->commands != nullptr);
  CHECK((*frame)->commands->commands == std::vector<int>{ 42, 9, 42, 9 });
  CHECK((*frame)->perf_stats.stage_count == 2);
  CHECK((*frame)->perf_stats.record_time >= 0.0);
  CHECK((*frame)->completion.has_state());
  CHECK((*frame)->completion.status() == fence_status::unsubmitted);
  CHECK(pipeline.stages().first.observed.status() == fence_status::unsubmitted);
}

TEST_CASE("record_pipeline reports finish failures", "[runtime][record]") {
  fake_recorder::fail_finish = true;
  game_record base;
  record_pipeline<game_record, fake_recorder, fake_frame_backend> pipeline(std::move(base));
  fake_deferred_context ddc;
  frame_context context{ nullptr, nullptr, {}, 9, 0.016 };
  snapshot<int> snap{ { 4, 0.01, 0.5, 1.0, false }, 42, { 0.001, 1, 0 } };

  auto frame = pipeline.record(snap, context, ddc, 0);
  fake_recorder::fail_finish = false;

  CHECK_FALSE(frame.has_value());
  CHECK(frame.error() == std::make_error_code(std::errc::io_error));
  CHECK(pipeline.stages().first.observed.status() == fence_status::cancelled);
}

TEST_CASE("record_pipeline finishes partial recording before rethrowing", "[runtime][record]") {
  fake_recorder::fail_finish = false;
  throwing_bundle base;
  record_pipeline<throwing_bundle, fake_recorder, fake_frame_backend> pipeline(std::move(base));
  fake_deferred_context ddc;
  frame_context context{ nullptr, nullptr, {}, 9, 0.016 };
  snapshot<int> snap{ { 4, 0.01, 0.5, 1.0, false }, 42, { 0.001, 1, 0 } };

  CHECK_THROWS_AS(pipeline.record(snap, context, ddc, 0), std::runtime_error);
  CHECK(ddc.begun);
}

TEST_CASE("record_pipeline retains pass resources", "[runtime][record]") {
  fake_recorder::fail_finish = false;
  auto owner = std::make_shared<int>(7);
  std::weak_ptr<const void> owner_weak = owner;
  retaining_bundle base;
  base.stage.owner = owner;
  owner.reset();

  record_pipeline<retaining_bundle, fake_recorder, fake_frame_backend> pipeline(std::move(base));
  fake_deferred_context ddc;
  frame_context context{ nullptr, nullptr, {}, 9, 0.016 };
  snapshot<int> snap{ { 4, 0.01, 0.5, 1.0, false }, 42, { 0.001, 1, 0 } };

  auto frame = pipeline.record(snap, context, ddc, 0);
  REQUIRE(frame.has_value());
  CHECK_FALSE(owner_weak.expired());

  pipeline.stages().stage.owner.reset();
  CHECK_FALSE(owner_weak.expired());

  (*frame).reset();
  CHECK(owner_weak.expired());
}
