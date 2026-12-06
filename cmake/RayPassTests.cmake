# Ray-MMD pass tests (S0 test skeleton).
#
# mds_add_ray_test(<name> KIND structure|pixel|ab SOURCES <src...>
#                  [LIBS <lib...>] [TIMEOUT <seconds>] [LABELS <extra...>]
#                  [ENVIRONMENT <var=value;...>])
#
# KIND chooses the label set and the default timeout:
#   structure  Null device, no GPU needed      headless;ray;structure  120 s
#   pixel      real device needed              offscreen;ray;pixel     180 s
#   ab         pass-level DX9 vs RHI compare   offscreen;ray;ab        900 s
#
# Every Ray test returns 77 when its device, model or golden is unavailable.
# SKIP_RETURN_CODE 77 is written together with add_test on purpose: a test
# that forgets to return 77 then fails loudly instead of reporting a false
# green, and a missing skip code cannot silently turn a red run green.
function(mds_add_ray_test name)
    cmake_parse_arguments(ARG "" "KIND;TIMEOUT" "SOURCES;LIBS;LABELS;ENVIRONMENT" ${ARGN})
    if(NOT ARG_KIND)
        message(FATAL_ERROR "mds_add_ray_test(${name}): KIND is required")
    endif()
    if(NOT ARG_SOURCES)
        message(FATAL_ERROR "mds_add_ray_test(${name}): SOURCES is required")
    endif()
    if(ARG_KIND STREQUAL "structure")
        set(labels "headless;ray;structure")
        set(timeout 120)
    elseif(ARG_KIND STREQUAL "pixel")
        set(labels "offscreen;ray;pixel")
        set(timeout 180)
    elseif(ARG_KIND STREQUAL "ab")
        set(labels "offscreen;ray;ab")
        set(timeout 900)
    else()
        message(FATAL_ERROR "mds_add_ray_test(${name}): unknown KIND '${ARG_KIND}'")
    endif()
    if(ARG_TIMEOUT)
        set(timeout ${ARG_TIMEOUT})
    endif()
    if(ARG_LABELS)
        set(labels "${labels};${ARG_LABELS}")
    endif()

    add_executable(${name}_test ${ARG_SOURCES})
    if(ARG_LIBS)
        target_link_libraries(${name}_test PRIVATE ${ARG_LIBS})
    endif()
    add_test(NAME ${name} COMMAND ${name}_test)
    # Keep LABELS in its own call: an intermediate list would expand the
    # semicolons and silently drop every label after the first.
    set_tests_properties(${name} PROPERTIES
        LABELS "${labels}"
        SKIP_RETURN_CODE 77
        TIMEOUT ${timeout})
    if(ARG_ENVIRONMENT)
        set_tests_properties(${name} PROPERTIES ENVIRONMENT "${ARG_ENVIRONMENT}")
    endif()
endfunction()
