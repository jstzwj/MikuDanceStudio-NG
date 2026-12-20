# Velvet Stage UI: first Qt landing of the web prototype.
#
# Separate static library + capture test so the classic editor path stays
# untouched. The capture test renders every state with real Qt widgets and
# writes PNGs under <build>/velvet-ui/ for review.
function(mds_add_velvet_ui)
    get_filename_component(root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)

    add_library(mikudancestudio_velvet_ui STATIC
        "${root}/src/frontend_qt/velvet/velvet_widgets.cpp")

    target_include_directories(mikudancestudio_velvet_ui PUBLIC
        "${root}/src/frontend_qt")
    target_link_libraries(mikudancestudio_velvet_ui PUBLIC
        Qt6::Widgets
        Qt6::Gui)
    set_target_properties(mikudancestudio_velvet_ui PROPERTIES
        CXX_STANDARD 17
        CXX_STANDARD_REQUIRED ON)

    add_executable(velvet_ui_capture_test
        "${root}/tests/unit/frontend_qt/velvet_ui_capture_test.cpp")
    target_link_libraries(velvet_ui_capture_test PRIVATE mikudancestudio_velvet_ui)
    add_test(NAME velvet_ui_capture COMMAND velvet_ui_capture_test)
    set_tests_properties(velvet_ui_capture PROPERTIES
        LABELS "frontend_qt;velvet" TIMEOUT 120)

    # Clickable preview: a real window to inspect the landing by hand.
    add_executable(velvet_ui_preview
        "${root}/src/frontend_qt/velvet/velvet_ui_preview.cpp")
    target_link_libraries(velvet_ui_preview PRIVATE mikudancestudio_velvet_ui)

    # Editor takeover: only wired when the Qt editor target exists.
    if(TARGET mikudancestudio_frontend_qt)
        target_sources(mikudancestudio_frontend_qt PRIVATE
            "${root}/src/frontend_qt/velvet_mode.cpp"
            "${root}/src/frontend_qt/velvet_probe.cpp"
            "${root}/src/frontend_qt/velvet_export.cpp"
            "${root}/src/frontend_qt/command_palette.cpp")
        target_link_libraries(mikudancestudio_frontend_qt PRIVATE mikudancestudio_velvet_ui)


        # Takes over the real EditorWindow offscreen: dock dispatch, tutorial
        # gating, coach mask, classic round trip and settings persistence.
        qt_add_executable(qt_velvet_mode_test
            "${root}/tests/unit/frontend_qt/qt_velvet_mode_test.cpp")
        target_link_libraries(qt_velvet_mode_test PRIVATE mikudancestudio_frontend_qt Qt6::Test)
        add_test(NAME qt_velvet_mode COMMAND qt_velvet_mode_test -platform offscreen
            "${root}/../res/assets" "${root}/tests/data/p4_composite/scene.pmx")
        set_tests_properties(qt_velvet_mode PROPERTIES
            LABELS "frontend_qt;velvet" TIMEOUT 180)
    endif()
endfunction()
