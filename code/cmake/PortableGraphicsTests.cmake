# Portable graphics, RHI, render-graph, format, and model tests.
add_executable(rhi_surface_test code/tests/unit/rhi/rhi_surface_test.cpp)
target_link_libraries(rhi_surface_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_surface COMMAND rhi_surface_test)
set_tests_properties(rhi_surface PROPERTIES LABELS "headless;portable;p3")
add_executable(graphics_api_contract_test code/tests/unit/graphics/graphics_api_contract_test.cpp)
target_link_libraries(graphics_api_contract_test PRIVATE mikudancestudio_graphics)
add_test(NAME graphics_api_contract COMMAND graphics_api_contract_test)
set_tests_properties(graphics_api_contract PROPERTIES LABELS "headless;portable;graphics")
add_executable(graphics_render_graph_test code/tests/unit/graphics/graphics_render_graph_test.cpp)
target_link_libraries(graphics_render_graph_test PRIVATE mikudancestudio_graphics)
add_test(NAME graphics_render_graph COMMAND graphics_render_graph_test)
set_tests_properties(graphics_render_graph PROPERTIES LABELS "headless;portable;graphics;graph"
    SKIP_RETURN_CODE 77)
add_executable(graphics_stencil_state_test code/tests/unit/graphics/graphics_stencil_state_test.cpp)
target_link_libraries(graphics_stencil_state_test PRIVATE mikudancestudio_graphics)
add_test(NAME graphics_stencil_state COMMAND graphics_stencil_state_test)
set_tests_properties(graphics_stencil_state PROPERTIES LABELS "headless;portable;graphics;state"
    SKIP_RETURN_CODE 77)
add_executable(graphics_sparse_mrt_test code/tests/unit/graphics/graphics_sparse_mrt_test.cpp)
target_link_libraries(graphics_sparse_mrt_test PRIVATE mikudancestudio_graphics)
add_test(NAME graphics_sparse_mrt COMMAND graphics_sparse_mrt_test)
set_tests_properties(graphics_sparse_mrt PROPERTIES LABELS "headless;portable;graphics;graph"
    SKIP_RETURN_CODE 77)
add_executable(rhi_format_extension_test code/tests/unit/rhi/rhi_format_extension_test.cpp)
target_link_libraries(rhi_format_extension_test PRIVATE mikudancestudio_graphics)
add_test(NAME rhi_format_extension COMMAND rhi_format_extension_test)
set_tests_properties(rhi_format_extension PROPERTIES LABELS "headless;portable;rhi;formats"
    SKIP_RETURN_CODE 77)
add_executable(ray_structure_bloom_test code/tests/unit/rt/ray_structure_bloom_test.cpp)
target_link_libraries(ray_structure_bloom_test PRIVATE mikudancestudio_ray_scene_passes)
add_test(NAME ray_structure_bloom COMMAND ray_structure_bloom_test)
set_tests_properties(ray_structure_bloom PROPERTIES LABELS "headless;portable;graphics;graph")
add_executable(ray_bloom_program_test code/tests/unit/rt/ray_bloom_program_test.cpp)
target_link_libraries(ray_bloom_program_test PRIVATE mikudancestudio_ray_scene_passes
    mikudancestudio_mme_render mikudancestudio_mme_runtime mikudancestudio_mme_frontend
    mikudancestudio_formats mikudancestudio_cpu_math)
target_compile_definitions(ray_bloom_program_test PRIVATE
    MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME ray_bloom_program COMMAND ray_bloom_program_test)
set_tests_properties(ray_bloom_program PROPERTIES LABELS "graphics;gpu;ray"
    SKIP_RETURN_CODE 77)
add_executable(ray_bloom_pixel_test code/tests/unit/rt/ray_bloom_pixel_test.cpp)
target_link_libraries(ray_bloom_pixel_test PRIVATE mikudancestudio_ray_scene_passes)
add_test(NAME ray_bloom_pixel COMMAND ray_bloom_pixel_test)
set_tests_properties(ray_bloom_pixel PROPERTIES LABELS "graphics;gpu;ray"
    SKIP_RETURN_CODE 77)
add_executable(ray_stage1_passes_test code/tests/unit/rt/ray_stage1_passes_test.cpp)
target_link_libraries(ray_stage1_passes_test PRIVATE mikudancestudio_ray_scene_passes)
target_compile_definitions(ray_stage1_passes_test PRIVATE
    MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME ray_stage1_passes COMMAND ray_stage1_passes_test --visual)
set_tests_properties(ray_stage1_passes PROPERTIES LABELS "graphics;gpu;ray;ab"
    SKIP_RETURN_CODE 77)
add_executable(viewport_display_background_test
    code/tests/unit/rt/viewport_display_background_test.cpp)
target_link_libraries(viewport_display_background_test PRIVATE mikudancestudio_ray_scene_passes)
add_test(NAME viewport_display_background COMMAND viewport_display_background_test)
set_tests_properties(viewport_display_background PROPERTIES
    LABELS "headless;portable;graphics;ray")
add_executable(ray_shadow_alpha_dither_test code/tests/unit/rt/ray_shadow_alpha_dither_test.cpp)
target_link_libraries(ray_shadow_alpha_dither_test PRIVATE mikudancestudio_ray_scene_passes)
add_test(NAME ray_shadow_alpha_dither COMMAND ray_shadow_alpha_dither_test)
set_tests_properties(ray_shadow_alpha_dither PROPERTIES LABELS "graphics;gpu;ray"
    SKIP_RETURN_CODE 77)
add_executable(ray_stage2_passes_test code/tests/unit/rt/ray_stage2_passes_test.cpp)
target_link_libraries(ray_stage2_passes_test PRIVATE mikudancestudio_ray_scene_passes)
target_compile_definitions(ray_stage2_passes_test PRIVATE
    MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME ray_stage2_passes COMMAND ray_stage2_passes_test --visual)
set_tests_properties(ray_stage2_passes PROPERTIES LABELS "graphics;gpu;ray;ab"
    SKIP_RETURN_CODE 77)
add_executable(ray_transparent_order_test code/tests/unit/rt/ray_transparent_order_test.cpp)
target_link_libraries(ray_transparent_order_test PRIVATE mikudancestudio_ray_scene_passes)
add_test(NAME ray_transparent_order COMMAND ray_transparent_order_test)
set_tests_properties(ray_transparent_order PROPERTIES LABELS "graphics;gpu;ray"
    SKIP_RETURN_CODE 77)
add_executable(ray_support_policy_test code/tests/unit/rt/ray_support_policy_test.cpp)
target_link_libraries(ray_support_policy_test PRIVATE mikudancestudio_ray_scene_passes)
add_test(NAME ray_support_policy COMMAND ray_support_policy_test)
set_tests_properties(ray_support_policy PROPERTIES LABELS "graphics;ray" TIMEOUT 60)
add_executable(ray_stage3_passes_test code/tests/unit/rt/ray_stage3_passes_test.cpp)
target_link_libraries(ray_stage3_passes_test PRIVATE mikudancestudio_ray_scene_passes)
target_compile_definitions(ray_stage3_passes_test PRIVATE
    MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME ray_stage3_passes COMMAND ray_stage3_passes_test --visual)
set_tests_properties(ray_stage3_passes PROPERTIES LABELS "graphics;gpu;ray;ab"
    SKIP_RETURN_CODE 77)
foreach(stage IN ITEMS 1 2 3)
    set_property(TEST ray_stage${stage}_passes APPEND PROPERTY LABELS visual)
    add_test(NAME ray_stage${stage}_dx9_oracle COMMAND ray_stage${stage}_passes_test --dx9)
    set_tests_properties(ray_stage${stage}_dx9_oracle PROPERTIES
        LABELS "graphics;gpu;ray;ab;oracle" SKIP_RETURN_CODE 77)
endforeach()
# Both entry points exercise the same HDR/IES scratch fixture.
set_tests_properties(ray_stage3_passes ray_stage3_dx9_oracle PROPERTIES RESOURCE_LOCK ray_stage3_fixture)

add_executable(ray_raster_subpasses_test code/tests/unit/rt/ray_raster_subpasses_test.cpp)
target_link_libraries(ray_raster_subpasses_test PRIVATE mikudancestudio_ray_scene_passes)
target_compile_definitions(ray_raster_subpasses_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME ray_raster_subpasses COMMAND ray_raster_subpasses_test --visual)
set_tests_properties(ray_raster_subpasses PROPERTIES LABELS "graphics;gpu;ray;visual" SKIP_RETURN_CODE 77)

add_executable(ray_hybrid_pass_visual_test code/tests/unit/rt/ray_hybrid_pass_visual_test.cpp)
target_link_libraries(ray_hybrid_pass_visual_test PRIVATE mikudancestudio_ray_scene_passes)
set(ray_visual_backends vulkan)
if(WIN32)
    list(APPEND ray_visual_backends d3d11 d3d12)
endif()
foreach(backend IN LISTS ray_visual_backends)
    add_test(NAME ray_hybrid_pass_visual_${backend} COMMAND ray_hybrid_pass_visual_test ${backend})
    set_tests_properties(ray_hybrid_pass_visual_${backend} PROPERTIES
        LABELS "graphics;gpu;ray;visual" SKIP_RETURN_CODE 77 TIMEOUT 120)
endforeach()
foreach(target IN ITEMS ray_stage1_passes_test ray_stage2_passes_test ray_stage3_passes_test
                        ray_hybrid_pass_visual_test ray_raster_subpasses_test)
    target_compile_definitions(${target} PRIVATE MDS_RAY_VISUAL_FAILURE_DIR="${CMAKE_CURRENT_BINARY_DIR}/ray-visual")
    # The formats-only standalone build has no scene library.
    target_link_libraries(${target} PRIVATE $<TARGET_NAME_IF_EXISTS:mikudancestudio_rt_scene>)
    target_compile_definitions(${target} PRIVATE $<$<TARGET_EXISTS:mikudancestudio_rt_scene>:MDS_RAY_VISUAL_PNG>)
endforeach()

add_executable(ray_hybrid_rt_test code/tests/unit/rt/ray_hybrid_rt_test.cpp)
target_link_libraries(ray_hybrid_rt_test PRIVATE mikudancestudio_ray_scene_passes)
add_test(NAME ray_hybrid_rt COMMAND ray_hybrid_rt_test)
set_tests_properties(ray_hybrid_rt PROPERTIES LABELS "graphics;gpu;ray"
    SKIP_RETURN_CODE 77)
add_executable(ray_hybrid_surfel_gi_test code/tests/unit/rt/ray_hybrid_surfel_gi_test.cpp)
target_link_libraries(ray_hybrid_surfel_gi_test PRIVATE mikudancestudio_ray_scene_passes)
add_test(NAME ray_hybrid_surfel_gi COMMAND ray_hybrid_surfel_gi_test)
set_tests_properties(ray_hybrid_surfel_gi PROPERTIES LABELS "graphics;gpu;ray"
    SKIP_RETURN_CODE 77)
add_executable(ray_hybrid_ssr_pt_test code/tests/unit/rt/ray_hybrid_ssr_pt_test.cpp)
target_link_libraries(ray_hybrid_ssr_pt_test PRIVATE mikudancestudio_ray_scene_passes)
add_test(NAME ray_hybrid_ssr_pt COMMAND ray_hybrid_ssr_pt_test)
set_tests_properties(ray_hybrid_ssr_pt PROPERTIES LABELS "graphics;gpu;ray"
    SKIP_RETURN_CODE 77)
add_executable(graphics_compute_test code/tests/unit/graphics/graphics_compute_test.cpp)
target_link_libraries(graphics_compute_test PRIVATE mikudancestudio_graphics)
if(WIN32)
    # The D3D11 branch compiles one program to DXBC in-process to cover the
    # precompiled-blob path without a build-time shader fixture.
    target_link_libraries(graphics_compute_test PRIVATE d3dcompiler)
endif()
add_test(NAME graphics_compute COMMAND graphics_compute_test)
set_tests_properties(graphics_compute PROPERTIES LABELS "graphics;phase4;gpu"
    SKIP_RETURN_CODE 77)
add_executable(graphics_hybrid_interop_test
    code/tests/unit/graphics/graphics_hybrid_interop_test.cpp)
target_link_libraries(graphics_hybrid_interop_test PRIVATE mikudancestudio_graphics)
target_compile_definitions(graphics_hybrid_interop_test PRIVATE
    MDS_HYBRID_INTEROP_HLSL="${CMAKE_CURRENT_SOURCE_DIR}/code/tests/data/shaders/hybrid_interop.hlsl")
