# W-15 / W167 M1: shared platform/input capability snapshot and the Viewport
# touch-navigation router. Kept in its own module so the tablet platform work
# does not edit the UI-owned target/test modules that have work in flight.
function(mds_add_tablet_platform)
    if(NOT TARGET mikudancestudio_frontend_qt)
        return()
    endif()
    get_filename_component(mds_tablet_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    target_sources(mikudancestudio_frontend_qt PRIVATE
        "${mds_tablet_root}/src/frontend_qt/platform_input.cpp"
        "${mds_tablet_root}/src/frontend_qt/platform_input.hpp"
        "${mds_tablet_root}/src/frontend_qt/touch_route.cpp"
        "${mds_tablet_root}/src/frontend_qt/touch_route.hpp"
        "${mds_tablet_root}/src/frontend_qt/workspace_files.cpp"
        "${mds_tablet_root}/src/frontend_qt/workspace_files.hpp"
        "${mds_tablet_root}/src/frontend_qt/viewport_touch.cpp")
    if(BUILD_TESTING AND NOT ANDROID)
        qt_add_executable(qt_platform_input_test
            "${mds_tablet_root}/tests/unit/frontend_qt/qt_platform_input_test.cpp")
        target_link_libraries(qt_platform_input_test PRIVATE mikudancestudio_frontend_qt)
        set_target_properties(qt_platform_input_test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
        add_test(NAME qt_platform_input COMMAND qt_platform_input_test)
        set_tests_properties(qt_platform_input PROPERTIES
            LABELS "frontend_qt;tablet;platform" TIMEOUT 60
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        qt_add_executable(qt_viewport_touch_test
            "${mds_tablet_root}/tests/unit/frontend_qt/qt_viewport_touch_test.cpp")
        target_link_libraries(qt_viewport_touch_test PRIVATE mikudancestudio_frontend_qt)
        set_target_properties(qt_viewport_touch_test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
        add_test(NAME qt_viewport_touch COMMAND qt_viewport_touch_test)
        set_tests_properties(qt_viewport_touch PROPERTIES
            LABELS "frontend_qt;tablet;input" TIMEOUT 60
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        # W372 touch scheme A pure routing logic (gesture-pinned overlay ->
        # viewport pass-through); runs off-device.
        qt_add_executable(qt_touch_route_test
            "${mds_tablet_root}/tests/unit/frontend_qt/qt_touch_route_test.cpp")
        target_link_libraries(qt_touch_route_test PRIVATE mikudancestudio_frontend_qt)
        set_target_properties(qt_touch_route_test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
        add_test(NAME qt_touch_route COMMAND qt_touch_route_test)
        set_tests_properties(qt_touch_route PROPERTIES
            LABELS "frontend_qt;tablet;input" TIMEOUT 60
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        # W372 Android workspace helpers (recursive listing / safe cleanup);
        # platform-independent so they run off-device too.
        qt_add_executable(qt_workspace_files_test
            "${mds_tablet_root}/tests/unit/frontend_qt/qt_workspace_files_test.cpp")
        target_link_libraries(qt_workspace_files_test PRIVATE mikudancestudio_frontend_qt)
        set_target_properties(qt_workspace_files_test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
        add_test(NAME qt_workspace_files COMMAND qt_workspace_files_test)
        set_tests_properties(qt_workspace_files PROPERTIES
            LABELS "frontend_qt;tablet;workspace" TIMEOUT 60
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        # W372/W382 touch scheme A offscreen integration: real VelvetShell
        # overlay predicates (AcceptsPointer) + RouteTouch + the viewport
        # gesture state machine. The Android registration/predicate callback
        # wiring still needs the real device.
        qt_add_executable(qt_velvet_overlay_route_test
            "${mds_tablet_root}/tests/unit/frontend_qt/qt_velvet_overlay_route_test.cpp"
            "${mds_tablet_root}/src/frontend_qt/touch_route.cpp"
            "${mds_tablet_root}/src/frontend_qt/viewport_touch.cpp")
        target_link_libraries(qt_velvet_overlay_route_test PRIVATE mikudancestudio_velvet_ui)
        set_target_properties(qt_velvet_overlay_route_test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
        add_test(NAME qt_velvet_overlay_route COMMAND qt_velvet_overlay_route_test)
        set_tests_properties(qt_velvet_overlay_route PROPERTIES
            LABELS "frontend_qt;velvet;tablet;input" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        # W403 command palette close regression (offscreen): accessible close
        # button >= 44, Esc/Back reject without executing, filter/arrows/Enter
        # unchanged, no residual modal state. Outside-click close is not
        # implemented yet (UI W411) and is deliberately not asserted here.
        qt_add_executable(qt_command_palette_close_test
            "${mds_tablet_root}/tests/unit/frontend_qt/qt_command_palette_close_test.cpp")
        target_link_libraries(qt_command_palette_close_test PRIVATE mikudancestudio_frontend_qt Qt6::Test)
        set_target_properties(qt_command_palette_close_test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
        add_test(NAME qt_command_palette_close COMMAND qt_command_palette_close_test)
        set_tests_properties(qt_command_palette_close PROPERTIES
            LABELS "frontend_qt;velvet;tablet;input" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        # W-569: Android first-open policy for the command palette. With
        # autoFocusFilter=false (the Android default) the filter line edit is
        # not focused on open, so no IME is requested before the palette's
        # window is ready; BACK/ESC/close and tapping the filter to type still
        # work. The desktop default (focus the filter) is checked as well.
        qt_add_executable(qt_command_palette_android_focus_test
            "${mds_tablet_root}/tests/unit/frontend_qt/qt_command_palette_android_focus_test.cpp")
        target_link_libraries(qt_command_palette_android_focus_test PRIVATE
            mikudancestudio_frontend_qt Qt6::Test)
        set_target_properties(qt_command_palette_android_focus_test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
        add_test(NAME qt_command_palette_android_focus
            COMMAND qt_command_palette_android_focus_test)
        set_tests_properties(qt_command_palette_android_focus PROPERTIES
            LABELS "frontend_qt;velvet;tablet;input" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

        # W436/W-29 modal primitives: AfterDarkModal action buttons expose stable
        # afterDark.action0/1/2 objectNames and label-equal accessible names for
        # the unsaved prompt, open-failure modal and empty-workspace guidance.
        qt_add_executable(qt_after_dark_modal_test
            "${mds_tablet_root}/tests/unit/frontend_qt/qt_after_dark_modal_test.cpp")
        target_link_libraries(qt_after_dark_modal_test PRIVATE mikudancestudio_velvet_ui Qt6::Test)
        set_target_properties(qt_after_dark_modal_test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
        add_test(NAME qt_after_dark_modal COMMAND qt_after_dark_modal_test)
        set_tests_properties(qt_after_dark_modal PROPERTIES
            LABELS "frontend_qt;velvet;tablet;input" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # W-468: AfterDarkMenu single-active popup + re-entrant open/exec guard
        # (rapid repeated ellipsis taps used to stack menus/nested event loops).
        qt_add_executable(qt_after_dark_menu_test
            "${mds_tablet_root}/tests/unit/frontend_qt/qt_after_dark_menu_test.cpp")
        target_link_libraries(qt_after_dark_menu_test PRIVATE mikudancestudio_velvet_ui Qt6::Test)
        set_target_properties(qt_after_dark_menu_test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
        add_test(NAME qt_after_dark_menu COMMAND qt_after_dark_menu_test)
        set_tests_properties(qt_after_dark_menu PROPERTIES
            LABELS "frontend_qt;velvet;tablet;input" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        # W-538: AfterDarkModal Android BACK closes the active modal (qApp event
        # filter, visible+activeModal only) and the Velvet shell rejects owned
        # modal dialogs / clears focus before StartScreen teardown.
        qt_add_executable(qt_velvet_modal_back_test
            "${mds_tablet_root}/tests/unit/frontend_qt/qt_velvet_modal_back_test.cpp")
        target_link_libraries(qt_velvet_modal_back_test PRIVATE mikudancestudio_velvet_ui Qt6::Test)
        set_target_properties(qt_velvet_modal_back_test PROPERTIES
            CXX_STANDARD 17
            CXX_STANDARD_REQUIRED ON)
        add_test(NAME qt_velvet_modal_back COMMAND qt_velvet_modal_back_test)
        set_tests_properties(qt_velvet_modal_back PROPERTIES
            LABELS "frontend_qt;velvet;tablet;input" TIMEOUT 120
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
endfunction()
