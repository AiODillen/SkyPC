# In-game well menu at the Crossroads (plan 3) Implementation Plan

**Dropped (owner, 2026-12-18): no in-game well menu; the game menu (F1 > Online) is enough. Kept for reference only; the
built version is on the local branch `keep/well-menu`.**

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A player reaches online play from inside the game: interacting with the well at the Crossroads opens a native
menu (open my game, find a game, friends, settings) backed by the same service as the Online window
(design: `docs/superpowers/specs/2026-12-11-online-server-design.md`, "Client work"). Saving at the well stays possible.

**Architecture:** The well (Crossroads, script level 224 = `SCRIPT/P01P01A`, object script 42 at tile (37,15), the vanilla
save point; `enter42.ssb` calls `HANYOU_SAVE_FUNC`) is detected by a `before` hook on the request queue function
`ov11_022F74A0` (EU 0x022F7E40; `r0` = 1, `r1` = script id). The hook only sets an atomic flag (no emulated state is
changed: no desync risk, vanilla save prompt still runs). The frame loop consumes the flag between frames, decides with a
pure function (`well_menu::decide`) from the session state (guest, story together, seamless vote/run, scene) and opens the
Online RmlUi window on a "Well" start page above the game; the game keeps emulating without input behind it and control
returns when the window closes (`resumed()`).

**Tech Stack:** C++20, existing recompiler hooks (`game/config/eosEU/hooks.txt`, `game/src/cfie_hooks.cpp`), SDL3 + RmlUi UI,
`netapp`/`skyonline::Service` snapshots, CMake tests under `tests/`, scenario tests (`tests/scenarios/*.txt`), `./dev port build|test`.

**Spec:** `docs/superpowers/specs/2026-12-11-online-server-design.md` ("Client work"); spike answers in
`docs/superpowers/plans/2026-12-15-online-well-menu.md` (stub) and the spike notes it was written from.

## Global Constraints

- EU only: hooks exist only for `eosEU`. US/JP keep the F1 "Online" tab; the docs say so.
- Never change emulated state from the well hook (design A). The hook may read memory and set an atomic; it must not nest a
  UI loop or block (it runs inside a guest frame). Co-op lockstep peers must stay in step: the hook behaves identically on
  every machine and the menu opens locally only.
- No ROM data, no save format change, no new game files. No ROM, save or game data in git or scenario files (saves stay
  in git-ignored `scenarios/`).
- All network work stays off the game thread: the menu reads `netapp::snapshot()` and posts commands only.
- The well keeps working as a save point: the vanilla prompt is never removed or auto-answered.
- A guest of someone's room, a story-together session, a pending vote and a cutscene never open a second session from
  the well (rules in Task 2); the player gets a short explanation instead.
- Tests: add each new test as a `tests/CMakeLists.txt` target (pattern of `test_netplay`), run with
  `./dev port test -R <name>`; the full `./dev port test` stays green. `./dev port build` first when sources changed.
- Commit per task in the `online` worktree: `git -c user.name=ndillenberger -c user.email=dillen@aio.rest commit ...` with
  message `online well: <task>` and the trailer `Co-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>`. Do not push.
- Update `docs/EOS_STATUS.md`, `docs/HANDOFF.md`, `docs/FEATURES.md`, `docs/PLAYING.md`, `docs/COOP.md`, `docs/USER_CHECKS.md`
  in Task 6 (skypc-port skill rule).

## Review Focus

1. The hook fires for the well only: not for other scripts that call `HANYOU_SAVE_FUNC` (camps), not for the partner
   (`request/8/1/1`), not on map 226 vs 224 confusion (use the script level word 0x02325ABA = 224). Task 1, 3.
2. A refused open (guest, story together, vote, scene) never leaves the game input-held or the save prompt stuck. Task 2, 4.
3. The vanilla save prompt and our window at the same time: closing the window returns exactly to the prompt; a save made
   while a session carries a borrowed run keeps being blocked by the existing rule. Task 4, 6.
4. Co-op lockstep: a hook that fires on a host while guests are in the same scene changes nothing emulated. Task 3, 6.
5. The window stays usable with the server down, online off, or no account (existing Online window states). Task 5.
6. A second A press or a repeated flag while the window is open does not stack windows. Task 4.

---

## File structure