add_test(NAME graphics_hybrid_interop COMMAND graphics_hybrid_interop_test)
set_tests_properties(graphics_hybrid_interop PROPERTIES LABELS "graphics;gpu;ray"
    SKIP_RETURN_CODE 77)
add_executable(graphics_phase4_capability_test code/tests/unit/graphics/graphics_phase4_capability_test.cpp)
target_link_libraries(graphics_phase4_capability_test PRIVATE mikudancestudio_graphics)
add_test(NAME graphics_phase4_capability COMMAND graphics_phase4_capability_test)
set_tests_properties(graphics_phase4_capability PROPERTIES LABELS "graphics;phase4"
    SKIP_RETURN_CODE 77)
add_executable(graphics_shader_program_test code/tests/unit/graphics/graphics_shader_program_test.cpp)
target_link_libraries(graphics_shader_program_test PRIVATE mikudancestudio_graphics)
target_include_directories(graphics_shader_program_test PRIVATE code/src/render/graphics)
add_test(NAME graphics_shader_program COMMAND graphics_shader_program_test)
set_tests_properties(graphics_shader_program PROPERTIES LABELS "headless;portable;graphics;shader"
    SKIP_RETURN_CODE 77)
if(MIKUDANCESTUDIO_RHI_VULKAN)
    set(MDS_GRAPH_EFFECT_SPV_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/render_graph_effect")
    file(MAKE_DIRECTORY "${MDS_GRAPH_EFFECT_SPV_DIR}")
    set(MDS_GRAPH_EFFECT_VS "${MDS_GRAPH_EFFECT_SPV_DIR}/effect_vs.spv")
    set(MDS_GRAPH_EFFECT_PS "${MDS_GRAPH_EFFECT_SPV_DIR}/effect_ps.spv")
    set(MDS_GRAPH_MRT_PS "${MDS_GRAPH_EFFECT_SPV_DIR}/mrt_ps.spv")
    set(MDS_GRAPH_SHADOW_PS "${MDS_GRAPH_EFFECT_SPV_DIR}/shadow_debug_ps.spv")
    set(MDS_GRAPH_COMPUTE_SPV "${MDS_GRAPH_EFFECT_SPV_DIR}/compute_fill.spv")
    set(MDS_GRAPH_COMBINE_SPV "${MDS_GRAPH_EFFECT_SPV_DIR}/compute_combine.spv")
    set(MDS_GRAPH_SAMPLE_SPV "${MDS_GRAPH_EFFECT_SPV_DIR}/compute_sample.spv")
    set(MDS_GRAPH_STORAGE_SPV "${MDS_GRAPH_EFFECT_SPV_DIR}/compute_storage.spv")
    add_custom_command(
        OUTPUT "${MDS_GRAPH_EFFECT_VS}" "${MDS_GRAPH_EFFECT_PS}" "${MDS_GRAPH_MRT_PS}"
            "${MDS_GRAPH_SHADOW_PS}" "${MDS_GRAPH_COMPUTE_SPV}" "${MDS_GRAPH_COMBINE_SPV}"
            "${MDS_GRAPH_SAMPLE_SPV}" "${MDS_GRAPH_STORAGE_SPV}"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -fvk-stage-io-order=decl -fvk-b-shift 0 0 -fvk-t-shift 4 0
            -fvk-s-shift 20 0 -T vs_6_0 -E vs_main -Ges -Gis
            -Fo "${MDS_GRAPH_EFFECT_VS}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/render_graph_effect.hlsl"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -fvk-stage-io-order=decl -fvk-b-shift 0 0 -fvk-t-shift 4 0
            -fvk-s-shift 20 0 -T ps_6_0 -E ps_main -Ges -Gis
            -Fo "${MDS_GRAPH_EFFECT_PS}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/render_graph_effect.hlsl"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_GRAPH_EFFECT_VS}"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_GRAPH_EFFECT_PS}"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -fvk-stage-io-order=decl -fvk-b-shift 0 0 -fvk-t-shift 4 0
            -fvk-s-shift 20 0 -T ps_6_0 -E ps_main -Ges -Gis
            -Fo "${MDS_GRAPH_MRT_PS}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/render_graph_mrt.hlsl"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_GRAPH_MRT_PS}"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -fvk-stage-io-order=decl -fvk-b-shift 0 0 -fvk-t-shift 4 0
            -fvk-s-shift 20 0 -T ps_6_0 -E ps_main -Ges -Gis
            -Fo "${MDS_GRAPH_SHADOW_PS}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/shadow_debug.hlsl"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_GRAPH_SHADOW_PS}"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -fvk-u-shift 0 0 -T cs_6_0 -E main -Ges -Gis
            -Fo "${MDS_GRAPH_COMPUTE_SPV}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/compute_fill.hlsl"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_GRAPH_COMPUTE_SPV}"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -fvk-u-shift 0 0 -fvk-b-shift 2 0 -T cs_6_0 -E main -Ges -Gis
            -Fo "${MDS_GRAPH_COMBINE_SPV}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/compute_combine.hlsl"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_GRAPH_COMBINE_SPV}"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -fvk-u-shift 0 0 -fvk-t-shift 1 0 -fvk-s-shift 2 0 -T cs_6_0 -E main
            -Ges -Gis -Fo "${MDS_GRAPH_SAMPLE_SPV}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/compute_sample.hlsl"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_GRAPH_SAMPLE_SPV}"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -fvk-u-shift 0 0 -T cs_6_0 -E main -Ges -Gis -Fo "${MDS_GRAPH_STORAGE_SPV}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/compute_storage.hlsl"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_GRAPH_STORAGE_SPV}"
        DEPENDS "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/render_graph_effect.hlsl"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/render_graph_mrt.hlsl"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/shadow_debug.hlsl"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/compute_fill.hlsl"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/compute_combine.hlsl"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/compute_sample.hlsl"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/compute_storage.hlsl"
        VERBATIM)
    add_custom_target(render_graph_effect_spirv
        DEPENDS "${MDS_GRAPH_EFFECT_VS}" "${MDS_GRAPH_EFFECT_PS}" "${MDS_GRAPH_MRT_PS}"
            "${MDS_GRAPH_SHADOW_PS}" "${MDS_GRAPH_COMPUTE_SPV}" "${MDS_GRAPH_COMBINE_SPV}"
            "${MDS_GRAPH_SAMPLE_SPV}" "${MDS_GRAPH_STORAGE_SPV}")
    add_dependencies(graphics_shader_program_test render_graph_effect_spirv)
    add_dependencies(graphics_render_graph_test render_graph_effect_spirv)
    add_dependencies(graphics_compute_test render_graph_effect_spirv)
    target_compile_definitions(graphics_shader_program_test PRIVATE
        MDS_RENDER_GRAPH_EFFECT_VS_SPV="${MDS_GRAPH_EFFECT_VS}"
        MDS_RENDER_GRAPH_EFFECT_PS_SPV="${MDS_GRAPH_EFFECT_PS}"
        MDS_RENDER_GRAPH_MRT_PS_SPV="${MDS_GRAPH_MRT_PS}")
    target_compile_definitions(graphics_render_graph_test PRIVATE
        MDS_RENDER_GRAPH_EFFECT_VS_SPV="${MDS_GRAPH_EFFECT_VS}"
        MDS_RENDER_GRAPH_EFFECT_PS_SPV="${MDS_GRAPH_EFFECT_PS}")
    target_compile_definitions(graphics_compute_test PRIVATE
        MDS_COMPUTE_FILL_SPV="${MDS_GRAPH_COMPUTE_SPV}"
        MDS_COMPUTE_COMBINE_SPV="${MDS_GRAPH_COMBINE_SPV}"
        MDS_COMPUTE_SAMPLE_SPV="${MDS_GRAPH_SAMPLE_SPV}"
        MDS_COMPUTE_STORAGE_SPV="${MDS_GRAPH_STORAGE_SPV}")

    set(MDS_HYBRID_INTEROP_VS "${MDS_GRAPH_EFFECT_SPV_DIR}/hybrid_interop_vs.spv")
    set(MDS_HYBRID_INTEROP_GBUFFER_PS "${MDS_GRAPH_EFFECT_SPV_DIR}/hybrid_interop_gbuffer_ps.spv")
    set(MDS_HYBRID_INTEROP_COMPOSE_PS "${MDS_GRAPH_EFFECT_SPV_DIR}/hybrid_interop_compose_ps.spv")
    set(MDS_HYBRID_INTEROP_STAGE_A "${MDS_GRAPH_EFFECT_SPV_DIR}/hybrid_interop_stage_a.spv")
    set(MDS_HYBRID_INTEROP_STAGE_B "${MDS_GRAPH_EFFECT_SPV_DIR}/hybrid_interop_stage_b.spv")
    add_custom_command(
        OUTPUT "${MDS_HYBRID_INTEROP_VS}" "${MDS_HYBRID_INTEROP_GBUFFER_PS}"
            "${MDS_HYBRID_INTEROP_COMPOSE_PS}" "${MDS_HYBRID_INTEROP_STAGE_A}"
            "${MDS_HYBRID_INTEROP_STAGE_B}"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -fvk-stage-io-order=decl -fvk-b-shift 0 0 -fvk-t-shift 4 0
            -fvk-s-shift 20 0 -T vs_6_0 -E vs_main -Ges -Gis
            -Fo "${MDS_HYBRID_INTEROP_VS}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/hybrid_interop.hlsl"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -fvk-stage-io-order=decl -fvk-b-shift 0 0 -fvk-t-shift 4 0
            -fvk-s-shift 20 0 -T ps_6_0 -E ps_gbuffer -Ges -Gis
            -Fo "${MDS_HYBRID_INTEROP_GBUFFER_PS}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/hybrid_interop.hlsl"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -fvk-stage-io-order=decl -fvk-b-shift 0 0 -fvk-t-shift 4 0
            -fvk-s-shift 20 0 -T ps_6_0 -E ps_compose -Ges -Gis
            -Fo "${MDS_HYBRID_INTEROP_COMPOSE_PS}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/hybrid_interop.hlsl"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -T cs_6_0 -E cs_stage_a -Ges -Gis -Fo "${MDS_HYBRID_INTEROP_STAGE_A}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/hybrid_interop.hlsl"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -T cs_6_0 -E cs_stage_b -Ges -Gis -Fo "${MDS_HYBRID_INTEROP_STAGE_B}"
            "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/hybrid_interop.hlsl"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_HYBRID_INTEROP_VS}"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_HYBRID_INTEROP_GBUFFER_PS}"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_HYBRID_INTEROP_COMPOSE_PS}"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_HYBRID_INTEROP_STAGE_A}"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout
            "${MDS_HYBRID_INTEROP_STAGE_B}"
        DEPENDS "${PROJECT_SOURCE_DIR}/code/tests/data/shaders/hybrid_interop.hlsl"
        VERBATIM)
    add_custom_target(hybrid_interop_spirv
        DEPENDS "${MDS_HYBRID_INTEROP_VS}" "${MDS_HYBRID_INTEROP_GBUFFER_PS}"
            "${MDS_HYBRID_INTEROP_COMPOSE_PS}" "${MDS_HYBRID_INTEROP_STAGE_A}"
            "${MDS_HYBRID_INTEROP_STAGE_B}")
    add_dependencies(graphics_hybrid_interop_test hybrid_interop_spirv)
    target_compile_definitions(graphics_hybrid_interop_test PRIVATE
        MDS_HYBRID_INTEROP_VS_SPV="${MDS_HYBRID_INTEROP_VS}"
        MDS_HYBRID_INTEROP_GBUFFER_PS_SPV="${MDS_HYBRID_INTEROP_GBUFFER_PS}"
        MDS_HYBRID_INTEROP_COMPOSE_PS_SPV="${MDS_HYBRID_INTEROP_COMPOSE_PS}"
        MDS_HYBRID_INTEROP_STAGE_A_SPV="${MDS_HYBRID_INTEROP_STAGE_A}"
        MDS_HYBRID_INTEROP_STAGE_B_SPV="${MDS_HYBRID_INTEROP_STAGE_B}")
endif()
add_executable(graphics_api_internal_test code/tests/unit/graphics/graphics_api_internal_test.cpp)
target_link_libraries(graphics_api_internal_test PRIVATE mikudancestudio_graphics
                                                       mikudancestudio_rhi)
