# Embed the portable Ray-MMD HLSL sources for the D3D11/D3D12 backends.
# DX11/DX12 compile HLSL at runtime, while Vulkan consumes the build-generated
# SPIR-V from RaySpirvShaders.cmake. Both formats ship in the same program so
# the RenderGraph renders identically on every backend.

find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(MDS_RAY_HLSL_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/ray_builtin_hlsl.hpp")
set(MDS_RAY_HLSL_COMMON "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_common.hlsli")
set(MDS_RAY_HLSL_SOURCES
    "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_vertex.hlsl"
    "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_stage1.hlsl"
    "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_stage2.hlsl"
    "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_stage3.hlsl")

add_custom_command(OUTPUT "${MDS_RAY_HLSL_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/code/tools/build/embed_hlsl.py"
        --output "${MDS_RAY_HLSL_HEADER}"
        --common "${MDS_RAY_HLSL_COMMON}"
        "ray_vertex_hlsl=${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_vertex.hlsl"
        "ray_stage1_hlsl=${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_stage1.hlsl"
        "ray_stage2_hlsl=${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_stage2.hlsl"
        "ray_stage3_hlsl=${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_stage3.hlsl"
    DEPENDS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_environment.hlsli"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_analytic_light.hlsli"
        "${PROJECT_SOURCE_DIR}/code/tools/build/embed_hlsl.py" "${MDS_RAY_HLSL_COMMON}"
        ${MDS_RAY_HLSL_SOURCES} VERBATIM)

set(MDS_RAY_PT_PREVIEW_SHADER "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_preview_denoise.hlsl")
set(MDS_RAY_PT_PREVIEW_SVGF_SHADER "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_preview_svgf.hlsl")
set(MDS_RAY_HYBRID_RT_SHADER "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_rt.hlsl")
set(MDS_RAY_HYBRID_SURFEL_SHADER "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_surfel_gi.hlsl")
set(MDS_RAY_HYBRID_SSR_PT_SHADER "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_hybrid_ssr_pt.hlsl")
set(MDS_RAY_PT_PREVIEW_HLSL_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/ray_pt_preview_hlsl.hpp")
add_custom_command(OUTPUT "${MDS_RAY_PT_PREVIEW_HLSL_HEADER}"
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/code/tools/build/embed_hlsl.py"
        --output "${MDS_RAY_PT_PREVIEW_HLSL_HEADER}"
        --module-define "ray_pt_preview_scale=MDS_PREVIEW_SCALE"
        "ray_pt_preview_denoise=${MDS_RAY_PT_PREVIEW_SHADER}"
        "ray_pt_preview_scale=${MDS_RAY_PT_PREVIEW_SHADER}"
        "ray_pt_preview_svgf=${MDS_RAY_PT_PREVIEW_SVGF_SHADER}"
        "ray_hybrid_rt=${MDS_RAY_HYBRID_RT_SHADER}"
        "ray_hybrid_surfel_gi=${MDS_RAY_HYBRID_SURFEL_SHADER}"
        "ray_hybrid_ssr_pt=${MDS_RAY_HYBRID_SSR_PT_SHADER}"
    DEPENDS "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_environment.hlsli"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/reference_spectrum.hlsli"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/spectral_table.hlsli"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/acescg.hlsli"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_analytic_light.hlsli"
        "${PROJECT_SOURCE_DIR}/code/tools/build/embed_hlsl.py" "${MDS_RAY_PT_PREVIEW_SHADER}"
        "${MDS_RAY_PT_PREVIEW_SVGF_SHADER}" "${MDS_RAY_HYBRID_RT_SHADER}"
        "${MDS_RAY_HYBRID_SURFEL_SHADER}" "${MDS_RAY_HYBRID_SSR_PT_SHADER}" VERBATIM)