| File | Responsibility |
| --- | --- |
| `game/src/well_menu.hpp/.cpp` | pure logic: `is_well(level, r0, r1)`, `Context`, `Decision`, `decide(Context)`, refusal texts |
| `game/src/well_hooks.cpp` | `eos_well_use` hook (EU 0x022F7E40): reads level/r0/r1, sets `cfie::well_used`; optional `EOS_WELL_TRACE=1` log |
| `game/config/eosEU/hooks.txt` | one line: `ov011 022f7e40 before eos_well_use` |
| `game/src/cfie_hooks.cpp` | declaration + table row for `eos_well_use` |
| `game/CMakeLists.txt` | add `src/well_menu.cpp src/well_hooks.cpp` to the sources (line 126 list) |
| `game/src/main.cpp` | `well_tick()` next to `online_play_tick()`; builds `well_menu::Context`; opens the window or shows the refusal toast |
| `game/src/ui/online_window.hpp/.cpp` | `make_online_window(Start start = Start::Default)` with `Start::Well` page |
| `tests/test_well_menu.cpp`, `tests/CMakeLists.txt` | unit test of the pure logic |
| `tests/scenarios/online_well.txt`, `tests/scenarios/online_well_refused.txt`, `tests/eos_online_well_ui.txt` | scenario and UI tests |

---

### Task 1: Confirm the hook point (trace only) and the skip question

**Files:**
- Create: `game/src/well_hooks.cpp` (trace form only: logs, returns, changes nothing)
- Modify: `game/config/eosEU/hooks.txt`, `game/src/cfie_hooks.cpp`, `game/CMakeLists.txt`
- Create: `tests/scenarios/online_well.txt` (trace expectations only)

**Interfaces:**
- Produces: `extern "C" void eos_well_use(NtrCpu*)` (a `before` hook; registered by name); log line
  `well: use level=<n> r0=<n> script=<n>` when `EOS_WELL_TRACE=1`.
- Consumes: `NtrCpu` registers (`c->r[0]`, `c->r[1]`), `ntr_rd16` of EU 0x02325ABA (script level), hook table format.

- [ ] **Step 1: Write the failing scenario test**: `tests/scenarios/online_well.txt`: `save eos-crossroads` (a local save,
  see Task 6 for how to make it; until then use `save eos-town` + `arg --story-point 14` and the A-mash route from the spike:
  `repeat 300 16400 45 press A 2`, walk Up x9 / Right x3 from frame 19600, `step 20920 press A 2`), `env EOS_WELL_TRACE=1`,
  `env EOS_SCENE_TRACE=1`, `frames 21500`, `expect ^well: use level=224 r0=1 script=42`, `expect request/8/1/42`.
  Run `./dev port build && ./dev port test -R scenario_online_well`: fails (no hook).
- [ ] **Step 2: Implement the trace hook and register it.** `hooks.txt`: `ov011 022f7e40 before eos_well_use`; declare
  `extern "C" void eos_well_use(NtrCpu*);` near `cfie_hooks.cpp:1593` and add the table row near `:1738`; add the file to the
  `target_sources` list in `game/CMakeLists.txt:126`. The function reads the level with `ntr_rd16(c, 0x02325ABA)` and prints
  when tracing; it changes nothing.
- [ ] **Step 3: Run it.** Expect the line for the well, and none for the partner talk (`script=1`) or other objects.
- [ ] **Step 4: Answer the skip question for design B (optional experiment, behind `EOS_WELL_SKIP=1`, never default).** Change
  the hook to `instead` and return 1 without queuing; check in a run whether the hero returns to free walking without
  a stuck talk state (`request/5/224` follows, A works again at the NPC). Record the result in `docs/HANDOFF.md`. If it is not
  clean, design A (this plan) stays; no code for B ships.
- [ ] **Step 5: Commit** `online well: trace hook on the request queue (EU 0x022F7E40)`.

### Task 2: The decision logic (pure, unit tested)

**Files:**
- Create: `game/src/well_menu.hpp`, `game/src/well_menu.cpp`, `tests/test_well_menu.cpp`
- Modify: `tests/CMakeLists.txt`, `game/CMakeLists.txt`

