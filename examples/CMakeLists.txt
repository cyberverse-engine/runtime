cmake_minimum_required(VERSION 4.0.0)

add_executable(cyberverse_runtime_execution_handle execution_handle.cpp)

target_link_libraries(
  cyberverse_runtime_execution_handle
  PRIVATE
  cyberverse::runtime::static_lib
)

add_executable(cyberverse_runtime_execution_scope_handle execution_scope_handle.cpp)

target_link_libraries(
  cyberverse_runtime_execution_scope_handle
  PRIVATE
  cyberverse::runtime::static_lib
)

add_executable(cyberverse_runtime_execution_strand execution_strand.cpp)

target_link_libraries(
  cyberverse_runtime_execution_strand
  PRIVATE
  cyberverse::runtime::static_lib
)
