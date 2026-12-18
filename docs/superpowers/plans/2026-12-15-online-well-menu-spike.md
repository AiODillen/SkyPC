# Well menu spike: answers (EU ROM, branch `online`, 2026-12-18)

Method: ExplorerScript decompile of all 3760 ROM scripts (skytemple-files, local only), SSA/SSE layout dumps, BMA renders
of the Crossroads, pmd-sky asm + pmdsky-debug symbols, and headless runs (copy of `scenarios/eos-town/start/game.sav`,
`--read-only-save`, one game process at a time). Nothing tracked was edited, nothing was built. EU address = NA address
+ 0x9A0 in ov11 (checked on `ov11_022F74A0` -> 0x022F7E40 in `game/config/eosEU/functions.txt:8806`).

Important correction to the stub's premise: **the well at the Crossroads is the vanilla save point.** Interacting with it
runs `HANYOU_SAVE_FUNC` ("Would you like to save your adventure?"). A takeover must keep saving possible.

## 1. Which map is the Crossroads with the well, and when is it reachable?

- Script level (ground "level" / scene folder) **P01P01A = level index 224** (LEVEL table EU 0x020A5BD8, row
  `(224, 6, 224, 65535, 'P01P01A')`; neighbours P01P02A=225, P01P03A=226, P01P04A=227; Treasure Town T01P01A=323,
  guild front G01P01A=195).
- There is no `SCRIPT/P01P03A` folder. Level 226 (background map `p01p03a`: the same Crossroads plus a hole and sign at the
  bottom left) uses the scripts of folder `SCRIPT/P01P01A`. `P01P01A/enter00.exps` picks `back_SetGround(LEVEL_P01P01A)` while
  `scn($SCENARIO_MAIN) < [6,4]` and `LEVEL_P01P03A` afterwards (special episode type 2 also P01P03A). Observed at
  chapter 14.1: `SCENE ... map=226 enter=224 script=request/5/224/UM13`: background map 226, script level 224.
  So any check must use the **script level 224** (word at EU 0x02325ABA, also `[gs+0xFA]` = 224 in the dump), not the map id.
- The well is in the picture (BMA `p01p01a`/`p01p03a`, stone well with wooden roof at about tiles x 34-42, y 11-18 of the
  54x57 map) and in the layout (`SCRIPT/P01P01A/enter.sse`): **layer 11, object `NULL`, script 42, at (37,15), hit box 3x3.**
  `enter00.exps` runs `supervision_StationCommon(0); supervision_StationCommon(11);` unconditionally before the
  story-dependent layers (6, 7, 10, 13 ...), so the well layer exists in the main story and in special episodes at every
  scenario state in which the map can be entered.
- Other things on this map: Chimecho Assembly Post bell (layer 7, `NULL script 27` at (39,19), 2x1, `enter27.exps`), guild
  signpost (layer 0 script 24), exit triggers 1-4 (GETOUT_NORMAL; trigger 4, east exit, runs `enter04.exps` =
  `main_EnterAdventure(-1, 30)`, the Destination list, which we do not touch), trigger 5 / script 40/41 at (16..21,28).
- Entry points: guild front (GETOUT 195), Treasure Town sign (`T01P01A/enter20`), P01P02A (225), 202, 227. First visit plays
  `M00P1301` (Chimecho, ~3000 frames, request/6/224/M00P1301) before free walking starts (`request/4/224` then
  `request/5/224/UM13`).
- Story states: reachable from the first Crossroads visit (chapter 4.3 onward in the main story, where the save point of the
  Crossroads is the vanilla way to save) to the end game. Not fully mapped: layers 6/7/10/13 and the NPCs vary at the
  `SCENARIO_MAIN` thresholds [6,3], [6,4], [7,3] and 29.x, so the free-walk area has different things in it, but the well
  layer (11) does not. Not verified: special episodes 0/1/3+ (type 2 uses `UN04` and layers 13+10; the well layer is the same
  `StationCommon(11)` call).
- Observed: with `--story-point 14` on the eos-town save, free walking at frame 19545; the well works there.

## 2. How do scripts define an interactable, and where is its action dispatched?

