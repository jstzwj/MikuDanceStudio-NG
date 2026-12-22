cmake_minimum_required(VERSION 3.21)
project(MikuDanceStudioPortableEditor LANGUAGES CXX)
include(CTest)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(MDS_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
include("${MDS_SOURCE}/cmake/MsvcShowIncludes.cmake")
# M7 private RHI includes for internal targets only.
include_directories("${MDS_SOURCE}/src/render/rhi/include")
include_directories("${MDS_SOURCE}/src/render/rhi/include/mikudancestudio")
include_directories("${MDS_SOURCE}/tests/support")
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
add_subdirectory("${MDS_SOURCE}/.." production)
add_subdirectory("${MDS_SOURCE}/cmake/cpu-simulation-tests" cpu)
include("${MDS_SOURCE}/cmake/EditorCore.cmake")
mds_add_editor_core()
# Scene-open benchmark for the editor's PMM/accessory load path.
add_executable(mds_open_bench "${MDS_SOURCE}/tools/programs/editor_open_bench.cpp")
target_link_libraries(mds_open_bench PRIVATE mikudancestudio_editor_core)
if(BUILD_TESTING AND TARGET mikudancestudio_scene_render)
    add_executable(mme_ray_scene_test EXCLUDE_FROM_ALL "${MDS_SOURCE}/tests/unit/mme/mme_ray_scene_test.cpp"
        "${MDS_SOURCE}/tests/support/ray_material_probe.cpp")
    target_link_libraries(mme_ray_scene_test PRIVATE mikudancestudio_editor_core mikudancestudio_scene_render)
endif()

# Portable CPU path tracer (reference implementation of the Unity
# RayTracing-unity shading model; see docs/ray/RAY_TRACING_PATH_TRACER.md).
if(TARGET mikudancestudio_editor_core AND TARGET mikudancestudio_scene_render)
    add_executable(mds_rt_render "${MDS_SOURCE}/tools/programs/rt_render.cpp")
    target_link_libraries(mds_rt_render PRIVATE mikudancestudio_rt_scene
        mikudancestudio_editor_core mikudancestudio_scene_render
        mikudancestudio_ray_scene_passes)
    add_executable(mds_rt_examples "${MDS_SOURCE}/tools/programs/rt_examples.cpp")
    target_link_libraries(mds_rt_examples PRIVATE mikudancestudio_editor_core
        mikudancestudio_scene_render mikudancestudio_ray_scene_passes)
    add_executable(scheme3_cornell "${MDS_SOURCE}/tools/programs/scheme3_cornell.cpp")
    target_link_libraries(scheme3_cornell PRIVATE mikudancestudio_graphics
        mikudancestudio_ray_scene_passes mikudancestudio_rhi)
    if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D12)
        add_executable(rt_preview_ab "${MDS_SOURCE}/tools/programs/rt_preview_ab.cpp")
        target_link_libraries(rt_preview_ab PRIVATE mikudancestudio_editor_core
            mikudancestudio_scene_render mikudancestudio_ray_scene_passes
            mikudancestudio_rt_scene)
    endif()
    # P0 of docs/ray/SCHEME3_CPU_PARITY_PLAN.md: fixed-exposure CPU-vs-scheme-3
    # comparison with no preview clamp or denoise.
    add_executable(rt_parity_ab "${MDS_SOURCE}/tools/programs/rt_parity_ab.cpp")
    target_link_libraries(rt_parity_ab PRIVATE mikudancestudio_ray_scene_passes
        mikudancestudio_rt_scene mikudancestudio_rhi)
    target_compile_definitions(rt_parity_ab PRIVATE
        MDS_PARITY_SPECTRAL_MODE=${MDS_RT_SPECTRAL_MODE})
    # P0/P5 instrument of docs/ray/SCHEME3_CPU_PARITY_PLAN.md: the same probe suite
    # with the reference renderer compiled for MDS_RT_SPECTRAL_MODE=RGB, so the
    # spectral budget and the transport budget can be separated. The RGB archive
    # is listed first; both archives define the same rt:: symbols and a static
    # archive member is only pulled when a symbol is still unresolved.
    add_library(mikudancestudio_rt_scene_rgb STATIC
        "${MDS_SOURCE}/src/render/rt/rt_scene.cpp")
    target_include_directories(mikudancestudio_rt_scene_rgb PUBLIC
        "${MDS_SOURCE}/include")
    target_compile_definitions(mikudancestudio_rt_scene_rgb PRIVATE
        MDS_RT_SPECTRAL_MODE=MDS_RT_RGB)
    target_compile_features(mikudancestudio_rt_scene_rgb PUBLIC cxx_std_17)
    add_executable(rt_parity_ab_rgb "${MDS_SOURCE}/tools/programs/rt_parity_ab.cpp")
    target_link_libraries(rt_parity_ab_rgb PRIVATE mikudancestudio_rt_scene_rgb
        mikudancestudio_ray_scene_passes mikudancestudio_rt_scene
        mikudancestudio_rhi)
    target_compile_definitions(rt_parity_ab_rgb PRIVATE
        MDS_PARITY_SPECTRAL_MODE=MDS_RT_RGB)
    if(BUILD_TESTING)
        add_executable(rt_scheme_ab_test "${MDS_SOURCE}/tests/unit/rt/rt_scheme_ab_test.cpp")
        target_link_libraries(rt_scheme_ab_test PRIVATE mikudancestudio_editor_core
            mikudancestudio_scene_render mikudancestudio_ray_scene_passes
            mikudancestudio_rt_scene)
        add_test(NAME rt_scheme_ab COMMAND rt_scheme_ab_test)
        set_tests_properties(rt_scheme_ab PROPERTIES LABELS "gpu;rt;slow" TIMEOUT 600)
        if(WIN32 AND TARGET mikudancestudio_graphics AND TARGET mikudancestudio_ray_scene_passes)
            add_executable(rt_d3d11_photon_test
                "${MDS_SOURCE}/tests/unit/rt/rt_d3d11_photon_test.cpp")
            target_link_libraries(rt_d3d11_photon_test PRIVATE mikudancestudio_graphics
                mikudancestudio_ray_scene_passes mikudancestudio_rhi)
            add_test(NAME rt_d3d11_photon COMMAND rt_d3d11_photon_test)
            set_tests_properties(rt_d3d11_photon PROPERTIES
                LABELS "graphics;gpu;rt;d3d11" SKIP_RETURN_CODE 77 TIMEOUT 120
                RUN_SERIAL TRUE)
        endif()
        if(MIKUDANCESTUDIO_RHI_VULKAN AND NOT ANDROID)
            # Exercise the native traversal and force Compute BVH on software Vulkan.
            foreach(driver hardware software)
                add_test(NAME rt_preview_resident_vulkan_${driver}
                         COMMAND rt_scheme_ab_test --resident ${driver})
                set_tests_properties(rt_preview_resident_vulkan_${driver} PROPERTIES
                    LABELS "graphics;gpu;rt" SKIP_RETURN_CODE 77 TIMEOUT 180
                    ENVIRONMENT "MDS_RENDER_PATH=raytracing-gpu;MDS_RT_SCHEME3_PREVIEW=1;MDS_RT_PREVIEW_SAMPLES=2;MDS_RAY_CONFIG=;MDS_SCHEME3_SHARC=0")
            endforeach()
        endif()
        set(parity_emission_backends "")
        if(TARGET rt_preview_ab)
            add_test(NAME rt_preview_ab_scene
                     COMMAND rt_preview_ab "${MDS_SOURCE}/../res/examples/RayTracing/03_cornell_box.pmm" 160 96)
            set_tests_properties(rt_preview_ab_scene PROPERTIES
                ENVIRONMENT "MDS_PREVIEW_AB_CHECK=1;MDS_PREVIEW_AB_ADVANCES=2"
                WORKING_DIRECTORY "${MDS_SOURCE}/.."
                LABELS "gpu;slow")
            add_test(NAME rt_preview_camera_reuse
                     COMMAND rt_preview_ab --camera-reuse
                             "${MDS_SOURCE}/../res/examples/RayTracing/03_cornell_box.pmm" 160 96
                             "${MDS_SOURCE}/../res/examples/RayTracing/03_cornell_box_mainlight.ray.txt")
            set_tests_properties(rt_preview_camera_reuse PROPERTIES
                WORKING_DIRECTORY "${MDS_SOURCE}/.."
                LABELS "gpu;rt" TIMEOUT 180)
            list(APPEND parity_emission_backends dx12)
        endif()
        if(MIKUDANCESTUDIO_RHI_VULKAN AND NOT ANDROID)
            list(APPEND parity_emission_backends vulkan)
        endif()
        foreach(backend IN LISTS parity_emission_backends)
            foreach(probe metal_emission metal_emission_mixed)
                add_test(NAME rt_parity_ab_${probe}_${backend}
                         COMMAND rt_parity_ab --backend ${backend} --probe ${probe}
                                 --gate --samples 32)
                set_tests_properties(rt_parity_ab_${probe}_${backend} PROPERTIES
                    WORKING_DIRECTORY "${MDS_SOURCE}/.." LABELS "gpu;rt;parity" RUN_SERIAL TRUE TIMEOUT 180)
            endforeach()
        endforeach()
        # P0 parity baseline: records the CPU-vs-scheme-3 gap, never fails on a
        # transport difference (exit 2 = a probe could not be rendered).
        add_test(NAME rt_parity_ab_baseline COMMAND rt_parity_ab)
        set_tests_properties(rt_parity_ab_baseline PROPERTIES
            WORKING_DIRECTORY "${MDS_SOURCE}/.."
            LABELS "gpu;rt;parity" TIMEOUT 900)
        # P1 parity gate: exit 1 means a probe left its window. Exit 2 passes
        # through SKIP_RETURN_CODE so a host without a scheme-3 backend skips
        # instead of failing.
        add_test(NAME rt_parity_ab_gate COMMAND rt_parity_ab --gate --samples 32)
        set_tests_properties(rt_parity_ab_gate PROPERTIES
            WORKING_DIRECTORY "${MDS_SOURCE}/.."
            LABELS "gpu;rt;parity;slow" TIMEOUT 1800 SKIP_RETURN_CODE 2)
        # Fast subset covering every transport family (docs P0 acceptance item).
        # ~90 s here; the cost is dominated by one offscreen device per probe, not
        # by the renderers themselves.
        add_test(NAME rt_parity_ab_quick COMMAND rt_parity_ab --quick --gate --samples 8
                 --width 32 --height 24)
        set_tests_properties(rt_parity_ab_quick PROPERTIES
            WORKING_DIRECTORY "${MDS_SOURCE}/.."
            LABELS "gpu;rt;parity" TIMEOUT 300 SKIP_RETURN_CODE 2)
    endif()
