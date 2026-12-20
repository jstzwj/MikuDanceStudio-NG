# Win32 / DX9 / MME / legacy core tests.
option(MIKUDANCESTUDIO_STRICT_PHYSICS_PARITY
    "Register historical MMD bitwise physics checks for the upstream Bullet build" OFF)
set(MIKUDANCESTUDIO_RAY_TEST_EFFECT "" CACHE FILEPATH
    "Optional local ray.fx for real-asset GPU regression tests")
add_executable(vmd_save_adapter_test code/tests/unit/io/vmd_save_adapter_test.cpp)
target_link_libraries(vmd_save_adapter_test PRIVATE
    mikudancestudio_core MMEffect dsound)
add_test(NAME vmd_save_adapter COMMAND vmd_save_adapter_test)
add_executable(vmd_load_adapter_test code/tests/unit/io/vmd_load_adapter_test.cpp)
target_link_libraries(vmd_load_adapter_test PRIVATE
    mikudancestudio_core MMEffect dsound)
add_test(NAME vmd_load_adapter COMMAND vmd_load_adapter_test)
add_executable(vmd_record_decode_test code/tests/unit/io/vmd_record_decode_test.cpp code/src/model/vmd_load.cpp code/src/model/vmd_track_apply.cpp)
target_link_libraries(vmd_record_decode_test PRIVATE mikudancestudio_formats)
target_include_directories(vmd_record_decode_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_link_libraries(vmd_record_decode_test PRIVATE user32)
add_test(NAME vmd_record_decode COMMAND vmd_record_decode_test)
add_executable(key_registrars_test code/tests/unit/editor/key_registrars_test.cpp code/src/model/key_registrars.cpp)
target_include_directories(key_registrars_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_link_libraries(key_registrars_test PRIVATE user32 D3DXRuntime)
add_test(NAME key_registrars COMMAND key_registrars_test)
add_executable(bullet_allocation_test code/tests/unit/physics/bullet_allocation_test.cpp)
target_link_libraries(bullet_allocation_test PRIVATE BULLET275::BULLET275)
add_test(NAME bullet_allocation COMMAND bullet_allocation_test)
add_executable(background_quad_test code/tests/unit/editor/background_quad_test.cpp)
target_include_directories(background_quad_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
add_test(NAME background_quad COMMAND background_quad_test)
add_executable(background_picture_test code/tests/unit/editor/background_picture_test.cpp)
add_executable(background_placement_oracle_test code/tests/unit/editor/background_placement_oracle_test.cpp)
add_executable(background_filter_oracle_test code/tests/unit/editor/background_filter_oracle_test.cpp)
target_link_libraries(background_filter_oracle_test PRIVATE mikudancestudio_rhi D3DXRuntime d3d9 user32)
add_test(NAME background_filter_native COMMAND background_filter_oracle_test)
set_tests_properties(background_filter_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
target_link_libraries(background_placement_oracle_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
target_compile_definitions(background_placement_oracle_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_link_options(background_placement_oracle_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
endif()
target_link_libraries(background_picture_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
target_compile_definitions(background_picture_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_link_options(background_picture_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
endif()
add_test(NAME background_picture COMMAND background_picture_test)
set_tests_properties(background_picture PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_executable(mmdxshow_protocol_test code/tests/unit/app/mmdxshow_protocol_test.cpp)
target_link_libraries(mmdxshow_protocol_test PRIVATE ole32 strmiids)
add_dependencies(mmdxshow_protocol_test MMDxShow)
add_test(NAME mmdxshow_protocol COMMAND mmdxshow_protocol_test $<TARGET_FILE:MMDxShow>)
add_executable(model_frame_seek_test code/tests/unit/model/model_frame_seek_test.cpp)
target_include_directories(model_frame_seek_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include code/src/model)
target_link_libraries(model_frame_seek_test PRIVATE
    mikudancestudio_formats BULLET275::BULLET275)
add_test(NAME model_frame_seek COMMAND model_frame_seek_test)
add_executable(model_playback_physics_test code/tests/unit/model/model_playback_physics_test.cpp)
target_link_libraries(model_playback_physics_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME model_playback_physics COMMAND model_playback_physics_test)
add_executable(global_key_registration_test code/tests/unit/editor/global_key_registration_test.cpp
    code/src/model/global_key_registration.cpp)
target_include_directories(global_key_registration_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_link_libraries(global_key_registration_test PRIVATE user32)
add_test(NAME global_key_registration COMMAND global_key_registration_test)
add_executable(pmm_display_group_save_test code/tests/unit/io/pmm_display_group_save_test.cpp)
target_include_directories(pmm_display_group_save_test PRIVATE code/src/io)
target_link_libraries(pmm_display_group_save_test PRIVATE
    mikudancestudio_core MMEffect dsound)
add_test(NAME pmm_display_group_save COMMAND pmm_display_group_save_test)
add_executable(pmm_playback_options_test code/tests/unit/io/pmm_playback_options_test.cpp
    code/src/io/pmm_playback_options.cpp)
target_include_directories(pmm_playback_options_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include code/src/io)
target_link_libraries(pmm_playback_options_test PRIVATE user32)
add_test(NAME pmm_playback_options COMMAND pmm_playback_options_test)
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    add_executable(mmd_math_test code/tests/unit/math/mmd_math_test.cpp
        code/tests/support/mmd_math_x87_reference.cpp)
    target_link_libraries(mmd_math_test PRIVATE mikudancestudio_math)
    add_test(NAME mmd_math COMMAND mmd_math_test)
endif()
add_executable(wave_data_chunk_test code/tests/unit/io/wave_data_chunk_test.cpp
    code/src/media/wave_data_chunk.cpp)
target_include_directories(wave_data_chunk_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
add_test(NAME wave_data_chunk COMMAND wave_data_chunk_test)
add_executable(pmx_buffer_failure_test code/tests/unit/io/pmx_buffer_failure_test.cpp)
target_link_libraries(pmx_buffer_failure_test PRIVATE
    mikudancestudio_core MMEffect dsound)
add_test(NAME pmx_buffer_failure COMMAND pmx_buffer_failure_test)
add_executable(model_reader_adapter_test code/tests/unit/model/model_reader_adapter_test.cpp)
target_include_directories(model_reader_adapter_test PRIVATE code/src/model)
target_link_libraries(model_reader_adapter_test PRIVATE
    mikudancestudio_core MMEffect dsound)
add_test(NAME model_reader_pmd_adapter COMMAND model_reader_adapter_test pmd)
add_test(NAME model_reader_pmx_adapter COMMAND model_reader_adapter_test pmx)
add_test(NAME model_reader_pmx_physics_adapter
    COMMAND model_reader_adapter_test pmx_physics)
add_executable(model_reader_external_test code/tests/unit/model/model_reader_external_test.cpp)
target_include_directories(model_reader_external_test PRIVATE code/src/model)
target_link_libraries(model_reader_external_test PRIVATE mikudancestudio_formats)
add_test(NAME model_reader_external COMMAND model_reader_external_test)
set_tests_properties(model_reader_external PROPERTIES SKIP_RETURN_CODE 77)
add_executable(model_reader_runtime_external_test
    code/tests/unit/model/model_reader_runtime_external_test.cpp)
target_include_directories(model_reader_runtime_external_test PRIVATE code/src/model)
target_link_libraries(model_reader_runtime_external_test PRIVATE
    mikudancestudio_core MMEffect dsound)
add_test(NAME model_reader_runtime_external COMMAND model_reader_runtime_external_test)
set_tests_properties(model_reader_runtime_external PROPERTIES SKIP_RETURN_CODE 77)
add_executable(runtime_cpu_model_test code/tests/unit/scene/runtime_cpu_model_test.cpp)
target_link_libraries(runtime_cpu_model_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME runtime_cpu_model COMMAND runtime_cpu_model_test)
if(MIKUDANCESTUDIO_RHI_PREVIEW AND (MIKUDANCESTUDIO_RHI_D3D11 OR MIKUDANCESTUDIO_RHI_D3D12 OR MIKUDANCESTUDIO_RHI_VULKAN))
    add_executable(editor_viewport_test code/tests/unit/editor/editor_viewport_test.cpp)
    target_link_libraries(editor_viewport_test PRIVATE mikudancestudio_core MMEffect dsound dbghelp)
    target_link_options(editor_viewport_test PRIVATE /DEBUG)
    target_link_options(editor_viewport_test PRIVATE "/MANIFEST:NO" "${CMAKE_CURRENT_SOURCE_DIR}/${MIKUDANCESTUDIO_GEN_RES}")
    add_executable(editor_scene_import_test code/tests/unit/editor/editor_scene_import_test.cpp)
    target_link_libraries(editor_scene_import_test PRIVATE mikudancestudio_core MMEffect dsound)
    target_link_options(editor_scene_import_test PRIVATE "/MANIFEST:NO" "${CMAKE_CURRENT_SOURCE_DIR}/${MIKUDANCESTUDIO_GEN_RES}")
    add_executable(editor_frame_test code/tests/unit/editor/editor_frame_test.cpp)
    target_include_directories(editor_frame_test PRIVATE code/src/app)
    target_include_directories(editor_frame_test PRIVATE code/third_party/mmeffect/src/mmeffect)
    target_compile_definitions(editor_frame_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(editor_frame_test PRIVATE mikudancestudio_core MMEffect dsound dbghelp)
    target_link_options(editor_frame_test PRIVATE "/MANIFEST:NO" "${CMAKE_CURRENT_SOURCE_DIR}/${MIKUDANCESTUDIO_GEN_RES}")
    add_executable(mme_portable_shader_test code/tests/unit/mme/mme_portable_shader_test.cpp)
    target_include_directories(mme_portable_shader_test PRIVATE code/third_party/mmeffect/src/mmeffect)
    target_compile_definitions(mme_portable_shader_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(mme_portable_shader_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_executable(mme_mrt_hdr_test code/tests/unit/mme/mme_mrt_hdr_test.cpp)
    target_compile_definitions(mme_mrt_hdr_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(mme_mrt_hdr_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_executable(mme_legacy_mrt_test code/tests/unit/mme/mme_legacy_mrt_test.cpp)
    target_include_directories(mme_legacy_mrt_test PRIVATE code/third_party/mmeffect/src/mmeffect)
    target_compile_definitions(mme_legacy_mrt_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(mme_legacy_mrt_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_executable(mme_material_script_test code/tests/unit/mme/mme_material_script_test.cpp)
    target_include_directories(mme_material_script_test PRIVATE code/third_party/mmeffect/src/mmeffect)
    target_compile_definitions(mme_material_script_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(mme_material_script_test PRIVATE mikudancestudio_core MMEffect dsound)
    if(Python3_Interpreter_FOUND)
        add_test(NAME mme_material_script_contract COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_mme_material_script.py
            --test $<TARGET_FILE:mme_material_script_test> --backend null)
        set_tests_properties(mme_material_script_contract PROPERTIES TIMEOUT 90 LABELS "MME;rhi;legacy;MRT;material;contract")
    endif()
    foreach(api IN ITEMS dx11 dx12 vulkan)
        if((api STREQUAL "dx11" AND MIKUDANCESTUDIO_RHI_D3D11) OR
           (api STREQUAL "dx12" AND MIKUDANCESTUDIO_RHI_D3D12) OR
           (api STREQUAL "vulkan" AND MIKUDANCESTUDIO_RHI_VULKAN))
            add_test(NAME editor_viewport_${api} COMMAND editor_viewport_test ${api})
            add_test(NAME mme_portable_shader_${api} COMMAND mme_portable_shader_test ${api})
            add_test(NAME mme_portable_controls_${api} COMMAND mme_portable_shader_test ${api} controls)
            set_tests_properties(mme_portable_controls_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;parameters" RUN_SERIAL TRUE)
            add_test(NAME mme_scene_script_${api} COMMAND mme_portable_shader_test ${api} scene)
            add_test(NAME mme_legacy_scene_${api} COMMAND mme_portable_shader_test ${api} legacy-scene)
            set_tests_properties(mme_legacy_scene_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;legacy;scene" RUN_SERIAL TRUE)
            set_tests_properties(mme_scene_script_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;SAS" RUN_SERIAL TRUE)
            add_test(NAME mme_legacy_shader_${api} COMMAND mme_portable_shader_test ${api} legacy)
            add_test(NAME mme_standard_shader_${api} COMMAND mme_portable_shader_test ${api} standard)
            set_tests_properties(mme_standard_shader_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;legacy;parameters" RUN_SERIAL TRUE)
            foreach(signature IN ITEMS standard standard-struct standard-inout)
                add_test(NAME mme_standard_pipeline_${signature}_${api} COMMAND mme_portable_shader_test ${api} ${signature} --compile-only)
                set_tests_properties(mme_standard_pipeline_${signature}_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;legacy;parameters;compilation" RUN_SERIAL TRUE)
            endforeach()
            foreach(signature IN ITEMS struct inout)
                add_test(NAME mme_standard_${signature}_${api} COMMAND mme_portable_shader_test ${api} standard-${signature})
                set_tests_properties(mme_standard_${signature}_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;legacy;parameters" RUN_SERIAL TRUE)
            endforeach()
            set_tests_properties(mme_legacy_shader_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;legacy" RUN_SERIAL TRUE)
            add_test(NAME mme_legacy_samplers_${api} COMMAND mme_portable_shader_test ${api} legacy-multi)
            set_tests_properties(mme_legacy_samplers_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;legacy" RUN_SERIAL TRUE)
            if(NOT api STREQUAL "dx11")
                add_test(NAME mme_legacy_scene_${api}_debug COMMAND mme_portable_shader_test ${api}-debug legacy-scene)
                set_tests_properties(mme_legacy_scene_${api}_debug PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;legacy;scene;validation" RUN_SERIAL TRUE)
                add_test(NAME mme_standard_shader_${api}_debug COMMAND mme_portable_shader_test ${api}-debug standard)
                set_tests_properties(mme_standard_shader_${api}_debug PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;legacy;parameters;validation" RUN_SERIAL TRUE)
                add_test(NAME mme_legacy_samplers_${api}_debug COMMAND mme_portable_shader_test ${api}-debug legacy-multi)
                set_tests_properties(mme_legacy_samplers_${api}_debug PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;legacy;validation" RUN_SERIAL TRUE)
            endif()
            add_test(NAME mme_mrt_hdr_${api} COMMAND mme_mrt_hdr_test ${api})
            add_test(NAME mme_legacy_mrt_${api} COMMAND mme_legacy_mrt_test ${api})
            if(Python3_Interpreter_FOUND)
                set(material_script_variants ${api})
                if(NOT api STREQUAL "dx11")
                    list(APPEND material_script_variants ${api}-debug)
                endif()
                foreach(variant IN LISTS material_script_variants)
                    add_test(NAME mme_material_pipeline_${variant} COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_mme_material_script.py
                        --test $<TARGET_FILE:mme_material_script_test> --backend ${variant}-compile)
                    set_tests_properties(mme_material_pipeline_${variant} PROPERTIES TIMEOUT 150
                        SKIP_RETURN_CODE 77 LABELS "MME;rhi;legacy;material;compilation;MRT;offscreen" RUN_SERIAL TRUE)
                    if(MIKUDANCESTUDIO_RAY_TEST_EFFECT)
                        add_test(NAME mme_ray_material_pipeline_${variant} COMMAND ${Python3_EXECUTABLE}
                            ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_mme_material_script.py
                            --test $<TARGET_FILE:mme_material_script_test> --backend ${variant}-compile
                            --ray-effect "${MIKUDANCESTUDIO_RAY_TEST_EFFECT}")
                        set_tests_properties(mme_ray_material_pipeline_${variant} PROPERTIES TIMEOUT 150
                            SKIP_RETURN_CODE 77 LABELS "MME;rhi;legacy;material;compilation;MRT;offscreen;ray;external" RUN_SERIAL TRUE)
                    endif()
                endforeach()
                foreach(variant IN LISTS material_script_variants)
                    add_test(NAME mme_material_script_${variant} COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_mme_material_script.py
                        --test $<TARGET_FILE:mme_material_script_test> --backend ${variant})
                    set_tests_properties(mme_material_script_${variant} PROPERTIES TIMEOUT 320
                        SKIP_RETURN_CODE 77 LABELS "MME;rhi;legacy;MRT;material;offscreen" RUN_SERIAL TRUE)
                    if(MIKUDANCESTUDIO_RAY_TEST_EFFECT)
                        add_test(NAME mme_ray_material_${variant} COMMAND ${Python3_EXECUTABLE}
                            ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_mme_material_script.py
                            --test $<TARGET_FILE:mme_material_script_test> --backend ${variant}
                            --ray-effect "${MIKUDANCESTUDIO_RAY_TEST_EFFECT}")
                        set_tests_properties(mme_ray_material_${variant} PROPERTIES TIMEOUT 320
                            SKIP_RETURN_CODE 77 LABELS "MME;rhi;legacy;MRT;material;offscreen;ray;external" RUN_SERIAL TRUE)
                    endif()
                endforeach()
            endif()
            set_tests_properties(mme_legacy_mrt_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;legacy;MRT;HDR;relative" RUN_SERIAL TRUE)
            if(NOT api STREQUAL "dx11")
                add_test(NAME mme_legacy_mrt_${api}_debug COMMAND mme_legacy_mrt_test ${api}-debug)
                set_tests_properties(mme_legacy_mrt_${api}_debug PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;legacy;MRT;HDR;relative;validation" RUN_SERIAL TRUE)
            endif()
            set_tests_properties(mme_mrt_hdr_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi;MRT;HDR" RUN_SERIAL TRUE)
            set_tests_properties(mme_portable_shader_${api} PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77 LABELS "offscreen;MME;rhi" RUN_SERIAL TRUE)
            set_tests_properties(editor_viewport_${api} PROPERTIES TIMEOUT 120 LABELS "hidden-window;editor;rhi" RUN_SERIAL TRUE)
            if(Python3_Interpreter_FOUND)
                add_test(NAME editor_frame_${api} COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_editor_frame.py --test $<TARGET_FILE:editor_frame_test> --backend ${api})
                set_tests_properties(editor_frame_${api} PROPERTIES TIMEOUT 360 LABELS "hidden-window;editor;rhi;frame-owner" RUN_SERIAL TRUE)
                foreach(format IN ITEMS pmd pmx)
                    add_test(NAME editor_mme_standard_${format}_${api} COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_editor_frame.py
                        --test $<TARGET_FILE:editor_frame_test> --backend ${api} --external ${format})
                    set_tests_properties(editor_mme_standard_${format}_${api} PROPERTIES TIMEOUT 300
                        SKIP_RETURN_CODE 77 LABELS "hidden-window;editor;rhi;frame-owner;MME;parameters;external" RUN_SERIAL TRUE)
                endforeach()
                add_test(NAME editor_missing_effect_${api} COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_editor_frame.py
                    --test $<TARGET_FILE:editor_frame_test> --backend ${api} --external pmx --missing-effect)
                set_tests_properties(editor_missing_effect_${api} PROPERTIES TIMEOUT 300
                    SKIP_RETURN_CODE 77 LABELS "hidden-window;editor;frame-owner;MME;external" RUN_SERIAL TRUE)
                if(MIKUDANCESTUDIO_RAY_TEST_EFFECT)
                    add_test(NAME editor_ray_fallback_${api} COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_editor_frame.py
                        --test $<TARGET_FILE:editor_frame_test> --backend ${api}
                        --ray-effect "${MIKUDANCESTUDIO_RAY_TEST_EFFECT}")
                    set_tests_properties(editor_ray_fallback_${api} PROPERTIES TIMEOUT 360
                        LABELS "hidden-window;editor;rhi;frame-owner;MME;ray;external" RUN_SERIAL TRUE)
                endif()
                add_test(NAME editor_scene_${api} COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_editor_scene.py --test $<TARGET_FILE:editor_scene_import_test> --backend ${api})
                set_tests_properties(editor_scene_${api} PROPERTIES TIMEOUT 180 LABELS "hidden-window;editor;rhi" RUN_SERIAL TRUE)
                foreach(format IN ITEMS pmd pmx)
                    add_test(NAME editor_scene_${format}_${api} COMMAND ${Python3_EXECUTABLE}
                        ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_editor_scene.py --test $<TARGET_FILE:editor_scene_import_test> --backend ${api} --external ${format})
                    set_tests_properties(editor_scene_${format}_${api} PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77 LABELS "hidden-window;editor;rhi;external" RUN_SERIAL TRUE)
                endforeach()
            endif()
        endif()
    endforeach()
endif()
add_executable(runtime_cpu_scene_test code/tests/unit/scene/runtime_cpu_scene_test.cpp)
target_link_libraries(runtime_cpu_scene_test PRIVATE mikudancestudio_core MMEffect dsound)
add_executable(runtime_cpu_bindings_test code/tests/unit/scene/runtime_cpu_bindings_test.cpp)
target_link_libraries(runtime_cpu_bindings_test PRIVATE mikudancestudio_core MMEffect dsound)
if(MIKUDANCESTUDIO_RHI_D3D11 AND MIKUDANCESTUDIO_RHI_D3D12)
    add_executable(runtime_screen_texture_test code/tests/unit/scene/runtime_screen_texture_test.cpp)
    target_link_libraries(runtime_screen_texture_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_executable(runtime_self_shadow_test code/tests/unit/scene/runtime_self_shadow_test.cpp)
    target_link_libraries(runtime_self_shadow_test PRIVATE mikudancestudio_core MMEffect dsound dbghelp)
    if(MSVC)
        target_link_options(runtime_self_shadow_test PRIVATE /DEBUG)
    endif()
    if(Python3_Interpreter_FOUND)
        set(MDS_SAMPLING_BACKENDS dx11 dx12)
        if(MIKUDANCESTUDIO_RHI_VULKAN)
            list(APPEND MDS_SAMPLING_BACKENDS vulkan)
        endif()
        foreach(api IN LISTS MDS_SAMPLING_BACKENDS)
            add_test(NAME screen_texture_${api} COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_screen_texture.py --test $<TARGET_FILE:runtime_screen_texture_test>
                --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets --backend ${api})
            set_tests_properties(screen_texture_${api} PROPERTIES TIMEOUT 180 LABELS "offscreen;screen-texture")
            add_test(NAME screen_texture_hidden_preview_${api} COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_screen_texture.py --test $<TARGET_FILE:mds_rhi_preview>
                --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets --backend ${api} --preview)
            set_tests_properties(screen_texture_hidden_preview_${api} PROPERTIES TIMEOUT 90 LABELS "hidden;screen-texture;presentation")
            add_test(NAME self_shadow_portable_producer_${api} COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_self_shadow.py --test $<TARGET_FILE:runtime_self_shadow_test>
                --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets --variant ${api}-hardware --sampling portable --tolerant)
            set_tests_properties(self_shadow_portable_producer_${api} PROPERTIES TIMEOUT 260 LABELS "offscreen;portable-sampling;bounded")
            foreach(format pmd pmx)
                add_test(NAME screen_texture_${format}_${api} COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_screen_texture.py --test $<TARGET_FILE:runtime_screen_texture_test>
                    --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets --backend ${api} --external ${format})
                set_tests_properties(screen_texture_${format}_${api} PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77 LABELS "offscreen;screen-texture;external")
                add_test(NAME self_shadow_portable_${format}_${api} COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_self_shadow.py --test $<TARGET_FILE:runtime_self_shadow_test>
                    --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets --external ${format} --variant ${api}-hardware --sampling portable --tolerant)
                set_tests_properties(self_shadow_portable_${format}_${api} PROPERTIES TIMEOUT 130 SKIP_RETURN_CODE 77 LABELS "offscreen;external;portable-sampling;bounded")
            endforeach()
        endforeach()
        foreach(api IN ITEMS dx12-debug vulkan-debug)
            if(api STREQUAL "vulkan-debug" AND NOT MIKUDANCESTUDIO_RHI_VULKAN)
                continue()
            endif()
            add_test(NAME screen_texture_${api} COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_screen_texture.py --test $<TARGET_FILE:runtime_screen_texture_test>
                --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets --backend ${api})
            set_tests_properties(screen_texture_${api} PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77 LABELS "offscreen;screen-texture;validation")
        endforeach()
        if(MIKUDANCESTUDIO_RHI_VULKAN)
            add_test(NAME self_shadow_producer_vulkan_hardware COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_self_shadow.py --test $<TARGET_FILE:runtime_self_shadow_test>
                --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets --variant vulkan-hardware --tolerant)
            set_tests_properties(self_shadow_producer_vulkan_hardware PROPERTIES TIMEOUT 260 LABELS "offscreen;vulkan;bounded")
            add_test(NAME self_shadow_producer_vulkan_validation COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_self_shadow.py --test $<TARGET_FILE:runtime_self_shadow_test>
                --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets --variant vulkan-hardware-debug --tolerant)
            set_tests_properties(self_shadow_producer_vulkan_validation PROPERTIES TIMEOUT 260 SKIP_RETURN_CODE 77 LABELS "offscreen;vulkan;bounded")
            foreach(format pmd pmx)
                add_test(NAME self_shadow_dx9_tolerant_${format}_vulkan COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_self_shadow.py --test $<TARGET_FILE:runtime_self_shadow_test>
                    --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets --external ${format} --variant vulkan-hardware --tolerant)
                set_tests_properties(self_shadow_dx9_tolerant_${format}_vulkan PROPERTIES TIMEOUT 130 SKIP_RETURN_CODE 77 LABELS "offscreen;vulkan;external;bounded")
            endforeach()
        endif()
        foreach(api dx11 dx12)
            foreach(driver hardware warp)
                add_test(NAME self_shadow_producer_${api}_${driver} COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_self_shadow.py --test $<TARGET_FILE:runtime_self_shadow_test>
                    --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets --variant ${api}-${driver})
                set_tests_properties(self_shadow_producer_${api}_${driver} PROPERTIES TIMEOUT 260 LABELS "offscreen")
            endforeach()
        endforeach()
        foreach(format pmd pmx)
            foreach(api dx11 dx12)
                add_test(NAME self_shadow_dx9_tolerant_${format}_${api} COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_self_shadow.py --test $<TARGET_FILE:runtime_self_shadow_test>
                    --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets --external ${format} --variant ${api}-hardware --tolerant)
                set_tests_properties(self_shadow_dx9_tolerant_${format}_${api} PROPERTIES TIMEOUT 130 SKIP_RETURN_CODE 77 LABELS "offscreen;external;bounded")
            endforeach()
            if(MIKUDANCESTUDIO_SELF_SHADOW_STRICT_DIAGNOSTICS)
                add_test(NAME self_shadow_dx9_strict_${format} COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_self_shadow.py --test $<TARGET_FILE:runtime_self_shadow_test>
                    --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets --external ${format} --strict)
                set_tests_properties(self_shadow_dx9_strict_${format} PROPERTIES TIMEOUT 130 SKIP_RETURN_CODE 77 LABELS "offscreen;external;strict")
            endif()
        endforeach()
    endif()
endif()
if(Python3_Interpreter_FOUND)
    add_test(NAME runtime_cpu_scene COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_runtime_cpu_scene.py --test $<TARGET_FILE:runtime_cpu_scene_test>)
    add_test(NAME runtime_cpu_bindings COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_runtime_cpu_scene.py --passes $<TARGET_FILE:runtime_cpu_bindings_test>
        --assets ${CMAKE_CURRENT_SOURCE_DIR}/res/assets)
    add_test(NAME runtime_cpu_x_native COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_runtime_cpu_scene.py --passes $<TARGET_FILE:runtime_cpu_bindings_test> --native-x)
    set_tests_properties(runtime_cpu_x_native PROPERTIES LABELS "gpu;dx9")
endif()
add_executable(cpu_pose_schedule_test code/tests/unit/simulation/cpu_pose_schedule_test.cpp)
target_link_libraries(cpu_pose_schedule_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME cpu_pose_schedule COMMAND cpu_pose_schedule_test)
add_executable(cpu_scene_simulation_native_test code/tests/unit/simulation/cpu_scene_simulation_native_test.cpp)
target_link_libraries(cpu_scene_simulation_native_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME cpu_scene_simulation_native COMMAND cpu_scene_simulation_native_test)
add_executable(pmm_format_adapter_test code/tests/unit/io/pmm_format_adapter_test.cpp)
target_include_directories(pmm_format_adapter_test PRIVATE code/src/io)
target_link_libraries(pmm_format_adapter_test PRIVATE mikudancestudio_formats)
add_test(NAME pmm_format_adapter COMMAND pmm_format_adapter_test)
add_executable(pmm_document_adapter_test code/tests/unit/io/pmm_document_adapter_test.cpp)
target_include_directories(pmm_document_adapter_test PRIVATE code/src/io)
target_link_libraries(pmm_document_adapter_test PRIVATE mikudancestudio_formats)
add_test(NAME pmm_document_adapter COMMAND pmm_document_adapter_test)
add_executable(pmm_save_adapter_test code/tests/unit/io/pmm_save_adapter_test.cpp)
target_include_directories(pmm_save_adapter_test PRIVATE code/src/io)
target_link_libraries(pmm_save_adapter_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME pmm_save_adapter COMMAND pmm_save_adapter_test)
set_tests_properties(pmm_save_adapter PROPERTIES TIMEOUT 30)
add_executable(pmm_scene_seek_adapter_test
    code/tests/unit/io/pmm_scene_seek_adapter_test.cpp)
target_link_libraries(pmm_scene_seek_adapter_test PRIVATE
    mikudancestudio_core MMEffect dsound)
add_test(NAME pmm_scene_seek_adapter COMMAND pmm_scene_seek_adapter_test)
add_executable(pmm_scene_timeline_bridge_test
    code/tests/unit/io/pmm_scene_timeline_bridge_test.cpp)
target_link_libraries(pmm_scene_timeline_bridge_test PRIVATE
    mikudancestudio_core MMEffect dsound)
add_test(NAME pmm_scene_timeline_bridge
         COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_runtime_cpu_scene.py
         --bridge $<TARGET_FILE:pmm_scene_timeline_bridge_test>)
set_tests_properties(pmm_scene_timeline_bridge PROPERTIES
    SKIP_RETURN_CODE 77)
add_executable(pmm_v1_layout_adapter_test code/tests/unit/io/pmm_v1_layout_adapter_test.cpp)
target_include_directories(pmm_v1_layout_adapter_test PRIVATE code/src/io)
target_link_libraries(pmm_v1_layout_adapter_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME pmm_v1_layout_adapter COMMAND pmm_v1_layout_adapter_test)
set_tests_properties(pmm_v1_layout_adapter PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
add_executable(pmm_v1_relocation_gui_test code/tests/unit/io/pmm_v1_relocation_gui_test.cpp)
target_link_libraries(pmm_v1_relocation_gui_test PRIVATE
    mikudancestudio_formats uiautomationcore ole32 user32)
if(MIKUDANCESTUDIO_DIAG)
    target_compile_definitions(pmm_v1_relocation_gui_test PRIVATE
        MDS_EXPECT_RUNTIME_PARITY=1)
endif()
add_test(NAME pmm_v1_relocation_gui COMMAND pmm_v1_relocation_gui_test
    $<TARGET_FILE:MikuDanceStudio>)
set_tests_properties(pmm_v1_relocation_gui PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 180 RESOURCE_LOCK mds_gui_desktop)
if(MIKUDANCESTUDIO_DIAG AND TARGET rhi_d3d9_parity_test)
    add_test(NAME rhi_application_swapchain_gui COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/code/tools/capture/run_application_swapchain.py
        --gui $<TARGET_FILE:pmm_v1_relocation_gui_test>
        --application $<TARGET_FILE:MikuDanceStudio>
        --evidence ${CMAKE_CURRENT_BINARY_DIR}/application-swapchain-evidence)
    set_tests_properties(rhi_application_swapchain_gui PROPERTIES SKIP_RETURN_CODE 77
        TIMEOUT 300 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    add_test(NAME rhi_application_swapchain_single_gui COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/code/tools/capture/run_application_swapchain.py
        --gui $<TARGET_FILE:pmm_v1_relocation_gui_test>
        --application $<TARGET_FILE:MikuDanceStudio>
        --evidence ${CMAKE_CURRENT_BINARY_DIR}/application-swapchain-single-evidence --single-sample)
    set_tests_properties(rhi_application_swapchain_single_gui PROPERTIES SKIP_RETURN_CODE 77
        TIMEOUT 300 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)

    if(TARGET rhi_d3d11_real_batch_test)
        add_test(NAME rhi_real_d3d11_batch_gui COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/code/tools/capture/run_real_d3d11_batch.py
            --gui $<TARGET_FILE:pmm_v1_relocation_gui_test>
            --application $<TARGET_FILE:MikuDanceStudio>
            --dx9-test $<TARGET_FILE:rhi_d3d9_parity_test>
            --replay $<TARGET_FILE:rhi_d3d11_real_batch_test>
            --evidence ${CMAKE_CURRENT_BINARY_DIR}/real-dx11-evidence)
        set_tests_properties(rhi_real_d3d11_batch_gui PROPERTIES SKIP_RETURN_CODE 77
            TIMEOUT 600 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        add_test(NAME rhi_real_d3d9_history_replay_gui COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/code/tools/capture/run_real_d3d9_history_replay.py
            --gui $<TARGET_FILE:pmm_v1_relocation_gui_test>
            --application $<TARGET_FILE:MikuDanceStudio>
            --dx9-test $<TARGET_FILE:rhi_d3d9_parity_test>
            --probe $<TARGET_FILE:rhi_d3d9_msaa_history_test>
            --evidence ${CMAKE_CURRENT_BINARY_DIR}/real-dx9-replay-evidence)
        set_tests_properties(rhi_real_d3d9_history_replay_gui PROPERTIES SKIP_RETURN_CODE 77
            TIMEOUT 600 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
        add_test(NAME rhi_real_d3d11_history_gui COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/code/tools/capture/run_real_d3d11_history.py
            --gui $<TARGET_FILE:pmm_v1_relocation_gui_test>
            --application $<TARGET_FILE:MikuDanceStudio>
            --dx9-test $<TARGET_FILE:rhi_d3d9_parity_test>
            --replay $<TARGET_FILE:rhi_d3d11_real_batch_test>
            --evidence ${CMAKE_CURRENT_BINARY_DIR}/real-dx11-history-evidence)
        set_tests_properties(rhi_real_d3d11_history_gui PROPERTIES SKIP_RETURN_CODE 77
            TIMEOUT 600 RUN_SERIAL TRUE RESOURCE_LOCK mds_gui_desktop)
    endif()
    add_test(NAME rhi_real_shader_inputs_gui COMMAND pmm_v1_relocation_gui_test
        $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:rhi_d3d9_parity_test>)
    set_tests_properties(rhi_real_shader_inputs_gui PROPERTIES SKIP_RETURN_CODE 77
        TIMEOUT 180 RUN_SERIAL TRUE ENVIRONMENT "MDS_RHI_GUI_MODE=model_textures_native;MDS_RHI_SHADER_INPUTS=1")
    foreach(mode IN ITEMS model model_optin model_toon model_toon_optin
        model_textures model_textures_preparation model_textures_native model_textures_combined model_textures_combined_add
        model_textures_sphere model_textures_sphere_add)
        add_test(NAME rhi_real_${mode}_gui COMMAND pmm_v1_relocation_gui_test
            $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:rhi_d3d9_parity_test>)
        set_tests_properties(rhi_real_${mode}_gui PROPERTIES SKIP_RETURN_CODE 77
            TIMEOUT 180 RUN_SERIAL TRUE ENVIRONMENT "MDS_RHI_GUI_MODE=${mode}")
    endforeach()
    add_test(NAME rhi_real_selection_gui COMMAND pmm_v1_relocation_gui_test
        $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:rhi_d3d9_parity_test>)
    set_tests_properties(rhi_real_selection_gui PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 180 RESOURCE_LOCK mds_gui_desktop)
    add_test(NAME rhi_real_selection_optin_gui
        COMMAND pmm_v1_relocation_gui_test
        $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:rhi_d3d9_parity_test>)
    set_tests_properties(rhi_real_selection_optin_gui PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 180 RESOURCE_LOCK mds_gui_desktop
        ENVIRONMENT "MDS_RHI_GUI_MODE=optin")
    add_test(NAME rhi_real_sprite_gui
        COMMAND pmm_v1_relocation_gui_test
        $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:rhi_d3d9_parity_test>)
    set_tests_properties(rhi_real_sprite_gui PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 180 RESOURCE_LOCK mds_gui_desktop
        ENVIRONMENT "MDS_RHI_GUI_MODE=sprite")
    add_test(NAME rhi_real_sprite_optin_gui
        COMMAND pmm_v1_relocation_gui_test
        $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:rhi_d3d9_parity_test>)
    set_tests_properties(rhi_real_sprite_optin_gui PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 180 RESOURCE_LOCK mds_gui_desktop
        ENVIRONMENT "MDS_RHI_GUI_MODE=sprite_optin")
    add_test(NAME rhi_real_text_gui COMMAND pmm_v1_relocation_gui_test
        $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:rhi_d3d9_parity_test>)
    set_tests_properties(rhi_real_text_gui PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 180 RESOURCE_LOCK mds_gui_desktop
        ENVIRONMENT "MDS_RHI_GUI_MODE=text")
    add_test(NAME rhi_real_text_optin_gui
        COMMAND pmm_v1_relocation_gui_test
        $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:rhi_d3d9_parity_test>)
    set_tests_properties(rhi_real_text_optin_gui PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 180 RESOURCE_LOCK mds_gui_desktop
        ENVIRONMENT "MDS_RHI_GUI_MODE=text_optin")
    add_test(NAME rhi_real_text_portable_candidate_gui
        COMMAND pmm_v1_relocation_gui_test
        $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:rhi_d3d9_parity_test>)
    set_tests_properties(rhi_real_text_portable_candidate_gui PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 180 RESOURCE_LOCK mds_gui_desktop
        ENVIRONMENT "MDS_RHI_GUI_MODE=text_optin;MDS_RHI_PORTABLE_FONT=1;MDS_RHI_PORTABLE_FONT_DIR=${CMAKE_CURRENT_SOURCE_DIR}/res/assets")
endif()
if(MIKUDANCESTUDIO_DIAG)
    add_executable(d3d9_init_probe_test code/tests/unit/rhi/d3d9_init_probe_test.cpp)
    target_link_libraries(d3d9_init_probe_test PRIVATE d3d9 user32)
    add_executable(pmm_v2_selector_gui_test code/tests/unit/io/pmm_v2_selector_gui_test.cpp)
    target_link_libraries(pmm_v2_selector_gui_test PRIVATE
        mikudancestudio_formats uiautomationcore ole32 user32)
    add_test(NAME pmm_v2_selector_gui COMMAND pmm_v2_selector_gui_test
        $<TARGET_FILE:MikuDanceStudio>)
    set_tests_properties(pmm_v2_selector_gui PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 180)
    if(TARGET rhi_d3d9_parity_test)
        add_test(NAME rhi_real_materials_v2_gui COMMAND pmm_v2_selector_gui_test
            $<TARGET_FILE:MikuDanceStudio>)
        set_tests_properties(rhi_real_materials_v2_gui PROPERTIES SKIP_RETURN_CODE 77
            TIMEOUT 180 RUN_SERIAL TRUE ENVIRONMENT "MDS_RHI_MATERIAL_SNAPSHOT=1")
    endif()
    add_test(NAME pmm_v2_multi_gui COMMAND pmm_v2_selector_gui_test
        $<TARGET_FILE:MikuDanceStudio>)
    set_tests_properties(pmm_v2_multi_gui PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 180
        ENVIRONMENT "MDS_PMM_V2_MULTI_GUI=1")
endif()
set_tests_properties(model_reader_pmd_adapter model_reader_pmx_adapter
    model_reader_pmx_physics_adapter
    PROPERTIES SKIP_RETURN_CODE 77)
set_tests_properties(pmx_buffer_failure PROPERTIES SKIP_RETURN_CODE 77)
add_executable(charset_conv_test code/tests/unit/io/charset_conv_test.cpp code/src/main/charset_conv.cpp)
target_include_directories(charset_conv_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
add_test(NAME charset_conv COMMAND charset_conv_test)
add_executable(input_sequence_test code/tests/unit/editor/input_sequence_test.cpp)
target_link_libraries(input_sequence_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME input_sequence COMMAND input_sequence_test)
add_executable(model_ui_edit_test code/tests/unit/model/model_ui_edit_test.cpp)
target_link_libraries(model_ui_edit_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME model_ui_edit COMMAND model_ui_edit_test)
add_executable(model_ui_navigation_test code/tests/unit/model/model_ui_navigation_test.cpp)
target_link_libraries(model_ui_navigation_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME model_ui_navigation COMMAND model_ui_navigation_test)
add_executable(bone_pick_test code/tests/unit/model/bone_pick_test.cpp)
target_link_libraries(bone_pick_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME bone_pick COMMAND bone_pick_test)
add_executable(model_viewport_test code/tests/unit/model/model_viewport_test.cpp)
target_link_libraries(model_viewport_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME model_viewport COMMAND model_viewport_test)
add_executable(model_effect_query_test code/tests/unit/model/model_effect_query_test.cpp)
target_link_libraries(model_effect_query_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME model_effect_query COMMAND model_effect_query_test)
add_executable(native_host_query_test code/tests/unit/app/native_host_query_test.cpp)
target_include_directories(native_host_query_test PRIVATE code/third_party/mmeffect/include)
target_link_libraries(native_host_query_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
target_compile_definitions(native_host_query_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_link_options(native_host_query_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
endif()
add_executable(mmh_host_parity_test code/tests/unit/mme/mmh_host_parity_test.cpp code/tests/support/mmh_oracle_host.cpp)
target_include_directories(mmh_host_parity_test PRIVATE code/third_party/mmeffect/include code/third_party/mmeffect/src code/third_party/mmeffect/src/mmhack code/third_party/mmeffect/src/mmeffect)
target_link_libraries(mmh_host_parity_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
target_compile_definitions(mmh_host_parity_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_link_options(mmh_host_parity_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
endif()
add_test(NAME mmh_host_parity COMMAND mmh_host_parity_test)
add_test(NAME mmh_host_pmx_parity COMMAND mmh_host_parity_test --pmx 1)
set_tests_properties(mmh_host_parity mmh_host_pmx_parity PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_executable(native_host_render_test code/tests/unit/app/native_host_render_test.cpp code/tests/support/mme_native_oracle.cpp)
target_include_directories(native_host_render_test PRIVATE code/third_party/mmeffect/include code/third_party/mmeffect/src code/third_party/mmeffect/src/mmhack code/third_party/mmeffect/src/mmeffect)
target_link_libraries(native_host_render_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
target_compile_definitions(native_host_render_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_link_options(native_host_render_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
endif()
add_executable(native_scene_render_test code/tests/unit/app/native_scene_render_test.cpp code/tests/support/mme_native_oracle.cpp)
target_include_directories(native_scene_render_test PRIVATE code/third_party/mmeffect/include code/third_party/mmeffect/src code/third_party/mmeffect/src/mmhack code/third_party/mmeffect/src/mmeffect)
target_link_libraries(native_scene_render_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
target_compile_definitions(native_scene_render_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    target_link_options(native_scene_render_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
endif()
set(MDS_ORIGINAL_MMD_EXE "" CACHE FILEPATH "Optional original MMD executable for native rendering comparisons")
if(MDS_ORIGINAL_MMD_EXE)
    set(background_picture_launcher)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        list(APPEND background_picture_launcher ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/code/scripts/run_native_render.py)
    endif()
    add_test(NAME background_picture_native COMMAND ${background_picture_launcher} $<TARGET_FILE:background_picture_test> --original ${MDS_ORIGINAL_MMD_EXE})
    set_tests_properties(background_picture_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
endif()
set(MDS_ORIGINAL_MME_DIR "" CACHE PATH "Optional directory containing original MMHack.dll and MMEffect.dll")
set(MDS_NATIVE_PMX_FILE "" CACHE FILEPATH "Optional local PMX for the full native rendering chain")
set(MDS_NATIVE_RAY_DIR "" CACHE PATH "Optional local ray-mmd repository for native effect comparisons")
if(MDS_ORIGINAL_MMD_EXE AND MDS_ORIGINAL_MME_DIR)
    set(native_scene_launcher)
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        list(APPEND native_scene_launcher ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/code/scripts/run_native_render.py)
    endif()
    add_test(NAME native_scene_render
        COMMAND ${native_scene_launcher} $<TARGET_FILE:native_scene_render_test>
            --original ${MDS_ORIGINAL_MMD_EXE}
            --mmhack ${MDS_ORIGINAL_MME_DIR}/MMHack.dll
            --mme ${MDS_ORIGINAL_MME_DIR}/MMEffect.dll
            --output ${CMAKE_CURRENT_BINARY_DIR}/native-scene)
    set_tests_properties(native_scene_render PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    set_tests_properties(native_scene_render PROPERTIES FIXTURES_SETUP native_scene_emm)
    function(add_native_scene_case name)
        add_test(NAME native_scene_${name}
            COMMAND ${native_scene_launcher} $<TARGET_FILE:native_scene_render_test>
                --original ${MDS_ORIGINAL_MMD_EXE}
                --mmhack ${MDS_ORIGINAL_MME_DIR}/MMHack.dll
                --mme ${MDS_ORIGINAL_MME_DIR}/MMEffect.dll
                --output ${CMAKE_CURRENT_BINARY_DIR}/native-scene-${name} ${ARGN})
        set_tests_properties(native_scene_${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1800 RUN_SERIAL TRUE)
    endfunction()
    add_native_scene_case(features --features 1)
    add_test(NAME native_scene_numeric
        COMMAND ${native_scene_launcher} $<TARGET_FILE:scene_render_gpu_test>
            --original ${MDS_ORIGINAL_MMD_EXE} --numeric-only 1 --features 1
            --output ${CMAKE_CURRENT_BINARY_DIR}/native-scene-numeric)
    set_tests_properties(native_scene_numeric PROPERTIES TIMEOUT 120)
    add_native_scene_case(cross --cross-load ${CMAKE_CURRENT_BINARY_DIR}/native-scene/port_assigned.emm)
    set_tests_properties(native_scene_cross PROPERTIES FIXTURES_REQUIRED native_scene_emm)
    if(MDS_NATIVE_PMX_FILE)
        add_native_scene_case(pmx --model ${MDS_NATIVE_PMX_FILE})
        if(MDS_NATIVE_RAY_DIR)
            add_native_scene_case(material --model ${MDS_NATIVE_PMX_FILE}
                --model-effect ${MDS_NATIVE_RAY_DIR}/Main/main.fx)
            add_native_scene_case(outline --model ${MDS_NATIVE_PMX_FILE}
                --model-effect "${MDS_NATIVE_RAY_DIR}/Outline/Fixed Color/outline.fx")
            add_native_scene_case(post --model ${MDS_NATIVE_PMX_FILE}
                --model-effect ${MDS_NATIVE_RAY_DIR}/Main/main.fx
                --scene-effect ${MDS_NATIVE_RAY_DIR}/ray.fx)
        endif()
    endif()
endif()
add_executable(model_render_test code/tests/unit/model/model_render_test.cpp)
target_link_libraries(model_render_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME model_render COMMAND model_render_test)
add_executable(model_render_gpu_test code/tests/unit/model/model_render_gpu_test.cpp)
target_link_libraries(model_render_gpu_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME model_render_gpu COMMAND model_render_gpu_test)
set_tests_properties(model_render_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_executable(scene_render_gpu_test code/tests/unit/scene/scene_render_gpu_test.cpp)
target_link_libraries(scene_render_gpu_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
target_compile_definitions(scene_render_gpu_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME scene_render_gpu COMMAND scene_render_gpu_test)
set_tests_properties(scene_render_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_executable(scene_effect_gpu_test code/tests/unit/scene/scene_effect_gpu_test.cpp)
target_include_directories(scene_effect_gpu_test PRIVATE code/third_party/mmeffect/src/mmeffect)
target_link_libraries(scene_effect_gpu_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
target_compile_definitions(scene_effect_gpu_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME scene_effect_gpu COMMAND scene_effect_gpu_test)
set_tests_properties(scene_effect_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    # Explicit local oracle: proprietary original EXE is supplied at runtime.
    # Its native window is never shown; ordinary public CI needs no binary.
    add_executable(editor_scene_original_gpu_test EXCLUDE_FROM_ALL code/tests/unit/editor/editor_scene_original_gpu_test.cpp)
    target_include_directories(editor_scene_original_gpu_test PRIVATE code/third_party/mmeffect/src/mmeffect)
    target_link_libraries(editor_scene_original_gpu_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt
        mikudancestudio_editor_core mikudancestudio_scene_render)
    target_compile_definitions(editor_scene_original_gpu_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
endif()
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    # Leave the non-relocatable original x86 EXE's 0x400000..0x5A3000 free.
    target_link_options(scene_render_gpu_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
    target_link_options(scene_effect_gpu_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
endif()
add_executable(scene_mme_gpu_test code/tests/unit/scene/scene_mme_gpu_test.cpp code/tests/support/mme_oracle_host.cpp code/tests/support/mme_native_oracle.cpp)
target_include_directories(scene_mme_gpu_test PRIVATE code/third_party/mmeffect/src code/third_party/mmeffect/src/mmhack code/third_party/mmeffect/src/mmeffect)
target_link_libraries(scene_mme_gpu_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
target_compile_definitions(scene_mme_gpu_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME scene_mme_gpu COMMAND scene_mme_gpu_test)
set_tests_properties(scene_mme_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
add_executable(model_file_io_test code/tests/unit/model/model_file_io_test.cpp)
target_include_directories(model_file_io_test PRIVATE code/src/io)
target_link_libraries(model_file_io_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME model_file_io COMMAND model_file_io_test)
add_executable(scene_roundtrip_test code/tests/unit/scene/scene_roundtrip_test.cpp)
target_link_libraries(scene_roundtrip_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME scene_roundtrip COMMAND scene_roundtrip_test)
set_tests_properties(scene_roundtrip PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_executable(scene_reset_test code/tests/unit/scene/scene_reset_test.cpp)
target_link_libraries(scene_reset_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME scene_reset COMMAND scene_reset_test)
set_tests_properties(scene_reset PROPERTIES TIMEOUT 90)
add_executable(physics_trajectory_test code/tests/unit/physics/physics_trajectory_test.cpp)
target_link_libraries(physics_trajectory_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
add_executable(physics_tolerance_test code/tests/unit/physics/physics_tolerance_test.cpp)
add_test(NAME physics_tolerance COMMAND physics_tolerance_test)
add_test(NAME physics_trajectory COMMAND physics_trajectory_test --reference-prefix 0)
set_tests_properties(physics_trajectory PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_test(NAME physics_trajectory_d3dx_amd COMMAND physics_trajectory_test --d3dx-dispatch amd --reference-prefix 0)
    set_tests_properties(physics_trajectory_d3dx_amd PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    if(MIKUDANCESTUDIO_STRICT_PHYSICS_PARITY)
        add_test(NAME bullet_kernel_parity COMMAND physics_trajectory_test --kernels 1)
        set_tests_properties(bullet_kernel_parity PROPERTIES TIMEOUT 30 LABELS strict_physics_parity)
        add_test(NAME physics_trajectory_reference_digest COMMAND physics_trajectory_test --reference-prefix 1)
        set_tests_properties(physics_trajectory_reference_digest PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS strict_physics_parity)
    endif()
    if(MDS_ORIGINAL_MMD_EXE)
        foreach(dispatch native amd)
            add_test(NAME physics_reference_${dispatch} COMMAND physics_trajectory_test
                --original ${MDS_ORIGINAL_MMD_EXE} --d3dx-dispatch ${dispatch}
                --report ${CMAKE_CURRENT_BINARY_DIR}/Testing/physics-reference-${dispatch}.json)
            set_tests_properties(physics_reference_${dispatch} PROPERTIES
                SKIP_RETURN_CODE 77 TIMEOUT 180 LABELS physics_reference)
            if(MDS_NATIVE_PMX_FILE)
                add_test(NAME physics_reference_pmx_${dispatch} COMMAND physics_trajectory_test
                    --original ${MDS_ORIGINAL_MMD_EXE} --model ${MDS_NATIVE_PMX_FILE}
                    --d3dx-dispatch ${dispatch}
                    --report ${CMAKE_CURRENT_BINARY_DIR}/Testing/physics-reference-pmx-${dispatch}.json)
                set_tests_properties(physics_reference_pmx_${dispatch} PROPERTIES
                    SKIP_RETURN_CODE 77 TIMEOUT 180 LABELS physics_reference)
            endif()
        endforeach()
    endif()
endif()
add_executable(pmd_save_test code/tests/unit/io/pmd_save_test.cpp)
target_link_libraries(pmd_save_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME pmd_save COMMAND pmd_save_test)
add_executable(kinect_tracking_test code/tests/unit/app/kinect_tracking_test.cpp)
target_link_libraries(kinect_tracking_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME kinect_tracking COMMAND kinect_tracking_test)
add_executable(openni_loader_test code/tests/unit/app/openni_loader_test.cpp)
target_link_libraries(openni_loader_test PRIVATE mikudancestudio_core MMEffect dsound)
set(ONI_PREFIX "")
set(ONI_INIT_SUFFIX "")
set(ONI_VOID_SUFFIX "")
set(ONI_ARG_SUFFIX "")
set(ONI_TWO_SUFFIX "")
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(ONI_PREFIX "_")
    set(ONI_INIT_SUFFIX "@20")
    set(ONI_VOID_SUFFIX "@0")
    set(ONI_ARG_SUFFIX "@4")
    set(ONI_TWO_SUFFIX "@8")
endif()
set(ONI_VERSION_EXPORT "?OpenNIGetVersion@@YGXPAM@Z=${ONI_PREFIX}FixtureVersion${ONI_ARG_SUFFIX}")
# Replace only our placeholders: configure_file would interpret portions of
# MSVC's decorated export names as @VARIABLE@ expressions.
file(READ code/tests/support/openni_fixture.def.in ONI_DEF_TEMPLATE)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/code/tests/support/openni_fixture.def.in")
set(ONI_DEF "${ONI_DEF_TEMPLATE}")
foreach(ONI_VAR ONI_PREFIX ONI_INIT_SUFFIX ONI_VOID_SUFFIX ONI_ARG_SUFFIX ONI_TWO_SUFFIX ONI_VERSION_EXPORT)
    string(REPLACE "@${ONI_VAR}@" "${${ONI_VAR}}" ONI_DEF "${ONI_DEF}")
endforeach()
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/openni_fixture.def "${ONI_DEF}")
add_library(openni_fixture SHARED code/tests/support/openni_fixture.cpp ${CMAKE_CURRENT_BINARY_DIR}/openni_fixture.def)
target_include_directories(openni_fixture PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
string(REPLACE "${ONI_VERSION_EXPORT}" "" ONI_DEF "${ONI_DEF}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/openni_incomplete_fixture.def "${ONI_DEF}")
add_library(openni_incomplete_fixture SHARED code/tests/support/openni_fixture.cpp ${CMAKE_CURRENT_BINARY_DIR}/openni_incomplete_fixture.def)
target_include_directories(openni_incomplete_fixture PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
add_dependencies(openni_loader_test openni_fixture openni_incomplete_fixture)
add_test(NAME openni_loader COMMAND openni_loader_test $<TARGET_FILE:openni_fixture> $<TARGET_FILE:openni_incomplete_fixture>)
set_tests_properties(kinect_tracking openni_loader PROPERTIES TIMEOUT 30)
add_executable(timeline_selection_test code/tests/unit/editor/timeline_selection_test.cpp
    code/src/window/timeline_selection.cpp)
target_include_directories(timeline_selection_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
add_test(NAME timeline_selection COMMAND timeline_selection_test)
add_executable(model_key_reduction_test code/tests/unit/model/model_key_reduction_test.cpp
    code/src/model/model_key_reduction.cpp)
target_include_directories(model_key_reduction_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
add_test(NAME model_key_reduction COMMAND model_key_reduction_test)
add_executable(model_key_selection_test code/tests/unit/model/model_key_selection_test.cpp)
target_link_libraries(model_key_selection_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME model_key_selection COMMAND model_key_selection_test)
add_executable(morph_navigation_test code/tests/unit/model/morph_navigation_test.cpp
    code/src/app/app_utilities.cpp)
target_include_directories(morph_navigation_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_compile_options(morph_navigation_test PRIVATE /Gy)
target_link_options(morph_navigation_test PRIVATE /OPT:REF)
target_link_libraries(morph_navigation_test PRIVATE user32)
add_test(NAME morph_navigation COMMAND morph_navigation_test)
add_executable(accessory_drag_test code/tests/unit/model/accessory_drag_test.cpp)
target_link_libraries(accessory_drag_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME accessory_drag COMMAND accessory_drag_test)
add_executable(camera_position_test code/tests/unit/editor/camera_position_test.cpp)
target_link_libraries(camera_position_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME camera_position COMMAND camera_position_test)
add_executable(camera_world_transform_test code/tests/unit/editor/camera_world_transform_test.cpp)
target_link_libraries(camera_world_transform_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME camera_world_transform COMMAND camera_world_transform_test)
if(MSVC)
    add_executable(pmx_outline_test code/tests/unit/io/pmx_outline_test.cpp)
    target_compile_options(pmx_outline_test PRIVATE /openmp /Gy)
    target_link_options(pmx_outline_test PRIVATE /OPT:REF)
    target_link_libraries(pmx_outline_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME pmx_outline COMMAND pmx_outline_test)
endif()
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_executable(drag_precision_test code/tests/unit/editor/drag_precision_test.cpp)
    target_link_libraries(drag_precision_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME drag_precision COMMAND drag_precision_test)
    if(MSVC)
        add_executable(pmd_skinning_test code/tests/unit/io/pmd_skinning_test.cpp)
        target_include_directories(pmd_skinning_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include code/third_party/mmeffect/include)
        target_compile_options(pmd_skinning_test PRIVATE /openmp /Gy)
        target_link_options(pmd_skinning_test PRIVATE /OPT:REF)
        target_link_libraries(pmd_skinning_test PRIVATE D3DXRuntime mikudancestudio_rhi BULLET275::BULLET275)
        add_test(NAME pmd_skinning COMMAND pmd_skinning_test)
    endif()
endif()
add_executable(model_cpu_geometry_test code/tests/unit/model/model_cpu_geometry_test.cpp code/src/app/app_ctor.cpp)
target_include_directories(model_cpu_geometry_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include code/third_party/mmeffect/include)
target_compile_options(model_cpu_geometry_test PRIVATE /Gy)
if(MIKUDANCESTUDIO_DIAG)
    target_compile_definitions(model_cpu_geometry_test PRIVATE MIKUDANCESTUDIO_DIAG=1)
endif()
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_compile_options(model_cpu_geometry_test PRIVATE /openmp)
endif()
target_link_options(model_cpu_geometry_test PRIVATE /OPT:REF)
target_link_libraries(model_cpu_geometry_test PRIVATE mikudancestudio_rhi mikudancestudio_formats D3DXRuntime BULLET275::BULLET275)
if(TARGET mikudancestudio_math)
    target_link_libraries(model_cpu_geometry_test PRIVATE mikudancestudio_math)
endif()
add_test(NAME model_cpu_geometry COMMAND model_cpu_geometry_test)
add_executable(accessory_selection_test code/tests/unit/model/accessory_selection_test.cpp
    code/src/app/app_utilities.cpp code/src/window/ui_refresh.cpp)
target_include_directories(accessory_selection_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_compile_options(accessory_selection_test PRIVATE /Gy)
target_link_options(accessory_selection_test PRIVATE /OPT:REF)
target_link_libraries(accessory_selection_test PRIVATE user32)
add_test(NAME accessory_selection COMMAND accessory_selection_test)
add_executable(edit_target_layout_test code/tests/unit/editor/edit_target_layout_test.cpp
    code/src/window/ui_init.cpp code/src/model/model_query_helpers.cpp)
target_include_directories(edit_target_layout_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_link_libraries(edit_target_layout_test PRIVATE mikudancestudio_rhi)
target_compile_options(edit_target_layout_test PRIVATE /Gy)
target_link_options(edit_target_layout_test PRIVATE /OPT:REF)
target_link_libraries(edit_target_layout_test PRIVATE user32 dsound D3DXRuntime)
add_test(NAME edit_target_layout COMMAND edit_target_layout_test)
add_executable(physics_floor_test code/tests/unit/physics/physics_floor_test.cpp)
target_link_libraries(physics_floor_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME physics_floor COMMAND physics_floor_test)
add_executable(frame_state_dump_test code/tests/unit/editor/frame_state_dump_test.cpp)
target_include_directories(frame_state_dump_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_compile_definitions(frame_state_dump_test PRIVATE MIKUDANCESTUDIO_DIAG=1)
target_link_libraries(frame_state_dump_test PRIVATE user32)
add_test(NAME frame_state_dump COMMAND frame_state_dump_test)
add_executable(bone_mirror_paste_test code/tests/unit/model/bone_mirror_paste_test.cpp
    code/src/window/bone_pose_clipboard.cpp code/src/window/accessory_paste.cpp
    code/src/window/bone_pose_edit.cpp code/src/model/bone_edit_undo.cpp
    code/src/model/model_keyframe_edit.cpp)
target_include_directories(bone_mirror_paste_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_compile_options(bone_mirror_paste_test PRIVATE /Gy)
target_link_options(bone_mirror_paste_test PRIVATE /OPT:REF)
target_link_libraries(bone_mirror_paste_test PRIVATE user32 D3DXRuntime)
add_test(NAME bone_mirror_paste COMMAND bone_mirror_paste_test)
add_executable(option_dialog_test code/tests/unit/app/option_dialog_test.cpp
    code/src/window/model_order_dialog.cpp code/src/window/gravity_setting_dialog.cpp
    code/src/model/global_key_registration.cpp)
target_include_directories(option_dialog_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_compile_options(option_dialog_test PRIVATE /Gy)
target_link_options(option_dialog_test PRIVATE /OPT:REF)
target_link_libraries(option_dialog_test PRIVATE user32 comctl32 BULLET275::BULLET275 D3DXRuntime)
add_test(NAME option_dialog COMMAND option_dialog_test)
add_executable(edge_thickness_dialog_test code/tests/unit/graphics/edge_thickness_dialog_test.cpp)
target_link_libraries(edge_thickness_dialog_test PRIVATE mikudancestudio_core MMEffect dsound)
add_dependencies(edge_thickness_dialog_test MikuDanceStudio)
add_test(NAME edge_thickness_dialog
    COMMAND edge_thickness_dialog_test $<TARGET_FILE:MikuDanceStudio>)
add_executable(app_runtime_state_test code/tests/unit/app/app_runtime_state_test.cpp)
target_link_libraries(app_runtime_state_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME app_runtime_state COMMAND app_runtime_state_test)
add_executable(accessory_playback_test code/tests/unit/model/accessory_playback_test.cpp)
target_link_libraries(accessory_playback_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME accessory_playback COMMAND accessory_playback_test)
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_executable(accessory_playback_reference_test code/tests/unit/model/accessory_playback_reference_test.cpp)
    target_link_libraries(accessory_playback_reference_test PRIVATE
        mikudancestudio_core MMEffect dsound bcrypt)
endif()
add_executable(mme_anime_timeline_test code/tests/unit/mme/mme_anime_timeline_test.cpp)
target_include_directories(mme_anime_timeline_test PRIVATE
    code/third_party/mmeffect/include code/third_party/mmeffect/src/mmhack)
target_link_libraries(mme_anime_timeline_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME mme_anime_timeline COMMAND mme_anime_timeline_test)
add_executable(mme_anime_recovery_test code/tests/unit/mme/mme_anime_recovery_test.cpp)
target_include_directories(mme_anime_recovery_test PRIVATE
    code/third_party/mmeffect/include code/third_party/mmeffect/src/mmhack)
target_link_libraries(mme_anime_recovery_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME mme_anime_recovery COMMAND mme_anime_recovery_test)
add_executable(mme_posteffect_message_test code/tests/unit/mme/mme_posteffect_message_test.cpp)
target_include_directories(mme_posteffect_message_test PRIVATE
    code/third_party/mmeffect/include code/third_party/mmeffect/src/mmhack)
target_link_libraries(mme_posteffect_message_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME mme_posteffect_message COMMAND mme_posteffect_message_test)
add_executable(mme_shader_message_test code/tests/unit/mme/mme_shader_message_test.cpp)
target_include_directories(mme_shader_message_test PRIVATE
    code/third_party/mmeffect/include code/third_party/mmeffect/src/mmhack)
target_link_libraries(mme_shader_message_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME mme_shader_message_gpu COMMAND mme_shader_message_test)
set_tests_properties(mme_shader_message_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_executable(mme_log_test code/tests/unit/mme/mme_log_test.cpp)
target_include_directories(mme_log_test PRIVATE code/third_party/mmeffect/include)
target_link_libraries(mme_log_test PRIVATE user32)
add_test(NAME mme_log_absent COMMAND mme_log_test)
add_test(NAME mme_log_sentinel COMMAND mme_log_test sentinel)
configure_file(code/tests/support/axis_mesh.rc.in ${CMAKE_CURRENT_BINARY_DIR}/axis_mesh_test.rc @ONLY)
add_executable(axis_mesh_test code/tests/unit/graphics/axis_mesh_test.cpp ${CMAKE_CURRENT_BINARY_DIR}/axis_mesh_test.rc)
target_link_libraries(axis_mesh_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME axis_mesh_gpu COMMAND axis_mesh_test)
set_tests_properties(axis_mesh_gpu PROPERTIES SKIP_RETURN_CODE 77)
add_executable(model_initialization_test code/tests/unit/model/model_initialization_test.cpp
    code/src/model/model_init.cpp)
add_executable(model_lifetime_test code/tests/unit/model/model_lifetime_test.cpp
    code/src/model/model_init.cpp code/src/model/model_dispose.cpp)
target_link_libraries(model_lifetime_test PRIVATE BULLET275::BULLET275)
add_executable(skeleton_tracking_test code/tests/unit/app/skeleton_tracking_test.cpp)
add_executable(ui_protocol_test code/tests/unit/editor/ui_protocol_test.cpp)
add_executable(bone_binding_test code/tests/unit/model/bone_binding_test.cpp code/src/model/bone_sort.cpp)
add_executable(dialog_order_arrays_test code/tests/unit/app/dialog_order_arrays_test.cpp)
add_executable(undo_frame_test code/tests/unit/editor/undo_frame_test.cpp
    code/src/model/model_keyframe_edit.cpp code/src/window/frame_line_edit.cpp
    code/src/window/ui_frame_step.cpp)
target_compile_options(undo_frame_test PRIVATE /Gy)
target_link_options(undo_frame_test PRIVATE /OPT:REF)
target_link_libraries(undo_frame_test PRIVATE user32)
add_executable(physics_scene_dispose_test code/tests/unit/physics/physics_scene_dispose_test.cpp
    code/src/physics/scene_dispose.cpp)
target_compile_definitions(physics_scene_dispose_test PRIVATE MIKUDANCESTUDIO_DIAG=1)
target_link_libraries(physics_scene_dispose_test PRIVATE mikudancestudio_physics)
add_test(NAME bullet_upstream_sources COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/code/recipes/bullet275/verify_sources.py)
add_executable(bullet_simulation_test code/tests/unit/physics/bullet_simulation_test.cpp)
target_link_libraries(bullet_simulation_test PRIVATE BULLET275::BULLET275)
add_test(NAME bullet_simulation COMMAND bullet_simulation_test)
add_executable(physics_gizmo_reset_test code/tests/unit/physics/physics_gizmo_reset_test.cpp)
target_include_directories(physics_gizmo_reset_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_link_libraries(physics_gizmo_reset_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME physics_gizmo_reset_gpu COMMAND physics_gizmo_reset_test)
set_tests_properties(physics_gizmo_reset_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_executable(mme_regression code/tests/support/mme_regression.cpp)
add_executable(mme_initialization_test code/tests/unit/mme/mme_initialization_test.cpp)
target_include_directories(mme_initialization_test PRIVATE code/third_party/mmeffect/include)
add_executable(mme_host_object_cache_test code/tests/unit/mme/mme_host_object_cache_test.cpp)
target_include_directories(mme_host_object_cache_test PRIVATE code/third_party/mmeffect/include)
add_test(NAME mme_host_object_cache COMMAND mme_host_object_cache_test)
add_executable(mme_effect_mapping_test code/tests/unit/mme/mme_effect_mapping_test.cpp)
target_include_directories(mme_effect_mapping_test PRIVATE code/third_party/mmeffect/src/mmeffect)
target_link_libraries(mme_effect_mapping_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME mme_effect_mapping COMMAND mme_effect_mapping_test)
add_executable(mme_effect_path_test code/tests/unit/mme/mme_effect_path_test.cpp)
target_include_directories(mme_effect_path_test PRIVATE code/third_party/mmeffect/src/mmeffect)
target_link_libraries(mme_effect_path_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME mme_effect_path COMMAND mme_effect_path_test)
set_tests_properties(mme_effect_path PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_test(NAME mme_effect_path_compiler COMMAND mme_effect_path_test --compiler)
set_tests_properties(mme_effect_path_compiler PROPERTIES LABELS cpu_no_windows TIMEOUT 90)
add_executable(mme_technique_validation_test code/tests/unit/mme/mme_technique_validation_test.cpp)
target_include_directories(mme_technique_validation_test PRIVATE
    code/third_party/mmeffect/include code/third_party/mmeffect/src/mmhack
    code/third_party/mmeffect/src/mmeffect)
target_link_libraries(mme_technique_validation_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME mme_technique_validation COMMAND mme_technique_validation_test)
add_test(NAME scene_comparison_inputs COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_freeze_scene_compare.py)
add_test(NAME gui_export_comparison COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/test_compare_gui_exports.py)
add_executable(mme_emm_save_test code/tests/unit/mme/mme_emm_save_test.cpp)
target_include_directories(mme_emm_save_test PRIVATE code/third_party/mmeffect/src/mmeffect)
target_link_libraries(mme_emm_save_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME mme_emm_save COMMAND mme_emm_save_test)
add_executable(background_hotkeys_test code/tests/unit/editor/background_hotkeys_test.cpp)
target_link_libraries(background_hotkeys_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME background_hotkeys COMMAND background_hotkeys_test)
add_executable(mme_buffer_pass_test code/tests/unit/mme/mme_buffer_pass_test.cpp)
target_include_directories(mme_buffer_pass_test PRIVATE code/third_party/mmeffect/src/mmeffect)
target_link_libraries(mme_buffer_pass_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME mme_buffer_pass_gpu COMMAND mme_buffer_pass_test)
set_tests_properties(mme_buffer_pass_gpu PROPERTIES SKIP_RETURN_CODE 77)
add_executable(mme_pass_readback_test code/tests/unit/mme/mme_pass_readback_test.cpp)
target_link_libraries(mme_pass_readback_test PRIVATE d3d9 user32)
add_test(NAME mme_pass_readback_gpu COMMAND mme_pass_readback_test)
set_tests_properties(mme_pass_readback_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_executable(mme_ray_smoke_test code/tests/unit/mme/mme_ray_smoke_test.cpp)
target_include_directories(mme_ray_smoke_test PRIVATE code/third_party/mmeffect/src/mmeffect)
target_link_libraries(mme_ray_smoke_test PRIVATE mikudancestudio_core MMEffect dsound)
add_executable(mme_offscreen_turn_test code/tests/unit/mme/mme_offscreen_turn_test.cpp)
add_executable(mme_assignment_graph_test code/tests/unit/mme/mme_assignment_graph_test.cpp)
target_include_directories(mme_assignment_graph_test PRIVATE code/third_party/mmeffect/src/mmeffect)
target_link_libraries(mme_assignment_graph_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME mme_assignment_graph_gpu COMMAND mme_assignment_graph_test)
set_tests_properties(mme_assignment_graph_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
add_executable(mme_snapshot_cache_test code/tests/unit/mme/mme_snapshot_cache_test.cpp)
target_include_directories(mme_snapshot_cache_test PRIVATE
    code/third_party/mmeffect/include code/third_party/mmeffect/src/mmhack)
target_link_libraries(mme_snapshot_cache_test PRIVATE mikudancestudio_core MMEffect dsound)
add_test(NAME mme_snapshot_cache_gpu COMMAND mme_snapshot_cache_test)
set_tests_properties(mme_snapshot_cache_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
target_include_directories(mme_offscreen_turn_test PRIVATE code/third_party/mmeffect/src/mmeffect)
target_link_libraries(mme_offscreen_turn_test PRIVATE mikudancestudio_core MMEffect dsound)
if(MIKUDANCESTUDIO_RAY_TEST_EFFECT)
    add_test(NAME mme_ray_script_gpu COMMAND mme_ray_smoke_test "${MIKUDANCESTUDIO_RAY_TEST_EFFECT}")
    add_test(NAME mme_ray_offscreen_gpu COMMAND mme_offscreen_turn_test "${MIKUDANCESTUDIO_RAY_TEST_EFFECT}")
    add_test(NAME mme_ray_requirements COMMAND mme_ray_smoke_test "${MIKUDANCESTUDIO_RAY_TEST_EFFECT}" "${CMAKE_CURRENT_BINARY_DIR}/mme-ray-requirements.txt")
    add_test(NAME mme_ray_shared_requirements COMMAND mme_offscreen_turn_test "${MIKUDANCESTUDIO_RAY_TEST_EFFECT}" "${CMAKE_CURRENT_BINARY_DIR}/mme-ray-shared-requirements.txt")
    set_tests_properties(mme_ray_requirements mme_ray_shared_requirements PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE LABELS "MME;offscreen;ray;requirements")
    set_tests_properties(mme_ray_script_gpu mme_ray_offscreen_gpu PROPERTIES
        SKIP_RETURN_CODE 77 TIMEOUT 90 LABELS "offscreen;MME;ray;external" RUN_SERIAL TRUE)
endif()
add_executable(mesh_fallback_test code/tests/unit/model/mesh_fallback_test.cpp)
target_include_directories(mesh_fallback_test PRIVATE code/third_party/mmeffect/include)
target_include_directories(mme_regression PRIVATE code/third_party/mmeffect/include)
target_link_libraries(mme_regression PRIVATE D3DXRuntime d3d9 user32)
foreach(test IN ITEMS model_initialization_test model_lifetime_test
        skeleton_tracking_test ui_protocol_test bone_binding_test dialog_order_arrays_test
        undo_frame_test physics_scene_dispose_test
        mme_regression mme_initialization_test mesh_fallback_test)
    target_include_directories(${test} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
    add_test(NAME ${test} COMMAND ${test})
endforeach()
# Requires the Microsoft D3DX9 runtime installed for the target architecture.
add_test(NAME mme_d3dx_runtime COMMAND mme_regression --runtime)
add_executable(d3dx_import_probe code/tests/support/d3dx_import_probe.cpp)
target_include_directories(d3dx_import_probe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/code/include)
target_link_libraries(d3dx_import_probe PRIVATE D3DXRuntime)
add_library(incomplete_d3dx_runtime SHARED code/tests/support/incomplete_d3dx_runtime.cpp)
set_target_properties(incomplete_d3dx_runtime PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/test-fixtures/d3dx"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/test-fixtures/d3dx")
add_test(NAME d3dx_direct_imports COMMAND d3dx_import_probe)
add_executable(cpu_math_d3dx_test code/tests/unit/simulation/cpu_math_d3dx_test.cpp)
target_link_libraries(cpu_math_d3dx_test PRIVATE mikudancestudio_cpu_math mikudancestudio_rhi D3DXRuntime)
add_test(NAME cpu_math_d3dx COMMAND cpu_math_d3dx_test)
set_tests_properties(cpu_math_d3dx PROPERTIES LABELS "cpu_no_windows;p1")
add_executable(model_runtime_native_test code/tests/unit/model/model_runtime_native_test.cpp)
target_include_directories(model_runtime_native_test PRIVATE code/third_party/mmeffect/include)
target_compile_options(model_runtime_native_test PRIVATE /Gy)
target_link_options(model_runtime_native_test PRIVATE /OPT:REF)
target_link_libraries(model_runtime_native_test PRIVATE mikudancestudio_model_runtime
    mikudancestudio_rhi D3DXRuntime BULLET275::BULLET275)
if(TARGET mikudancestudio_math)
    target_link_libraries(model_runtime_native_test PRIVATE mikudancestudio_math)
endif()
add_test(NAME p1_native_fixture COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/code/tools/build/generate_p1_fixture.py --output ${CMAKE_CURRENT_BINARY_DIR}/p1-fixture)
set_tests_properties(p1_native_fixture PROPERTIES FIXTURES_SETUP p1_native_inputs LABELS "cpu_no_windows;p1")
add_test(NAME model_runtime_native COMMAND model_runtime_native_test
    ${CMAKE_CURRENT_BINARY_DIR}/p1-fixture/public.pmx ${CMAKE_CURRENT_BINARY_DIR}/p1-fixture/public.vmd)
set_tests_properties(model_runtime_native PROPERTIES FIXTURES_REQUIRED p1_native_inputs LABELS "cpu_no_windows;p1")
add_test(NAME d3dx_pe_imports COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/check_d3dx_imports.py
    $<TARGET_FILE:MikuDanceStudio>)
add_test(NAME d3dx_loader_failure COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/code/tests/scripts/check_d3dx_loader_failure.py
    $<TARGET_FILE:d3dx_import_probe> $<TARGET_FILE:incomplete_d3dx_runtime>
    ${D3DX_RUNTIME_NAME})
add_executable(embedded_mme_resources_test code/tests/unit/mme/embedded_mme_resources_test.cpp)
target_include_directories(embedded_mme_resources_test PRIVATE code/third_party/mmeffect/include)
add_dependencies(embedded_mme_resources_test MikuDanceStudio)
add_test(NAME embedded_mme_resources
    COMMAND embedded_mme_resources_test $<TARGET_FILE:MikuDanceStudio>)
# These tests do not create windows, devices or modal dialogs. Safe while
# the interactive desktop is in use: ctest -L cpu_no_windows.
set_tests_properties(bullet_allocation bullet_upstream_sources bullet_simulation physics_tolerance
    mme_technique_validation scene_comparison_inputs
    gui_export_comparison mme_effect_mapping mme_emm_save mme_initialization_test
    mme_host_object_cache embedded_mme_resources PROPERTIES LABELS cpu_no_windows)
if (TEST mmd_math)
    set_tests_properties(mmd_math PROPERTIES LABELS cpu_no_windows)
endif()
