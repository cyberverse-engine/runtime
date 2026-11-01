#define CYBERVERSE_TEST_ONLY
#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <type_traits>

#include "cyberverse/runtime/record_pipeline.hpp"
#include "cyberverse/runtime/submit_runner.hpp"

using cyberverse::runtime::CommandRecorder;
using cyberverse::runtime::diligent_frame_backend;
using cyberverse::runtime::diligent_presenter;
using cyberverse::runtime::diligent_recorder;
using cyberverse::runtime::FrameBackend;
using cyberverse::runtime::FramePresenter;
using cyberverse::runtime::record_pipeline;
using cyberverse::runtime::recorded_pass;
using cyberverse::runtime::submit_runner;

namespace {

struct empty_record {
  using payload_type = int;
  std::size_t stage_size() const noexcept { return 0; }
  template <typename Visitor>
  void for_each_stages(Visitor&&) {}
};

} // namespace

static_assert(CommandRecorder<diligent_recorder>);
static_assert(FrameBackend<diligent_frame_backend>);
static_assert(FramePresenter<diligent_presenter, Diligent::ISwapChain>);
static_assert(std::is_default_constructible_v<recorded_pass<>>);
static_assert(std::is_constructible_v<submit_runner<>,
                                      Diligent::IRenderDevice&,
                                      Diligent::IDeviceContext&,
                                      Diligent::ISwapChain&>);

// Force the default Diligent recorder path to instantiate without creating a
// device. These function pointers are never called.
inline auto default_record = &record_pipeline<empty_record>::record;
inline auto default_submit = &submit_runner<>::submit;
inline auto default_present = &submit_runner<>::present;

TEST_CASE("runtime default Diligent recorder types compile", "[runtime][diligent]") {
  CHECK(default_record != nullptr);
  CHECK(default_submit != nullptr);
  CHECK(default_present != nullptr);
}
