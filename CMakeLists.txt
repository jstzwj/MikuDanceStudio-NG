cmake_minimum_required(VERSION 3.21)

include(code/cmake/Version.cmake)
project(MikuDanceStudio VERSION "${MDS_VERSION}" LANGUAGES CXX)
include(code/cmake/MsvcShowIncludes.cmake)
# M7: RHI headers are private to internal targets; public Graphics consumers
# must not receive this include directory through any target interface.
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/rhi/include)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/rhi/include/mikudancestudio)
# Test fixtures and oracles live in one support directory; test sources in
# code/tests/unit/<subsystem>/ include them by bare name.
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/code/tests/support)
include(code/cmake/Formatting.cmake)
configure_file(code/cmake/version.hpp.in generated/mikudancestudio/version.hpp @ONLY)
configure_file(res/version.rc.in generated/version.rc @ONLY)

# ---------------------------------------------------------------------------
# MikuDanceStudio: behavioural restoration of MikuMikuDance v932.
# MikuMikuDanceE_v932x64 is the x64 reference.  The x86 binary remains a
# source-recovery aid only; see docs/porting/X64_RECONSTRUCTION.md for the evidence
# and layout rules.  The porting ledger lives in docs/porting/PORTING_STATUS.md.
# ---------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(MIKUDANCESTUDIO_FORMATS_ONLY "Build only the portable format library and tests" OFF)
option(MIKUDANCESTUDIO_SELF_SHADOW_STRICT_DIAGNOSTICS "Register exact DX9 self-shadow image diagnostics" OFF)

if (MSVC)
    add_compile_options(/W3 /permissive-)
    # Make source and literal encoding independent of the system code page.
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    # The original binary tolerates implicit narrowing everywhere; keep the
    # port close to VC9 behaviour rather than modern strictness.
    add_compile_options(/wd4267 /wd4244 /wd4245)
    # Match the C++17 allocation convention of the unmodified Bullet package,
    # including over-aligned classes without a class-specific allocator.
    add_compile_options(/Zc:alignedNew)
else()
    # The compatibility formulas require separate multiply/add rounding on
    # arm64 as well as x64. Do not contract them into an FMA implicitly.
    add_compile_options(-Wall -Wextra -Wno-unused-parameter -ffp-contract=off)
endif()

if (WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT MIKUDANCESTUDIO_FORMATS_ONLY)
    message(STATUS
        "Configuring the x64 build (reference: MikuMikuDanceE_v932x64, "
        "VC9 SSE2, d3dx9_43).  Fields are admitted only through the x64 "
        "evidence and parity contract in docs/porting/X64_RECONSTRUCTION.md.")
endif()

# Portable file formats can be built without Conan, Bullet, Win32, or D3D9.
add_library(mikudancestudio_formats STATIC
    code/src/io/vpd_format.cpp
    code/src/io/vmd_format.cpp)
target_sources(mikudancestudio_formats PRIVATE code/src/io/model_format_header.cpp)
target_sources(mikudancestudio_formats PRIVATE code/src/io/text_encoding.cpp code/src/io/vmd_scene_tracks.cpp)
target_sources(mikudancestudio_formats PRIVATE code/src/io/model_geometry.cpp)
target_sources(mikudancestudio_formats PRIVATE code/src/io/model_sections.cpp)
target_sources(mikudancestudio_formats PRIVATE code/src/io/model_reader.cpp)
target_sources(mikudancestudio_formats PRIVATE code/src/io/pmd_writer.cpp)
target_sources(mikudancestudio_formats PRIVATE code/src/io/vsq_format.cpp)
target_sources(mikudancestudio_formats PRIVATE code/src/io/pmm_format.cpp)
  target_sources(mikudancestudio_formats PRIVATE code/src/io/pmm_document.cpp)
  target_sources(mikudancestudio_formats PRIVATE code/src/io/pmm_scene_document.cpp)
  target_sources(mikudancestudio_formats PRIVATE code/src/io/pmm_scene_writer.cpp)
  target_sources(mikudancestudio_formats PRIVATE code/src/io/pmm_edit.cpp code/src/io/pmm_key_selection.cpp code/src/io/wave_format.cpp code/src/io/vac_format.cpp)
  target_sources(mikudancestudio_formats PRIVATE code/src/io/wave_file.cpp)
  target_sources(mikudancestudio_formats PRIVATE code/src/io/pmm_scene_evaluation.cpp)
  target_sources(mikudancestudio_formats PRIVATE code/src/io/pmm_scene_playback.cpp)
  target_sources(mikudancestudio_formats PRIVATE code/src/io/pmm_scene_world.cpp)
  target_sources(mikudancestudio_formats PRIVATE code/src/io/scene_session.cpp)
  target_sources(mikudancestudio_formats PRIVATE code/src/io/scene_resources.cpp)
  target_sources(mikudancestudio_formats PRIVATE code/src/render/render_snapshot.cpp)
