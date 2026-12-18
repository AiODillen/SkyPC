add_executable(test_common test_common.cpp)
target_link_libraries(test_common PRIVATE ntr_common)
add_test(NAME common COMMAND test_common)

# Synthetic ARM instructions: switch discovery must keep every case in the native body.
add_executable(test_decode test_decode.cpp)
target_link_libraries(test_decode PRIVATE ntr_recomp)
add_test(NAME decode COMMAND test_decode)

add_executable(generate_after_fixture generate_after_fixture.cpp)
target_link_libraries(generate_after_fixture PRIVATE ntr_recomp)
set(AFTER_FIXTURE ${CMAKE_CURRENT_BINARY_DIR}/after_fixture)
add_custom_command(OUTPUT ${AFTER_FIXTURE}/funcs_000.c ${AFTER_FIXTURE}/func_table.c ${AFTER_FIXTURE}/funcs.h
    COMMAND generate_after_fixture ${AFTER_FIXTURE} DEPENDS generate_after_fixture VERBATIM)
add_executable(test_after_hook test_after_hook.c ${AFTER_FIXTURE}/funcs_000.c ${AFTER_FIXTURE}/func_table.c)
target_include_directories(test_after_hook PRIVATE ${AFTER_FIXTURE} ${PROJECT_SOURCE_DIR}/runtime/include)
add_test(NAME after_hook COMMAND test_after_hook)

if(TARGET ntr_runtime)
  add_executable(test_stack_context test_stack_context.cpp)
  target_link_libraries(test_stack_context PRIVATE ntr_runtime)
  if(NOT MSVC)
    target_link_libraries(test_stack_context PRIVATE "$<LINK_GROUP:RESCAN,ntr_runtime,melonds_core,melonds_net>")
  endif()
  if(FFCC_ROM)
    get_filename_component(STACK_TEST_ROM "${FFCC_ROM}" ABSOLUTE BASE_DIR "${PROJECT_SOURCE_DIR}")
    add_test(NAME stack_context COMMAND test_stack_context "${STACK_TEST_ROM}")
  endif()
endif()

# Frame interpolation's stream matching and blending (no melonDS or game data needed).
add_executable(test_gx test_gx.cpp ${PROJECT_SOURCE_DIR}/runtime/src/gx_match.cpp)
target_include_directories(test_gx PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src)
add_test(NAME gx COMMAND test_gx)

# What the DS sees of the host's buttons (taps, mashing) against a game that reads them every second frame.
add_executable(test_input test_input.cpp)
target_include_directories(test_input PRIVATE ${PROJECT_SOURCE_DIR}/runtime/src ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME input COMMAND test_input)

# settings.ini round trip and the controls window's binding rules.
add_executable(test_settings test_settings.cpp ${PROJECT_SOURCE_DIR}/game/src/settings.cpp ${PROJECT_SOURCE_DIR}/game/src/input.cpp)
target_include_directories(test_settings PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
target_link_libraries(test_settings PRIVATE ntr_runtime ntr_common SDL3::SDL3-static)
add_test(NAME settings COMMAND test_settings)
# RecompLauncher's settings (recomplauncher.json) name values the game takes and show its defaults.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME recomplauncher_settings COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/rl_manifest_test.py
           $<TARGET_FILE:test_settings> ${PROJECT_SOURCE_DIR}/recomplauncher.json)
endif()

# The UI on its own: first run, prelaunch and the settings tabs; any "ui:" warning fails it (tests/ui_smoke.cmake).
if(TARGET skypc)
  add_test(NAME ui_smoke COMMAND ${CMAKE_COMMAND} -DFFCC=$<TARGET_FILE:skypc> -DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/ui_smoke.txt
                  -P ${CMAKE_CURRENT_SOURCE_DIR}/ui_smoke.cmake)
  # Settings > Input > Hotkeys: the hotkeys page opens without UI warnings.
  add_test(NAME hotkeys_ui COMMAND ${CMAKE_COMMAND} -DFFCC=$<TARGET_FILE:skypc> -DNAME=hotkeys_ui
                  -DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/eos_hotkeys_ui.txt -P ${CMAKE_CURRENT_SOURCE_DIR}/ui_smoke.cmake)
  # The Online window (src/ui/online_window.cpp): every page against a canned snapshot (--online-fake: no server, nothing
  # written), and the real service without any server contact. STRICT: a script step that finds no element fails too.
  foreach(run online_ui:--online-fake online_ui_upgrade:--online-fake=upgrade online_ui_rejected:--online-fake=rejected
               online_ui_guest:--online-fake=guest online_ui_real:)
    string(REPLACE ":" ";" run "${run}")
    list(GET run 0 name)
    list(GET run 1 flag)
    add_test(NAME ${name} COMMAND ${CMAKE_COMMAND} -DFFCC=$<TARGET_FILE:skypc> -DNAME=${name} -DSTRICT=1 "-DARGS=${flag}"
                    -DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/${name}.txt -P ${CMAKE_CURRENT_SOURCE_DIR}/ui_smoke.cmake)
  endforeach()
endif()