target_include_directories(graphics_api_internal_test PRIVATE code/src/render/graphics)
add_test(NAME graphics_api_internal COMMAND graphics_api_internal_test)
set_tests_properties(graphics_api_internal PROPERTIES LABELS "headless;portable;graphics")
add_test(NAME graphics_api_permission
         COMMAND ${CMAKE_COMMAND}
                 "-DINCLUDE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/code/include"
                 "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/graphics-api-permission"
                 "-DGENERATOR=${CMAKE_GENERATOR}"
                 "-DPLATFORM=${CMAKE_GENERATOR_PLATFORM}"
                 "-DCOMPILER=${CMAKE_CXX_COMPILER}"
                 "-DCOMPILER_ID=${CMAKE_CXX_COMPILER_ID}"
                 -P "${CMAKE_CURRENT_SOURCE_DIR}/code/tests/support/graphics_api_permission_test.cmake")
set_tests_properties(graphics_api_permission PROPERTIES LABELS
                     "headless;portable;graphics;permission")
add_executable(graphics_api_frame_test code/tests/unit/graphics/graphics_api_frame_test.cpp)
target_link_libraries(graphics_api_frame_test PRIVATE mikudancestudio_graphics
                                                     mikudancestudio_rhi)
target_include_directories(graphics_api_frame_test PRIVATE code/src/render/graphics)
add_test(NAME graphics_api_frame COMMAND graphics_api_frame_test)
set_tests_properties(graphics_api_frame PROPERTIES LABELS "portable;graphics")
add_executable(graphics_api_gpu_test code/tests/unit/graphics/graphics_api_gpu_test.cpp)
target_link_libraries(graphics_api_gpu_test PRIVATE mikudancestudio_graphics
                                                   mikudancestudio_rhi)
target_include_directories(graphics_api_gpu_test PRIVATE code/src/render/graphics)
add_test(NAME graphics_api_gpu COMMAND graphics_api_gpu_test)
set_tests_properties(graphics_api_gpu PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_host_test code/tests/unit/graphics/graphics_api_host_test.cpp)
target_link_libraries(graphics_api_host_test PRIVATE mikudancestudio_graphics
                                                     mikudancestudio_rhi)
add_test(NAME graphics_api_host COMMAND graphics_api_host_test)
set_tests_properties(graphics_api_host PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_ab_test code/tests/unit/graphics/graphics_api_ab_test.cpp)
target_link_libraries(graphics_api_ab_test PRIVATE mikudancestudio_graphics
                                                     mikudancestudio_rhi)
add_test(NAME graphics_api_ab COMMAND graphics_api_ab_test)
set_tests_properties(graphics_api_ab PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_draw_test code/tests/unit/graphics/graphics_api_draw_test.cpp)
target_link_libraries(graphics_api_draw_test PRIVATE mikudancestudio_graphics
                                                      mikudancestudio_rhi)
add_test(NAME graphics_api_draw COMMAND graphics_api_draw_test)
set_tests_properties(graphics_api_draw PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77)
find_package(X11 QUIET)
if(X11_FOUND)
    add_executable(graphics_api_window_test code/tests/unit/graphics/graphics_api_window_test.cpp)
    target_link_libraries(graphics_api_window_test PRIVATE mikudancestudio_graphics
                                                           mikudancestudio_rhi
                                                           ${X11_LIBRARIES})
    target_include_directories(graphics_api_window_test PRIVATE ${X11_INCLUDE_DIR})
    add_test(NAME graphics_api_window COMMAND graphics_api_window_test)
    set_tests_properties(graphics_api_window PROPERTIES LABELS "graphics;gpu;window"
                         SKIP_RETURN_CODE 77 TIMEOUT 30)
endif()
add_executable(graphics_api_model_ab_test code/tests/unit/graphics/graphics_api_model_ab_test.cpp)
target_link_libraries(graphics_api_model_ab_test PRIVATE mikudancestudio_graphics
                                                         mikudancestudio_scene_render
                                                         mikudancestudio_rhi)
target_include_directories(graphics_api_model_ab_test PRIVATE code/src/render/graphics)
add_test(NAME graphics_api_model_ab COMMAND graphics_api_model_ab_test)
set_tests_properties(graphics_api_model_ab PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_shadow_graph_test code/tests/unit/graphics/graphics_shadow_graph_test.cpp)
target_link_libraries(graphics_shadow_graph_test PRIVATE mikudancestudio_graphics
                                                         mikudancestudio_graphics_scene
                                                         mikudancestudio_scene_render
                                                         mikudancestudio_rhi)