- Definition: SSE layouts list per layer *actors*, *objects* and *performers*, plus *events/triggers*. An object has a
  name (`NULL` = invisible), position, hit box and a **script id**; the script is `enterNN.ssb` in the level folder (`NN` =
  script id, here `enter42.ssb`). `StationCommon(layer)` in `enter00` loads a layer into the actor/object tables.
- Dispatch (runtime, verified): hero control (ov11, NA `ov11_022EAA24`, EU +0x980; pad read at EU 0x022EB400, A = pressed
  bit 0) finds the object it faces (`GetCollidingObjectId` 0x022FD6B8), `ov11_022F8BB4` (EU 0x022F9554) -> `ov11_022FED74`
  (EU 0x022FF714) reads the object's record (+4 = 1, +8 = script id 42) and calls **`ov11_022F74A0` (EU 0x022F7E40)**, which
  only *queues a request*: `[gs+0x10C] = 8` (pending type), `[gs+0x11E] = r0` (1), `[gs+0x120] = r1` (script id 42), unless a
  request is already pending (`[gs+0x10C] == 1` returns). Actor talk (`ov11_022F8A20`, EU 0x022F93C0) uses the same function
  for NPCs (partner: `request/8/1/1`).
- The next frame the request dispatcher `ov11_022F766C` (EU 0x022F800C, switch on the accepted type `[gs+0xF4]` 3..8) copies
  the pending fields to the accepted ones (`+0x106` = 1, `+0x108` = 42, `+0xF4` = 8) and calls `ScriptStationLoadTalk`
  (0x022E5D24), which starts the talk routine on actors/objects/performers.
- Memory evidence (RAM dump at frame 20930, GROUND_STATE_PTRS 0x02325834 -> 0x0211617C): `+0xEC` script running = 1, `+0xF4`
  = 8, `+0xFA` = 224, `+0x106` = 1, `+0x108` = 42, `+0x11E` = 1, `+0x120` = 42, level words 0x02325ABA = 224. Log line
  `SCENE f=20921 ... script=request/8/1/42 -> line 75 talking to someone while walking`, and the screenshot shows the
  vanilla save prompt with its three entries.
