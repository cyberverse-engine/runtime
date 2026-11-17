cmake_minimum_required(VERSION 4.0.0)

add_library(cyberverse_runtime_static_lib STATIC)
add_library(cyberverse::runtime::static_lib ALIAS cyberverse_runtime_static_lib)

target_include_directories(cyberverse_runtime_static_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

set(
  HEADER_FILES
  cyberverse/runtime.hpp
  cyberverse/runtime/time_source.hpp
  cyberverse/runtime/frame/time_domain.hpp
  cyberverse/runtime/frame/time_domain_tree.hpp
  cyberverse/runtime/frame/time_budget.hpp
  cyberverse/runtime/fence.hpp
  cyberverse/runtime/frame/fixed_step_scheduler.hpp
  cyberverse/runtime/frame/render_pacer.hpp
  cyberverse/runtime/frame/stats.hpp
  cyberverse/runtime/frame/stage_timing.hpp
  cyberverse/runtime/frame/logic_pipeline.hpp
  cyberverse/runtime/frame/logic_stage.hpp
  cyberverse/runtime/frame/snapshot.hpp
  cyberverse/runtime/frame/detail/logic_pipeline_impl.hpp
  cyberverse/runtime/frame/detail/timing.hpp
  cyberverse/runtime/task_queue.hpp
  cyberverse/runtime/this_thread.hpp
)

set(
  SOURCE_FILES
  cyberverse/runtime/time_source.cpp
  cyberverse/runtime/frame/time_domain.cpp
  cyberverse/runtime/frame/time_domain_tree.cpp
  cyberverse/runtime/fence.cpp
  cyberverse/runtime/frame/fixed_step_scheduler.cpp
  cyberverse/runtime/frame/render_pacer.cpp
  cyberverse/runtime/frame/time_budget.cpp
  cyberverse/runtime/frame/stats.cpp
  cyberverse/runtime/this_thread.cpp
)

target_sources(cyberverse_runtime_static_lib PUBLIC ${HEADER_FILES})
target_sources(cyberverse_runtime_static_lib PRIVATE ${SOURCE_FILES})

target_compile_features(cyberverse_runtime_static_lib PUBLIC cxx_std_23)

find_package(Threads REQUIRED)
target_link_libraries(cyberverse_runtime_static_lib PUBLIC Threads::Threads)