# The game's icon: the banner's picture and the .ico written into the exe (made-up banner, no game data).
add_executable(test_icon test_icon.cpp ${PROJECT_SOURCE_DIR}/game/src/app_icon.cpp)
target_include_directories(test_icon PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
target_link_libraries(test_icon PRIVATE SDL3::SDL3-static)
if(WIN32)
  target_link_libraries(test_icon PRIVATE user32 shell32)
endif()
add_test(NAME icon COMMAND test_icon)

# Scripted input and its recorder: the recording round trip, marks, and the settings a recording requires.
add_executable(test_input_script test_input_script.cpp ${PROJECT_SOURCE_DIR}/game/src/input_script.cpp)
target_include_directories(test_input_script PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
target_link_libraries(test_input_script PRIVATE ntr_runtime ntr_common)
add_test(NAME input_script COMMAND test_input_script)

# The Online window's plain text: untrusted text is cleaned, the preset tables match server-rs/, the build id.
add_executable(test_online_ui_text test_online_ui_text.cpp ${PROJECT_SOURCE_DIR}/game/src/ui/online_text.cpp)
target_include_directories(test_online_ui_text PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
target_compile_definitions(test_online_ui_text PRIVATE SERVER_SRC="${PROJECT_SOURCE_DIR}/server-rs/src")
add_test(NAME online_ui_text COMMAND test_online_ui_text)

# Co-op netplay core: join, ordered input stream, hash check, over a lossy fake network.
add_executable(test_netplay test_netplay.cpp ${PROJECT_SOURCE_DIR}/game/src/netplay.cpp
  ${PROJECT_SOURCE_DIR}/game/src/netplay_session.cpp)
target_include_directories(test_netplay PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
find_package(Threads REQUIRED)
target_link_libraries(test_netplay PRIVATE Threads::Threads $<$<BOOL:${WIN32}>:ws2_32>)
add_test(NAME netplay COMMAND test_netplay)

# What a peer can send: bounds and random bytes over netplay, the seamless mail, the run's package and turns.
add_executable(test_coop_peer test_coop_peer.cpp ${PROJECT_SOURCE_DIR}/game/src/netplay.cpp
  ${PROJECT_SOURCE_DIR}/game/src/coop_peer.cpp ${PROJECT_SOURCE_DIR}/game/src/coop_run.cpp)
target_include_directories(test_coop_peer PRIVATE ${PROJECT_SOURCE_DIR}/game/src ${PROJECT_SOURCE_DIR}/runtime/include)
add_test(NAME coop_peer COMMAND test_coop_peer)

# The update check's release list, version comparison and notes (no network needed).
add_executable(test_release_info test_release_info.cpp ${PROJECT_SOURCE_DIR}/game/src/release_info.cpp)
target_include_directories(test_release_info PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME release_info COMMAND test_release_info)

# Presenter::layout geometry (EoS main screen, inset placement, touch hit testing); no GL context needed.
add_executable(test_layout test_layout.cpp ${PROJECT_SOURCE_DIR}/game/src/video.cpp)
target_include_directories(test_layout PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
target_link_libraries(test_layout PRIVATE ntr_recomp ntr_runtime ntr_common SDL3::SDL3-static)
if(NOT MSVC)
  target_link_libraries(test_layout PRIVATE "$<LINK_GROUP:RESCAN,ntr_runtime,ntr_common,melonds_core,melonds_net>")
endif()
add_test(NAME layout COMMAND test_layout)

# Which roster row the team panel reads its names from (header only).
add_executable(test_team_overlay test_team_overlay.cpp)
target_include_directories(test_team_overlay PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
target_link_libraries(test_team_overlay PRIVATE ntr_runtime ntr_common)
add_test(NAME team_overlay COMMAND test_team_overlay)

# The co-op turn indicator's state, words and hold (game/src/coop_turn.cpp; pure, no ROM).
add_executable(test_turn_state test_turn_state.cpp ${PROJECT_SOURCE_DIR}/game/src/coop_turn.cpp)
target_include_directories(test_turn_state PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME turn_state COMMAND test_turn_state)

# The dungeon overlays' layout (team cards, floor, map) at every window size and aspect setting; geometry only.
add_executable(test_overlay_layout test_overlay_layout.cpp ${PROJECT_SOURCE_DIR}/game/src/overlay_layout.cpp ${PROJECT_SOURCE_DIR}/game/src/video.cpp)
target_include_directories(test_overlay_layout PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
target_link_libraries(test_overlay_layout PRIVATE ntr_recomp ntr_runtime ntr_common SDL3::SDL3-static)
if(NOT MSVC)
  target_link_libraries(test_overlay_layout PRIVATE "$<LINK_GROUP:RESCAN,ntr_runtime,ntr_common,melonds_core,melonds_net>")
endif()
add_test(NAME overlay_layout COMMAND test_overlay_layout)
# video.cpp presents through the Direct3D flip model on Windows (flip_present.cpp), as skypc does (game/CMakeLists.txt).
if(WIN32)
  foreach(t test_layout test_overlay_layout)
    target_sources(${t} PRIVATE ${PROJECT_SOURCE_DIR}/game/src/flip_present.cpp)
    target_link_libraries(${t} PRIVATE melonds_core d3d11 dxgi opengl32)
  endforeach()
endif()

# The level-up experience tables of every species decode (needs the local ROM, like stack_context).
add_executable(test_portrait_variants test_portrait_variants.cpp ${PROJECT_SOURCE_DIR}/game/src/portrait_table.cpp
               ${PROJECT_SOURCE_DIR}/game/src/level_table.cpp)
target_include_directories(test_portrait_variants PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
target_link_libraries(test_portrait_variants PRIVATE ntr_common)
add_test(NAME portrait_variants COMMAND test_portrait_variants)

if(FFCC_ROM)
  add_executable(test_level_table test_level_table.cpp ${PROJECT_SOURCE_DIR}/game/src/level_table.cpp)
  target_include_directories(test_level_table PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
  target_link_libraries(test_level_table PRIVATE ntr_common)
  get_filename_component(LEVEL_TEST_ROM "${FFCC_ROM}" ABSOLUTE BASE_DIR "${PROJECT_SOURCE_DIR}")
  add_test(NAME level_table COMMAND test_level_table "${LEVEL_TEST_ROM}")
  # The portraits (FONT/kaomado.kao) decode to clean pictures.
  add_executable(test_portrait_table test_portrait_table.cpp ${PROJECT_SOURCE_DIR}/game/src/portrait_table.cpp
                 ${PROJECT_SOURCE_DIR}/game/src/level_table.cpp)
  target_include_directories(test_portrait_table PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
  target_link_libraries(test_portrait_table PRIVATE ntr_common)
  add_test(NAME portrait_table COMMAND test_portrait_table "${LEVEL_TEST_ROM}")
endif()

if(TARGET skypc)
  add_executable(image_diff image_diff.cpp)
  target_link_libraries(image_diff PRIVATE SDL3::SDL3-static)
endif()

# Bug reports need native fiber reconstruction: test a real capture and reload from the extracted ZIP.
if(TARGET skypc AND FFCC_ROM)
  add_test(NAME bug_report COMMAND ${CMAKE_COMMAND} -DFFCC=$<TARGET_FILE:skypc> -DROM=${LEVEL_TEST_ROM}
      -DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/eos_bug_report_ui.txt -P ${CMAKE_CURRENT_SOURCE_DIR}/bug_report.cmake)
  set_tests_properties(bug_report PROPERTIES TIMEOUT 260)
  set(NATIVE_SAVE "${PROJECT_SOURCE_DIR}/scenarios/eos-beach-cave/start/game.sav")
  if(EXISTS "${NATIVE_SAVE}")
    add_test(NAME native_presentation_report COMMAND ${CMAKE_COMMAND} -DFFCC=$<TARGET_FILE:skypc> -DROM=${LEVEL_TEST_ROM}
        -DNATIVE_PRESENTATION=ON -DNATIVE_SAVE=${NATIVE_SAVE} -DIMAGE_DIFF=$<TARGET_FILE:image_diff>
        -DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/eos_native_presentation_report_ui.txt -P ${CMAKE_CURRENT_SOURCE_DIR}/bug_report.cmake)
    set_tests_properties(native_presentation_report PROPERTIES TIMEOUT 1800 RUN_SERIAL TRUE)
  endif()
endif()

if(TARGET skypc AND FFCC_ROM)
  add_test(NAME background_audio COMMAND ${CMAKE_COMMAND} -DFFCC=$<TARGET_FILE:skypc> -DROM=${LEVEL_TEST_ROM}
      -DSCRIPT=${CMAKE_CURRENT_SOURCE_DIR}/eos_background_audio.txt -P ${CMAKE_CURRENT_SOURCE_DIR}/background_audio.cmake)
  set_tests_properties(background_audio PROPERTIES TIMEOUT 100)
endif()

# Owned guest UI snapshots and ordinary-input routing; synthetic RAM and labels only.
add_executable(test_native_ui test_native_ui.cpp ${PROJECT_SOURCE_DIR}/game/src/native_ui_model.cpp ${PROJECT_SOURCE_DIR}/game/src/input_script.cpp)
target_include_directories(test_native_ui PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
target_link_libraries(test_native_ui PRIVATE ntr_runtime ntr_common)
add_test(NAME native_ui COMMAND test_native_ui)
# native_ui_check: the native menus' selection against the game's arrow (synthetic windows).
add_executable(test_native_ui_check test_native_ui_check.cpp ${PROJECT_SOURCE_DIR}/game/src/native_ui_check.cpp ${PROJECT_SOURCE_DIR}/game/src/native_ui_model.cpp)
target_include_directories(test_native_ui_check PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
target_link_libraries(test_native_ui_check PRIVATE ntr_runtime ntr_common)
add_test(NAME native_ui_check COMMAND test_native_ui_check)

add_executable(test_native_ui_text test_native_ui_text.cpp ${PROJECT_SOURCE_DIR}/game/src/native_ui_text.cpp)
target_include_directories(test_native_ui_text PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME native_ui_text COMMAND test_native_ui_text)

add_executable(test_native_ui_draw test_native_ui_draw.cpp ${PROJECT_SOURCE_DIR}/game/src/native_ui_draw.cpp)
target_include_directories(test_native_ui_draw PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME native_ui_draw COMMAND test_native_ui_draw)

add_executable(test_native_world test_native_world.cpp ${PROJECT_SOURCE_DIR}/game/src/native_world_model.cpp)
target_include_directories(test_native_world PRIVATE ${PROJECT_SOURCE_DIR}/game/src ${PROJECT_SOURCE_DIR}/runtime/include)
add_test(NAME native_world COMMAND test_native_world)

add_executable(test_native_world_gl test_native_world_gl.cpp ${PROJECT_SOURCE_DIR}/game/src/native_world_model.cpp
    ${PROJECT_SOURCE_DIR}/game/src/native_world_renderer.cpp)
target_include_directories(test_native_world_gl PRIVATE ${PROJECT_SOURCE_DIR}/game/src ${PROJECT_SOURCE_DIR}/runtime/include)
target_link_libraries(test_native_world_gl PRIVATE SDL3::SDL3-static melonds_core)
add_test(NAME native_world_gl COMMAND test_native_world_gl)
set_tests_properties(native_world_gl PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy;LP_NUM_THREADS=2")

add_executable(test_native_world_scene test_native_world_scene.cpp ${PROJECT_SOURCE_DIR}/game/src/native_world_scene.cpp)
target_include_directories(test_native_world_scene PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
target_link_libraries(test_native_world_scene PRIVATE ntr_runtime)
if(NOT MSVC)
    target_link_libraries(test_native_world_scene PRIVATE "$<LINK_GROUP:RESCAN,ntr_runtime,melonds_core,melonds_net>")
endif()
add_test(NAME native_world_scene COMMAND test_native_world_scene)

add_executable(test_native_sprites test_native_sprites.cpp ${PROJECT_SOURCE_DIR}/game/src/native_sprites.cpp ${PROJECT_SOURCE_DIR}/game/src/native_sprites_wan.cpp)
target_include_directories(test_native_sprites PRIVATE ${PROJECT_SOURCE_DIR}/game/src ${PROJECT_SOURCE_DIR}/runtime/include)
add_test(NAME native_sprites COMMAND test_native_sprites)

add_executable(test_native_sprites_gl test_native_sprites_gl.cpp ${PROJECT_SOURCE_DIR}/game/src/native_sprites_renderer.cpp
    ${PROJECT_SOURCE_DIR}/game/src/native_sprites_pass.cpp ${PROJECT_SOURCE_DIR}/game/src/native_sprites.cpp ${PROJECT_SOURCE_DIR}/game/src/native_sprites_wan.cpp)
target_include_directories(test_native_sprites_gl PRIVATE ${PROJECT_SOURCE_DIR}/game/src ${PROJECT_SOURCE_DIR}/runtime/include)
target_link_libraries(test_native_sprites_gl PRIVATE SDL3::SDL3-static melonds_core)
add_test(NAME native_sprites_gl COMMAND test_native_sprites_gl)
set_tests_properties(native_sprites_gl PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy;LP_NUM_THREADS=2")

if(TARGET rmlui_backend)
    add_executable(test_game_brightness_gl test_game_brightness_gl.cpp)
    target_include_directories(test_game_brightness_gl PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
    target_link_libraries(test_game_brightness_gl PRIVATE rmlui_backend melonds_core)
    add_test(NAME game_brightness_gl COMMAND test_game_brightness_gl)
    set_tests_properties(game_brightness_gl PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "SDL_VIDEO_DRIVER=offscreen;SDL_AUDIO_DRIVER=dummy;LP_NUM_THREADS=2")
endif()

add_executable(test_frame_presentation test_frame_presentation.cpp)
target_include_directories(test_frame_presentation PRIVATE ${PROJECT_SOURCE_DIR}/runtime/include)
add_test(NAME frame_presentation COMMAND test_frame_presentation)

add_executable(test_scene_layout test_scene_layout.cpp ${PROJECT_SOURCE_DIR}/game/src/scene_layout.cpp)
target_include_directories(test_scene_layout PRIVATE ${PROJECT_SOURCE_DIR}/game/src ${PROJECT_BINARY_DIR}/game/gen)
add_test(NAME scene_layout COMMAND test_scene_layout)
add_executable(test_story_jump test_story_jump.cpp ${PROJECT_SOURCE_DIR}/game/src/story_jump.cpp)
target_include_directories(test_story_jump PRIVATE ${PROJECT_SOURCE_DIR}/game/src ${PROJECT_BINARY_DIR}/game/gen)
add_test(NAME story_jump COMMAND test_story_jump)
add_executable(test_achievements test_achievements.cpp ${PROJECT_SOURCE_DIR}/game/src/achievements.cpp ${PROJECT_SOURCE_DIR}/game/src/rl_channel.cpp)
target_include_directories(test_achievements PRIVATE ${PROJECT_SOURCE_DIR}/game/src ${PROJECT_BINARY_DIR}/game/gen)
add_test(NAME achievements COMMAND test_achievements ${PROJECT_SOURCE_DIR}/tools/recomp-achievements.json
         ${CMAKE_CURRENT_SOURCE_DIR}/scenarios/achievements_all.txt)
add_executable(test_menu_layout test_menu_layout.cpp ${PROJECT_SOURCE_DIR}/game/src/menu_layout.cpp)
target_include_directories(test_menu_layout PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME menu_layout COMMAND test_menu_layout)
add_executable(test_item_ledger test_item_ledger.cpp ${PROJECT_SOURCE_DIR}/game/src/item_ledger.cpp ${PROJECT_SOURCE_DIR}/game/src/item_ledger_store.cpp ${PROJECT_SOURCE_DIR}/game/src/ledger_origins.cpp)
target_include_directories(test_item_ledger PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME item_ledger COMMAND test_item_ledger)
add_executable(test_invasion_model test_invasion_model.cpp ${PROJECT_SOURCE_DIR}/game/src/invasion_model.cpp)
target_include_directories(test_invasion_model PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME invasion_model COMMAND test_invasion_model)
add_executable(test_invasion_store test_invasion_store.cpp ${PROJECT_SOURCE_DIR}/game/src/invasion_store.cpp)
target_include_directories(test_invasion_store PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME invasion_store COMMAND test_invasion_store)
add_executable(test_invasion_director test_invasion_director.cpp ${PROJECT_SOURCE_DIR}/game/src/invasion_director.cpp ${PROJECT_SOURCE_DIR}/game/src/invasion_model.cpp)
target_include_directories(test_invasion_director PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME invasion_director COMMAND test_invasion_director)
add_executable(test_bounty_model test_bounty_model.cpp ${PROJECT_SOURCE_DIR}/game/src/bounty_model.cpp ${PROJECT_SOURCE_DIR}/game/src/bounty_store.cpp ${PROJECT_SOURCE_DIR}/game/src/invasion_model.cpp)
target_include_directories(test_bounty_model PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME bounty_model COMMAND test_bounty_model)
add_executable(test_bounty_director test_bounty_director.cpp ${PROJECT_SOURCE_DIR}/game/src/bounty_director.cpp)
target_include_directories(test_bounty_director PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME bounty_director COMMAND test_bounty_director)
add_executable(test_online_sync test_online_sync.cpp ${PROJECT_SOURCE_DIR}/game/src/online_sync.cpp ${PROJECT_SOURCE_DIR}/game/src/item_ledger.cpp ${PROJECT_SOURCE_DIR}/game/src/invasion_model.cpp)
target_include_directories(test_online_sync PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
add_test(NAME online_sync COMMAND test_online_sync)
add_executable(test_mission_tracker test_mission_tracker.cpp ${PROJECT_SOURCE_DIR}/game/src/mission_tracker.cpp)
target_include_directories(test_mission_tracker PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
target_link_libraries(test_mission_tracker PRIVATE ntr_runtime)
add_test(NAME mission_tracker COMMAND test_mission_tracker)

# The HTTP helper (game/src/http.cpp) through a small command line, against a local server.
add_executable(test_http_cli test_http.cpp ${PROJECT_SOURCE_DIR}/game/src/http.cpp ${PROJECT_SOURCE_DIR}/game/src/process.cpp)
target_include_directories(test_http_cli PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
find_package(Threads REQUIRED)
target_link_libraries(test_http_cli PRIVATE Threads::Threads)
if(WIN32)
  target_link_libraries(test_http_cli PRIVATE winhttp)
endif()

# The online service (server/skypc_online.py) against itself on a local port.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME http COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_http.py $<TARGET_FILE:test_http_cli>)
  set_tests_properties(http PROPERTIES SKIP_RETURN_CODE 77)
  add_test(NAME online_server COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/server/test_server.py)
endif()

# Scenario tests (tools/scenario_test.py, one per tests/scenarios/*.txt): headless play from a test save in scenarios/
# with scripted input, then log lines, pictures against references in scenarios/goldens/ and graphics memory are checked.
# Skipped (77) where the save is missing (scenarios/ is local). `ctest -L scenario` runs only these.
if(TARGET skypc AND FFCC_ROM)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  file(GLOB SCENARIO_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/scenarios/*.txt)
  foreach(f ${SCENARIO_FILES})
    get_filename_component(n ${f} NAME_WE)
    add_test(NAME scenario_${n} COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/scenario_test.py ${f}
        --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --image-diff $<TARGET_FILE:image_diff>
        --out ${CMAKE_BINARY_DIR}/scenario_out/${n})
    set_tests_properties(scenario_${n} PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77)
  endforeach()
  # Co-op camera check (docs/COOP.md): the camera's position may follow the partner without changing the game.
  add_test(NAME coop_camera COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/coop_camera_test.py
      --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/coop_camera)
  set_tests_properties(coop_camera PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77)
  # Co-op netplay over loopback: a host and a guest process stay in the same state.
  add_test(NAME netplay_loopback COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/netplay_test.py
      --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --image-diff $<TARGET_FILE:image_diff>
      "--expect=^coop: turn bar: free roam \\[free,free\\]"
      --out ${CMAKE_BINARY_DIR}/scenario_out/netplay)
  set_tests_properties(netplay_loopback PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # The same, the two meeting through a local skypc-server (accounts, open game, join request, relay): the online way.
  # Skipped where server-rs/target/release/skypc-server is missing.
  add_test(NAME netplay_online COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/netplay_test.py --online
      --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --image-diff $<TARGET_FILE:image_diff>
      --out ${CMAKE_BINARY_DIR}/scenario_out/netplay_online)
  set_tests_properties(netplay_online PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # A story shared online ends at once for the guest who leaves, or whom the host removes; the host plays on.
  foreach(end leave kick)
    add_test(NAME netplay_online_${end} COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/netplay_test.py --online
        --online-end ${end} --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --image-diff $<TARGET_FILE:image_diff>
        --out ${CMAKE_BINARY_DIR}/scenario_out/netplay_online_${end})
    set_tests_properties(netplay_online_${end} PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  endforeach()
  # The two in different rooms, enemies attacking the guest: the games stay the same (pictures to look at beside them).
  add_test(NAME netplay_rooms COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/netplay_test.py
      --rooms EOS_WARP_MONSTER=6,2 --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM}
      # The turn pill (coop_turn.hpp) of each side: both see the same round, each from their seat.
      "--expect-host=^coop: turn bar: your turn P1 \\[choosing,waiting\\] \"YOUR TURN\"" "--expect-host=^coop: turn bar: waiting for P2 \\[done,choosing\\] \"Waiting for Player 2 \\([^)]+\\)\""
      "--expect-guest=^coop: turn bar: waiting for P1 \\[choosing,waiting\\] \"Waiting for Player 1 \\([^)]+\\)\"" "--expect-guest=^coop: turn bar: your turn P2 \\[done,choosing\\] \"YOUR TURN\""
      "--expect=^coop: turn bar: resolving \\[done,done\\] \"Moves resolving\\.\\.\\.\""
      --image-diff $<TARGET_FILE:image_diff> --out ${CMAKE_BINARY_DIR}/scenario_out/netplay_rooms)
  set_tests_properties(netplay_rooms PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # The same on a dark floor in a sandstorm; and both down the stairs to the next floor.
  add_test(NAME netplay_dark COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/netplay_test.py
      "--rooms=EOS_WARP_MONSTER=6,2|EOS_TEST_DARK=1|EOS_TEST_WEATHER=2" --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM}
      --image-diff $<TARGET_FILE:image_diff> --out ${CMAKE_BINARY_DIR}/scenario_out/netplay_dark)
  add_test(NAME netplay_stairs COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/netplay_test.py
      --rooms= "--host-steps=1000 stairs|1100 press A 2|1160 press A 2|1220 press A 2|1280 press A 2|1340 press A 2|1400 press A 2|1460 press A 2|1520 press A 2|1580 press A 2|1640 press A 2|1700 press A 2|1760 press A 2|1820 press A 2|1880 press A 2|1940 press A 2|2000 press A 2|2060 press A 2|2600 press Right 60|2800 press Down 60"
      "--guest-steps=2700 press Left 60|2900 press Up 60|3100 press Left 60" --skypc $<TARGET_FILE:skypc>
      --rom ${LEVEL_TEST_ROM} --image-diff $<TARGET_FILE:image_diff> --out ${CMAKE_BINARY_DIR}/scenario_out/netplay_stairs)
  # Four players: two more members join the team at the stairs (test switch), each with their own turn and camera.
  add_test(NAME netplay_four COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/netplay_test.py
      --rooms=EOS_TEST_PARTY=4 --players=4 "--host-steps=1000 stairs|1100 press A 2|1160 press A 2|1220 press A 2|1280 press A 2|1340 press A 2|1400 press A 2|1460 press A 2|1520 press A 2|1580 press A 2|1640 press A 2|1700 press A 2|1760 press A 2|1820 press A 2|1880 press A 2|1940 press A 2|2000 press A 2|2060 press A 2|2600 press Right 60|2800 press Down 60"
      "--guest-steps=2700 press Left 60|2900 press Up 60|3100 press Left 60" --skypc $<TARGET_FILE:skypc>
      --rom ${LEVEL_TEST_ROM} --image-diff $<TARGET_FILE:image_diff> --out ${CMAKE_BINARY_DIR}/scenario_out/netplay_four)
  set_tests_properties(netplay_four PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # Each player's own bag: the host's has an item, the guest opens an empty one (pictures to look at).
  add_test(NAME netplay_bag COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/netplay_test.py
      --rooms=EOS_TEST_BAG=1 "--host-steps=1200 press X 12|1300 press Down 8|1360 press A 8|1700 press B 8|1760 press B 8"
      "--guest-steps=2100 press Down 8|2200 press X 12|2360 press A 8" --shot-at=1500,2600 --skypc $<TARGET_FILE:skypc>
      --rom ${LEVEL_TEST_ROM} --image-diff $<TARGET_FILE:image_diff> --out ${CMAKE_BINARY_DIR}/scenario_out/netplay_bag)
  set_tests_properties(netplay_bag PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # A guest's own character there and back: kept alone, brought into the host's dungeon, progress applied at home.
  add_test(NAME netplay_character COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/coop_character_test.py
      --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --image-diff $<TARGET_FILE:image_diff>
      --out ${CMAKE_BINARY_DIR}/scenario_out/netplay_character)
  set_tests_properties(netplay_character PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # The ready check at a dungeon's start: the host's walking does nothing until both have pressed A.
  add_test(NAME netplay_ready COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/netplay_test.py --ready
      --rooms= "--host-steps=1200 press Right 60|1600 press A 2|2200 press Right 60|2600 press Right 60"
      "--guest-steps=1900 press A 2|2400 press Up 60" --shot-at=1400,1750 --skypc $<TARGET_FILE:skypc>
      --rom ${LEVEL_TEST_ROM} --image-diff $<TARGET_FILE:image_diff> --out ${CMAKE_BINARY_DIR}/scenario_out/netplay_ready)
  set_tests_properties(netplay_ready PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # Town: a guest's own Pokemon walks the crew room with its own camera and stays out of the guild's morning scene; from
  # there the host takes a job, and the guest is in the dungeon's team.
  add_test(NAME seamless_town COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/seamless_test.py
    --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/seamless_town)
  set_tests_properties(seamless_town PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # The town, the two meeting through a local skypc-server while their games already run.
  add_test(NAME seamless_online COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/seamless_test.py --online
    --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/seamless_online)
  set_tests_properties(seamless_online PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # Two saves: one goes to a dungeon, the other joins from town; both must stay in the same state.
  add_test(NAME seamless_run COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/seamless_test.py --run
    --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/seamless_run
    --save2 ${PROJECT_SOURCE_DIR}/scenarios/eos-town/start/game.sav)
  set_tests_properties(seamless_run PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # The same, cleared: the joiner is home in its own town with the experience.
  add_test(NAME seamless_leave COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/seamless_test.py --run --leave
    --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/seamless_leave
    --save2 ${PROJECT_SOURCE_DIR}/scenarios/eos-town/start/game.sav)
  set_tests_properties(seamless_leave PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # The vote answered with Stay: nobody is taken anywhere.
  add_test(NAME seamless_stay COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/seamless_test.py --run --stay
    --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/seamless_stay
    --save2 ${PROJECT_SOURCE_DIR}/scenarios/eos-town/start/game.sav)
  set_tests_properties(seamless_stay PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # The one who started the run quits: the other plays on in the dungeon.
  add_test(NAME seamless_lost COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/seamless_test.py --run --lost
    --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/seamless_lost
    --save2 ${PROJECT_SOURCE_DIR}/scenarios/eos-town/start/game.sav)
  set_tests_properties(seamless_lost PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # The run is player two's next story step too: its own scenes play afterwards and its story goes on.
  add_test(NAME seamless_story COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/seamless_test.py --run --leave --story
    --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/seamless_story)
  set_tests_properties(seamless_story PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  add_test(NAME seamless_defeat COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/seamless_test.py --run --defeat
    --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/seamless_defeat
    --save2 ${PROJECT_SOURCE_DIR}/scenarios/eos-town/start/game.sav)
  set_tests_properties(seamless_defeat PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)

  add_test(NAME seamless_stairs COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/seamless_test.py --run --stairs
    --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/seamless_stairs
    --save2 ${PROJECT_SOURCE_DIR}/scenarios/eos-town/start/game.sav)
  set_tests_properties(seamless_stairs PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)

  add_test(NAME seamless_learn COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/seamless_test.py --run --learn
    --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/seamless_learn
    --save2 ${PROJECT_SOURCE_DIR}/scenarios/eos-town/start/game.sav)
  set_tests_properties(seamless_learn PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)

  add_test(NAME seamless_recruit COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/seamless_test.py --run --recruit
    --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/seamless_recruit
    --save2 ${PROJECT_SOURCE_DIR}/scenarios/eos-town/start/game.sav)
  set_tests_properties(seamless_recruit PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)

  add_test(NAME seamless_four COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/seamless_test.py --run --players 4
    --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --out ${CMAKE_BINARY_DIR}/scenario_out/seamless_four
    --save2 ${PROJECT_SOURCE_DIR}/scenarios/eos-town/start/game.sav)
  set_tests_properties(seamless_four PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)

  add_test(NAME netplay_town COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/netplay_test.py
      --save ${PROJECT_SOURCE_DIR}/scenarios/eos-guild/start/game.sav
      --guest-card ${PROJECT_SOURCE_DIR}/tests/coop_guest.card --rooms= "--host-steps=915 press A 2|960 press A 2|1005 press A 2|1050 press A 2|1095 press A 2|1140 press A 2|1185 press A 2|1230 press A 2|1275 press A 2|1320 press A 2|1365 press A 2|1410 press A 2|1455 press A 2|1500 press A 2|1545 press A 2|1590 press A 2|1635 press A 2|1680 press A 2|1725 press A 2|1770 press A 2|1815 press A 2|1860 press A 2|1905 press A 2|1950 press A 2|1995 press A 2|2040 press A 2|2085 press A 2|2130 press A 2|2175 press A 2|2220 press A 2|2265 press A 2|2310 press A 2|2355 press A 2|4000 press Left 400|4450 press A 2|4500 press A 2|4550 press A 2|4600 press A 2|4700 press A 2|4790 press A 2|4880 press A 2|4970 press A 2|5060 press A 2|5150 press A 2|5240 press A 2|5330 press A 2|5420 press A 2|5510 press A 2|5600 press A 2|5690 press A 2|5780 press A 2|5870 press A 2|5960 press A 2|6050 press A 2|6140 press A 2|6230 press A 2|6320 press A 2|6410 press A 2|6500 press A 2|6590 press A 2|6680 press A 2|6770 press A 2|6860 press A 2|6950 press A 2|7040 press A 2|7130 press A 2|7220 press A 2|7310 press A 2"
      "--guest-steps=3000 press Left 400|3600 press Down 60" --frames 8200
      --shot-at=3600,8100 "--expect=^coop: town: player 2 placed" "--expect=^coop: town: map 211 hero 204,184 player 2 1[0-9][0-9],"
      "--expect=^coop: team place 2 species 7 level 9" --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM}
      --image-diff $<TARGET_FILE:image_diff> --out ${CMAKE_BINARY_DIR}/scenario_out/netplay_town)
  set_tests_properties(netplay_town PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  set_tests_properties(netplay_dark netplay_stairs PROPERTIES LABELS scenario TIMEOUT 900 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  # Every script= row of the scene layout table: the row is chosen, no Controls chart shown, the picture matches.
  add_test(NAME scene_layout_table COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/scene_layout_test.py
      --skypc $<TARGET_FILE:skypc> --rom ${LEVEL_TEST_ROM} --image-diff $<TARGET_FILE:image_diff> --jobs 4
      --outdir ${CMAKE_BINARY_DIR}/scenario_out/scene_layouts)
  set_tests_properties(scene_layout_table PROPERTIES LABELS scenario TIMEOUT 2400 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
endif()

# Online client: libsodium wrappers (hash, signatures, X25519, sealed box, AEAD) against the wire doc's vectors, and the
# clock/random seams the other online modules take (game/src/skyonline/).
if(TARGET sodium)
  add_executable(test_online_crypto test_online_crypto.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/crypto.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/env.cpp)
  target_include_directories(test_online_crypto PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
  target_link_libraries(test_online_crypto PRIVATE sodium)
  add_test(NAME online_crypto COMMAND test_online_crypto)

  # Wire formats (game/src/skyonline/wire.cpp): the vectors are read from the wire doc itself.
  add_executable(test_online_wire test_online_wire.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/wire.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/crypto.cpp)
  target_include_directories(test_online_wire PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
  target_compile_definitions(test_online_wire PRIVATE
    ONLINE_WIRE_DOC="${PROJECT_SOURCE_DIR}/docs/superpowers/specs/online-wire.md")
  target_link_libraries(test_online_wire PRIVATE sodium)
  add_test(NAME online_wire COMMAND test_online_wire)

  # End-to-end layer (game/src/skyonline/e2e.cpp): KEYX/SESS/APP, epochs, counter persistence, replay window.
  add_executable(test_online_e2e test_online_e2e.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/e2e.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/wire.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/crypto.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/env.cpp)
  target_include_directories(test_online_e2e PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
  target_compile_definitions(test_online_e2e PRIVATE
    ONLINE_WIRE_DOC="${PROJECT_SOURCE_DIR}/docs/superpowers/specs/online-wire.md")
  target_link_libraries(test_online_e2e PRIVATE sodium)
  add_test(NAME online_e2e COMMAND test_online_e2e)

  # Identity (game/src/skyonline/identity.cpp): key file, atomic user-only writes, recovery export, per-tag key pins.
  add_executable(test_online_identity test_online_identity.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/identity.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/wire.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/crypto.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/env.cpp)
  target_include_directories(test_online_identity PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
  target_compile_definitions(test_online_identity PRIVATE ONLINE_IDENTITY_TMP="${CMAKE_CURRENT_BINARY_DIR}/online_identity_tmp")
  target_link_libraries(test_online_identity PRIVATE sodium)
  if(WIN32)
    target_link_libraries(test_online_identity PRIVATE advapi32)
  else()
    find_package(Threads REQUIRED)
    target_link_libraries(test_online_identity PRIVATE Threads::Threads)
  endif()
  add_test(NAME online_identity COMMAND test_online_identity)

  # Signed API client (game/src/skyonline/json.cpp, api.cpp) and the HTTP pieces it needs (game/src/http.cpp: timeout, response
  # headers): over a fake Transport, so no network and no curl run.
  add_executable(test_online_api test_online_api.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/api.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/json.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/identity.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/wire.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/crypto.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/env.cpp ${PROJECT_SOURCE_DIR}/game/src/http.cpp
    ${PROJECT_SOURCE_DIR}/game/src/process.cpp)
  target_include_directories(test_online_api PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
  target_compile_definitions(test_online_api PRIVATE
    ONLINE_WIRE_DOC="${PROJECT_SOURCE_DIR}/docs/superpowers/specs/online-wire.md"
    ONLINE_API_TMP="${CMAKE_CURRENT_BINARY_DIR}/online_api_tmp")
  target_link_libraries(test_online_api PRIVATE sodium)
  if(WIN32)
    target_link_libraries(test_online_api PRIVATE advapi32 winhttp)
  else()
    target_link_libraries(test_online_api PRIVATE Threads::Threads)
  endif()
  add_test(NAME online_api COMMAND test_online_api)

  # The service thread (game/src/skyonline/service.cpp): presence, events, the one backoff gate, commands, pins, registration;
  # over a fake Transport and a fake Clock driven by hand (real threads, no network, no protocol-time sleeping).
  add_executable(test_online_service test_online_service.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/service.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/api.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/json.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/identity.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/wire.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/crypto.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/env.cpp ${PROJECT_SOURCE_DIR}/game/src/http.cpp
    ${PROJECT_SOURCE_DIR}/game/src/process.cpp)
  target_include_directories(test_online_service PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
  target_compile_definitions(test_online_service PRIVATE ONLINE_SERVICE_TMP="${CMAKE_CURRENT_BINARY_DIR}/online_service_tmp")
  target_link_libraries(test_online_service PRIVATE sodium)
  if(WIN32)
    target_link_libraries(test_online_service PRIVATE advapi32 winhttp)
  else()
    target_link_libraries(test_online_service PRIVATE Threads::Threads)
  endif()
  add_test(NAME online_service COMMAND test_online_service)
  set_tests_properties(online_service PROPERTIES TIMEOUT 180)

  # Relay session state machine (game/src/skyonline/relay_client.cpp): handshake, sealed checks, KEEP, resume schedule, REBIND,
  # against a scripted fake relay on a fake clock; plus a fuzz of hostile datagrams.
  add_executable(test_online_relay_client test_online_relay_client.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/relay_client.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/wire.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/crypto.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/env.cpp)
  target_include_directories(test_online_relay_client PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
  target_link_libraries(test_online_relay_client PRIVATE sodium)
  add_test(NAME online_relay_client COMMAND test_online_relay_client)
  set_tests_properties(online_relay_client PROPERTIES TIMEOUT 180)

  # The carrier (game/src/skyonline/relay_link.cpp): UDP socket + relay session + E2E as a netplay::Session::Carrier, against an
  # in-process fake relay (a star between a host and two guests) on an in-memory network and a fake clock.
  add_executable(test_online_link test_online_link.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/relay_link.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/relay_client.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/e2e.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/identity.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/wire.cpp
    ${PROJECT_SOURCE_DIR}/game/src/skyonline/crypto.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/env.cpp
    ${PROJECT_SOURCE_DIR}/game/src/netplay.cpp)
  target_include_directories(test_online_link PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
  target_compile_definitions(test_online_link PRIVATE ONLINE_LINK_TMP="${CMAKE_CURRENT_BINARY_DIR}/online_link_tmp")
  target_link_libraries(test_online_link PRIVATE sodium)
  if(WIN32)
    target_link_libraries(test_online_link PRIVATE advapi32 ws2_32)
  else()
    find_package(Threads REQUIRED)
    target_link_libraries(test_online_link PRIVATE Threads::Threads)
  endif()
  add_test(NAME online_link COMMAND test_online_link)
  set_tests_properties(online_link PROPERTIES TIMEOUT 240)

  # Interop against the REAL server (server-rs/): tools/online_interop.sh writes a test config, tests/online_interop.cpp starts the
  # server binary, runs one scenario over real curl/HTTP and real UDP on loopback, restarts it (SIGTERM, resume) and stops it.
  # Skipped (exit 77) when server-rs/target/release/skypc-server is missing: ./dev server build --release.
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")  # prctl and /proc: not macOS
    add_executable(online_interop online_interop.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/api.cpp
      ${PROJECT_SOURCE_DIR}/game/src/skyonline/json.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/identity.cpp
      ${PROJECT_SOURCE_DIR}/game/src/skyonline/relay_link.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/relay_client.cpp
      ${PROJECT_SOURCE_DIR}/game/src/skyonline/e2e.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/wire.cpp
      ${PROJECT_SOURCE_DIR}/game/src/skyonline/crypto.cpp ${PROJECT_SOURCE_DIR}/game/src/skyonline/env.cpp
      ${PROJECT_SOURCE_DIR}/game/src/http.cpp ${PROJECT_SOURCE_DIR}/game/src/process.cpp ${PROJECT_SOURCE_DIR}/game/src/netplay.cpp)
    target_include_directories(online_interop PRIVATE ${PROJECT_SOURCE_DIR}/game/src)
    target_link_libraries(online_interop PRIVATE sodium Threads::Threads)
    add_test(NAME online_interop COMMAND bash ${PROJECT_SOURCE_DIR}/tools/online_interop.sh $<TARGET_FILE:online_interop>)
    set_tests_properties(online_interop PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
  endif()
endif()
