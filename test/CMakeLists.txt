cmake_minimum_required(VERSION 4.0.0)

include(FetchContent)

FetchContent_Declare(
  Catch2
  GIT_REPOSITORY https://github.com/catchorg/Catch2.git
  GIT_TAG v3.5.2
  GIT_SHALLOW ON
)
FetchContent_MakeAvailable(Catch2)

add_executable(
  cyberverse_runtime_tests
  atomic_shared_ptr_test.cpp
  cooperative_task_test.cpp
  execution_test.cpp
  execution_when_all_test.cpp
  handle_test.cpp
  scheduler_test.cpp
  scope_handle_test.cpp
  task_scope_strand_test.cpp
  task_scope_test.cpp
  strand_test.cpp
  fence_test.cpp
  bridge_test.cpp
  coordinator_test.cpp
  fixed_step_scheduler_test.cpp
  stats_test.cpp
  logic_pacer_test.cpp
  logic_runtime_test.cpp
  render_pacer_test.cpp
  stage_timing_test.cpp
  task_queue_test.cpp
  this_thread_test.cpp
  time_budget_test.cpp
  time_domain_test.cpp
  time_domain_tree_test.cpp
  time_source_test.cpp
)

target_link_libraries(
  cyberverse_runtime_tests
  PRIVATE
  cyberverse::runtime::static_lib
  Catch2::Catch2WithMain
)

list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
include(Catch)
catch_discover_tests(cyberverse_runtime_tests)
