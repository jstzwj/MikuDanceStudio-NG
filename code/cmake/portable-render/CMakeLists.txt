cmake_minimum_required(VERSION 3.21)
project(MikuDanceStudioPortableRender LANGUAGES CXX)
include(CTest)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(MDS_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
# M7 private RHI includes for the CPU and presentation targets built below.
include_directories("${MDS_SOURCE}/src/render/rhi/include")
include_directories("${MDS_SOURCE}/src/render/rhi/include/mikudancestudio")
include_directories("${MDS_SOURCE}/tests/support")
set(MIKUDANCESTUDIO_FORMATS_ONLY ON)
set(MIKUDANCESTUDIO_RHI_D3D9 OFF)
option(MIKUDANCESTUDIO_RHI_VULKAN "Build Vulkan regression coverage" ON)
option(MIKUDANCESTUDIO_RHI_METAL "Build native Metal regression coverage" ${APPLE})
add_subdirectory("${MDS_SOURCE}/.." production)
add_subdirectory("${MDS_SOURCE}/cmake/cpu-simulation-tests" cpu)

set(MDS_P3_DRIVER hardware CACHE STRING "hardware or software (explicit acceptance host)")
if(MIKUDANCESTUDIO_RHI_VULKAN)
foreach(test IN ITEMS generic_shader post_process mrt_hdr render_mips multipass_gpu)
    add_test(NAME p3_${test} COMMAND rhi_${test}_test vulkan-${MDS_P3_DRIVER})
    set_tests_properties(p3_${test} PROPERTIES LABELS "p3;offscreen" TIMEOUT 120 RUN_SERIAL TRUE)
endforeach()
add_test(NAME p3_frame_budget COMMAND rhi_frame_budget_test vulkan)
set_tests_properties(p3_frame_budget PROPERTIES LABELS "p3;offscreen" TIMEOUT 120 RUN_SERIAL TRUE
    ENVIRONMENT "MDS_GPU_DRIVER=${MDS_P3_DRIVER}")
add_test(NAME p3_resources COMMAND rhi_vulkan_test resources-${MDS_P3_DRIVER})
set_tests_properties(p3_resources PROPERTIES LABELS "p3;offscreen" TIMEOUT 120)
endif()
if(MIKUDANCESTUDIO_RHI_METAL)
    add_executable(rhi_metal_resources_test "${MDS_SOURCE}/tests/unit/rhi/rhi_metal_resources_test.cpp")
    target_link_libraries(rhi_metal_resources_test PRIVATE mikudancestudio_rhi)
    add_test(NAME metal_resources COMMAND rhi_metal_resources_test)
    set_tests_properties(metal_resources PROPERTIES LABELS "metal;offscreen" TIMEOUT 120)
    foreach(test IN ITEMS generic_shader frame_budget post_process mrt_hdr render_mips multipass_gpu dynamic_buffer)
        add_test(NAME metal_${test} COMMAND rhi_${test}_test metal)
        set_tests_properties(metal_${test} PROPERTIES LABELS "metal;offscreen" TIMEOUT 240 RUN_SERIAL TRUE)
    endforeach()
    add_test(NAME metal_cpu_scenes COMMAND ${Python3_EXECUTABLE}
        "${MDS_SOURCE}/tools/analyze/check_render_scenes.py" --program $<TARGET_FILE:mds_render_cli>
        --assets "${MDS_SOURCE}/../res/assets" --output "${CMAKE_CURRENT_BINARY_DIR}/metal-scenes"
        --backend metal --driver hardware)
    set_tests_properties(metal_cpu_scenes PROPERTIES LABELS "metal;offscreen" TIMEOUT 240 RUN_SERIAL TRUE)
endif()
add_executable(shader_compiler_test "${MDS_SOURCE}/tests/unit/graphics/shader_compiler_test.cpp")
target_link_libraries(shader_compiler_test PRIVATE mikudancestudio_rhi)
add_test(NAME p3_shader_compiler COMMAND shader_compiler_test)
set_tests_properties(p3_shader_compiler PROPERTIES LABELS "p3;headless" TIMEOUT 120)
add_test(NAME p3_cpu_scene_render COMMAND ${Python3_EXECUTABLE}
    "${MDS_SOURCE}/tools/analyze/check_render_scenes.py" --program $<TARGET_FILE:mds_render_cli>
    --assets "${MDS_SOURCE}/../res/assets" --output "${CMAKE_CURRENT_BINARY_DIR}/scene-evidence"
    --driver ${MDS_P3_DRIVER})
set_tests_properties(p3_cpu_scene_render PROPERTIES LABELS "p3;offscreen" TIMEOUT 240 RUN_SERIAL TRUE)
add_executable(scene_frame_producer_test "${MDS_SOURCE}/tests/unit/scene/scene_frame_producer_test.cpp")
target_link_libraries(scene_frame_producer_test PRIVATE mikudancestudio_scene_render)
add_test(NAME p3_scene_frame_contract COMMAND ${Python3_EXECUTABLE}
    "${MDS_SOURCE}/tests/scripts/test_runtime_cpu_scene.py" --passes $<TARGET_FILE:scene_frame_producer_test>
    --assets "${MDS_SOURCE}/../res/assets")
set_tests_properties(p3_scene_frame_contract PROPERTIES LABELS "p3;headless" TIMEOUT 120)
if(MIKUDANCESTUDIO_RHI_VULKAN)
add_executable(portable_presentation_test "${MDS_SOURCE}/tests/unit/graphics/portable_presentation_test.cpp")
target_include_directories(portable_presentation_test PRIVATE "${MDS_SOURCE}/tests")
target_link_libraries(portable_presentation_test PRIVATE mikudancestudio_scene_render)
if(APPLE)
    enable_language(OBJCXX)
    target_sources(portable_presentation_test PRIVATE "${MDS_SOURCE}/tests/support/native_surface_host.mm")
    set_target_properties(portable_presentation_test PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED YES)
    target_compile_options(portable_presentation_test PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    target_link_libraries(portable_presentation_test PRIVATE "-framework Cocoa" "-framework QuartzCore")
elseif(WIN32)
    target_sources(portable_presentation_test PRIVATE "${MDS_SOURCE}/tests/support/native_surface_host.cpp")
    target_link_libraries(portable_presentation_test PRIVATE user32)
else()
    enable_language(C)
    find_program(MDS_WAYLAND_SCANNER wayland-scanner REQUIRED)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(MDS_XCB REQUIRED IMPORTED_TARGET xcb)
    pkg_check_modules(MDS_WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
    pkg_get_variable(MDS_PROTOCOLS wayland-protocols pkgdatadir)
    set(protocol "${MDS_PROTOCOLS}/stable/xdg-shell/xdg-shell.xml")
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h" "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c"
        COMMAND "${MDS_WAYLAND_SCANNER}" client-header "${protocol}" "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h"
        COMMAND "${MDS_WAYLAND_SCANNER}" private-code "${protocol}" "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c"
        DEPENDS "${protocol}" VERBATIM)
    target_sources(portable_presentation_test PRIVATE "${MDS_SOURCE}/tests/support/native_surface_host.cpp"
        "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-protocol.c" "${CMAKE_CURRENT_BINARY_DIR}/xdg-shell-client-protocol.h")
    target_include_directories(portable_presentation_test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(portable_presentation_test PRIVATE PkgConfig::MDS_XCB PkgConfig::MDS_WAYLAND)
endif()
# Linux runs these explicitly under an isolated X server / Wayland compositor.
if(NOT UNIX OR APPLE)
    add_test(NAME p3_performance COMMAND portable_presentation_test benchmark-${MDS_P3_DRIVER}
        "${CMAKE_CURRENT_BINARY_DIR}/p3-performance.json")
    set_tests_properties(p3_performance PROPERTIES LABELS "p3;presentation;performance" TIMEOUT 240 RUN_SERIAL TRUE)
    add_test(NAME p3_presentation COMMAND portable_presentation_test ${MDS_P3_DRIVER})
    set_tests_properties(p3_presentation PROPERTIES LABELS "p3;presentation" TIMEOUT 120 RUN_SERIAL TRUE)
    add_test(NAME p3_scene_presentation COMMAND ${Python3_EXECUTABLE}
        "${MDS_SOURCE}/tests/scripts/test_runtime_cpu_scene.py" --passes $<TARGET_FILE:portable_presentation_test>
        --assets "${MDS_SOURCE}/../res/assets")
    set_tests_properties(p3_scene_presentation PROPERTIES LABELS "p3;presentation" TIMEOUT 120 RUN_SERIAL TRUE)
endif()

endif() # Vulkan-specific presentation acceptance
