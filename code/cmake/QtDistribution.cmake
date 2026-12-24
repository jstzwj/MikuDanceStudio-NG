# Called from mds_add_qt_editor, after the application target exists.
include(GNUInstallDirs)
set(MDS_DIST_DIR "${root}/../out/dist" CACHE PATH "Deployed editor including Qt and renderer runtimes")
set(MDS_DIST_ARCHIVE_DIR "${root}/../out/releases" CACHE PATH "Packaged editor archives and checksums")
file(STRINGS "${root}/../VERSION" mds_product_version LIMIT_COUNT 1)
target_compile_definitions(MikuDanceStudioNG PRIVATE MDS_PRODUCT_VERSION="${mds_product_version}")
target_compile_definitions(mikudancestudio_frontend_qt PUBLIC MDS_PRODUCT_VERSION="${mds_product_version}")
set_target_properties(MikuDanceStudioNG PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.jstzwj.MikuDanceStudioNG"
    MACOSX_BUNDLE_BUNDLE_NAME "MikuDanceStudio-NG"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${mds_product_version}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${mds_product_version}")
# Build the editor straight into the runnable portable directory. A plain
# build then launches next to the already-deployed Qt and media runtimes
# instead of producing an executable in the CMake binary tree that cannot find
# its DLLs. macOS keeps the bundle in the build tree; `dist` assembles the .app.
if(WIN32 OR (UNIX AND NOT APPLE))
    set_target_properties(MikuDanceStudioNG PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${MDS_DIST_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${MDS_DIST_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${MDS_DIST_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${MDS_DIST_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${MDS_DIST_DIR}")
endif()
if(UNIX AND NOT APPLE)
    # The Linux build links the editor directly into MDS_DIST_DIR, which
    # creates the distribution directory before `package_editor.py` runs.
    # Mark that build-owned directory so the `dist` target may replace it,
    # mirroring the Windows windeployqt POST_BUILD marker below. Do not claim
    # an already-existing unmarked directory: package_editor.py must keep
    # refusing arbitrary user directories and symlinks.
    if(NOT EXISTS "${MDS_DIST_DIR}" OR EXISTS "${MDS_DIST_DIR}/.mds-dist")
        add_custom_command(TARGET MikuDanceStudioNG POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${MDS_DIST_DIR}"
            COMMAND "${CMAKE_COMMAND}" -E touch "${MDS_DIST_DIR}/.mds-dist"
            COMMENT "Mark the in-place editor output as distribution-owned"
            VERBATIM)
    endif()
endif()
if(WIN32 AND NOT CMAKE_CROSSCOMPILING)
    get_target_property(mds_deploy_qmake Qt6::qmake IMPORTED_LOCATION)
    if(NOT mds_deploy_qmake)
        get_target_property(mds_deploy_qmake Qt6::qmake IMPORTED_LOCATION_RELEASE)
    endif()
    get_filename_component(mds_qt_bin "${mds_deploy_qmake}" DIRECTORY)
    find_program(MDS_WINDEPLOYQT_EXECUTABLE NAMES windeployqt HINTS "${mds_qt_bin}")
    if(MDS_WINDEPLOYQT_EXECUTABLE)
        # A build must leave a launchable directory, not just an executable that
        # cannot find its Qt DLLs. The full `dist` target still owns archives.
        add_custom_command(TARGET MikuDanceStudioNG POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${MDS_DIST_DIR}"
            COMMAND "${CMAKE_COMMAND}" -E touch "${MDS_DIST_DIR}/.mds-dist"
            COMMAND "${MDS_WINDEPLOYQT_EXECUTABLE}"
                --release --no-compiler-runtime --no-opengl-sw --no-system-d3d-compiler
                --dir "${MDS_DIST_DIR}" "$<TARGET_FILE:MikuDanceStudioNG>"
            COMMENT "Deploy Qt runtime beside the editor in out/dist"
            VERBATIM)
    endif()
endif()
if(WIN32)
    set(CMAKE_INSTALL_BINDIR ".")
    set(CMAKE_INSTALL_LIBDIR ".")
    # Resolve the toolchain's redistributables at configure time, including when
    # the dist target runs outside a Visual Studio developer shell.
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION ".")
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT Runtime)
    include(InstallRequiredSystemLibraries)
elseif(APPLE)
    set_target_properties(MikuDanceStudioNG PROPERTIES INSTALL_RPATH "@executable_path/../Frameworks")
    if(MDS_RELEASE_SYMBOLS)
        file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/editor-symbol-binary-$<CONFIG>.txt"
            CONTENT "$<TARGET_FILE:MikuDanceStudioNG>")
    endif()
else()
    set(CMAKE_INSTALL_LIBDIR "lib")
    set_target_properties(MikuDanceStudioNG PROPERTIES INSTALL_RPATH "$ORIGIN/../lib")
endif()
install(TARGETS MikuDanceStudioNG
    BUNDLE DESTINATION . COMPONENT Runtime
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT Runtime)
if(APPLE)
    set(mds_assets_dir "MikuDanceStudioNG.app/Contents/Resources/assets")
else()
    set(mds_assets_dir "${CMAKE_INSTALL_BINDIR}/assets")
endif()
install(DIRECTORY "${root}/../res/assets/" DESTINATION "${mds_assets_dir}" COMPONENT Runtime)
install(DIRECTORY "${root}/../res/effects/editor/" DESTINATION "${mds_assets_dir}/effects" COMPONENT Runtime)
if(APPLE)
    set(mds_fonts_dir "MikuDanceStudioNG.app/Contents/Resources/fonts")
else()
    set(mds_fonts_dir "${CMAKE_INSTALL_BINDIR}/fonts")
endif()
install(FILES "${MDS_EDITOR_FONT_FILE}" DESTINATION "${mds_fonts_dir}" RENAME NotoSansCJK-Regular.ttc COMPONENT Runtime)
install(FILES "${root}/../res/fonts/NotoSansCJK-OFL.txt" "${root}/../res/fonts/README.md"
    DESTINATION res/licenses/NotoSansCJK COMPONENT Runtime)
install(FILES "${root}/../LICENSE" DESTINATION licenses COMPONENT Runtime)
if(APPLE)
    set(mds_translations_dir "MikuDanceStudioNG.app/Contents/Resources/translations")
else()
    set(mds_translations_dir "${CMAKE_INSTALL_BINDIR}/translations")
endif()
install(FILES ${mds_qm_files} DESTINATION "${mds_translations_dir}" COMPONENT Runtime)
install(FILES "${root}/../res/licenses/CORTAO/LICENSE" DESTINATION res/licenses/CORTAO COMPONENT Runtime)
install(FILES "${root}/recipes/bullet275/LICENSE.txt" DESTINATION res/licenses/Bullet COMPONENT Runtime)
install(FILES "${root}/../docs/process/DISTRIBUTION.md" DESTINATION . COMPONENT Runtime)
install(FILES "${root}/../VERSION" "${root}/../README.md" "${root}/../README.zh-CN.md" "${root}/../README.ja.md"
    DESTINATION . COMPONENT Runtime)
set(deploy_args)
if(WIN32)
    # Keep the compiler runtime beside the application, not a prerequisite installer.
    set(deploy_args DEPLOY_TOOL_OPTIONS --release --no-compiler-runtime --no-opengl-sw --no-system-d3d-compiler)
endif()
qt6_generate_deploy_app_script(TARGET MikuDanceStudioNG OUTPUT_SCRIPT deploy_script ${deploy_args})
install(CODE "set(QT_DEPLOY_BIN_DIR \"${CMAKE_INSTALL_BINDIR}\")
set(QT_DEPLOY_LIB_DIR \"${CMAKE_INSTALL_LIBDIR}\")" COMPONENT Runtime)
install(SCRIPT "${deploy_script}" COMPONENT Runtime)
get_target_property(mds_qmake Qt6::qmake IMPORTED_LOCATION)
if(NOT mds_qmake)
    get_target_property(mds_qmake Qt6::qmake IMPORTED_LOCATION_RELEASE)
endif()
set(MDS_MOLTENVK_LIBRARY "" CACHE FILEPATH "MoltenVK dylib to include in the macOS distribution")
set(MDS_DXC_RUNTIME_DIR "" CACHE PATH "Pinned DXC distribution (defaults to the configured compiler's parent)")
set(MDS_RELEASE_TAG "" CACHE STRING "Exact version tag for a clean, tagged release; empty for development packages")
if(BUILD_TESTING)
    add_test(NAME release_contract COMMAND "${Python3_EXECUTABLE}" "${root}/tests/scripts/test_release_contract.py")
    set_tests_properties(release_contract PROPERTIES LABELS "release;portable;headless;p4" TIMEOUT 30)
endif()
set(mds_dist_metal false)
if(MIKUDANCESTUDIO_RHI_METAL)
    set(mds_dist_metal true)
    FetchContent_GetProperties(spirv_cross SOURCE_DIR mds_spirv_cross_source)
    install(FILES "${mds_spirv_cross_source}/LICENSE" DESTINATION res/licenses/SPIRV-Cross COMPONENT Runtime)
endif()
set(mds_dist_vulkan false)
if(MIKUDANCESTUDIO_RHI_VULKAN)
    set(mds_dist_vulkan true)
endif()
configure_file("${root}/cmake/qt-dist-config.json.in" "${CMAKE_BINARY_DIR}/qt-dist-config.json" @ONLY)
add_custom_target(dist
    COMMAND "${Python3_EXECUTABLE}" "${root}/tools/release/package_editor.py"
        --build "${CMAKE_BINARY_DIR}" --config "$<CONFIG>" --cmake "${CMAKE_COMMAND}"
    DEPENDS MikuDanceStudioNG
    COMMENT "Deploy Qt, renderer runtimes and assets; create dist and its archive"
    VERBATIM)
