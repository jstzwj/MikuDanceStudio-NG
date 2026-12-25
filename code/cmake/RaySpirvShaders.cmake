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
        DEPENDS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_environment.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_analytic_light.hlsli"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/${source_file}"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_common.hlsli" VERBATIM)
    set(MDS_RAY_SPIRV_MODULES ${MDS_RAY_SPIRV_MODULES} "${name}=${output}" PARENT_SCOPE)
    set(MDS_RAY_SPIRV_FILES ${MDS_RAY_SPIRV_FILES} "${output}" PARENT_SCOPE)
endfunction()

# Vertex shaders
mds_ray_spirv(ray_fullscreen_vs FullscreenVS vs_6_0 ray_vertex.hlsl)
mds_ray_spirv(ray_mesh_vs MeshVS vs_6_0 ray_vertex.hlsl)
mds_ray_spirv(ray_outline_vs OutlineVS vs_6_0 ray_vertex.hlsl)
mds_ray_spirv(ray_motion_vector_vs MotionVectorVS vs_6_0 ray_vertex.hlsl)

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
mds_ray_spirv(ray_motion_vector_ps MotionVectorPS ps_6_0 ray_stage1.hlsl)

# Stage 2 Pixel Shaders
mds_ray_spirv(ray_sun_shadow_gen_ps SunShadowGenPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_shadow_blur_ps ShadowBilateralBlurPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_cortao_ps CORTAOPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_gtao_ps GTAOHorizonPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_gtao_blur_ps GTAOBilateralBlurPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_gtao_temporal_ps GTAOTemporalPS ps_6_0 ray_stage2.hlsl)
mds_ray_spirv(ray_gtao_history_ps GTAOHistoryStorePS ps_6_0 ray_stage2.hlsl)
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

