# DXIL variants of the user-layer ray-query passes, for the D3D12 backend.
#
# The Vulkan path compiles the same HLSL to SPIR-V (code/cmake/RaySpirvShaders.cmake);
# D3D12 needs cs_6_5 DXIL because inline ray queries have no DXBC equivalent.
# Registers in these shaders already match the RHI slot rule (slot == register
# index): t0 acceleration structure, u1 output texture, b2 parameters, t3.. read
# only buffers.
if(MDS_DXC)
    set(ray_dxil_compiler "${MDS_DXC}")
else()
    find_program(ray_dxil_compiler dxc HINTS "$ENV{VULKAN_SDK}/Bin")
endif()

if(ray_dxil_compiler)
    set(MDS_RAY_DXIL_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/ray_dxil")
    file(MAKE_DIRECTORY "${MDS_RAY_DXIL_DIR}")
    set(MDS_RAY_DXIL_FILES)
    set(MDS_RAY_DXIL_TARGET cs_6_5)

    function(mds_ray_dxil_flags name entry source)
        set(output "${MDS_RAY_DXIL_DIR}/${name}.hpp")
        add_custom_command(OUTPUT "${output}"
            COMMAND "${ray_dxil_compiler}" -T ${MDS_RAY_DXIL_TARGET} ${ARGN} -E ${entry} -Fh "${output}"
                -Vn "${name}" "${source}"
            DEPENDS "${source}" "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_environment.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/reference_spectrum.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/spectral_table.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/acescg.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_analytic_light.hlsli" VERBATIM)
        set(MDS_RAY_DXIL_FILES ${MDS_RAY_DXIL_FILES} "${output}" PARENT_SCOPE)
    endfunction()

    mds_ray_dxil_flags(ray_pt_path_cs RayTracedPathTraceCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl" -DMDS_RAY_QUERY=1 -DMDS_ENABLE_GLINT=1)
    mds_ray_dxil_flags(ray_pt_guide_query_cs RayPTGuideCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl" -DMDS_RAY_QUERY=1)
    mds_ray_dxil_flags(ray_hybrid_shadow_ao_query_cs RayHybridShadowAoCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_rt.hlsl" -DMDS_HYBRID_SHADOW_AO=1 -DMDS_RAY_QUERY=1)
    mds_ray_dxil_flags(ray_hybrid_surfel_trace_query_cs RayHybridSurfelTraceCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_surfel_gi.hlsl" -DMDS_SURFEL_TRACE=1 -DMDS_RAY_QUERY=1)
    mds_ray_dxil_flags(ray_hybrid_ssr_pt_query_cs RayHybridSsrPtFallbackCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_ssr_pt.hlsl" -DMDS_HYBRID_SSR_PT=1 -DMDS_RAY_QUERY=1)
    mds_ray_dxil_flags(ray_hybrid_glass_query_cs RayHybridGlassCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_ssr_pt.hlsl" -DMDS_HYBRID_SSR_PT=1 -DMDS_HYBRID_GLASS=1 -DMDS_RAY_QUERY=1)
    # Compute-BVH path for D3D12: precompile the same entry with DXC so the
    # runtime never has to feed this large kernel through D3DCompile.
    set(MDS_RAY_DXIL_TARGET cs_6_0)
    mds_ray_dxil_flags(ray_pt_compute_dxil RayTracedPathTraceCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl" -DMDS_ENABLE_GLINT=1)
    mds_ray_dxil_flags(ray_hybrid_shadow_ao_bvh_dxil RayHybridShadowAoCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_rt.hlsl" -DMDS_HYBRID_SHADOW_AO=1)
    mds_ray_dxil_flags(ray_hybrid_svgf_temporal_dxil RayHybridSvgfTemporalCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_rt.hlsl" -DMDS_HYBRID_SVGF_TEMPORAL=1)
    mds_ray_dxil_flags(ray_hybrid_svgf_atrous_dxil RayHybridSvgfAtrousCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_rt.hlsl" -DMDS_HYBRID_SVGF_ATROUS=1)
    mds_ray_dxil_flags(ray_hybrid_surfel_allocate_dxil RayHybridSurfelAllocateCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_surfel_gi.hlsl" -DMDS_SURFEL_ALLOCATE=1)
    mds_ray_dxil_flags(ray_hybrid_surfel_trace_bvh_dxil RayHybridSurfelTraceCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_surfel_gi.hlsl" -DMDS_SURFEL_TRACE=1)
    mds_ray_dxil_flags(ray_hybrid_surfel_sample_dxil RayHybridSurfelSampleCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_surfel_gi.hlsl" -DMDS_SURFEL_SAMPLE=1)
    mds_ray_dxil_flags(ray_hybrid_gi_svgf_temporal_dxil RayHybridGiSvgfTemporalCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_surfel_gi.hlsl" -DMDS_GI_SVGF_TEMPORAL=1)
    mds_ray_dxil_flags(ray_hybrid_gi_svgf_atrous_dxil RayHybridGiSvgfAtrousCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_surfel_gi.hlsl" -DMDS_GI_SVGF_ATROUS=1)
    mds_ray_dxil_flags(ray_hybrid_ssr_pt_bvh_dxil RayHybridSsrPtFallbackCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_ssr_pt.hlsl" -DMDS_HYBRID_SSR_PT=1)
    mds_ray_dxil_flags(ray_hybrid_glass_bvh_dxil RayHybridGlassCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_ssr_pt.hlsl" -DMDS_HYBRID_SSR_PT=1 -DMDS_HYBRID_GLASS=1)
    mds_ray_dxil_flags(ray_hybrid_refl_svgf_temporal_dxil RayHybridReflSvgfTemporalCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_ssr_pt.hlsl" -DMDS_REFL_SVGF_TEMPORAL=1)
    mds_ray_dxil_flags(ray_hybrid_refl_svgf_atrous_dxil RayHybridReflSvgfAtrousCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_ssr_pt.hlsl" -DMDS_REFL_SVGF_ATROUS=1)
    set(MDS_RAY_DXIL_TARGET cs_6_5)

    # Compute-BVH fallback for the same pass: plain HLSL embedded as text and
    # compiled to cs_5_0 by the RHI, so it runs without inline ray query.
    set(ray_pt_compute_hlsl "${CMAKE_CURRENT_BINARY_DIR}/generated/ray_pt_compute_hlsl.hpp")
    add_custom_command(OUTPUT "${ray_pt_compute_hlsl}"
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/code/tools/build/embed_hlsl.py"
            --output "${ray_pt_compute_hlsl}"
            --common "${PROJECT_SOURCE_DIR}/code/src/render/shaders/pt_sampling.hlsli"
            "ray_pt_compute_cs=${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl"
        DEPENDS "${PROJECT_SOURCE_DIR}/code/tools/build/embed_hlsl.py"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_environment.hlsli"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/pt_sampling.hlsli"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/reference_spectrum.hlsli"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/reference_sampler.hlsli"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/spectral_table.hlsli"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/acescg.hlsli" VERBATIM)
    target_sources(mikudancestudio_ray_scene_passes PRIVATE "${ray_pt_compute_hlsl}")

    # D3D11 still needs cs_5_0 DXBC. Compile it offline as well: the path
    # tracer source is large enough that runtime D3DCompile can take minutes.
    get_filename_component(ray_windows_kits
        "[HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows Kits\\Installed Roots;KitsRoot10]" ABSOLUTE)
    find_program(ray_fxc fxc
        HINTS "${ray_windows_kits}/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64")
    if(ray_fxc)
        set(ray_pt_compute_dxbc "${CMAKE_CURRENT_BINARY_DIR}/generated/ray_pt_compute_dxbc.hpp")
        add_custom_command(OUTPUT "${ray_pt_compute_dxbc}"
            COMMAND "${ray_fxc}" /nologo /T cs_5_0 /E RayTracedPathTraceCS
                /I "${PROJECT_SOURCE_DIR}/code/src/render/shaders"
                /Vn ray_pt_compute_dxbc /Fh "${ray_pt_compute_dxbc}"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl"
            DEPENDS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_environment.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/pt_sampling.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/reference_spectrum.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/reference_sampler.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/spectral_table.hlsli"
                "${PROJECT_SOURCE_DIR}/code/src/render/shaders/acescg.hlsli" VERBATIM)
        target_sources(mikudancestudio_ray_scene_passes PRIVATE "${ray_pt_compute_dxbc}")
        set(MDS_RAY_DXBC_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/ray_dxbc")
        file(MAKE_DIRECTORY "${MDS_RAY_DXBC_DIR}")
        set(MDS_RAY_DXBC_FILES)

        function(mds_ray_dxbc name entry source)
            set(output "${MDS_RAY_DXBC_DIR}/${name}.hpp")
            add_custom_command(OUTPUT "${output}"
                COMMAND "${ray_fxc}" /nologo /T cs_5_0 /O3 ${ARGN} /E ${entry}
                    /I "${PROJECT_SOURCE_DIR}/code/src/render/shaders"
                    /Vn "${name}" /Fh "${output}" "${source}"
                DEPENDS "${source}" "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_environment.hlsli"
                    "${PROJECT_SOURCE_DIR}/code/src/render/shaders/reference_spectrum.hlsli"
                    "${PROJECT_SOURCE_DIR}/code/src/render/shaders/spectral_table.hlsli"
                    "${PROJECT_SOURCE_DIR}/code/src/render/shaders/acescg.hlsli"
                    "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_analytic_light.hlsli" VERBATIM)
            set(MDS_RAY_DXBC_FILES ${MDS_RAY_DXBC_FILES} "${output}" PARENT_SCOPE)
        endfunction()

        mds_ray_dxbc(ray_hybrid_shadow_ao_bvh_dxbc RayHybridShadowAoCS
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_rt.hlsl" /D MDS_HYBRID_SHADOW_AO=1)
        mds_ray_dxbc(ray_hybrid_svgf_temporal_dxbc RayHybridSvgfTemporalCS
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_rt.hlsl" /D MDS_HYBRID_SVGF_TEMPORAL=1)
        mds_ray_dxbc(ray_hybrid_svgf_atrous_dxbc RayHybridSvgfAtrousCS
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_rt.hlsl" /D MDS_HYBRID_SVGF_ATROUS=1)
        mds_ray_dxbc(ray_hybrid_surfel_allocate_dxbc RayHybridSurfelAllocateCS
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_surfel_gi.hlsl" /D MDS_SURFEL_ALLOCATE=1)
        mds_ray_dxbc(ray_hybrid_surfel_trace_bvh_dxbc RayHybridSurfelTraceCS
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_surfel_gi.hlsl" /D MDS_SURFEL_TRACE=1)
        mds_ray_dxbc(ray_hybrid_surfel_sample_dxbc RayHybridSurfelSampleCS
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_surfel_gi.hlsl" /D MDS_SURFEL_SAMPLE=1)
        mds_ray_dxbc(ray_hybrid_gi_svgf_temporal_dxbc RayHybridGiSvgfTemporalCS
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_surfel_gi.hlsl" /D MDS_GI_SVGF_TEMPORAL=1)
        mds_ray_dxbc(ray_hybrid_gi_svgf_atrous_dxbc RayHybridGiSvgfAtrousCS
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_surfel_gi.hlsl" /D MDS_GI_SVGF_ATROUS=1)
        mds_ray_dxbc(ray_hybrid_ssr_pt_bvh_dxbc RayHybridSsrPtFallbackCS
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_ssr_pt.hlsl" /D MDS_HYBRID_SSR_PT=1)
        mds_ray_dxbc(ray_hybrid_glass_bvh_dxbc RayHybridGlassCS
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_ssr_pt.hlsl" /D MDS_HYBRID_SSR_PT=1 /D MDS_HYBRID_GLASS=1)
        mds_ray_dxbc(ray_hybrid_refl_svgf_temporal_dxbc RayHybridReflSvgfTemporalCS
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_ssr_pt.hlsl" /D MDS_REFL_SVGF_TEMPORAL=1)
        mds_ray_dxbc(ray_hybrid_refl_svgf_atrous_dxbc RayHybridReflSvgfAtrousCS
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_ssr_pt.hlsl" /D MDS_REFL_SVGF_ATROUS=1)

        target_sources(mikudancestudio_ray_scene_passes PRIVATE ${MDS_RAY_DXBC_FILES})
        target_include_directories(mikudancestudio_ray_scene_passes PRIVATE "${MDS_RAY_DXBC_DIR}")
        target_compile_definitions(mikudancestudio_ray_scene_passes PRIVATE MIKUDANCESTUDIO_RAY_DXBC=1)
    endif()

    target_sources(mikudancestudio_ray_scene_passes PRIVATE ${MDS_RAY_DXIL_FILES})
    target_include_directories(mikudancestudio_ray_scene_passes PRIVATE "${MDS_RAY_DXIL_DIR}")
    target_compile_definitions(mikudancestudio_ray_scene_passes PRIVATE MIKUDANCESTUDIO_RAY_DXIL=1)
endif()