endif()
if(BUILD_TESTING)
    add_executable(rt_gpu_reference_test "${MDS_SOURCE}/tests/unit/rt/rt_gpu_reference_test.cpp")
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
    # Synthetic HDR film and guide UAVs exercise SVGF without requiring ray query.
    if((WIN32 AND MIKUDANCESTUDIO_RHI_D3D12) OR MIKUDANCESTUDIO_RHI_VULKAN)
        set(svgf_fixture "${MDS_SOURCE}/tests/data/shaders/rt_preview_svgf_fixture.hlsl")
        set(svgf_fixture_hlsl "${CMAKE_CURRENT_BINARY_DIR}/rt_preview_svgf_fixture_hlsl.hpp")
        add_custom_command(OUTPUT "${svgf_fixture_hlsl}"
            COMMAND "${Python3_EXECUTABLE}" "${MDS_SOURCE}/tools/build/embed_hlsl.py"
                --output "${svgf_fixture_hlsl}" "rt_preview_svgf_fixture=${svgf_fixture}"
            DEPENDS "${svgf_fixture}" "${MDS_SOURCE}/tools/build/embed_hlsl.py" VERBATIM)
        add_executable(rt_preview_svgf_test "${MDS_SOURCE}/tests/unit/rt/rt_preview_svgf_test.cpp"
            "${svgf_fixture_hlsl}")
        target_include_directories(rt_preview_svgf_test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
        target_link_libraries(rt_preview_svgf_test PRIVATE mikudancestudio_ray_scene_passes)
        if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D12)
            add_test(NAME rt_preview_svgf COMMAND rt_preview_svgf_test dx12)
            set_tests_properties(rt_preview_svgf PROPERTIES LABELS "graphics;gpu;rt"
                SKIP_RETURN_CODE 77 TIMEOUT 60)
        endif()
        if(MIKUDANCESTUDIO_RHI_VULKAN)
            set(svgf_fixture_spv "${CMAKE_CURRENT_BINARY_DIR}/rt_preview_svgf_fixture.spv")
            set(svgf_fixture_spirv "${CMAKE_CURRENT_BINARY_DIR}/rt_preview_svgf_fixture_spirv.hpp")
            add_custom_command(OUTPUT "${svgf_fixture_spirv}"
                COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
                    -T cs_6_0 -E main -Ges -Gis -Fo "${svgf_fixture_spv}" "${svgf_fixture}"
                COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout "${svgf_fixture_spv}"
                COMMAND "${Python3_EXECUTABLE}" "${MDS_SOURCE}/tools/build/embed_spirv.py"
                    --output "${svgf_fixture_spirv}" "rt_preview_svgf_fixture=${svgf_fixture_spv}"
                DEPENDS "${svgf_fixture}" "${MDS_SOURCE}/tools/build/embed_spirv.py"
                BYPRODUCTS "${svgf_fixture_spv}" VERBATIM)
            target_sources(rt_preview_svgf_test PRIVATE "${svgf_fixture_spirv}")
            target_compile_definitions(rt_preview_svgf_test PRIVATE MDS_SVGF_FIXTURE_SPIRV=1)
            add_test(NAME rt_preview_svgf_vulkan COMMAND rt_preview_svgf_test vulkan)
            set_tests_properties(rt_preview_svgf_vulkan PROPERTIES LABELS "graphics;gpu;rt"
                SKIP_RETURN_CODE 77 TIMEOUT 60)
        endif()
    endif()
    add_executable(rt_path_tracer_test "${MDS_SOURCE}/tests/unit/rt/rt_path_tracer_test.cpp")
    target_link_libraries(rt_path_tracer_test PRIVATE mikudancestudio_rt_scene)
    add_test(NAME rt_path_tracer COMMAND rt_path_tracer_test)
    set_tests_properties(rt_path_tracer PROPERTIES LABELS "cpu;rt" TIMEOUT 180)
    add_executable(rt_shading_normal_test "${MDS_SOURCE}/tests/unit/rt/rt_shading_normal_test.cpp")
    target_link_libraries(rt_shading_normal_test PRIVATE mikudancestudio_rt_scene)
    add_test(NAME rt_shading_normal COMMAND rt_shading_normal_test)
    set_tests_properties(rt_shading_normal PROPERTIES LABELS "cpu;rt" TIMEOUT 180)
    # Document-sized interactive path-tracing film, scaled to the viewport.
    add_executable(rt_preview_resolution_test "${MDS_SOURCE}/tests/unit/rt/rt_preview_resolution_test.cpp")
    target_link_libraries(rt_preview_resolution_test PRIVATE mikudancestudio_scene_render)
    add_test(NAME rt_preview_resolution COMMAND rt_preview_resolution_test)
    set_tests_properties(rt_preview_resolution PROPERTIES LABELS "cpu;rt" TIMEOUT 120)
    # Camera sample sequence: digital nets, per-pixel decorrelation, determinism.
    add_executable(rt_sampler_test "${MDS_SOURCE}/tests/unit/rt/rt_sampler_test.cpp")
    add_test(NAME rt_sampler COMMAND rt_sampler_test)
    set_tests_properties(rt_sampler PROPERTIES LABELS "cpu;rt" TIMEOUT 60)
    if(WIN32 AND TARGET mds_rt_render)
        # End-to-end: PMM -> editor scene pipeline -> CPU path tracer -> PNG.
        add_test(NAME rt_render_example
            COMMAND mds_rt_render "${MDS_SOURCE}/../res/examples/RayTracing/03_cornell_box.pmm"
                    "${CMAKE_BINARY_DIR}/rt_render_example.png"
                    --width 96 --height 54 --samples 4)
        set_tests_properties(rt_render_example PROPERTIES
            LABELS "graphics;rt;example" TIMEOUT 300
            WORKING_DIRECTORY "${MDS_SOURCE}/..")
    endif()
    if(TARGET mikudancestudio_graphics AND TARGET mikudancestudio_ray_scene_passes)
        add_executable(graphics_pm_rt_path_test
            "${MDS_SOURCE}/tests/unit/graphics/graphics_pm_rt_path_test.cpp")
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
    include("${MDS_SOURCE}/cmake/VelvetUi.cmake")
    mds_add_velvet_ui()
    include("${MDS_SOURCE}/cmake/TabletPlatform.cmake")
    mds_add_tablet_platform()
endif()
