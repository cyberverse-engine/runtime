include_guard(GLOBAL)
include(FetchContent)

# Resolve the DiligentEngine targets used by runtime. Idempotent.
function(resolve_engine_dep_runtime_diligent)
  if(TARGET cyberverse::runtime::diligent)
    return()
  endif()

  if(NOT TARGET Diligent-GraphicsEngineVk-static AND NOT TARGET Diligent-GraphicsEngineD3D12-static)
    if(TARGET Diligent-GraphicsEngine)
      message(FATAL_ERROR
        "DiligentEngine is already configured without a supported backend. "
        "runtime requires Diligent-GraphicsEngineVk-static or "
        "Diligent-GraphicsEngineD3D12-static.")
    endif()

    set(DILIGENT_BUILD_TOOLS OFF CACHE BOOL "Build DiligentTools" FORCE)
    set(DILIGENT_BUILD_FX OFF CACHE BOOL "Build DiligentFX" FORCE)
    set(DILIGENT_BUILD_SAMPLES OFF CACHE BOOL "Build DiligentSamples" FORCE)
    set(DILIGENT_BUILD_TESTS OFF CACHE BOOL "Build Diligent tests" FORCE)
    set(DILIGENT_BUILD_DOCS OFF CACHE BOOL "Build Diligent docs" FORCE)
    set(DILIGENT_NO_ARCHIVER ON CACHE BOOL "Disable the Diligent archiver" FORCE)
    set(DILIGENT_NO_SUPER_RESOLUTION ON CACHE BOOL "Disable Diligent super resolution" FORCE)
    set(DILIGENT_NO_OPENGL ON CACHE BOOL "Disable the OpenGL backend" FORCE)
    set(DILIGENT_NO_DIRECT3D11 ON CACHE BOOL "Disable the Direct3D11 backend" FORCE)
    set(DILIGENT_NO_METAL ON CACHE BOOL "Disable the native Metal backend" FORCE)
    set(DILIGENT_NO_WEBGPU ON CACHE BOOL "Disable the WebGPU backend" FORCE)

    set(_diligent_dir "${CYBERVERSE_DILIGENT_DIR}")

    if(NOT _diligent_dir AND DEFINED ENV{CYBERVERSE_DILIGENT_DIR})
      set(_diligent_dir "$ENV{CYBERVERSE_DILIGENT_DIR}")
    endif()

    if(NOT _diligent_dir)
      set(_candidates
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../DiligentEngine"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../DiligentGraphics/DiligentEngine"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../../DiligentGraphics/DiligentEngine"
      )
      foreach(_candidate IN LISTS _candidates)
        if(EXISTS "${_candidate}/CMakeLists.txt")
          set(_diligent_dir "${_candidate}")
          break()
        endif()
      endforeach()
    endif()

    if(_diligent_dir)
      get_filename_component(_diligent_dir "${_diligent_dir}" ABSOLUTE)
    endif()

    if(_diligent_dir AND EXISTS "${_diligent_dir}/CMakeLists.txt")
      message(STATUS "DiligentEngine: resolved from local source ${_diligent_dir}")
      add_subdirectory(
        "${_diligent_dir}"
        "${CMAKE_BINARY_DIR}/_deps/diligent_build"
        EXCLUDE_FROM_ALL
      )
    else()
      set(
        CYBERVERSE_DILIGENT_GIT_REPOSITORY
        "https://github.com/DiligentGraphics/DiligentEngine.git"
        CACHE STRING "Git repository used to fetch DiligentEngine"
      )
      set(
        CYBERVERSE_DILIGENT_GIT_TAG
        "API256015"
        CACHE STRING "Git tag, branch, or commit used to fetch DiligentEngine"
      )
      option(CYBERVERSE_DILIGENT_GIT_SHALLOW "Use a shallow clone when fetching DiligentEngine" ON)

      message(STATUS "DiligentEngine: fetching ${CYBERVERSE_DILIGENT_GIT_REPOSITORY}")
      FetchContent_Declare(
        cyberverse_diligent
        GIT_REPOSITORY "${CYBERVERSE_DILIGENT_GIT_REPOSITORY}"
        GIT_TAG "${CYBERVERSE_DILIGENT_GIT_TAG}"
        GIT_SHALLOW "${CYBERVERSE_DILIGENT_GIT_SHALLOW}"
      )
      FetchContent_MakeAvailable(cyberverse_diligent)
    endif()
  endif()

  set(_backends)
  set(_definitions)

  if(TARGET Diligent-GraphicsEngineVk-static)
    list(APPEND _backends Diligent-GraphicsEngineVk-static)
    list(APPEND _definitions CYBERVERSE_RUNTIME_DILIGENT_VULKAN=1)
  endif()

  if(TARGET Diligent-GraphicsEngineD3D12-static)
    list(APPEND _backends Diligent-GraphicsEngineD3D12-static)
    list(APPEND _definitions CYBERVERSE_RUNTIME_DILIGENT_D3D12=1)
  endif()

  if(NOT _backends)
    message(FATAL_ERROR
      "DiligentEngine: neither Diligent-GraphicsEngineVk-static nor "
      "Diligent-GraphicsEngineD3D12-static is available. Provide "
      "CYBERVERSE_DILIGENT_DIR or enable a backend.")
  endif()

  if(NOT TARGET cyberverse_runtime_diligent)
    add_library(cyberverse_runtime_diligent INTERFACE)
    add_library(cyberverse::runtime::diligent ALIAS cyberverse_runtime_diligent)
    target_link_libraries(cyberverse_runtime_diligent INTERFACE ${_backends})
    if(TARGET Diligent-GraphicsAccessories)
      target_link_libraries(cyberverse_runtime_diligent INTERFACE Diligent-GraphicsAccessories)
    endif()
    target_compile_definitions(cyberverse_runtime_diligent INTERFACE ${_definitions})
  endif()
endfunction()
