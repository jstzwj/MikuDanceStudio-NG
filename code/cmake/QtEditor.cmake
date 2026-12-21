find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Multimedia Test LinguistTools)
if(WIN32)
    enable_language(RC)
elseif(APPLE)
    # Qt 6.8.3 links AGL even when the selected SDK no longer contains it.
    # Qt does not use this obsolete framework; upstream removed the dependency:
    # https://github.com/qt/qtbase/commit/cdb33c3d5621ce035ad6950c8e2268fe94b73de5
    # A host framework outside that SDK can still satisfy find_library. Remove
    # both that path and the literal fallback, retaining all other dependencies.
    if(TARGET WrapOpenGL::WrapOpenGL)
        get_target_property(mds_qt_gl_links WrapOpenGL::WrapOpenGL INTERFACE_LINK_LIBRARIES)
        set(mds_qt_gl_original "${mds_qt_gl_links}")
        list(FILTER mds_qt_gl_links EXCLUDE REGEX "(^-framework AGL$)|(/AGL\\.framework(/AGL)?$)")
        if(NOT mds_qt_gl_links STREQUAL mds_qt_gl_original)
            set_property(TARGET WrapOpenGL::WrapOpenGL PROPERTY INTERFACE_LINK_LIBRARIES "${mds_qt_gl_links}")
            message(STATUS "Qt: removed obsolete AGL dependency (${mds_qt_gl_original})")
        endif()
    endif()
    enable_language(OBJCXX)
elseif(UNIX)
    # Protocol metadata is C. Enable it in directory scope so CMake retains
    # the language rules when generating targets after the function returns.
    enable_language(C)
