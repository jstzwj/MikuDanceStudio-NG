# Keep Ninja's MSVC header dependency tracking working on localized toolchains.
#
# cl.exe writes the localized /showIncludes notice as UTF-8, but CMake's
# compiler probe decodes it with the console output code page (CP936 on a
# Chinese Windows). The generated msvc_deps_prefix becomes mojibake, Ninja
# never recognises the include lines, every object records zero header
# dependencies, and editing a header silently links stale objects with an
# old class layout. Re-read the notice as UTF-8 and override the prefix used
# to generate the build files. See docs/porting/PITFALLS.md section 8.
#
# Include this after project() in a top-level CMakeLists.txt.
if(MSVC AND CMAKE_GENERATOR MATCHES "^Ninja")
    set(MDS_SHOWINCLUDES_DIR "${CMAKE_BINARY_DIR}/CMakeFiles/ShowIncludes")
    file(MAKE_DIRECTORY "${MDS_SHOWINCLUDES_DIR}")
    set(MDS_SHOWINCLUDES_HEADER "${MDS_SHOWINCLUDES_DIR}/foo.h")
    set(MDS_SHOWINCLUDES_SOURCE "${MDS_SHOWINCLUDES_DIR}/main.c")
    get_filename_component(MDS_SHOWINCLUDES_HEADER_NAME "${MDS_SHOWINCLUDES_HEADER}" NAME)
    file(WRITE "${MDS_SHOWINCLUDES_HEADER}" "\n")
    file(WRITE "${MDS_SHOWINCLUDES_SOURCE}"
        "#include \"${MDS_SHOWINCLUDES_HEADER_NAME}\"\nint main(){}\n")
    execute_process(
        COMMAND "${CMAKE_CXX_COMPILER}" /nologo /showIncludes /c "${MDS_SHOWINCLUDES_SOURCE}"
        WORKING_DIRECTORY "${MDS_SHOWINCLUDES_DIR}"
        OUTPUT_VARIABLE MDS_SHOWINCLUDES_OUT
        ERROR_VARIABLE MDS_SHOWINCLUDES_ERR
        RESULT_VARIABLE MDS_SHOWINCLUDES_RESULT
        ENCODING UTF8)
    if(MDS_SHOWINCLUDES_RESULT EQUAL 0 AND
       MDS_SHOWINCLUDES_OUT MATCHES "(^|\n)([^:\n][^:\n]+:[^:\n]*[^: \n][^: \n]:?[ \t]+)([A-Za-z]:\\\\|\\./|\\.\\\\|/)")
        set(CMAKE_CXX_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_2}")
        set(CMAKE_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_2}")
    else()
        message(WARNING
            "Could not read the MSVC /showIncludes prefix as UTF-8; "
            "header dependency tracking may be disabled.")
    endif()
endif()
