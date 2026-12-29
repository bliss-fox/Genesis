cmake_minimum_required(VERSION 3.24)
project(Genesis LANGUAGES CXX)

set(repo "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(world "${repo}/build/world")
set(deps "${repo}/build/viewer-deps")
set(wicked "${deps}/wicked")
set(imgui_dir "${deps}/imgui")
set(implot_dir "${deps}/implot")
set(out "${repo}/build/world_viewer")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${out}")

# MIT Dear ImGui (docking) + MIT ImPlot compiled cleanly as an external static library.
add_library(genesis_imgui STATIC
    "${imgui_dir}/imgui.cpp"
    "${imgui_dir}/imgui_draw.cpp"
    "${imgui_dir}/imgui_tables.cpp"
    "${imgui_dir}/imgui_widgets.cpp"
    "${imgui_dir}/backends/imgui_impl_win32.cpp"
    "${imgui_dir}/misc/cpp/imgui_stdlib.cpp"
    "${implot_dir}/implot.cpp"
    "${implot_dir}/implot_items.cpp")
target_compile_features(genesis_imgui PUBLIC cxx_std_20)
target_compile_options(genesis_imgui PRIVATE /utf-8 /W0 /permissive-)
target_compile_definitions(genesis_imgui PUBLIC UNICODE _UNICODE NOMINMAX)
target_include_directories(genesis_imgui SYSTEM PUBLIC "${imgui_dir}" "${implot_dir}")

file(GLOB sources CONFIGURE_DEPENDS "*.cpp")
add_executable(Genesis WIN32 ${sources})
target_compile_features(Genesis PRIVATE cxx_std_20)
target_compile_options(Genesis PRIVATE /utf-8 /W4 /bigobj /arch:AVX /permissive- /external:anglebrackets /external:W0)
target_compile_definitions(Genesis PRIVATE UNICODE _UNICODE NOMINMAX WICKED_CMAKE_BUILD)
target_include_directories(Genesis PRIVATE "${repo}/native/world/include" "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(Genesis SYSTEM PRIVATE
    "${repo}/build/world-deps/Library/include" "${wicked}/WickedEngine")
target_link_libraries(Genesis PRIVATE
    genesis_imgui
    "${wicked}/BUILD/x64/Release/WickedEngine_Windows.lib"
    "${world}/world.lib" delayimp winmm shell32 dxgi imm32 bcrypt comdlg32 winhttp advapi32 crypt32 ole32)
target_link_options(Genesis PRIVATE /DELAYLOAD:world.dll)

# Run the same wrapping, hit testing and label placement without a GPU or a window.
add_executable(viewer_labels_contract tests/labels_contract.cpp ui_labels.cpp)
target_compile_options(viewer_labels_contract PRIVATE /utf-8 /W4 /permissive- /external:anglebrackets /external:W0)
target_include_directories(viewer_labels_contract PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(viewer_labels_contract PRIVATE genesis_imgui)

# Exercise the same worker, immutable views, cached readings and replay cursor as DX12.
add_executable(viewer_handoff_contract tests/handoff_panel_contract.cpp handoff_panel.cpp)
target_compile_features(viewer_handoff_contract PRIVATE cxx_std_20)
target_compile_options(viewer_handoff_contract PRIVATE /utf-8 /W4 /permissive- /external:anglebrackets /external:W0)
target_include_directories(viewer_handoff_contract PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${repo}/native/world/include")
target_include_directories(viewer_handoff_contract SYSTEM PRIVATE "${repo}/build/world-deps/Library/include")
target_link_libraries(viewer_handoff_contract PRIVATE "${world}/world.lib")

# Exercise native input, undo, measurement, cancellation and isolated comparisons.
add_executable(viewer_linkage_contract tests/linkage_panel_contract.cpp linkage_panel.cpp linkage_revisit.cpp
    ui_linkage_canvas.cpp linkage_solids.cpp ui_linkage_solids.cpp ui_linkage_window.cpp)
target_compile_features(viewer_linkage_contract PRIVATE cxx_std_20)
target_compile_options(viewer_linkage_contract PRIVATE /utf-8 /W4 /permissive- /external:anglebrackets /external:W0)
target_include_directories(viewer_linkage_contract PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${repo}/native/world/include")
target_include_directories(viewer_linkage_contract SYSTEM PRIVATE "${repo}/build/world-deps/Library/include")
target_link_libraries(viewer_linkage_contract PRIVATE genesis_imgui "${world}/world.lib")

# Same station worker, question form, sample navigation and branch controls as the desktop.
add_executable(viewer_station_contract tests/station_panel_contract.cpp station_panel.cpp
    station_examples.cpp station_question.cpp linkage_solids.cpp)
target_compile_features(viewer_station_contract PRIVATE cxx_std_20)
target_compile_options(viewer_station_contract PRIVATE /utf-8 /W4 /permissive- /external:anglebrackets /external:W0)
target_include_directories(viewer_station_contract PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${repo}/native/world/include")
target_include_directories(viewer_station_contract SYSTEM PRIVATE "${repo}/build/world-deps/Library/include")
target_link_libraries(viewer_station_contract PRIVATE genesis_imgui "${world}/world.lib")

# Stage 4 headless contract verifying DPAPI/WinCred encrypted secret store, redaction,
# canonical endpoint binding, and OpenAI Chat Completions / Responses payload parsing.
add_executable(world_ai_security_contract
    tests/ai_security_contract.cpp
    ai_config.cpp
    ai_secret.cpp
    ai_provider.cpp)
target_compile_features(world_ai_security_contract PRIVATE cxx_std_20)
target_compile_options(world_ai_security_contract PRIVATE /utf-8 /W4 /permissive- /external:anglebrackets /external:W0)
target_compile_definitions(world_ai_security_contract PRIVATE UNICODE _UNICODE NOMINMAX)
target_include_directories(world_ai_security_contract PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(world_ai_security_contract SYSTEM PRIVATE "${repo}/build/world-deps/Library/include")
target_link_libraries(world_ai_security_contract PRIVATE bcrypt advapi32 crypt32 winhttp)

# Fail the build if an expected runtime is absent. Emit the same inventory
# into the executable for precise diagnostics before DLL / shader loading.
set(modules world Chrono_core
    TKernel TKMath TKG2d TKG3d TKGeomBase TKBRep TKGeomAlgo TKTopAlgo
    TKPrim TKBO TKBool TKFillet TKShHealing TKMesh
    TKCDF TKLCAF TKCAF TKService TKV3d TKVCAF TKHLR
    TKXCAF TKDE TKXSBase TKDESTEP TKDESTL TKRWMesh TKDEGLTF)
set(extra_dlls
    deflate.dll FreeImage.dll freetype.dll Iex.dll IlmThread.dll Imath.dll
    jpeg8.dll lcms2.dll Lerc.dll liblzma.dll libpng16.dll libsharpyuv.dll
    libwebp.dll libwebpmux.dll OpenEXR.dll OpenEXRCore.dll openjp2.dll
    openjph.dll raw.dll tiff.dll zlib.dll zstd.dll)
foreach(module IN LISTS modules)
    configure_file("${world}/${module}.dll" "${out}/${module}.dll" COPYONLY)
    string(APPEND manifest "{\"${module}.dll\", 0},\n")
endforeach()
foreach(extra_dll IN LISTS extra_dlls)
    configure_file("${world}/${extra_dll}" "${out}/${extra_dll}" COPYONLY)
    string(APPEND manifest "{\"${extra_dll}\", 0},\n")
endforeach()
file(GLOB_RECURSE shaders RELATIVE "${wicked}/WickedEngine"
    "${wicked}/WickedEngine/shaders/hlsl6/*.cso")
list(LENGTH shaders shader_count)
if(NOT shader_count EQUAL 400)
    message(FATAL_ERROR "Wicked 0.72.156 needs 400 DX12 shaders, found ${shader_count}")
endif()
foreach(shader IN LISTS shaders)
    set(src "${wicked}/WickedEngine/${shader}")
    file(SIZE "${src}" size)
    if(size EQUAL 0)
        message(FATAL_ERROR "Empty shader ${src}")
    endif()
    configure_file("${src}" "${out}/${shader}" COPYONLY)
    string(APPEND manifest "{\"${shader}\", ${size}},\n")
endforeach()
set(cjk_font "NotoSansCJKsc-Regular.otf")
file(SIZE "${deps}/${cjk_font}" cjk_font_size)
configure_file("${deps}/${cjk_font}" "${out}/fonts/${cjk_font}" COPYONLY)
string(APPEND manifest "{\"fonts/${cjk_font}\", ${cjk_font_size}},\n")
file(CONFIGURE OUTPUT runtime_files.inc CONTENT "${manifest}")
configure_file(cases/start.json "${out}/start.json" COPYONLY)
foreach(device IN ITEMS source-a source-b source-k target target-relative card changes
        creators/Amber creators/Fern creators/Iris creators/Pearl creators/Elm creators/Jade
        creators/Mica creators/Opal creators/Noon creators/Noon-clock creators/Dusk
        creators/Lake creators/Lake-clock creators/Blue creators/Blue-clock creators/Blue-entry
        creators/Blue-complete creators/Jade-99 creators/Mica-S7 creators/Blue-print
        extract/S2-R1 extract/S3-R3 extract/bench extract/S2.selection extract/R1.selection
        extract/S3.selection extract/R3.selection extract/J1 extract/J5 extract/orders
        extract/M1-U2 extract/U2.selection extract/M2-free extract/M0-free)
    configure_file("${repo}/native/world/examples/station/${device}.json"
                   "${out}/examples/station/${device}.json" COPYONLY)
endforeach()
foreach(example IN ITEMS linkage-ink linkage-start linkage-branch linkage-measure linkage-probe linkage-stroke linkage-slide
        linkage-relay linkage-route linkage-quick linkage-echo linkage-window linkage-next linkage-bored
        linkage-swing linkage-swing-revised linkage-swing-window ask-swing-picked
        handoff-gripper handoff-pusher handoff-spring handoff-carriage handoff-gate handoff-trim
        handoff-short handoff-short-tolerance handoff-catch handoff-catch-early handoff-catch-questions handoff-catch-plan
        handoff-questions handoff-release-questions handoff-beams handoff-instrument handoff-plan handoff-stress handoff-release
        handoff-tolerance handoff-pusher-tolerance handoff-trim-tolerance handoff-carriage-tolerance handoff-gate-tolerance)
    configure_file("${repo}/native/world/examples/${example}.json" "${out}/examples/${example}.json" COPYONLY)
endforeach()
configure_file("${wicked}/LICENSE.txt" "${out}/licenses/WickedEngine.txt" COPYONLY)
configure_file("${wicked}/third_party_software.txt" "${out}/licenses/third_party_software.txt" COPYONLY)
configure_file("${imgui_dir}/LICENSE.txt" "${out}/licenses/ImGui.txt" COPYONLY)
configure_file("${implot_dir}/LICENSE" "${out}/licenses/ImPlot.txt" COPYONLY)
configure_file("${repo}/build/world-deps/chrono-src/LICENSE" "${out}/licenses/Chrono.txt" COPYONLY)
configure_file("${repo}/build/world-deps/eigen-3.4.0/COPYING.MPL2" "${out}/licenses/Eigen.txt" COPYONLY)
configure_file("${deps}/info/licenses/LICENSE_LGPL_21.txt" "${out}/licenses/OCCT.txt" COPYONLY)
configure_file("${deps}/info/licenses/LICENSE.MIT" "${out}/licenses/nlohmann.txt" COPYONLY)
configure_file("${deps}/NotoSansCJK-OFL.txt" "${out}/licenses/NotoSansCJK-OFL.txt" COPYONLY)
