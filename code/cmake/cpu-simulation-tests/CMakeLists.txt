cmake_minimum_required(VERSION 3.21)
project(MikuDanceStudioCpuSimulationTests LANGUAGES CXX)
include(CTest)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(MDS_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
include_directories("${MDS_SOURCE}/tests/support")

# Use exactly the external build definition exported by Conan. Never enter or
# patch the upstream tree's historical CMake projects.
add_subdirectory("${MDS_SOURCE}/recipes/bullet275" "bullet")
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    add_subdirectory("${MDS_SOURCE}/src/math/mmd_compat" "mmd-math")
endif()
add_library(mds_cpu_simulation
    "${MDS_SOURCE}/src/physics/physics_world_state.cpp"
    "${MDS_SOURCE}/src/physics/cpu_scene_simulation.cpp")
target_compile_features(mds_cpu_simulation PUBLIC cxx_std_17)
target_include_directories(mds_cpu_simulation PUBLIC "${MDS_SOURCE}/include")
target_link_libraries(mds_cpu_simulation PUBLIC BULLET275::BULLET275)
if(TARGET mikudancestudio_math)
    target_link_libraries(mds_cpu_simulation PRIVATE mikudancestudio_math)
endif()

include("${MDS_SOURCE}/cmake/SceneRuntime.cmake")
mds_add_scene_runtime(mds_cpu_simulation)

if(BUILD_TESTING)
    if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
        add_executable(physics_floor_oracle_test EXCLUDE_FROM_ALL "${MDS_SOURCE}/tests/unit/physics/physics_floor_oracle_test.cpp")
        target_compile_definitions(physics_floor_oracle_test PRIVATE NOMINMAX)
        target_link_libraries(physics_floor_oracle_test PRIVATE mds_cpu_simulation bcrypt)
    endif()
    # Source paths stay literal: names assembled from loop variables hide a move
    # from code/scripts/check_build_paths.py and only break at generate time.
    add_executable(physics_world_state_test "${MDS_SOURCE}/tests/unit/physics/physics_world_state_test.cpp")
    target_link_libraries(physics_world_state_test PRIVATE mds_cpu_simulation)
    add_test(NAME physics_world_state COMMAND physics_world_state_test)
    set_tests_properties(physics_world_state PROPERTIES LABELS "headless;portable;physics")

    add_executable(cpu_scene_simulation_test "${MDS_SOURCE}/tests/unit/simulation/cpu_scene_simulation_test.cpp")
    target_link_libraries(cpu_scene_simulation_test PRIVATE mds_cpu_simulation)
    add_test(NAME cpu_scene_simulation COMMAND cpu_scene_simulation_test)
    set_tests_properties(cpu_scene_simulation PROPERTIES LABELS "headless;portable;physics")

    add_executable(bullet_allocation_test "${MDS_SOURCE}/tests/unit/physics/bullet_allocation_test.cpp")
    target_link_libraries(bullet_allocation_test PRIVATE BULLET275::BULLET275)
    add_test(NAME bullet_allocation COMMAND bullet_allocation_test)
    set_tests_properties(bullet_allocation PROPERTIES LABELS "headless;portable;physics")

    add_executable(bullet_simulation_test "${MDS_SOURCE}/tests/unit/physics/bullet_simulation_test.cpp")
    target_link_libraries(bullet_simulation_test PRIVATE BULLET275::BULLET275)
    add_test(NAME bullet_simulation COMMAND bullet_simulation_test)
    set_tests_properties(bullet_simulation PROPERTIES LABELS "headless;portable;physics")

    add_test(NAME bullet_upstream_sources COMMAND ${Python3_EXECUTABLE}
        "${MDS_SOURCE}/recipes/bullet275/verify_sources.py")
    set_tests_properties(bullet_upstream_sources PROPERTIES LABELS "headless;portable;physics")
endif()
