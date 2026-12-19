if(NOT DEFINED INCLUDE_DIR)
    message(FATAL_ERROR "INCLUDE_DIR is required")
endif()

file(GLOB_RECURSE public_headers
    "${INCLUDE_DIR}/mikudancestudio/graphics/*.hpp")
list(APPEND public_headers "${INCLUDE_DIR}/mikudancestudio/graphics.hpp")
list(APPEND public_headers "${INCLUDE_DIR}/mikudancestudio/graphics_host.hpp")
list(APPEND public_headers "${INCLUDE_DIR}/mikudancestudio/graphics_scene.hpp")

set(forbidden
    "mikudancestudio/rhi"
    "rhi::"
    "mikudancestudio/scene_runtime"
    "mikudancestudio/scene_frame_producer"
    "mikudancestudio/graphics_runtime"
    "#include <d3d"
    "#include <vulkan"
    "#include <Metal"
    "#include <windows.h")

foreach(header IN LISTS public_headers)
    file(READ "${header}" content)
    foreach(token IN LISTS forbidden)
        string(FIND "${content}" "${token}" position)
        if(position GREATER -1)
            message(FATAL_ERROR
                "public graphics header ${header} contains forbidden token: ${token}")
        endif()
    endforeach()
endforeach()

# The compile probes use a throwaway CMake project with the host generator
# instead of invoking the compiler directly. That keeps the check valid for
# every toolchain: MSVC has no `-fsyntax-only`, and its standard include paths
# only exist inside the generator environment.
if(NOT DEFINED WORK_DIR OR NOT DEFINED GENERATOR)
    message(FATAL_ERROR "WORK_DIR and GENERATOR are required")
endif()

set(probe_source "${WORK_DIR}/source")
set(probe_build "${WORK_DIR}/build")
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${probe_source}")

set(internal_headers
    graphics_runtime.hpp
    graphics_context.hpp
    frame_compiler.hpp
    scene_frame_internal.hpp
    resource_registry.hpp
    rhi.hpp
    rhi_scene_renderer.hpp
    rhi_frame_passes.hpp)

file(WRITE "${probe_source}/public_probe.cpp"
     "#include \"mikudancestudio/graphics.hpp\"\nint main() { return 0; }\n")
set(probe_targets public_probe)
set(probe_index 0)
foreach(header IN LISTS internal_headers)
    math(EXPR probe_index "${probe_index} + 1")
    file(WRITE "${probe_source}/internal_probe_${probe_index}.cpp"
         "#include \"${header}\"\nint main() { return 0; }\n")
    list(APPEND probe_targets internal_probe_${probe_index})
endforeach()

set(probe_project "cmake_minimum_required(VERSION 3.21)\n")
string(APPEND probe_project "project(GraphicsPermissionProbe LANGUAGES CXX)\n")
string(APPEND probe_project "set(CMAKE_CXX_STANDARD 17)\n")
string(APPEND probe_project "set(CMAKE_CXX_STANDARD_REQUIRED ON)\n")
foreach(target IN LISTS probe_targets)
    string(APPEND probe_project
        "add_library(${target} OBJECT ${target}.cpp)\n"
        "target_include_directories(${target} PRIVATE \"${INCLUDE_DIR}\")\n")
endforeach()
file(WRITE "${probe_source}/CMakeLists.txt" "${probe_project}")

set(configure_command "${CMAKE_COMMAND}" -S "${probe_source}" -B "${probe_build}" -G "${GENERATOR}")
if(DEFINED PLATFORM AND NOT PLATFORM STREQUAL "")
    list(APPEND configure_command -A "${PLATFORM}")
endif()
if(DEFINED COMPILER AND NOT COMPILER STREQUAL "" AND NOT COMPILER_ID STREQUAL "MSVC")
    list(APPEND configure_command "-DCMAKE_CXX_COMPILER=${COMPILER}")
endif()
execute_process(
    COMMAND ${configure_command}
    RESULT_VARIABLE configure_result
    OUTPUT_QUIET
    ERROR_QUIET)
if(NOT configure_result EQUAL 0)
    message(FATAL_ERROR "graphics permission probe project failed to configure")
endif()

function(mds_build_probe target result)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" --build "${probe_build}" --target "${target}"
        RESULT_VARIABLE code
        OUTPUT_QUIET
        ERROR_QUIET)
    set(${result} "${code}" PARENT_SCOPE)
endfunction()

mds_build_probe(public_probe public_result)
if(NOT public_result EQUAL 0)
    message(FATAL_ERROR "public graphics.hpp probe failed to compile")
endif()

set(probe_index 0)
foreach(header IN LISTS internal_headers)
    math(EXPR probe_index "${probe_index} + 1")
    set(target "internal_probe_${probe_index}")
    mds_build_probe("${target}" internal_result)
    if(internal_result EQUAL 0)
        message(FATAL_ERROR "internal ${header} is reachable from public includes")
    endif()
endforeach()

message(STATUS "graphics public headers are compile-isolated from internal runtime")
