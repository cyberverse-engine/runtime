cmake_minimum_required(VERSION 4.0.0)

add_library(cyberverse_runtime_static_lib STATIC)
add_library(cyberverse::runtime::static_lib ALIAS cyberverse_runtime_static_lib)

target_include_directories(cyberverse_runtime_static_lib PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

set(
  HEADER_FILES
  cyberverse/runtime.hpp
  cyberverse/runtime/atomic_shared_ptr.hpp
  cyberverse/runtime/cooperative_task.hpp
  cyberverse/runtime/detail/cooperative_task_impl.hpp
  cyberverse/runtime/execution.hpp
  cyberverse/runtime/execution/detail/handle_impl.hpp
  cyberverse/runtime/execution/detail/scope_registry.hpp
  cyberverse/runtime/execution/detail/scope_state.hpp
  cyberverse/runtime/execution/detail/stop_source.hpp
  cyberverse/runtime/execution/error.hpp
  cyberverse/runtime/execution/detail/submit_core.hpp
  cyberverse/runtime/execution/detail/scheduler_impl.hpp
  cyberverse/runtime/execution/detail/strand_impl.hpp
  cyberverse/runtime/execution/handle.hpp
  cyberverse/runtime/execution/scheduler.hpp
  cyberverse/runtime/execution/task_scope.hpp
  cyberverse/runtime/execution/scope_handle.hpp
  cyberverse/runtime/execution/strand.hpp
  cyberverse/runtime/execution/when_all.hpp
  cyberverse/runtime/logic_frame_context.hpp
  cyberverse/runtime/logic_module.hpp
  cyberverse/runtime/logic_runtime.hpp
  cyberverse/runtime/time_source.hpp
  cyberverse/runtime/frame/time_domain.hpp
  cyberverse/runtime/frame/time_domain_tree.hpp
  cyberverse/runtime/frame/detail/time_domain_access.hpp
  cyberverse/runtime/frame/bridge.hpp
  cyberverse/runtime/frame/bridge_types.hpp
  cyberverse/runtime/frame/coordinator.hpp
  cyberverse/runtime/frame/execution_mode.hpp
  cyberverse/runtime/frame/detail/parallel_bridge.hpp
  cyberverse/runtime/frame/detail/serial_bridge.hpp
  cyberverse/runtime/frame/detail/execution_context.hpp
  cyberverse/runtime/frame/detail/parallel_execution.hpp
  cyberverse/runtime/frame/detail/serial_execution.hpp
  cyberverse/runtime/frame/logic_pacer.hpp
  cyberverse/runtime/frame/time_budget.hpp
  cyberverse/runtime/fence.hpp
  cyberverse/runtime/frame/fixed_step_scheduler.hpp
  cyberverse/runtime/frame/render_pacer.hpp
  cyberverse/runtime/frame/stats.hpp
  cyberverse/runtime/frame/stage_timing.hpp
  cyberverse/runtime/frame/detail/timing.hpp
  cyberverse/runtime/task_queue.hpp
  cyberverse/runtime/this_thread.hpp
)

set(
  SOURCE_FILES
  cyberverse/runtime/time_source.cpp
  cyberverse/runtime/frame/coordinator.cpp
  cyberverse/runtime/frame/detail/parallel_execution.cpp
  cyberverse/runtime/frame/detail/serial_execution.cpp
  cyberverse/runtime/frame/logic_pacer.cpp
  cyberverse/runtime/frame/time_domain.cpp
  cyberverse/runtime/frame/time_domain_tree.cpp
  cyberverse/runtime/fence.cpp
  cyberverse/runtime/frame/fixed_step_scheduler.cpp
  cyberverse/runtime/frame/render_pacer.cpp
  cyberverse/runtime/frame/time_budget.cpp
  cyberverse/runtime/frame/stats.cpp
  cyberverse/runtime/execution/error.cpp
  cyberverse/runtime/execution/scheduler.cpp
  cyberverse/runtime/execution/detail/scheduler_impl.cpp
  cyberverse/runtime/execution/detail/scope_registry.cpp
  cyberverse/runtime/execution/detail/scope_state.cpp
  cyberverse/runtime/execution/task_scope.cpp
  cyberverse/runtime/logic_module.cpp
  cyberverse/runtime/logic_runtime.cpp
  cyberverse/runtime/this_thread.cpp
)

target_sources(cyberverse_runtime_static_lib PUBLIC ${HEADER_FILES})
target_sources(cyberverse_runtime_static_lib PRIVATE ${SOURCE_FILES})

target_compile_features(cyberverse_runtime_static_lib PUBLIC cxx_std_23)

find_package(Threads REQUIRED)
target_link_libraries(cyberverse_runtime_static_lib PUBLIC Threads::Threads STDEXEC::stdexec)
