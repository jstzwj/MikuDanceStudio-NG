cmake_minimum_required(VERSION 3.21)
project(MikuDanceStudioPortableEditor LANGUAGES CXX)
include(CTest)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(MDS_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
# M7 private RHI includes for internal targets only.
include_directories("${MDS_SOURCE}/src/render/rhi/include")
include_directories("${MDS_SOURCE}/src/render/rhi/include/mikudancestudio")
set(MIKUDANCESTUDIO_FORMATS_ONLY ON)
set(MIKUDANCESTUDIO_RHI_D3D9 OFF)
if(ANDROID)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()
option(MDS_EDITOR_QT "Build the Qt editor" ON)
option(MDS_RELEASE_SYMBOLS "Generate debug symbols for optimized release builds" "$ENV{MDS_RELEASE_SYMBOLS}")
if(MDS_RELEASE_SYMBOLS)
    if(MSVC)
        add_compile_options("$<$<CONFIG:Release>:/Z7>")
    else()
        add_compile_options("$<$<CONFIG:Release>:-g1>")
    endif()
endif()
option(MIKUDANCESTUDIO_RHI_VULKAN "Build Vulkan renderer" ON)
option(MIKUDANCESTUDIO_RHI_METAL "Build native macOS Metal renderer" ${APPLE})
add_subdirectory("${MDS_SOURCE}" production)
add_subdirectory("${MDS_SOURCE}/cmake/cpu-simulation-tests" cpu)
include("${MDS_SOURCE}/cmake/EditorCore.cmake")
mds_add_editor_core()
# Scene-open benchmark for the editor's PMM/accessory load path.
add_executable(mds_open_bench "${MDS_SOURCE}/tools/editor_open_bench.cpp")
target_link_libraries(mds_open_bench PRIVATE mikudancestudio_editor_core)
if(BUILD_TESTING AND TARGET mikudancestudio_scene_render)
    add_executable(mme_ray_scene_test EXCLUDE_FROM_ALL "${MDS_SOURCE}/tests/mme_ray_scene_test.cpp"
        "${MDS_SOURCE}/tests/ray_material_probe.cpp")
    target_link_libraries(mme_ray_scene_test PRIVATE mikudancestudio_editor_core mikudancestudio_scene_render)
endif()

# Portable CPU path tracer (reference implementation of the Unity
# RayTracing-unity shading model; see docs/RAY_TRACING_PATH_TRACER.md).
if(TARGET mikudancestudio_editor_core AND TARGET mikudancestudio_scene_render)
    add_executable(mds_rt_render "${MDS_SOURCE}/tools/rt_render.cpp")
    target_link_libraries(mds_rt_render PRIVATE mikudancestudio_rt_scene
        mikudancestudio_editor_core mikudancestudio_scene_render
        mikudancestudio_ray_scene_passes)
    add_executable(mds_rt_examples "${MDS_SOURCE}/tools/rt_examples.cpp")
    target_link_libraries(mds_rt_examples PRIVATE mikudancestudio_editor_core
        mikudancestudio_scene_render mikudancestudio_ray_scene_passes)
endif()
if(BUILD_TESTING)
    add_executable(rt_gpu_reference_test "${MDS_SOURCE}/tests/rt_gpu_reference_test.cpp")
    target_link_libraries(rt_gpu_reference_test PRIVATE mikudancestudio_rt_scene mikudancestudio_ray_scene_passes)
    target_compile_definitions(rt_gpu_reference_test PRIVATE
        $<$<STREQUAL:${MDS_RT_SPECTRAL_MODE},RGB>:MDS_EXPECT_RGB>
        $<$<STREQUAL:${MDS_RT_SPECTRAL_MODE},HERO>:MDS_EXPECT_HERO>)
    # Run the small HDR contract check in CTest, keeping the full hardware
    # acceptance suite available through rt_gpu_reference_test <backend>.
    if(WIN32 OR MIKUDANCESTUDIO_RHI_VULKAN)
        if(WIN32)
            add_test(NAME rt_hdr_parity COMMAND rt_gpu_reference_test dx12 --hdr-only)
        else()
            add_test(NAME rt_hdr_parity COMMAND rt_gpu_reference_test lavapipe --hdr-only)
        endif()
        set_tests_properties(rt_hdr_parity PROPERTIES LABELS "graphics;rt;HDR"
            SKIP_RETURN_CODE 77 RUN_SERIAL TRUE TIMEOUT 180)
    endif()
    add_executable(rt_path_tracer_test "${MDS_SOURCE}/tests/rt_path_tracer_test.cpp")
    target_link_libraries(rt_path_tracer_test PRIVATE mikudancestudio_rt_scene)
    add_test(NAME rt_path_tracer COMMAND rt_path_tracer_test)
    set_tests_properties(rt_path_tracer PROPERTIES LABELS "cpu;rt" TIMEOUT 180)
    add_executable(rt_shading_normal_test "${MDS_SOURCE}/tests/rt_shading_normal_test.cpp")
    target_link_libraries(rt_shading_normal_test PRIVATE mikudancestudio_rt_scene)
    add_test(NAME rt_shading_normal COMMAND rt_shading_normal_test)
    set_tests_properties(rt_shading_normal PROPERTIES LABELS "cpu;rt" TIMEOUT 180)
    # Camera sample sequence: digital nets, per-pixel decorrelation, determinism.
    add_executable(rt_sampler_test "${MDS_SOURCE}/tests/rt_sampler_test.cpp")
    add_test(NAME rt_sampler COMMAND rt_sampler_test)
    set_tests_properties(rt_sampler PROPERTIES LABELS "cpu;rt" TIMEOUT 60)
    if(WIN32 AND TARGET mds_rt_render)
        # End-to-end: PMM -> editor scene pipeline -> CPU path tracer -> PNG.
        add_test(NAME rt_render_example
            COMMAND mds_rt_render "${MDS_SOURCE}/Example/RayTracing/03_cornell_box.pmm"
                    "${CMAKE_BINARY_DIR}/rt_render_example.png"
                    --width 96 --height 54 --samples 4)
        set_tests_properties(rt_render_example PROPERTIES
            LABELS "graphics;rt;example" TIMEOUT 300
            WORKING_DIRECTORY "${MDS_SOURCE}")
    endif()
    if(TARGET mikudancestudio_graphics AND TARGET mikudancestudio_ray_scene_passes)
        add_executable(graphics_pm_rt_path_test
            "${MDS_SOURCE}/tests/graphics_pm_rt_path_test.cpp")
        target_link_libraries(graphics_pm_rt_path_test PRIVATE mikudancestudio_graphics
            mikudancestudio_ray_scene_passes mikudancestudio_rhi
            mikudancestudio_rt_scene)
        add_test(NAME graphics_pm_rt_path COMMAND graphics_pm_rt_path_test)
        set_tests_properties(graphics_pm_rt_path PROPERTIES
            LABELS "graphics;rt;lavapipe" SKIP_RETURN_CODE 77 TIMEOUT 600)
    endif()
endif()
if(MDS_EDITOR_QT)
    include("${MDS_SOURCE}/cmake/QtEditor.cmake")
    mds_add_qt_editor()
endif()

