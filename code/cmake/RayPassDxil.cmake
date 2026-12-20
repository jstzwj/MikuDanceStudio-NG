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

    function(mds_ray_dxil_flags name entry source)
        set(output "${MDS_RAY_DXIL_DIR}/${name}.hpp")
        add_custom_command(OUTPUT "${output}"
            COMMAND "${ray_dxil_compiler}" -T cs_6_5 ${ARGN} -E ${entry} -Fh "${output}"
                -Vn "${name}" "${source}"
            DEPENDS "${source}" VERBATIM)
        set(MDS_RAY_DXIL_FILES ${MDS_RAY_DXIL_FILES} "${output}" PARENT_SCOPE)
    endfunction()

    mds_ray_dxil_flags(ray_rt_path_cs RayTracedPathCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_rt_passes.hlsl")
    mds_ray_dxil_flags(ray_rt_shadow_mask_cs RayTracedShadowMaskCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_rt_passes.hlsl")
    mds_ray_dxil_flags(ray_pt_path_cs RayTracedPathTraceCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl" -DMDS_RAY_QUERY=1)
    mds_ray_dxil_flags(ray_pt_guide_query_cs RayPTGuideCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl" -DMDS_RAY_QUERY=1)
    mds_ray_dxil_flags(ray_photon_query_cs RayPhotonCS
        "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl" -DMDS_PHOTON_PASS=1 -DMDS_RAY_QUERY=1)

    # Compute-BVH fallback for the same pass: plain HLSL embedded as text and
    # compiled to cs_5_0 by the RHI, so it runs without inline ray query.
    set(ray_pt_compute_hlsl "${CMAKE_CURRENT_BINARY_DIR}/generated/ray_pt_compute_hlsl.hpp")
    add_custom_command(OUTPUT "${ray_pt_compute_hlsl}"
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/code/tools/build/embed_hlsl.py"
            --output "${ray_pt_compute_hlsl}"
            --common "${PROJECT_SOURCE_DIR}/code/src/render/shaders/pt_sampling.hlsli"
            "ray_pt_compute_cs=${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl"
            "ray_photon_compute_cs=${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl"
            --module-define ray_photon_compute_cs=MDS_PHOTON_PASS
        DEPENDS "${PROJECT_SOURCE_DIR}/code/tools/build/embed_hlsl.py"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/ray_pt_passes.hlsl"
            "${PROJECT_SOURCE_DIR}/code/src/render/shaders/pt_sampling.hlsli" VERBATIM)
    target_sources(mikudancestudio_ray_scene_passes PRIVATE "${ray_pt_compute_hlsl}")

    target_sources(mikudancestudio_ray_scene_passes PRIVATE ${MDS_RAY_DXIL_FILES})
    target_include_directories(mikudancestudio_ray_scene_passes PRIVATE "${MDS_RAY_DXIL_DIR}")
    target_compile_definitions(mikudancestudio_ray_scene_passes PRIVATE MIKUDANCESTUDIO_RAY_DXIL=1)
endif()
