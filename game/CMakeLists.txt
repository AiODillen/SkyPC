set(FFCC_GAME_CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/config/eosEU)
set(FFCC_GAME_CONFIG_EUR ${CMAKE_CURRENT_SOURCE_DIR}/config/eosEU)

# Development: the game built from your ROM at build time (cfie_game, next to the executable). It is generated from the
# user's own ROM and never committed. Without FFCC_ROM nothing of the game is built, which is what a release is: the
# program then sets the game up from the player's ROM when it first runs (src/setup.cpp).
if(FFCC_ROM)
  # The configuration for the ROM's release, from the game code in its header (CFIP: Europe, otherwise USA).
  file(READ "${FFCC_ROM}" _rom_code OFFSET 12 LIMIT 4 HEX)
  if(_rom_code STREQUAL "43464950")
    set(FFCC_ROM_CONFIG ${FFCC_GAME_CONFIG_EUR})
  else()
    set(FFCC_ROM_CONFIG ${FFCC_GAME_CONFIG})
  endif()
  set(FFCC_GEN_DIR ${CMAKE_BINARY_DIR}/recomp_generated)
  set(FFCC_GEN_SHARDS 64)

  set(FFCC_GEN_SOURCES ${FFCC_GEN_DIR}/func_table.c)
  math(EXPR _last "${FFCC_GEN_SHARDS} - 1")
  foreach(i RANGE ${_last})
    string(LENGTH "${i}" _len)
    if(_len EQUAL 1)
      set(i "00${i}")
    elseif(_len EQUAL 2)
      set(i "0${i}")
    endif()
    list(APPEND FFCC_GEN_SOURCES ${FFCC_GEN_DIR}/funcs_${i}.c)
  endforeach()

  add_custom_command(
    OUTPUT ${FFCC_GEN_SOURCES} ${FFCC_GEN_DIR}/funcs.h
    COMMAND ntr-recomp --rom "${FFCC_ROM}" --config "${FFCC_ROM_CONFIG}" --out "${FFCC_GEN_DIR}"
            --report "${CMAKE_BINARY_DIR}/recomp_report.txt"
    DEPENDS ntr-recomp ${FFCC_ROM_CONFIG}/functions.txt ${FFCC_ROM_CONFIG}/hooks.txt ${FFCC_ROM_CONFIG}/regions.txt "${FFCC_ROM}"
    COMMENT "Recompiling game code from your ROM"
    VERBATIM)

  # The recompiled game is a shared library of its own, loaded by the executable (src/game_module.cpp). It is built
  # freestanding: the runtime's services come in through a table when it is loaded (ntr/recomp.h), so it links
  # against nothing. That is also how setup will build it on the player's PC, from the generated sources alone.
  add_library(cfie_game MODULE ${FFCC_GEN_SOURCES})
  target_include_directories(cfie_game PRIVATE ${FFCC_GEN_DIR} ${CMAKE_SOURCE_DIR}/runtime/include)
  target_compile_definitions(cfie_game PRIVATE NTR_GAME_MODULE=1)
  set_target_properties(cfie_game PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    C_VISIBILITY_PRESET hidden)
  set(FFCC_GAME_OPT "" CACHE STRING "Optimization flag for the recompiled game code (default /O1 or -O1; /Od /O2 or -O0 -O2 for benchmarks)")
  if(MSVC)
    if(NOT FFCC_GAME_OPT)
      set(FFCC_GAME_OPT /O1)
    endif()
    target_compile_options(cfie_game PRIVATE /w /GS- /Zl ${FFCC_GAME_OPT})
    target_link_options(cfie_game PRIVATE /NODEFAULTLIB /NOENTRY)
  else()
    if(NOT FFCC_GAME_OPT)
      set(FFCC_GAME_OPT -O1)
    endif()
    target_compile_options(cfie_game PRIVATE -w -ffreestanding -fno-stack-protector ${FFCC_GAME_OPT})
    target_link_options(cfie_game PRIVATE -nostdlib)
  endif()
  option(FFCC_TRACE_ENTRY "Record every recompiled function entry (slow; for debugging crashes)" OFF)
  if(FFCC_TRACE_ENTRY)
    target_compile_definitions(cfie_game PRIVATE NTR_TRACE_ENTRY)
  endif()
else()
  message(STATUS "FFCC_ROM not set: not building the game module here (the program sets the game up from a ROM when it runs)")
endif()