- Script path for the well: `enter42.ssb`: `ExecuteCommon<ACTOR_TALK_MAIN/SUB>(CORO_LIVES_REPLY_NORMAL,0)`;
  `SetAnimation<ACTOR_ATTENDANT1>(2)`; `se_Play(16130)`; `$SCENARIO_MAIN_BIT_FLAG[7]=1`; `CallCommon(CORO_HANYOU_SAVE_FUNC)`
  (common routine 52, COMMON/unionall.exps ~line 636: `message_SwitchMenu(0,3)` "Save and Continue" / "Save and Return to
  Top Menu" / "Don't Save", then `message_Menu(MENU_SAVE_MENU)` / `ProcessSpecial(PROCESS_SPECIAL_JUMP_TO_TITLE_SCREEN)`);
  `JumpCommon(CORO_END_TALK)`. `HANYOU_SAVE_FUNC` is used by about 100 other scripts (camps, etc.), so a hook on the common
  routine start alone cannot tell the well apart; the request (level 224 + script 42) can.

## 3. Hook-only takeover (hooks.txt + `*_hooks.cpp`, no ROM/save change)?

Yes in principle, **no ROM data or save change is needed**; hooks are EU only (`game/config/eosEU/hooks.txt`; US/JP have no
hooks), and a new hook needs the game module rebuilt. Nothing here was implemented or run as a hook, so the decision
below is an analysis, not a verified result.

Recommended hook point: `ov11_022F74A0` at EU **0x022F7E40** (60 bytes, an `a`/decoded function in functions.txt, so the
`instead`/`before` forms work). r0 = 1 (object record +4), r1 = script id. Filter: `peek16(0x02325ABA) == 224 && r1 == 42`
(and r0 == 1). Alternatives, worse: the dispatcher 0x022F800C (558 bytes, return value ignored, harder to substitute),
`ScriptStationLoadTalk` 0x022E5D24 (runs after the request is accepted, r0 ignored), a `point` hook at 0x022EB400 (needs
facing geometry), or `CallCommon(HANYOU_SAVE_FUNC)` (not unique).

Two designs:

- **A (recommended for v1, lowest risk): `before` hook that only records "the well was used".** Vanilla then runs as always
  (save prompt appears). The frame loop opens the well menu in an RmlUi window above the game (the game keeps emulating
  behind it, receives no input, `input_hold_`). Saving stays as the vanilla prompt behind the window; closing the window
  gives the prompt back. It cannot desync (no emulated state is changed) and needs no safe-skip. Cost: the save prompt is
  visible behind the window; to fix that cosmetically the menu could present itself as "Well: Save | Online".
- **B (nicer, riskier): `instead` hook that swallows the request** (return 1 without queuing) for the well and show our
  menu first, with a button "Save" that re-queues the original request by calling the function with the saved r0/r1
  (`ntr_call`). Risks: callers then run `KeyWaitInit` and `SetActorTalkMainAndActorTalkSub(actor, -1)` as if the talk had
  started, and the talk-state of the hero (turned toward the well) is left set without a script to end it; the state
  after a skip is not verified. Task 1 of the plan checks this before B is chosen.

Do not nest UI loops inside the hook (it runs in a guest frame inside emulation; `answer_vote()`'s nested loop runs
between frames only). Hook precedents: `eos_ground_repeat` (jump, speed_hooks.cpp:922, hooks.txt:266), no-rescue instead
hooks (no_rescue_hooks.cpp, hooks.txt:356-357), Appraise-all menu injection (`eos_appraise_menu`, speed_hooks.cpp ~788-810,
shows the use of `ntr_call` and a menu table on the guest stack), `eos_custom_string` (string ids >= 0xFF00 are ours).
Registration: declare `extern "C"` and add a `{"name", &fn}` row in `game/src/cfie_hooks.cpp` (~1572-1594 declarations,
~1718-1739 table) and add the .cpp to `game/CMakeLists.txt:126`.

## 4. Native menu while the ground scene waits; how does control return?

- RmlUi window: `ui::push_document(make_online_window())` (online_window.{hpp,cpp}, already reachable from F1 "Online",
  menu_bar.cpp:137, and Settings > "Account, friends and games", settings_window.cpp:757). While `ui::any_document_visible()`
  the game keeps emulating but input is held (main.cpp:2203-2207, 4430). When all documents close,
  `resumed()` (main.cpp:2352) saves settings and sets `input_hold_ = true` once more (the closing key is not game input).
  The ground script (save prompt) simply continues. So control returns by closing the window; nothing to restore.
- Pattern to open it from emulation events: set an atomic flag in the hook (like `cfie::test_wonder_mail`, `cfie::scene_repeat`),
  consume it in the frame loop between frames (next to `online_play_tick()`, main.cpp:2585/2605/3414) and call `push_document`.
  Modal-over-ground precedent: `answer_vote()` (main.cpp:3060-3140): `ui::Modal` plus a nested pump loop for up to 30 s, only
  when `coop::own_walker(ground).free`.
- A window in the game's own style (as the Appraise injection) is possible with hooks only (a menu table built on the guest
  stack and `CreateSimpleMenuFromStringIds`), but is limited to string-id menus that cannot show live data (friends,
  status) and cannot call the service. The port's native UI layer (`native_ui_*`) only re-renders existing game windows. So:
  **use the RmlUi window**.

## 5. What the menu must not do during a session, and how it is known

Known from: `play_.guest()` / `hosting()` (online_play.hpp), `net_` (lockstep session), `seamless_`, `cfie::coop`,
`cfie::seamless`, `online_story_`, `online_visit_`, `run_phase_` (`Run { None, Waiting, Packaging, Arriving, On }`,
main.cpp:~5620), `vote_from_`/`vote_since_` (vote pending), `cfie::free_walking` (main.cpp:796, from scene key
`request/3/` or `request/5/`), `coop::own_walker(ground).free`, and guest memory (`presence_of(eu, runtime_ && ground_, dungeon,
open)`; DUNGEON_PTR 0x02354138; GROUND_STATE +0xEC/+0xF4).

