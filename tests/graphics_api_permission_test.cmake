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

if(NOT DEFINED COMPILER)
    message(FATAL_ERROR "COMPILER is required")
endif()

set(public_probe "${CMAKE_CURRENT_BINARY_DIR}/graphics_public_probe.cpp")
file(WRITE "${public_probe}"
     "#include \"mikudancestudio/graphics.hpp\"\nint main() { return 0; }\n")
execute_process(
    COMMAND "${COMPILER}" -std=c++17 -I "${INCLUDE_DIR}" -fsyntax-only "${public_probe}"
    RESULT_VARIABLE public_result
    OUTPUT_QUIET
    ERROR_QUIET)
if(NOT public_result EQUAL 0)
    message(FATAL_ERROR "public graphics.hpp probe failed to compile")
endif()

foreach(internal_header
        graphics_runtime.hpp
        graphics_context.hpp
        frame_compiler.hpp
        scene_frame_internal.hpp
        resource_registry.hpp
        rhi.hpp
        rhi_scene_renderer.hpp
        rhi_frame_passes.hpp)
    set(internal_probe "${CMAKE_CURRENT_BINARY_DIR}/probe_${internal_header}.cpp")
    file(WRITE "${internal_probe}"
         "#include \"${internal_header}\"\nint main() { return 0; }\n")
    execute_process(
        COMMAND "${COMPILER}" -std=c++17 -I "${INCLUDE_DIR}" -fsyntax-only "${internal_probe}"
        RESULT_VARIABLE internal_result
        OUTPUT_QUIET
        ERROR_QUIET)
    if(internal_result EQUAL 0)
        message(FATAL_ERROR
            "internal ${internal_header} is reachable from public includes")
    endif()
endforeach()

message(STATUS "graphics public headers are compile-isolated from internal runtime")
