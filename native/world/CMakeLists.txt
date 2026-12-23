cmake_minimum_required(VERSION 3.24)
project(world_release LANGUAGES CXX)

set(WORLD_DEPS "" CACHE PATH "Directory prepared by scripts/build_world.ps1")
set(sdk "${WORLD_DEPS}/Library")
set(chrono_build "${WORLD_DEPS}/chrono-build")
add_library(Eigen3::Eigen INTERFACE IMPORTED)
target_include_directories(Eigen3::Eigen INTERFACE "${WORLD_DEPS}/eigen-3.4.0")
target_compile_definitions(Eigen3::Eigen INTERFACE EIGEN_DONT_PARALLELIZE)
include("${chrono_build}/cmake/ChronoTargets.cmake")

set(occt TKernel TKMath TKG2d TKG3d TKGeomBase TKBRep TKGeomAlgo TKTopAlgo TKPrim TKBO TKShHealing TKMesh)
add_library(world SHARED
    src/geometry.cpp src/connections.cpp src/dynamics.cpp src/trajectory.cpp src/comparison.cpp
    src/strict_json.cpp src/design_parse.cpp src/bom.cpp src/drive_load.cpp src/view.cpp
    src/experiment.cpp src/history.cpp src/history_connections.cpp src/work_archive.cpp)
target_compile_features(world PUBLIC cxx_std_20)
target_include_directories(world PUBLIC include)
target_include_directories(world SYSTEM PUBLIC "${sdk}/include" PRIVATE "${sdk}/include/opencascade")
target_link_directories(world PRIVATE "${sdk}/lib")
target_link_libraries(world PRIVATE Chrono::Chrono_core ${occt} bcrypt icu)
target_compile_options(world PRIVATE /utf-8)

add_executable(world_release src/main.cpp)
target_compile_options(world_release PRIVATE /utf-8)
target_link_libraries(world_release PRIVATE world delayimp)
# Allow the CLI to issue a JSON diagnostic if the native runtime is missing.
target_link_options(world_release PRIVATE /DELAYLOAD:world.dll)

add_executable(world_view_contract tests/view_contract.cpp)
target_compile_options(world_view_contract PRIVATE /utf-8)
target_link_libraries(world_view_contract PRIVATE world)

add_executable(world_history_contract tests/history_contract.cpp)
target_compile_options(world_history_contract PRIVATE /utf-8)
target_link_libraries(world_history_contract PRIVATE world)

add_executable(world_creation_contract tests/creation_contract.cpp)
target_compile_options(world_creation_contract PRIVATE /utf-8)
target_link_libraries(world_creation_contract PRIVATE world)

add_executable(world_comparison_contract tests/comparison_contract.cpp)
target_compile_options(world_comparison_contract PRIVATE /utf-8)
target_link_libraries(world_comparison_contract PRIVATE world)

add_executable(world_m23_contract tests/m23_contract.cpp)
target_compile_options(world_m23_contract PRIVATE /utf-8)
target_link_libraries(world_m23_contract PRIVATE world)

add_executable(world_m24_contract tests/m24_contract.cpp)
target_compile_options(world_m24_contract PRIVATE /utf-8)
target_link_libraries(world_m24_contract PRIVATE world)

add_executable(world_m25_contract tests/m25_contract.cpp)
target_compile_options(world_m25_contract PRIVATE /utf-8)
target_link_libraries(world_m25_contract PRIVATE world)

add_executable(world_m26_contract tests/m26_contract.cpp)
target_compile_options(world_m26_contract PRIVATE /utf-8)
target_link_libraries(world_m26_contract PRIVATE world)

set(runtime "$<TARGET_FILE:Chrono::Chrono_core>")
set(runtime_files "\"world.dll\", \"$<TARGET_FILE_NAME:Chrono::Chrono_core>\",\n")
foreach(module IN LISTS occt)
    if(NOT EXISTS "${sdk}/bin/${module}.dll" OR NOT EXISTS "${sdk}/lib/${module}.lib")
        message(FATAL_ERROR "Missing OCCT ${module}.dll or ${module}.lib in ${sdk}")
    endif()
    list(APPEND runtime "${sdk}/bin/${module}.dll")
    string(APPEND runtime_files "\"${module}.dll\",\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/runtime_files.inc" CONTENT "${runtime_files}")
target_include_directories(world_release PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_custom_target(world_runtime ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${runtime} "$<TARGET_FILE_DIR:world_release>"
    VERBATIM)
