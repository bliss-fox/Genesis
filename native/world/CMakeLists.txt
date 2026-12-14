cmake_minimum_required(VERSION 3.24)
project(world_release LANGUAGES CXX)

set(WORLD_DEPS "" CACHE PATH "Directory prepared by scripts/build_world.ps1")
set(sdk "${WORLD_DEPS}/Library")
set(chrono_build "${WORLD_DEPS}/chrono-build")
add_library(Eigen3::Eigen INTERFACE IMPORTED)
target_include_directories(Eigen3::Eigen INTERFACE "${WORLD_DEPS}/eigen-3.4.0")
target_compile_definitions(Eigen3::Eigen INTERFACE EIGEN_DONT_PARALLELIZE)
include("${chrono_build}/cmake/ChronoTargets.cmake")

set(occt TKernel TKMath TKG2d TKG3d TKGeomBase TKBRep TKGeomAlgo TKTopAlgo TKPrim TKBO TKShHealing)
add_library(world SHARED src/geometry.cpp src/dynamics.cpp src/experiment.cpp src/trajectory.cpp)
target_compile_features(world PUBLIC cxx_std_20)
target_include_directories(world PUBLIC include)
target_include_directories(world SYSTEM PUBLIC "${sdk}/include" PRIVATE "${sdk}/include/opencascade")
target_link_directories(world PRIVATE "${sdk}/lib")
target_link_libraries(world PRIVATE Chrono::Chrono_core ${occt} bcrypt)
target_compile_options(world PRIVATE /utf-8)

add_executable(world_release src/main.cpp)
target_compile_options(world_release PRIVATE /utf-8)
target_link_libraries(world_release PRIVATE world delayimp)
# Allow the CLI to issue a JSON diagnostic if the native runtime is missing.
target_link_options(world_release PRIVATE /DELAYLOAD:world.dll)

set(runtime "$<TARGET_FILE:Chrono::Chrono_core>")
foreach(module IN LISTS occt)
    list(APPEND runtime "${sdk}/bin/${module}.dll")
endforeach()
add_custom_target(world_runtime ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${runtime} "$<TARGET_FILE_DIR:world_release>"
    VERBATIM)
