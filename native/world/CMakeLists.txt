cmake_minimum_required(VERSION 3.24)
project(world_release LANGUAGES CXX)

set(WORLD_DEPS "" CACHE PATH "Directory prepared by scripts/build_world.ps1")
set(sdk "${WORLD_DEPS}/Library")
set(chrono_build "${WORLD_DEPS}/chrono-build")
add_library(Eigen3::Eigen INTERFACE IMPORTED)
target_include_directories(Eigen3::Eigen INTERFACE "${WORLD_DEPS}/eigen-3.4.0")
target_compile_definitions(Eigen3::Eigen INTERFACE EIGEN_DONT_PARALLELIZE)
include("${chrono_build}/cmake/ChronoTargets.cmake")

set(world_warn_flags /utf-8 /W4 /permissive- /external:anglebrackets /external:W0)
set(occt
    TKernel TKMath TKG2d TKG3d TKGeomBase TKBRep TKGeomAlgo TKTopAlgo
    TKPrim TKBO TKBool TKFillet TKShHealing TKMesh
    TKCDF TKLCAF TKCAF TKService TKV3d TKVCAF TKHLR
    TKXCAF TKDE TKXSBase TKDESTEP TKDESTL TKRWMesh TKDEGLTF)
set(occt_extra_runtime_dlls
    deflate.dll FreeImage.dll freetype.dll Iex.dll IlmThread.dll Imath.dll
    jpeg8.dll lcms2.dll Lerc.dll liblzma.dll libpng16.dll libsharpyuv.dll
    libwebp.dll libwebpmux.dll OpenEXR.dll OpenEXRCore.dll openjp2.dll
    openjph.dll raw.dll tiff.dll zlib.dll zstd.dll)
add_library(world SHARED
    src/geometry.cpp src/cad_io.cpp src/cad_interference.cpp src/connections.cpp src/dynamics.cpp src/dynamics_3d.cpp
    src/trajectory.cpp src/automation.cpp src/ai_advisor.cpp src/linkage.cpp src/linkage_probe.cpp
    src/linkage_stroke.cpp src/linkage_pen.cpp src/linkage_review.cpp src/linkage_route.cpp src/linkage_window.cpp
    src/handoff.cpp src/handoff_plan.cpp src/handoff_review.cpp src/handoff_beam.cpp
    src/station_extract.cpp src/station_compose.cpp src/station_read.cpp
    src/station_optics.cpp src/station_clock.cpp src/station_session.cpp
    src/strict_json.cpp src/design_parse.cpp src/bom.cpp src/drive_load.cpp src/view.cpp
    src/experiment.cpp src/history.cpp src/history_connections.cpp src/work_archive.cpp)
target_compile_features(world PUBLIC cxx_std_20)
target_include_directories(world PUBLIC include)
target_include_directories(world SYSTEM PUBLIC "${sdk}/include" PRIVATE "${sdk}/include/opencascade")
target_link_directories(world PRIVATE "${sdk}/lib")
target_link_libraries(world PRIVATE Chrono::Chrono_core ${occt} bcrypt icu)
target_compile_options(world PRIVATE ${world_warn_flags})

add_executable(world_release src/main.cpp)
target_compile_options(world_release PRIVATE ${world_warn_flags})
target_link_libraries(world_release PRIVATE world delayimp)
# Allow the CLI to issue a JSON diagnostic if the native runtime is missing.
target_link_options(world_release PRIVATE /DELAYLOAD:world.dll)

foreach(contract_target IN ITEMS
    world_view_contract:tests/view_contract.cpp
    world_history_contract:tests/history_contract.cpp
    world_creation_contract:tests/creation_contract.cpp
    world_m23_contract:tests/m23_contract.cpp
    world_m24_contract:tests/m24_contract.cpp
    world_m25_contract:tests/m25_contract.cpp
    world_m26_contract:tests/m26_contract.cpp
    world_handoff_contract:tests/handoff_contract.cpp
    world_trial_contract:tests/trial_contract.cpp)
    string(REPLACE ":" ";" pair "${contract_target}")
    list(GET pair 0 tgt)
    list(GET pair 1 src)
    add_executable(${tgt} ${src})
    target_compile_options(${tgt} PRIVATE ${world_warn_flags})
    target_link_libraries(${tgt} PRIVATE world)
endforeach()

set(runtime "$<TARGET_FILE:Chrono::Chrono_core>")
set(runtime_files "\"world.dll\", \"$<TARGET_FILE_NAME:Chrono::Chrono_core>\",\n")
foreach(module IN LISTS occt)
    if(NOT EXISTS "${sdk}/bin/${module}.dll" OR NOT EXISTS "${sdk}/lib/${module}.lib")
        message(FATAL_ERROR "Missing OCCT ${module}.dll or ${module}.lib in ${sdk}")
    endif()
    list(APPEND runtime "${sdk}/bin/${module}.dll")
    string(APPEND runtime_files "\"${module}.dll\",\n")
endforeach()
foreach(extra_dll IN LISTS occt_extra_runtime_dlls)
    if(NOT EXISTS "${sdk}/bin/${extra_dll}")
        message(FATAL_ERROR "Missing OCCT runtime dependency ${extra_dll} in ${sdk}/bin (run scripts/build_world.ps1)")
    endif()
    list(APPEND runtime "${sdk}/bin/${extra_dll}")
    string(APPEND runtime_files "\"${extra_dll}\",\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/runtime_files.inc" CONTENT "${runtime_files}")
target_include_directories(world_release PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_custom_target(world_runtime ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${runtime} "$<TARGET_FILE_DIR:world_release>"
    VERBATIM)
