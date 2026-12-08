include_guard(GLOBAL)

# Resolve the NVIDIA stdexec (std::execution) dependency.
#
# Resolution order:
#   1. an existing STDEXEC::stdexec target from the parent project;
#   2. an installed stdexec CMake package;
#   3. a source tree named by CYBERVERSE_STDEXEC_DIR or the sibling ../stdexec;
#   4. a shallow FetchContent clone of the tagged public repository.
function(resolve_engine_dep_stdexec)
  if(TARGET STDEXEC::stdexec)
    return()
  endif()

  # A system or package-manager installation can provide the target directly.
  find_package(stdexec CONFIG QUIET)
  if(TARGET STDEXEC::stdexec)
    message(STATUS "cyberverse_runtime: using installed stdexec")
    return()
  endif()

  set(STDEXEC_BUILD_TESTS OFF CACHE BOOL "Build stdexec tests" FORCE)
  set(STDEXEC_BUILD_EXAMPLES OFF CACHE BOOL "Build stdexec examples" FORCE)
  set(STDEXEC_BUILD_DOCS OFF CACHE BOOL "Build stdexec documentation" FORCE)
  set(STDEXEC_BUILD_MODULES OFF CACHE BOOL "Build stdexec C++ modules" FORCE)
  set(STDEXEC_INSTALL OFF CACHE BOOL "Install stdexec" FORCE)

  set(_dir "${CYBERVERSE_STDEXEC_DIR}")
  if(NOT _dir AND DEFINED ENV{CYBERVERSE_STDEXEC_DIR})
    set(_dir "$ENV{CYBERVERSE_STDEXEC_DIR}")
  endif()
  if(NOT _dir)
    set(_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../stdexec")
  endif()
  get_filename_component(_dir "${_dir}" ABSOLUTE)

  if(_dir AND EXISTS "${_dir}/CMakeLists.txt")
    message(STATUS "cyberverse_runtime: using stdexec source ${_dir}")
    add_subdirectory("${_dir}" "${CMAKE_BINARY_DIR}/_deps/stdexec_build")
  else()
    include(FetchContent)
    FetchContent_Declare(
      stdexec
      GIT_REPOSITORY https://github.com/NVIDIA/stdexec.git
      GIT_TAG v0.11.0
      GIT_SHALLOW TRUE
    )
    message(STATUS "cyberverse_runtime: fetching stdexec v0.11.0")
    FetchContent_MakeAvailable(stdexec)
  endif()

  if(NOT TARGET STDEXEC::stdexec)
    message(FATAL_ERROR
      "cyberverse_runtime: cannot resolve STDEXEC::stdexec. Set "
      "CYBERVERSE_STDEXEC_DIR to the stdexec source tree, provide an installed "
      "stdexec package, or allow FetchContent to clone it.")
  endif()
endfunction()
