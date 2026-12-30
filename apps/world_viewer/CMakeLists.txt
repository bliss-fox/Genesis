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
add_executable(Genesis WIN32 ${sources} tests/maker_gestures.cpp)
target_compile_features(Genesis PRIVATE cxx_std_20)
target_compile_options(Genesis PRIVATE /utf-8 /W4 /bigobj /arch:AVX /permissive- /external:anglebrackets /external:W0)
target_compile_definitions(Genesis PRIVATE UNICODE _UNICODE NOMINMAX WICKED_CMAKE_BUILD)
target_include_directories(Genesis PRIVATE "${repo}/native/world/include" "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(Genesis SYSTEM PRIVATE
    "${repo}/build/world-deps/Library/include" "${wicked}/WickedEngine")
target_link_libraries(Genesis PRIVATE
    genesis_imgui
    "${wicked}/BUILD/x64/Release/WickedEngine_Windows.lib"
    "${world}/world.lib" delayimp winmm shell32 dxgi imm32 bcrypt comdlg32 winhttp advapi32 crypt32 ole32 sapi uuid)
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

add_executable(viewer_maker_contract tests/maker_contract.cpp maker.cpp maker_io.cpp maker_trial.cpp maker_module.cpp maker_replay.cpp)
target_compile_features(viewer_maker_contract PRIVATE cxx_std_20)
target_compile_options(viewer_maker_contract PRIVATE /utf-8 /W4 /bigobj /permissive- /external:anglebrackets /external:W0)
target_include_directories(viewer_maker_contract PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${repo}/native/world/include")
target_include_directories(viewer_maker_contract SYSTEM PRIVATE "${repo}/build/world-deps/Library/include")
target_link_libraries(viewer_maker_contract PRIVATE "${world}/world.lib")

# Exercise native input, undo, measurement, cancellation and isolated comparisons.
add_executable(viewer_linkage_contract tests/linkage_panel_contract.cpp linkage_panel.cpp linkage_revisit.cpp
    ui_linkage_canvas.cpp linkage_solids.cpp ui_linkage_solids.cpp ui_linkage_window.cpp)
target_compile_features(viewer_linkage_contract PRIVATE cxx_std_20)
target_compile_options(viewer_linkage_contract PRIVATE /utf-8 /W4 /permissive- /external:anglebrackets /external:W0)
target_include_directories(viewer_linkage_contract PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${repo}/native/world/include")
target_include_directories(viewer_linkage_contract SYSTEM PRIVATE "${repo}/build/world-deps/Library/include")
target_link_libraries(viewer_linkage_contract PRIVATE genesis_imgui "${world}/world.lib")

add_executable(viewer_studio_contract tests/studio_contract.cpp studio.cpp studio_engine.cpp studio_flywheel.cpp studio_reference.cpp studio_machine_actions.cpp studio_rose.cpp studio_space.cpp studio_turntable.cpp studio_pen_tray.cpp studio_tracing.cpp studio_match.cpp studio_enamel.cpp studio_actions.cpp studio_planner.cpp studio_draft.cpp
    studio_bird.cpp studio_bird_edit.cpp studio_bird_run.cpp tests/bird_contract.cpp
    studio_imprint.cpp studio_ink_actions.cpp studio_shuttle.cpp studio_rocker.cpp studio_slide_actions.cpp studio_rail_events.cpp tests/shuttle_contract.cpp tests/rocker_contract.cpp tests/imprint_contract.cpp tests/flywheel_contract.cpp tests/tracing_contract.cpp
    studio_gallery.cpp studio_notebook.cpp studio_train.cpp studio_train_edit.cpp studio_train_run.cpp studio_pen_pair.cpp tests/pen_pair_contract.cpp tests/train_contract.cpp studio_voice.cpp tests/voice_contract.cpp linkage_panel.cpp linkage_revisit.cpp linkage_solids.cpp
    studio_beat.cpp studio_chronograph.cpp tests/beat_contract.cpp tests/enamel_contract.cpp view_settings.cpp
    tests/multicrank_contract.cpp studio_companion.cpp tests/companion_contract.cpp
    ai_config.cpp ai_provider.cpp ai_http.cpp ai_secret.cpp)
target_compile_features(viewer_studio_contract PRIVATE cxx_std_20)
target_compile_options(viewer_studio_contract PRIVATE /utf-8 /W4 /permissive- /external:anglebrackets /external:W0)
target_include_directories(viewer_studio_contract PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${repo}/native/world/include" "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(viewer_studio_contract SYSTEM PRIVATE "${repo}/build/world-deps/Library/include" "${wicked}/WickedEngine/Utility")
target_link_libraries(viewer_studio_contract PRIVATE genesis_imgui "${world}/world.lib" bcrypt advapi32 crypt32 winhttp winmm ole32 sapi uuid)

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
# build_viewer.ps1 compiles these in the output tree, separate from the
# engine shaders. Include both in the native and portable runtime inventory.
foreach(ui_shader IN ITEMS imgui_vs imgui_ps)
    set(shader "shaders/hlsl6/${ui_shader}.cso")
    file(SIZE "${out}/${shader}" size)
    if(size EQUAL 0)
        message(FATAL_ERROR "Empty UI shader ${shader}. Run scripts/build_viewer.ps1.")
    endif()
    string(APPEND manifest "{\"${shader}\", ${size}},\n")
endforeach()
set(cjk_font "NotoSansCJKsc-Regular.otf")
file(SIZE "${deps}/${cjk_font}" cjk_font_size)
configure_file("${deps}/${cjk_font}" "${out}/fonts/${cjk_font}" COPYONLY)
string(APPEND manifest "{\"fonts/${cjk_font}\", ${cjk_font_size}},\n")
file(CONFIGURE OUTPUT runtime_files.inc CONTENT "${manifest}")
configure_file(cases/start.json "${out}/start.json" COPYONLY)
foreach(practice IN ITEMS suspension.maker.json friction.maker.json hanger.module.json candy-window.maker.json)
    configure_file("cases/maker/${practice}" "${out}/practice/${practice}" COPYONLY)
endforeach()
configure_file(cases/train-twin-fan.json "${out}/examples/train-twin-fan.json" COPYONLY)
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
        linkage-swing linkage-swing-revised linkage-swing-window ask-swing-picked ask-pendulum ask-double-pen engine-single
        handoff-gripper handoff-pusher handoff-spring handoff-carriage handoff-gate handoff-trim
        handoff-short handoff-short-tolerance handoff-catch handoff-catch-early handoff-catch-questions handoff-catch-plan
        handoff-questions handoff-release-questions handoff-beams handoff-instrument handoff-plan handoff-stress handoff-release
        handoff-tolerance handoff-pusher-tolerance handoff-trim-tolerance handoff-carriage-tolerance handoff-gate-tolerance)
    configure_file("${repo}/native/world/examples/${example}.json" "${out}/examples/${example}.json" COPYONLY)
endforeach()
# The workshop fixtures match this exact assembly. Its editable CLI input
# remains the sole source of the geometry, controller and load.
file(READ "${repo}/native/world/examples/engine-single.json" engine_json)
file(CONFIGURE OUTPUT engine_single.inc CONTENT "R\"engine(${engine_json})engine\"")
set(rose_spec "${repo}/native/world/examples/rose-planet.json")
file(READ "${rose_spec}" rose_json)
file(CONFIGURE OUTPUT rose_planet.inc CONTENT "R\"rose(${rose_json})rose\"")
configure_file("${rose_spec}" "${out}/examples/rose-planet.json" COPYONLY)
foreach(asset IN ITEMS machine_shop_02_2k.hdr wood_table_worn_diff_2k.jpg
        wood_table_worn_arm_2k.jpg wood_table_worn_nor_gl_2k.jpg link_click.wav valve.wav CREDITS.md)
    configure_file("materials/${asset}" "${out}/materials/${asset}" COPYONLY)
endforeach()
foreach(piece IN ITEMS quill wreath)
    foreach(file IN ITEMS Folio.json Enamel.png)
        configure_file("materials/enamel/${piece}/${file}" "${out}/materials/enamel/${piece}/${file}" COPYONLY)
    endforeach()
endforeach()
foreach(scene IN ITEMS wiper pen pendulum sketch engine rose train bird)
    configure_file("materials/scenes/${scene}.jpg" "${out}/materials/scenes/${scene}.jpg" COPYONLY)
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