**Interfaces:**
- Produces (namespace `well_menu`):
  - `bool is_well(int level, uint32_t r0, uint32_t script_id)`: true for level 224, r0 1, script 42.
  - `struct Context { bool eu; bool free_walking; bool guest; bool hosting_story; bool story_together_running; bool seamless; bool vote_pending; int run_phase; /* 0 none */ bool online_enabled; bool window_open; };`
  - `enum class Verdict { Open, Ignore, Refuse }`; `struct Decision { Verdict verdict; const char* reason; };`
  - `Decision decide(const Context&)`: `Ignore` when the window is already open or not free walking (a scene, a vote
    modal's turn), `Refuse` with a short reason for guest of a room ("You are in someone's game: leave it first"), story
    together running ("A story together is running"), seamless run in progress / arriving / waiting ("A dungeon run is on"),
    otherwise `Open`.
- Consumes: nothing (no game headers; plain data in, plain data out).

- [ ] **Step 1: Write the failing test** `tests/test_well_menu.cpp`: table of contexts and expected verdicts/reasons (every
  field alone; combinations: guest + walking = Refuse; story + vote = Refuse; scene = Ignore; window open = Ignore; plain
  = Open; `is_well` true only for (224,1,42), false for (224,1,1), (225,1,42), (226,1,42), (323,1,42)). Add the target and
  `add_test(NAME well_menu COMMAND test_well_menu)`. Run `./dev port build && ./dev port test -R well_menu`: fails.
- [ ] **Step 2: Implement** `well_menu.cpp`; add it to `game/CMakeLists.txt`.
- [ ] **Step 3: Run the test**: passes.
- [ ] **Step 4: Commit** `online well: decision logic and tests`.

### Task 3: The hook sets a flag

**Files:**
- Modify: `game/src/well_hooks.cpp`, `game/src/cfie_hooks.cpp` (nothing if already declared), `game/src/cfie.hpp` or the header
  where the other `cfie::` atomics are declared (find with `grep -n "test_wonder_mail" game/src`)

**Interfaces:**
- Produces: `std::atomic<bool> cfie::well_used` (set by the hook, cleared by the frame loop with `exchange(false)`).
- Consumes: `well_menu::is_well`.

- [ ] **Step 1: Extend the scenario test** (`online_well.txt`): add `expect ^well: use level=224 r0=1 script=42` stays and a
  second step: after A at the partner (`request/8/1/1`, frame in the same run), `forbid ^well: use .* script=1$`. Run:
  fails only if the hook mis-fires, so first assert the flag is logged: `expect ^well: flag set`.
- [ ] **Step 2: Implement** `eos_well_use`: `if (well_menu::is_well(level, r0, r1)) cfie::well_used.store(true)`, log
  `well: flag set` when tracing. No other effect. Keep it `before` (the vanilla request is queued as always).
- [ ] **Step 3: Build and run** `./dev port build && ./dev port test -R scenario_online_well`: passes.
- [ ] **Step 4: Commit** `online well: the hook flags a use of the well`.

### Task 4: Frame-loop consumer opens the window (or explains)

**Files:**
- Modify: `game/src/main.cpp`, `game/src/ui/online_window.hpp`, `game/src/ui/online_window.cpp`
- Create: `tests/scenarios/online_well_refused.txt`

**Interfaces:**
- Produces: `void well_tick()` (a member of the frame-loop class, called beside `online_play_tick()` at main.cpp:2585/2605/3414
  in the in-game loop only); `ui::make_online_window(OnlineStart start)` with `enum class OnlineStart { Default, Well }`.
- Consumes: `cfie::well_used`, `well_menu::decide`, `play_.guest()`, `net_`, `seamless_`, `online_story_`, `vote_from_`,
  `run_phase_`, `cfie::free_walking`, `settings.online_enabled`, `ui::any_document_visible()`, `ui::push_document`, the
  existing toast helper (find with `grep -n "toast" game/src/main.cpp`).

- [ ] **Step 1: Write the failing scenario** `online_well.txt` additions: `--online-fake`, scripted A at the well, `shot
  <frame> well_menu`, `expect ^well: opened`; `online_well_refused.txt`: the same with `arg --coop-...`/a fake guest state
  (use the existing fake-room test option from `tests/scenarios/online_ui.txt` if present; otherwise assert `forbid
  ^well: opened` and `expect ^well: refused guest` through a unit-level seam: `Context` built from a `--online-fake`
  guest snapshot). Run: fails.
- [ ] **Step 2: Implement `well_tick()`.** `if (!cfie::well_used.exchange(false)) return;` build the `Context` from the
  members above (`free_walking` from `cfie::free_walking`; `eu` from the loaded ROM region), call `decide`. `Open`: log
  `well: opened`, `ui::push_document(ui::make_online_window(OnlineStart::Well))`. `Refuse`: log `well: refused <reason>` and
  show the reason in the existing toast/notification (not a modal; the vanilla prompt stays). `Ignore`: nothing.
  No nested loops; `resumed()` already returns control when the window closes.
- [ ] **Step 3: Run the scenarios**: `./dev port build && ./dev port test -R 'scenario_online_well'`: pass; check the
  picture by hand once (`work/` run, screenshot) that the prompt behind the window is acceptable.
- [ ] **Step 4: Full test run** `./dev port test` for regressions.
- [ ] **Step 5: Commit** `online well: the frame loop opens the Online window at the well`.

### Task 5: The "Well" start page of the Online window

**Files:**
- Modify: `game/src/ui/online_window.cpp` (and the `.rml/.rcss` if the window has them: find with `ls game/src/ui/*.rml game/assets 2>/dev/null`)
- Create: `tests/eos_online_well_ui.txt`; add a `ui` line to `tests/scenarios/online_well.txt`

**Interfaces:**
- Produces: `OnlineWindow::build_well(Rml::Element* content)`: five large buttons with ids `well-open-game` (my game: the
  existing host flow, `Page::Game`), `well-find-game` (`Page::Find`), `well-friends` (`Page::Friends`), `well-settings`
  (`Page::Settings`), `well-close` (closes the window; the vanilla save prompt is then in front again).
  A one-line status above them from the snapshot (offline, online as `Name#1234`, or "Online is off" with a button to the
  account page).
- Consumes: `netapp::snapshot()`, `netapp::post()`, the window's existing page builders and guards (online_window.cpp:541-548,
  609-623, 657-665; do not duplicate them: the well buttons open the existing pages).