# The interface's styles, fonts and backdrop, compiled into the executable (game/ui/res, after Dusklight's res/).
set(FFCC_UI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/ui)
file(GLOB FFCC_UI_STYLES CONFIGURE_DEPENDS ${FFCC_UI_DIR}/res/rml/*.rcss)
set(FFCC_UI_FILES
  ${FFCC_UI_STYLES}
  ${FFCC_UI_DIR}/res/fonts/Cinzel.ttf
  ${FFCC_UI_DIR}/res/fonts/AlegreyaSans-Regular.ttf
  ${FFCC_UI_DIR}/res/fonts/AlegreyaSans-Bold.ttf
  ${FFCC_UI_DIR}/res/fonts/Jersey10-Regular.ttf
  ${FFCC_UI_DIR}/res/fonts/Jersey10-Bold.ttf
  ${FFCC_UI_DIR}/res/fonts/MaterialSymbolsRounded-Regular.ttf
  ${FFCC_UI_DIR}/res/prelaunch-bg.png
  # What setup needs to build the game on the player's PC (src/setup.cpp): the game's configuration (addresses only) and
  # the header the generated code includes. They are named relative to game/ui, hence the ../ paths.
  ${FFCC_GAME_CONFIG}/functions.txt
  ${FFCC_GAME_CONFIG}/hooks.txt
  ${FFCC_GAME_CONFIG}/regions.txt
  ${FFCC_GAME_CONFIG_EUR}/functions.txt
  ${FFCC_GAME_CONFIG_EUR}/hooks.txt
  ${FFCC_GAME_CONFIG_EUR}/regions.txt
  ${CMAKE_SOURCE_DIR}/runtime/include/ntr/recomp.h)
set(FFCC_UI_ASSETS ${CMAKE_CURRENT_BINARY_DIR}/ui_assets.cpp)
add_custom_command(
  OUTPUT ${FFCC_UI_ASSETS}
  COMMAND ${CMAKE_COMMAND} -D BASE_DIR=${FFCC_UI_DIR} -D OUTPUT=${FFCC_UI_ASSETS} "-DFILES=${FFCC_UI_FILES}"
          -P ${CMAKE_SOURCE_DIR}/cmake/EmbedFiles.cmake
  DEPENDS ${FFCC_UI_FILES} ${CMAKE_SOURCE_DIR}/cmake/EmbedFiles.cmake
  COMMENT "Embedding the interface's styles, fonts and backdrop"
  VERBATIM)

# The interface: a port of Dusklight's UI (src/ui).
file(GLOB FFCC_UI_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/ui/*.cpp)

# The game executable: takes the user's ROM on the command line.
add_executable(skypc src/main.cpp src/game_module.cpp src/process.cpp src/setup.cpp src/crash_report.cpp src/crash_dialog.cpp src/report.cpp src/video.cpp src/team_overlay.cpp src/overlay_layout.cpp src/level_table.cpp src/portrait_table.cpp src/cfie_hooks.cpp src/speed_hooks.cpp src/coop_hooks.cpp src/coop_turn.cpp src/coop_character.cpp src/coop_peer.cpp src/coop_ground.cpp src/coop_run.cpp src/item_info.cpp src/native_ui_observer.cpp src/native_ui_model.cpp src/native_ui_check.cpp src/native_ui_text.cpp src/native_ui_draw.cpp src/native_ui_draw_bridge.cpp src/native_ui_bridge.cpp src/settings.cpp src/input.cpp src/app_icon.cpp src/input_script.cpp src/release_info.cpp src/update_check.cpp ${FFCC_UI_SOURCES} ${FFCC_UI_ASSETS})
target_include_directories(skypc PRIVATE src)
target_sources(skypc PRIVATE src/screen_survey.cpp)
# Online client (wire, crypto, E2E, API, service): socket-free modules over libsodium (third_party/CMakeLists.txt).
target_sources(skypc PRIVATE src/skyonline/crypto.cpp src/skyonline/env.cpp src/skyonline/wire.cpp src/skyonline/e2e.cpp src/skyonline/identity.cpp src/skyonline/json.cpp src/skyonline/api.cpp src/skyonline/service.cpp src/skyonline/relay_client.cpp src/skyonline/relay_link.cpp)
target_sources(skypc PRIVATE src/native_world_model.cpp src/native_world_renderer.cpp src/native_world_bridge.cpp src/native_world_scene.cpp)
# The built-in scene layout table (src/scene_layouts.txt), compiled in as a string (scene_layout.cpp includes the .inc).
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/scene_layouts.txt)
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/src/scene_layouts.txt SKYPC_SCENE_LAYOUTS)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/scene_layouts.inc CONTENT "R\"SCENE(@SKYPC_SCENE_LAYOUTS@)SCENE\"\n" @ONLY)
# The story jump table (src/story_points.txt, from tools/eos_story_points.py), compiled in the same way.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/story_points.txt)
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/src/story_points.txt SKYPC_STORY_POINTS)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/story_points.inc CONTENT "R\"STORY(@SKYPC_STORY_POINTS@)STORY\"\n" @ONLY)
# The achievements table (src/achievements.txt), compiled in the same way.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/achievements.txt)
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/src/achievements.txt SKYPC_ACHIEVEMENTS)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/achievements.inc CONTENT "R\"ACH(@SKYPC_ACHIEVEMENTS@)ACH\"\n" @ONLY)
# The item origins table (src/ledger_origins.txt), compiled in like the achievements table.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/ledger_origins.txt)
file(READ ${CMAKE_CURRENT_SOURCE_DIR}/src/ledger_origins.txt SKYPC_ORIGINS)
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/gen/ledger_origins.inc CONTENT "R\"ORIG(@SKYPC_ORIGINS@)ORIG\"\n" @ONLY)
target_sources(skypc PRIVATE src/online.cpp src/http.cpp src/online_sync.cpp src/item_ledger.cpp src/item_ledger_store.cpp src/ledger_origins.cpp src/ledger_hooks.cpp src/invasion_model.cpp src/invasion_hooks.cpp src/invasion_store.cpp src/invasion_director.cpp src/no_rescue_hooks.cpp src/bounty_director.cpp src/bounty_model.cpp src/bounty_store.cpp src/bounty_hooks.cpp)
target_sources(skypc PRIVATE src/scene_layout.cpp src/menu_layout.cpp src/mission_tracker.cpp src/ds_compare.cpp src/netplay.cpp src/netplay_session.cpp src/online_play.cpp src/story_jump.cpp src/achievements.cpp src/rl_channel.cpp)
target_include_directories(skypc PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/gen)
if(FFCC_ROM)
  add_dependencies(skypc cfie_game)  # (built together, next to the executable)
endif()
target_link_libraries(skypc PRIVATE ntr_recomp ntr_runtime ntr_common SDL3::SDL3-static rmlui_backend sodium)
if(NOT MSVC)
  # melonDS calls the Platform:: functions that ntr_runtime defines, and ntr_runtime calls melonDS: GNU ld reads each static
  # library once, so those libraries are rescanned until nothing is left undefined (link.exe does not care about the order).
  target_link_libraries(skypc PRIVATE "$<LINK_GROUP:RESCAN,ntr_runtime,melonds_core,melonds_net>")
endif()
if(WIN32)
  # Flip-model presentation: OpenGL drawn into a Direct3D 11 swapchain.
  target_sources(skypc PRIVATE src/flip_present.cpp)
  # The built-in icon (game/res/skypc.ico).
  enable_language(RC)
  target_sources(skypc PRIVATE skypc.rc)
  set_source_files_properties(skypc.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/res/skypc.ico)
  target_link_libraries(skypc PRIVATE d3d11 dxgi opengl32 dbghelp user32 advapi32 shell32 winhttp ws2_32)
  # A windowed program: started from the desktop it has no console window behind it. Started from a terminal it
  # attaches to that terminal (report::attach_parent_console), so command line output still shows.
  target_link_options(skypc PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
endif()

# The version in problem reports.
find_package(Git QUIET)
set(FFCC_GIT_REV "")
# (--tags: the release tags are lightweight. A package is built from a tag, so it is never "dirty": in the Linux build the mounted
# tree always looks changed.)
set(FFCC_DESCRIBE_FLAGS --tags --always)
if(NOT FFCC_PACKAGE)
  list(APPEND FFCC_DESCRIBE_FLAGS --dirty)
endif()
if(GIT_FOUND)
  execute_process(COMMAND ${GIT_EXECUTABLE} describe ${FFCC_DESCRIBE_FLAGS}
                  WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} OUTPUT_VARIABLE FFCC_GIT_REV OUTPUT_STRIP_TRAILING_WHITESPACE
                  ERROR_QUIET)
endif()
set(FFCC_RELEASE "${PROJECT_VERSION}")
if(NOT SKYPC_VERSION_REVISION STREQUAL "")
  string(APPEND FFCC_RELEASE "-${SKYPC_VERSION_REVISION}")
endif()
string(APPEND FFCC_RELEASE "-alpha")
# A build of exactly the release tag is just the version, with no revision after it.
if(FFCC_GIT_REV STREQUAL "v${FFCC_RELEASE}")
  set(FFCC_GIT_REV "")
endif()
target_compile_definitions(skypc PRIVATE FFCC_VERSION="${FFCC_RELEASE}" FFCC_GIT_REV="${FFCC_GIT_REV}")
# The scripted online test hooks (EOS_ONLINE_TEST*: the program registers, opens, joins and leaves by itself): only in
# test builds, never in a release package.
if(FFCC_BUILD_TESTS AND NOT FFCC_PACKAGE)
  target_compile_definitions(skypc PRIVATE EOS_ONLINE_TEST_HOOKS)
endif()

target_sources(skypc PRIVATE src/native_sprites.cpp src/native_sprites_bridge.cpp src/native_sprites_renderer.cpp src/native_sprites_wan.cpp src/native_sprites_pass.cpp)