add_test(NAME graphics_shadow_graph COMMAND graphics_shadow_graph_test)
set_tests_properties(graphics_shadow_graph PROPERTIES LABELS "graphics;gpu;shadow"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
if(MIKUDANCESTUDIO_RHI_VULKAN)
    add_dependencies(graphics_shadow_graph_test render_graph_effect_spirv)
    target_compile_definitions(graphics_shadow_graph_test PRIVATE
        MDS_RENDER_GRAPH_EFFECT_VS_SPV="${MDS_GRAPH_EFFECT_VS}"
        MDS_RENDER_GRAPH_EFFECT_PS_SPV="${MDS_GRAPH_EFFECT_PS}"
        MDS_SHADOW_DEBUG_PS_SPV="${MDS_GRAPH_SHADOW_PS}")
endif()

add_executable(graphics_api_mip_ab_test code/tests/unit/graphics/graphics_api_mip_ab_test.cpp)
target_link_libraries(graphics_api_mip_ab_test PRIVATE mikudancestudio_graphics
                                                         mikudancestudio_rhi)
add_test(NAME graphics_api_mip_ab COMMAND graphics_api_mip_ab_test)
set_tests_properties(graphics_api_mip_ab PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_srgb_ab_test code/tests/unit/graphics/graphics_api_srgb_ab_test.cpp)
target_link_libraries(graphics_api_srgb_ab_test PRIVATE mikudancestudio_graphics
                                                          mikudancestudio_rhi)
add_test(NAME graphics_api_srgb_ab COMMAND graphics_api_srgb_ab_test)
set_tests_properties(graphics_api_srgb_ab PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_mrt_ab_test code/tests/unit/graphics/graphics_api_mrt_ab_test.cpp)
target_link_libraries(graphics_api_mrt_ab_test PRIVATE mikudancestudio_graphics
                                                         mikudancestudio_rhi)
add_test(NAME graphics_api_mrt_ab COMMAND graphics_api_mrt_ab_test)
set_tests_properties(graphics_api_mrt_ab PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_multipass_ab_test code/tests/unit/graphics/graphics_api_multipass_ab_test.cpp)
target_link_libraries(graphics_api_multipass_ab_test PRIVATE mikudancestudio_graphics
                                                              mikudancestudio_rhi)
add_test(NAME graphics_api_multipass_ab COMMAND graphics_api_multipass_ab_test)
set_tests_properties(graphics_api_multipass_ab PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_advanced_ab_test code/tests/unit/graphics/graphics_api_advanced_ab_test.cpp)
target_link_libraries(graphics_api_advanced_ab_test PRIVATE mikudancestudio_graphics
                                                            mikudancestudio_rhi)
add_test(NAME graphics_api_advanced_ab COMMAND graphics_api_advanced_ab_test)
set_tests_properties(graphics_api_advanced_ab PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_draw_ab_test code/tests/unit/graphics/graphics_api_draw_ab_test.cpp)
target_link_libraries(graphics_api_draw_ab_test PRIVATE mikudancestudio_graphics
                                                         mikudancestudio_rhi)
add_test(NAME graphics_api_draw_ab COMMAND graphics_api_draw_ab_test)
set_tests_properties(graphics_api_draw_ab PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_copy_texture_test code/tests/unit/graphics/graphics_api_copy_texture_test.cpp)
target_link_libraries(graphics_api_copy_texture_test PRIVATE mikudancestudio_graphics
                                                                mikudancestudio_rhi)
add_test(NAME graphics_api_copy_texture COMMAND graphics_api_copy_texture_test)
set_tests_properties(graphics_api_copy_texture PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_camera_math_test code/tests/unit/graphics/graphics_api_camera_math_test.cpp)
target_link_libraries(graphics_api_camera_math_test PRIVATE mikudancestudio_graphics_scene
                                                            mikudancestudio_formats
                                                            mikudancestudio_rhi)
target_include_directories(graphics_api_camera_math_test PRIVATE code/src/render/graphics)
add_test(NAME graphics_api_camera_math COMMAND graphics_api_camera_math_test)
set_tests_properties(graphics_api_camera_math PROPERTIES LABELS "graphics"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_command_snapshot_test
               code/tests/unit/graphics/graphics_api_command_snapshot_test.cpp)
target_link_libraries(graphics_api_command_snapshot_test PRIVATE mikudancestudio_graphics
                                                               mikudancestudio_rhi)
add_test(NAME graphics_api_command_snapshot COMMAND graphics_api_command_snapshot_test)
set_tests_properties(graphics_api_command_snapshot PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_errors_test code/tests/unit/graphics/graphics_api_errors_test.cpp)
target_link_libraries(graphics_api_errors_test PRIVATE mikudancestudio_graphics_scene
                                                       mikudancestudio_rhi)
add_test(NAME graphics_api_errors COMMAND graphics_api_errors_test)
set_tests_properties(graphics_api_errors PROPERTIES LABELS "graphics;gpu"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_MODEL=$ENV{HOME}/Public/mmd_resource/sour-miku/miku/miku.pmx;MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_scene_lifetime_test code/tests/unit/graphics/graphics_api_scene_lifetime_test.cpp)
target_link_libraries(graphics_api_scene_lifetime_test PRIVATE mikudancestudio_graphics_scene
                                                                mikudancestudio_rhi)
add_test(NAME graphics_api_scene_lifetime COMMAND graphics_api_scene_lifetime_test)
set_tests_properties(graphics_api_scene_lifetime PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_pmm_test code/tests/unit/graphics/graphics_api_pmm_test.cpp)
target_link_libraries(graphics_api_pmm_test PRIVATE mikudancestudio_graphics_scene
                                                     mikudancestudio_rhi)
target_include_directories(graphics_api_pmm_test PRIVATE code/src/render/graphics)
add_test(NAME graphics_api_pmm
         COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_graphics_pmm.py
                 --binary $<TARGET_FILE:graphics_api_pmm_test>
                 --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets)
set_tests_properties(graphics_api_pmm PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT
                     "MDS_TEST_CAMERA=$ENV{HOME}/Public/mmd_resource/mmd-vmd/一騎當千Camera.vmd")
add_executable(graphics_api_load_order_test code/tests/unit/graphics/graphics_api_load_order_test.cpp)
target_link_libraries(graphics_api_load_order_test PRIVATE mikudancestudio_graphics_scene
                                                             mikudancestudio_rhi)
add_test(NAME graphics_api_load_order COMMAND graphics_api_load_order_test)
set_tests_properties(graphics_api_load_order PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets;MDS_TEST_CAMERA=$ENV{HOME}/Public/mmd_resource/mmd-vmd/一騎當千Camera.vmd")
add_executable(graphics_api_pmm_unicode_command_ab_test
               code/tests/unit/graphics/graphics_api_pmm_unicode_command_ab_test.cpp)
target_link_libraries(graphics_api_pmm_unicode_command_ab_test
                      PRIVATE mikudancestudio_graphics_scene mikudancestudio_rhi)
add_test(NAME graphics_api_pmm_unicode_command_ab
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_graphics_pmm_unicode_command_ab.py
                 --binary $<TARGET_FILE:graphics_api_pmm_unicode_command_ab_test>
                 --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets)
set_tests_properties(graphics_api_pmm_unicode_command_ab
                     PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_pmm_command_ab_test
               code/tests/unit/graphics/graphics_api_pmm_command_ab_test.cpp)
target_link_libraries(graphics_api_pmm_command_ab_test
                      PRIVATE mikudancestudio_graphics_scene mikudancestudio_rhi)
add_test(NAME graphics_api_pmm_v1_command_ab
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_graphics_pmm_v1_command_ab.py
                 --binary $<TARGET_FILE:graphics_api_pmm_command_ab_test>
                 --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets)
set_tests_properties(graphics_api_pmm_v1_command_ab
                     PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77)
add_test(NAME graphics_api_pmm_command_ab
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_graphics_pmm_command_ab.py
                 --binary $<TARGET_FILE:graphics_api_pmm_command_ab_test>
                 --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets)
set_tests_properties(graphics_api_pmm_command_ab
                     PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_motion_command_ab_test
               code/tests/unit/graphics/graphics_api_motion_command_ab_test.cpp)
target_link_libraries(graphics_api_motion_command_ab_test
                      PRIVATE mikudancestudio_graphics_scene mikudancestudio_rhi)
add_test(NAME graphics_api_motion_command_ab
         COMMAND graphics_api_motion_command_ab_test)
set_tests_properties(graphics_api_motion_command_ab
                     PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets;MDS_TEST_CAMERA=$ENV{HOME}/Public/mmd_resource/mmd-vmd/桃源恋歌 Mercy镜头数据.vmd;MDS_TEST_MOTION=$ENV{HOME}/Public/mmd_resource/motions/models/恋ダンス/恋/恋_woman(S).vmd")
add_executable(graphics_api_scene_compiler_test
               code/tests/unit/graphics/graphics_api_scene_compiler_test.cpp)
target_link_libraries(graphics_api_scene_compiler_test
                      PRIVATE mikudancestudio_graphics)
target_include_directories(graphics_api_scene_compiler_test
                           PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/graphics)
add_test(NAME graphics_api_scene_compiler COMMAND graphics_api_scene_compiler_test)
set_tests_properties(graphics_api_scene_compiler
                     PROPERTIES LABELS "graphics;headless")
add_executable(graphics_api_scene_command_ab_test
               code/tests/unit/graphics/graphics_api_scene_command_ab_test.cpp)
target_link_libraries(graphics_api_scene_command_ab_test
                      PRIVATE mikudancestudio_graphics_scene mikudancestudio_rhi)
add_test(NAME graphics_api_scene_command_ab
         COMMAND graphics_api_scene_command_ab_test)
set_tests_properties(graphics_api_scene_command_ab
                     PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets;MDS_TEST_CAMERA=$ENV{HOME}/Public/mmd_resource/mmd-vmd/一騎當千Camera.vmd")
add_executable(graphics_api_multiscene_command_ab_test
               code/tests/unit/graphics/graphics_api_multiscene_command_ab_test.cpp)
target_link_libraries(graphics_api_multiscene_command_ab_test
                      PRIVATE mikudancestudio_graphics_scene mikudancestudio_rhi)
add_test(NAME graphics_api_multiscene_command_ab
         COMMAND graphics_api_multiscene_command_ab_test)
set_tests_properties(graphics_api_multiscene_command_ab
                     PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_scene_order_test code/tests/unit/graphics/graphics_api_scene_order_test.cpp)
target_link_libraries(graphics_api_scene_order_test PRIVATE mikudancestudio_graphics_scene
                                                              mikudancestudio_rhi)
add_test(NAME graphics_api_scene_order COMMAND graphics_api_scene_order_test)
set_tests_properties(graphics_api_scene_order PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_multiscene_stress_test
               code/tests/unit/graphics/graphics_api_multiscene_stress_test.cpp)
target_link_libraries(graphics_api_multiscene_stress_test
                      PRIVATE mikudancestudio_graphics_scene mikudancestudio_rhi)
target_include_directories(graphics_api_multiscene_stress_test
                           PRIVATE code/src/render/graphics)
add_test(NAME graphics_api_multiscene_stress COMMAND graphics_api_multiscene_stress_test)
set_tests_properties(graphics_api_multiscene_stress
                     PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_camera_key_single_test
               code/tests/unit/graphics/graphics_api_camera_key_single_test.cpp)
target_link_libraries(graphics_api_camera_key_single_test
                      PRIVATE mikudancestudio_graphics_scene mikudancestudio_rhi)
target_include_directories(graphics_api_camera_key_single_test PRIVATE code/src/render/graphics)
add_test(NAME graphics_api_camera_key_single COMMAND graphics_api_camera_key_single_test)
set_tests_properties(graphics_api_camera_key_single PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_camera_keys_test code/tests/unit/graphics/graphics_api_camera_keys_test.cpp)
target_link_libraries(graphics_api_camera_keys_test PRIVATE mikudancestudio_graphics_scene
                                                            mikudancestudio_rhi)
add_test(NAME graphics_api_camera_keys COMMAND graphics_api_camera_keys_test)
set_tests_properties(graphics_api_camera_keys PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_camera_parent_test code/tests/unit/graphics/graphics_api_camera_parent_test.cpp)
target_link_libraries(graphics_api_camera_parent_test PRIVATE mikudancestudio_graphics_scene
                                                              mikudancestudio_formats
                                                              mikudancestudio_rhi)
add_test(NAME graphics_api_camera_parent COMMAND graphics_api_camera_parent_test)
set_tests_properties(graphics_api_camera_parent PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_camera_manual_test code/tests/unit/graphics/graphics_api_camera_manual_test.cpp)
target_link_libraries(graphics_api_camera_manual_test PRIVATE mikudancestudio_graphics_scene
                                                              mikudancestudio_rhi)
add_test(NAME graphics_api_camera_manual COMMAND graphics_api_camera_manual_test)
set_tests_properties(graphics_api_camera_manual PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_teardown_test code/tests/unit/graphics/graphics_api_teardown_test.cpp)
target_link_libraries(graphics_api_teardown_test PRIVATE mikudancestudio_graphics_scene
                                                          mikudancestudio_rhi)
add_test(NAME graphics_api_teardown COMMAND graphics_api_teardown_test)
set_tests_properties(graphics_api_teardown PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_stress_test code/tests/unit/graphics/graphics_api_stress_test.cpp)
target_link_libraries(graphics_api_stress_test PRIVATE mikudancestudio_graphics_scene
                                                       mikudancestudio_rhi)
target_include_directories(graphics_api_stress_test PRIVATE code/src/render/graphics)
add_test(NAME graphics_api_stress COMMAND graphics_api_stress_test)
set_tests_properties(graphics_api_stress PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT
                     "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets;MDS_TEST_CAMERA=$ENV{HOME}/Public/mmd_resource/mmd-vmd/一騎當千Camera.vmd")
add_executable(graphics_api_frame_lifetime_test code/tests/unit/graphics/graphics_api_frame_lifetime_test.cpp)
target_link_libraries(graphics_api_frame_lifetime_test PRIVATE mikudancestudio_graphics_scene
                                                               mikudancestudio_rhi)
add_test(NAME graphics_api_frame_lifetime COMMAND graphics_api_frame_lifetime_test)
set_tests_properties(graphics_api_frame_lifetime PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_inflight_test code/tests/unit/graphics/graphics_api_inflight_test.cpp)
target_link_libraries(graphics_api_inflight_test PRIVATE mikudancestudio_graphics_scene
                                                          mikudancestudio_rhi)
add_test(NAME graphics_api_inflight COMMAND graphics_api_inflight_test)
set_tests_properties(graphics_api_inflight PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT
                     "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets;MDS_TEST_CAMERA=$ENV{HOME}/Public/mmd_resource/mmd-vmd/一騎當千Camera.vmd")
add_executable(graphics_api_ik_multi_test code/tests/unit/graphics/graphics_api_ik_multi_test.cpp)
target_link_libraries(graphics_api_ik_multi_test PRIVATE mikudancestudio_graphics_scene
                                                         mikudancestudio_formats
                                                         mikudancestudio_rhi)
add_test(NAME graphics_api_ik_multi COMMAND graphics_api_ik_multi_test)
set_tests_properties(graphics_api_ik_multi PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_ik_toggle_test code/tests/unit/graphics/graphics_api_ik_toggle_test.cpp)
target_link_libraries(graphics_api_ik_toggle_test PRIVATE mikudancestudio_graphics_scene
                                                          mikudancestudio_formats
                                                          mikudancestudio_rhi)
add_test(NAME graphics_api_ik_toggle
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_graphics_ik_toggle.py
                 --binary $<TARGET_FILE:graphics_api_ik_toggle_test>
                 --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets)
set_tests_properties(graphics_api_ik_toggle PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_material_test code/tests/unit/graphics/graphics_api_material_test.cpp)
target_link_libraries(graphics_api_material_test PRIVATE mikudancestudio_graphics_scene
                                                          mikudancestudio_formats
                                                          mikudancestudio_rhi)
add_test(NAME graphics_api_material COMMAND graphics_api_material_test)
set_tests_properties(graphics_api_material PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_physics_test code/tests/unit/graphics/graphics_api_physics_test.cpp)
target_link_libraries(graphics_api_physics_test PRIVATE mikudancestudio_graphics_scene
                                                         mikudancestudio_rhi)
target_include_directories(graphics_api_physics_test PRIVATE code/src/render/graphics)
add_test(NAME graphics_api_physics
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_graphics_physics.py
                 --binary $<TARGET_FILE:graphics_api_physics_test>
                 --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets)
set_tests_properties(graphics_api_physics PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_ik_test code/tests/unit/graphics/graphics_api_ik_test.cpp)
target_link_libraries(graphics_api_ik_test PRIVATE mikudancestudio_graphics_scene
                                                    mikudancestudio_formats
                                                    mikudancestudio_rhi)
add_test(NAME graphics_api_ik COMMAND graphics_api_ik_test)
set_tests_properties(graphics_api_ik PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_pmm_v1_test code/tests/unit/graphics/graphics_api_pmm_v1_test.cpp)
target_link_libraries(graphics_api_pmm_v1_test PRIVATE mikudancestudio_graphics_scene
                                                         mikudancestudio_rhi)
target_include_directories(graphics_api_pmm_v1_test PRIVATE code/src/render/graphics)
add_test(NAME graphics_api_pmm_v1
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_graphics_pmm_v1.py
                 --binary $<TARGET_FILE:graphics_api_pmm_v1_test>
                 --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets)
set_tests_properties(graphics_api_pmm_v1 PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_pmm_unicode_test code/tests/unit/graphics/graphics_api_pmm_unicode_test.cpp)
target_link_libraries(graphics_api_pmm_unicode_test PRIVATE mikudancestudio_graphics_scene
                                                              mikudancestudio_rhi)
target_include_directories(graphics_api_pmm_unicode_test PRIVATE code/src/render/graphics)
add_test(NAME graphics_api_pmm_unicode
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_graphics_pmm_unicode.py
                 --binary $<TARGET_FILE:graphics_api_pmm_unicode_test>
                 --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets)
set_tests_properties(graphics_api_pmm_unicode PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_pmm_accessory_test code/tests/unit/graphics/graphics_api_pmm_accessory_test.cpp)
target_link_libraries(graphics_api_pmm_accessory_test PRIVATE mikudancestudio_graphics_scene
                                                                mikudancestudio_rhi)
add_test(NAME graphics_api_pmm_accessory
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_graphics_pmm_accessory.py
                 --binary $<TARGET_FILE:graphics_api_pmm_accessory_test>
                 --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets)
set_tests_properties(graphics_api_pmm_accessory PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_pmm_multi_test code/tests/unit/graphics/graphics_api_pmm_multi_test.cpp)
target_link_libraries(graphics_api_pmm_multi_test PRIVATE mikudancestudio_graphics_scene
                                                           mikudancestudio_rhi)
add_test(NAME graphics_api_pmm_multi
         COMMAND ${Python3_EXECUTABLE}
                 ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_graphics_pmm_multi.py
                 --binary $<TARGET_FILE:graphics_api_pmm_multi_test>
                 --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets)
set_tests_properties(graphics_api_pmm_multi PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77)
add_executable(graphics_api_multiscene_test code/tests/unit/graphics/graphics_api_multiscene_test.cpp)
target_link_libraries(graphics_api_multiscene_test PRIVATE mikudancestudio_graphics_scene
                                                           mikudancestudio_rhi)
add_test(NAME graphics_api_multiscene COMMAND graphics_api_multiscene_test)
set_tests_properties(graphics_api_multiscene PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_motion_extra_test code/tests/unit/graphics/graphics_api_motion_extra_test.cpp)
target_link_libraries(graphics_api_motion_extra_test PRIVATE mikudancestudio_graphics_scene
                                                             mikudancestudio_formats
                                                             mikudancestudio_rhi)
add_test(NAME graphics_api_motion_extra COMMAND graphics_api_motion_extra_test)
set_tests_properties(graphics_api_motion_extra PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_motion_test code/tests/unit/graphics/graphics_api_motion_test.cpp)
target_link_libraries(graphics_api_motion_test PRIVATE mikudancestudio_graphics_scene
                                                       mikudancestudio_formats
                                                       mikudancestudio_rhi)
add_test(NAME graphics_api_motion COMMAND graphics_api_motion_test)
set_tests_properties(graphics_api_motion PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_camera_test code/tests/unit/graphics/graphics_api_camera_test.cpp)
target_link_libraries(graphics_api_camera_test PRIVATE mikudancestudio_graphics_scene
                                                       mikudancestudio_rhi)
add_test(NAME graphics_api_camera COMMAND graphics_api_camera_test)
set_tests_properties(graphics_api_camera PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_scene_test code/tests/unit/graphics/graphics_api_scene_test.cpp)
target_link_libraries(graphics_api_scene_test PRIVATE mikudancestudio_graphics_scene
                                                      mikudancestudio_rhi)
add_test(NAME graphics_api_scene COMMAND graphics_api_scene_test)
set_tests_properties(graphics_api_scene PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(graphics_api_model_test code/tests/unit/graphics/graphics_api_model_test.cpp)
target_link_libraries(graphics_api_model_test PRIVATE mikudancestudio_graphics
                                                      mikudancestudio_scene_render
                                                      mikudancestudio_rhi)
add_test(NAME graphics_api_model COMMAND graphics_api_model_test)
set_tests_properties(graphics_api_model PROPERTIES LABELS "graphics;gpu;model"
                     SKIP_RETURN_CODE 77
                     ENVIRONMENT "MDS_TEST_ASSETS=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(text_encoding_test code/tests/unit/io/text_encoding_test.cpp)
target_link_libraries(text_encoding_test PRIVATE mikudancestudio_formats)
add_test(NAME text_encoding COMMAND text_encoding_test)
set_tests_properties(text_encoding PROPERTIES LABELS "headless;portable;p2")
add_executable(cpu_bone_kernel_test code/tests/unit/simulation/cpu_bone_kernel_test.cpp)
target_link_libraries(cpu_bone_kernel_test PRIVATE mikudancestudio_cpu_math)
add_test(NAME cpu_bone_kernel COMMAND cpu_bone_kernel_test)
set_tests_properties(cpu_bone_kernel PROPERTIES LABELS "headless;portable;p2")
add_executable(cpu_math_test code/tests/unit/simulation/cpu_math_test.cpp)
target_link_libraries(cpu_math_test PRIVATE mikudancestudio_cpu_math)
add_test(NAME cpu_math COMMAND cpu_math_test)
set_tests_properties(cpu_math PROPERTIES LABELS "headless;portable;p1")
add_executable(model_runtime_features_test code/tests/unit/model/model_runtime_features_test.cpp)
target_link_libraries(model_runtime_features_test PRIVATE mikudancestudio_model_runtime)
add_test(NAME model_runtime_features COMMAND model_runtime_features_test)
set_tests_properties(model_runtime_features PROPERTIES LABELS "headless;portable;p2")
add_executable(model_runtime_reuse_test code/tests/unit/model/model_runtime_reuse_test.cpp)
target_link_libraries(model_runtime_reuse_test PRIVATE mikudancestudio_model_runtime)
add_test(NAME model_runtime_reuse COMMAND model_runtime_reuse_test)
set_tests_properties(model_runtime_reuse PROPERTIES LABELS "headless;portable;p4;performance" TIMEOUT 120)
add_executable(accessory_resource_test code/tests/unit/model/accessory_resource_test.cpp)
target_link_libraries(accessory_resource_test PRIVATE mikudancestudio_model_runtime)
add_test(NAME accessory_resource COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_runtime_cpu_scene.py --test $<TARGET_FILE:accessory_resource_test>)
set_tests_properties(accessory_resource PROPERTIES LABELS "headless;portable;p2;p4")
add_test(NAME cp932_mapping COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/code/tools/build/generate_cp932_table.py --check)
set_tests_properties(cp932_mapping PROPERTIES LABELS "headless;portable;p2")
if(WIN32)
    add_executable(text_encoding_native_test code/tests/unit/io/text_encoding_native_test.cpp)
    target_link_libraries(text_encoding_native_test PRIVATE mikudancestudio_formats)
    add_test(NAME text_encoding_native COMMAND text_encoding_native_test)
    set_tests_properties(text_encoding_native PROPERTIES LABELS "headless;portable;p2")
endif()
add_executable(model_runtime_test code/tests/unit/model/model_runtime_test.cpp)
target_link_libraries(model_runtime_test PRIVATE mikudancestudio_model_runtime)
add_test(NAME model_runtime COMMAND model_runtime_test)
set_tests_properties(model_runtime PROPERTIES LABELS "headless;portable;p1")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME model_runtime_cli COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/code/tools/analyze/check_model_runtime.py
    --program $<TARGET_FILE:mds_model_cli> --output ${CMAKE_CURRENT_BINARY_DIR}/p1)
add_test(NAME model_runtime_dependencies COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/code/tools/analyze/audit_model_runtime.py
    --program $<TARGET_FILE:mds_model_cli>
    --manifest ${CMAKE_CURRENT_BINARY_DIR}/generated/model_runtime_targets.json
    --output ${CMAKE_CURRENT_BINARY_DIR}/p1-dependencies.json)
set_tests_properties(model_runtime_cli model_runtime_dependencies PROPERTIES LABELS "headless;portable;p1")
include(code/cmake/MmeTests.cmake)
mds_add_mme_tests()
include(code/cmake/MmeRenderTests.cmake)
include(code/cmake/RayPassTests.cmake)
mds_add_ray_test(ray_pass_fixture_self KIND structure
    SOURCES code/tests/unit/rt/ray_pass_fixture_self_test.cpp
    LIBS mikudancestudio_graphics)
# Same assertions on a real device; skips (77) where Vulkan is unavailable.
mds_add_ray_test(ray_pass_fixture_self_vulkan KIND pixel
    SOURCES code/tests/unit/rt/ray_pass_fixture_self_test.cpp
    LIBS mikudancestudio_graphics
    ENVIRONMENT "MDS_RAY_TEST_DEVICE=vulkan")
# Placeholder A/B that exercises the KIND ab registration path; the real
# pass-level A/B replaces its clear passes, not its shape.
mds_add_ray_test(ray_ab_skeleton KIND ab
    SOURCES code/tests/unit/rt/ray_ab_skeleton_test.cpp
    LIBS mikudancestudio_graphics)
add_executable(rhi_shader_contract_test code/tests/unit/rhi/rhi_shader_contract_test.cpp)
target_link_libraries(rhi_shader_contract_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_shader_contract COMMAND rhi_shader_contract_test)
add_executable(rhi_render_mips_test code/tests/unit/rhi/rhi_render_mips_test.cpp)
target_link_libraries(rhi_render_mips_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_render_mips_contract COMMAND rhi_render_mips_test null)
add_executable(rhi_sampler_lod_test code/tests/unit/rhi/rhi_sampler_lod_test.cpp)
target_link_libraries(rhi_sampler_lod_test PRIVATE mikudancestudio_rhi)
add_executable(rhi_wireframe_test code/tests/unit/rhi/rhi_wireframe_test.cpp)
target_link_libraries(rhi_wireframe_test PRIVATE mikudancestudio_rhi)
add_executable(rhi_msaa_test code/tests/unit/rhi/rhi_msaa_test.cpp)
target_link_libraries(rhi_msaa_test PRIVATE mikudancestudio_rhi)
set(MDS_LOD_BACKENDS)
if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D11)
    list(APPEND MDS_LOD_BACKENDS dx11 dx11-software)
endif()
if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D12)
    list(APPEND MDS_LOD_BACKENDS dx12 dx12-software)
endif()
if(MIKUDANCESTUDIO_RHI_VULKAN)
    list(APPEND MDS_LOD_BACKENDS vulkan vulkan-software)
endif()
if(MIKUDANCESTUDIO_RHI_METAL)
    list(APPEND MDS_LOD_BACKENDS metal)
endif()
foreach(api IN LISTS MDS_LOD_BACKENDS)
    add_test(NAME rhi_sampler_lod_${api} COMMAND rhi_sampler_lod_test ${api})
    set(MDS_LOD_LABELS "offscreen;rhi;material")
    # Required CI profiles are explicit: WARP on Windows, lavapipe on
    # Linux and native Metal on macOS. Hardware profiles remain runnable
    # separately and never silently substitute a different driver.
    if(api MATCHES "^dx1[12]-software$" OR api STREQUAL "metal" OR
       (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND api STREQUAL "vulkan-software"))
        list(APPEND MDS_LOD_LABELS p4)
    endif()
    set_tests_properties(rhi_sampler_lod_${api} PROPERTIES TIMEOUT 90
        RUN_SERIAL TRUE LABELS "${MDS_LOD_LABELS}")
    add_test(NAME rhi_msaa_${api} COMMAND rhi_msaa_test ${api})
    set_tests_properties(rhi_msaa_${api} PROPERTIES TIMEOUT 120
        RUN_SERIAL TRUE LABELS "${MDS_LOD_LABELS};msaa;${api}")
    add_test(NAME rhi_wireframe_${api} COMMAND rhi_wireframe_test ${api})
    set_tests_properties(rhi_wireframe_${api} PROPERTIES TIMEOUT 120
        RUN_SERIAL TRUE LABELS "${MDS_LOD_LABELS}")
endforeach()
add_executable(rhi_shared_targets_test code/tests/unit/rhi/rhi_shared_targets_test.cpp)
target_link_libraries(rhi_shared_targets_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_shared_targets COMMAND rhi_shared_targets_test)
add_executable(rhi_mrt_contract_test code/tests/unit/rhi/rhi_mrt_contract_test.cpp)
target_link_libraries(rhi_mrt_contract_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_mrt_contract COMMAND rhi_mrt_contract_test)
if(MIKUDANCESTUDIO_RHI_VULKAN)
    add_executable(rhi_vulkan_test code/tests/unit/rhi/rhi_vulkan_test.cpp)
    target_link_libraries(rhi_vulkan_test PRIVATE mikudancestudio_rhi)
    add_test(NAME rhi_vulkan_resources COMMAND rhi_vulkan_test)
    add_test(NAME rhi_vulkan_validation COMMAND rhi_vulkan_test validation)
    set_tests_properties(rhi_vulkan_resources rhi_vulkan_validation PROPERTIES TIMEOUT 90 LABELS "offscreen;vulkan")
    set_tests_properties(rhi_vulkan_validation PROPERTIES SKIP_RETURN_CODE 77)
endif()
add_executable(self_shadow_compare_test code/tests/unit/graphics/self_shadow_compare_test.cpp)
target_link_libraries(self_shadow_compare_test PRIVATE mikudancestudio_rhi)
add_test(NAME self_shadow_compare COMMAND self_shadow_compare_test)
add_executable(rhi_render_pass_test code/tests/unit/rhi/rhi_render_pass_test.cpp)
target_link_libraries(rhi_render_pass_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_render_pass COMMAND rhi_render_pass_test)
add_executable(rhi_frame_passes_test code/tests/unit/rhi/rhi_frame_passes_test.cpp)
target_link_libraries(rhi_frame_passes_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_frame_passes COMMAND rhi_frame_passes_test)
add_executable(graphics_null_smoke_test code/tests/unit/graphics/graphics_null_smoke_test.cpp)
target_link_libraries(graphics_null_smoke_test PRIVATE mikudancestudio_graphics)
add_test(NAME graphics_null_smoke COMMAND graphics_null_smoke_test)
set_tests_properties(graphics_null_smoke PROPERTIES LABELS "graphics;headless;null")
add_executable(rhi_compute_contract_test code/tests/unit/rhi/rhi_compute_contract_test.cpp)
target_link_libraries(rhi_compute_contract_test PRIVATE mikudancestudio_rhi)
if(WIN32)
    # The contract test compiles one program to DXBC in-process to cover the
    # precompiled-blob path without a build-time shader fixture.
    target_link_libraries(rhi_compute_contract_test PRIVATE d3dcompiler)
endif()
add_test(NAME rhi_compute_contract COMMAND rhi_compute_contract_test)
set_tests_properties(rhi_compute_contract PROPERTIES LABELS "rhi;headless;phase4")
if(WIN32)
    # DXIL contract fixture: cs_6_0 has no D3DReflect path, so the test proves
    # the read-only hint maps t0/u1/b2 correctly on D3D12 and that D3D11 rejects
    # DXIL instead of misbinding it.
    if(MDS_DXC)
        set(contract_dxc "${MDS_DXC}")
    else()
        find_program(contract_dxc dxc HINTS "$ENV{VULKAN_SDK}/Bin")
    endif()
    if(contract_dxc)
        set(dxil_contract_header "${CMAKE_CURRENT_BINARY_DIR}/generated/dxil_contract.hpp")
        add_custom_command(OUTPUT "${dxil_contract_header}"
            COMMAND "${contract_dxc}" -T cs_6_0 -E DxilCS -Fh "${dxil_contract_header}"
                -Vn "dxil_contract_cs"
                "${CMAKE_CURRENT_SOURCE_DIR}/code/tests/data/shaders/dxil_contract.hlsl"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/code/tests/data/shaders/dxil_contract.hlsl" VERBATIM)
        foreach(dxil_target rhi_compute_contract_test graphics_compute_test)
            target_sources(${dxil_target} PRIVATE "${dxil_contract_header}")
            target_include_directories(${dxil_target} PRIVATE
                "${CMAKE_CURRENT_BINARY_DIR}/generated")
            target_compile_definitions(${dxil_target} PRIVATE MDS_DXIL_CONTRACT=1)
        endforeach()
    endif()
endif()
# RHI is the only backend boundary: fail when native D3D11/D3D12/DXGI headers
# leak back into application, editor or pass code. The baseline is empty since
# S3 moved the scheme-2 worker onto rhi::Device.
if(Python3_Interpreter_FOUND)
    add_test(NAME rhi_boundary
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/code/scripts/check_rhi_boundary.py" --strict)
    set_tests_properties(rhi_boundary PROPERTIES LABELS "rhi;headless;lint")
endif()
add_executable(rhi_render_graph_test code/tests/unit/rhi/rhi_render_graph_test.cpp)
target_link_libraries(rhi_render_graph_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_render_graph COMMAND rhi_render_graph_test)
set_tests_properties(rhi_render_graph PROPERTIES LABELS "rhi;frame;headless")
add_executable(rhi_copy_texture_test code/tests/unit/rhi/rhi_copy_texture_test.cpp)
target_link_libraries(rhi_copy_texture_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_copy_texture COMMAND rhi_copy_texture_test)
set_tests_properties(rhi_copy_texture PROPERTIES LABELS "rhi;frame;headless")
add_executable(rhi_scene_frame_test code/tests/unit/rhi/rhi_scene_frame_test.cpp)
target_link_libraries(rhi_scene_frame_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_scene_frame COMMAND rhi_scene_frame_test)
add_executable(rhi_scene_passes_test code/tests/unit/rhi/rhi_scene_passes_test.cpp)
target_link_libraries(rhi_scene_passes_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_scene_passes COMMAND rhi_scene_passes_test)
add_executable(rhi_scene_renderer_test code/tests/unit/rhi/rhi_scene_renderer_test.cpp)
target_link_libraries(rhi_scene_renderer_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_scene_renderer COMMAND rhi_scene_renderer_test)
set_tests_properties(rhi_scene_renderer PROPERTIES LABELS "rhi;offscreen;p4")
add_executable(rhi_dynamic_buffer_test code/tests/unit/rhi/rhi_dynamic_buffer_test.cpp)
target_link_libraries(rhi_dynamic_buffer_test PRIVATE mikudancestudio_rhi)
set(MDS_DYNAMIC_BACKENDS)
if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D11)
    list(APPEND MDS_DYNAMIC_BACKENDS dx11 dx11-warp)
endif()
if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D12)
    list(APPEND MDS_DYNAMIC_BACKENDS dx12 dx12-warp dx12-debug dx12-warp-debug)
endif()
if(MIKUDANCESTUDIO_RHI_VULKAN)
    list(APPEND MDS_DYNAMIC_BACKENDS vulkan vulkan-debug)
endif()
foreach(api IN LISTS MDS_DYNAMIC_BACKENDS)
    add_test(NAME rhi_dynamic_buffer_${api} COMMAND rhi_dynamic_buffer_test ${api})
    set_tests_properties(rhi_dynamic_buffer_${api} PROPERTIES TIMEOUT 120
        SKIP_RETURN_CODE 77 RUN_SERIAL TRUE LABELS "offscreen;dynamic-buffer")
endforeach()
add_executable(rhi_model_geometry_test code/tests/unit/rhi/rhi_model_geometry_test.cpp)
target_link_libraries(rhi_model_geometry_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_model_geometry COMMAND rhi_model_geometry_test)
add_executable(rhi_model_inputs_test code/tests/unit/rhi/rhi_model_inputs_test.cpp)
target_link_libraries(rhi_model_inputs_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_model_inputs COMMAND rhi_model_inputs_test)
set_tests_properties(rhi_model_inputs PROPERTIES LABELS "p3;p4;headless")
if(MIKUDANCESTUDIO_RHI_VULKAN OR MIKUDANCESTUDIO_RHI_METAL OR (WIN32 AND MIKUDANCESTUDIO_RHI_D3D11 AND MIKUDANCESTUDIO_RHI_D3D12))
    add_executable(rhi_frame_budget_test code/tests/unit/rhi/rhi_frame_budget_test.cpp)
    target_link_libraries(rhi_frame_budget_test PRIVATE mikudancestudio_rhi)
    add_test(NAME rhi_frame_budget COMMAND rhi_frame_budget_test)
    set_tests_properties(rhi_frame_budget PROPERTIES LABELS "p4;offscreen;gpu" TIMEOUT 120)
    add_executable(rhi_post_process_test code/tests/unit/rhi/rhi_post_process_test.cpp)
    add_executable(rhi_generic_shader_test code/tests/unit/rhi/rhi_generic_shader_test.cpp)
    add_executable(rhi_mrt_hdr_test code/tests/unit/rhi/rhi_mrt_hdr_test.cpp)
    target_link_libraries(rhi_mrt_hdr_test PRIVATE mikudancestudio_rhi)
    target_link_libraries(rhi_generic_shader_test PRIVATE mikudancestudio_rhi)
    target_link_libraries(rhi_post_process_test PRIVATE mikudancestudio_rhi)
    if(WIN32)
        add_executable(rhi_screen_capture_test code/tests/unit/rhi/rhi_screen_capture_test.cpp)
        target_link_libraries(rhi_screen_capture_test PRIVATE mikudancestudio_rhi d3d9 user32)
    endif()
    set(MDS_POST_BACKENDS)
    if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D11 AND MIKUDANCESTUDIO_RHI_D3D12)
        list(APPEND MDS_POST_BACKENDS dx11 dx12 dx12-debug dx11-measured dx12-measured)
    endif()
    if(MIKUDANCESTUDIO_RHI_VULKAN)
        list(APPEND MDS_POST_BACKENDS vulkan vulkan-debug)
    endif()
    foreach(api IN LISTS MDS_POST_BACKENDS)
        add_test(NAME rhi_mrt_hdr_${api} COMMAND rhi_mrt_hdr_test ${api})
        set_tests_properties(rhi_mrt_hdr_${api} PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77
            LABELS "offscreen;rhi;MRT;HDR" RUN_SERIAL TRUE)
        if(WIN32)
            add_test(NAME rhi_screen_capture_${api} COMMAND rhi_screen_capture_test ${api})
            set_tests_properties(rhi_screen_capture_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;screen-texture")
        endif()
        add_test(NAME rhi_post_process_${api} COMMAND rhi_post_process_test ${api})
        if(NOT api MATCHES "measured")
            add_test(NAME rhi_render_mips_${api} COMMAND rhi_render_mips_test ${api})
            set_tests_properties(rhi_render_mips_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;rhi;mips" RUN_SERIAL TRUE)
        endif()
        add_test(NAME rhi_generic_shader_${api} COMMAND rhi_generic_shader_test ${api})
        set_tests_properties(rhi_generic_shader_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;shaders")
        set_tests_properties(rhi_post_process_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;postprocess")
    endforeach()
    add_executable(rhi_multipass_gpu_test code/tests/unit/rhi/rhi_multipass_gpu_test.cpp)
    target_link_libraries(rhi_multipass_gpu_test PRIVATE mikudancestudio_rhi)
endif()
if(MIKUDANCESTUDIO_RHI_VULKAN)
    add_test(NAME rhi_multipass_vulkan_hardware COMMAND rhi_multipass_gpu_test vulkan-hardware)
    add_test(NAME rhi_multipass_vulkan_validation COMMAND rhi_multipass_gpu_test vulkan-hardware-debug)
    set_tests_properties(rhi_multipass_vulkan_hardware rhi_multipass_vulkan_validation PROPERTIES TIMEOUT 90 LABELS "offscreen;vulkan")
    set_tests_properties(rhi_multipass_vulkan_validation PROPERTIES SKIP_RETURN_CODE 77)
endif()
if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D11 AND MIKUDANCESTUDIO_RHI_D3D12)
    if(MIKUDANCESTUDIO_RHI_VULKAN)
        add_executable(rhi_hidden_presentation_test code/tests/unit/rhi/rhi_hidden_presentation_test.cpp)
        target_link_libraries(rhi_hidden_presentation_test PRIVATE mikudancestudio_rhi user32)
        foreach(api dx11 dx12 vulkan)
            add_test(NAME rhi_hidden_presentation_${api} COMMAND rhi_hidden_presentation_test ${api})
            set_tests_properties(rhi_hidden_presentation_${api} PROPERTIES TIMEOUT 120 LABELS "hidden;presentation")
        endforeach()
        add_test(NAME rhi_hidden_presentation_vulkan_validation COMMAND rhi_hidden_presentation_test vulkan-debug)
        set_tests_properties(rhi_hidden_presentation_vulkan_validation PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77 LABELS "hidden;presentation;vulkan")
        add_executable(rhi_material_sampling_test code/tests/unit/rhi/rhi_material_sampling_test.cpp)
        target_link_libraries(rhi_material_sampling_test PRIVATE mikudancestudio_rhi)
        add_test(NAME rhi_material_sampling COMMAND rhi_material_sampling_test)
        set_tests_properties(rhi_material_sampling PROPERTIES TIMEOUT 120 LABELS "offscreen;vulkan;bounded")
        add_test(NAME rhi_material_specular COMMAND rhi_material_sampling_test specular)
        set_tests_properties(rhi_material_specular PROPERTIES TIMEOUT 60 LABELS "offscreen;vulkan;material" RUN_SERIAL TRUE)
    endif()
    foreach(api IN ITEMS dx11 dx12)
        foreach(driver IN ITEMS warp hardware)
            add_test(NAME rhi_multipass_${api}_${driver} COMMAND rhi_multipass_gpu_test ${api}-${driver})
            set_tests_properties(rhi_multipass_${api}_${driver} PROPERTIES TIMEOUT 90 LABELS "offscreen")
        endforeach()
    endforeach()
    add_test(NAME rhi_multipass_dx12_debug_warp COMMAND rhi_multipass_gpu_test dx12-warp-debug)
    set_tests_properties(rhi_multipass_dx12_debug_warp PROPERTIES TIMEOUT 90 LABELS "offscreen")
    add_executable(rhi_scene_preview_test code/tests/unit/rhi/rhi_scene_preview_test.cpp)
    target_link_libraries(rhi_scene_preview_test PRIVATE mikudancestudio_rhi user32)
    foreach(api IN ITEMS dx11 dx12)
        foreach(driver IN ITEMS warp hardware)
            add_test(NAME rhi_preview_${api}_${driver} COMMAND rhi_scene_preview_test ${api}-${driver})
            set_tests_properties(rhi_preview_${api}_${driver} PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE LABELS "hidden;presentation")
        endforeach()
    endforeach()
    add_executable(rhi_backend_scene_test code/tests/unit/rhi/rhi_backend_scene_test.cpp)
    target_link_libraries(rhi_backend_scene_test PRIVATE mikudancestudio_rhi user32)
    foreach(api IN ITEMS dx11 dx12)
        foreach(driver IN ITEMS warp hardware)
            add_test(NAME rhi_resident_${api}_${driver} COMMAND rhi_backend_scene_test --${api}-${driver})
            set_tests_properties(rhi_resident_${api}_${driver} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        endforeach()
    endforeach()
    foreach(driver IN ITEMS warp hardware)
        add_test(NAME rhi_resident_dx12_debug_${driver} COMMAND rhi_backend_scene_test --dx12-${driver}-debug)
        set_tests_properties(rhi_resident_dx12_debug_${driver} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    endforeach()
    foreach(api IN ITEMS dx11 dx12)
        add_test(NAME rhi_specular_policy_${api}_warp COMMAND rhi_backend_scene_test --${api}-warp-debug-specular)
        set_tests_properties(rhi_specular_policy_${api}_warp PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    endforeach()
endif()
add_executable(explicit_clip_geometry_test code/tests/unit/graphics/explicit_clip_geometry_test.cpp)
add_test(NAME explicit_clip_geometry COMMAND explicit_clip_geometry_test)
if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D11)
    add_executable(rhi_d3d11_lifecycle_test code/tests/unit/rhi/rhi_d3d11_lifecycle_test.cpp)
    target_link_libraries(rhi_d3d11_lifecycle_test PRIVATE mikudancestudio_rhi user32)
    add_executable(rhi_d3d11_multimaterial_test code/tests/unit/rhi/rhi_d3d11_multimaterial_test.cpp)
    target_link_libraries(rhi_d3d11_multimaterial_test PRIVATE mikudancestudio_rhi user32)
    add_executable(rhi_d3d11_viewport_test code/tests/unit/rhi/rhi_d3d11_viewport_test.cpp)
    target_link_libraries(rhi_d3d11_viewport_test PRIVATE mikudancestudio_rhi user32)
    foreach(driver IN ITEMS warp hardware)
        add_test(NAME rhi_d3d11_compatibility_lifecycle_${driver} COMMAND rhi_d3d11_lifecycle_test
            --compatibility-${driver} ${CMAKE_CURRENT_BINARY_DIR}/dx11-compatibility-lifecycle-evidence)
        set_tests_properties(rhi_d3d11_compatibility_lifecycle_${driver} PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 90 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        add_test(NAME rhi_d3d11_viewport_${driver} COMMAND rhi_d3d11_viewport_test --${driver})
        set_tests_properties(rhi_d3d11_viewport_${driver} PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        add_test(NAME rhi_d3d11_multimaterial_${driver} COMMAND rhi_d3d11_multimaterial_test
            --${driver} ${CMAKE_CURRENT_BINARY_DIR}/dx11-multimaterial-evidence)
        set_tests_properties(rhi_d3d11_multimaterial_${driver} PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 90 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        add_test(NAME rhi_d3d11_lifecycle_${driver} COMMAND rhi_d3d11_lifecycle_test
            --${driver} ${CMAKE_CURRENT_BINARY_DIR}/dx11-lifecycle-evidence)
        set_tests_properties(rhi_d3d11_lifecycle_${driver} PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 90 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    endforeach()
endif()
if(WIN32)
    add_executable(rhi_d3d11_shader_inputs_test code/tests/unit/rhi/rhi_d3d11_shader_inputs_test.cpp)
    target_link_libraries(rhi_d3d11_shader_inputs_test PRIVATE mikudancestudio_rhi d3d11 d3dcompiler)
    add_test(NAME rhi_d3d11_shader_inputs COMMAND rhi_d3d11_shader_inputs_test)
    set_tests_properties(rhi_d3d11_shader_inputs PROPERTIES SKIP_RETURN_CODE 77)
endif()
if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D9)
    add_executable(rhi_d3d9_replay_conversion_test code/tests/unit/rhi/rhi_d3d9_replay_conversion_test.cpp)
    target_link_libraries(rhi_d3d9_replay_conversion_test PRIVATE mikudancestudio_rhi)
    add_test(NAME rhi_d3d9_replay_conversion COMMAND rhi_d3d9_replay_conversion_test)
    add_test(NAME rhi_d3d9_null_texture_native COMMAND rhi_d3d9_replay_conversion_test --native-null)
    set_tests_properties(rhi_d3d9_null_texture_native PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    add_test(NAME rhi_d3d9_mip_capture_native COMMAND rhi_d3d9_replay_conversion_test --native-mips)
    set_tests_properties(rhi_d3d9_mip_capture_native PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    if(MIKUDANCESTUDIO_RHI_D3D11)
        target_include_directories(rhi_d3d9_replay_conversion_test PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
        target_sources(rhi_d3d9_replay_conversion_test PRIVATE code/tests/support/rhi_d3d11_w_candidate_backend.cpp)
        add_test(NAME rhi_shared_clip_depth_hardware COMMAND rhi_d3d9_replay_conversion_test --shared-clip-smoke)
        set_tests_properties(rhi_shared_clip_depth_hardware PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        add_test(NAME rhi_explicit_z_shader_hardware COMMAND rhi_d3d9_replay_conversion_test --z-explicit-smoke)
        set_tests_properties(rhi_explicit_z_shader_hardware PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        add_test(NAME rhi_shared_color_hardware COMMAND rhi_d3d9_replay_conversion_test --shared-color-smoke)
        set_tests_properties(rhi_shared_color_hardware PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        add_test(NAME rhi_lighting_order_hardware COMMAND rhi_d3d9_replay_conversion_test --lighting-order-smoke)
        add_test(NAME rhi_final_modulate_hardware COMMAND rhi_d3d9_replay_conversion_test --final-modulate-smoke ${CMAKE_CURRENT_BINARY_DIR}/final-modulate-evidence)
        set_tests_properties(rhi_final_modulate_hardware PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        set_tests_properties(rhi_lighting_order_hardware PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        add_test(NAME rhi_normal_precision_hardware COMMAND rhi_d3d9_replay_conversion_test --normal-precision-smoke ${CMAKE_CURRENT_BINARY_DIR}/normal-precision-smoke)
        set_tests_properties(rhi_normal_precision_hardware PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        add_test(NAME rhi_normal_transforms_hardware COMMAND rhi_d3d9_replay_conversion_test --normal-transforms ${CMAKE_CURRENT_BINARY_DIR}/normal-transform-evidence)
        add_test(NAME rhi_texture_fma_scope_hardware COMMAND rhi_d3d9_replay_conversion_test --texture-fma-scope ${CMAKE_CURRENT_BINARY_DIR}/texture-fma-evidence)
        set_tests_properties(rhi_texture_fma_scope_hardware PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        add_test(NAME rhi_specular_scope_hardware COMMAND rhi_d3d9_replay_conversion_test --model-specular-scope ${CMAKE_CURRENT_BINARY_DIR}/specular-scope-evidence)
        set_tests_properties(rhi_specular_scope_hardware PROPERTIES TIMEOUT 900 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        set_tests_properties(rhi_normal_transforms_hardware PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        # Validates repeatability, CPU/GPU arithmetic and shared-clip
        # controls. Native-equivalence qualification is reported separately.
        add_test(NAME rhi_independent_xy_controls COMMAND rhi_d3d9_replay_conversion_test
            --xy-independent-controls ${CMAKE_CURRENT_BINARY_DIR}/independent-xy-evidence)
        set_tests_properties(rhi_independent_xy_controls PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        add_test(NAME rhi_d3d11_compatibility_generated COMMAND rhi_d3d9_replay_conversion_test
            --dx11-compatibility-generated ${CMAKE_CURRENT_BINARY_DIR}/dx11-compatibility-generated)
        set_tests_properties(rhi_d3d11_compatibility_generated PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        foreach(driver IN ITEMS warp hardware)
            add_test(NAME rhi_d3d9_ground_${driver} COMMAND rhi_d3d9_replay_conversion_test --ground-${driver})
            set_tests_properties(rhi_d3d9_ground_${driver} PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
            add_test(NAME rhi_d3d9_replay_conversion_${driver} COMMAND rhi_d3d9_replay_conversion_test --${driver})
            set_tests_properties(rhi_d3d9_replay_conversion_${driver} PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
            add_test(NAME rhi_d3d9_null_texture_${driver} COMMAND rhi_d3d9_replay_conversion_test --null-${driver})
            set_tests_properties(rhi_d3d9_null_texture_${driver} PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
            add_test(NAME rhi_d3d9_mip_capture_${driver} COMMAND rhi_d3d9_replay_conversion_test --mips-${driver})
            set_tests_properties(rhi_d3d9_mip_capture_${driver} PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
            add_test(NAME rhi_d3d9_shadow_${driver} COMMAND rhi_d3d9_replay_conversion_test --shadow-${driver})
            set_tests_properties(rhi_d3d9_shadow_${driver} PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
            add_test(NAME rhi_d3d11_shadow_oracle_${driver} COMMAND rhi_d3d9_replay_conversion_test --shadow-adapter-${driver})
            set_tests_properties(rhi_d3d11_shadow_oracle_${driver} PROPERTIES TIMEOUT 90 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        endforeach()
    endif()
    add_executable(rhi_d3d11_material_pixel_test code/tests/unit/rhi/rhi_d3d11_material_pixel_test.cpp)
    target_link_libraries(rhi_d3d11_material_pixel_test PRIVATE mikudancestudio_rhi d3d11 d3dcompiler user32)
    target_compile_definitions(rhi_d3d11_material_pixel_test PRIVATE MDS_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/shaders")
    add_test(NAME rhi_d3d11_material_pixel COMMAND rhi_d3d11_material_pixel_test)
    set_tests_properties(rhi_d3d11_material_pixel PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME rhi_d3d11_material_pixel_hardware COMMAND rhi_d3d11_material_pixel_test --hardware --linear)
    add_test(NAME rhi_d3d11_material_pixel_constant COMMAND rhi_d3d11_material_pixel_test --precision constant)
    add_test(NAME rhi_d3d11_material_pixel_translucent COMMAND rhi_d3d11_material_pixel_test --precision translucent)
    set_tests_properties(rhi_d3d11_material_pixel_hardware rhi_d3d11_material_pixel_constant
        rhi_d3d11_material_pixel_translucent PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(rhi_d3d11_real_batch_test code/tests/unit/rhi/rhi_d3d11_real_batch_test.cpp)
    if(MIKUDANCESTUDIO_RHI_D3D11)
        find_package(Python3 COMPONENTS Interpreter REQUIRED)
        add_test(NAME rhi_d3d11_model_adapter COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/code/tools/capture/run_rhi_model_adapter.py
            --executable $<TARGET_FILE:rhi_d3d11_real_batch_test>
            --output ${CMAKE_CURRENT_BINARY_DIR}/rhi-model-adapter-evidence)
        set_tests_properties(rhi_d3d11_model_adapter PROPERTIES SKIP_RETURN_CODE 77
            TIMEOUT 210 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    endif()
    target_link_libraries(rhi_d3d11_real_batch_test PRIVATE mikudancestudio_rhi d3d11 d3dcompiler user32)
    target_compile_definitions(rhi_d3d11_real_batch_test PRIVATE MDS_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/shaders")
    add_executable(rhi_d3d11_model_vertex_test code/tests/unit/rhi/rhi_d3d11_model_vertex_test.cpp)
    target_link_libraries(rhi_d3d11_model_vertex_test PRIVATE mikudancestudio_rhi d3d11 d3dcompiler)
    target_compile_definitions(rhi_d3d11_model_vertex_test PRIVATE MDS_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/shaders")
    add_test(NAME rhi_d3d11_model_vertex COMMAND rhi_d3d11_model_vertex_test)
    set_tests_properties(rhi_d3d11_model_vertex PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME rhi_d3d11_model_vertex_byte COMMAND rhi_d3d11_model_vertex_test --vertex-byte)
    set_tests_properties(rhi_d3d11_model_vertex_byte PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(rhi_d3d9_msaa_history_test code/tests/unit/rhi/rhi_d3d9_msaa_history_test.cpp)
    target_link_libraries(rhi_d3d9_msaa_history_test PRIVATE mikudancestudio_rhi d3d9 d3dcompiler user32)
    add_test(NAME rhi_d3d9_msaa_history_capability COMMAND rhi_d3d9_msaa_history_test ${CMAKE_CURRENT_BINARY_DIR}/msaa-history-capabilities)
    add_test(NAME rhi_d3d9_geometry_planes COMMAND rhi_d3d9_msaa_history_test ${CMAKE_CURRENT_BINARY_DIR}/geometry-planes --geometry-planes)
    set_tests_properties(rhi_d3d9_geometry_planes PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    add_test(NAME rhi_d3d9_triangle_orders COMMAND rhi_d3d9_msaa_history_test ${CMAKE_CURRENT_BINARY_DIR}/triangle-orders --triangle-orders)
    set_tests_properties(rhi_d3d9_triangle_orders PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    add_test(NAME rhi_d3d9_float_sweep COMMAND rhi_d3d9_msaa_history_test ${CMAKE_CURRENT_BINARY_DIR}/float-sweep --float-sweep)
    set_tests_properties(rhi_d3d9_float_sweep PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    add_test(NAME rhi_d3d9_float_interpolation COMMAND rhi_d3d9_msaa_history_test ${CMAKE_CURRENT_BINARY_DIR}/float-interpolation --float-interpolation)
    set_tests_properties(rhi_d3d9_float_interpolation PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    add_test(NAME rhi_d3d9_edge_quantization COMMAND rhi_d3d9_msaa_history_test ${CMAKE_CURRENT_BINARY_DIR}/edge-quantization --edge-quantization)
    set_tests_properties(rhi_d3d9_edge_quantization PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    add_test(NAME rhi_d3d9_prelit_interpolation COMMAND rhi_d3d9_msaa_history_test ${CMAKE_CURRENT_BINARY_DIR}/prelit-interpolation --prelit-interpolation)
    set_tests_properties(rhi_d3d9_prelit_interpolation PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    foreach(shape IN ITEMS triangle pair)
        add_test(NAME rhi_d3d9_lighting_${shape} COMMAND rhi_d3d9_msaa_history_test ${CMAKE_CURRENT_BINARY_DIR}/lighting-${shape} --lighting-${shape})
        set_tests_properties(rhi_d3d9_lighting_${shape} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    endforeach()
    add_test(NAME rhi_d3d9_fixed_lighting COMMAND rhi_d3d9_msaa_history_test ${CMAKE_CURRENT_BINARY_DIR}/fixed-lighting-reproduction --fixed-lighting)
    set_tests_properties(rhi_d3d9_fixed_lighting PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    add_test(NAME rhi_d3d9_attachment_history COMMAND rhi_d3d9_msaa_history_test ${CMAKE_CURRENT_BINARY_DIR}/msaa-attachment-history --attachment-history)
    set_tests_properties(rhi_d3d9_attachment_history PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    add_test(NAME rhi_d3d9_sample_coverage COMMAND rhi_d3d9_msaa_history_test ${CMAKE_CURRENT_BINARY_DIR}/msaa-sample-coverage --sample-coverage)
    set_tests_properties(rhi_d3d9_sample_coverage PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    set_tests_properties(rhi_d3d9_msaa_history_capability PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(rhi_d3d9_swapchain_test code/tests/unit/rhi/rhi_d3d9_swapchain_test.cpp)
    target_link_libraries(rhi_d3d9_swapchain_test PRIVATE mikudancestudio_rhi user32)
    add_test(NAME rhi_d3d9_swapchain COMMAND rhi_d3d9_swapchain_test)
    set_tests_properties(rhi_d3d9_swapchain PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(rhi_d3d9_test code/tests/unit/rhi/rhi_d3d9_test.cpp)
    target_link_libraries(rhi_d3d9_test PRIVATE mikudancestudio_rhi user32)
    add_test(NAME rhi_d3d9 COMMAND rhi_d3d9_test)
    set_tests_properties(rhi_d3d9 PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(rhi_d3d9_parity_test code/tests/unit/rhi/rhi_d3d9_parity_test.cpp)
    target_link_libraries(rhi_d3d9_parity_test PRIVATE mikudancestudio_rhi user32)
    add_test(NAME rhi_d3d9_parity COMMAND rhi_d3d9_parity_test)
    set_tests_properties(rhi_d3d9_parity PROPERTIES SKIP_RETURN_CODE 77)
endif()
add_executable(rhi_null_test code/tests/unit/rhi/rhi_null_test.cpp)
target_link_libraries(rhi_null_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_null COMMAND rhi_null_test)
add_executable(rhi_image_test code/tests/unit/rhi/rhi_image_test.cpp)
add_executable(background_placement_test code/tests/unit/editor/background_placement_test.cpp)
target_include_directories(background_placement_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
add_test(NAME background_placement COMMAND background_placement_test)
set_tests_properties(background_placement PROPERTIES LABELS "headless;portable;p4")
add_executable(background_filter_test code/tests/unit/editor/background_filter_test.cpp)
target_link_libraries(background_filter_test PRIVATE mikudancestudio_images)
add_test(NAME background_filter COMMAND background_filter_test)
set_tests_properties(background_filter PROPERTIES LABELS "headless;portable;p4" TIMEOUT 120)
target_link_libraries(rhi_image_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_image COMMAND rhi_image_test
    "${CMAKE_CURRENT_SOURCE_DIR}/res/assets/hud_sprites.png")
add_executable(rhi_assets_test code/tests/unit/rhi/rhi_assets_test.cpp)
target_link_libraries(rhi_assets_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_assets COMMAND rhi_assets_test
    "${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
add_executable(rhi_material_textures_test code/tests/unit/rhi/rhi_material_textures_test.cpp)
target_link_libraries(rhi_material_textures_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_material_textures COMMAND rhi_material_textures_test)
add_executable(rhi_texture_preparation_test code/tests/unit/rhi/rhi_texture_preparation_test.cpp)
target_link_libraries(rhi_texture_preparation_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_texture_preparation COMMAND rhi_texture_preparation_test)
add_executable(rhi_history_test code/tests/unit/rhi/rhi_history_test.cpp)
add_executable(rhi_model_replay_test code/tests/unit/rhi/rhi_model_replay_test.cpp)
target_link_libraries(rhi_model_replay_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_model_replay COMMAND rhi_model_replay_test)
target_link_libraries(rhi_history_test PRIVATE mikudancestudio_rhi)
add_test(NAME rhi_history COMMAND rhi_history_test)
if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D9)
    add_executable(rhi_texture_preparation_d3d9_test code/tests/unit/rhi/rhi_texture_preparation_d3d9_test.cpp)
    target_link_libraries(rhi_texture_preparation_d3d9_test PRIVATE mikudancestudio_rhi user32)
    add_test(NAME rhi_texture_preparation_d3d9 COMMAND rhi_texture_preparation_d3d9_test)
    set_tests_properties(rhi_texture_preparation_d3d9 PROPERTIES SKIP_RETURN_CODE 77)
    add_test(NAME rhi_mip_preparation_d3d9 COMMAND rhi_texture_preparation_d3d9_test --mips)
    set_tests_properties(rhi_mip_preparation_d3d9 PROPERTIES SKIP_RETURN_CODE 77 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop TIMEOUT 180)
endif()
add_executable(mds_scene_fixture code/tests/support/scene_cli_fixture.cpp)
add_executable(scene_resources_test code/tests/unit/scene/scene_resources_test.cpp)
target_link_libraries(scene_resources_test PRIVATE mikudancestudio_formats)
add_test(NAME scene_resources COMMAND scene_resources_test
    "${CMAKE_CURRENT_BINARY_DIR}/scene-resource-contract")
set_tests_properties(scene_resources PROPERTIES LABELS "headless;portable;p4")
target_include_directories(mds_scene_fixture PRIVATE tests)
target_link_libraries(mds_scene_fixture PRIVATE mikudancestudio_formats)
add_test(NAME scene_fixture COMMAND mds_scene_fixture
    "${CMAKE_CURRENT_BINARY_DIR}/portable_fixture")
set_tests_properties(scene_fixture PROPERTIES
    FIXTURES_SETUP portable_scene_sample)
add_executable(render_snapshot_test code/tests/unit/graphics/render_snapshot_test.cpp)
add_executable(render_batch_dependency_test code/tests/unit/graphics/render_batch_dependency_test.cpp)
target_link_libraries(render_batch_dependency_test PRIVATE mikudancestudio_formats)
add_test(NAME render_batch_dependency COMMAND render_batch_dependency_test)
target_link_libraries(render_snapshot_test PRIVATE mikudancestudio_formats)
add_test(NAME render_snapshot COMMAND render_snapshot_test
    "${CMAKE_CURRENT_BINARY_DIR}/portable_fixture")
set_tests_properties(render_snapshot PROPERTIES
    FIXTURES_REQUIRED portable_scene_sample)
add_test(NAME scene_cli_missing COMMAND mds_scene_cli
    "${CMAKE_CURRENT_BINARY_DIR}/portable_fixture/scene.pmm"
    "${CMAKE_CURRENT_BINARY_DIR}/portable_fixture/roundtrip.pmm")
set_tests_properties(scene_cli_missing PROPERTIES
    FIXTURES_REQUIRED portable_scene_sample WILL_FAIL TRUE)
add_test(NAME scene_cli_roundtrip COMMAND mds_scene_cli
    "${CMAKE_CURRENT_BINARY_DIR}/portable_fixture/scene.pmm"
    "${CMAKE_CURRENT_BINARY_DIR}/portable_fixture/roundtrip.pmm"
    --reselect 1 "${CMAKE_CURRENT_BINARY_DIR}/portable_fixture/assets/recovered.pmd")
set_tests_properties(scene_cli_roundtrip PROPERTIES
    FIXTURES_REQUIRED portable_scene_sample
    DEPENDS scene_cli_missing
    PASS_REGULAR_EXPRESSION "\\\"models\\\":1.*\\\"resolved\\\":1.*\\\"readback\\\":true")
add_executable(vpd_format_test code/tests/unit/io/vpd_format_test.cpp)
target_link_libraries(vpd_format_test PRIVATE mikudancestudio_formats)
add_test(NAME vpd_format COMMAND vpd_format_test)
add_executable(vmd_format_test code/tests/unit/io/vmd_format_test.cpp)
target_link_libraries(vmd_format_test PRIVATE mikudancestudio_formats)
add_test(NAME vmd_format COMMAND vmd_format_test)
add_executable(model_format_header_test code/tests/unit/model/model_format_header_test.cpp)
target_link_libraries(model_format_header_test PRIVATE mikudancestudio_formats)
add_test(NAME model_format_header COMMAND model_format_header_test)
add_executable(model_geometry_test code/tests/unit/model/model_geometry_test.cpp)
target_link_libraries(model_geometry_test PRIVATE mikudancestudio_formats)
add_test(NAME model_geometry COMMAND model_geometry_test)
add_executable(model_sections_test code/tests/unit/model/model_sections_test.cpp)
target_link_libraries(model_sections_test PRIVATE mikudancestudio_formats)
add_test(NAME model_sections COMMAND model_sections_test)
add_executable(model_reader_test code/tests/unit/model/model_reader_test.cpp)
target_link_libraries(model_reader_test PRIVATE mikudancestudio_formats)
add_test(NAME model_reader COMMAND model_reader_test)
add_executable(pmm_format_test code/tests/unit/io/pmm_format_test.cpp)
target_link_libraries(pmm_format_test PRIVATE mikudancestudio_formats)
add_test(NAME pmm_format COMMAND pmm_format_test)
add_executable(pmm_sections_test code/tests/unit/io/pmm_sections_test.cpp)
target_link_libraries(pmm_sections_test PRIVATE mikudancestudio_formats)
add_test(NAME pmm_sections COMMAND pmm_sections_test)
add_executable(pmm_document_test code/tests/unit/io/pmm_document_test.cpp)
target_link_libraries(pmm_document_test PRIVATE mikudancestudio_formats)
add_test(NAME pmm_document COMMAND pmm_document_test)
add_executable(pmm_scene_document_test code/tests/unit/io/pmm_scene_document_test.cpp)
target_link_libraries(pmm_scene_document_test PRIVATE mikudancestudio_formats)
add_test(NAME pmm_scene_document COMMAND pmm_scene_document_test)
add_executable(pmm_edit_test code/tests/unit/io/pmm_edit_test.cpp)
target_link_libraries(pmm_edit_test PRIVATE mikudancestudio_formats)
add_test(NAME pmm_edit COMMAND pmm_edit_test)
set_tests_properties(pmm_edit PROPERTIES LABELS "headless;portable;p4")
add_executable(wave_format_test code/tests/unit/io/wave_format_test.cpp)
target_link_libraries(wave_format_test PRIVATE mikudancestudio_formats)
add_test(NAME wave_format COMMAND wave_format_test)
add_executable(wave_stream_test code/tests/unit/io/wave_stream_test.cpp)
target_link_libraries(wave_stream_test PRIVATE mikudancestudio_formats)
add_test(NAME wave_stream COMMAND wave_stream_test)
set_tests_properties(wave_stream PROPERTIES LABELS "headless;portable;p63" TIMEOUT 180)
set_tests_properties(wave_format PROPERTIES LABELS "headless;portable;p4")
add_executable(pmm_scene_evaluation_test code/tests/unit/io/pmm_scene_evaluation_test.cpp)
target_link_libraries(pmm_scene_evaluation_test PRIVATE mikudancestudio_formats)
add_test(NAME pmm_scene_evaluation COMMAND pmm_scene_evaluation_test)
add_executable(pmm_scene_world_test code/tests/unit/io/pmm_scene_world_test.cpp)
target_link_libraries(pmm_scene_world_test PRIVATE mikudancestudio_formats)
add_test(NAME pmm_scene_world COMMAND pmm_scene_world_test)
add_executable(pmm_scene_session_external_test
    code/tests/unit/io/pmm_scene_session_external_test.cpp)
target_link_libraries(pmm_scene_session_external_test PRIVATE
    mikudancestudio_formats)
add_test(NAME pmm_scene_session_external
         COMMAND pmm_scene_session_external_test)
set_tests_properties(pmm_scene_session_external PROPERTIES
    SKIP_RETURN_CODE 77)
