# Build-time compilation and SPIR-V validation of portable Ray-MMD shaders
# for the user-layer mikudancestudio_ray_passes library.
# Uses the generic shader descriptor shifts (b=0, t=4, s=20) expected by
# mikudancestudio::graphics::ProgramDesc and rhi::ReflectSpirv.

set(MDS_RAY_SPIRV_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/ray_spirv")
file(MAKE_DIRECTORY "${MDS_RAY_SPIRV_DIR}")
set(MDS_RAY_SPIRV_MODULES)
set(MDS_RAY_SPIRV_FILES)

function(mds_ray_spirv name entry profile source_file)
    set(output "${MDS_RAY_SPIRV_DIR}/${name}.spv")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -fvk-stage-io-order=decl -fvk-b-shift 0 0 -fvk-t-shift 4 0 -fvk-s-shift 20 0
            -I "${PROJECT_SOURCE_DIR}/code/src/render/shaders"
            -T ${profile} -E ${entry} -Ges -Gis -Fo "${output}"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/${source_file}"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout "${output}"
        DEPENDS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/${source_file}"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_common.hlsli" VERBATIM)
    set(MDS_RAY_SPIRV_MODULES ${MDS_RAY_SPIRV_MODULES} "${name}=${output}" PARENT_SCOPE)
    set(MDS_RAY_SPIRV_FILES ${MDS_RAY_SPIRV_FILES} "${output}" PARENT_SCOPE)
endfunction()

# Vertex shaders
mds_ray_spirv(ray_fullscreen_vs FullscreenVS vs_6_0 ray_vertex.hlsl)
mds_ray_spirv(ray_mesh_vs MeshVS vs_6_0 ray_vertex.hlsl)
mds_ray_spirv(ray_outline_vs OutlineVS vs_6_0 ray_vertex.hlsl)

# Stage 1 Pixel Shaders
mds_ray_spirv(ray_forward_sky_ps ForwardSkyPS ps_6_0 ray_stage1.hlsl)
mds_ray_spirv(ray_forward_mesh_ps ForwardMeshPS ps_6_0 ray_stage1.hlsl)
mds_ray_spirv(ray_gbuffer_opaque_ps GBufferOpaquePS ps_6_0 ray_stage1.hlsl)
mds_ray_spirv(ray_gbuffer_alpha_ps GBufferAlphaPS ps_6_0 ray_stage1.hlsl)
mds_ray_spirv(ray_pssm_cascade_ps PSSMCascadePS ps_6_0 ray_stage1.hlsl)
mds_ray_spirv(ray_ssao_visibility_ps SSAOVisibilityPS ps_6_0 ray_stage1.hlsl)
mds_ray_spirv(ray_ibl_probe_ps IBLProbeSinglePS ps_6_0 ray_stage1.hlsl)
mds_ray_spirv(ray_multi_light_opaque_ps MultiLightOpaquePS ps_6_0 ray_stage1.hlsl)
mds_ray_spirv(ray_multi_light_alpha_ps MultiLightAlphaPS ps_6_0 ray_stage1.hlsl)
mds_ray_spirv(ray_volumetric_fog_ps VolumetricFogPS ps_6_0 ray_stage1.hlsl)
mds_ray_spirv(ray_outline_ps OutlinePS ps_6_0 ray_stage1.hlsl)

# Stage 2 Pixel Shaders
mds_ray_spirv(ray_sun_shadow_gen_ps SunShadowGenPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_shadow_blur_ps ShadowBilateralBlurPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_ssdo_ps SSDOPassPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_ssdo_blur_ps SSDOBilateralBlurPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_deferred_opaque_ps DeferredOpaquePS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_ssss_stencil_ps SSSSStencilTestPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_ssss_blur_ps SSSSBlurPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_ssss_albedo_ps SSSSAlbedoModulatePS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_ssss_spec_add_ps SSSSSpecularAddPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_deferred_transparent_ps DeferredTransparentPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_transparent_forward_ps TransparentForwardPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_transparent_composite_ps TransparentCompositePS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_outline_composite_ps OutlineCompositePS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_ssr_trace_ps SSRConeTracePS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_gaussian_blur_ps GaussianBlurPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_ssr_combine_ps SSRCombinePS ps_6_0 ray_stage2.hlsl)