# Multi-bounce path tracer (VK_KHR_ray_query compute, see ray_pt_passes.hpp).
function(mds_ray_pt_spirv name entry source)
    set(output "${MDS_RAY_SPIRV_DIR}/${name}.spv")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${MDS_DXC}" -spirv -fspv-target-env=vulkan1.3
            -T cs_6_5 ${ARGN} -E ${entry} -Ges -Gis -Fo "${output}"
            "${source}"
        COMMAND "${MDS_SPIRV_VAL}" --target-env vulkan1.3 --relax-block-layout "${output}"
        DEPENDS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_environment.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_analytic_light.hlsli"
            "${source}"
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
mds_ray_pt_spirv(ray_pt_preview_denoise_cs PreviewDenoiseCS "${MDS_RAY_PT_PREVIEW_SHADER}")
mds_ray_pt_spirv(ray_pt_preview_scale_cs PreviewScaleCS "${MDS_RAY_PT_PREVIEW_SHADER}" -DMDS_PREVIEW_SCALE=1)
mds_ray_pt_spirv(ray_pt_preview_svgf_temporal_cs PreviewSvgfTemporalCS "${MDS_RAY_PT_PREVIEW_SVGF_SHADER}" -DMDS_SVGF_TEMPORAL=1)
mds_ray_pt_spirv(ray_pt_preview_svgf_atrous_cs PreviewSvgfAtrousCS "${MDS_RAY_PT_PREVIEW_SVGF_SHADER}" -DMDS_SVGF_ATROUS_FIRST=1)
mds_ray_pt_spirv(ray_pt_preview_svgf_resolve_cs PreviewSvgfResolveCS "${MDS_RAY_PT_PREVIEW_SVGF_SHADER}")
mds_ray_pt_spirv(ray_hybrid_shadow_ao_query_cs RayHybridShadowAoCS "${MDS_RAY_HYBRID_RT_SHADER}" -DMDS_HYBRID_SHADOW_AO=1 -DMDS_RAY_QUERY=1)
mds_ray_pt_spirv(ray_hybrid_shadow_ao_bvh_cs RayHybridShadowAoCS "${MDS_RAY_HYBRID_RT_SHADER}" -DMDS_HYBRID_SHADOW_AO=1)
mds_ray_pt_spirv(ray_hybrid_svgf_temporal_cs RayHybridSvgfTemporalCS "${MDS_RAY_HYBRID_RT_SHADER}" -DMDS_HYBRID_SVGF_TEMPORAL=1)
mds_ray_pt_spirv(ray_hybrid_svgf_atrous_cs RayHybridSvgfAtrousCS "${MDS_RAY_HYBRID_RT_SHADER}" -DMDS_HYBRID_SVGF_ATROUS=1)
mds_ray_pt_spirv(ray_hybrid_surfel_allocate_cs RayHybridSurfelAllocateCS "${MDS_RAY_HYBRID_SURFEL_SHADER}" -DMDS_SURFEL_ALLOCATE=1)
mds_ray_pt_spirv(ray_hybrid_surfel_trace_query_cs RayHybridSurfelTraceCS "${MDS_RAY_HYBRID_SURFEL_SHADER}" -DMDS_SURFEL_TRACE=1 -DMDS_RAY_QUERY=1)
mds_ray_pt_spirv(ray_hybrid_surfel_trace_bvh_cs RayHybridSurfelTraceCS "${MDS_RAY_HYBRID_SURFEL_SHADER}" -DMDS_SURFEL_TRACE=1)
mds_ray_pt_spirv(ray_hybrid_surfel_sample_cs RayHybridSurfelSampleCS "${MDS_RAY_HYBRID_SURFEL_SHADER}" -DMDS_SURFEL_SAMPLE=1)
mds_ray_pt_spirv(ray_hybrid_gi_svgf_temporal_cs RayHybridGiSvgfTemporalCS "${MDS_RAY_HYBRID_SURFEL_SHADER}" -DMDS_GI_SVGF_TEMPORAL=1)
mds_ray_pt_spirv(ray_hybrid_gi_svgf_atrous_cs RayHybridGiSvgfAtrousCS "${MDS_RAY_HYBRID_SURFEL_SHADER}" -DMDS_GI_SVGF_ATROUS=1)
mds_ray_pt_spirv(ray_hybrid_ssr_pt_query_cs RayHybridSsrPtFallbackCS "${MDS_RAY_HYBRID_SSR_PT_SHADER}" -DMDS_HYBRID_SSR_PT=1 -DMDS_RAY_QUERY=1)
mds_ray_pt_spirv(ray_hybrid_glass_query_cs RayHybridGlassCS "${MDS_RAY_HYBRID_SSR_PT_SHADER}" -DMDS_HYBRID_SSR_PT=1 -DMDS_HYBRID_GLASS=1 -DMDS_RAY_QUERY=1)
mds_ray_pt_spirv(ray_hybrid_ssr_pt_bvh_cs RayHybridSsrPtFallbackCS "${MDS_RAY_HYBRID_SSR_PT_SHADER}" -DMDS_HYBRID_SSR_PT=1)
mds_ray_pt_spirv(ray_hybrid_glass_bvh_cs RayHybridGlassCS "${MDS_RAY_HYBRID_SSR_PT_SHADER}" -DMDS_HYBRID_SSR_PT=1 -DMDS_HYBRID_GLASS=1)
mds_ray_pt_spirv(ray_hybrid_refl_svgf_temporal_cs RayHybridReflSvgfTemporalCS "${MDS_RAY_HYBRID_SSR_PT_SHADER}" -DMDS_REFL_SVGF_TEMPORAL=1)
mds_ray_pt_spirv(ray_hybrid_refl_svgf_atrous_cs RayHybridReflSvgfAtrousCS "${MDS_RAY_HYBRID_SSR_PT_SHADER}" -DMDS_REFL_SVGF_ATROUS=1)
mds_ray_pt_spirv(ray_hiz_cs HiZCS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hiz.hlsl")

set(MDS_RAY_SPIRV_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/ray_builtin_spirv.hpp")
add_custom_command(OUTPUT "${MDS_RAY_SPIRV_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/code/tools/build/embed_spirv.py"
        --output "${MDS_RAY_SPIRV_HEADER}" ${MDS_RAY_SPIRV_MODULES}
    DEPENDS ${MDS_RAY_SPIRV_FILES} "${PROJECT_SOURCE_DIR}/code/tools/build/embed_spirv.py" VERBATIM)
