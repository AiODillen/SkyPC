# SkyPC port: handoff guide

Read this first, then `docs/EOS_STATUS.md` (live status, newest first), then `docs/GOALS.md` (what the user wants), then
`docs/USER_CHECKS.md` (user verification list, parked bugs, native work left: native first, bugs parked).
Publishing (public repo, RecompLauncher, blockers): `docs/PUBLISHING.md`.
Player docs: `README.md` is a short landing page; new player-visible features go in `docs/FEATURES.md`, hotkeys in `docs/PLAYING.md`. README screenshots live on the v0.5.5-alpha release (not in git; LEGAL.md).
Cutscene layouts (which screen each two-screen scene shows): the owner picks them on a private claude.ai page,
https://claude.ai/artifact/QVKJYYodPjcdXH8wKi5SRo; `tools/scene_page/README.md` says how to apply the picks and remake the page.

**Test policy (user, 2026-12-03):** the whole `./dev port test` suite is for release versions. Incremental work builds and
runs the tests that cover the change (`./dev port test -R <regex>`).

## Automated tests (scenarios, screenshots) - 2026-11-29
- **Rule (user, 2026-11-29): every feature and fix gets an automated test; the user does no manual review.** Add or update a
  scenario with each change; make its reference pictures with `--update`, look at every new picture yourself, run again.
- `tests/scenarios/*.txt` -> ctest `scenario_<name>` (label `scenario`; `ctest -L scenario`, `-LE scenario` for the fast unit
  tests). Format and commands: top of `tools/scenario_test.py` (save, script/step/repeat, arg, env, setting, frames, expect,
  forbid, shot, vram_growth). Each run uses a fresh data folder (default settings) and is silent. Always forbidden: a crash,
  `fatal:`, `layout: Controls chart shown` (the game's charts are never shown; main.cpp logs it, dungeon chart = text box
  0x0202FD50 28x20). Files of a run: `build/scenario_out/<name>/` (run.log, pictures, script.txt).
- References are game art: `scenarios/goldens/<name>/<label>.png` (git-ignored, local like the test saves). Missing save or
  ROM: the test is skipped (77). Comparison: `build/tests/image_diff`, at most 1 % of pixels may differ by default.
- `ctest -R scene_layout_table` (tools/scene_layout_test.py): every `script=` row of scene_layouts.txt is played by itself
  from eos-guild (`acting story:s:LEVEL/SCENE`; LEVEL may be a level number), checked by `EOS_SCENE_TRACE` ("-> line N"),
  no Controls chart, picture vs `scenarios/goldens/scene_layouts/<row>.png` (+ `.frame`: frame and level). Rows that need
  the story's order (M01A0103 map=328) are in STORY_ORDER and covered by `scenario_opening_layouts` (fresh game to Beach Cave).
- Trap: the scene trace's line numbers are the table file's; a table edit moves them (the test reads the file each run).
- `EOS_TEST_LIVE=1`: live-play-only conveniences (skip the intro) also act under a scenario's script.
- Coverage (feature -> scenario): dungeon X menu + tracker `dungeon_menu_tracker`; moves list/panel/actions
  `dungeon_moves_panel`; bag + item details `dungeon_bag_item_details`; L move wheel `dungeon_move_wheel`; auto-explore
  `dungeon_auto_explore`; dungeon speed `dungeon_speed_4x`; move keys `dungeon_move_key`; L+A/B/X/Y `dungeon_move_combo`;
  exact move stats `dungeon_exact_move_stats`; team control `dungeon_team_control`; aspect ratios `widescreen_dungeon`,
  `widescreen_ground`; window layouts `layouts_dungeon`, `layouts_ground`; skip logos/intro `boot_skip_logos` (and
  `boot_with_logos`); text speed `text_speed_instant`; talk size + smooth font `talk_box_large_smooth`; skip seen scenes
  `skip_seen_scenes`; achievements `achievements_unlock` (toast, F1 window pictures via `ui`) and `achievements_launcher`
  (fake RecompLauncher via `launcher`/`expect_launcher`); width flicker `guild_entrance_width`; guild gate both screens `chapter2_start_guild`; story jumps `story_*`; chapter change `chapter2_to_3`; GPU leak `gpu_memory_width_changes`; scene
  table `scene_layout_table` + `opening_layouts`; Beach Cave `beach_cave_layout`; bug dump `bug_report` (older cmake test).
  Not covered yet: Exp. Share, push allies, partner traps / pitfall / one-room Monster Houses, fewer pauses (tips, weather,
  camera, Chimecho), appraise all (needs a save with boxes at Xatu), starter / same-type partner (a new game to the quiz
  end), Arrange HUD, menu columns per menu, gamepad stylus / analog movement, item / IQ panels in ground menus.

## Achievements (local + RecompLauncher) - 2026-11-30
- After Dusklight's (CC0). Table `game/src/achievements.txt` (compiled in; header explains ID/KEY/POINTS/TYPE/CATEGORY/RULE).
  Never change or reuse an ID or KEY (the launcher stores unlocks by them); after any table edit run
  `build/game/skypc --achievement-list tools/recomp-achievements.json` (ctest `achievements` compares).