# Stage 3 Pixel Shaders
mds_ray_spirv(ray_bokeh_coc_ps BokehCoCPS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_bokeh_hex_blur1_ps BokehHexBlur1PS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_bokeh_hex_gather_ps BokehHexGatherPS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_eye_log_lum_ps EyeLogLumPS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_eye_adapt_ps EyeAdaptPS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_glare_detect_ps GlareDetectionPS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_star_streak_ps StarStreakPS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_ghost_glare_comp_ps GhostGlareCompPS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_hdr_tonemap_ps HDRTonemappingPS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_aa_ps AntiAliasingPS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_smaa_edge_ps SMAAEdgeDetectionPS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_smaa_weight_ps SMAABlendingWeightPS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_smaa_blend_ps SMAANeighborhoodBlendPS ps_6_0 ray_stage3.hlsl)
mds_ray_spirv(ray_copy_ps CopyPS ps_6_0 ray_stage3.hlsl)

# Lavapipe / Vulkan 1.3 Software Ray Tracing (VK_KHR_ray_query) compute shaders
function(mds_ray_rt_spirv name entry)
    set(output "${MDS_RAY_SPIRV_DIR}/${name}.spv")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3 -fvk-use-dx-layout
            -T cs_6_5 -E ${entry} -Ges -Gis -Fo "${output}"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_rt_passes.hlsl"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout "${output}"
        DEPENDS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_rt_passes.hlsl" VERBATIM)
    set(MDS_RAY_SPIRV_MODULES ${MDS_RAY_SPIRV_MODULES} "${name}=${output}" PARENT_SCOPE)
    set(MDS_RAY_SPIRV_FILES ${MDS_RAY_SPIRV_FILES} "${output}" PARENT_SCOPE)
endfunction()

mds_ray_rt_spirv(ray_rt_path_cs RayTracedPathCS)
mds_ray_rt_spirv(ray_rt_shadow_mask_cs RayTracedShadowMaskCS)

# Multi-bounce path tracer (VK_KHR_ray_query compute, see ray_pt_passes.hpp).
function(mds_ray_pt_spirv name entry source)
    cmake_parse_arguments(PARSE_ARGV 3 PT "SHARC" "" "")
    set(profile cs_6_5)
    set(sharc_flags "")
    set(sharc_headers "")
    if(PT_SHARC)
        set(profile cs_6_6)
        set(sharc_flags -enable-16bit-types -I "${MDS_SHARC_SDK_ROOT}/include")
        set(sharc_headers ${MDS_SHARC_SDK_HEADERS})
    endif()
    set(output "${MDS_RAY_SPIRV_DIR}/${name}.spv")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3
            -T ${profile} ${sharc_flags} ${PT_UNPARSED_ARGUMENTS} -E ${entry} -Ges -Gis -Fo "${output}"
            "${source}"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout "${output}"
        DEPENDS "${source}" ${sharc_headers}
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/pt_sampling.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/reference_spectrum.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/reference_sampler.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/spectral_table.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/acescg.hlsli" VERBATIM)
    set(MDS_RAY_SPIRV_MODULES ${MDS_RAY_SPIRV_MODULES} "${name}=${output}" PARENT_SCOPE)
    set(MDS_RAY_SPIRV_FILES ${MDS_RAY_SPIRV_FILES} "${output}" PARENT_SCOPE)
endfunction()

