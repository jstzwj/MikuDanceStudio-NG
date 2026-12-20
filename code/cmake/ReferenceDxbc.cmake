# Compile the D3D11 reference path tracer with fxc, or restore a cached blob.
#
# The reference compute shader is a single ~20k-instruction kernel; fxc needs
# minutes to tens of minutes for it. The blob is a pure function of the
# expanded HLSL, the fxc build and the compile flags, so the custom command
# keys a content-addressed cache on exactly those inputs (the hash is part of
# the cache file name). A cache hit restores the blob without invoking fxc.
#
# Invoked in script mode from the reference_dxbc custom command:
#   cmake -DFXC=<fxc.exe> -DSOURCE=<generated .hlsl> -DOUTPUT=<.hpp>
#         -DCACHE=<cache .hpp> -P code/cmake/ReferenceDxbc.cmake

foreach(required IN ITEMS FXC SOURCE OUTPUT CACHE)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "ReferenceDxbc.cmake: missing -D${required}=...")
    endif()
endforeach()

set(fxc_args /nologo /T cs_5_0 /E ReferenceCS /O3 /Vn reference_dxbc)

if(EXISTS "${CACHE}")
    message(STATUS "reference_dxbc: cache hit ${CACHE}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CACHE}" "${OUTPUT}"
        RESULT_VARIABLE copy_result)
    if(copy_result EQUAL 0)
        # Keep the output newer than its dependencies even when the content was
        # already identical, so ninja does not schedule the step again.
        execute_process(COMMAND "${CMAKE_COMMAND}" -E touch "${OUTPUT}")
        return()
    endif()
    message(WARNING "reference_dxbc: cached blob unusable, compiling from source")
endif()

message(STATUS "reference_dxbc: compiling ${SOURCE}")
execute_process(
    COMMAND "${FXC}" ${fxc_args} /Fh "${OUTPUT}" "${SOURCE}"
    RESULT_VARIABLE compile_result)
if(NOT compile_result EQUAL 0)
    message(FATAL_ERROR "reference_dxbc: fxc failed with exit code ${compile_result}")
endif()
if(NOT EXISTS "${OUTPUT}")
    message(FATAL_ERROR "reference_dxbc: fxc reported success but wrote no blob")
endif()

get_filename_component(cache_dir "${CACHE}" DIRECTORY)
file(MAKE_DIRECTORY "${cache_dir}")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${OUTPUT}" "${CACHE}"
    RESULT_VARIABLE store_result)
if(NOT store_result EQUAL 0)
    message(WARNING "reference_dxbc: could not store ${CACHE} (the build still works)")
else()
    message(STATUS "reference_dxbc: cached ${CACHE}")
endif()