- [ ] **Step 1: Write the failing UI script** `tests/eos_online_well_ui.txt` (pattern `tests/eos_online_ui.txt`): with
  `--online-fake`, wait for `[id=well-open-game]`, `shot:well`, click `well-friends`, `until:sel=[id=online-tab-friends]`,
  `shot:friends`, back, click `well-close`, `until:nosel=window`. Any `ui:` warning fails it. Run: fails (no page).
- [ ] **Step 2: Implement `Start::Well`** in `make_online_window` and `build_well`; the window's tab bar remains so the
  player can reach every page from there; Escape/B closes it like every window.
- [ ] **Step 3: Run** `./dev port test -R scenario_online_well`; create references with `--update` once and look at them.
- [ ] **Step 4: Edge states** (each a UI shot with `--online-fake` variants already used in `online_ui_down.txt`,
  `online_ui_address.txt`): server down, online off, no account: the status line and buttons behave as in the Online window.
- [ ] **Step 5: Commit** `online well: the Well page of the Online window`.

### Task 6: End-to-end route, a Crossroads save, docs

**Files:**
- Modify: `tests/scenarios/online_well.txt`, `docs/COOP.md`, `docs/FEATURES.md`, `docs/PLAYING.md`, `docs/USER_CHECKS.md`,
  `docs/HANDOFF.md`, `docs/EOS_STATUS.md`, `docs/TESTING.md`
- Create (local only, git-ignored): `scenarios/eos-crossroads/start/game.sav` (+ `game.wfc` if the other scenarios have one)

**Interfaces:**
- Produces: a scenario that starts at the Crossroads in a few hundred frames; docs.
- Consumes: the run route of the spike (copy of `scenarios/eos-town/start/game.sav`, `--story-point 14`, A every 45 frames
  from 300 to 16400, free walking at about frame 19545), `docs/TESTING.md` rules for new scenarios.

- [ ] **Step 1: Make the save once, locally.** Run the route with `--exit-after-frames 19600` but without `--read-only-save`
  and a save made at the Crossroads (use the well's own "Save and Continue" in the route: A at frame 20920 then A on the first
  entry), copy `game.sav` to `scenarios/eos-crossroads/start/`. Never commit or upload it. Document the recipe in
  `docs/TESTING.md` (steps only).
- [ ] **Step 2: Rewrite the scenario to `save eos-crossroads`** (short route: walk to the well in about 200 frames), keep
  `expect ^well: opened`, `expect request/8/1/42`, `shot well_menu`, `ui eos_online_well_ui.txt`. Run it; `--update` the
  references; review them.
- [ ] **Step 3: Session rules in a test.** One scenario for each refusal you can set up headless (guest via the existing fake
  room option, vote pending via the seamless test harness if available); at least the unit test of Task 2 covers the rest.
  State in the test file which are covered by the unit test only.
- [ ] **Step 4: Docs.** `docs/COOP.md` (well menu rules, which sessions refuse), `docs/FEATURES.md`/`docs/PLAYING.md` (what
  the player sees; saving still works at the well; EU only, other regions use F1 > Online), `docs/USER_CHECKS.md` (the
  by-hand checks: real GPU look, the prompt behind the window, a friend joining from the well, a guest refused),
  `docs/EOS_STATUS.md`, `docs/HANDOFF.md` (hook address, the verdict of the Task 1 skip experiment).
- [ ] **Step 5: Full run** `./dev port build && ./dev port test` green.
- [ ] **Step 6: Commit** `online well: route test and docs`.