mds_ray_pt_spirv(ray_pt_path_cs RayTracedPathTraceCS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl" -DMDS_RAY_QUERY=1 -DMDS_ENABLE_GLINT=1)
mds_ray_pt_spirv(ray_pt_path_cs_compute RayTracedPathTraceCS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl" -DMDS_ENABLE_GLINT=1)
mds_ray_pt_spirv(ray_pt_guide_cs RayPTGuideCS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl" -DMDS_RAY_QUERY=1)
mds_ray_pt_spirv(ray_pt_guide_cs_compute RayPTGuideCS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl")
mds_ray_pt_spirv(ray_photon_cs RayPhotonCS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl" -DMDS_RAY_QUERY=1 -DMDS_PHOTON_PASS=1)
mds_ray_pt_spirv(ray_photon_cs_compute RayPhotonCS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl" -DMDS_PHOTON_PASS=1)
mds_ray_pt_spirv(ray_pt_preview_denoise_cs PreviewDenoiseCS "${MDS_RAY_PT_PREVIEW_SHADER}")
mds_ray_pt_spirv(ray_pt_preview_scale_cs PreviewScaleCS "${MDS_RAY_PT_PREVIEW_SHADER}" -DMDS_PREVIEW_SCALE=1)
mds_ray_pt_spirv(ray_pt_preview_svgf_temporal_cs PreviewSvgfTemporalCS "${MDS_RAY_PT_PREVIEW_SVGF_SHADER}" -DMDS_SVGF_TEMPORAL=1)
mds_ray_pt_spirv(ray_pt_preview_svgf_atrous_cs PreviewSvgfAtrousCS "${MDS_RAY_PT_PREVIEW_SVGF_SHADER}" -DMDS_SVGF_ATROUS_FIRST=1)
mds_ray_pt_spirv(ray_pt_preview_svgf_resolve_cs PreviewSvgfResolveCS "${MDS_RAY_PT_PREVIEW_SVGF_SHADER}")
mds_ray_pt_spirv(reference_compute_cs ReferenceCS "${reference_shader}")
mds_ray_pt_spirv(ray_hiz_cs HiZCS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hiz.hlsl")
mds_ray_pt_spirv(reference_query_cs ReferenceCS "${reference_shader}" -DMDS_RAY_QUERY=1)

if(NOT MDS_SHARC_SDK_ROOT STREQUAL "")
    set(sharc_source "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl")
    mds_ray_pt_spirv(ray_pt_sharc_update_cs RayTracedPathTraceCS "${sharc_source}"
        SHARC -DMDS_SHARC_UPDATE=1 -DMDS_RAY_QUERY=1)
    mds_ray_pt_spirv(ray_pt_sharc_update_cs_compute RayTracedPathTraceCS "${sharc_source}"
        SHARC -DMDS_SHARC_UPDATE=1)
    mds_ray_pt_spirv(ray_pt_sharc_render_cs RayTracedPathTraceCS "${sharc_source}"
        SHARC -DMDS_SHARC_QUERY=1 -DMDS_RAY_QUERY=1)
    mds_ray_pt_spirv(ray_pt_sharc_render_cs_compute RayTracedPathTraceCS "${sharc_source}"
        SHARC -DMDS_SHARC_QUERY=1)
    mds_ray_pt_spirv(ray_pt_sharc_resolve_cs RayPTSharcResolveCS "${sharc_source}"
        SHARC -DMDS_SHARC_RESOLVE=1)
    mds_ray_pt_spirv(ray_pt_sharc_clear_cs RayPTSharcClearCS "${sharc_source}"
        SHARC -DMDS_SHARC_RESOLVE=1)
endif()

set(MDS_RAY_SPIRV_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/ray_builtin_spirv.hpp")
add_custom_command(OUTPUT "${MDS_RAY_SPIRV_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/code/tools/build/embed_spirv.py"
        --output "${MDS_RAY_SPIRV_HEADER}" ${MDS_RAY_SPIRV_MODULES}
    DEPENDS ${MDS_RAY_SPIRV_FILES} "${PROJECT_SOURCE_DIR}/code/tools/build/embed_spirv.py" VERBATIM)
