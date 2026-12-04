# Wanted-Team Bounties Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** With "Bounties" on, one outlaw job a day on the Outlaw Notice Board has another player's team as its villains;
beating all of them completes the job, and the player gets one attempt.

**Architecture:** The team's leader is written into a game-made arrest job; the whole bounty state travels as one string
and everything that changes the game comes from two input-script commands. On the target floor the game's own outlaw is
overwritten with the snapshot's leader and the other members are placed with the invasion code. A sidecar beside the
save, snapshotted per written save, remembers the bounties.

**Tech Stack:** C++20 (port, recompiler hooks), Python 3.12 standard library (server), SQLite, CMake/ctest,
`tools/scenario_test.py`.

**Spec:** `docs/superpowers/specs/2026-12-04-bounties-design.md` (part A, "Wanted team"). Facts:
`docs/superpowers/specs/2026-12-04-bounty-spike-results.md`; spike code to read, never merge:
`git diff online...spike/bounties -- game`. Team challenges (part B) get their own plan.

## Global Constraints

- Branch `online` only. No merge into `main`, no push, no deployment without the owner.
- EU ROM only; addresses are EU. The original save format does not change; a save with a bounty job loads in the
  original game as an ordinary job.
- Online off, unreachable, "Bounties" off or no matching team: boards and floors unchanged. Network never blocks the
  game thread.
- "Bounties" is off by default, under `online.enabled`. Teams offered are those with "Share my team" on.
- Everything that changes the game is on the input timeline; recordings and bug dumps replay without a server or sidecar.
- A plain arrest job (type 10, subtype 0) on the Outlaw Notice Board, in a dungeon the save has cleared; at most one new
  bounty per game day. An accepted job is never changed.
- Every member must be defeated. One attempt: once the team has appeared, leaving the dungeon without beating them
  removes the job; a run ending before that floor keeps it; a quicksave and resume is the same attempt.
- No recruiting, no evolving, held items cannot be obtained by any means. No bounties in co-op. Achievements stay on.
- Reward: the game's own, plus one invader-table item (ledger `invader_reward`) if the team scores above the player's.
- Matching: score 0.8 to 1.2 of the asker's. Every received field range-checked; a failing team is dropped whole.
- No new dependency; no game data in git. Targeted tests (`./dev port test -R <regex>`); look at every new picture;
  `./dev port build` before reporting; `SDL_AUDIO_DRIVER=dummy`.

## Calls made in this plan (owner: change any before execution)

1. The client asks the server at a dungeon's first floor (where it already reads your team), not in town, and keeps up
   to 3 teams in the sidecar for later days.
2. The server sends the bonus item with the team (0: the team does not score above yours) instead of the score.
3. Escaping or giving up after the team appeared removes the job and reports nothing to the team's owner; a defeat
   reports "lost".
4. A team whose leader has no species the job check accepts is skipped.
5. At most 8 bounties are remembered (the job list holds 8).
6. If the floor has no room for every follower at once, the rest appear on later turns; the job waits for them.

## Interfaces fixed here

**Input-script commands** (live play writes them, the recorder records them):

- `bounty TOKEN ITEM TEAM`: put this team on the first eligible board job; ignored if there is none or the day has one.
- `bounties STATE`: the loaded save's bounty state. Live play issues it after attaching a save whose sidecar has one;
  during a replay it replaces the sidecar.