- `achievements.cpp` pure logic (parse, rules, Tracker with the data folder's `achievements.txt`); a rule must hold on two
  checks in a row to unlock. main.cpp `achievements_tick` every 30 frames in ground/dungeon mode after the title menu reads
  (EU): DUNGEON_CONQUEST_LIST `0x022AB9EC+0x1F7` (dungeon id n = bit n%8 of byte n/8, checked: town save has 1 2 3),
  SPECIAL_EPISODE_CONQUEST `+0x18E` (bits; mapping to episodes not checked), adventure log `[0x020B0894]` (+0x10 dungeons,
  +0x18 evolutions, +0x1C eggs, +0x24 faints, +0x2C joined, +0x30 battled, +0x34 moves, +0x3C recycled), rank points
  `0x022AC264` (TEAM_NAME+0xC) against RANK_UP_TABLE `0x020A30C8` (+4 of each 16 bytes = points to leave rank n: 100 300
  1600 ...). `EOS_ACH_TRACE=1` logs the state each check. Reads only: replays and dumps are unaffected.
- RecompLauncher: `rl_channel.cpp` (own code; their SDK's license is not GPL-compatible) connects to `RL_SESSION` at start:
  hello (console nds, events), `save_loaded` when a game is entered from the title menu, an `event` per held rule once per
  load, `casual` for replays/scripts ("replay"), story jumps/acting ("debug"), dungeon cheats ("cheats"), `presence`
  "Chapter N[, exploring a dungeon]". The launcher's `quiet` hides our toast. Log lines `achievement: ...`.
- Cheats (story jump/acting, dungeon cheat keys, `--poke-at-frame`, replays and scripts = "replay"): RecompLauncher is told
  (`casual`). A **development build** (`FFCC_GIT_REV` not empty, i.e. not exactly a release tag) keeps unlocking anyway; a
  **release build** pauses its own unlocks until the next start (toast "Achievements paused"). Testing: `EOS_ACH_RELEASE=1`
  acts as a release build, `EOS_ACH_LIVE=1` makes a scenario's script count as live play. Rank is capped at Master without
  PERFORMANCE_PROGRESS_LIST flag 22 (`+0x191` bit 6), as GetRank does.
- The game's own Adventure Log feats are the best source (`feat` rule): `[0x020B0894]` +0x0 completion_flags, feat n = bit
  n%32 of word n/32, text = MESSAGE string 16365+n (0-12 counter lines, 13 Hot Spring ... 16 planet saved, 18 Sky Peak, 20
  Darkrai, 21-25 special episodes, 26-32 the seven treasures (SetItemAcquired sets them for items 59-65), 33 dojo, 34
  challenges, 35 Zero Isle, 36-71 "X joined", Articuno..Shaymin). Also read: items_acquired_flags +0x1B0 (44 words),
  moves_learned_flags +0x16C (17 words; the counter +0x34 lags when several moves are learned in one menu: the only known
  glitch with a trace, rule `moves_behind`), money: bag `[0x020AFF70]` +0x1394 carried (main bag), +0x13A0 Duskull Bank;
  names: vars +0x107 hero, +0x111 partner, TEAM_NAME 0x022AC258.
- Wonder Mail S: `after` hook `eos_wonder_mail` on WonderMailPasswordToMission (EU 0x0204E0B8, hooks.txt "Achievements"):
  a converted password blocks the save it was used with, or the next one loaded (passwords are typed at the title), in every
  build: `wondermail <save id>` lines in achievements.txt (save id = FNV-1a of team/hero/partner names). Clearing
  achievements keeps the block. Testing: `EOS_TEST_WONDER_MAIL_AT=F` makes eos_ground_repeat convert a blank mission to a
  password and back with the game's own functions.
- **Rule (user, 2026-11-30): warn the player before achievements are turned off, in every case.** Wonder Mail S: the
  password screen's prompt (string 286, seen in eos_custom_string) opens "Wonder Mail S turns achievements off" (Keep /
  Use); until "Use", eos_wonder_mail makes every conversion fail (the game says the password is wrong) and a toast explains.
  Release builds: `confirm_achievement_pause(what, go)` asks before the cheat keys, Debug story jumps, loading a bug dump
  and a save spot with a story point. New ways to turn achievements off must go through one of these. Not asked (developer
  command-line only): `--poke-at-frame`, `--input-script` / `--restore` replays. Modal buttons take an `id` (ModalAction)
  for UI scripts; synthetic key presses do not reach game hotkeys (they read SDL_GetKeyboardState), test through menus.
  Testing: EOS_TEST_WONDER_MAIL_PROMPT_AT / EOS_TEST_WONDER_MAIL_AT (prompt, then password, in ground mode).
- `tools/gen_achievements_all.py` writes `tests/scenarios/achievements_all.txt` (one step per achievement); run it after a
  table change. The bag (0x022A4164) and log (0x022ABFDC) addresses it pokes are fixed in that scripted run (trace shows them).
- Older saves get their achievements on load (rules read the save state; no file from an older version is needed).
- Tests: ctest `achievements` checks every table row at its goal and that `scenario_achievements_all` unlocks every key;
  that scenario writes each condition into memory one step a second (unlock frame = write frame + 59); `_dungeon_clear` (the
  game itself marks Drenched Bluff cleared at 7920 after skipfloors); `_old_save_guild`, `_old_save_none`, `_unlock` (older
  saves); `_release_cheat`; `_launcher`.
- Trap (2026-12-01): a test save unlocks achievements on load, and the pop-up covers pictures: scenarios with a `shot` that
  are not about achievements need `setting interface.achievement_toasts=false`. Windows animate in real time while scenario
  frames are unpaced: before a UI-script picture of a window use `sleep:MS`, not `wait:N`. Run all scenarios after a UI change.
- `tools/scenario_test.py`: `ui FILE` (a --ui-script; its shot:NAME pictures compared as ui_NAME), `launcher` (fake launcher on
  a Unix socket, launcher.log), `expect_launcher REGEX`.

## Item ledger (branch `online`) - 2026-12-02
- Online (spec 1c): `server/` (README there; ctest `online_server`), `online_sync` (pure; `<save>.online` = what the
  server has), `http` (curl / WinHTTP; ctest `http`), `online.{hpp,cpp}` (thread; account in
  `<data>/online-account.txt`). Settings `online.enabled` / `online.server`; F1 > Settings > Online. Scripts, replays,
  dumps and read-only saves never send (`EOS_ONLINE_LIVE=1` for tests). Scenarios `online_*` use the runner's fake
  server (`server`, `expect_server`, `file`, `absent`).
- Trap: the UI's `settings_changed` is applied a frame later; anything started right after `commit()` runs before it.
- `<save>.ledger` beside the save: an ID, origin and end state for every item (bags, storage, floor). Reads the game only;
  the save is unchanged. A damaged or newer file is kept as `.ledger.bad`. A snapshot per written save (the last 16),
  picked by the save's hash. File format 2 (snapshots after the first store only changed states); version 1 is read.
- Code: `game/src/item_ledger*.{hpp,cpp}` (pure logic and file), `ledger_hooks.cpp` (guest layout and hooks, hooks.txt
  "Item ledger"), `ledger_origins.txt` (which game call means shop, sale, swap, box; open gaps in its header).
- `EOS_LEDGER_TRACE=1` logs `new` / `move` / `end` / `commit` / `run` lines and `callsite <overlay> <address>` for calls
  not in the table. Tests: ctest `item_ledger` and `scenario_ledger_*` (the `again` directive runs a second time on the
  same save).
- Not done: deploying a server, team snapshots, invasions. Held items in town were not looked at (in dungeons they are bag items).

## Seamless play (branch `online`) - 2026-12-11
- Turn sync traps: leader pointer 0x0235415C; every action runs through 022ECE38, talking and looking never get there;
  walking must be pressed, not written; a joiner with `--read-only-save` brings no character.
- `coop_run.cpp` (package, restore, seed), `main.cpp` `seamless_dispatch`/`run_tick`; netplay mail + `Session::Carrier`.
- Trap: the input thread calls `Rand16Bit` every frame, twice with a button held; games that reached a dungeon by other
  ways drift without taking those draws back. Lockstep must start before local input can change timing (first floor).
- Debugging a mismatch: dump `net_hash`'s bytes on both sides and compare by section; log `Rand16Bit` callers (r14).
- Test switches: `EOS_SEAMLESS_VOTE=join|stay`, `EOS_SEAMLESS_SHOT=png` (real window, then Enter).

## Online play (branch `online`) - 2026-12-16
- `docs/COOP.md` "Online play". Layers: `skyonline::Service` (finder, friends; own threads), `skyonline::RelayLink`
  (E2E over UDP; game thread, never blocks), `online_play::Play` (one visit: ticket -> link -> `netplay::Session::Carrier`),
  `main.cpp` (`connect_coop`, `online_play_tick` every frame also while waiting, `online_session_tick` between frames).
- Trap: the server facts that shape reconnecting: the relay drops a member idle for 30 s and closes a room whose host is
  idle; netplay gives a silent peer up after `kLinkTimeoutMs` (30 s).
- Tests: `netplay_online`, `seamless_online` (`tools/online_server.py`; build the server first).
- Peers are strangers: what they send is checked in `coop_peer.cpp` / `netplay.cpp` (ctest `coop_peer`; after touching a
  parser also run it under the sanitizers: `g++ -std=c++20 -g -fsanitize=address,undefined -Igame/src -Iruntime/include
  tests/test_coop_peer.cpp game/src/{netplay,coop_peer,coop_run}.cpp`). What stays unchecked: `docs/COOP.md` "Security".
- Trap: never compare netplay error text (a refusal is the host's own words): use `netplay::End`.
- In the worktree `wt/port-online` `./dev port ...` does not apply (it builds `port/`): from the workspace root
  `./dev x bash -c 'cd wt/port-online && cmake --build build-rel'`, ctest the same way; server `./dev server build
  --release` and `./dev server test` from inside the worktree.
- **Open requirement (owner, 2026-12-16): reconnecting to a running dungeon**, co-op and seamless, also after a crash or
  restart: the AI holds the character meanwhile, the returning player takes the controls back. Not built (today: a drop
  under 30 s stalls and resumes; longer, or a restart, means out). Design first: how the returning game gets onto the
  same floor state (snapshot or replay, to be tested); the server drops an idle member and closes an idle host's room
  after 30 s, netplay takes no seat back after `begin()`, and `resume_host` / `resume_join` are never called.
- Late joining into a dungeon is not supported (co-op: nobody joins later; seamless: only the vote at dungeon start).
- Next plans: the reconnect design; plan 3 (in-game well menu, stub
  `docs/superpowers/plans/2026-12-15-online-well-menu.md`).

## Co-op turn indicator (branch `online`) - 2026-12-18
- Pill at the top centre of a co-op / seamless dungeon: `game/src/coop_turn.{hpp,cpp}` (pure `turn_state`, `TurnTracker` 6-frame hold, words,
  colours; unit test `turn_state`), `main.cpp turn_update()` (inputs every frame), `TeamPanelView::turn`, `overlay::Layout::turn`, drawn in
  `Overlay::update_team_panel` (`.turn-pill` in overlay.rcss). Setting `interface.turn_indicator`. Details: docs/COOP.md "Turn indicator".
- Hooks only *record*: `cfie::coop_input_phase` (`note_leader_frame` sets, `eos_tc_partners` clears), `coop_acts_mask`
  (`coop::fraction_acts`, taken as the first player's turn begins: the speed table's fraction is already the round's then; taking it
  at the end of the first turn showed the previous round's mask), `turns::answering_player()`, `turns::gone()`. Nothing reads them back.
- Trap: `CalcSpeedStageWrapper` (0x02300978) *stores* the stage (monster + 0x110) - an indicator must not call it; `fraction_acts` reads the field.
- Trap: a menu does not run SetLeaderAction's loop hook, so a frame stamp would read "moves resolving" while a player is in a menu; the
  phase flag does not. Trap: acting slot stays 0 through the enemies' turns; only `coop_input_phase` says input is awaited.
- Test by trace: `EOS_COOP_TRACE=1` prints `coop: turn bar: <state> [chips] "<headline>" names ... (frame N)` and `coop: turn bar names ...`;
  scenarios `coop_fight`, `coop_turn_menu`, `coop_guest_character`, ctest `netplay_rooms` (`--expect-host/--expect-guest`).

## Co-op online (branch `online`) - 2026-12-11
- Own characters `coop_character.cpp` (+ main.cpp `bring_home`/`keep_result`), town `coop_ground.cpp`, ready check
  main.cpp `ready_check`. Test switches: `EOS_TEST_CHARACTER=<.coopchar>`, `EOS_TEST_GUEST_ITEM`, `EOS_COOP_NO_READY`.
- Trap: ground actors only move with a hanger set (+6); attribute 0x100 is actor collision, 0x40 walls.
- Trap: scripted test steps reach guests only through `record_step`; `acting`/`--story-point` go to both as arguments.

## Co-op (branch `coop`) - 2026-12-01
- Design and state: `docs/COOP.md`. Hooks in `game/src/coop_hooks.cpp` (hooks.txt "Co-op"; every new hook also needs its
  name in cfie_hooks.cpp's hook table or the module refuses to load: "the game module needs the hook ...").
- Trap: never set display_data::camera_target (dungeon+0x1A22C) to a non-leader each frame: the game pauses to point it
  back, timing changes and lockstep breaks. Change only the camera position stores (UpdateCamera, EU 0x022E38FC..24).
- Co-op 2b: on player 2's turn no DisplayActions / camera move (`eos_coop_skip_*`); the input switch happens in
  `eos_tc_partners` (`coop::switch_to`) because no frame passes between the two turns any more.
- Co-op fight test: `scenario_coop_fight` (Shellos on B1F after ~1840 frames of both passing). `go N` and its stairs
  position were broken until 2026-12-01 (one frame long; 32-bit read of 16-bit coordinates).
- Co-op 2c: free roam passes are recorded (`pass N`); `EOS_COOP_TRACE=2` adds the router's state every 60 frames.
- Co-op camera: halfway between team slots 0 and 1 (`camera_at`); `EOS_COOP_CAMERA_SLOT=N|mid` overrides. Other co-op scenario goldens not refreshed yet.
- Co-op input: `coop_route` (main.cpp) swaps in player 2's controller on slot 1's turn; the first frame of a new turn is
  cleared guest-side (`coop::note_leader_frame`), otherwise input lands on the previous member. `EOS_COOP_TRACE=1`.
- RAM diff recipe: `--dump-ram-at-frame N FILE` (repeatable) in two runs, compare the dungeon struct (`[0x02354138]`,
  0x2D000 bytes); `../work/coop/cam.sh` / `diff.py` (SCRIPT=, DUMPS= env).

## Dungeon / text speed (QoL tier 1) - 2026-11-26
- First-start greeting (2026-11-29): `ui::make_greeting()` in ui/preset.cpp, shown from `attach()` before the presets while
  `interface.greeting_shown` is false (`greeting_pending`, skipped by test runs like the presets; `--first-run` resets it).
- Links/folders from UI buttons: `ui::open_link` / `ui::reveal_path` (clipboard + note on failure). The dev container has no
  xdg-open: `./dev game` relays links to the host (container/xdg-open-relay + `open_relay` in ../dev); `./dev x` runs have none.
- `game.dungeon_speed` 1-4 (Settings > Game, bindable action `dungeon_speed`, default key D) and `game.text_speed` 1-4/instant: hooks in
  `game/src/speed_hooks.cpp` (hooks.txt "Speed"), sites from eos-eu-speedup. Walking multiplier, message pause, floor card, fades, camera
  pause are point hooks on registers; projectiles skip `bl AdvanceFrame` (`jump`); UpdateAlertBox / SwitchAnimationControlToNextFrame are
  `instead` hooks that call the function n times (`busy` guard). "In a dungeon" = AdvanceFrame (ov29) ran within 2 guest frames
  (FRAMES_SINCE_LAUNCH EU 0x022A3E8C), so ground cutscenes keep their timing. Both are emulation settings (`# require`); at 1 every hook
  is a no-op, so old dumps replay exactly. Test: `work/qol/run2.sh` (walk 1x = 74 frames, 4x = 20, same tile).
- Fewer pauses (same file): SkyTemple patches as hooks; a replaced `mov rX,#n` = point hook on the next instruction setting rX, a nop
  run = `jump` over it, a conditional one reads `c->z` (NtrCpu has the flags). Find a patch's sites in skytemple-files
  `_resources/patches/asm_patches` (Frostbyte's are a submodule: github.com/Frostbyte0x70/EoS-asm-patches `src/`).
- Skip the intro (`game.skip_intro`, default on): the opening movie is a ground script, level T02A scenes 01-04 (title = T02A05); Start
  is OR'd into the input every 60 frames while `scene_key_.script` is one of them (`is_intro_script`, main.cpp), live play only.
- Move keys (actions `use_move_1..4`, keys 1-4; script step `move N`, recorded like the cheats): `eos_move_key`, a `jump` from
  SetLeaderAction's per-frame button checks (EU 0x022F2694) to the L+A "use the set move" path 0x022F24D4 with r4 = slot (r9 = the
  leader's monster data; +0x124 + 8n bit 0 = slot used). Test: `work/qol/move.txt` on Drenched Bluff ("used Tackle!" at 9030).
- CI (`.github/workflows/build.yml`): reproduce the Windows test link locally with a cross-build of the tests (cmake -B build/wintest
  -DCMAKE_TOOLCHAIN_FILE=cmake/windows-cross.cmake -DXWIN_DIR=$PWD/build/pkgcache/xwin-sdk -DFFCC_BUILD_TESTS=ON); difftest with
  `pip install unicorn` in a venv. The difftest stub must act as the module host (ntr_game_load).
- Trap: RmlUi box-shadow textures differ by a few levels between runs under SDL_VIDEO_DRIVER=offscreen; picture checks use
  `tests/image_diff A B MAX_PIXELS MAX_DELTA`, not exact hashes. `EOS_UI_LOG_ALL=1` prints RmlUi info messages.
- Single layout auto main screen (video.cpp `Presenter::track/layout`) counts presented frames, so a live map load can switch to the
  other screen where an unpaced replay does not; screens with a Controls chart (fn 0x02030204) are excluded (`set_chart_screens`).
  Cutscene entrance parking (`wide_entrance`) is off while `cfie::free_walking` (script request/3|5).
- Trap (2026-11-27): a native BG provider must not read live guest VRAM: RenderScreen composites a section before the writes since
  the last scanline are uploaded. Read `BgLayerView::vram` (the compositor's copy, `SkyPcShadowBgVram`). Symptom was a one-frame
  chunk jump of ground maps while walking (dump bug-20261127-091735-21320; replay recipe `work/bd1/run.sh`: copy the dump's last
  settings-N.ini fresh each run, a run saves changed settings into its --data-dir).
- L + A/B/X/Y moves (`game.move_combo`, off): point hook `eos_move_combo` at the top of SetLeaderAction's per-frame loop (EU
  0x022F1AC0, after AdvanceFrame's `b`): with L held, A/B/X/Y are cleared from DUNGEON_BUTTON_INPUT (0x0237D294: +0 held, +2 pressed,
  +4, +6/+8 released) and a new press (pressed and not held on the last leader frame) sets `cfie::request_move`, used by eos_move_key
  the same frame. Guest-side, so replays need no extra step. Test: `work/qol/comborun.sh cb2 ../work/qol/combo2.txt 9330 --set-at-frame 1 game.move_combo=true`.
- Native menu text size (game_ui.cpp): from the width scale (`pl.w / nm->width`), capped by the row height; a menu that cannot grow
  in height (overlap) still grows sideways (main.cpp kWide), so 3- and 4-row menus of one window read the same.
- Complete Team Control (`game.team_control`, off by default; speed_hooks.cpp `eos_tc_*`, hooks.txt "Complete Team Control"): Cipnit's
  patch as 17 hooks (EU addresses from its `cipnit_asm_mods/common/offsetsEU.asm`). Start on the first member's turn switches manual
  mode (host state, toast via `cfie::team_control_note`). The partners' turn start (RunFractionalTurn 0x022EC728) has two jump hooks
  one instruction apart, because the patch continues either at the round start (0x022EC6C0) or at the enemies' turns (0x022ECA44).
  Test: `work/qol/tc.txt` (Start at 9000, then D-pad) on Drenched Bluff: toast, HUD alternates 33/35 HP, partner no longer follows.
- Exp. Share (`game.exp_share` = 0/25/50/100 percent, off by default; speed_hooks.cpp `eos_exp_share*`, hooks.txt "Exp. Share"): the
  AddExperienceShare patch as 5 hooks. After the team's AddExpSpecial loop (ApplyDamage 0x0230B238, r5 = exp) every valid assembly member
  (TEAM_MEMBER_TABLE_PTR 0x020B138C, 0x44 each, skip slots 2-4) below level 100 gets the share; the level check (0x02303228) then also runs
  with 0 pending exp for team members, so stored exp levels them up on their next dungeon. Not ported: the patch's ov19 Spinda drink change
  (a level drink adds the missing levels too). `--set-at-frame` keys need the `game.` prefix (`game.exp_share=100`).
- Push allies (`game.push_allies`; speed_hooks.cpp `eos_push_ally`/`eos_push_swap`, hooks.txt "Push allies"): the PushAllies patch.
  The leader's swap path (SetLeaderAction 0x022F3034; r6 = leader, [sp+0x14] = ally, fp = leader info) instead tries to push the ally
  (straight, the diagonals ahead, the sides; chains of up to 4) and continues at 0x022F30FC with r0 = pushed. B held keeps the swap.
  Guest helpers get pointers through space taken on the guest stack (r13 -= n, call, r13 += n); text the ROM lacks is logged that way
  with LogMessageWithPopup (0x0234C0BC) instead of replacing a ROM string.
- Trap and floor options (speed_hooks.cpp, hooks.txt "Trap and floor options"): `game.partner_traps` forces r0 = 1 at
  CheckNonLeaderTile 0x023061CC (trap revealed?); `game.pitfall_tweak` sets floor -= 2 after ApplyPitfallTrapEffect ends the floor
  (0x022EF2BC) when DungeonGoesUp, skips DisplayUi until the fade (0x022E0570); `game.no_one_room_mh` skips the GenerateMonsterHouse call
  at 0x0233D418.
- Starter options (speed_hooks.cpp, hooks.txt "Starter options", overlay 13): `game.starter` overrides the three reads of
  STARTERS_HERO_IDS (0x0238CBF8, index personality*2 + gender at quiz state 0x0238D9E0 +0x5F) and the reveal string id (0x0238B900:
  the string of a personality with that starter); `game.same_type_partner` skips the type filter's `bne` at 0x0238C48C. Test with
  `work/qol/run9.sh NAME tests/eos_opening_smoke.txt 19520 500 game.starter=4` (reveal at ~18900, partner list at 19500).
- Custom text and Appraise all (speed_hooks.cpp, hooks.txt "Custom text"/"Appraise all"): `eos_custom_string` (instead of
  GetStringFromFile 0x02025A54) returns `custom_text(id)`: our ids from 0xFF00, or a stand-in for a game string while a feature
  runs. Menus built with CreateSimpleMenuFromStringIds copy their entries, so extra entries can sit on the guest stack
  (`eos_appraise_menu`). Recipe to open a shop menu without walking there: call its Load...Overlay (ov11, e.g. LoadXatuAppraisalOverlay
  0x0230D754) from a ground hook and write 0 to 0x023257DC (the script's "menu result taken" flag) every frame after.
- Skip cutscenes already seen (`game.skip_seen_scenes`, off; main.cpp `scene_skip`, speed_hooks.cpp `eos_ground_repeat`): a scene is
  an acting request (`request/6/LEVEL/NAME`, screen_survey script key) and runs until a request of another type than 9 (its own
  first line, supervision_LoadStation, makes the request read type 9). Seen names go to `seen_scenes.txt` (data folder;
  `EOS_SEEN_SCENES=FILE` for tests, also under an input script). While a seen one runs: unpaced, silent, A every other frame on a
  shown dialogue, and GroundMainLoop's logic block (EU 0x022E98D4-0x022E98F0) 15 more times a frame (`jump` on the back branch
  0x022E98F4). Any window not known to be display-only (window_kind) stops it. Recorded as the step `sceneskip N` (replays
  exact: state hashes equal over 2200 frames). Test: `work/qol/scrun.sh` with `--acting-at-frame 1 common/EVENT_M05_01_02`.
- Auto-explore (action `auto_explore`, key E; step `explore 1|0`): `eos_auto_explore` (speed_hooks.cpp) runs from eos_leader_cheats
  each frame of the leader's wait; it only picks the step, `cfie::explore_dir`, and main.cpp presses that D-pad direction next frame
  (setting the walk action directly skipped partner swaps; monster +0x4E = 1 is the "walk, pick up" flag, 0 a B run). Tiles:
  `[dungeon + y*0xE0 + x*4 + 0xD2E4]` (GetTile's table), +2 bit 1 visited, +8 walkable directions per mobility, +0xC monster,
  +0x10 object (type 2 trap, +0x20 visible; 3 item). `EOS_EXPLORE_TRACE=1` logs steps, `EOS_EXPLORE_IGNORE_ENEMIES=1` (testing).
- Item details (`interface.item_info`, item_info.hpp/.cpp): the highlighted item = the last short description read through
  GetStringFromFile (string 12107 + id; names 6776 + id, long descriptions 10707 + id, 1-based); main.cpp `item_details` places the
  panel (`#native-info`, game_ui `set_item_info`, placement.pad = font px). Bag: `[[0x020AFF70] + 0x384]` points to the 50 items (6
  bytes: flags bit 0, holder, u16 count, u16 id). Move data table `[0x020AFFB0]` (26 bytes a move: type +2, PP +8). IQ skills: the
  advanced menu's selected row (lines[row_line + selected]) matched to IQ names 9959 + id; description 10028 + id.
- Move stats (`game.move_stats`): `after` hooks eos_move_stat_accuracy / eos_move_stat_power on SetStringAccuracy 0x020245C0 /
  SetStringPower 0x02024688 append the number to the star string (only when it starts with "[", i.e. stars). Recipe to reach a move's
  Info in Drenched Bluff: `work/qol/ms3.txt` (X, A, A, Down x4, A, Down).
: ctest background_audio measures the intro's music while unfocused and
  drives the window with `--ui-script` (no input script = live play, so the intro skip would press Start).
- Tier 2 bug fixes are not needed on EU: FixEvolutionGlitch is NA-only (EU ov16_0238CC64 already copies with StrncpySimple, 10);
  FixMemorySoftlock / AntiSoftlock only matter for hacked ROMs (big sprites, broken scripts).
  Trap: `cfie::events.title_bgm_started` is never set, so the logo skip always runs to kMaxLogoSkipFrames (900) or the first input.

## Dungeon menu layout and mission tracker - 2026-11-29
- X menu in a dungeon: main.cpp `dungeon_menu` (menu centred, info bottom middle, tracker right; `EOS_NO_DUNGEON_MENU_LAYOUT=1` off).
  Tracker: mission_tracker.cpp (Job List `[0x020B13BC]+0x100`, 8 x 0x20; dungeon +0x748/+0x749/+0x751/+0x798), test jobs with
  `EOS_FAKE_JOBS`. Windows keep clear of the cards and map: `menu_layout::clear_of` (right, down, or narrower), else cards move to a
  free place (team_update). Map under menus: `cfie::minimap_kept` (hook-side, replay-safe).
- Trap: GetAcceptedMission loads the word at MISSION_DELIVER_LIST_PTR + 0x18 (= MISSION_LIST_PTR), not through the pointer.

## DS comparison window (debugging) — 2026-11-19

- F1 > Debug > Rendering > **DS comparison window** (or `--ds-compare` / `--ds-compare-at-frame N`): a second skypc process shows
  the original DS game (two 4:3 screens side by side, `show_original`, 30 fps 3D, muted, read-only save; `follower_view` in
  settings.hpp) next to the single-screen window, in lockstep. Code: `game/src/ds_compare.{hpp,cpp}`, `SdlHost::toggle_compare`
  / `follow_frame` (main.cpp).
- How: the leader writes a bug-dump checkpoint of the current frame to `<data>/compare/` (`checkpoint_files`, shared with
  finish_report) and starts itself with `--load-bug-state <that>/state.sky --follow-input`; the follower replays unseen to the
  checkpoint (memory MISMATCH there is expected: the aspect changes guest code), then takes each frame's final input (buttons,
  presses, touch, stick as float bits, analog mode, cheats) from stdin (SDL process pipe). EOF = quit; the leader polls the
  process every 30 frames. Paced by the input (follower unpaced). Testing: `EOS_DS_COMPARE_ARGS="--shots DIR A B STEP"` is
  appended to the follower's arguments.
- Limits: emulation settings changed after the window opened (cpu speed, fast loading) are not sent (reopen it); the two can
  drift where wide-only guest code differs (camera clamps, tile counts, key-read latch).
- Trap: this machine has `LC_NUMERIC=de_DE` and a library switches the locale while the program runs (seen mid-run in the
  follower): `%f`/`%g` text then uses a decimal comma. Never put floats through printf/scanf text that another run parses;
  input_script's `analog` uses to_chars/from_chars now (ctest input_script also runs under de_DE).

## Story jump (testing) - 2026-11-25
- `fit` rows in scene_layouts.txt also fix the camera (clamped inside the map); `./dev x` cannot read dumps under ~/.local/share: copy them to work/ first.
- A dump from an older build: `--load-bug-state ... --ignore-bug-state-version` pauses at the checkpoint (never reaches `--exit-after-frames`).
  To look at frames, replay `inputs.txt` with `--input-script`, `--save-file <copy of initial.sav> --read-only-save` and a `--data-dir` holding
  the dump's last `settings-N.ini` as settings.ini, plus `--shots`. `work/` is git-ignored (screenshots/saves never go in git).

- F1 > Debug > Story, `--story-point SPEC` (`9`, `9.2`, `r9`, `r9:11`) or `--acting-at-frame F story:SPEC`: sets SCENARIO_MAIN / BIT_FLAG[3] /
  DUNGEON_ENTER and lets the game's EVENT_DIVIDE run (at Continue, or requested from free walking). Table `game/src/story_points.txt`
  from `tools/eos_story_points.py`. Verified at Continue for chapter 11 (user); other paths untested. SCENARIO_MAIN N = the game's "Chapter N-1" (1 = prologue); the Story tab shows "Chapter N-1 [story N]", specs stay N. On a dungeon floor the jump waits for ground mode (dungeon quicksaves cannot jump at Continue). Free walking = F4 3 (Enter) or 4 (station) with EC 0; `EOS_STORY_TRACE=1` shows the fields. GPU leak check: amdgpu `/proc/<pid>/fdinfo` drm-memory-vram while `--set-at-frame F display.aspect=...` cycles widths (each width = a new GLRenderer). Test saves: `port/scenarios/eos-*` (git-ignored, copied from the Ventoy stick); use a copy and an absolute `--save-file`.

## Scene jump (testing) — 2026-11-19

- Script source: `tools/eos_decompile_scripts.py ROM /tmp/exps/out` (skytemple-files in `/tmp/stvenv`, user allowed 2026-11-19)
  -> `COMMON/unionall.exps` (story router EVENT_DIVIDE, routines EVENT_M*), level scripts per folder. 492 of the 518 main-story
  scenes are played by unionall routines (`supervision_ExecuteActing`); the rest look unused (m01a01xx, m22a030x).
- Survey a chapter step: `tools/eos_story_survey.sh EVENT_M12_01 /tmp/story/EVENT_M12_01` (then `tools/screen_survey.py`).
- **Story routines:** `--acting-at-frame F common/EVENT_M05_01_02` (any name of the ov11 common-routine table EU 0x0231D208,
  {u16 id, u16 type, char* name}, 701 entries: EVENT_M00_01 .. EVENT_M26_01_08, EVENT_S*/N* special episodes,
  GOTO_SCENARIO_DUNGEON, EVENT_DIVIDE_NEXT_DAY_FUNC, ...) replaces Continue's EVENT_DIVIDE (common/60) request with that
  routine: the story's own scene chain runs (maps, actors, top screen, story variables), from any ground save
  (`scenarios/eos-town`). Started from free walking instead, the scenes run with MASTER_BRIGHT 0x8010 (black).
- **Single scenes:** `--acting-at-frame F LEVEL/SCENE[/N]` (`V05P01A/M05A0102`; files `../pmd-sky/files/SCRIPT/<LEVEL>/`) queues
  one scene (ExecuteActing, type 6) at the next free-walking frame; only the first lines show, then black (same fade cause).
- Trap: a scene row's show= covers the whole script, which can run for minutes while its map/picture is on top for seconds;
  show=top therefore gives way to a non-blank bottom while the top is blank (video.cpp `Presenter::layout`). Check a show=top
  candidate's whole run (`/tmp/story/<routine>/frames`, every 600 frames), not only the two-screen frames.
- Level table EU 0x020A5BD8 (pmdsky-debug LEVEL_LIST 0x020A4CEC is its name strings). Save script vars at save offset 0x38
  (checksum over 0xB65C bytes per copy); Continue does not read GROUND_ENTER/MAP from there.
- The user's own save (`~/.local/share/SkyPC/ExplorersOfSky/saves/c2sp.sav`) has no adventure (top menu: New Game only).

## Dungeon weather — 2026-11-09

- RenderWeather3D tiles 3 x 3 of 128 px from a scroll of -128..0: only 384 px wide. `eos_weather_columns` (point hook after each
  row's columns, EU ov29 0x02339750) adds columns into both sides; key `weather`. Render3dElement64 copies the element, so one
  tile can be moved and drawn several times.

## User retest fixes — 2026-11-07 (night 8)

- Still pictures are per engine (`cfie::still_picture[2]`, `shown_still_picture()` in main.cpp): only a picture on the shown screen's
  engine keeps the picture 4:3. Trap: the sunset sky over the guild front (bg 339) and the cutaway sky (bg 341) are story pictures
  on engine B; checked for both engines they kept the guild 4:3 until ground mode ended. `EOS_PICTURE_TRACE=1` prints on/off.
- Talk box page turn: the game scrolls the finished page up out of the box (Model::scroll) before the next prints; `TextPage::scrolled`
  (px since the last glyph) -> game_ui slides the page as last drawn (class `scrolling`: RmlUi needs `overflow: hidden; clip: always`).
- Entrances use `entrance_reach()` (= max(side_reach, reach_extra)): a scene after a 4:3 picture places its actors before the
  picture widens. Ground bubbles (EU ov11 0x02315C58) wrap in screen coordinates: point hooks widen the wraps (key `bubbles`).
- Agent runs: always `SDL_AUDIO_DRIVER=dummy` (user: no sound from background runs).

## Map edges — 2026-11-07 (night 7)

- Past a ground map's end: black (`Presenter::set_map_edges`, shader `uEdges`); the edge frame (steps/blur/mosaic) is gone (user).
  Exit sides: `eos_ground_camera_clamp` (after hook, ov11 0x022EBD30) clamps camera 0 (0x02389D38 +0x48) so the picture's edge
  meets the map's; key `exits`. Trap: clamp the camera table, not the map_render's `pos` (actors do not follow that).
- Trap: old dumps without behaviours.txt need `EOS_REPLAY_NEW=1` (tools/eos_dump_run.sh sets it) or they report MISMATCH.

## User bug pass — 2026-11-07 (night 6)

- Centred talk text (`game_ui.cpp`, dialogue): game rows kept, start fixed per row while printing (`centre_start_`,
  `centre_ratio_`); `EOS_UI_CENTRE_TRACE=1`. Scene layouts: `other=talk`. Still pictures: `story_pictures.inc` (key `pictures`);
  map windows drawn for `cfie::reach_extra` (key `reach`); `show_frame` holds the first frame after a width change (`EOS_HOLD_TRACE`).
- Traps: a dialogue journal is empty for a frame between pages (the box stays); advanced menus' +0xC4 is the last page's row
  count; the "forget a move" list (0x02030DDC, count 0) has its row arrow only in the input cursor context (kind 1/2);
  the render width changes a frame before the GPU's 3D follows (hold that frame); `--dump-ram-at-frame` writes `.io` (BG regs).

## Arrange dungeon HUD — 2026-11-07

- Settings > Interface > Arrange dungeon HUD (`ui/hud_arrange.cpp`): drag/resize team cards and map(+floor tab); positions in
  `display.hud_cards_at` / `display.hud_map_at` (thousandths of the free room, `auto` = left column), sizes in team_size/minimap_size.
  Geometry stays in `overlay::layout` (`cards_at`/`map_at`, `map_group`, `position_of`; ctest `overlay_layout`). Test:
  `tests/eos_hud_arrange_ui.txt` (header has the command). UI-script `move:X,Y` drags.
- Traps: in game runs a `--ui-script` needs `--mix-real-input`, `until:frame=N` (not `wait:N`: it counts presented frames, few when
  unpaced) and `key:4` for the Interface tab (5 on the start screen); give `--exit-after-frames` room, sleeps are wall-clock.
- User decision: the game's Controls charts (top screen) are never shown; second-screen content only for atmosphere/maps.

## Menu columns — 2026-11-07

- Open menus spread over the whole window: `eos::menu_layout::arrange` (pure, ctest `menu_layout`) called at the end of
  `place_native_ui` (main.cpp) overrides the placements of menu()/list()/moves/collection/rich/advanced/textboxes. Stable
  geometry on purpose (reference scale + fixed anchors): windows of one menu open over several frames, a content-dependent
  scale jumped for a frame. `EOS_MENU_COLUMNS_TRACE=1` prints each decision; `EOS_NO_MENU_COLUMNS=1` / F1 > Debug "Menu columns".
- Traps: native panels draw the game's layout scaled by width (rich_panel, textboxes): keep DS proportions, never reflow; a lone
  menu (title New Game) shows a frame before its help box, so lone menus keep the game's place; 4:3 pictures keep the game's places.

## Scene layouts — 2026-11-07

- Table `game/src/scene_layouts.txt` (compiled in; `scene_layouts.txt` next to settings.ini replaces it; `EOS_SCENE_LAYOUTS=FILE`
  in tests): rows `chapter=M[.S] map=N enter=N ovl=N show=top|bottom|both|auto other=overlay|hide|talk # note`, first match wins.
  `show=both` (2026-11-27): both screens stacked as on the DS while both are in use (`Presenter::set_scene_both`); the change
  between one and two screens glides (0.8 s, `step_glide` once per emulated frame from update_scene_layout, so replays match).
  Stacked width: `cfie::engine_room` (art past each screen's sides, `EOS_ROOM_TRACE=1`) caps `wanted_extra`; soft seam `draw_seam`.
  Talk boxes while stacked (2026-12-07): beside a narrow pair that glides left (`menu_layout::side_talk`, `set_scene_aside`), else
  slim at the window bottom. Picture references taken just after a message are mid-glide.
  Key from the script variables (SCRIPT_VARS_VALUES EU 0x022AB9EC: +0x34 GROUND_MAP, +0x30 GROUND_ENTER, +0xBC SCENARIO_MAIN).
  `EOS_SCENE_TRACE=1` prints each scene change and its row; `EOS_NO_SCENE_LAYOUTS=1` or F1 > Debug > Game windows > Scene layouts off.
- Code: `scene_layout.{hpp,cpp}` (parser), `SdlHost::update_scene_layout` (main.cpp), `Presenter::set_forced_main` (no inset
  then), `place_native_ui`'s `rect_for` maps a hidden screen's window onto the shown view. Presentation only: state hashes equal.
- Trap (2026-12-01): job boards. GenerateDailyMissions (EU 0x0205E94C, run by GroundMainNextDay on a dungeon return) does
  nothing until PERFORMANCE_PROGRESS_LIST[3] (script vars 0x022AB9EC + 0x18F, bit 3) is set by chapter 3's M03A0506; a
  story jump past it leaves the boards empty for good ("Job Bulletin Board" red). Board save: `scenarios/eos-board`
  (eos-drenched-bluff's save after chapter2_to_3, patched: flag 3, Mt. Bristle open/conquered, DUNGEON_REQUEST_LIST 1-4 = 7 jobs); route to the B1F board
  with `--story-point 6`: `../work/jobboard_probe/route_eos_board.txt` (~18000 frames). DUNGEON_REQUEST_LIST (var +0x237, save +0x26F) decides which dungeons get jobs.
  Save file patching: script vars at save offset table+0x38 in both copies (0x0, 0xC800); checksum u32 at the copy's
  start = sum of u32 words from +4 to +0xB65C. `--poke-at-frame F ADDR VAL` writes a guest byte (after Continue: ~780).
- Job Summary (2026-12-04): job lists are a collection menu on screen 0 plus a TextBox on screen 1 (28x20 tiles; its callback
  at contents+4 is 0x0206A058 or 0x02069E84, Window::mission_details). Single layout draws a copy beside the list
  (menu_layout::beside_summary, main.cpp place_native_ui; `EOS_JOB_SUMMARY_TRACE=1`, `EOS_NO_JOB_SUMMARY=1`); no guest writes.
  The dungeon's Others > Mission objectives has no lower-screen summary.
- Trap (2026-12-01): menu flags. Advanced (0x0202C058) and collection menus keep their window flags at contents+0xFC; the input
  context's copy at +0x14 is not updated when Resume*Menu clears no_cursor (0x800000). Read cursor bits from +0xFC.
- Scenario tests can replay a bug dump: `dump NAME` (scenarios/NAME = the whole dump folder), steps at the dump's absolute
  frames after its checkpoint (EOS_POST_SCRIPT). Text drawn before the checkpoint is not in the native journals: reopen the
  window in the steps. The dump's own settings timeline wins over `setting` lines.
- Replay behaviours (behaviours.txt): anything the port writes into guest memory must be keyed by a "<name> N" frame (see
  `weather_from`, `ghosts_from` in main.cpp: 8 places), or bug dumps from older builds report a memory MISMATCH. Presentation-only
  changes (placement, colours, bar rule) need none.
- Native UI test suite: docs/NATIVE_UI_TESTS.md (checker `EOS_UI_CHECK=1`, `pair` pictures, coverage table, how to add a menu).
- Ground maps in tests: `acting enter/LEVEL` (a direct Enter request gives black screens; it sets GROUND_ENTER and runs common 60).
- ResumeAdvancedMenu clears the window's journal before printing again: a port-drawn slot must stay claimed meanwhile
  (`held_list` in native_ui_bridge.cpp, reset only when the window slot is made anew), or the game's list stays behind the panel.
- Any service menu in a test: `acting menu/OLD/NEW` (docs/NATIVE_UI_TESTS.md). Rules reach the journal from two routines:
  DrawHorizontalLine 0x02026034 and the [BAR] text tag's 0x02026354 (context r0: slot s8 +0, colour +0x110).
- Team selection menu 0x02031530 has the advanced menu's layout. Menu flag 0x400000 (partial_menu) is drawable. Both: "menus N".
- Journal page-turn rule (record_glyph): a TextBox glyph above the last one restarts the journal, except a column to the left and
  a row filling an empty gap below other text (the Adventure Record box prints "Name:" last).
- A scene with no row (automatic) overlays the hidden screen's windows too (2026-12-01): without it, top-first play
  (`display.swap_screens=false`) lost the save prompt after the first night (both screens black, prompt on the bottom).
  Test `scenario_save_prompt_first_night`. To find a scene's frames: `EOS_SCENE_TRACE=1` and shots every 10 frames.
- `script=NAME` matches the scene's main script request (`screen_survey::script`, GROUND_STATE_PTRS EU 0x02325834 +0xF4..;
  whole request or its last part, e.g. `M01A0103`). Survey of two-screen scenes: `EOS_SCREEN_SURVEY=FILE` (docs/SCREEN_SURVEY.md).
- Traps: overlay 13 stays loaded through all of chapter 1 (the questionnaire is SCENARIO_MAIN 1.0, not `ovl=13`); the script
  request changes a frame or two before GROUND_MAP; a native talk box leaves its screen black, so the automatic choice
  (blank screen hidden) hides it: that is what rows fix.
- W3 gates (merged 2026-11-07, docs/NATIVE_PRESENTATION_ROLLOUT.md): run the transition/weather smokes serially (two at once got
  killed, status 143); gates select the single layout themselves (`EOS_LAYOUT=default`); the Codex sandbox has no /dev/dri (software GL).
- Codex workers for port tasks: `../tools/codex_port_worker.sh <name> <prompt.md>` (sandboxed workspace-write, own worktree
  `../port-wt-<name>`); the sandbox cannot write the worktree's git index, so the orchestrator commits their work.

## Cheat keys — 2026-11-07

- In a dungeon: **Page Down** onto the stairs (+ stairs prompt), **Page Up** team +5 levels, **End** last floor / finish dungeon
  (not in boss fights). Actions `warp_stairs`/`level_up`/`skip_floors`; script steps `stairs`, `levelup N`, `skipfloors` (recorded).
  Code: `eos_leader_cheats` (cfie_hooks.cpp), hooks.txt `jump` at EU 0x022F3318.
- Trap: SetLeaderAction (EU 0x022F1890) waits inside its own loop (`mov r0,#15; bl AdvanceFrame; b +0x230`, EU 0x022F3318) and
  never re-checks the leader's action there; RunLeaderTurn runs once per turn. Code that sets an action from the idle wait must
  continue at the loop's exit 0x022F3324: new hook kind `jump` (point hook returning int, nonzero = goto target in the same function).
- Trap: GetStairsSpawnPosition writes 16-bit coordinates; reading 32 bits gives garbage upper halves.

## Debug menu — 2026-11-04

- **F10** (bindable action `cycle_view`, also F1 > Debug > View): DS view (layout side, top left, 4:3) -> 16:9 -> 21:9 single screen
  (`view_mode`/`set_view_mode` in settings.hpp). Old fixed hotkeys moved: Shift+F10 layout cycle, Shift+F4 side-screen position.
  The native dungeon HUD is single-layout only now (`hud_layout`, behind `redraws N`): **`tools/eos_smoke.sh` defaults to
  `--layout side`, so its runs show the game's own HUD; use `EOS_LAYOUT=default` to see the native HUD.**
- **Tab** (action `speed_up`): speed-up toggle, `game.speedup` = 2/3/4/8/0 (0 = unpaced, muted); timer pacing, <= 60 presents/s,
  audio via `SDL_SetAudioStreamFrequencyRatio`. Not a setting/guest state (per-frame hashes equal). Test hook `EOS_SPEEDUP_AT=<frame>`.
  Keyboard app actions ignore keys pressed with Shift (Shift+F10 / Shift+F4 are fixed hotkeys; before, F10's action overrode them).
- **F1 > Debug**: native vs original rendering per part, live; **F4** = "Show original rendering" (everything original). Settings keys
  `debug.show_original`, `debug.native.<part>` (default on; recorded in dumps). Details/evidence: top of EOS_STATUS.
- N3 coverage survey: `EOS_UI_ORIG_TRACE=1` lists windows with text the port does not draw (runs with frame counts),
  `EOS_UI_CLAIM_TRACE=1` each claim decision with its inputs. Off-mode gate vs an old build: `EOS_BEHAVIOURS_FROM=100000` (all keyed
  guest changes off in a normal run) + `interface.native_ui=off` + `--frame-hash`, compare column 2 (pre-N3 worktree `../port-df49752`).
- A new native window class needs a `part::` bit (native_ui_bridge.hpp), its claim mapping in `claimed_window_impl`, a `ui_part`
  gate in `place_native_ui` and a row in `DebugWindow` - or it cannot be switched back.
- Trap: zeroing a window's cells in the screen-0 map buffer only reaches the BG object if its rectangle is in the buffer's copy
  list (0x022AA39C + buf*0x904: entries x/y/w/h, count +0x900, max 16; EU sub_02029000/sub_02029054). Normal claims never needed it.
- Trap: every dungeon frame is split into compositor segments (lines 4-5; message boxes add more): providers that only take
  full-frame requests silently never substitute there. Native floors and sprites take segments since 2026-11-05.
- Dungeon monsters are 8bpp OBJs with extended OBJ palettes, uploaded from 4bpp WAN data (index = WAN palette row * 16 + nibble).
  ShouldDisplayEntity has its own camera rectangle (0x022E2F40 point hook); IsPositionVisibleAndOnScreen is a second, tile-based one.
- Wide pictures past the hardware map: `BgLayerReplacement::unwrapped`/`origin_x` (compositor `uUnwrap`); past `ffcc_ring_extra` a
  map layer without one is blank. Guest code keeps its own clamps; guest-visible widening needs a `behaviours.txt` key (`nativewide`).
  The game's reach (`cfie::view_extra` = `wanted_extra(true)`) never depends on the native world setting: off vs supported runs
  stay state-identical at every width (check with `--frame-hash`, column 2).
- Shadows (ground sub_02058AFC, dungeon DisplayMonsterShadow) are simple objects (AddSimpleObjToOam): x already cut to OAM's 9 bits, no
  WAN group. `eos::sprites::simple_object` announces the true x/y before the call; the journal makes a one-fragment `Group::simple`
  that the native pass draws from committed VRAM. Outside OAM's reach (-(256-w)..255+w, w = ffcc_wide_obj) they are parked at y 192
  (`objects` key), else melonDS draws them on the other side. Dungeon floor items (DisplayItem) the same (`eos_item_range`/
  `eos_item_object`), stat-change arrows (`eos_stat_arrow_*`) and thrown-item shadows (`eos_thrown_shadow`); widen_x/restore_x in
  cfie_hooks.cpp are the pattern for any further one (range test + template + AddSimpleObjToOam). Test aids: `EOS_SHADOW_TRACE=1` (also ITEM lines); `EOS_WARP_ITEM=n,dx[,dx2..]` (k-th warp: leader dx tiles right
  of floor item n; prints the floor's items); `EOS_TEST_ALL_IN_SIGHT=1` (dark floors: all in range in sight); `EOS_TEST_SIMPLE_DX=N` (items/stat arrows drawn N px further across); `EOS_CULL_TRACE=1` now also prints
  `FRAME n` marks after the checkpoint.
- Trap: `ntr::execution_context` is 64-bit; storing it in a uint32_t silently never matches.
- Trap: a ground picture shows the previous frame's camera: anything aligned to the map in the presenter uses the edges recorded one
  frame earlier (`shown_edges_`). In ground scenes engine A (the map) is usually on the physical bottom screen (`engine_a_on_top`).
- Trap: `ui_smoke` (ctest) uses the real display and times out when the desktop gives its window no frames; rerun with
  `SDL_VIDEO_DRIVER=offscreen` before suspecting a change.
- Trap: TextBox/dialogue journals restart on a glyph above-left of the previous one (page turn), except when it is left of all earlier
  text (a column printed after the one right of it, e.g. the dungeon team-info box); see `Model::record_glyph`.
- Trap: the dungeon minimap and window text share engine A BG1; never rewrite map cells blindly. World trace `serial=` counts provided
  frames, not game frames.

## W3 handover — 2026-11-03

- **W3 integration started:** native UI/HUD/world report gate and a forced wide 3D-darkness comparison. Commands,
  coverage matrix and default/viewport rollout criteria: [NATIVE_PRESENTATION_ROLLOUT.md](NATIVE_PRESENTATION_ROLLOUT.md).
- First gate verified: 26 existing ctests plus the isolated W3 report gate pass; implementation landed in shared commit `00ba26b`.
- W3 fades/replay follow-up: coverage-preserving RGB fades, completed-texture engine brightness/white endpoint,
  frame-driven wait/caret decorations and immediate guest selection styling. `game_brightness_gl` / `frame_presentation`
  cover pixels, coverage, buffer timing and host-clock independence. Natural gate: `tests/eos_native_transitions_smoke.py`.
- Final `/tmp/w3-deterministic-transitions`: 45000 exact state/picture hashes, 352 paired PNGs, four floors/boss/ground,
  natural black/white HUD/dialogue fades. Report PNG replays exactly; 29 ctests pass across report + remaining suite runs.
- `native_presentation_report` (ctest, requires the local Beach Cave quicksave) clicks Items in the native root menu,
  captures/extracts an F1 ZIP and checks its own RAM/clock in fresh processes at three sizes and virtual 60/144 Hz.
  `--window-size` now survives replay settings events; the recorded guest-width timeline stays authoritative.
- `python3 tests/eos_native_darkness_smoke.py /tmp/w3-darkness` compares 6400 exact state/picture hashes at 21:9 with
  native UI/HUD enabled in both world modes. `EOS_EFFECT_TRACE=1` witnesses actual original 3D darkness draws.
- **Next:** natural dark/weather fixtures and targeted masks/display capture; finish N3's common-window
  coverage/off-mode gate before UI defaults. Menus/world stay independently opt-in, and existing width/visibility caps stay.
- Trap: a replay can silently return to its recorded host size at a settings event; require actual PNG dimensions when
  checking different output sizes. Software-rendered report tests use the short dungeon fixture instead of the full opening.
- Traps: live master-brightness registers may be a frame ahead of the displayed texture; use `Frame::presentation`.
  Filters clip a zero-sized absolute-positioning parent; HUD needs explicit viewport bounds. Wall-clock CSS wait/selection
  animations make picture comparisons differ despite matching game state. Close replay progress before checkpoint pictures.

## W2 handover — 2026-11-02

- **W2 supported native sprite path implemented:** owned pre-cull WAN/animation/camera descriptors, independent bounded
  byte-assembly/palette assets and dynamic native submission inside the existing OBJ compositor. No OAM slots or packed
  coordinates are required for native fragments. Settings/contract/commands: [NATIVE_WORLD_SPRITES.md](NATIVE_WORLD_SPRITES.md).
- Exact replay gate: `bash tests/eos_native_sprites_smoke.sh /tmp/w2-check`; actual independent use is required. Model/GL
  tests draw 150 actors / 151 fragments without OAM, with owned palettes, both packed edges, atomic fallback, dense ordering,
  flip/affine/double-size/blend metadata and poisoned state. Wide combat + town evidence is at the top of EOS_STATUS.
- **Next: N3 coverage, then W3 integration/effects/viewport rollout.** Existing caller visibility/simulation/aspect caps stay;
  unsupported formats/effects and legacy HUD transforms retain the original or committed-group source. EU/OpenGL first.
- Traps: parameters may be on DTCM; new WAN assemblies reset their tile base; OAM is 112+16 slots per engine; GPU OBJ
  snapshots must distinguish pending/committed data. Palette policy is eligible only after the game's upload and a later
  GPU palette-commit version. D24 is needed for dense native ranks between unchanged original ranks.

## W1 handover — 2026-11-02

- **W1 supported pilot complete:** authoritative full dungeon-floor descriptors, world-coordinate grid decisions, loaded
  ground chunks and current-segment native source substitution before the existing compositor. Contract/fallbacks/commands:
  [NATIVE_WORLD_FLOORS.md](NATIVE_WORLD_FLOORS.md). No extra guest helpers or simulation changes; no new assets/dependencies.
- F1 > Settings > Interface > **Native world (experimental)**; `graphics.native_world=off|shadow|supported`, default off.
  `EOS_WORLD_TRACE=1` reports substitution/fallback. Unknown cells/effects, scene/commit mismatch and unavailable backends
  keep the original. Grid cells are owned only where the game's existing visibility decisions were observed. Aspect caps stay.
- Gate: `bash tests/eos_world_supported_smoke.sh /tmp/w1-check`. Final `/tmp/w1-final` has 6400 identical RAM/clock/picture
  hashes and PNG; 21:9 grid/movement PNGs are exact; 10601-frame B1F→B2F transition and Treasure Town/Kecleon replay pass.
  All 24 ctests pass across full + isolated rerun (audio timing drifts under concurrent llvmpipe replays; run it alone).
- **W2 now implemented** above; next is W3 after N3, per NATIVE_PRESENTATION_PLAN.md. W3 still waits for
  N3/H1/W1/W2; unsupported effects and other OS/device/region coverage remain separate. N3 edits are independent.
- Traps: EU `DEFAULT_TILE` at 0x0235433C is a pointer. Debug warp onto stairs needs root → Ground → Proceed, not A/stepping.
  Bug-dump settings override `--scale`; for fast diagnostics change only scale in a disposable report copy and require
  `memory/clock MATCH` (town evidence used `/tmp/w1-town-fixture`, 7x→1x; original report untouched).

## W0 handover — 2026-11-02

- **W0 complete:** independent offscreen floor/viewport renderer, passive original-BG probe, owned assets/content generations,
  GL-state isolation, comparison artifacts and timing/memory reports. Read [NATIVE_WORLD_FOUNDATION.md](NATIVE_WORLD_FOUNDATION.md).
- `graphics.native_world=off|shadow` (default off), independent of menus/HUD. No visible substitution. Pilot is engine A BG3
  text at 4:3; unsupported cases keep the original. `bash tests/eos_world_shadow_smoke.sh /tmp/w0-check [--desktop]` runs the gate.
- Verified 24 layer/viewport samples and 6400 identical state/picture hashes; visible PNG and save unchanged. Ctest 23/23.
  Layer colour comparisons use the compositor's exact RGB six-bit payload; raw byte differences are reported separately.
- W1 now implements this contract (handover above). The ring buffer remains a commit oracle, never the complete map source.

## H1 handover — 2026-11-02 (parallel to the other agent's N3 work)

- W0 has now passed its floor/scroll comparison gate; the next world milestone is W1 (handover above).
- F1 > Settings > Interface: **Native dungeon HUD**, **Dungeon HUD size** (team cards and text; was "Team cards and text size"), **Minimap size**; independent persisted
  `display.team_size` / `display.minimap_size` (50–200). Details, blink-counter evidence and test commands: [NATIVE_UI_HUD.md](NATIVE_UI_HUD.md).
- Fit remains inside the left 20%, with a clear middle. Requests can be limited by the column. `place_native_ui` now reserves its
  host-pixel placements for HUD overlap; add future N3 placements there too. The existing whole-panel hiding policy remains.
- H1 acceptance checked: physical Wayland 1.25x/fullscreen/return, warning-state pixel regression, dungeon portrait overlap
  with four cards/200%, and multi-speaker opening story (52001 frames, no vanishes). Ctest 21/21. EOS_STATUS top has evidence.
- The HUD hides under F1/settings; native borders now follow the guest red low-HP / orange empty-belly warning phase and
  clear on recovery. `EOS_HUD_TRACE=1` logs scale/fullscreen and warning flags. Desktop framebuffer growth passes; offscreen
  live growth clips its GL framebuffer (use fresh processes for larger offscreen captures). Other physical DPI/OS checks are separate.

## Current handover — 2026-11-02 (N3: town shops native)

- **Start here:** state = all town places open in the user's dump (`bug-20261031-025241-7893`) run native in supported mode with 0 vanishes:
  Duskull Bank, Kecleon Shop + Wares, Kangaskhan Storage (menus, dialogue, portrait, TextBoxes, advanced text boxes, collection lists with
  row/page/close clicks). Fixtures: `tests/eos_town_{bank,kecleon,wares,storage}_post.txt` (full flows), `tests/eos_town_{kecleon,storage}_open_post.txt`
  + `tests/eos_native_ui_collection*_ui.txt` (clicks); run with `tools/eos_dump_run.sh DUMP POST OUT END STEP [--ui-script F --ui-shots OUT/ui]`,
  env `EOS_UI_VANISH_TRACE=1`; `run.log` must say `memory/clock MATCH`. Original look: `--set-at-frame 7900 interface.native_ui=off`.
- **Blocker:** Link Shop, Day Care, Dojo and job board lists are story-locked in that dump; ask the user for a later-story bug dump.
- **Next (EOS_STATUS top):** native portrait ring; off-mode hash gate vs `df49752`; then the later-story places.
- **Checks:** `SDL_VIDEO_DRIVER=offscreen ctest --test-dir build` (31/31 on 2026-11-19; `background_audio` flaky only under `-j`); `tools/eos_smoke.sh` lacks
  the exec bit: run it with `bash`. Moves-panel UI tests: `EOS_SAVE=scenarios/eos-drenched-bluff/start/game.sav bash tools/eos_smoke.sh
  tests/eos_ui_dungeon_inventory.txt 6600 OUT 6600 --mix-real-input --ui-script tests/eos_native_ui_moves_{arrows,close}_ui.txt --ui-shots OUT/ui`.

- **2026-11-02 green:** UI palette is Explorers of Sky green (not red/black); mirrored (right-side) portraits are now claimed (+0x11 = mirror flag
  for 0x0202FA00). Post-creation checkpoint for look checks: reports `bug-20261102-162113-45460` (EOS_STATUS top). Portrait states 2/4 (one frame) are claimed and held;
  the name-entry keyboard/field TextBoxes are native too (green panels; own key highlight + inline caret from the input cursor contexts).
- **2026-11-03 (latest):** advanced menus 0x0202C058 native (`Snapshot::advanced`, `#native-adv`, key `advanced N`); fixture `tests/eos_native_ui_partner_ui.txt` (needs `--mix-real-input`: UI clicks in a plain `--input-script` run are ignored).
- **2026-11-03 (later):** rich menus (labels with `[CS:x]`/`[CR]`, e.g. the team list) drawn from their journal (`rich_menu()`, `rich_panel`, row clicks `native-rmenu-row-N`); Passive area-name/team-info boxes drawn as TextBoxes (`passive_box`). Fixture: `tests/eos_town_team_open_post.txt` + `tests/eos_native_ui_team_ui.txt`.
- **2026-11-03:** screen-1 (engine B) talk boxes are native (aura reading); hidden in VRAM after the map copy, never in guest
  buffers (`sub_map_*` in native_ui_bridge.cpp); `behaviours.txt` keys `wraps N` / `subwindows N`. Picture-sheet maps
  (12, found in the ROM by `tools/picture_sheets.py` -> `game/src/picture_sheets.inc`) stay 4:3; key `sheets N`.
- **Trap (screen-1 windows):** no 3D frame descriptors; text map object 0x022A8440 (BG0), 9-slice frame 0x022A8424 (BG1)
  drawn once at window open (EU 0x02027E7C); text colours index engine B BG0's ext palette (bank H, slot 2 with bit 13).
- **Trap (wrapping ground maps):** the wide window can start left of chunk 0; use a floored modulo for chunk indexes.
- **Trap (input cursor contexts):** 0x022A845C + i*0x30 (+0 active, +4 kind, +0xC/+0x10 screen px) is not indexed by the window it points
  into: on the name entry the field's context holds the keyboard's letter arrow (kind 3) and the keyboard's holds the caret (kind 5).
  Place by the screen position. Name-entry fixture: `tests/eos_name_entry_post.txt` (local opening dump at 19690 with supported mode from frame 1).
- **Trap (portrait loading):** portrait window state 2 = loading the pending params at contents +0x18 (+0x8 is still the shown
  speaker); read +0x18 then, or the face lags the name tag by a frame.
- **Trap (centred talk text):** decide "centred" (equal row margins) on the guest's rows before cutting off "Name:"; after the cut the
  first row starts ~50 px in and can look centred by chance (one-frame jumps while printing). Check text glitches by replaying the
  user's own inputs (awk '$1>checkpoint' inputs.txt) on an earlier dump with per-frame shots, then scan the text's left edge.
- **2026-11-02 look items closed:** Jersey 10 Bold (`tools/make_bold_font.py`), frameless narration (box type 0xFA/0xFB) as plain text
  at the game's place, top-anchored talk box for upper-half boxes (`EOS_UI_TALK_TOP=1` forces it for checks), native windows follow
  the master-brightness fade (`Snapshot::fade`). Guest dialogue arrows use the dialogue's own cursor context (already skipped).
- **2026-11-02 frontend + wait arrows:** F1/settings/start screen/toasts use the green pixel theme (`theme.rcss` variables; Dusklight
  sheets only lost their rounds/soft shadows). Talk box key-wait arrows come from the dialogue's text engine phase (contents +0x6C: 8 =
  inside the text, 0xB/0xC = end of text/page). Trap: `Model::scene` must not wipe journals of main-ARM9 windows on overlay changes.
- **2026-11-02 style pass:** pixel-art look (font Jersey 10, `game/ui/res/rml/native_ui.rcss`, HUD in `overlay.rcss`) and a bottom-anchored
  Persona-5-style talk box with speaker name tag and portrait cut-in (`place_native_ui` in main.cpp). EOS_STATUS top.
- **2026-11-02 later:** Kecleon Wares fixture; close icon (0xB) clickable on collection/moves panels (`kClose` = one B press); Link Shop, Day Care,
  Dojo and job board lists are story-locked in the user's dump (EOS_STATUS top has the town/guild walking inputs).
- **2026-11-02:** native collection menu 0x0202CAFC (shop goods, storage lists): game layout, row clicks, page buttons; UI-script clicks now work in
  dump replays after the checkpoint (`--mix-real-input` kept). Fixtures `tests/eos_town_storage_open_post.txt` + `tests/eos_native_ui_collection_ui.txt`. EOS_STATUS top.
- **2026-11-01 (last):** Kangaskhan Storage fixture `tests/eos_town_storage_post.txt`; N1 diagnostic panel only in shadow mode. Next: native paged menu 0x0202CAFC (EOS_STATUS top).
- **2026-11-01 late night:** Kecleon Shop native (fixture `tests/eos_town_kecleon_post.txt`), TextBoxes and table-like dialogues in the game layout,
  inactive dialogue hidden, `EOS_UI_WIN_TRACE=1`. Run ctest with `SDL_VIDEO_DRIVER=offscreen` (live-desktop `ui_smoke` can stall). EOS_STATUS top.
- **2026-11-01 night:** advanced text boxes (bank amount box, moves list) drawn with game colours/icons/rules/columns; `EOS_UI_GLYPH_ALL=1`; `--set-at-frame`
  after a checkpoint now works in dump replays (EOS_STATUS top). Open items 3 and 4 of the N3 list are done.
- **2026-11-01 evening:** NPCs culled early at the left edge in wide pictures fixed (melonDS GL sprite cull `xpos <= -width`, now minus `ffcc_wide_obj`; EOS_STATUS top).
- **2026-11-01 later:** ground "teleporting" sprites fixed (dungeon HUD-edge rule was on in ground mode; now dungeon only, see EOS_STATUS top). Dumps store
  `behaviours.txt`; new test env `EOS_REPLAY_NEW=N`, `EOS_RESTORE_CONTINUE=1`, `EOS_OAM_ALL=N`.

- **Start with the top section of `docs/EOS_STATUS.md` ("HANDOVER - N3 after the battle log": fixtures, town walking inputs, ordered open list).** Supported mode now also draws the dungeon battle log (alert box 0x02030568, scroll/separator hooks),
  icons (`uiimg:` images) and the game's own text colours (`Snapshot::palette`) in the alert box and dialogue. Later-story coverage works from bug dumps:
  `tools/eos_dump_run.sh` (TESTING.md). Clouds (below): fixed and confirmed by the user 2026-11-01 (melonDS squeeze overflow, see EOS_STATUS top).

## Current handover — 2026-10-31 (clouds) — DONE: fixed 2026-11-01, user confirmed

- **Start with the top section of `docs/EOS_STATUS.md` ("HANDOVER - town clouds")**: Treasure Town clouds are a 7x5 lattice of 3D tiles drawn by `eos_ground_clouds` (cfie_hooks.cpp); open bug: clouds still appear near existing clouds in a wide picture; newest dump `bug-20261031-025241-7893`.

## Current handover — 2026-10-30

- **N3 in progress (start here):** `interface.native_ui=off|shadow|supported` (F1 > Interface). In `supported` the original window is suppressed and a native one is drawn for:
  1-8 row Simple/ParentMenus (title, Yes/No, quiz, ground root, item actions; hover, disabled style, clickable rows, Shift-JIS arrows in labels), screen-0 Dialogue box, ov10 bag list
  (paged, `<`/`>` arrows), all screen-0 TextBoxes without icons (up to 4), the portrait (kaomado key incl. expression/flip; original frame ring still drawn around it) and the dungeon moves list
  (0x02030DDC, coloured text runs from the glyph journal, `<`/`>` arrows), the collection menu (0x0202CAFC: shop goods, storage lists; `Snapshot::collection()`,
  same drawing as the moves panel via `Diagnostic::rich_panel`, row clicks + page buttons + close icon = B). Mechanism: `claimed_window` (native_ui_bridge.cpp) gates three `instead` hooks (text map EU 02028758, backdrop pass
  0201F270, cursor 02029E00); drawing is `Snapshot::menu()/dialogue()/list()/textboxes()/portrait()/moves()` in `native_ui_model.cpp` + `ui/game_ui.cpp`; placement in `place_native_ui` (main.cpp;
  menu growth 1.6x stops at sibling windows); input stays with the guest (router injects D-pad/A presses; page actions = D-pad Left/Right).
  **One panel per kind (2026-12-03):** a second window of a kind must get a place too (`stack_plain_menus`, `textboxes()`);
  add every new draw accessor to `Snapshot::drawn()` and to `test_everything_drawn`.
  **Guest reads:** menu data can live in DTCM (0x027E0000, the stack of modal loops): use `guest_data`, not a main-RAM check.
  **Golden rule:** a claimed window with no native draw vanishes. Claim rules (raw memory, no journal) must mirror `drawable`/accessors exactly: menus need the same row checks (plain ASCII + 81A8-81AB arrows),
  TextBoxes, dialogue, alert and advanced text boxes are never claimed after an unmapped glyph (`bad_glyph[slot]`) or an icon without asset (`bad_icon[slot]`); both make the model's text `unsupported`. Run `EOS_UI_VANISH_TRACE=1` (logs claimed-but-undrawn
  windows persisting 20 captures, ignores empty ones) on every new save/scenario; it found the nickname-keyboard and move-actions-menu vanishes.
  Debug env: `EOS_UI_NO_SUPPRESS`, `EOS_UI_MAP_TRACE` (has frames), `EOS_UI_RESULT_TRACE`, `EOS_UI_MENU_TRACE`, `EOS_UI_LABEL_TRACE`, `EOS_UI_INV_TRACE`, `EOS_UI_PORTRAIT_TRACE`, `EOS_UI_MOVES_TRACE`, `EOS_UI_COLL_TRACE`, `EOS_UI_WIN_TRACE`, `EOS_UI_GLYPH_ALL`,
  `EOS_RESTORE_SAVE_OUT=file` (in-game saves of a bug-dump session go there), `EOS_RESTORE_AUTORESUME=1`, `EOS_POST_SCRIPT=file`, `EOS_OAM_TRACE=1`, `EOS_CULL_TRACE=1`, `EOS_REPLAY_NEW=1` (replay dumps made with the 2026-10-31 behaviours), `EOS_NO_GROUND_OBJ=1` (disable the ground sprite margin; old dumps need `--ignore-bug-state-version`), `EOS_UI_VANISH_TRACE` (`EOS_UI_VANISH_MIN=N` threshold, default 20), `EOS_UI_GLYPH_TRACE=file` (colour byte is DECIMAL: 23 normal, 28 hero name, 32 move names). Fixtures `tests/eos_native_ui_*.txt|sh`, `eos_ui_dungeon_inventory.txt`, `eos_ui_ground_inventory.txt`;
  `--ui-script` screenshots go to `--ui-shots DIR`. Gates passed: ctest 21/21, off-mode guest state hash identical to pre-N3 over 9001 frames (picture hash is wall-clock noise), full new-game replay
  (64500 frames) + Drenched Bluff + Crew Room scans clean. Waiting for background runs: use `while kill -0 $PID`, never `pgrep -f` on your own command text.
  **2026-11-01:** + alert box / battle log, icons, palette colours, cp1252 charset, Treasure Town bank via `tools/eos_dump_run.sh` (see EOS_STATUS top).
  **Next:** more town places via dump post-scripts (Kecleon, storage, day care, job boards); click-to-select on the moves panel; moves panel on `rich_html`;
  native ring for the portrait; reuse rich rows for status/summary windows; real style pass (theme is placeholder).

- **Native presentation N1 complete:** [Foundation/API/commands](NATIVE_UI_FOUNDATION.md). Owned immutable snapshots,
  allocation/activation generations and bounded two-row SimpleMenu input. Enable opt-in diagnostics with
  `--set-at-frame 1 interface.native_ui=shadow --no-settings`; default gameplay keeps original graphics/input.
  Verified 17/17 tests, F1 cancellation/release, No-row Down/A navigation and 19800 matching RAM/clock replay hashes
  without diagnostics at a different resolution. N0 inventory remains the source evidence.
- **N2 in progress:** [Portrait asset contract/checks](NATIVE_UI_ASSETS.md): interleaved expression/flip assets,
  species/default fallback, bounded decoding and complete texture keys; team cards use resolved keys.
  Verified 3,878 ROM variants, three pixel-exact guest-buffer audits through frame 45301, unchanged 9000 N0 hash rows
  and intact team-card portraits. Asset-candidate state does not imply visible drawing (frame 38374).
  [Completed glyph journals/ROM font masks](NATIVE_UI_TEXT.md) now capture returned metrics, raw codes, colours and
  owned normal/small font bits. All 1,326 audited foreground pixels match; waits/page resume preserve guest timing.
  [VRAM commits/indexed bitmaps](NATIVE_UI_TRANSFER.md) now preserve pending/committed separation, mixed draw order
  and DTCM colour reads. Both engines verified: 7,122 writes and tile hashes covering 98,816 bytes agree; final N0 gate matches.
  [Copied draw/cursor provenance](NATIVE_UI_DRAW.md) now follows compact pairs and cursor producers through OAM
  grouping into hardware slots; 3D descriptor pairs cover backdrop/border only. BG text-map ownership remains separate.
  Next: text-map placement/order, OBJ tile/palette pixels and palette/composition before selective suppression.
  Pilot remains partner Yes/No (19548–19701). N3 will implement the native visual slice; no suppression exists yet.
- **Aspect clarification:** title/main menu stays 4:3 by design; dungeon and supported ground/story scenes widen.
  Verified real F1 clicks 4:3/16:9/ultrawide in Beach Cave (extra 0/43/100), desktop exit 0. No runtime change needed.
- **Latest (F1 display menu):** single-screen Video controls, persistent resolution presets/custom width/height;
  fullscreen uses desktop resolution. Rebuilt `build/game/skypc`; newest EOS_STATUS entry has tests/captures.
  Final affected ctest 4/4; desktop fullscreen/return and persisted-size restart verified. Tiling may override sizes.
- **Previously shipped:** `74c8444` screenshot/bug-report menu and verified replay checkpoints; `f19e7b8` clipped toast and
  background audio pacing fixes; `d6ee3ae` questionnaire widescreen flicker fix. Desktop launcher uses the current rebuilt
  `build/game/skypc`, including this session's F1 changes. Packaging is still older.
- **Verification:** current ctest 21/21 across the full run and separate audio check; expanded report integrity regression passes. User dump restores at frame 6600 with
  exact RAM/clock match; black side-band frames fell from 20/41 to 0/41. Foreground check: 74 images, including 43
  intermediate frames, all filled. Crew Room resume: 9001 frames, exit 0. Details/evidence: top EOS_STATUS sections.
- **Replay fixture:** `scenarios/eos-questionnaire-flicker/report/` (git-ignored). It was captured with f19e7b8; use
  `--ignore-bug-state-version` on a changed build, retaining ROM and RAM/clock checks. Full command in TESTING.md.
  Original user reports live in `~/.local/share/SkyPC/ExplorersOfSky/reports/`. Keep their save/profile/input files together.
- **Code:** report form `game/src/ui/menu_bar.cpp`, capture/reload/focus pacing `game/src/main.cpp`, toast styling
  `game/ui/res/rml/overlay.rcss`, ground BG identity `mark_ground_layers` in `game/src/cfie_hooks.cpp` plus the compositor
  patch in `third_party/CMakeLists.txt`. Ground identity replaces the former scroll-offset comparison.
- **Open:** actual-device listening during focus loss remains a user check; automated audio tests use the dummy backend.
  Weather/darkness at wider aspects, Treasure Town/later story-map coverage, overlay sizing and packaging remain open.
- **Next:** execute N2 using docs/NATIVE_UI_FOUNDATION.md and docs/NATIVE_UI_INVENTORY.md; keep render/input ownership explicit.
  Weather/layout/Treasure Town coverage remains on the roadmap. Use `--no-settings` and isolated `--data-dir` / read-only saves for automated runs.
- **Preserved:** no game data committed; no new dependencies; no changes to pmd-sky. Temporary renderer traces and
  experimental fast-seek code removed. Evidence under `/tmp` is ephemeral; the ignored report fixture remains in the workspace.

- **Dialogue trap:** the dialogue window stays allocated while inactive (contents+4 == 0) and hidden by the game; never draw/claim it then.
- **Advanced text box trap:** 0x02030DDC is used for lists (moves, count > 0) and non-lists (bank amount box, count 0): never assume rows. The game's
  number placeholders are real '*' glyphs. A whitespace-only span is dropped by RmlUi (use U+00A0). Never `pgrep -f` a pattern that occurs in your own wait loop.
- **Native text traps (2026-11-01):** screen-0 window colours/icons are palette indices of engine A BG1 (ext palette slot 1 in dungeons, see `capture`);
  glyph codes are cp1252 except BC/BD/BE (arrow/male/female); RmlUi needs `clip: always` to clip absolute children; whitespace-only text between spans is dropped.
- **UI-script trap:** after `key:F1` use `sleep:800` (wall-clock) before clicking menu items; frame waits are too short on a fast machine (bug_report test).

## What this is
Native PC/Mac/Linux build of Pokemon Mystery Dungeon: Explorers of Sky. Fork of FFCCEOT-Recomp (GPL-3.0): the game's
ARM9 + overlays are statically recompiled to C from the user's own ROM on their machine; a vendored melonDS provides
the DS hardware (ARM7, GPU, SPU, cart). Function boundaries come from the pmd-sky decomp's build output. End product:
one AppImage / exe / dmg, user supplies a ROM, single-screen layouts, widescreen, nicer menu layouts.
Why not finish the decomp: see `../PORTING.md` (2026-10-27 pivot). pmd-sky work continues only as a name/replacement source.

### Native replacement priorities (implementation plan available)

Sequencing review (2026-11-02): H1 and W0 can proceed before N3 is complete. W1/W2 require W0 and N2; combined rollout W3 also requires N3. The checked-in plan has no milestone named N4.

Follow [NATIVE_PRESENTATION_PLAN.md](NATIVE_PRESENTATION_PLAN.md), starting with N2 after the completed N0 inventory and N1 foundation. Prefer menus/dialogue and adjustable overlays for immediate layout/input/text benefits. A later game-aware 2D renderer
could remove DS tile/OAM limits but must preserve composition/effects. Profile before promising speedups; melonDS already
runs as native host code. ARM7/audio/hardware replacement is lower priority while the compatible path works.

### Current rendering boundary

Vulkan assessment (2026-11-02): no migration planned; profile town/dungeon rendering first. Runtime, widescreen patches, presenter and RmlUi host currently depend on GL; no measured Vulkan speedup exists.

Recompiled ARM9 game functions still write DS VRAM, OAM, GPU registers and GX commands. Our patched melonDS core
renders/composites the two DS engines with its OpenGL backend (software fallback). `RuntimeImpl::end_frame` hands the
screen texture to `video::Presenter`, which selects/places the game view, scales/filters it and adds the RmlUi overlay.
Widescreen combines game hooks (more tiles, camera/culling) and melonDS renderer/compositor patches. Team cards, floor,
native minimap and F1 UI are our own drawing; most game graphics and dialogue/menu windows still use the DS pipeline.
melonDS also supplies the interpreted ARM7, sound mixer, memory/I/O, timers, DMA, IPC and cartridge/backup hardware;
our runtime supplies native dispatch, thread/task fibers and high-level BIOS/IRQ handling. No melonDS desktop frontend
or JIT is used. `docs/ARCHITECTURE.md` contains inherited FFCC plans: prefer current code for the actual EoS implementation.

## Layout (repo = `port/`, its own git repo; parent `SkyPC/` is not a repo)
Paths starting with `../` (`../pmd-sky`, `../.venv`, `../.gcroots`, the ROM) are the maintainer's workspace around this repo:
a checkout of [pret/pmd-sky](https://github.com/pret/pmd-sky) built locally, a Python venv and ARM binutils. None of it is needed to build or play.
| Path | What |
|---|---|
| `recompiler/` | ARM/Thumb decode, analysis, C emitter (`ntr-recomp`). Game-agnostic. |
| `runtime/` | melonDS glue, fibers for NitroSDK threads, IRQ HLE, interpreter fallback, overlay probes. |
| `game/src/` | Frontend (SDL3, RmlUi, video, input, settings). Still FFCC-flavoured; `cfie_hooks.cpp` is the game hook file. |
| `game/config/eosEU/` | `functions.txt` (generated), `hooks.txt`, `regions.txt`. Facts only. |
| `tools/import_pmdsky.py` | Builds `functions.txt` from a pmd-sky `main.elf`. Handles bogus sizes and mid-function fragments. |
| `common/src/known_roms.cpp` | Known ROM SHA-1s (only EU `c838a5ad...` so far). |
| `docs/LICENSING.md` | Every component and licence. Update it before adding any dependency or copied code. |
| `docs/ARCHITECTURE.md` | Inherited FFCC architecture/plans; use current source and this guide for EoS behavior. |

## Build and run
Repo: `git@git.aio.rest:dillen/skypc-port.git` (remote `gitea`, public; commit as `dillen@aio.rest`, set in the repo config). One line: `main` (`publish` merged into it 2026-11-19; `../tools/publish_sync.sh` exports `main`).
Container path (preferred from 2026-11-19): `../dev port build|test|smoke`, `../dev game` (workspace `DEVENV.md`); the host commands below still work.
Trap (2026-11-05): **LLVM 22.1.8 (the packages' clang) miscompiles at -O2**: its loop vectorizer drops the stores of
`for(y..) for(int x=lo;x<=46;++x) m[y*64+((x%64)+64)%64]=...` for x >= 0 (`lo` not a constant). CMakeLists.txt adds
`-fno-vectorize` for clang >= 22; the game module (-O1) is not affected. Host dev builds use gcc; the dev container (`../dev port`) uses the release clang.
```sh
cd port
R="../Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds"
cmake -S . -B build -G Ninja -DSDL_X11_XSCRNSAVER=OFF -DFFCC_ROM="$R" -DFFCC_BUILD_TESTS=OFF   # first time
cmake --build build -j12                      # ~2 min full, ~30 s after a functions.txt change
build/game/skypc "$R" --exit-after-frames 3000 --perf                       # headless-ish smoke run
build/game/skypc "$R" --shots /tmp/shots 600 3000 600 --exit-after-frames 3001   # PNGs at frames 600,1200,...
build/game/skypc "$R" --exit-after-frames 600 --trace-calls --trace-threads       # very verbose
# Repeatable New Game smoke (use a nonexistent save path; leaves saves untouched):
build/game/skypc "$R" --input-script tests/eos_new_game_smoke.txt --save-file /tmp/skypc-fresh-smoke.sav --read-only-save --unpaced --exit-after-frames 5201 --shots /tmp/skypc-new-game 3000 5200 200 --perf
# Longer fresh-save replay; helper writes screenshots + run.log and never writes a save:
bash tools/eos_smoke.sh tests/eos_opening_smoke.txt 64001 /tmp/skypc-opening 3000 --scale 1 --screenshot-at-frame 60450 /tmp/skypc-walk.png --screenshot-at-frame 60900 /tmp/skypc-menu.png
# Screenshots default to side-by-side (top|bottom) so both screens are visible; EOS_LAYOUT=default uses the player's layout.
# Optional arguments after SHOT_STEP are passed through (e.g. --dump-ram-at-frame N /tmp/ram.bin).
# Fast dungeon testing: local cartridge quicksave (git-ignored), always loaded read-only:
EOS_SAVE=scenarios/eos-beach-cave/start/game.sav bash tools/eos_smoke.sh tests/eos_resume_smoke.txt 9001 /tmp/skypc-resume 600 --scale 1
# Reaches Beach Cave B1F by frame 4800; extend this replay for further dungeon tests. See docs/TESTING.md.
# Beach Cave clear: all floors, final encounter and return to ground mode:
EOS_SAVE=scenarios/eos-beach-cave/start/game.sav bash tools/eos_smoke.sh tests/eos_beach_cave_smoke.txt 45001 /tmp/skypc-beach-clear 1200 --scale 1
# Fast ground-mode/layout testing: normal Crew Room save, team registered:
EOS_SAVE=scenarios/eos-guild/start/game.sav bash tools/eos_smoke.sh tests/eos_resume_smoke.txt 9001 /tmp/skypc-guild 600 --scale 1
# Smoke runs set SDL_APP_ID=skypc-smoke; an Umbriel window rule (~/dev/personal/umbriel/config.toml) makes that window 1600x900.
# Layout geometry tests: ctest -R layout (presenter), ctest -R overlay_layout (dungeon overlays at every size; build/tests/test_overlay_layout --table).
# Any window size, exactly (no compositor): SDL_VIDEO_DRIVER=offscreen ... --window-size 3840x2160 (EOS_FAKE_TEAM=4 fills the team panel).
# Live resize (needs a real window, not offscreen): --resize-at-frame 5650 1700x600.
# Decoder regression (enable tests once if this build was configured with them off):
cmake -S . -B build -DFFCC_BUILD_TESTS=ON
cmake --build build --target test_decode test_stack_context -j12
ctest --test-dir build -R '^(decode|stack_context)$' --output-on-failure
# stack_context uses the local FFCC_ROM, synthetic task functions and software rendering (no display needed).
```
Local launcher (this machine, not in git): `~/Desktop/skypc.desktop` + `~/.local/share/applications/skypc.desktop` run `build/game/skypc` with the EU ROM
(normal save, real settings), icon `~/.local/share/icons/hicolor/256x256/apps/skypc.png` from `game/res/skypc.ico`. Rebuild `build/` and the icon plays the new build.
Controls overlay for manual testing: `--set-at-frame 1 display.controls_overlay=true` (keys need their section prefix), or the Grave/`^` key in the game.
Trap: `tools/eos_smoke.sh` runs with the user's settings.ini, and options such as `--scale 2` or `--set-at-frame` are saved into it at exit; add `--no-settings`.
Never run `build/game/skypc` without a ROM argument in automation: it opens the GUI and blocks.
`-DFFCC_TRACE_ENTRY=ON` (already on in `build/`) prints the last 64 function entries (addr, lr, sp) on a fatal error.
Recompiler alone: `cmake -S . -B build-rc -DFFCC_BUILD_GAME=OFF`; `build-rc/recompiler/ntr-recomp --rom R --config game/config/eosEU --out /tmp/gen --report /tmp/r.txt`.
Regenerate the function list after a pmd-sky rebuild:
`../.venv/bin/python tools/import_pmdsky.py ../pmd-sky/build/pmdsky.eu/main.elf game/config/eosEU/functions.txt`.
ARM binutils: `PATH=$PWD/../.gcroots/arm-binutils/bin:$PATH` (`arm-none-eabi-objdump -d -j OVY_11 ...`).

## Debugging recipe (what worked)
1. Fatal says "jump from X to Y: no recompiled function" or "interpreter left guest code": run with `--trace-calls`, find the last
   `jump`/`call` lines, and read the "last function entries" dump (lr/sp per entry).
2. Compare the generated C (`build/recomp_generated/funcs_*.c`, grep `fn_ovNNN_<addr>`) with `objdump -j OVY_NN` of the ELF.
3. Check for a bad seed in `functions.txt` (sizes like `fffffbd0`, symbols that are really mid-function switch bodies).

## Traps

- Scripted dungeon play (2026-12-04): repeated `press B` with no message up opens the Treasure Bag; the X menu remembers its
  cursor (after X > Ground, one Down is Rest > Quicksave); the game's LEADER_PTR (0x0235415C) is empty outside the
  leader's own turn (seen in HandleFaint); a settings picture comparison can pass or fail on a few changed text lines.
- `tools/package.py linux` run on the host needs `SKYPC_ENGINE=podman` (its default is docker).
- Full release ctest takes about 64 min with `-j4` (2026-12-04); a release worktree needs `scenarios/` (saves and
  goldens, git-ignored) copied in, and `package.py` a plain clone (copy `build/pkgcache` into it to save the downloads).
- RecompLauncher `settings`: `defaults` must be the game's own (ctest `recomplauncher_settings`); native UI / world are
  not offered (Off is debugging only); under the launcher the Welcome presets leave `display.aspect` alone (scenarios
  `preset_*`).
- RecompLauncher skips a `recomplauncher.json` that fails its schema *whole*: validate every edit (PUBLISHING.md §1
  corrections). It reads the AppImage's root copy, not `usr/share/doc`. Under it, data lives in `RECOMPLAUNCHER_DATA`.
- `./dev x` keeps the cwd only under `/var/home/dillen/skypc` (WS); from the `/home/dillen/...` symlink path it runs at WS.
- Talk box text: the game's whole text is at dialogue contents +0x128 (raw, with [tags]: [C]/[P] page end, [CN] centred line,
  [STS]..[STE] speaker, [CS:x]/[CR] colour, [K]/[W:n] waits, [M:x] icons), print cursor +0x98 (past [C] while the page waits).
  The layout wraps the word being typed as an inline-block with its hidden rest (`typing_word`) and centres [CN] rows from their
  full width (`text_lines`, matched to drawn rows). RmlUi: an element's face handle lags a font-size change by one frame.
- The dungeon menu opening alone after ~32 s idle is the game's own idle timer (SetLeaderAction 0x022F2764), not injected input.
- One hook per kind per address: two `instead` hooks on one function silently ran only one (DisplayUi lost the HUD hook to the
  pitfall tweak). program.cpp now refuses it; merge into one C function (eos_dungeon_hud calls eos_pitfall_ui).
- Battle log icons scroll in below the box: icon clip checks must ignore vertical overflow there, else the log turns original/empty.
- Collection menu (0x0202CAFC): state is at contents+0x1AC (3 = waiting, 4 = picked, 7 = submenu open over it, still shown; 6 = closing);
  input ctx +0xC4 is the row count of the *current* page (1 on page 2/2 of 9 items), not rows per page. Glyph 0x7F = blank digit-width padding (right-aligned prices).
- UI-script selectors: `#` starts a comment in `--ui-script` files; use `[id=...]`. `--load-bug-state` forces `--mix-real-input` off only up to the checkpoint.
- `--ui-shots` defaults to the current directory: always pass it a /tmp folder (PNG game art was once committed from `port/`).
- `build/` has FFCC_TRACE_ENTRY=ON: `ctest bug_report` times out there (slow); passes in a trace-OFF build of the same code.
- N1 diagnostic clicks become ordinary DS pulses before both recorders. Exclusive replay must preserve scripted touch/analog
  and discard native host actions. UI clicks carry the displayed snapshot key, then validate against current guest state.
  Resolved menu flags/states live at contents +0x14/+0xB0 (EU IsMenuOptionActive), not reference config +0x160.
- KAO entries are interleaved normal/flipped pairs (`2*expression`); negative pointers mark absent assets and supply
  absolute end boundaries. Search species-600 before default emotion. Portrait render params +8 differ from request +0x18;
  try/has/hardware flip bytes are contents +0x14/+0x15/+0x16. See NATIVE_UI_ASSETS.md and optional guest-buffer audit.
- Instruction `point` hooks run before a reached decoded instruction's condition; they never seed/split functions.
  Use for completed inline copies; exact sites must resolve uniquely. Existing `after` hooks observe actual returns.
- Cursor WAN success does not prove an OAM append (full queues can return 0). Follow logical append → priority grouping
  → hardware copy; group indices differ from append indices. Hardware attributes still need OBJ pixels/palette ownership.
- Copied window descriptor pairs are backdrop/border; BG text maps are separate: EU 02028758 is observed per window (`text_map`), screen 0 fills a RAM map first (VRAM copy later).
- N0 picture-hash gates require **--scale 1**, not just the same window size; 2x has identical state but different pictures.
- N2 glyph journals need BOTH ClearWindow (EU 0x02027E4C) and clear-and-transfer 0x02027E10; missing the latter
  retains prior messages. After hooks observe completed calls/constructor IDs, not display commits. Glyph raw codes are
  not Unicode. `EOS_UI_GLYPH_TRACE` and `tools/native_ui_glyphs.py` audit font bits against tiled RAM; see NATIVE_UI_TEXT.md.
- UpdateWindow only schedules a copy; the real window Memcpy32 returns to EU 0x02028F8C. CPU clear must retain the
  previous VRAM commit. Dungeon glyph colour arguments can use DTCM 027E0000–027E3FFF. `--dump-ram-at-frame` now also
  emits `.subbgvram`; see NATIVE_UI_TRANSFER.md for committed-vs-pending and both-engine audits.
- Long quiz/UI tests with frame hashes need `timeout:600`; unpaced still includes readback/hash cost. F1 cancels pending
  diagnostic actions; never make the diagnostic document part of the application modal stack.
- Native UI observation: `EOS_UI_TRACE=/tmp/ui.trace` logs bounded before-hook events and completed window snapshots;
  `python3 tools/native_ui_trace.py /tmp/ui.trace` summarizes them without printing text. Traces contain game data: never stage.
  Frame descriptors are copied to EU 0x022A881C before drawing; render pointers are queue indices, not window IDs.
- Offscreen llvmpipe: use `LP_NUM_THREADS=2` for bounded worker counts; run `background_audio` without concurrent smoke
  loads. Native minimap leader blink uses host wall time, so disable `display.team_overlay` in both exact-picture gate runs.
- SDL offscreen live resize reports new PNG dimensions but can retain/clip the original backing framebuffer;
  verify visuals on the desktop. Tiling can ignore size requests: query actual size after `SDL_SyncWindow` even without a
  RESIZED event. Fast-GPU UI scripts need sleeps for transitions and sufficient frame limits; `--no-skip-logos` enables
  early-boot UI captures.
- Cutscene entrances (`wide_entrance`): actors spawned by the layout loader (EU 022f8818) at a DS edge wait hidden and are moved
  past the wide edge when their scripted move starts. Scripted move targets sit at actor routine (+0x38) +0x58, fixed at the
  move start. A new guest-memory behaviour needs its own `behaviours.txt` key, like `entrances N`, or old dumps MISMATCH.
- Ground BG identity must not depend on a current scroll value: scanline data / the other screen may lag the camera by a
  frame. `eos_ground_camera` matches tilemap buffers to bg_screen hardware registers, setting `ffcc_ground_layers[2]`;
  the compositor combines those per-engine masks with dungeon `ffcc_map_layers`. Fixed questionnaire side-band flicker.
- Debugging an older bug report after a code change: `--ignore-bug-state-version` skips only the version comparison;
  the ROM and emulated RAM/clock still must match. Keep the report files intact. See the local questionnaire fixture in TESTING.md.
- Background audio: do not pace an unfocused game on display refreshes. SDL's Wayland swap wait can time out at 50 ms
  when callbacks are throttled. `SdlHost::set_background` switches to unsynchronised single-frame presentation + `pace()`;
  returning to focus resets both pacing clocks. `ctest -R background_audio` checks five seconds of background playback.
- Toast `box-shadow` can paint past the constrained box at 200% UI scale; the toast uses a direct border without a shadow.
- Addresses in pmd-sky `asm/*.s` labels/comments are **US**; the EU ROM/ELF differ per overlay (ov11 EU = US + 0x940).
  Use `objdump` on `main.elf` for EU addresses.
- Overlays share addresses: ov0/ov10/ov35 at 0x022bd3c0; ov11/ov29/ov34 at 0x022dcb80; ov1/ov2 at 0x02329d40. Resolve with the
  overlay set (probe words), and name modules `ovNNN` in config files.
- pmd-sky symbols may be wrong for recompilation: bogus `.size`, switch bodies labelled as functions. Fix in the importer, not by hand.
- A fallback inside an unseeded switch case can be a decoder issue: `cmp rX,#hi; bgt default; subs rY,rX,#lo; addpl pc,pc,rY,lsl #2`
  needs `hi-lo+1` targets. Covered by `tests/test_decode.cpp`; fixed the ov11 entry 0x022e3ac0 fallback.
- Desktop/GPU access is required for screenshot runs; sandboxed SDL can fail with `SDL_Init failed: No available video device`.
- Quiz replay needs a long stylus hold (`touch 128,96 4000` at frame 12800), then release; a 300-frame hold resets it.
  Partner/hero name confirmation defaults to No: press Up before A. Start moves the keyboard cursor to END.
- ov29 0x022de770/0x022de838 switch cooperative task stacks inside a NitroSDK thread; plain C calls cannot resume
  their saved interior PCs. EoS hooks use runtime stack contexts (guest r0-r12/lr frame -> host fiber), discarded on task init/reset.
- Reloading ov29 erases its task descriptors before init (e.g. Beach Cave pit dialogue -> boss battle). Discard contexts
  by stack allocation ranges, not just saved-SP fields, or the next task can collide with an abandoned host fiber.
- melonDS savestates omit the native host fiber stacks: use an in-game save/quicksave for fast restart checkpoints.
  F1 > Bug dump instead exports a verified replay checkpoint (`state.sky`); load with `--load-bug-state` (same build/ROM).
  Keep `initial.wfc` with `initial.sav`: omitting the boot console profile changes ARM7 RAM and fails verification.
  Loading consumes quicksave data in game memory; `--read-only-save` keeps the baseline file reusable.
- ARM9 IRQ handler is `HardwareInterrupt` (ITCM 0x01FF95E8) -> `ReturnFromInterrupt` (0x01FF9650); IRQ table `OS_IRQTable` 0x027E0000.
- `--set-at-frame` (and any settings change) persists into the shared user `~/.local/share/SkyPC/ExplorersOfSky/settings.ini`; undo it after a test run or later screenshots silently change.
- Never commit ROMs, generated C, saves, screenshots of game art into the repo (`tools/check_no_game_data.py`).
- pret rejects AI-written PRs: keep port code out of pmd-sky.
- Dungeon floor = engine A BG3 ring buffer (64 x 32, shadow 0x021B7820), redrawn by UpdateTrapsVisibility + UpdateCamera's edge column/row; darkness = 3D tiling
  rectangles (ov29_022ED184) blended at half alpha, NOT windows. Dungeon 3D is orthographic: `ffcc_wide_3d_sides` keeps it in its 4:3 place.
- The OpenGL 2D HUD rule (`FfccHudEdges`/`FfccHudScale`) moves ANY sprite cluster touching the 4:3 edge: keep it dungeon-only (`wanted_video`), or characters jump at the edges.
- OAM x is 9 bits: sprites can reach at most 96 px into each side (`ffcc_wide_obj`); the game also culls by `sub_0201B9B0` and IsPositionVisibleAndOnScreen.
  melonDS culls too (GL sprite list `xpos <= -width`, patched): a sprite missing on screen but present in `EOS_OAM_ALL` is a renderer cull, not the game's.
- Some ground backgrounds are sheets of separate screen-sized pictures (storm bg 330, sea bg 413, title card bg 286 `S11P02C`): they stay 4:3
  via `is_still_picture()` (`cfie_hooks.cpp`), list generated by `uv run --with numpy tools/picture_sheets.py ROM --write game/src/picture_sheets.inc`
  (renders every MAP_BG map, finds seams at screen-sized cell boundaries; `--png DIR` for review; seamless ones go in its `EXTRA`);
  `EOS_LOG_CAM=1` prints the bg id. Full-screen fades are untextured 3D quads; in wide ground/dungeon they are stretched to the edges by the melonDS vertex patch.
- To find who writes something: `NTR_WATCH=lo-hi` (hex) logs the writing function + lr once per pair; works for RAM and I/O (GX FIFO 04000400). Temp `before` hooks
  that log `lr` find callers of queue functions (Render3dElement64 0x0201F270 is how the game queues 2D-as-3D elements).
- The dungeon HUD line ("B1F Lv HP" + bar) is `DisplayUi` (ov29 0x0233645C), 3D elements, not BG/OAM. It also blinks the window frames on low HP / empty belly:
  `eos_dungeon_hud` keeps that and only skips the drawing. A temp `before` hook on Render3dElement64 logging `lr` is how it was found.
- A new hook needs a row in `find_hook()`'s table (end of `cfie_hooks.cpp`) besides `hooks.txt`; else start fails: "libcfie_game.so was not built for this version of the program".
- Dungeon tile grid = engine A BG2 (64 x 32, scrolled like BG3); `sub_02051D8C` layer arg 0 = BG2, 1 = BG3. `ffcc_map_layers` is a per-BG bitmask.
- The game pads a thousands comma to a digit's width ("1," | "000" with a 3 px hole): native text joins the pieces (`splits_a_number`,
  game_ui.cpp rich_rows) and right-aligns an amount that stands in its own column at a window's right edge (money boxes).
- Bug-dump replays: command-line settings dated before the checkpoint apply on the first frame after it (pokes before it are dropped).
- Game windows (menus, message boxes): WINDOW_LIST EU 0x022A921C, 20 x 0xE0; screen 0 = SCREEN_MAIN (dungeon view). Leader HP for pokes: dungeon -> +0x1A22C entity -> +0xB4 info -> +0x10
  (s16; `--poke-at-frame F addr val` writes one byte; dump with `--dump-ram-at-frame` to get the address for a replay).
- Dungeon map = engine A BG1, 8bpp with BG ext palettes (DISPCNT bit 30): colours are in VRAM E, not 0x05000000 (`Runtime::peek_bg_ext_palette`). BG0 is the 3D layer there.
- RmlUi: a plain `div` with width/height but no `display: block` draws nothing (decorators need a box); the map texture is updated in place (`Renderer::update_minimap`).
- melonDS wide squeeze (`third_party/CMakeLists.txt`, SubmitVertex): EoS's 2D-in-3D projection has w = 0x400000, so clip-space math must be 64-bit; a 32-bit
  `x * 256` overflowed for vertices > ~128 DS px past the 4:3 edge and mirrored them (the Treasure Town cloud bug). `EOS_CLOUD_TEST_X=<x>` (one tile, element 4)
  + `EOS_CLOUD_FRAMES=1` (drawn tiles per call) isolate 3D placement problems; a temp `fprintf` before `// zero-dot W check:` in GPU3D.cpp shows clipped vertices.
- Game window frames are drawn ~8 px outside the WINDOW_LIST rectangle; the battle log is window x 16, y 136, 28 x 5 tiles.

## Roadmap (tick as you go; details in GOALS.md)
- [ ] Soft online (branch `online`, spec `docs/superpowers/specs/2026-12-02-soft-online-design.md`): [x] invader spike; item
  ledger (plan `docs/superpowers/plans/2026-12-02-item-ledger-and-invader-spike.md`): [x] logic, file, live bag/storage
  [x] movers [x] dungeon items [x] origins (gaps listed) [x] final review (suite 135/137, coop pictures); then [ ] server and account (plan `docs/superpowers/plans/2026-12-03-online-server-and-account.md`): [x] service (`server/`) [x] sync [x] HTTP [x] client upload [x] Online tab [x] final review [ ] deployed [ ] invasions (plan `docs/superpowers/plans/2026-12-03-team-snapshots-and-invasions.md`: [x] team string [x] server [x] placement [x] protections (held items unobtainable) [x] quicksave [x] reward [x] client [x] UI and docs [x] branch review (7 minors in EOS_STATUS 2026-12-04); [x] remove friend rescue (owner, 2026-12-04)); [ ] bounties (design `docs/superpowers/specs/2026-12-04-bounties-design.md`): [x] spike; wanted team (plan `docs/superpowers/plans/2026-12-04-wanted-team-bounties.md`): [x] model [x] server [x] board job [x] floor [x] win/loss/quicksave [x] client and setting [x] real board (taking the job; the fight from town is a user check) [x] final review; [ ] team challenge (plan `docs/superpowers/plans/2026-12-04-team-challenge-bounties.md`): [x] model [x] cafe letter (ctest 17/17, 2026-12-09) [x] boss room (arrival; forms appear as written; a loss is final, owner 2026-12-09) [x] online results pinned (server test, client does not resend a 400), docs; [x] quicksave in the challenge room (`challenge_quicksave`, test hooks `EOS_TEST_BOUNTY_BEATEN` / `EOS_TEST_BOUNTY_FINISH`)
- [x] 2026-11-26 QoL tier 1 (GOALS.md): dungeon speed 1-4x (`game.dungeon_speed`, key D) and text speed 1-4x/instant (`game.text_speed`); fewer-pauses toggles (`game.no_tips`, `weather_no_stop`, `short_camera_pauses`, `fast_chimecho`); intro skip (`game.skip_intro`); move keys 1-4, Complete Team Control, Exp. Share, push allies, partner traps, pitfall tweak, no one-room Monster Houses, starter / same-type partner (tier 2 done); AppraiseAll (`game.appraise_all`; custom text ids 0xFF00+ via `eos_custom_string`); skip cutscenes already seen (`game.skip_seen_scenes`, tier 1 done); tier 3: [x] auto-explore (action `auto_explore`, key E) [x] move stats display (`game.move_stats`) [-] timer/FPS and soft reset (dropped, user 2026-11-27); [x] item / IQ details (`interface.item_info`) [ ] soft reset
- [x] 2026-12-10 Fast headless screenshot runs (TESTING.md "Screenshot runs draw cheaply"): all 39 cheap scenarios pixel-identical to full quality, 5.9x faster
- [x] Cleanup 2026-10-27: Wii cutscene/disc code, FFCC site removed; CodeGraph index lives in `port/.codegraph` (git-ignored)
- [x] Fork + licence audit, ROM registered, recompiler runs on EoS, hooks for threads/IRQ
- [x] Boots, intro + title screen render (frames 0-3000)
- [x] Remove recorded ov11 interpreter fallback (022e3ac0); zero ARM9 fallback calls through frame 5201 on New Game smoke
- [x] Scripted A/Start input reaches New Game menu and opening dialogue (`tests/eos_new_game_smoke.txt`)
- [x] Scripted quiz, stylus aura reading, partner selection/name confirmation and Chapter 1 beach scene
- [x] Dungeon cooperative task hooks; Beach Cave B1F renders and combat/experience runs
- [x] Scripted dungeon walking and X/B menu open/close (`tests/eos_opening_smoke.txt`, 64001 frames)
- [x] Local Beach Cave quicksave checkpoint + read-only resume replay (`tests/eos_resume_smoke.txt`, 9001 frames)
- [x] Complete Beach Cave from checkpoint: stairs/floor changes, final encounter, return to ground mode
- [x] Normal bed save -> return to title -> fresh-process Crew Room reload (see TESTING.md; hardware compatibility still untested)
- [x] Gamepad stylus (right stick + trigger), [x] single-screen layout with auto main screen, inset placement, blurred bar fill
- [x] Gamepad-only: touch-only aura bow on A (`kTouchActions`, 2026-11-07); [ ] Input: keyboard/gamepad on real hardware, mouse-as-touch real test; more ground/menu/dungeon smoke tests
- [x] Sound produced (`--audio-stats`, levels sane); [ ] listening test by the user; [ ] saves (card backup hook for fast saving: `Cardi_RequestStreamCommand` 0x02083db0)
- [x] Wide (16:9+, dynamic from window) 2D picture for ground maps/story scenes (intro, title, dungeons stay 4:3)
- [x] 2026-10-29 Beach Cave ending at 16:9: narration/fades cover the sides, title card (picture strip) stays 4:3
- [ ] Wide picture: 2026-10-27 Crew Room tested at 16:9/21:9/32:9 (edge gaps fixed 2026-10-27: width capped at 96 px and at what the map has room for); Treasure Town (mirrored map edges 2026-10-30, see EOS_STATUS; needs a save past Drenched Bluff: `tests/eos_drenched_bluff_clear.txt` now clears the dungeon, the ending is not scripted yet; save to `scenarios/eos-town/start/game.sav`), map-edge fill
- [x] Dungeon wide view 2026-10-29: floor ring buffer, darkness, sprites/visibility widened (see EOS_STATUS); [x] tile grid overlay (2026-10-29), [x] HUD/map in a left column (2026-10-29), [x] weather (fog/sandstorm 3D tiles to both edges, `eos_weather_columns`, 2026-11-09; tileset weather uses the same draw loop, 2026-11-19)
- [x] Dungeon team overlay: native RmlUi panel from guest memory (portrait from kaomado.kao, nickname/Lv/HP/XP bars in the game's window style; no DS screen); 2026-10-29 top-left, floor box, game HUD line hidden (`eos_dungeon_hud`); [x] map leader icon + crop fix (2026-10-29); [ ] ground-mode custom layouts
- [x] 2026-10-29 user bug dump: questionnaire side-band flicker fixed by tracking ground BG identity per engine; verified old-report reload and foreground interpolation
- [x] 2026-11-03 questionnaire/partner-screen edge band (wrapping map, negative chunk) fixed; aura talk box (screen 1) native
- [x] 2026-11-03 picture-sheet maps (storm bg 330, sea bg 413, 10 more from a ROM scan) stay 4:3 (`tools/picture_sheets.py`)
- [x] 2026-10-29 fixes: bounded/wrapping report notifications (including 200% UI), background audio uses frame-timer pacing; hardware listening check remains
- [x] 2026-10-29 F1 Video: remove DS layout/inset rows; persistent resolution presets/custom size, desktop fullscreen
- [x] Local bug reporting (2026-10-29): F1 > Screenshot / Bug dump, multiline description, PNG + replay checkpoint folder/ZIP; reload with `--load-bug-state` (see TESTING.md)
- [x] 2026-11-03 F1 > Load dump: relaunch at a local dump's checkpoint (`load_bug_dump` in main.cpp, `proc::spawn`); dump replay runs unseen (no present/draw/interpolation; `EOS_RESTORE_SHOW=1` keeps drawing), ~2.4x faster
- [ ] Real snapshots: step 1 [x] threads resume from guest state (resume points, `EOS_SNAP_REBUILD`); step 2 [ ] serialize
  melonDS + runtime + port state, restore, F1 > Load dump from a cached snapshot (EOS_STATUS 2026-11-03 Snapshots step 1)
- [x] Controls overlay for testing (2026-10-29: DS buttons with keys/pad, lit while held, touch/stick/frame; Grave key or Settings > Interface)
- [ ] 2026-12-02 Native menus, full coverage (branch `menus`): friend code entry, Sky Jukebox, Options / Window Option native; [x] full ctest on it (118/118 with the 7 rerun); [x] merged, released as 0.6.9-alpha 2026-12-03; [ ] rescue mails received, Wonder Mail S sending, lottery, other menu styles (EOS_STATUS "menus 1")
- [x] Native presentation N0: passive window/text/portrait/draw inventory, repeatable fixtures, unchanged observer hashes (docs/NATIVE_UI_INVENTORY.md)
- [x] Native presentation N1: owned snapshots/lifecycle, passive diagnostics, bounded ordinary-input router, F1/replay guards (docs/NATIVE_UI_FOUNDATION.md)
- [x] Native presentation N2 portrait asset portion: expressions, dedicated/hardware flips, bounded asset lookup and texture keys (docs/NATIVE_UI_ASSETS.md)
- [x] Native presentation N2 completed glyph journals + bounded ROM normal/small font masks; waits/resets/pixel audits (docs/NATIVE_UI_TEXT.md)
- [x] Native presentation N2 actual VRAM commits + indexed bitmap assets, mixed order, DTCM colour arguments, both-engine audits (docs/NATIVE_UI_TRANSFER.md)
- [x] Native presentation N2 copied descriptor provenance + cursor OAM grouping/hardware attributes (docs/NATIVE_UI_DRAW.md)
- [x] N3 prerequisite audit 2026-10-30: off/shadow/supported setting, menu result/cancel sentinels
- [ ] N3 native windows (supported mode): menus, dialogue, bag, TextBoxes, portrait, moves, battle log + icons/colours (2026-11-01), Kecleon Shop/storage incl. collection menu (2026-11-02), team list (rich menus: coloured labels), area-name/team-info boxes, portrait ring closed, advanced menus (partner list, IQ skills), summary pages (2026-11-03), dungeon team-info box full column + menu growth fit (2026-11-05), survey: hidden-cursor menus, dungeon team list, Info scroll boxes, off-mode gate vs df49752 passes (2026-11-06); open: day care/job boards (postponed by the user), second-screen windows (not shown single-screen); style pass done 2026-11-02 (talk box wait arrows, frontend green theme done)
- [x] H1 native HUD/map size controls: independent persisted 50–200% sizes, left-column fit, native placement overlap, guest icon blink (2026-11-02; docs/NATIVE_UI_HUD.md)
- [x] H1 acceptance (EU/Linux, 2026-11-02): physical 1.25x/fullscreen/live growth, low HP/starvation/priority/recovery, dungeon portrait overlap and multi-speaker story
- [x] W0 native world shadow renderer/compositor contract: isolated static/scrolled dungeon floor comparison, unchanged visible output and measured costs (2026-11-02; NATIVE_WORLD_FOUNDATION.md)
- [x] W1 supported native dungeon floor/grid and ground chunk sources with current-segment ownership/fallback; hash, wide grid, floor-change and town gates (2026-11-02; NATIVE_WORLD_FLOORS.md)
- [x] W2 committed-group pilot: pre-cull descriptors, complete OAM provenance, native indexed atlas/positions, shadow/hash and GL-state gates (2026-11-02; NATIVE_WORLD_SPRITES.md)
- [x] W2 independent WAN assets/palettes and native submission before OAM constraints; no-slot overflow/edge/order/affine/blend gates (2026-11-02; NATIVE_WORLD_SPRITES.md)
- [x] W3 first integration gate: native UI/HUD/world report capture/replay, host-size override, virtual refresh checks and forced wide 3D darkness (2026-11-03; NATIVE_PRESENTATION_ROLLOUT.md)
- [x] W3 combined fades/transitions: completed compositor brightness, native RGB coverage/white endpoint, deterministic game UI cosmetics, 45000 exact frames through boss/ground and exact captured-report PNG (2026-11-03)
- [x] 2026-11-04 F1 > Debug: native vs original per part (UI classes, HUD cards/map, world floors/sprites), live, F4 = all original, F10 = DS / 16:9 / 21:9 view, Tab = speed-up; [ ] F4/F10/Tab/Shift+F10 physical-keyboard check
- [x] 2026-11-19 DS comparison window: original DS game in a second window, lockstep with the single screen (F1 > Debug > Rendering, `--ds-compare`); [ ] user check on the desktop
- [ ] Wider world view (2026-11-05): [x] dungeon floors/grid/darkness to 32:9 with native floors (unwrapped layers, split-frame segments); [x] dungeon native sprites (8bpp + extended OBJ palettes, split frames) and monsters shown to the edges (`eos_display_rect`); [x] ground past 96 px (`project_ground`, capture history); [x] past a ground map's edge its outer wall repeats (`edges` key, `cfie::edge_column`; non-repeating edges: 4-chunk band mirrored back and forth); [x] past a ground map's end black, camera stops at exit sides (2026-11-07, replaced the stepped-edge frame: `Presenter::set_map_edges`, `eos_ground_camera_clamp`); [x] ground sprites/NPCs and cutscene entrances past 96 px seen at 32:9 (town dump 7893, Koffing/Zubat dump 45460); [x] shadows and dungeon floor items past OAM's reach (simple objects: `eos_ground_shadow`, `eos_monster_shadow`, `eos_item_*`, `objects` key); [x] thrown-item shadows (`eos_thrown_shadow`, not seen in play) and stat-change arrows (`eos_stat_arrow_*`); [ ] ov29_022F2B74 (from SetLeaderAction, leader-centred: probably harmless)
- [ ] W3 rollout: [x] weather/darkness/effect census gates (2026-11-07), [x] all native rendering on by default (2026-11-07; vanilla only in F1 > Debug), [ ] transition gate's 325 common-centre ground frames (parked), scene-specific viewport rollout
- [ ] Native presentation N2 remainder onward: visibility/palette/composition/ownership, menus/dialogue, HUD scaling, selective world passes (docs/NATIVE_PRESENTATION_PLAN.md)
- [x] Scene layouts (2026-11-07): per-scene table picks the shown screen, hidden screen's native windows over it; opening, guild
  registration, walking/talking, dungeons (`game/src/scene_layouts.txt`, survey `EOS_SCREEN_SURVEY`); [x] menu styles setting (Classic/Soft/Cards/Double rim/Glass, 2026-11-28); [x] `show=both` stacked
  scenic scenes with a glide (2026-11-27: beach rows, guild front at sunset; more rows to pick); [x] first routine of chapters
  M04-M26 (2026-11-19, `tools/eos_story_survey.sh`); [x] all later main-story routines (2026-11-19, 25 rows); [ ] special episodes (36 owner picks in, 2026-12-07, branch `recycle-columns`; unpicked scenes keep automatic)
- [x] Custom menu layouts: [x] menus in columns over the whole window (2026-11-07, `menu_layout.{hpp,cpp}`, user choice: menus | list | boxes, dimmed picture), [x] dungeon HUD/minimap placement: drag to place (2026-11-07, Arrange dungeon HUD)
- [x] Clearer / larger text (2026-11-07): Settings > Interface > Game text Pixel/Smooth (`interface.game_font`), Talk box size 100-150% (`interface.talk_size`)
- [ ] Rename skypc/cfie -> SkyPC; new UI art; neutral app name. Done 2026-10-27: Wii disc, spell ring, WFC code removed (movies, DS-protect code still to check)
  (2026-10-27: start-screen title/colours + FFCC-only settings rows removed from the UI only; underlying code, window title, binary names, art still open)
- [ ] US + JP (ROM hashes, ELFs per region, per-region hooks)
- [ ] Packaging: AppImage built + smoke OK 2026-10-27 (`tools/package.py linux`, Docker; `SKYPC_ENGINE=podman` and `--prepare-only` since 2026-11-19), Windows exe (cross-built on Linux: `./dev x python tools/package.py windows --accept-ms-license`, zip builds, setup + start screen verified under Proton 2026-11-25, not yet on a real Windows PC; CI job `package-windows` 2026-11-24 never run), macOS dmg (see docs/PACKAGING.md); CI check for no game data
- [ ] Achievements: [x] local list, window, pop-ups, warnings and RecompLauncher channel (2026-11-30, first release 0.6.5), [ ] late-game flags on a real save, [ ] real RecompLauncher check and list submission
- [ ] Mod support: SkyTemple ROMs; native hook API
- [ ] Co-op, both players lead (design agreed 2026-12-01, `docs/COOP.md` build order): [x] camera check (position per player is safe, target is not; ctest `coop_camera`), [x] ownership + router, turn by turn (2a, `game.coop`), [x] moves shown together (2b), [x] free roam (2c), [ ] per-player port menus, [x] loopback netplay (2026-12-10, `--coop-host` / `--coop-join`), [ ] own views ([x] online camera per player, [ ] local split screen), [x] netplay UI, [x] 4 players, [x] fights scale, [x] one-page bag per player, [ ] guests bring their own character (docs/COOP.md), online play ([x] `server-rs`, [x] client, Online window and docs 2026-12-16, [ ] deployed, [ ] user checks (two PCs, Windows, macOS), [ ] reconnect to a running dungeon, co-op and seamless, also after a restart, [ ] in-game well menu (plan 3))
- [x] 2026-12-10 Co-op Host / Join screens (COOP.md step 6); [ ] tried by two people over a real network; [ ] relay deployed

## Working agreements
- **Rule (user, 2026-11-06): native first, bugs parked.** Finish the native implementation and native renderer before investigating
  bugs. Add look checks the user must do and every bug found (by the user or you) to `docs/USER_CHECKS.md`, one line each, and
  continue the native work; only fix a bug that blocks it. Next native steps: bottom of USER_CHECKS.md.
- Handover 2026-10-29 (questionnaire flicker): newest EOS_STATUS section. Local report fixture under
  `scenarios/eos-questionnaire-flicker/report/` is git-ignored. `--ignore-bug-state-version` allows validating the original
  `f19e7b8` dump with the fixed build; the hash must still match at frame 6600. Ground masks live in `cfie_hooks.cpp`
  `mark_ground_layers`; the GPU patch is in `third_party/CMakeLists.txt`. No scroll-value matching remains.
- Handover 2026-10-29 (bug reports): read the newest EOS_STATUS section and TESTING.md's local bug-report section.
  F1 > Screenshot / Bug dump uses `ui/menu_bar.cpp` and `SdlHost::begin_report/finish_report` (`main.cpp`). Recording
  starts before boot (`start_checkpoint`); runtime `state_hash()` checks RAM/clock on reload. `initial.wfc` is required,
  including an empty file for a new profile. `ctest -R bug_report` tests the real form and an extracted ZIP reload.
  The desktop build includes the feature; packaging still needs rebuilding. No new dependencies or copied assets.
- Handover 2026-10-29 (session: desktop launcher, controls overlay, map leader icon, map crop). Read the top four EOS_STATUS sections.
  Launcher: `~/Desktop/skypc.desktop` runs `build/game/skypc` + EU ROM with the user's real settings/save (so a rebuild is what the user plays).
  Controls overlay: `settings.controls_overlay` + bindable `Action::ShowControls` (default Grave/`^`); `main.cpp` `controls_update` -> `ui::set_controls_view`
  (mutex) -> `Overlay::update_controls`, top right. The user has it switched on in their settings.ini.
  Map leader icon: game sprite from `FlashLeaderIcon` (EU 0x0233A5F4), suppressed by `eos_leader_icon` (r0 = 1), redrawn as `.map-leader`; map pixel of
  floor tile (x, y) = (4x, 4y + `eos::kMinimapTileY` (-8)), used by the crop and the icon.
  Test runs: always pass `--no-settings` to `tools/eos_smoke.sh` (it otherwise saves `--scale`/`--set-at-frame` into the user's settings.ini; happened once
  this session, graphics.scale was put back to auto).
  Next, in order: (1) user look at the overlay column at their window size, maybe an overlay size setting (scale into `overlay::Input`); (2) `team_overlay`
  off -> game HUD + map back (untested); (3) controls overlay in ground mode (does it cover game windows top right?); (4) fog/dark floors at 21:9;
  (5) Treasure Town save.
- Handover 2026-10-29 (session: tile grid, overlay column, dynamic resolution). Read the top three EOS_STATUS sections. Where things live:
  tile grid `eos_tile_grid_draw/hide` (`cfie_hooks.cpp`, BG2); game map hidden by `eos_minimap_entry` (`instead` on ov29 0x0233AAFC) and redrawn natively:
  `cfie::minimap_cells` -> `eos::read_minimap`/`read_floor_extent` (`team_overlay.cpp`) -> `ui::set_minimap_image` -> `Renderer::update_minimap` (`ui/host.cpp`);
  leader icon: a sprite (`FlashLeaderIcon`), suppressed by `eos_leader_icon` and drawn as `.map-leader` over the native map;
  geometry `overlay::layout` (`overlay_layout.cpp`, pure, ctest `overlay_layout`; change rules there, not in `ui/overlay.cpp`); hiding under game windows `under_window` (`main.cpp`).
  Test at any size: `SDL_VIDEO_DRIVER=offscreen ... --window-size WxH`, `EOS_FAKE_TEAM=4`; live resize only in a real window (`--resize-at-frame`).
  Next, in order: (1) the user looks at their own window size, maybe an overlay size setting (scale into `overlay::Input`); (2) `team_overlay` off -> game HUD + map back
  (untested; `--set-at-frame` writes settings.ini, delete it after); (3) fog/sandstorm and dark floors at 21:9 (`RenderWeather3D`); (4) Treasure Town save (script the Drenched Bluff ending).
- Handover 2026-10-29 (overlay column): start with the top section of EOS_STATUS.md. Layout is `ui::team_layout` (overlay.cpp); map pipeline is `eos_minimap_entry` -> `cfie::minimap_cells` -> `eos::read_minimap` -> `ui::set_minimap_image` -> `Renderer::update_minimap`.
- Handover 2026-10-29 (dungeon HUD): start with the top section of EOS_STATUS.md. The game's HUD line is skipped by `eos_dungeon_hud` (`instead` hook on DisplayUi) while
  `settings.team_overlay` is on; the panel (`ui/overlay.cpp` `update_team_panel`, styles in `game/ui/res/rml/overlay.rcss`) is top left with a floor box. Data path: hook -> `cfie::hud_*`
  atomics -> `main.cpp` `team_update()` -> `ui::TeamPanelView`. Untested: low-HP/empty-belly window blink, upward dungeons ("3F"). Test with `--set-at-frame`? It writes
  `~/.local/share/SkyPC/ExplorersOfSky/settings.ini` (did not exist before; delete it after).
- Handover 2026-10-29 (wide cutscenes): start with the top section of EOS_STATUS.md. Picture-strip ground backgrounds are listed in `is_still_picture()`
  (`cfie_hooks.cpp`, generated list `game/src/picture_sheets.inc`); a scene still showing a neighbouring picture or a seam in the sides: check with `EOS_LOG_CAM=1`, then fix the scan, not the list. Full-screen fades
  in wide ground/dungeon rely on `ffcc_wide_3d_sides` + the edge-vertex rule in `third_party/CMakeLists.txt` (GPU3D vertex patch).
- Handover 2026-10-27 (packaging): Linux AppImage builds and works end to end: `python3 tools/package.py linux --version 0.4.0-alpha`
  (Docker, ~20 min cold, faster cached) -> `dist/SkyPC-*.AppImage`; check it with `... --smoke "<EU ROM>"` and read
  `dist/smoke-linux.png`. Trap: embedded config is `../config/eosEU/*` (`config_dir()` in `game/src/setup.cpp`); a new region needs its own
  folder plus a branch there. Next job: rebrand (package.py `README_TXT`/names/desktop, start-screen title/art/version string in `game/ui`).
- Handover 2026-10-27: start with the top section of EOS_STATUS.md. Open question to the user was: supply a Treasure Town save, or script a Drenched Bluff clear (slow). Wide gate is `title_seen_ && overlay 11 && !dungeon` in `main.cpp`.
- Handover: use this same workspace to retain the git-ignored ROM/checkpoints. All three baseline save hashes are
  recorded in TESTING.md / EOS_STATUS.md; they were verified intact at handover. A fresh clone needs local game data regenerated.
- Next implementation: native presentation N2 (docs/NATIVE_PRESENTATION_PLAN.md), grounded in the N0 inventory and N1 foundation.
  Use the Crew Room/Beach Cave/Drenched Bluff checkpoints and fresh opening UI fixtures documented there.
- Update `docs/EOS_STATUS.md` (new dated section on top: done, broken, next) before ending a session; commit in `port/`
  (this repo only; never commit in pmd-sky unless the user asks).
- Keep `docs/LICENSING.md` accurate; GPL-3-compatible dependencies only.
- Decompile and rewrite the game functions a change fundamentally needs (renderer, camera, layouts, menus) as `replace` hooks in
  `game/src/` (user, 2026-10-29); the rewrite need not match, only behave like the original where not meant to differ. Not for its own sake.
