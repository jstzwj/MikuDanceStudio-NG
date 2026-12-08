# Compile both DX12 executors at build time. Presentation-only and older
# toolchains can still run the D3D11 compute worker.
if(MDS_DXC)
    set(reference_dxc "${MDS_DXC}")
else()
    find_program(reference_dxc dxc HINTS "$ENV{VULKAN_SDK}/Bin")
endif()
if(reference_dxc)
    foreach(variant IN ITEMS compute query)
        set(defines "")
        if(variant STREQUAL "query")
            set(defines -DMDS_RAY_QUERY=1)
        endif()
        set(dxil_header "${CMAKE_CURRENT_BINARY_DIR}/generated/reference_${variant}_dxil.hpp")
        add_custom_command(OUTPUT "${dxil_header}"
            COMMAND "${reference_dxc}" -T cs_6_5 -E ReferenceCS ${defines} -Fh "${dxil_header}"
                -Vn "reference_${variant}_dxil" "${reference_sources}/reference_pt.hlsl"
            DEPENDS "${reference_sources}/reference_pt.hlsl" "${reference_sources}/pt_sampling.hlsli"
            VERBATIM)
        target_sources(mikudancestudio_ray_scene_passes PRIVATE "${dxil_header}")
    endforeach()
    target_compile_definitions(mikudancestudio_ray_scene_passes PRIVATE MDS_REFERENCE_DXR=1)
    target_link_libraries(mikudancestudio_ray_scene_passes PRIVATE d3d12 dxgi)
endif()