- Guest of someone's room: no opening/joining/hosting ("leave it before opening your own", already enforced in
  online_window.cpp:541-548, 657-665). The well menu only shows a refusal toast, or the window with the existing guard.
- Story together running (lockstep `net_`, `cfie::coop && !cfie::seamless`): guests cannot talk (the host leads), so the
  hook cannot fire on a guest; on the host the emulated state is shared, so the hook must not change emulation (design A:
  it does not). No list/accept/open once the story began (`online_story_`, `story_runs`, online_window.cpp:609-623).
- Seamless (each player has an own game): allowed while free walking and `run_phase_ == Run::None`; refused while a
  vote modal is pending (`vote_from_ >= 0`), during `Waiting/Packaging/Arriving/On`, and in a cutscene (free walking is
  false; "a player in a cutscene is busy").
- Cutscene or script: the hook fires only on a type-8 request from free walking, but also gate on `cfie::free_walking`.
- Not blocking: no waiting on the service inside the frame; `netapp::post` only (service has its own thread).
- No cheats in online play, and saving while carrying a borrowed run is blocked: design A leaves the vanilla save prompt
  intact so this rule keeps being applied by whatever already enforces it (not re-verified here).
- US/JP: no hooks; the F1 Online tab remains the way in (state this in the docs).

## 6. Headless test

- No Crossroads save exists in `scenarios/` (`eos-drenched-bluff`, `eos-guild`, `eos-town` = chapter 4.3 Crew Room; git-ignored).
- Verified route (deterministic, about 21,000 frames, 2.5-3 min on this box): copy of `scenarios/eos-town/start/game.sav`,
  `--auto-continue --story-point 14`, `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy FFCC_NO_CRASH_DIALOG=1
  EOS_SCENE_TRACE=1 EOS_STORY_TRACE=1`, `--renderer software --no-interpolate --window-size 512x384 --unpaced
  --read-only-save --data-dir <fresh> --input-script script.txt --exit-after-frames 21500`. Script: `press A 2` every 45
  frames from 300 to 16400 (story-point-14 scenes, town, Chimecho scene M00P1301), free walking at frame 19545, then
  `press Up 18` x9 and `press Right 14` x3 in rounds, `press A 2` at frame 20920 = at the well. Script kept in
  `work/spike/run4/script.txt` (run5 = same, plus RAM dump).
- Evidence the test can assert: log `SCENE f=... script=request/8/1/42` (EOS_SCENE_TRACE), screenshot of the prompt.
- As a ctest scenario (`tests/scenarios/*.txt`, runs through `tools/scenario_test.py`; `save`, `repeat`, `step`, `env`, `arg`,
  `expect`, `shot`, `ui`): `save eos-town` + `arg --story-point 14` + the repeat/step lines above + `expect
  request/8/1/42`. It is long; better: create a Crossroads save once with a local helper (play the route, take
  `game.sav` at frame ~19600 from the run folder; local, git-ignored, never committed), then the scenario starts at the
  Crossroads in a few hundred frames (`save eos-crossroads`).
- The menu itself: a UI script with `--online-fake` (canned snapshot; see `tests/eos_online_ui.txt` and
  `tests/scenarios/online_ui.txt`) pictured with `shot:` and compared; the hook trigger is checked by the log line
  `well: opened` (to be added) and, for a session guard, by `expect`/`forbid` lines.

## What was not verified

- That the `before`/`instead` hook on 0x022F7E40 works (nothing was built); the skip state of design B.
- That `r0` is 1 for every object (observed once) and that no second object at level 224 uses script 42 (layout dump says one).
- Level 226 vs 224 behavior of the hook after the story change (same scripts, expected same).
- Special episodes, and the exact story range in which `enter42` exists (the layer is unconditional in `enter00.exps`).
- Seamless/lockstep interplay (read from code and COOP.md only, not run).

## Scratch artifacts left (untracked, git-ignored, contain game data; never commit or upload)

`/home/niklas/dev/personal/SkyPC/work/stvenv-spike/` (venv), `work/exps-spike/` (decompiled game scripts), `work/spike/`
(layout dumps, rendered maps, run1..run5 with saves, screenshots, RAM dump `run5/ram.bin*`).