target_include_directories(mikudancestudio_formats PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
add_library(mikudancestudio_cpu_math STATIC code/src/math/cpu_math.cpp)
target_include_directories(mikudancestudio_cpu_math PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_compile_features(mikudancestudio_cpu_math PUBLIC cxx_std_17)
add_library(mikudancestudio_render_contracts STATIC code/src/render/rhi/rhi_render_pass.cpp)
target_include_directories(mikudancestudio_render_contracts PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_compile_features(mikudancestudio_render_contracts PUBLIC cxx_std_17)
include(code/cmake/Mme.cmake)
mds_add_mme()
if(MSVC)
    target_compile_options(mikudancestudio_cpu_math PRIVATE /fp:precise)
endif()
add_library(mikudancestudio_model_runtime STATIC code/src/model/model_runtime.cpp)
target_sources(mikudancestudio_model_runtime PRIVATE code/src/model/runtime_model_import.cpp code/src/model/accessory_resource.cpp code/src/model/x_decompress.cpp)
target_sources(mikudancestudio_model_runtime PRIVATE code/src/model/model_runtime_evaluation.cpp)
target_include_directories(mikudancestudio_model_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_compile_features(mikudancestudio_model_runtime PUBLIC cxx_std_17)
target_link_libraries(mikudancestudio_model_runtime PUBLIC mikudancestudio_formats mikudancestudio_cpu_math)
if(MSVC)
    target_compile_options(mikudancestudio_model_runtime PRIVATE /fp:precise)
endif()
add_executable(mds_model_cli code/src/cli/model_runtime_cli.cpp)
target_link_libraries(mds_model_cli PRIVATE mikudancestudio_model_runtime)
# Load benchmark for the .x accessory import path (watercolor scene load).
add_executable(mds_accessory_bench code/tools/programs/accessory_load_bench.cpp)
target_include_directories(mds_accessory_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/src/model)
target_link_libraries(mds_accessory_bench PRIVATE mikudancestudio_model_runtime)
set(MDS_RUNTIME_GRAPH "{")
foreach(MDS_RUNTIME_TARGET IN ITEMS mds_model_cli mikudancestudio_model_runtime mikudancestudio_cpu_math mikudancestudio_formats)
    get_target_property(MDS_RUNTIME_SOURCES ${MDS_RUNTIME_TARGET} SOURCES)
    get_target_property(MDS_RUNTIME_LINKS ${MDS_RUNTIME_TARGET} LINK_LIBRARIES)
    if(NOT MDS_RUNTIME_LINKS)
        set(MDS_RUNTIME_LINKS "")
    endif()
    string(REPLACE ";" "\",\"" MDS_RUNTIME_SOURCES "${MDS_RUNTIME_SOURCES}")
    string(REPLACE ";" "\",\"" MDS_RUNTIME_LINKS "${MDS_RUNTIME_LINKS}")
    if(NOT MDS_RUNTIME_GRAPH STREQUAL "{")
        string(APPEND MDS_RUNTIME_GRAPH ",")
    endif()
    string(APPEND MDS_RUNTIME_GRAPH "\"${MDS_RUNTIME_TARGET}\":{\"sources\":[\"${MDS_RUNTIME_SOURCES}\"],\"links\":[\"${MDS_RUNTIME_LINKS}\"]}")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/model_runtime_targets.json"
    CONTENT "${MDS_RUNTIME_GRAPH}}\n")
add_library(mikudancestudio_images STATIC code/src/render/rhi/rhi_image.cpp)
target_include_directories(mikudancestudio_images PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_compile_features(mikudancestudio_images PUBLIC cxx_std_17)
if(MSVC)
    target_compile_options(mikudancestudio_images PRIVATE /fp:precise)
endif()
add_library(mikudancestudio_rhi STATIC
    code/src/render/rhi/rhi_null.cpp
    code/src/render/rhi/rhi_frame_passes.cpp
    code/src/render/rhi/rhi_render_graph.cpp
    code/src/render/rhi/rhi_assets.cpp
    code/src/render/rhi/rhi_material_textures.cpp)
target_link_libraries(mikudancestudio_rhi PUBLIC mikudancestudio_images mikudancestudio_render_contracts)
target_link_libraries(mikudancestudio_rhi PRIVATE mikudancestudio_tool_process)
target_sources(mikudancestudio_rhi PRIVATE code/src/render/rhi/rhi_shader_inputs.cpp)
target_sources(mikudancestudio_rhi PRIVATE code/src/render/rhi/rhi_model_replay.cpp)
target_sources(mikudancestudio_rhi PRIVATE code/src/render/rhi/rhi_scene_renderer.cpp code/src/render/rhi/rhi_backend.cpp code/src/render/rhi/rhi_scene_preview.cpp)
target_sources(mikudancestudio_rhi PRIVATE code/src/render/model_geometry.cpp)
target_sources(mikudancestudio_rhi PRIVATE code/src/render/model_inputs.cpp)
target_sources(mikudancestudio_rhi PRIVATE code/src/render/self_shadow.cpp)
target_sources(mikudancestudio_rhi PRIVATE code/src/render/scene_passes.cpp code/src/render/scene_frame.cpp code/src/render/rhi/rhi_texture_mips.cpp)
target_include_directories(mikudancestudio_rhi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_compile_features(mikudancestudio_rhi PUBLIC cxx_std_17)
target_sources(mikudancestudio_rhi PRIVATE code/src/render/rhi/rhi_shader.cpp code/src/render/shader_compiler.cpp code/src/render/rhi/rhi_shader_reflection.cpp)
add_library(mikudancestudio_graphics STATIC
    code/src/render/graphics/command_buffer.cpp
    code/src/render/graphics/command_buffer_pool.cpp
    code/src/render/graphics/graphics.cpp
    code/src/render/graphics/system_info.cpp
    code/src/render/graphics/resource_registry.cpp
    code/src/render/graphics/scene_command_compiler.cpp
    code/src/render/graphics/frame_compiler.cpp
    code/src/render/graphics/graphics_context.cpp
    code/src/render/graphics/graphics_runtime.cpp
    code/src/render/graphics/graphics_host.cpp
    code/src/render/graphics/render_graph.cpp
    code/src/render/graphics/graph_frame_compiler.cpp
    code/src/render/graphics/scene_frame.cpp)
target_link_libraries(mikudancestudio_graphics PRIVATE mikudancestudio_rhi)
target_include_directories(mikudancestudio_graphics PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
get_target_property(mikudancestudio_graphics_public_includes
                    mikudancestudio_graphics INTERFACE_INCLUDE_DIRECTORIES)
foreach(path IN LISTS mikudancestudio_graphics_public_includes)
    if(path MATCHES "/src/")
        message(FATAL_ERROR
            "mikudancestudio_graphics leaks a source include directory: ${path}")
    endif()
endforeach()
target_compile_features(mikudancestudio_graphics PUBLIC cxx_std_17)
# User-layer Ray scene passes (AGENTS.md "RenderGraph 分层约束"): they inherit
# RenderGraphPass, depend only on public graphics headers, and are deliberately
# not part of mikudancestudio_graphics. Apps/tools compile and link this target.
add_library(mikudancestudio_ray_scene_passes STATIC
    code/src/render/scene_passes/ray/ray_script_ir.cpp
    code/src/render/scene_passes/ray/ray_bloom_slice.cpp
    code/src/render/scene_passes/ray/ray_config.cpp
    code/src/render/scene_passes/ray/ray_texture_io.cpp
    code/src/render/scene_passes/ray/ray_programs.cpp
    code/src/render/scene_passes/ray/ray_passes_stage1.cpp
    code/src/render/scene_passes/ray/ray_passes_stage2.cpp
    code/src/render/scene_passes/ray/ray_passes_stage3.cpp
    code/src/render/rt/rt_gpu.cpp
    code/src/render/rt/rt_scheme3.cpp
    code/src/render/scene_passes/ray/ray_pt_pass.cpp
    code/src/render/scene_passes/ray/ray_pt_preview_denoise.cpp
    code/src/render/scene_passes/ray/ray_pt_preview_svgf.cpp
    code/src/render/scene_passes/ray/ray_rt_passes.cpp
    code/src/render/scene_passes/ray/ray_scene_bridge.cpp)
target_link_libraries(mikudancestudio_ray_scene_passes PUBLIC mikudancestudio_graphics
    PRIVATE mikudancestudio_rhi)
target_include_directories(mikudancestudio_ray_scene_passes PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/scene_passes
    ${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/scene_passes/ray)
target_include_directories(mikudancestudio_ray_scene_passes PRIVATE
    ${CMAKE_CURRENT_BINARY_DIR}/generated)
# DX11/DX12 compile these embedded HLSL sources at runtime; Vulkan uses the
# SPIR-V modules generated by RaySpirvShaders.cmake below.
include(code/cmake/RayHlsl.cmake)
target_sources(mikudancestudio_ray_scene_passes PRIVATE
    "${MDS_RAY_HLSL_HEADER}" "${MDS_RAY_PT_PREVIEW_HLSL_HEADER}")
target_compile_features(mikudancestudio_ray_scene_passes PUBLIC cxx_std_17)
if(MIKUDANCESTUDIO_RHI_VULKAN)
    target_compile_definitions(mikudancestudio_graphics PRIVATE MIKUDANCESTUDIO_RHI_VULKAN=1)
endif()
add_library(mikudancestudio_mme_render STATIC
    code/src/render/mme/shader_program.cpp code/src/render/mme/shader_state.cpp code/src/render/mme/preshader.cpp
    code/src/render/mme/render_frame.cpp)
target_link_libraries(mikudancestudio_mme_render PUBLIC mikudancestudio_mme_runtime mikudancestudio_rhi)
target_sources(mikudancestudio_rhi PRIVATE code/src/render/rhi/rhi_shared_targets.cpp)
target_sources(mikudancestudio_rhi PRIVATE code/src/render/rhi/rhi_builtin_programs.cpp)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/shaders/post_process.hlsl" MDS_GENERIC_POST)
configure_file(code/cmake/rhi_generic_shaders.hpp.in generated/rhi_generic_shaders.hpp @ONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS code/src/render/shaders/post_process.hlsl)
target_include_directories(mikudancestudio_rhi PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
option(MIKUDANCESTUDIO_RHI_D3D9 "Build the opt-in D3D9 RHI adapter" ON)
if(WIN32)
    # CPU transport conversion is also used by the native application's recorder
    # when the optional DX9 RHI adapter itself is disabled.
    target_sources(mikudancestudio_rhi PRIVATE code/src/render/rhi/rhi_d3d9_replay_conversion.cpp)
    target_sources(mikudancestudio_rhi PRIVATE code/src/render/rhi/rhi_d3d9_mip_capture.cpp)
    target_link_libraries(mikudancestudio_rhi PUBLIC d3dcompiler)
endif()
if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D9)
    target_sources(mikudancestudio_rhi PRIVATE code/src/render/rhi/rhi_d3d9.cpp
        code/src/render/rhi/rhi_d3d9_texture_preparation.cpp
        code/src/render/rhi/rhi_d3d9_swapchain.cpp)
    target_link_libraries(mikudancestudio_rhi PUBLIC d3d9)
    target_compile_definitions(mikudancestudio_rhi PUBLIC
        MIKUDANCESTUDIO_RHI_D3D9=1)
endif()
set(MDS_RT_SPECTRAL_MODE HERO CACHE STRING "Reference path tracer wavelength sampling")
set_property(CACHE MDS_RT_SPECTRAL_MODE PROPERTY STRINGS RGB SINGLE HERO FULL)
if(NOT MDS_RT_SPECTRAL_MODE MATCHES "^(RGB|SINGLE|HERO|FULL)$")
    message(FATAL_ERROR "MDS_RT_SPECTRAL_MODE must be RGB, SINGLE, HERO or FULL")
endif()
if(MDS_RT_SPECTRAL_MODE STREQUAL "FULL")
    target_compile_definitions(mikudancestudio_ray_scene_passes PRIVATE MDS_RT_DENSE_QUADRATURE=1)
endif()
# All shader compilers, including the runtime D3DCompile fallback, consume
# this same self-contained source. Changing modes invalidates existing blobs.
set(reference_sources "${PROJECT_SOURCE_DIR}/code/src/render/shaders")
if(WIN32)
    set(hiz_header "${CMAKE_CURRENT_BINARY_DIR}/generated/ray_hiz.hpp")
    add_custom_command(OUTPUT "${hiz_header}"
        COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/code/tools/build/embed_hlsl.py"
            --output "${hiz_header}" "ray_hiz_cs=${reference_sources}/ray_hiz.hlsl"
        DEPENDS "${PROJECT_SOURCE_DIR}/code/tools/build/embed_hlsl.py" "${reference_sources}/ray_hiz.hlsl"
        VERBATIM)
    target_sources(mikudancestudio_ray_scene_passes PRIVATE "${hiz_header}")
endif()
set(reference_shader "${CMAKE_CURRENT_BINARY_DIR}/generated/reference_pt.hlsl")
file(READ "${reference_sources}/reference_pt.hlsl" reference_body)
foreach(part IN ITEMS reference_spectrum.hlsli acescg.hlsli spectral_table.hlsli pt_sampling.hlsli reference_sampler.hlsli reference_bsdf.hlsli reference_transport.hlsli reference_temporal.hlsli)
    file(READ "${reference_sources}/${part}" reference_include)
    string(REPLACE "#include \"${part}\"" "${reference_include}" reference_body "${reference_body}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${reference_sources}/${part}")
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${reference_sources}/reference_pt.hlsl")
file(CONFIGURE OUTPUT "${reference_shader}"
    CONTENT "#define MDS_RT_SPECTRAL_MODE MDS_RT_@MDS_RT_SPECTRAL_MODE@\n@reference_body@" @ONLY)
if(WIN32)
    get_filename_component(windows_kits "[HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows Kits\\Installed Roots;KitsRoot10]" ABSOLUTE)
    find_program(reference_fxc fxc HINTS "${windows_kits}/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64")
    if(reference_fxc)
        set(reference_dxbc "${CMAKE_CURRENT_BINARY_DIR}/generated/reference_dxbc.hpp")
        # The expanded shader and the fxc build fully determine the blob, and
        # fxc needs tens of minutes for this kernel. Key a content-addressed
        # cache on both so a clean build directory or a CI job restores the
        # blob instead of compiling it again. Override MDS_SHADER_CACHE_DIR to
        # share the cache between checkouts or to warm it from CI.
        set(MDS_SHADER_CACHE_DIR "${PROJECT_SOURCE_DIR}/out/shader-cache" CACHE PATH
            "Content-addressed cache for compiled shader binaries")
        file(READ "${reference_shader}" reference_expanded)
        string(SHA256 reference_dxbc_hash
            "${reference_expanded}\n${reference_fxc}\n/T cs_5_0 /E ReferenceCS /O3")
        set(reference_dxbc_cache
            "${MDS_SHADER_CACHE_DIR}/reference_dxbc-${reference_dxbc_hash}.hpp")
        message(STATUS "reference_dxbc cache: ${reference_dxbc_cache}")
        add_custom_command(OUTPUT "${reference_dxbc}"
            COMMAND "${CMAKE_COMMAND}"
                "-DFXC=${reference_fxc}"
                "-DSOURCE=${reference_shader}"
                "-DOUTPUT=${reference_dxbc}"
                "-DCACHE=${reference_dxbc_cache}"
                -P "${PROJECT_SOURCE_DIR}/code/cmake/ReferenceDxbc.cmake"
            DEPENDS "${reference_shader}" "${PROJECT_SOURCE_DIR}/code/cmake/ReferenceDxbc.cmake"
            COMMENT "Reference DXBC (content-addressed cache, fxc on miss)"
            VERBATIM)
        target_sources(mikudancestudio_ray_scene_passes PRIVATE "${reference_dxbc}")
        target_compile_definitions(mikudancestudio_ray_scene_passes PRIVATE MDS_REFERENCE_DXBC=1)
    else()
        set(reference_hlsl "${CMAKE_CURRENT_BINARY_DIR}/generated/reference_hlsl.hpp")
        add_custom_command(OUTPUT "${reference_hlsl}"
            COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/code/tools/build/embed_hlsl.py"
                --output "${reference_hlsl}"
                "reference_cs=${reference_shader}"
            DEPENDS "${PROJECT_SOURCE_DIR}/code/tools/build/embed_hlsl.py"
                    "${reference_shader}" VERBATIM)
        target_sources(mikudancestudio_ray_scene_passes PRIVATE "${reference_hlsl}")
    endif()
    target_link_libraries(mikudancestudio_ray_scene_passes PRIVATE d3d11 d3dcompiler)
endif()
option(MIKUDANCESTUDIO_RHI_D3D11 "Build the isolated minimal DX11 lifecycle adapter" ON)
option(MIKUDANCESTUDIO_RHI_D3D12 "Build the optional DX12 lifecycle and model adapter" ON)
option(MIKUDANCESTUDIO_RHI_VULKAN "Build the optional Vulkan 1.3 offscreen adapter (requires SDK and DXC)" OFF)
option(MIKUDANCESTUDIO_RHI_METAL "Build the native macOS Metal adapter" OFF)
set(MDS_SHARC_SDK_ROOT "" CACHE PATH "Local NVIDIA SHaRC SDK checkout for Vulkan (empty disables SHaRC)")
if(NOT MDS_SHARC_SDK_ROOT STREQUAL "")
    if(NOT MIKUDANCESTUDIO_RHI_VULKAN)
        message(FATAL_ERROR "MDS_SHARC_SDK_ROOT requires MIKUDANCESTUDIO_RHI_VULKAN=ON")
    endif()
    set(MDS_SHARC_SDK_HEADERS)
    foreach(header IN ITEMS HashGridCommon.h HashGridTypes.h SharcCommon.h SharcTypes.h)
        list(APPEND MDS_SHARC_SDK_HEADERS "${MDS_SHARC_SDK_ROOT}/include/${header}")
    endforeach()
    foreach(required_file IN ITEMS "${MDS_SHARC_SDK_ROOT}/License.md" ${MDS_SHARC_SDK_HEADERS})
        if(NOT EXISTS "${required_file}" OR IS_DIRECTORY "${required_file}")
            message(FATAL_ERROR "MDS_SHARC_SDK_ROOT must point to a local NVIDIA SHaRC SDK checkout: missing file ${required_file}")
        endif()
    endforeach()
    target_compile_definitions(mikudancestudio_ray_scene_passes PRIVATE MDS_SHARC_SDK=1)
    target_compile_definitions(mikudancestudio_rhi PRIVATE MDS_VULKAN_SHARC_FEATURES=1)
endif()
if(MIKUDANCESTUDIO_RHI_VULKAN OR MIKUDANCESTUDIO_RHI_METAL)
    include(code/cmake/SpirvShaders.cmake)
    include(code/cmake/RaySpirvShaders.cmake)
    target_sources(mikudancestudio_ray_scene_passes PRIVATE "${MDS_RAY_SPIRV_HEADER}")
    # Only these backends consume the embedded SPIR-V; DX11/DX12 and
    # formats-only builds compile the same library from the HLSL header alone.
    target_compile_definitions(mikudancestudio_ray_scene_passes PRIVATE
        MIKUDANCESTUDIO_RAY_SPIRV=1)
endif()
if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D12)
    include(code/cmake/ReferenceDxil.cmake)
    # DXIL variants of the user-layer ray-query passes (scheme 3 / scheme 4).
    include(code/cmake/RayPassDxil.cmake)
endif()
if(MIKUDANCESTUDIO_RHI_VULKAN)
    include(code/cmake/VulkanShaders.cmake)
endif()
if(MIKUDANCESTUDIO_RHI_METAL)
    include(code/cmake/Metal.cmake)
endif()
if(WIN32 AND (MIKUDANCESTUDIO_RHI_D3D11 OR MIKUDANCESTUDIO_RHI_D3D12))
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/shaders/model_material_vertex.hlsl" MDS_MODEL_VS)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/shaders/model_material_pixel.hlsl" MDS_MODEL_PS)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/shaders/model_dx9_compatibility.hlsl" MDS_MODEL_DX9_COMPATIBILITY)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/shaders/fixed_screen.hlsl" MDS_FIXED_SCREEN)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/shaders/builtin_shadow.hlsl" MDS_BUILTIN_SHADOW)
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/code/src/render/shaders/post_process.hlsl" MDS_POST_PROCESS)
    configure_file(code/cmake/rhi_model_shaders.hpp.in generated/rhi_model_shaders.hpp @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        code/src/render/shaders/model_material_vertex.hlsl code/src/render/shaders/model_material_pixel.hlsl
        code/src/render/shaders/model_dx9_compatibility.hlsl code/src/render/shaders/fixed_screen.hlsl
        code/src/render/shaders/builtin_shadow.hlsl code/src/render/shaders/post_process.hlsl)
    target_include_directories(mikudancestudio_rhi PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
endif()
if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D11)
    target_sources(mikudancestudio_rhi PRIVATE code/src/render/rhi/rhi_d3d11.cpp)
    target_link_libraries(mikudancestudio_rhi PUBLIC d3d11 dxgi d3dcompiler)
    target_compile_definitions(mikudancestudio_rhi PUBLIC MIKUDANCESTUDIO_RHI_D3D11=1)
endif()
if(WIN32 AND MIKUDANCESTUDIO_RHI_D3D12)
    target_sources(mikudancestudio_rhi PRIVATE code/src/render/rhi/rhi_d3d12.cpp)
    target_link_libraries(mikudancestudio_rhi PUBLIC d3d12 dxgi d3dcompiler)
    target_compile_definitions(mikudancestudio_rhi PUBLIC MIKUDANCESTUDIO_RHI_D3D12=1)
endif()
add_executable(mds_scene_cli code/src/cli/scene_cli.cpp)
target_link_libraries(mds_scene_cli PRIVATE mikudancestudio_formats)

include(CTest)
if(BUILD_TESTING)
    include(code/cmake/PortableGraphicsTests.cmake)
endif()

# Scene-layer convenience above Graphics. The lower graphics target deliberately
# does not depend on the scene producer; applications that only need commands
# and resources do not pay for PMX/PMM scene state.
add_library(mikudancestudio_graphics_scene STATIC code/src/render/graphics/graphics_scene.cpp)
target_link_libraries(mikudancestudio_graphics_scene PUBLIC mikudancestudio_graphics)
target_link_libraries(mikudancestudio_graphics_scene PRIVATE mikudancestudio_scene_render)
target_include_directories(mikudancestudio_graphics_scene PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_include_directories(mikudancestudio_graphics_scene PRIVATE code/src/render/graphics)
get_target_property(mikudancestudio_graphics_scene_public_includes
                    mikudancestudio_graphics_scene INTERFACE_INCLUDE_DIRECTORIES)
foreach(path IN LISTS mikudancestudio_graphics_scene_public_includes)
    if(path MATCHES "/src/")
        message(FATAL_ERROR
            "mikudancestudio_graphics_scene leaks a source include directory: ${path}")
    endif()
endforeach()
target_compile_features(mikudancestudio_graphics_scene PUBLIC cxx_std_17)

if(MIKUDANCESTUDIO_FORMATS_ONLY)
    return()
endif()
# ---------------------------------------------------------------------------
# Dependencies (provisioned by Conan; see conanfile.py / code/recipes/)
# ---------------------------------------------------------------------------
find_package(BULLET275 REQUIRED)
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    add_subdirectory(code/src/math/mmd_compat)
endif()

# The first portable M1 boundary: Bullet world ownership has no Win32 or D3D9
# dependency. On non-Windows hosts this target and its headless test can build
# while the existing GUI and DirectX backends remain Windows-only.
add_library(mikudancestudio_physics STATIC
    code/src/physics/physics_world_state.cpp
    code/src/physics/cpu_scene_simulation.cpp)
target_include_directories(mikudancestudio_physics PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_link_libraries(mikudancestudio_physics PUBLIC BULLET275::BULLET275)
if(TARGET mikudancestudio_math)
    target_link_libraries(mikudancestudio_physics PRIVATE mikudancestudio_math)
endif()

include(code/cmake/SceneRuntime.cmake)
mds_add_scene_runtime(mikudancestudio_physics)

if(BUILD_TESTING)
    add_executable(physics_world_state_test code/tests/unit/physics/physics_world_state_test.cpp)
    target_link_libraries(physics_world_state_test PRIVATE mikudancestudio_physics)
    add_test(NAME physics_world_state COMMAND physics_world_state_test)
    add_executable(cpu_scene_simulation_test code/tests/unit/simulation/cpu_scene_simulation_test.cpp)
    target_link_libraries(cpu_scene_simulation_test PRIVATE mikudancestudio_physics)
    add_test(NAME cpu_scene_simulation COMMAND cpu_scene_simulation_test)
endif()


if(NOT WIN32)
    return()
endif()

# ---------------------------------------------------------------------------
# Core static library: application state, math, startup chain, effect API.
# ---------------------------------------------------------------------------
add_library(mikudancestudio_core STATIC
    code/src/app/mmd_app.cpp
    code/src/app/globals.cpp
    code/src/app/app_ctor.cpp
    code/src/app/runtime_state.cpp
    code/src/app/app_defaults.cpp
    code/src/main/charset_conv.cpp
    code/src/math/color_lerp.cpp
    code/src/math/math_runtime.cpp
    code/src/window/path_utils.cpp
    code/src/window/window_init.cpp
    code/src/window/ui_init.cpp
    code/src/window/ui_font.cpp
    code/src/window/wndproc.cpp
    code/src/window/localize_ui.cpp
    code/src/window/wndproc_aux_windows.cpp
    code/src/window/command_dispatch.cpp
    code/src/window/frame_line_edit.cpp
    code/src/window/accessory_paste.cpp
    code/src/media/wave_audio.cpp
    code/src/media/wave_data_chunk.cpp
    code/src/media/media_load.cpp
    code/src/window/command_impl.cpp
    code/src/app/frame_driver.cpp
    code/src/app/playback_catchup.cpp
    code/src/app/playback_state.cpp
    code/src/app/timeline_advance.cpp
    code/src/app/scene_timeline_bridge.cpp
    code/src/app/frame_modes.cpp
    code/src/app/frame_modes_bone.cpp
    code/src/app/key_ladder.cpp
    code/src/app/pump_edit_keys.cpp
    code/src/app/pump_navigation.cpp
    code/src/physics/physics_create.cpp
    code/src/physics/physics_frame.cpp
    code/src/physics/scene_create.cpp
    code/src/physics/scene_dispose.cpp
    code/src/render/d3d_init.cpp
    code/src/render/render_states.cpp
    code/src/render/stereo_nvapi.cpp
    code/src/render/frame_scene.cpp
    code/src/render/sprite_overlay.cpp
    code/src/render/overlay_producers.cpp
    code/src/render/capture_downsample.cpp
    code/src/render/debug_geometry.cpp
    code/src/render/accessory.cpp
    code/src/render/model_renderers.cpp
    code/src/render/model_batch_bridge.cpp
    code/src/render/model_cpu_preview.cpp
    code/src/render/editor_viewport.cpp
    code/src/render/scene_cpu_frame.cpp
    code/src/render/scene_cpu_submission.cpp
    code/src/render/model_input_bridge.cpp
    code/src/render/rhi/rhi_scene_history.cpp
    code/src/render/rhi/rhi_history_replay.cpp
    code/src/render/bg_overlay.cpp
    code/src/render/device_reset.cpp
    code/src/app/avi_record_start.cpp
    code/src/app/record_readback.cpp
    code/src/app/dshow_record_graph.cpp
    code/src/model/model_init.cpp
    code/src/model/pose_trace.cpp
    code/src/model/path_resolve.cpp
    code/src/model/pmd_load.cpp
    code/src/model/runtime_cpu_model.cpp
    code/src/model/runtime_cpu_scene.cpp
    code/src/model/runtime_cpu_accessory.cpp
    code/src/render/runtime_cpu_scene_producer.cpp
    code/src/model/runtime_cpu_tracks.cpp
    code/src/model/cpu_pose_schedule.cpp
    code/src/model/bone_transform.cpp
    code/src/model/model_keyframe_advance.cpp
    code/src/model/model_keyframe_edit.cpp
    code/src/model/model_key_reduction.cpp
    code/src/model/bone_edit_undo.cpp
    code/src/model/model_frame_seek.cpp
    code/src/model/vmd_load.cpp
    code/src/model/vmd_track_apply.cpp
    code/src/model/track_apply.cpp
    code/src/model/key_registrars.cpp
    code/src/model/morph_apply.cpp
    code/src/model/model_skinning.cpp
    code/src/model/pmx_load.cpp
    code/src/model/add_model.cpp
    code/src/model/model_query_helpers.cpp
    code/src/model/model_dispose.cpp
    code/src/model/bone_sort.cpp
    code/src/model/post_load_init.cpp
    code/src/render/fill_panel.cpp
    code/src/window/wm_paint.cpp
    code/src/window/ui_timeline_gfx.cpp
    code/src/window/ui_control_text.cpp
    code/src/window/ui_ctlcolor.cpp
    code/src/window/ui_edit_commit.cpp
    code/src/window/dialog_procs.cpp
    code/src/window/frame_range_apply.cpp
    code/src/io/pmm_save.cpp
    code/src/io/pmd_save.cpp
    code/src/io/io_device_helpers.cpp
    code/src/io/vpd_file.cpp
    code/src/io/vmd_save.cpp
    code/src/io/pmm_load_dispatch.cpp
    code/src/io/pmm_v1_layout_win.cpp
    code/src/io/pmm_load_v2.cpp
    code/src/io/pmm_playback_options.cpp
    code/src/io/pmm_load_v1.cpp
    code/src/window/ui_scroll_mouse.cpp
    code/src/window/ui_panel_paint.cpp
    code/src/window/ui_refresh.cpp
    code/src/window/ui_notify.cpp
    code/src/window/ui_hscroll.cpp
    code/src/window/ui_dropfiles.cpp
    code/src/window/ui_panel_sweep.cpp
      code/src/window/ui_view_refresh.cpp
      code/src/window/ui_model_reload.cpp
      code/src/window/ui_selection_reeval.cpp
    code/src/window/ui_editor_click.cpp
    code/src/window/timeline_selection.cpp
    code/src/window/ui_frame_step.cpp
    code/src/window/ui_frame_refresh.cpp
    code/src/window/ui_mousemove.cpp
    code/src/window/ui_windowsize.cpp
    code/src/window/mic_window.cpp
    code/src/app/subsystem_init.cpp
    code/src/app/reset_app_state.cpp
    code/src/app/scene_ownership.cpp
    code/src/app/app_utilities.cpp
    code/src/app/shutdown_cleanup.cpp
    code/src/app/oni_kinect.cpp
    code/src/app/oni_skeleton_pump.cpp
    code/src/io/vsq_load.cpp
    code/src/window/dialog_select_ops.cpp
    code/src/window/ui_viewport_refresh.cpp
    code/src/window/ui_viewport_layout.cpp
    code/src/window/ui_mouse_misc.cpp
    code/src/window/ui_palette.cpp
    code/src/window/command_file_menu.cpp
    code/src/window/command_view_menu.cpp
    code/src/window/physics_model_dialog.cpp
    code/src/window/model_order_dialog.cpp
    code/src/window/gravity_setting_dialog.cpp
    code/src/window/english_name_dialog.cpp
    code/src/window/edge_thickness_dialog.cpp
    code/src/window/enhance_model_io.cpp
    code/src/window/misc_dialogs.cpp
    code/src/window/command_frame_edit.cpp
    code/src/window/frame_clipboard.cpp
    code/src/model/global_key_registration.cpp
    code/src/window/command_panel_toggles.cpp
    code/src/window/bone_pose_clipboard.cpp
    code/src/window/bone_pose_edit.cpp
    code/src/window/command_frame_register.cpp
    code/src/features/dialog_helpers.cpp
    code/src/features/audio_pose_helpers.cpp
    code/src/render/draw_glyph.cpp
    code/src/render/toon_textures.cpp
    code/src/render/scene_font.cpp
    code/src/render/mme/mme_bridge.cpp
    code/src/render/mme/portable_effect.cpp
    code/src/exports/effect_api.cpp
    code/src/app/late_ports.cpp
)

target_include_directories(mikudancestudio_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
# Host integration surface for embedded MMEffect (mme_bridge -> MmeHost* declarations).
target_include_directories(mikudancestudio_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/code/third_party/mmeffect/include)
target_link_libraries(mikudancestudio_core PUBLIC
    mikudancestudio_physics
    mikudancestudio_formats
    mikudancestudio_rhi
    BULLET275::BULLET275
    user32      # RegisterClass / CreateWindow / MessageBox
    gdi32       # CreateSolidBrush / GetStockObject
    msimg32     # GradientFill (0x40DF10 panel fill)
    comctl32    # InitCommonControls
    shell32     # DragAcceptFiles
    d3d9        # IDirect3DDevice9 (device slot at sub1d574+120032)
    vfw32       # DrawDibDraw (0x4168D0) + AVIFile*/AVIStream* (0x433250 background AVI)
    avifil32    # AVIFile/AVIStream background playback (0x4168D0)
    ole32       # CoInitialize/CoUninitialize (0x467313 / 0x4096C0)
    strmiids    # DirectShow IIDs/CLSIDs (recording graph 0x408F20..0x409A80)
    uuid        # IID_IPropertyBag / IID_IAMVfwCompressDialogs etc.
)
target_link_libraries(mikudancestudio_core PRIVATE mikudancestudio_cpu_math)
if (MSVC)
    # Align the PMX skinning stride workers with the original's VCOMP90
    # parallel regions (x64 _vcomp_fork, default static schedule).
    target_compile_options(mikudancestudio_core PRIVATE /openmp)
endif()
if(TARGET mikudancestudio_math)
    target_link_libraries(mikudancestudio_core PRIVATE mikudancestudio_math)
endif()

# ---------------------------------------------------------------------------
# Porting-era diagnostics.  The MIKUDANCESTUDIO_* environment probes
# (state dumps, A/B traces, canaries) are comparison tooling against the
# original binaries, not product features.  Default OFF: the shipped build
# contains none of that code.  Turn ON only while running A/B sessions:
#   cmake -B build-x64/diag -DMIKUDANCESTUDIO_DIAG=ON ..
# ---------------------------------------------------------------------------
option(MIKUDANCESTUDIO_DIAG
       "Compile the porting-era diagnostics probes (MIKUDANCESTUDIO_* env dumps/traces)" OFF)
option(MIKUDANCESTUDIO_RHI_PREVIEW "Include RHI editor viewport and independent host (runtime default DX9)" ON)
if(MIKUDANCESTUDIO_DIAG OR (MIKUDANCESTUDIO_RHI_PREVIEW AND (MIKUDANCESTUDIO_RHI_D3D11 OR MIKUDANCESTUDIO_RHI_D3D12 OR MIKUDANCESTUDIO_RHI_VULKAN)))
    target_compile_definitions(mikudancestudio_core PUBLIC MIKUDANCESTUDIO_CPU_RENDERING=1)
    target_sources(mikudancestudio_core PRIVATE code/src/render/editor_scene.cpp)
    target_sources(mikudancestudio_core PRIVATE code/src/main/rhi_preview_host.cpp)
endif()
if (MIKUDANCESTUDIO_DIAG)
    target_compile_definitions(mikudancestudio_core PUBLIC MIKUDANCESTUDIO_DIAG=1)
    target_link_libraries(mikudancestudio_core PUBLIC d3dcompiler) # diagnostic depth-history shader
    target_sources(mikudancestudio_core PRIVATE code/src/io/pmm_runtime_parity_diag.cpp)
    target_sources(mikudancestudio_core PRIVATE code/src/io/pmm_world_parity_diag.cpp)
endif()

# ---------------------------------------------------------------------------
# Main executable.  WIN32 subsystem matches the original PE header
# (Subsystem 2, GUI).  Exports (Exp*) come from code/src/exports/MikuMikuDance.def
# exactly like the original export table at RVA 0x00141328.
# ---------------------------------------------------------------------------
if (CMAKE_SIZEOF_VOID_P EQUAL 8)
    # x64 build embeds the original x64 manifest (amd64 dependencies +
    # Data\MMDxShow.dll reg-free COM) - the x86 manifest's x86 assemblies
    # make the 64-bit loader fail with STATUS_INVALID_IMAGE_FORMAT.
    set(MIKUDANCESTUDIO_GEN_RES res/gen_resources_x64.res)
else()
    set(MIKUDANCESTUDIO_GEN_RES res/gen_resources.res)
endif()
target_include_directories(mikudancestudio_core PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_executable(MikuDanceStudio WIN32
    "${CMAKE_CURRENT_BINARY_DIR}/generated/version.rc"
    code/src/main/winmain.cpp
    res/MMD.rc
    ${MIKUDANCESTUDIO_GEN_RES}
    ${CMAKE_CURRENT_SOURCE_DIR}/code/src/exports/MikuMikuDance.def
)

target_link_libraries(MikuDanceStudio PRIVATE
    mikudancestudio_core
    winmm      # timeGetTime - main loop timing
    dsound     # original timeline/audio subsystem initialization (0x4C2470)
    user32
)

# gen_resources.res re-embeds the original .rsrc byte-exact; link.exe accepts
# .res directly as an input file (CMake itself would classify it as <None>).
# /MANIFEST:NO keeps the linker from adding a default manifest on top of the
# original one embedded through the .res.
target_link_options(MikuDanceStudio PRIVATE
    "/MAP:${CMAKE_CURRENT_BINARY_DIR}/MikuDanceStudio.map"
    "/MANIFEST:NO"
    "${CMAKE_CURRENT_SOURCE_DIR}/${MIKUDANCESTUDIO_GEN_RES}"
)
set_target_properties(MikuDanceStudio PROPERTIES
    OUTPUT_NAME "MikuDanceStudio"
    # Export the 37 Exp* symbols from the .def file (ordinals 1..37).
    ENABLE_EXPORTS ON
)

# ---------------------------------------------------------------------------
# MMDxShow.dll - the companion DirectShow push-source filter.  Built for both
# architectures: the x86 build pins the VC8 original's layout
# (../MikuMikuDanceE_v932/Data/MMDxShow.dll), the x64 build pins the VC10
# rebuild (../MikuMikuDanceE_v932x64/Data/MMDxShow.dll) - the per-flavour
# static_asserts live in code/src/mmdxshow/mmdxshow.hpp.  Both originals export
# the same ordinals 1..5 via the .def (no per-arch def needed).
# ---------------------------------------------------------------------------
add_library(MMDxShow SHARED
    code/src/mmdxshow/dll_main.cpp
    code/src/mmdxshow/enumerators.cpp
    code/src/mmdxshow/source_base.cpp
    code/src/mmdxshow/push_source.cpp
    code/src/mmdxshow/push_pin.cpp
    code/src/mmdxshow/guids.cpp
)
target_include_directories(MMDxShow PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/src/mmdxshow)
target_link_libraries(MMDxShow PRIVATE
    kernel32 advapi32 gdi32 user32 ole32 uuid
)
target_link_options(MMDxShow PRIVATE
    "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/code/src/mmdxshow/MMDxShow.def")
set_target_properties(MMDxShow PROPERTIES
    OUTPUT_NAME "MMDxShow"
)

# Effect engine linked directly into the host; no proxy or injection DLL.
include(code/cmake/D3dxRuntime.cmake)
add_library(MMEffect STATIC
    code/third_party/mmeffect/src/mme_host.cpp
    code/third_party/mmeffect/src/mme_portable.cpp
    code/third_party/mmeffect/src/mmhack/mmhack_registry.cpp
    code/third_party/mmeffect/src/mmhack/mmhack_material.cpp
    code/third_party/mmeffect/src/mmhack/mmhack_material_table.cpp
    code/third_party/mmeffect/src/mmhack/mmhack_lightmatrix.cpp
    code/third_party/mmeffect/src/mmhack/mmhack_getters.cpp
    code/third_party/mmeffect/src/mmeffect/anime_texture.cpp
    code/third_party/mmeffect/src/mmeffect/callbacks.cpp
    code/third_party/mmeffect/src/mmeffect/effect_engine.cpp
    code/third_party/mmeffect/src/mmeffect/emm_manager.cpp
    code/third_party/mmeffect/src/mmeffect/ini_file.cpp
    code/third_party/mmeffect/src/mmeffect/material_bind.cpp
    code/third_party/mmeffect/src/mmeffect/mme_context.cpp
    code/third_party/mmeffect/src/mmeffect/mme_dlg.cpp
    code/third_party/mmeffect/src/mmeffect/mme_globals.cpp
    code/third_party/mmeffect/src/mmeffect/mme_log.cpp
    code/third_party/mmeffect/src/mmeffect/mme_ui.cpp
    code/third_party/mmeffect/src/mmeffect/mme_util.cpp
    code/third_party/mmeffect/src/mmeffect/model_data.cpp
    code/third_party/mmeffect/src/mmeffect/pass_planner.cpp
    code/third_party/mmeffect/src/mmeffect/render_snapshot.cpp
    code/third_party/mmeffect/src/mmeffect/sas_exec.cpp
    code/third_party/mmeffect/src/mmeffect/sas_interpreter.cpp
)
if(MIKUDANCESTUDIO_DIAG)
    target_compile_definitions(MMEffect PRIVATE MIKUDANCESTUDIO_DIAG=1)
endif()
target_include_directories(MMEffect PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/code/third_party/mmeffect/include
    PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/code/third_party/mmeffect/src/mmhack   # mmhack_state.h
    ${CMAKE_CURRENT_SOURCE_DIR}/code/include          # d3dx_api.hpp (typed forwarding to PE imports)
)
target_compile_definitions(MMEffect PUBLIC MIKUDANCESTUDIO_MME_EMBEDDED=1)
target_link_libraries(MMEffect PUBLIC D3DXRuntime mikudancestudio_mme_runtime)
target_link_libraries(MMEffect PRIVATE
    d3dcompiler # immutable portable source preprocessing at native effect load
    user32       # Windows, menus and messages
    gdi32        # GDI+ backend
    gdiplus      # Animated textures (GIF/APNG decoding)
    comctl32     # Assignment dialog list view
    comdlg32     # Effect file selection dialog
    shell32
    ole32
    winmm        # timeGetTime
    shlwapi
    advapi32
)
target_link_libraries(MikuDanceStudio PRIVATE MMEffect)
if(MIKUDANCESTUDIO_DIAG OR (MIKUDANCESTUDIO_RHI_PREVIEW AND (MIKUDANCESTUDIO_RHI_D3D11 OR MIKUDANCESTUDIO_RHI_D3D12 OR MIKUDANCESTUDIO_RHI_VULKAN)))
    add_executable(mds_rhi_preview code/src/cli/rhi_preview_main.cpp)
    target_link_libraries(mds_rhi_preview PRIVATE mikudancestudio_core MMEffect dsound)
    target_link_options(mds_rhi_preview PRIVATE "/MANIFEST:NO" "${CMAKE_CURRENT_SOURCE_DIR}/${MIKUDANCESTUDIO_GEN_RES}")
endif()

# Resource IDs are distinct from the host. Icon child IDs are explicit too.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(BUILD_TESTING)
    add_test(NAME cpu_live_evidence COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_cpu_live_evidence.py)
    if(TARGET mds_rhi_preview)
        foreach(api dx11 dx12 vulkan)
            if((api STREQUAL "dx11" AND MIKUDANCESTUDIO_RHI_D3D11) OR
               (api STREQUAL "dx12" AND MIKUDANCESTUDIO_RHI_D3D12) OR
               (api STREQUAL "vulkan" AND MIKUDANCESTUDIO_RHI_VULKAN))
                add_test(NAME rhi_hidden_cpu_presentation_${api}
                    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_hidden_cpu_presentation.py
                    --preview $<TARGET_FILE:mds_rhi_preview> --api ${api})
                set_tests_properties(rhi_hidden_cpu_presentation_${api} PROPERTIES TIMEOUT 180 LABELS "hidden;presentation;cpu-import")
            endif()
        endforeach()
        foreach(api dx11 dx12)
            if((api STREQUAL "dx11" AND MIKUDANCESTUDIO_RHI_D3D11) OR
               (api STREQUAL "dx12" AND MIKUDANCESTUDIO_RHI_D3D12))
                foreach(driver hardware warp)
                    add_test(NAME rhi_independent_${api}_${driver}
                        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_independent_rhi.py
                        --preview $<TARGET_FILE:mds_rhi_preview>
                        --application $<TARGET_FILE:MikuDanceStudio> --api ${api} --driver ${driver})
                    set_tests_properties(rhi_independent_${api}_${driver} PROPERTIES
                        TIMEOUT 180 RUN_SERIAL TRUE LABELS "graphics;cpu-import")
                endforeach()
            endif()
        endforeach()
    endif()
endif()
set(MME_ICON_RES ${CMAKE_CURRENT_BINARY_DIR}/mme_icon.res)
add_custom_command(
    OUTPUT ${MME_ICON_RES}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/code/scripts/gen_mme_icon.py
            ${CMAKE_CURRENT_SOURCE_DIR}/code/third_party/mmeffect/res/res_mme.ico
            ${CMAKE_CURRENT_SOURCE_DIR}/code/third_party/mmeffect/include/mme_resources.h
            ${MME_ICON_RES}
    DEPENDS code/scripts/gen_mme_icon.py code/scripts/gen_resources.py
            code/third_party/mmeffect/res/res_mme.ico
            code/third_party/mmeffect/include/mme_resources.h
    VERBATIM)
target_sources(MikuDanceStudio PRIVATE
    code/third_party/mmeffect/res/MMEffect.rc ${MME_ICON_RES})
target_link_options(MikuDanceStudio PRIVATE "${MME_ICON_RES}")

if(BUILD_TESTING)
    include(code/cmake/Win32LegacyTests.cmake)
endif()

if(WIN32 AND NOT MIKUDANCESTUDIO_FORMATS_ONLY AND BUILD_TESTING)
    add_executable(scene_runtime_native_test code/tests/unit/scene/scene_runtime_native_test.cpp)
    target_link_libraries(scene_runtime_native_test PRIVATE mikudancestudio_scene_runtime mikudancestudio_core MMEffect dsound)
    add_test(NAME scene_runtime_native COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_runtime_cpu_scene.py --test $<TARGET_FILE:scene_runtime_native_test>)
    set_tests_properties(scene_runtime_native PROPERTIES LABELS "cpu_no_windows;p2" TIMEOUT 180)
endif()