**State string** (no spaces; team strings are `invasion_model.hpp`'s):

    state  = "1" ";" made-today(0|1) ";" [ bounty { "+" bounty } ] ";" [ run ]
    bounty = type "," dungeon "," floor "," client "," target "," description "," token "," item "," attempted(0|1) "," team
    run    = floorkey "," pending(0|1) "," token "," [ id ":" item { "*" id ":" item } ] "," waiting

`floorkey` = dungeon << 8 | floor; `run.id` are the followers and the leader still up; `waiting` = followers not yet
placed (0-3). At most 8 bounties, 20000 characters.

**Server:** `POST /v1/bounties` (Bearer) `{"team": asker's}` -> `{"bounties": "<token> <item> <team>\n..."}`, at most 3.
Results through `/v1/results`; news lines for bounties are `<won|lost> <name hex> bounty`.

**Guest facts:** job pointer `[0x020B13BC]`: `+0x100` job list (8), `+0x200` outlaw board (8), 32 bytes each: u8 status
@0 (5 accepted, 7 completed), u8 type @1, u8 subtype @2, u8 dungeon @4, u8 floor @5, s32 description @8, s16 client
@0xE, s16 target @0x10. `GenerateDailyMissions` 0x0205E94C; `CheckMonsterForMissionType` 0x0205D384 (type, subtype
pointer, id, 0; see the spike code); `ClearMissionData` 0x0205FD34 (slot); close up an array `0x0205E808(8, list)`;
`MissionTargetEnemyIsDefeated` 0x0234A070; `dungeon+1` the completion waiting to be announced (not saved by a
quicksave); `dungeon+0x760` mission destination (byte 0: this is the target floor; u16 at +0xC: the outlaw's species);
`dungeon+0x798` = 1 on an ordinary visit; monster +0xBC behaviour. Cleared dungeons and the rest: the invasion plan.

## Review Focus

- Quicksave after the outlaw has fallen, quit, resume: the job is still listed, nobody is placed twice, and beating the
  rest still completes it. (Task 5)
- Booting or resuming passes through ground mode: no job is removed there by mistake. (Task 5)
- An older save is loaded again: its own bounties, no reward paid twice into one save. (Tasks 3, 5)
- A team that arrives late, or damaged (species 0, `[` in a name, 100 KB): nothing changes. (Tasks 1, 6)
- A floor species equal to the outlaw's wanders the target floor: only the real outlaw is overwritten. (Task 4)

---

### Task 1: The bounty model

**Files:** Create `game/src/bounty_model.{hpp,cpp}`, `game/src/bounty_store.{hpp,cpp}`, `tests/test_bounty_model.cpp`;
modify `tests/CMakeLists.txt`, `game/CMakeLists.txt`.

**Interfaces:** Produces, in `namespace bounty` (pure: no guest memory or network):
`struct Job { uint8_t status, type, subtype, dungeon, floor; int32_t description; uint16_t client, target;
bool same(const Job&) const; };` (`same`: all but status and subtype)
`struct Bounty { Job job; std::string token; uint16_t item; bool attempted; std::string team; };`
`struct Run { uint16_t floor_key; bool pending; std::string token; std::vector<invasion::Invader> up; uint8_t waiting; };`
`struct State { bool made_today; std::vector<Bounty> list; std::optional<Run> run; };`
`std::string encode(const State&); std::optional<State> parse(std::string_view);`
`std::vector<uint16_t> species_candidates(uint16_t species);` (ids to try with the job check, best first)
`std::optional<size_t> choose(std::span<const Job> board, const std::function<bool(uint8_t)>& cleared);`
`void prune(State&, std::span<const Job> board, std::span<const Job> accepted);` (forgets bounties whose job is gone)
`std::vector<size_t> failed(const State&, std::span<const Job> accepted);` (job list slots to remove, highest first)
`class Store` as `invasion::Store`, but `commit(const std::string& hash, const std::string& state,
const std::vector<std::string>& ready)`; `ready` = unused `"<token> <item> <team>"` lines, at most 3, shared by all
snapshots.

- [ ] **Step 1: Failing tests:** `state_round_trip`; `state_rejects` (table: each field out of range, 9 bounties, a bad
  team, spaces, over 20000); `candidates` (`25 -> {25}`; `205 -> {205,201}`; `381 -> {381,379}`; `420 -> {420,418}`;
  `461 -> {461,460}`; `535 -> {535,534}`; `536 -> {536,529}`; `279 -> {279,278}`; `384 -> {384,383}`;
  `694 -> {694,94}`; `805 -> {805,801,201}`); `choose_first_plain_arrest_in_cleared_dungeon`; `choose_none` (types 11,
  subtype 1, uncleared, empty); `prune_keeps_job_on_either_list`; `failed_only_attempted_and_not_completed` (status 7
  stays); `store_round_trip_and_bad_file`.
- [ ] **Step 2:** `./dev port test -R bounty_model` fails to compile.
- [ ] **Step 3:** Implement. `species_candidates`: the id, then for female ids the female id of the ordinary form, then
  the ordinary form (`species % 600` with the spike's Q3 form table), no repeats.
- [ ] **Step 4:** Passes. - [ ] **Step 5:** Commit `bounties: model`.

### Task 2: Server

**Files:** Modify `server/skypc_online.py`, `server/test_server.py`, `server/README.md`.

**Interfaces:** Produces the API above. `encounters` gains `kind TEXT NOT NULL DEFAULT 'invasion'` (the server was never
deployed: no migration). Bounty tokens: 30 days, at most 10 open per account, counted apart from invasions.

- [ ] **Step 1: Failing tests** (class `BountyTest`): `test_bounties_by_score` (0.8 and 1.2 in, outside out, never
  oneself, at most 3); `test_item_only_for_stronger_team` (equal score: 0; higher: an id of `REWARDS`);
  `test_result_pays_once`; `test_bounty_token_lasts_30_days` (age 8 and 29 accepted, 31 refused);
  `test_open_bounties_bounded_apart_from_invasions`; `test_news_says_bounty`; `test_limits_apply`.
- [ ] **Step 2:** `./dev port test -R online_server` fails. - [ ] **Step 3:** Implement. - [ ] **Step 4:** Passes.
- [ ] **Step 5:** Commit `bounties: server`.

### Task 3: A team on a board job

**Files:** Create `game/src/bounty.hpp`, `game/src/bounty_hooks.cpp`, `tests/scenarios/bounty_board.txt`,
`bounty_second.txt`, `bounty_reload.txt`; modify `game/src/input_script.{hpp,cpp}`, `main.cpp`, `speed_hooks.cpp`
(ground frame), `cfie_hooks.cpp`, `game/config/eosEU/hooks.txt`.

**Interfaces:** Consumes Task 1. Produces, in `namespace bounty`:
`void request(const std::string& token, uint16_t item, const std::string& team);` `void restore(const std::string& state);`
`void attach(const std::filesystem::path& save, std::span<const uint8_t>, bool read_only); void on_save();
void flushed(std::span<const uint8_t>);` `void ground_frame(NtrCpu*);` `State state();`
`std::optional<std::string> loaded_state();` (what `attach` found, once: main issues `bounties` with it)
Hook `main 0205e94c before eos_bounty_new_day` clears `made_today`.

- [ ] **Step 1: Failing scenarios** (save `eos-board`, route of `job_board_list.txt`, `--layout side`): `bounty_board`:
  `bounty` with a Gengar-led team once in town; the Outlaw Notice Board's list (shown through the walk the spike used,
  or by walking there if reachable) names Gengar; log line `bounty: job N is team <token>`. `bounty_second`: a second
  `bounty` the same day logs `bounty: ignored (today)`. `bounty_reload`: save, reboot (`again`), the state is restored
  and the job still names Gengar.
- [ ] **Step 2:** They fail (unknown command).
- [ ] **Step 3:** Implement. `ground_frame`, on the game thread: prune, then apply a pending request to `choose`'s slot,
  writing the first candidate species that passes `CheckMonsterForMissionType` into `target`; none: refuse. Sidecar
  flow as `invasion::attach/on_save/flushed`; a read-only or replay run writes nothing.
- [ ] **Step 4:** Passes; pictures looked at. - [ ] **Step 5:** Commit `bounties: a team on a board job`.

### Task 4: The team on the floor

**Files:** Modify `game/src/invasion.hpp`, `invasion_hooks.cpp`, `bounty_hooks.cpp`, `speed_hooks.cpp`, `hooks.txt`,
`cfie_hooks.cpp`; create `tests/scenarios/bounty_floor.txt`, `bounty_form.txt`, `bounty_rules.txt`.

**Interfaces:** `invasion.hpp` gains: `std::optional<Invader> place(NtrCpu*, const Member&, int x, int y);`
`Invader dress(NtrCpu*, uint32_t monster, const Member&);` (the writes `place` makes after spawning)
`std::vector<std::pair<int, int>> free_tiles(NtrCpu*, uint32_t leader, size_t n);`
`void also_guard(std::vector<Invader>);` (these obey every invader rule; replaces the previous list)
Produces `void bounty::leader_frame(NtrCpu*);` and hook `ov029 0234a070 instead eos_bounty_defeated`.
Testing switch `EOS_TEST_BOUNTY_JOB=dungeon:floor`: accepts the first bounty's job into job list slot 0 and sets the
visit ordinary (the dungeon save is a story visit).

- [ ] **Step 1: Failing scenarios** (save `eos-drenched-bluff`): `bounty_floor`: on the target floor the outlaw has the
  leader's moves, level and item, three followers appear, log `bounty: team <name> arrived (4)`, a toast and message.
  `bounty_form`: a leader of species 420 (Deoxys form): board name is 418, the monster on the floor is 420.
  `bounty_rules`: a Thief on the outlaw and on a follower logs `held on`; a recruit attempt is refused.
- [ ] **Step 2:** They fail.
- [ ] **Step 3:** Implement. The outlaw is the enemy of the destination's species with the outlaw behaviour (log
  `monster+0xBC` and take the value seen; it must differ from a wandering one). For a stand-in species, change the
  species in the outlaw's spawn data (`GetOutlawSpawnData` 0x022FEE1C) so the real form is spawned; if completion or the
  names break, spawn the stand-in, and record a ruling. The hold returns 0 while a follower is up or waiting.
- [ ] **Step 4:** Passes; pictures looked at; `./dev port test -R "scenario_invasion"` still passes.
- [ ] **Step 5:** Commit `bounties: the team on the floor`.

### Task 5: Winning, losing and quicksaving

**Files:** Modify `bounty_hooks.cpp`, `ledger_hooks.cpp` (the `HandleFaint` calls), `invasion.hpp/_hooks.cpp`;
create `tests/scenarios/bounty_win.txt`, `bounty_lose.txt`, `bounty_before.txt`, `bounty_quicksave.txt`,
`bounty_replay.txt`.

**Interfaces:** `invasion.hpp` gains `Event pay(NtrCpu*, uint32_t leader, uint16_t item, const std::string& detail);`
(the present `give_reward`). Produces `void bounty::fainting(NtrCpu*, uint32_t entity); void
bounty::fainted(NtrCpu*, uint32_t entity); std::vector<invasion::Event> bounty::take_events();`

- [ ] **Step 1: Failing scenarios:** `bounty_win` (outlaw first, then followers: the leave prompt only after the last;
  the item in the bag, ledger origin `invader_reward`; event `won`); `bounty_lose` (own leader defeated: back in town
  the job list no longer has the job, also after saving and rebooting; event `lost`); `bounty_before` (defeat on floor 1:
  job kept); `bounty_quicksave` (quicksave with the outlaw down, reboot: the job is still listed, the same two followers,
  no new arrivals, the prompt after they fall); `bounty_replay` (the quicksave run's recording replayed without the
  sidecar gives the same frame hashes, `--frame-hash`).
- [ ] **Step 2:** They fail.
- [ ] **Step 3:** Implement. `attempted` is set when the team first appears; `Run` is updated each leader turn
  (`pending` = `dungeon+1` set) and its `pending` written back once after a resume. In `ground_frame`, once the town is
  playing, remove `failed`'s slots with `ClearMissionData` and the close-up call. Remove only when no quicksave is
  waiting to be resumed.
- [ ] **Step 4:** Passes; pictures looked at. - [ ] **Step 5:** Commit `bounties: win, loss, quicksave`.

### Task 6: Client and settings

**Files:** Create `game/src/bounty_director.{hpp,cpp}`, `tests/test_bounty_director.cpp`,
`tests/scenarios/bounty_online.txt`, `bounty_online_off.txt`; modify `online.{hpp,cpp}`, `online_sync.{hpp,cpp}`,
`tests/test_online_sync.cpp`, `settings.{hpp,cpp}`, `ui/settings_window.cpp`, `main.cpp`, `tools/scenario_test.py`
(mock server mode `bounty`), `tests/CMakeLists.txt`.

**Interfaces:** `online::Config` gains `bool bounties`; `entered_dungeon` gains `bool ask_bounties`;
`std::vector<online::Candidate> online::take_bounties();` `std::vector<Candidate> parse_bounties(const std::string&);`
(`chance` unused). `class bounty::Director { void offer(std::vector<std::string> ready);
std::optional<std::string> next(bool town, bool eligible, bool made_today); const std::vector<std::string>& ready() const; };`
`next` gives `"TOKEN ITEM TEAM"` and drops it from `ready`. Setting `online.bounties`, default false.

- [ ] **Step 1: Failing tests:** `test_bounty_director`: `nothing_outside_town`, `nothing_without_eligible_job`,
  `one_a_day`, `keeps_at_most_three`, `each_team_once`; `test_online_sync`: `parses_bounties_and_drops_bad_lines`,
  `bounty_news_wording` ("Your wanted team got away with it!" / "Your wanted team was caught."). Scenarios:
  `bounty_online` (with the mock server: asked at the dungeon, attached in town, result sent after the win);
  `bounty_online_off` (setting off: no request, board bytes equal to a run without a server).
- [ ] **Step 2:** `./dev port test -R "bounty_director|online_sync|bounty_online"` fails.
- [ ] **Step 3:** Implement. Settings row "Bounties" under Online ("Other players' teams can turn up as wanted
  outlaws."); "Share my team" help adds bounties; a team is shared and asked for when any of the three settings needs it.
  Toasts as for invasions. Only live play asks or issues commands.
- [ ] **Step 4:** Passes; settings picture looked at. - [ ] **Step 5:** Commit `bounties: client and settings`.

### Task 7: From a real board, and the documents

**Files:** Create `tests/scenarios/bounty_real.txt`; modify `docs/EOS_STATUS.md`, `docs/HANDOFF.md`,
`docs/USER_CHECKS.md`.

- [ ] **Step 1:** From `eos-board` without testing switches: accept the bounty on the Outlaw Notice Board, walk to its
  dungeon, fight, return, take the reward. Look at the pictures: board, details, tracker, floor, reward dialogue. If the
  route cannot be driven, write down how far it got and add the rest to `USER_CHECKS.md` Verify.
- [ ] **Step 2:** `./dev port test -R "bounty|invasion|online|ledger|job_board"`; all pass.
- [ ] **Step 3:** Documents; `python3 tools/check_no_game_data.py` clean; `./dev port build`.
- [ ] **Step 4:** Commit `docs: wanted-team bounties`.