endif()
function(mds_add_qt_editor)
    get_filename_component(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    if(NOT ANDROID)
        # MME preprocessing/layouts also need DXC in D3D-only editor builds.
        # Do not depend on Vulkan's shader-embedding setup to configure it.
        find_program(MDS_DXC dxc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)
        target_compile_definitions(mikudancestudio_rhi PRIVATE MDS_DXC_EXECUTABLE="${MDS_DXC}")
    endif()
    include("${root}/cmake/Version.cmake")
    qt_add_library(mikudancestudio_frontend_qt STATIC
        "${root}/src/frontend_qt/language.cpp"
        "${root}/src/frontend_qt/preferences_dialog.cpp"
        "${root}/src/frontend_qt/editor_settings.cpp"
        "${root}/src/frontend_qt/effect_dialog.cpp"
        "${root}/src/frontend_qt/audio_output.cpp"
        "${root}/src/frontend_qt/timeline.cpp"
        "${root}/src/frontend_qt/interpolation.cpp"
        "${root}/src/frontend_qt/editor_window.cpp"
        "${root}/src/frontend_qt/android_back_guard.cpp"
        "${root}/src/frontend_qt/editor_canvas.cpp"
        "${root}/src/frontend_qt/editor_viewport.cpp"
        "${root}/src/frontend_qt/mobile_editor.cpp"
        "${root}/src/frontend_qt/editor_files.cpp"
        "${root}/src/frontend_qt/after_dark_project_file_dialog.cpp"
        "${root}/src/frontend_qt/editor_dialogs.cpp"
        "${root}/src/frontend_qt/editor_input.cpp"
        "${root}/src/frontend_qt/edit_navigation.cpp"
        "${root}/src/frontend_qt/multiline_hit.cpp"
        "${root}/src/frontend_qt/editor_font.cpp"
        "${root}/src/frontend_qt/editor_style.cpp"
        "${root}/src/frontend_qt/editor_menus.cpp"
        "${root}/src/frontend_qt/editor_panels.cpp"
        "${root}/src/frontend_qt/numeric_dialog.cpp"
        "${root}/src/frontend_qt/dialog_static_label.cpp"
        "${root}/src/frontend_qt/english_name_dialog.cpp"
        "${root}/src/frontend_qt/toon_dialog.cpp"
        "${root}/src/frontend_qt/model_physics_dialog.cpp"
        "${root}/src/frontend_qt/viewport.cpp"
        "${root}/src/frontend_qt/relative_pointer.cpp"
        "${root}/src/frontend_qt/surface.cpp")
    target_sources(mikudancestudio_frontend_qt PRIVATE "${root}/src/frontend_qt/audio.cpp" "${root}/src/frontend_qt/export.cpp")
    target_sources(mikudancestudio_frontend_qt PRIVATE "${root}/src/frontend_qt/audio_samples.cpp")
    target_sources(mikudancestudio_frontend_qt PRIVATE "${root}/src/frontend_qt/video_encoder.cpp")
    target_sources(mikudancestudio_frontend_qt PRIVATE "${root}/src/frontend_qt/export_dialog.cpp")
    target_sources(mikudancestudio_frontend_qt PRIVATE "${root}/src/frontend_qt/background_video_decode.cpp"
        "${root}/src/frontend_qt/background_video_preview.cpp")
    include("${root}/cmake/MediaHeaders.cmake")
    target_include_directories(mikudancestudio_frontend_qt PUBLIC "${root}/src/frontend_qt")
    target_link_libraries(mikudancestudio_frontend_qt PUBLIC mikudancestudio_editor_core mikudancestudio_scene_render Qt6::Widgets Qt6::Multimedia)
    if(WIN32)
        target_sources(mikudancestudio_frontend_qt PRIVATE "${root}/src/frontend_qt/editor_style_windows.cpp")
        target_link_libraries(mikudancestudio_frontend_qt PRIVATE gdi32 uxtheme user32)
    endif()
    if(NOT MSVC)
        target_compile_options(mikudancestudio_frontend_qt PRIVATE -ffp-contract=off)
    endif()
    if(MSVC)
        target_compile_options(mikudancestudio_frontend_qt PRIVATE /utf-8 /fp:precise)
    elseif(APPLE)
        target_sources(mikudancestudio_frontend_qt PRIVATE "${root}/src/frontend_qt/surface_mac.mm"
            "${root}/src/frontend_qt/audio_output_coreaudio.cpp")
        set_target_properties(mikudancestudio_frontend_qt PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED YES)
        target_compile_options(mikudancestudio_frontend_qt PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
        target_link_libraries(mikudancestudio_frontend_qt PRIVATE "-framework Cocoa" "-framework QuartzCore"
            "-framework AudioToolbox")
    elseif(NOT ANDROID)
        # The small platform adapter uses QPA to retrieve Wayland wl_surface.
        # Keep the Qt minor version pinned in CI and test both X11 and Wayland.
        target_link_libraries(mikudancestudio_frontend_qt PRIVATE Qt6::GuiPrivate)
        find_package(Qt6 6.8 REQUIRED COMPONENTS WaylandClient)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(MDS_WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            pkg_check_modules(MDS_PULSE REQUIRED IMPORTED_TARGET libpulse>=13)
            target_sources(mikudancestudio_frontend_qt PRIVATE "${root}/src/frontend_qt/audio_output_pulse.cpp")
            target_link_libraries(mikudancestudio_frontend_qt PRIVATE PkgConfig::MDS_PULSE)
        endif()
        pkg_get_variable(MDS_WAYLAND_PROTOCOLS wayland-protocols pkgdatadir)
        if(NOT MDS_WAYLAND_PROTOCOLS)
            message(FATAL_ERROR "The Qt editor requires the wayland-protocols development package")
        endif()
        if(NOT TARGET Wayland::Scanner)
            find_program(MDS_WAYLAND_SCANNER wayland-scanner REQUIRED)
            add_executable(Wayland::Scanner IMPORTED)
            set_target_properties(Wayland::Scanner PROPERTIES IMPORTED_LOCATION "${MDS_WAYLAND_SCANNER}")
        endif()
        target_sources(mikudancestudio_frontend_qt PRIVATE "${root}/src/frontend_qt/relative_pointer_wayland.cpp")
        target_link_libraries(mikudancestudio_frontend_qt PRIVATE Qt6::WaylandClient PkgConfig::MDS_WAYLAND)
        qt_generate_wayland_protocol_client_sources(mikudancestudio_frontend_qt PRIVATE_CODE FILES
            "${MDS_WAYLAND_PROTOCOLS}/unstable/relative-pointer/relative-pointer-unstable-v1.xml"
            "${MDS_WAYLAND_PROTOCOLS}/unstable/pointer-constraints/pointer-constraints-unstable-v1.xml")
    endif()
    include("${root}/cmake/QtTranslations.cmake")
    qt_add_executable(MikuDanceStudioNG "${root}/src/frontend_qt/main.cpp")
    if(MSVC AND MDS_RELEASE_SYMBOLS)
        target_link_options(MikuDanceStudioNG PRIVATE
            "$<$<CONFIG:Release>:/DEBUG:FULL;/OPT:REF;/OPT:ICF;/INCREMENTAL:NO>")
        file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/editor-pdb-$<CONFIG>.txt"
            CONTENT "$<TARGET_PDB_FILE:MikuDanceStudioNG>")
    endif()
    if(NOT ANDROID)
        target_sources(MikuDanceStudioNG PRIVATE "${root}/src/frontend_qt/export_command.cpp")
    endif()
    qt_add_resources(MikuDanceStudioNG application_icon
        PREFIX "/icons" BASE "${root}/../res/assets"
        FILES "${root}/../res/assets/app.ico")
    if(WIN32)
        # W-31 (SC-04): ship the editor as a GUI-subsystem executable so an
        # interactive launch does not open a console window. Qt 6.8 links
        # Qt6::EntryPointPrivate automatically; main.cpp is unchanged and
        # redirected stdout/stderr still work.
        set_target_properties(MikuDanceStudioNG PROPERTIES WIN32_EXECUTABLE TRUE)
        configure_file("${root}/../res/frontend_qt/windows.rc.in"
            "${CMAKE_CURRENT_BINARY_DIR}/generated/qt-editor-icon.rc" @ONLY)
        target_sources(MikuDanceStudioNG PRIVATE "${root}/../res/frontend_qt/windows.manifest"
            "${CMAKE_CURRENT_BINARY_DIR}/generated/qt-editor-icon.rc")
    endif()
    target_link_libraries(MikuDanceStudioNG PRIVATE mikudancestudio_frontend_qt)
    include("${root}/cmake/EditorFonts.cmake")
    add_custom_command(TARGET MikuDanceStudioNG POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${root}/../res/assets" "$<TARGET_FILE_DIR:MikuDanceStudioNG>/assets")
    if(ANDROID)
        include("${root}/cmake/QtAndroid.cmake")
    else()
        include("${root}/cmake/QtDistribution.cmake")
    endif()
    if(BUILD_TESTING)
        qt_add_executable(qt_reference_render_test "${root}/tests/unit/frontend_qt/qt_reference_render_test.cpp")
        target_link_libraries(qt_reference_render_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_reference_render COMMAND qt_reference_render_test "${root}/../res/assets"
            "${root}/../res/examples/RayTracing/03_cornell_box.pmm")
        set_tests_properties(qt_reference_render PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
        # Core viewport test: effective render path, fallback reason and the
        # MDS_RENDER_PATH override as seen by the renderer and export snapshot.
        qt_add_executable(qt_viewport_path_state_test
            "${root}/tests/unit/frontend_qt/qt_viewport_path_state_test.cpp")
        target_link_libraries(qt_viewport_path_state_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_viewport_path_state COMMAND qt_viewport_path_state_test
            "${root}/../res/assets")
        set_tests_properties(qt_viewport_path_state PROPERTIES
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
        # W-28/W-340: viewport-only display backdrop pass-through (Legacy clear,
        # cache invalidation, display state kept out of the session).
        qt_add_executable(qt_viewport_display_background_test
            "${root}/tests/unit/frontend_qt/qt_viewport_display_background_test.cpp")
        target_link_libraries(qt_viewport_display_background_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_viewport_display_background COMMAND qt_viewport_display_background_test
            "${root}/../res/assets")
        set_tests_properties(qt_viewport_display_background PROPERTIES
            LABELS "p4;offscreen;qt;viewport;display"
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
        qt_add_executable(qt_mobile_editor_test "${root}/tests/unit/frontend_qt/qt_mobile_editor_test.cpp")
        target_link_libraries(qt_mobile_editor_test PRIVATE mikudancestudio_frontend_qt Qt6::Test)
        add_test(NAME qt_mobile_editor COMMAND ${Python3_EXECUTABLE}
            "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_mobile_editor_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_mobile_editor PROPERTIES LABELS "p4;android;offscreen;qt;input"
            TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_translation_catalog_test "${root}/tests/unit/frontend_qt/qt_translation_catalog_test.cpp")
        target_link_libraries(qt_translation_catalog_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_translation_runtime COMMAND qt_translation_catalog_test "${root}/../res/translations")
        add_test(NAME qt_translation_catalogs COMMAND "${Python3_EXECUTABLE}"
            "${root}/tests/scripts/test_qt_translation_catalogs.py" --lupdate $<TARGET_FILE:Qt6::lupdate>)
        set_tests_properties(qt_translation_runtime qt_translation_catalogs PROPERTIES
            LABELS "p4;offscreen;qt;language" TIMEOUT 60)
        qt_add_executable(qt_language_switch_test "${root}/tests/unit/frontend_qt/qt_language_switch_test.cpp")
        target_link_libraries(qt_language_switch_test PRIVATE mikudancestudio_frontend_qt)
        if(WIN32)
            target_sources(qt_language_switch_test PRIVATE "${root}/../res/frontend_qt/windows.manifest")
            add_test(NAME qt_language_switch_native COMMAND ${Python3_EXECUTABLE}
                "${root}/tests/scripts/test_qt_language_switch.py" --test $<TARGET_FILE:qt_language_switch_test>
                --assets "${root}/../res/assets")
            set_tests_properties(qt_language_switch_native PROPERTIES LABELS "p4;hidden;qt;language"
                TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=windows")
        endif()
        add_test(NAME qt_language_switch COMMAND ${Python3_EXECUTABLE}
            "${root}/tests/scripts/test_qt_language_switch.py" --test $<TARGET_FILE:qt_language_switch_test>
            --assets "${root}/../res/assets")
        set_tests_properties(qt_language_switch PROPERTIES LABELS "p4;offscreen;qt;language"
            TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_editor_chrome_test "${root}/tests/unit/frontend_qt/qt_editor_chrome_test.cpp")
        qt_add_executable(qt_combo_geometry_test "${root}/tests/unit/frontend_qt/qt_combo_geometry_test.cpp")
        target_link_libraries(qt_combo_geometry_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_combo_geometry COMMAND qt_combo_geometry_test
            "${root}/tests/data/reference/original-combo-layouts.json")
        set_tests_properties(qt_combo_geometry PROPERTIES LABELS "p4;offscreen;qt;appearance;oracle"
            TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_edit_navigation_test "${root}/tests/unit/frontend_qt/qt_edit_navigation_test.cpp")
        target_link_libraries(qt_edit_navigation_test PRIVATE mikudancestudio_frontend_qt Qt6::Test)
        add_test(NAME qt_edit_navigation COMMAND qt_edit_navigation_test
            "${root}/tests/data/reference/original-edit-keys.json"
            "${root}/tests/data/reference/original-multiline-keys.json")
        set_tests_properties(qt_edit_navigation PROPERTIES LABELS "p4;offscreen;qt;input;oracle"
            TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        target_link_libraries(qt_editor_chrome_test PRIVATE mikudancestudio_frontend_qt)
        qt_add_executable(qt_shown_ui_test EXCLUDE_FROM_ALL "${root}/tests/unit/frontend_qt/qt_shown_ui_test.cpp")
        target_link_libraries(qt_shown_ui_test PRIVATE mikudancestudio_frontend_qt Qt6::Test)
        if(APPLE)
            target_sources(qt_shown_ui_test PRIVATE "${root}/tests/support/shown_ui_macos.mm")
            target_link_libraries(qt_shown_ui_test PRIVATE "-framework ApplicationServices")
        endif()
        if(WIN32)
            # The frozen native-control references below are 96-DPI logical
            # coordinates (see the trackbar geometry header and the edit-layout
            # reference JSON).
            # A DPI-aware process on a scaled host reports physical-pixel native
            # metrics and misses them by 1 px, so run these legacy-oracle tests
            # with the Windows QPA's DPI-unaware mode; real fractional-DPR
            # coverage lives in the qt_*_dpi_* suite.
            qt_add_executable(qt_multiline_paint_test "${root}/tests/unit/frontend_qt/qt_multiline_paint_test.cpp"
                "${root}/../res/frontend_qt/windows.manifest" "${root}/../res/templates/dialog/dialogs.rc")
            target_link_libraries(qt_multiline_paint_test PRIVATE mikudancestudio_frontend_qt gdi32 user32)
            # Opens real windows and injects OS input only on a guarded,
            # disposable runner. Never registered in the local CTest suite.
            qt_add_executable(qt_multiline_active_test "${root}/tests/unit/frontend_qt/qt_multiline_active_test.cpp"
                "${root}/../res/frontend_qt/windows.manifest" "${root}/../res/templates/dialog/dialogs.rc")
            target_link_libraries(qt_multiline_active_test PRIVATE mikudancestudio_frontend_qt Qt6::Test gdi32 user32)
            qt_add_executable(qt_multiline_extended_test EXCLUDE_FROM_ALL "${root}/tests/unit/frontend_qt/qt_multiline_extended_test.cpp"
                "${root}/../res/frontend_qt/windows.manifest" "${root}/../res/templates/dialog/dialogs.rc")
            target_link_libraries(qt_multiline_extended_test PRIVATE mikudancestudio_frontend_qt Qt6::Test gdi32 user32)
            qt_add_executable(qt_monitor_transition_test "${root}/tests/unit/frontend_qt/qt_monitor_transition_test.cpp"
                "${root}/../res/frontend_qt/windows.manifest")
            target_link_libraries(qt_monitor_transition_test PRIVATE mikudancestudio_frontend_qt Qt6::Test user32)
            add_test(NAME qt_multiline_paint COMMAND qt_multiline_paint_test "${CMAKE_BINARY_DIR}/multiline-paint")
            set_tests_properties(qt_multiline_paint PROPERTIES LABELS "p4;hidden;qt;appearance;oracle"
                TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=windows:dpiawareness=0")
            add_test(NAME qt_multiline_unicode COMMAND qt_multiline_paint_test "${CMAKE_BINARY_DIR}/multiline-unicode" --unicode-contract)
            set_tests_properties(qt_multiline_unicode PROPERTIES LABELS "p4;hidden;qt;appearance;oracle;unicode"
                TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=windows:dpiawareness=0")
            qt_add_executable(qt_multiline_hit_test "${root}/tests/unit/frontend_qt/qt_multiline_hit_test.cpp")
            target_link_libraries(qt_multiline_hit_test PRIVATE mikudancestudio_frontend_qt)
            add_test(NAME qt_multiline_hit COMMAND qt_multiline_hit_test
                "${root}/tests/data/reference/original-multiline-hit.json")
            set_tests_properties(qt_multiline_hit PROPERTIES LABELS "p4;hidden;qt;input;oracle"
                TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=windows:dpiawareness=0")
            qt_add_executable(qt_multiline_drag_test "${root}/tests/unit/frontend_qt/qt_multiline_drag_test.cpp")
            target_link_libraries(qt_multiline_drag_test PRIVATE mikudancestudio_frontend_qt)
            add_test(NAME qt_multiline_drag COMMAND qt_multiline_drag_test
                "${root}/tests/data/reference/original-multiline-outside.json")
            set_tests_properties(qt_multiline_drag PROPERTIES LABELS "p4;hidden;qt;input;oracle"
                TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=windows:dpiawareness=0")
            qt_add_executable(qt_multiline_navigation_test "${root}/tests/unit/frontend_qt/qt_multiline_navigation_test.cpp")
            target_link_libraries(qt_multiline_navigation_test PRIVATE mikudancestudio_frontend_qt)
            add_test(NAME qt_multiline_navigation COMMAND qt_multiline_navigation_test
                "${root}/tests/data/reference/original-multiline-navigation.json")
            set_tests_properties(qt_multiline_navigation PROPERTIES LABELS "p4;hidden;qt;input;oracle"
                TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=windows")
            qt_add_executable(qt_multiline_layout_test "${root}/tests/unit/frontend_qt/qt_multiline_layout_test.cpp")
            target_link_libraries(qt_multiline_layout_test PRIVATE mikudancestudio_frontend_qt)
            add_test(NAME qt_multiline_layout COMMAND qt_multiline_layout_test
                "${root}/tests/data/reference/original-multiline-layout.json")
            set_tests_properties(qt_multiline_layout PROPERTIES LABELS "p4;hidden;qt;appearance;oracle"
                TIMEOUT 30 ENVIRONMENT "QT_QPA_PLATFORM=windows:dpiawareness=0")
            target_sources(qt_editor_chrome_test PRIVATE "${root}/../res/frontend_qt/windows.manifest")
        endif()
        add_test(NAME qt_editor_chrome COMMAND qt_editor_chrome_test "${root}/../res/assets" "${CMAKE_BINARY_DIR}/editor-chrome")
        set_tests_properties(qt_editor_chrome PROPERTIES LABELS "p4;offscreen;qt;appearance"
            TIMEOUT 90 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_editor_font_test "${root}/tests/unit/frontend_qt/qt_editor_font_test.cpp")
        target_link_libraries(qt_editor_font_test PRIVATE mikudancestudio_frontend_qt)
        qt_add_executable(qt_system_ime_test EXCLUDE_FROM_ALL "${root}/tests/unit/frontend_qt/qt_system_ime_test.cpp")
        target_link_libraries(qt_system_ime_test PRIVATE mikudancestudio_frontend_qt)
        if(APPLE)
            target_sources(qt_system_ime_test PRIVATE "${root}/tests/support/system_ime_macos.mm")
            target_compile_options(qt_system_ime_test PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
            target_link_libraries(qt_system_ime_test PRIVATE "-framework AppKit" "-framework Carbon")
        endif()
        if(WIN32)
            target_sources(qt_system_ime_test PRIVATE "${root}/../res/frontend_qt/windows.manifest")
            target_link_libraries(qt_system_ime_test PRIVATE ole32 uuid imm32 dbghelp)
            add_executable(native_ime_shutdown_test EXCLUDE_FROM_ALL
                "${root}/tests/unit/app/native_ime_shutdown_test.cpp" "${root}/../res/frontend_qt/windows.manifest")
            target_link_libraries(native_ime_shutdown_test PRIVATE Qt6::Core user32 ole32 uuid imm32 dbghelp)
            qt_add_executable(qt_control_style_test "${root}/tests/unit/frontend_qt/qt_control_style_oracle_test.cpp"
                "${root}/../res/frontend_qt/windows.manifest" "${root}/../res/templates/dialog/dialogs.rc")
            target_compile_definitions(qt_control_style_test PRIVATE MDS_SYSTEM_CONTROL_REFERENCE
                MDS_EDIT_LAYOUT_REFERENCE="${root}/tests/data/reference/original-edit-layouts.json")
            target_link_libraries(qt_control_style_test PRIVATE mikudancestudio_frontend_qt gdi32 user32 comctl32 uxtheme)
            add_test(NAME qt_control_style COMMAND qt_control_style_test "${CMAKE_BINARY_DIR}/control-style")
            set_tests_properties(qt_control_style PROPERTIES LABELS "p4;hidden;qt;appearance" TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=windows:dpiawareness=0")
            add_test(NAME qt_control_text COMMAND qt_control_style_test --text "${CMAKE_BINARY_DIR}/control-text")
            set_tests_properties(qt_control_text PROPERTIES LABELS "p4;hidden;qt;appearance" TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=windows:dpiawareness=0")
            add_test(NAME qt_list_content COMMAND qt_control_style_test --content "${CMAKE_BINARY_DIR}/list-content")
            set_tests_properties(qt_list_content PROPERTIES LABELS "p4;hidden;qt;appearance" TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=windows:dpiawareness=0")
            add_test(NAME qt_edit_content COMMAND qt_control_style_test --edit-text "${CMAKE_BINARY_DIR}/edit-content")
            set_tests_properties(qt_edit_content PROPERTIES LABELS "p4;hidden;qt;appearance" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=windows:dpiawareness=0")
            target_link_libraries(qt_editor_font_test PRIVATE gdi32)
            qt_add_executable(qt_native_input_test "${root}/tests/unit/frontend_qt/qt_native_input_test.cpp")
            target_link_libraries(qt_native_input_test PRIVATE mikudancestudio_frontend_qt user32)
            add_test(NAME qt_native_input COMMAND ${Python3_EXECUTABLE}
                "${root}/tests/scripts/test_runtime_cpu_scene.py"
                --passes $<TARGET_FILE:qt_native_input_test> --assets "${root}/../res/assets")
            set_tests_properties(qt_native_input PROPERTIES LABELS "p4;hidden;qt;input"
                TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=windows")
        endif()
        add_test(NAME qt_editor_font COMMAND qt_editor_font_test "${root}/../res/assets")
        set_tests_properties(qt_editor_font PROPERTIES LABELS "p4;offscreen;qt;font" TIMEOUT 30 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_static_label_test "${root}/tests/unit/frontend_qt/qt_static_label_test.cpp")
        target_link_libraries(qt_static_label_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_static_label COMMAND qt_static_label_test "${CMAKE_BINARY_DIR}/static-label-portable")
        set_tests_properties(qt_static_label PROPERTIES LABELS "p4;offscreen;qt;appearance;font" TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        if(WIN32)
            target_sources(qt_static_label_test PRIVATE "${root}/../res/frontend_qt/windows.manifest"
                "${root}/../res/templates/dialog/dialogs.rc")
            target_link_libraries(qt_static_label_test PRIVATE gdi32 user32)
            add_test(NAME qt_static_label_native COMMAND qt_static_label_test "${CMAKE_BINARY_DIR}/static-label-native" --native)
            set_tests_properties(qt_static_label_native PROPERTIES LABELS "p4;hidden;qt;appearance;oracle" TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=windows:dpiawareness=0")
        endif()
        qt_add_executable(qt_c1_workflow_test "${root}/tests/unit/frontend_qt/qt_c1_workflow_test.cpp")
        target_link_libraries(qt_c1_workflow_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_c1_workflow COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_c1_workflow_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_c1_workflow PROPERTIES LABELS "p4;offscreen;qt;gpu;c1" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_texture_reload_test "${root}/tests/unit/frontend_qt/qt_texture_reload_test.cpp")
        target_link_libraries(qt_texture_reload_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_texture_reload COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_texture_reload_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_texture_reload PROPERTIES LABELS "p4;offscreen;qt;gpu" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        if(UNIX AND NOT APPLE)
            add_subdirectory("${root}/cmake/qt-wayland-pointer-tests" "${CMAKE_CURRENT_BINARY_DIR}/wayland-pointer")
        endif()
        add_executable(editor_overlay_test "${root}/tests/unit/editor/editor_overlay_test.cpp")
        target_link_libraries(editor_overlay_test PRIVATE mikudancestudio_editor_core mikudancestudio_scene_render)
        add_test(NAME editor_overlay COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:editor_overlay_test> --assets "${root}/../res/assets")
        set_tests_properties(editor_overlay PROPERTIES LABELS "p4;offscreen;gpu" TIMEOUT 120)
        add_executable(editor_view_test "${root}/tests/unit/editor/editor_view_test.cpp")
        target_link_libraries(editor_view_test PRIVATE mikudancestudio_editor_core mikudancestudio_scene_render)
        add_test(NAME editor_view COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py" --test $<TARGET_FILE:editor_view_test>)
        set_tests_properties(editor_view PROPERTIES LABELS "p4;headless;portable" TIMEOUT 120)
        add_executable(portable_uv_render_test "${root}/tests/unit/graphics/portable_uv_render_test.cpp")
        target_link_libraries(portable_uv_render_test PRIVATE mikudancestudio_editor_core mikudancestudio_scene_render)
        add_test(NAME portable_uv_render COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:portable_uv_render_test> --assets "${root}/../res/assets")
        set_tests_properties(portable_uv_render PROPERTIES LABELS "p4;offscreen;gpu" TIMEOUT 120)
        qt_add_executable(qt_bone_drag_test "${root}/tests/unit/frontend_qt/qt_bone_drag_test.cpp")
        target_link_libraries(qt_bone_drag_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_bone_drag COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_bone_drag_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_bone_drag PROPERTIES LABELS "p4;offscreen;qt" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_audio_test "${root}/tests/unit/frontend_qt/qt_audio_test.cpp")
        target_link_libraries(qt_audio_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_audio COMMAND qt_audio_test "${root}/../res/assets")
        set_tests_properties(qt_audio PROPERTIES LABELS "p4;offscreen;qt;audio" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # Explicit opt-in only: this test opens a native audio device and feeds
        # silence. It is intentionally absent from the ordinary CTest suite.
        qt_add_executable(qt_native_audio_test "${root}/tests/unit/frontend_qt/qt_native_audio_test.cpp")
        target_link_libraries(qt_native_audio_test PRIVATE mikudancestudio_frontend_qt)
        qt_add_executable(qt_editor_test "${root}/tests/unit/frontend_qt/qt_editor_test.cpp")
        qt_add_executable(qt_numeric_test "${root}/tests/unit/frontend_qt/qt_numeric_test.cpp")
        qt_add_executable(qt_english_names_test "${root}/tests/unit/frontend_qt/qt_english_names_test.cpp")
        qt_add_executable(qt_model_save_test "${root}/tests/unit/frontend_qt/qt_model_save_test.cpp")
        qt_add_executable(qt_model_physics_test "${root}/tests/unit/frontend_qt/qt_model_physics_test.cpp")
        target_link_libraries(qt_model_physics_test PRIVATE mikudancestudio_frontend_qt Qt6::Test)
        add_test(NAME qt_model_physics COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_qt_numeric.py"
            --test $<TARGET_FILE:qt_model_physics_test> --assets "${root}/../res/assets"
            --evidence "${root}/tests/data/reference/model-physics-original.json")
        set_tests_properties(qt_model_physics PROPERTIES LABELS "p4;offscreen;qt;oracle" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_toon_test "${root}/tests/unit/frontend_qt/qt_toon_test.cpp")
        target_link_libraries(qt_toon_test PRIVATE mikudancestudio_frontend_qt Qt6::Test)
        add_test(NAME qt_toon COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_qt_numeric.py"
            --test $<TARGET_FILE:qt_toon_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_toon PROPERTIES LABELS "p4;offscreen;qt;oracle" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        target_link_libraries(qt_model_save_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_model_save COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_model_save_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_model_save PROPERTIES LABELS "p4;offscreen;qt" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        target_link_libraries(qt_english_names_test PRIVATE mikudancestudio_frontend_qt Qt6::Test)
        add_test(NAME qt_english_names COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_qt_numeric.py"
            --test $<TARGET_FILE:qt_english_names_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_english_names PROPERTIES LABELS "p4;offscreen;qt;oracle" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        target_link_libraries(qt_numeric_test PRIVATE mikudancestudio_frontend_qt Qt6::Test)
        add_test(NAME qt_numeric COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_qt_numeric.py"
            --test $<TARGET_FILE:qt_numeric_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_numeric PROPERTIES LABELS "p4;offscreen;qt;oracle" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_menu_test "${root}/tests/unit/frontend_qt/qt_menu_test.cpp")
        qt_add_executable(qt_file_drop_test "${root}/tests/unit/frontend_qt/qt_file_drop_test.cpp")
        target_link_libraries(qt_file_drop_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_file_drop COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_file_drop_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_file_drop PROPERTIES LABELS "p4;offscreen;qt" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_open_project_test "${root}/tests/unit/frontend_qt/qt_open_project_test.cpp")
        target_link_libraries(qt_open_project_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_open_project COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_open_project_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_open_project PROPERTIES LABELS "p4;offscreen;qt" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # W-489 / P0-14 (0.0.10 A): After-Dark reskin of the Android Velvet
        # "打开工程" QFileDialog (palette/QSS, injected header/search/import,
        # only .pmm rows, empty/no-results/loading/error, touch sizes, Back/Esc).
        qt_add_executable(qt_after_dark_project_file_dialog_test
            "${root}/tests/unit/frontend_qt/qt_after_dark_project_file_dialog_test.cpp")
        target_link_libraries(qt_after_dark_project_file_dialog_test PRIVATE
            mikudancestudio_frontend_qt Qt6::Test)
        add_test(NAME qt_after_dark_project_file_dialog
            COMMAND qt_after_dark_project_file_dialog_test)
        set_tests_properties(qt_after_dark_project_file_dialog PROPERTIES
            LABELS "p4;offscreen;qt;velvet" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # W-530/W-531 (0.0.10 P0): independent offscreen checks that the
        # "打开工程" panel is a topmost frameless application-modal window, hides
        # competing Velvet-style top-levels (Qt::Tool overlays, toast, host-
        # parented tool, topmost separate viewport) while visible (also when
        # re-shown), never touches transient ToolTip windows, keeps the editor
        # window visible, restores only originally visible competitors with
        # unchanged geometry/flags on close/delete, does not resurrect windows
        # hidden before or appearing during the panel, and keeps its flags
        # across a nested exec() with WindowMaximized (Android ChooseFile path).
        qt_add_executable(qt_after_dark_project_dialog_topmost_test
            "${root}/tests/unit/frontend_qt/qt_after_dark_project_dialog_topmost_test.cpp")
        target_link_libraries(qt_after_dark_project_dialog_topmost_test PRIVATE
            mikudancestudio_frontend_qt Qt6::Test)
        add_test(NAME qt_after_dark_project_dialog_topmost
            COMMAND qt_after_dark_project_dialog_topmost_test)
        set_tests_properties(qt_after_dark_project_dialog_topmost PROPERTIES
            LABELS "p4;offscreen;qt;velvet" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # W372/W375: classic <-> Velvet switching keeps the same session
        # (document/dirty/undo) and persists uiMode; startup honors it.
        qt_add_executable(qt_velvet_switch_test "${root}/tests/unit/frontend_qt/qt_velvet_switch_test.cpp")
        target_link_libraries(qt_velvet_switch_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_velvet_switch COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_velvet_switch_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_velvet_switch PROPERTIES LABELS "p4;offscreen;qt;velvet" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # W-429: Velvet W-29 open flow (unsaved three-way, S3b save-as, error
        # modal choose-another/retry/cancel, reentry) and AUD-06 remember
        # choice persistence (injected modal/chooser responders, no testing_ bypass).
        qt_add_executable(qt_velvet_open_flow_test "${root}/tests/unit/frontend_qt/qt_velvet_open_flow_test.cpp")
        target_link_libraries(qt_velvet_open_flow_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_velvet_open_flow COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_velvet_open_flow_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_velvet_open_flow PROPERTIES LABELS "p4;offscreen;qt;velvet" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # W-474 (W477): Velvet "更多" menu "返回引导页面" above "退出"; returns to
        # the entry screen keeping project/session/undo/dirty, no save prompt,
        # no write; reopen from the entry still runs the W-29 unsaved flow.
        qt_add_executable(qt_velvet_return_guide_test "${root}/tests/unit/frontend_qt/qt_velvet_return_guide_test.cpp")
        target_link_libraries(qt_velvet_return_guide_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_velvet_return_guide COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_velvet_return_guide_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_velvet_return_guide PROPERTIES LABELS "p4;offscreen;qt;velvet" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # W-484/W-430 (0.0.10 P0): EditorWindow-level command palette BACK
        # regression: in-process classic -> Velvet, palette button-close,
        # reopen, BACK delivered to the editor host closes only the palette
        # (consumed, no Activity/viewport exit, no command, session kept),
        # 3 rounds + Esc + direct-Velvet controls, single BACK mechanism.
        qt_add_executable(qt_velvet_palette_back_test
            "${root}/tests/unit/frontend_qt/qt_velvet_palette_back_test.cpp")
        target_link_libraries(qt_velvet_palette_back_test PRIVATE mikudancestudio_frontend_qt Qt6::Test)
        add_test(NAME qt_velvet_palette_back COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_velvet_palette_back_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_velvet_palette_back PROPERTIES LABELS "p4;offscreen;qt;velvet" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # W-538 / W516-A (0.0.10 P0): the real After-Dark three-way modal shown
        # by a dirty Velvet project open closes on Android BACK delivered to the
        # editor host (or an unrelated top-level window), cancels the open, is
        # consumed, leaves the session/project untouched and installs no
        # application-level Key_Back QShortcut; BACK reaches the host after the
        # modal closes, ESC still cancels, and the command palette's own qApp
        # filter still handles BACK afterwards.
        qt_add_executable(qt_after_dark_modal_back_test
            "${root}/tests/unit/frontend_qt/qt_after_dark_modal_back_test.cpp")
        target_link_libraries(qt_after_dark_modal_back_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_after_dark_modal_back COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_after_dark_modal_back_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_after_dark_modal_back PROPERTIES LABELS "p4;offscreen;qt;velvet" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # W-538 / W516-C (0.0.10 P0): LibrarySheet touch metrics - close button
        # 48x48 (was 44x48 -> 43.7dp on the tablet) and the three actions >=44
        # at the tablet/landscape sizes; narrow FitSheet scaling is reported.
        qt_add_executable(qt_velvet_library_metrics_test
            "${root}/tests/unit/frontend_qt/qt_velvet_library_metrics_test.cpp")
        target_link_libraries(qt_velvet_library_metrics_test PRIVATE mikudancestudio_velvet_ui Qt6::Test)
        add_test(NAME qt_velvet_library_metrics COMMAND qt_velvet_library_metrics_test)
        set_tests_properties(qt_velvet_library_metrics PROPERTIES
            LABELS "p4;offscreen;qt;velvet" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # W-591 (0.0.10 P0 regression, client EnsureViewportWindowShown): the
        # embedded viewport QWindow stays visible across command-palette BACK,
        # the dirty three-way modal BACK, entry->stage, entry->project, menu
        # interactions, and a forced hide is restored by Refresh()/Tick();
        # a hidden editor is never force-shown.
        qt_add_executable(qt_velvet_viewport_visibility_test
            "${root}/tests/unit/frontend_qt/qt_velvet_viewport_visibility_test.cpp")
        target_link_libraries(qt_velvet_viewport_visibility_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_velvet_viewport_visibility COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_velvet_viewport_visibility_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_velvet_viewport_visibility PROPERTIES
            LABELS "p4;offscreen;qt;velvet" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # W-578/W576 hero -> right panel Ink fade band (UI增援2 W594): geometry
        # oracle, per-pixel alpha, <=0.06 adjacent column step (7 mandatory
        # viewports; 1024x576 documented known exception), key areas and
        # x>=copyLeft pixel-identical, no new hard edge, narrow/portrait and
        # missing hero paint no band. Evidence under <build>/velvet-entry-fade/.
        qt_add_executable(qt_velvet_entry_fade_test
            "${root}/tests/unit/frontend_qt/qt_velvet_entry_fade_test.cpp")
        target_link_libraries(qt_velvet_entry_fade_test PRIVATE mikudancestudio_velvet_ui)
        add_test(NAME qt_velvet_entry_fade COMMAND qt_velvet_entry_fade_test)
        set_tests_properties(qt_velvet_entry_fade PROPERTIES
            LABELS "p4;offscreen;qt;velvet" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        target_link_libraries(qt_menu_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_menu COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_qt_menu.py"
            --test $<TARGET_FILE:qt_menu_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_menu PROPERTIES LABELS "p4;offscreen;qt;oracle" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        target_link_libraries(qt_editor_test PRIVATE mikudancestudio_frontend_qt Qt6::Test)
        add_test(NAME qt_editor COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_editor_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_editor PROPERTIES LABELS "p4;offscreen;qt" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_channel_binding_test "${root}/tests/unit/frontend_qt/qt_channel_binding_test.cpp")
        target_link_libraries(qt_channel_binding_test PRIVATE mikudancestudio_frontend_qt Qt6::Test)
        add_test(NAME qt_channel_binding COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_channel_binding_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_channel_binding PROPERTIES LABELS "p4;offscreen;qt" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_editor_performance_test "${root}/tests/unit/frontend_qt/qt_editor_performance_test.cpp")
        if(NOT TARGET scene_frame_producer_test)
            add_executable(scene_frame_producer_test "${root}/tests/unit/scene/scene_frame_producer_test.cpp")
            target_link_libraries(scene_frame_producer_test PRIVATE mikudancestudio_scene_render)
        endif()
        add_test(NAME p4_scene_frame_contract COMMAND ${Python3_EXECUTABLE}
            "${root}/tests/scripts/test_runtime_cpu_scene.py" --passes $<TARGET_FILE:scene_frame_producer_test>
            --assets "${root}/../res/assets")
        set_tests_properties(p4_scene_frame_contract PROPERTIES LABELS "p4;headless" TIMEOUT 120)
        add_executable(editor_scene_gate_test "${root}/tests/unit/editor/editor_scene_gate_test.cpp")
        add_executable(editor_composite_render_test "${root}/tests/unit/editor/editor_composite_render_test.cpp")
        add_executable(composite_visual_compare_test "${root}/tests/unit/editor/composite_visual_compare_test.cpp")
        target_link_libraries(composite_visual_compare_test PRIVATE mikudancestudio_rhi)
        add_test(NAME composite_visual_compare COMMAND composite_visual_compare_test)
        set_tests_properties(composite_visual_compare PROPERTIES LABELS "p4;headless;portable" TIMEOUT 30)
        target_link_libraries(editor_composite_render_test PRIVATE mikudancestudio_editor_core mikudancestudio_scene_render)
        add_test(NAME editor_composite_render COMMAND editor_composite_render_test
            "${root}/tests/data/p4_composite" "${root}/../res/assets"
            "${CMAKE_BINARY_DIR}/native-reference")
        # User-approved visual complete-scene policy; retain all strict counts.
        # Set MDS_COMPOSITE_STRICT=1 to require the previous numerical profile.
        # Resource copies, repeated submits and shadow-depth gates are separate.
        set_tests_properties(editor_composite_render PROPERTIES LABELS "offscreen;gpu;native-reference" TIMEOUT 120)
        target_link_libraries(editor_scene_gate_test PRIVATE mikudancestudio_editor_core mikudancestudio_scene_render)
        add_test(NAME editor_scene_gate COMMAND ${Python3_EXECUTABLE}
            "${root}/tests/scripts/test_runtime_cpu_scene.py" --passes $<TARGET_FILE:editor_scene_gate_test>
            --assets "${root}/../res/assets")
        set_tests_properties(editor_scene_gate PROPERTIES LABELS "p4;headless;oracle" TIMEOUT 120)
        target_link_libraries(qt_editor_performance_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_editor_performance COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_qt_editor_performance.py"
            --test $<TARGET_FILE:qt_editor_performance_test> --assets "${root}/../res/assets"
            --report "${CMAKE_BINARY_DIR}/editor-frame-performance.json")
        set_tests_properties(qt_editor_performance PROPERTIES LABELS "p4;offscreen;qt;performance" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        add_test(NAME qt_editor_gpu_performance COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_qt_editor_performance.py"
            --test $<TARGET_FILE:qt_editor_performance_test> --assets "${root}/../res/assets" --gpu
            --report "${CMAKE_BINARY_DIR}/editor-frame-performance-gpu.json")
        set_tests_properties(qt_editor_gpu_performance PROPERTIES LABELS "p4;offscreen;qt;gpu;performance" TIMEOUT 240 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_editor_render_test "${root}/tests/unit/frontend_qt/qt_editor_render_test.cpp")
        qt_add_executable(qt_mme_test "${root}/tests/unit/frontend_qt/qt_mme_test.cpp")
        qt_add_executable(qt_background_video_test "${root}/tests/unit/frontend_qt/qt_background_video_test.cpp"
            "${root}/tests/unit/frontend_qt/qt_media_recovery_test.cpp"
            "${root}/tests/unit/frontend_qt/qt_hidden_video_test.cpp")
        target_link_libraries(qt_background_video_test PRIVATE mikudancestudio_frontend_qt)
        target_compile_definitions(qt_background_video_test PRIVATE MDS_EDITOR_EFFECTS_DIR="${root}/../res/effects/editor")
        add_test(NAME qt_background_video COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/check_background_video.py"
            --program $<TARGET_FILE:qt_background_video_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_background_video PROPERTIES LABELS "p62;qt;gpu;offscreen" TIMEOUT 180 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        add_test(NAME qt_export_command COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_export_command.py"
            --program $<TARGET_FILE:MikuDanceStudioNG>)
        set_tests_properties(qt_export_command PROPERTIES LABELS "p66;qt;gpu;offscreen" TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        qt_add_executable(qt_export_test "${root}/tests/unit/frontend_qt/qt_export_test.cpp")
        target_link_libraries(qt_export_test PRIVATE mikudancestudio_frontend_qt)
        target_compile_definitions(qt_export_test PRIVATE MDS_EDITOR_EFFECTS_DIR="${root}/../res/effects/editor")
        add_test(NAME qt_export COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/check_export_media.py"
            --program $<TARGET_FILE:qt_export_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_export PROPERTIES LABELS "p61;qt;gpu;offscreen" TIMEOUT 180 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        target_link_libraries(qt_mme_test PRIVATE mikudancestudio_frontend_qt)
        target_compile_definitions(qt_mme_test PRIVATE MDS_EDITOR_EFFECTS_DIR="${root}/../res/effects/editor")
        add_test(NAME qt_mme COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_mme_test> --assets "${root}/../res/assets")
        set_tests_properties(qt_mme PROPERTIES LABELS "p55;qt;gpu;offscreen" TIMEOUT 180 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # Explicit invocation only: Windows keeps its owned window hidden;
        # Cocoa/X11 require the isolated runner display, never a work desktop.
        qt_add_executable(qt_mme_present_test "${root}/tests/unit/frontend_qt/qt_mme_present_test.cpp")
        target_link_libraries(qt_mme_present_test PRIVATE mikudancestudio_frontend_qt)
        target_compile_definitions(qt_mme_present_test PRIVATE MDS_EDITOR_EFFECTS_DIR="${root}/../res/effects/editor")
        target_link_libraries(qt_editor_render_test PRIVATE mikudancestudio_frontend_qt)
        add_test(NAME qt_editor_render COMMAND ${Python3_EXECUTABLE} "${root}/tests/scripts/test_runtime_cpu_scene.py"
            --passes $<TARGET_FILE:qt_editor_render_test> --assets "${root}/../res/assets")
        # W119 acceptance recheck: a normal direct run takes ~123-141 s and
        # passes (deterministic PNG, isolated scene, cancellation, save/reopen);
        # the 120 s CTest limit was too tight, not a render regression. Only
        # this test's timeout is raised.
        set_tests_properties(qt_editor_render PROPERTIES LABELS "p4;offscreen;qt;gpu" TIMEOUT 240 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        if(MIKUDANCESTUDIO_RHI_METAL)
            qt_add_executable(qt_metal_present_test "${root}/tests/unit/frontend_qt/qt_metal_present_test.cpp")
            target_link_libraries(qt_metal_present_test PRIVATE mikudancestudio_frontend_qt)
        endif()
        # Fractional/native physical-coordinate profiles. Each process owns its
        # QPA scale; synthetic events never interact with the developer desktop.
        foreach(scale IN ITEMS 1.25 1.5 2)
            string(REPLACE "." "_" profile "${scale}")
            add_test(NAME qt_bone_drag_dpi_${profile} COMMAND ${Python3_EXECUTABLE}
                "${root}/tests/scripts/test_runtime_cpu_scene.py"
                --passes $<TARGET_FILE:qt_bone_drag_test> --assets "${root}/../res/assets")
            add_test(NAME qt_numeric_dpi_${profile} COMMAND ${Python3_EXECUTABLE}
                "${root}/tests/scripts/test_qt_numeric.py"
                --test $<TARGET_FILE:qt_numeric_test> --assets "${root}/../res/assets")
            add_test(NAME qt_model_physics_dpi_${profile} COMMAND ${Python3_EXECUTABLE}
                "${root}/tests/scripts/test_qt_numeric.py"
                --test $<TARGET_FILE:qt_model_physics_test> --assets "${root}/../res/assets"
                --evidence "${root}/tests/data/reference/model-physics-original.json")
            set_tests_properties(qt_bone_drag_dpi_${profile} qt_numeric_dpi_${profile}
                qt_model_physics_dpi_${profile} PROPERTIES LABELS "p4;offscreen;qt;dpi"
                TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=${scale}")
        endforeach()
        qt_add_executable(qt_presentation_test "${root}/tests/unit/frontend_qt/qt_presentation_test.cpp")
        target_link_libraries(qt_presentation_test PRIVATE mikudancestudio_frontend_qt)
        if(WIN32)
            if(CMAKE_SIZEOF_VOID_P EQUAL 8)
                add_executable(d3d11_position_transport_probe EXCLUDE_FROM_ALL
                    "${root}/tests/support/d3d11_position_transport_probe.cpp")
                target_compile_features(d3d11_position_transport_probe PRIVATE cxx_std_17)
                target_compile_definitions(d3d11_position_transport_probe PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
                    MDS_MODEL_VERTEX_SOURCE="${root}/src/render/shaders/model_material_vertex.hlsl")
                target_include_directories(d3d11_position_transport_probe PRIVATE "${root}/include")
                target_link_libraries(d3d11_position_transport_probe PRIVATE d3d11 d3dcompiler dxgi)
                qt_add_executable(qt_control_style_oracle_test EXCLUDE_FROM_ALL "${root}/tests/unit/frontend_qt/qt_control_style_oracle_test.cpp"
                    "${root}/../res/frontend_qt/windows.manifest")
                target_compile_definitions(qt_control_style_oracle_test PRIVATE
                    MDS_EDIT_LAYOUT_REFERENCE="${root}/tests/data/reference/original-edit-layouts.json")
                target_link_libraries(qt_control_style_oracle_test PRIVATE mikudancestudio_frontend_qt bcrypt gdi32 user32 comctl32 uxtheme)
                add_executable(editor_scene_gate_oracle_test EXCLUDE_FROM_ALL "${root}/tests/unit/editor/editor_scene_gate_test.cpp")
                target_compile_definitions(editor_scene_gate_oracle_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN MDS_NATIVE_SCENE_GATE_ORACLE)
                target_link_libraries(editor_scene_gate_oracle_test PRIVATE mikudancestudio_editor_core mikudancestudio_scene_render bcrypt)
                add_executable(editor_numeric_oracle_test EXCLUDE_FROM_ALL "${root}/tests/unit/editor/editor_numeric_oracle_test.cpp")
                target_compile_definitions(editor_numeric_oracle_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
                target_link_libraries(editor_numeric_oracle_test PRIVATE mikudancestudio_editor_core bcrypt)
                add_executable(editor_overlay_oracle_test EXCLUDE_FROM_ALL "${root}/tests/unit/editor/editor_overlay_oracle_test.cpp")
                target_compile_definitions(editor_overlay_oracle_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
                target_link_libraries(editor_overlay_oracle_test PRIVATE mikudancestudio_editor_core mikudancestudio_scene_render bcrypt)
                add_executable(physics_debug_oracle_test EXCLUDE_FROM_ALL "${root}/tests/unit/physics/physics_debug_oracle_test.cpp")
                target_compile_definitions(physics_debug_oracle_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
                target_link_libraries(physics_debug_oracle_test PRIVATE mikudancestudio_editor_core mikudancestudio_scene_render bcrypt)
            endif()
            qt_add_executable(qt_timeline_gdi_test "${root}/tests/unit/frontend_qt/qt_timeline_gdi_test.cpp")
            target_link_libraries(qt_timeline_gdi_test PRIVATE mikudancestudio_frontend_qt gdi32 user32)
            add_test(NAME qt_timeline_gdi COMMAND qt_timeline_gdi_test "${root}/../res/assets")
            set_tests_properties(qt_timeline_gdi PROPERTIES LABELS "p4;offscreen;qt;oracle" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
            # Explicit hidden DX9 oracle; never required on machines without a
            # connected DX9 session. D3DX is loaded only inside this test.
            add_executable(portable_scene_dx9_test "${root}/tests/unit/graphics/portable_scene_dx9_test.cpp")
            add_executable(accessory_import_dx9_test EXCLUDE_FROM_ALL "${root}/tests/unit/model/accessory_import_dx9_test.cpp")
            target_include_directories(accessory_import_dx9_test PRIVATE "${root}/third_party/mmeffect/include")
            target_link_libraries(accessory_import_dx9_test PRIVATE mikudancestudio_model_runtime d3d9)
            target_include_directories(portable_scene_dx9_test PRIVATE "${root}/third_party/mmeffect/include")
            target_compile_definitions(portable_scene_dx9_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
            target_link_libraries(portable_scene_dx9_test PRIVATE mikudancestudio_editor_core mikudancestudio_scene_render d3d9)
            add_executable(portable_background_dx9_test "${root}/tests/unit/graphics/portable_background_dx9_test.cpp")
            target_include_directories(portable_background_dx9_test PRIVATE "${root}/third_party/mmeffect/include")
            target_compile_definitions(portable_background_dx9_test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
            target_link_libraries(portable_background_dx9_test PRIVATE mikudancestudio_editor_core mikudancestudio_scene_render d3d9)
        endif()
        # Native platform tests are invoked explicitly in isolated CI displays;
        # the normal p4 suite must remain safe for a developer's desktop.
    endif()
endfunction()
