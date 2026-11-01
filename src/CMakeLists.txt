cmake_minimum_required(VERSION 4.0.0)

add_library(cyberverse_runtime_static_lib STATIC)
add_library(cyberverse::runtime::static_lib ALIAS cyberverse_runtime_static_lib)

target_include_directories(cyberverse_runtime_static_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

set(
  HEADER_FILES
  cyberverse/runtime.hpp
  cyberverse/runtime/clock_node.hpp
  cyberverse/runtime/clock_tree.hpp
  cyberverse/runtime/diligent_fence_pool.hpp
  cyberverse/runtime/diligent_presenter.hpp
  cyberverse/runtime/diligent_recorder.hpp
  cyberverse/runtime/frame_budget.hpp
  cyberverse/runtime/frame_clock.hpp
  cyberverse/runtime/fence.hpp
  cyberverse/runtime/fence_pool.hpp
  cyberverse/runtime/frame_backend.hpp
  cyberverse/runtime/frame_context.hpp
  cyberverse/runtime/frame_schedule.hpp
  cyberverse/runtime/frame_stats.hpp
  cyberverse/runtime/logic_pipeline.hpp
  cyberverse/runtime/logic_stage.hpp
  cyberverse/runtime/pipeline_scheduler.hpp
  cyberverse/runtime/record_context.hpp
  cyberverse/runtime/record_pipeline.hpp
  cyberverse/runtime/record_stage.hpp
  cyberverse/runtime/recorded_pass.hpp
  cyberverse/runtime/snapshot.hpp
  cyberverse/runtime/submit_runner.hpp
  cyberverse/runtime/task_queue.hpp
  cyberverse/runtime/this_thread.hpp
)

set(
  DETAIL_HEADER_FILES
  cyberverse/runtime/impl/logic_pipeline_impl.hpp
  cyberverse/runtime/impl/pipeline_scheduler_concurrent_all_impl.hpp
  cyberverse/runtime/impl/pipeline_scheduler_concurrent_logic_impl.hpp
  cyberverse/runtime/impl/pipeline_scheduler_concurrent_submit_impl.hpp
  cyberverse/runtime/impl/pipeline_scheduler_common.hpp
  cyberverse/runtime/impl/pipeline_scheduler_serial_impl.hpp
  cyberverse/runtime/impl/record_pipeline_impl.hpp
  cyberverse/runtime/impl/timing.hpp
  cyberverse/runtime/impl/traits.hpp
)

set(
  SOURCE_FILES
  cyberverse/runtime/clock_node.cpp
  cyberverse/runtime/clock_tree.cpp
  cyberverse/runtime/diligent_fence_pool.cpp
  cyberverse/runtime/fence.cpp
  cyberverse/runtime/frame_budget.cpp
  cyberverse/runtime/frame_clock.cpp
  cyberverse/runtime/frame_schedule.cpp
  cyberverse/runtime/frame_stats.cpp
  cyberverse/runtime/this_thread.cpp
)

target_sources(cyberverse_runtime_static_lib PUBLIC ${HEADER_FILES})
target_sources(cyberverse_runtime_static_lib PRIVATE ${SOURCE_FILES} ${DETAIL_HEADER_FILES})

target_compile_features(cyberverse_runtime_static_lib PUBLIC cxx_std_23)

find_package(Threads REQUIRED)
target_link_libraries(cyberverse_runtime_static_lib PUBLIC Threads::Threads cyberverse::runtime::diligent)
