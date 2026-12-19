function(mds_add_scene_render)
    if(TARGET mikudancestudio_scene_render OR NOT TARGET mikudancestudio_rhi)
        return()
    endif()
    get_filename_component(mds_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    add_library(mikudancestudio_rt_scene STATIC "${mds_root}/src/render/rt/rt_scene.cpp")
    target_include_directories(mikudancestudio_rt_scene PUBLIC "${mds_root}/include")
    target_compile_definitions(mikudancestudio_rt_scene PRIVATE MDS_RT_SPECTRAL_MODE=MDS_RT_${MDS_RT_SPECTRAL_MODE})
    target_compile_features(mikudancestudio_rt_scene PUBLIC cxx_std_17)
    add_library(mikudancestudio_scene_render STATIC "${mds_root}/src/render/scene_frame_producer.cpp"
        "${mds_root}/src/render/scene_editor_overlay.cpp"
        "${mds_root}/src/render/physics_debug_geometry.cpp")
    target_sources(mikudancestudio_scene_render PRIVATE "${mds_root}/src/render/export_job.cpp"
        "${mds_root}/src/render/rt/rt_scene_frame.cpp")
    target_link_libraries(mikudancestudio_scene_render PUBLIC mikudancestudio_rt_scene)
    target_link_libraries(mikudancestudio_scene_render PUBLIC mikudancestudio_scene_runtime mikudancestudio_rhi)
    target_sources(mikudancestudio_scene_render PRIVATE "${mds_root}/src/render/mme/scene_effects.cpp")
    target_link_libraries(mikudancestudio_scene_render PUBLIC mikudancestudio_mme_render)
    if(TARGET mikudancestudio_ray_scene_passes)
        target_link_libraries(mikudancestudio_scene_render PUBLIC mikudancestudio_ray_scene_passes)
    endif()
    if(MSVC)
        target_compile_options(mikudancestudio_scene_render PRIVATE /fp:precise /utf-8)
    else()
        target_compile_options(mikudancestudio_scene_render PRIVATE -ffp-contract=off)
    endif()
    add_executable(mds_render_cli "${mds_root}/src/tools/render_cli.cpp")
    target_link_libraries(mds_render_cli PRIVATE mikudancestudio_scene_render)
    if(BUILD_TESTING)
        add_executable(mme_fx_depth_format_test "${mds_root}/tests/unit/mme/mme_fx_depth_format_test.cpp")
        target_link_libraries(mme_fx_depth_format_test PRIVATE mikudancestudio_scene_render)
        add_test(NAME mme_fx_depth_format COMMAND mme_fx_depth_format_test)
        set_tests_properties(mme_fx_depth_format PROPERTIES LABELS "mme-execution;headless;portable")
        # Scheme-2 GPU reference tracer through rhi::Device: the dx11/dx12
        # entries are the default Windows backends. The printed gpu= content
        # hash is the A/B evidence for the RHI migration, and an unavailable
        # adapter skips with 77 instead of failing.
        if(WIN32 AND TARGET mikudancestudio_ray_scene_passes)
            foreach(MDS_REFERENCE_BACKEND IN ITEMS dx11 dx12)
                add_executable(rt_gpu_reference_${MDS_REFERENCE_BACKEND}_test
                    "${mds_root}/tests/unit/rt/rt_gpu_reference_test.cpp")
                target_link_libraries(rt_gpu_reference_${MDS_REFERENCE_BACKEND}_test
                    PRIVATE mikudancestudio_scene_render)
                add_test(NAME rt_gpu_reference_${MDS_REFERENCE_BACKEND}
                    COMMAND rt_gpu_reference_${MDS_REFERENCE_BACKEND}_test ${MDS_REFERENCE_BACKEND})
                set_tests_properties(rt_gpu_reference_${MDS_REFERENCE_BACKEND} PROPERTIES
                    LABELS "offscreen;ray;gpu" SKIP_RETURN_CODE 77 TIMEOUT 3600)
            endforeach()
        endif()
    endif()
endfunction()
