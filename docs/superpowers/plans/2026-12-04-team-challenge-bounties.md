# Team Challenge Bounties Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** When the game offers a normal challenge letter, another player's team of three or four takes its places: it is
named in the letter, fought in the challenge boss room, is final after a defeat (owner, 2026-12-09: the dungeon is random each time, a loss is a loss), and is beaten only when
every member is down.

**Architecture:** Extends the wanted-team code (`bounty_*`): the same state, sidecar, `bounty` timeline command, server
call and completion hold. New are the cafe job slot, a template-lookup hook that keeps the letter's own wording, and the
boss room, where three of the members are the game's own monsters and a fourth is added.

**Tech Stack:** C++20 port hooks, `tools/scenario_test.py` scenarios, Python 3 server (stdlib).

**Spec:** `docs/superpowers/specs/2026-12-04-bounties-design.md`; facts in
`docs/superpowers/specs/2026-12-04-bounty-spike-results.md` (Q3, Q6-Q8, Corrections). Part A's code and rulings are the
baseline: `docs/superpowers/plans/2026-12-04-wanted-team-bounties.md`.

## Global Constraints

- EU ROM only; addresses are EU. The save format does not change; a save stays working in the original game.
- Only normal challenge letters (type 11, subtype 0). Only teams of **three or four**; smaller teams are only wanted teams.
- The port does not make the cafe offer letters more often. A job already accepted is never changed.
- Winning: every member defeated. Losing is the game's normal defeat; a lost challenge is **final** (owner, 2026-12-09, replaces
  "can be tried again"): the job and bounty are removed as for a wanted team. The result is reported once: the first win or defeat.
- Dungeon, floor, rank and reward stay the game's; the bonus item as for wanted teams. A challenge does not mark any of
  the game's challenge letters as cleared differently from vanilla.
- Invaders' rules hold for all members: no recruiting, no evolving, held items cannot be obtained by any means.
- Online off, unreachable or without a matching team changes nothing on the boards or in the cafe. No bounties in co-op.
- Network never blocks the game thread; what changes the game is on the input timeline; every received field is
  range-checked.
- Branch `online`; no merge into `main`, push or deployment. Every `port/` change is built (`./dev port build` from the
  workspace root) before reporting. Targeted tests only. No game data, saves or pictures in git. Agent runs use
  `SDL_AUDIO_DRIVER=dummy`; never start the binary without a ROM argument.
- Each new hook needs its line in `game/config/eosEU/hooks.txt` and its name in `game/src/cfie_hooks.cpp`'s table.

## Facts measured for this plan (2026-12-04)

- Job lists from the pointer at `0x020B13BC`: `+0x100` Job List, `+0x200` Outlaw Board, `+0x300` cafe slot (32 bytes a
  job). In `eos-board` scenarios the cafe slot is `0x022b7b50`, the board's first slot `0x022b7a50`.
- A letter the game generated (spike Q7, status 4 = offered):
  `040b0000010300000b338d0097003a0039005300460001004900000000000000`
  (dungeon 1 floor 3, description 0x008d330b, map 0x97, species 58, 57, 83).
- **The game picks a letter's title and text by its three species** (`ValidateNormalChallengeMission` 0x02060B80, r0
  template, r1 mission, called through a table by `MatchMissionTemplateToMission`). With other species no template
  matches and the screens show an unrelated one ("Save my child!"); Challenger, Objective and place stay right
  (`work/bounty-spike/ch_real.txt`, `ch_swap.txt`).
- The cafe's offer is a "random NPC job" (`InitRandomNpcJobs` 0x022E8A64, type 0 = the cafe slot;
  `AcceptRandomNpcJob` 0x022E8B98 calls `AddMissionToJobList` 0x0205F434 and clears the slot). **Not reached on any
  save:** a letter poked into the slot at story point 14 brought nobody into the cafe.
- In the boss room (map 0x96-0x9A, spike `ch_room.txt`) the three written species appear; level, HP and moves can be
  overwritten; vanilla completes when the leader alone falls; the wanted-team hold works there.

## Review Focus

- A team of four whose forms the job check refuses (Deoxys, Kecleon, shiny Celebi), or two members of one species: each
  native monster takes exactly one member, nobody twice, nobody missing.
- A letter already carrying a team, offered over several days or after a reload: never given a second team.
- A challenge lost: the owner hears the defeat once; there is no retry (owner, 2026-12-09).
- A wanted team and a challenge both on the job list for the same dungeon and floor: each floor takes only its own team.
- The cafe letter declined or replaced by the next day: its bounty is forgotten and the team is not shown anywhere.

---

### Task 1: Model: a letter can carry a team

**Files:**
- Modify: `game/src/bounty_model.hpp`, `game/src/bounty_model.cpp`
- Test: `tests/test_bounty_model.cpp`

**Interfaces (produces):**
- `Job` gains `uint16_t backup = 0;` after `target`; `Job::same` compares it.
- `constexpr uint8_t kTypeChallenge = 11, kNormalChallenge = 0;`
- `Bounty` gains `std::array<uint16_t, 3> original{};` (a letter's own client, target, backup) after `team`.
- `bool open_letter(const Job& cafe);` status 4, type 11, subtype 0, dungeon, floor and all three species non-zero.
- `failed()` returns arrest bounties only.
- Encoding: an arrest entry stays its 10 fields; a challenge entry (type 11) has 14: the 10, then
  `backup,original0,original1,original2`.

- [ ] **Step 1: Failing tests** in `tests/test_bounty_model.cpp`:
  - `challenge_round_trip`: a state with one arrest and one challenge bounty (team `kThree`, backup 83, original
    {58,57,83}) encodes and parses back equal; the arrest entry still has 10 fields.
  - `state_rejects` additions: a challenge entry with 13 or 15 fields; species 0 or 1155 in backup or any original; a
    challenge entry whose team has one member; type 12.
  - `letters`: `open_letter` true for {status 4, type 11, subtype 0}; false for status 5, subtype 1, type 10, backup 0.
  - `challenges_are_not_failed`: an attempted challenge on the accepted list with status 5 is not in `failed()`.
  - `same_looks_at_backup`: two jobs differing only in backup are not `same`.
- [ ] **Step 2:** `./dev port build` then `./dev port test -R '^bounty_model$'`. Expected: build error (no `backup`).
- [ ] **Step 3:** Implement. `parse_run`'s limits stay (4 up, 3 waiting).
- [ ] **Step 4:** Same commands. Expected: PASS.
- [ ] **Step 5:** Commit `bounties: model for challenge letters`.

### Task 2: Putting a team on the cafe's letter

**Files:**
- Modify: `game/src/bounty_hooks.cpp`, `game/src/bounty_director.{hpp,cpp}`, `game/src/main.cpp` (`wanted_online`),
  `game/config/eosEU/hooks.txt`, `game/src/cfie_hooks.cpp`
- Test: `tests/test_bounty_director.cpp`; create `tests/scenarios/challenge_letter.txt`, `challenge_small.txt`

**Interfaces:**
- Consumes: Task 1.
- Produces: `Director::next(bool town, const std::function<bool(const std::string& team)>& takes)` replaces
  `next(town, eligible, made_today)`: the first ready line whose team field `takes` accepts; the pause is unchanged.
  `bounty` state read from guest memory includes `backup` (`+0x12`). Log lines
  `bounty: letter (dungeon D floor F, challengers A B C) is team T`.

**Behaviour:**
- A requested team goes to the cafe slot if `open_letter`, no stored bounty is `same` as it, and the team has 3 or 4
  members; each of the first three members gets `job_species` with type 11, so that the three written ids are the
  members'; if any is 0, the letter is left alone. Otherwise the outlaw-board path as today (its own once-a-day rule;
  a letter neither needs nor sets `made_today`).
- Host eligibility: `takes(team)` = (open letter without a team and 3+ members) or (a board job can take it and none
  made today).
- Pruning and "forgot" look at board, cafe slot and accepted list.
- **Letter wording:** hooks `main 02060b80 before eos_bounty_letter_before` and `after eos_bounty_letter_after`: if the
  mission at r1 is `same` as a stored challenge bounty, its three species are the originals for the duration of the
  call, and the written ones again after it.
- Testing: env `EOS_TEST_BOUNTY_TAKE=1`: right after a team takes the letter, `AddMissionToJobList(cafe slot)` and
  `ClearMissionData(cafe slot)` (what accepting in the cafe does).

- [ ] **Step 1: Failing director test** `takes_the_first_team_that_fits`: ready teams [one member, three members];
  `takes` accepting 3+ returns the second and leaves the first; `takes` accepting nothing returns nothing and keeps both.
  Update the existing director tests to the new signature.
- [ ] **Step 2: Failing scenario** `challenge_letter.txt`: the route of `bounty_real.txt` from `eos-board`, but poke the
  genuine letter into the cafe slot at frame 16990, `bounty` at 17000 with a three-member team (leader 6, then 94,
  130), `env EOS_TEST_BOUNTY_TAKE=1`, then X > Job List. Shots `job_list`, `active`.
  `expect ^bounty: letter \(dungeon 1 floor 3, challengers 6 94 130\) is team a{32}$`.
  `challenge_small.txt`: same with a one-member team; `forbid ^bounty: letter`.
- [ ] **Step 3:** Run both. Expected: director test fails to compile; scenario lacks the log line.
- [ ] **Step 4:** Implement.
- [ ] **Step 5:** `./dev port build`; `./dev port test -R 'bounty'`. Write the new pictures with the `--update` command
  in `docs/HANDOFF.md` and **look at them**: the title is the letter's own kind ("A challenge from Charizard!"), the
  text is the challenge's, Challenger Charizard. If the title or text still names the old species or an unrelated
  request, find what else keys on the species before going on.
- [ ] **Step 6:** Commit `bounties: a team takes the cafe's challenge letter`.

### Task 3: The boss room

**Files:**
- Modify: `game/src/bounty_hooks.cpp`, `game/src/bounty_model.{hpp,cpp}` if a field is needed
- Create: `tests/scenarios/challenge_win.txt`, `challenge_retry.txt`, `challenge_forms.txt`

**Interfaces:**
- Consumes: Tasks 1-2; `invasion::dress/place/also_guard/load_sprites`, `place_waiting`.
- Produces: `EOS_TEST_BOUNTY_JOB=dungeon:floor` writes, for a team of 3+ and a third field `:challenge`, an accepted
  challenge job (type 11, subtype 0, map 0x96, client/target/backup from members 0-2, originals {58,57,83}).

**Behaviour:**
- The floor's bounty for a challenge: accepted job for this dungeon and floor on an ordinary visit whose written
  species are the destination's (step 1 measures which field).
- Arrival: all three native monsters are found first (each written id matched to one enemy, none twice); each is dressed
  as its member; members beyond three wait for `place_waiting`. Message `Team <name> challenges you!`, toast the same
  with "Beat every member to finish the challenge."
- A member whose real form differs from the written id spawns as the real form (step 1 finds the spawn call;
  `eos_bounty_outlaw` is the pattern).
- Won, hold, pay, quicksave: as wanted teams. Lost: the run ends, the job and bounty stay; the next visit arrives
  again. The `Lost` event is raised on each defeat; the server keeps the first result.

- [ ] **Step 1: Measure.** With the testing job and `EOS_BOUNTY_TRACE=1` on a route like `work/bounty-spike/ch_room.txt`,
  extend the existing enemy trace to print species, behaviour and the destination words `dungeon+0x760..0x77F`; log
  whether `GetOutlawSpawnData` runs for the room and with what, and which call spawns the other two challengers. Record
  the answers under "Corrections" in the spike results. If no hook can make a challenger spawn as another species,
  rule: it appears as the written form, and say so in the final report.
- [ ] **Step 2: Failing scenarios.** `challenge_win.txt` (team of four, `kFour` species 6 94 130 149, members poked to low HP and
  attacked as `bounty_win.txt` does, leader first): expects `^bounty: challengers dressed \(6 94 130\)$`,
  `^bounty: team a{32} arrived \(4\)$`, `^bounty: beaten \(1 left\)$`, `^bounty: won$`; `forbid ^bounty: lost`; shots of
  the room with all four and of the completion prompt; replay as `bounty_win.txt`.
  `challenge_retry.txt`: defeat in the room, back to town, walk in again (warp), win: expects `lost`, a second
  `arrived`, then `won`; `forbid ^bounty: job removed`.
  `challenge_forms.txt`: team 421 (Deoxys speed), 421, 384: expects dressed with the written ids 418 418 383, three
  distinct monsters, and shots.
- [ ] **Step 3:** Run them. Expected: FAIL, no `dressed` line.
- [ ] **Step 4:** Implement.
- [ ] **Step 5:** `./dev port build`; `./dev port test -R 'bounty|challenge|invasion'`. Expected: PASS after pictures are
  written and looked at.
- [ ] **Step 6:** Commit `bounties: the challenge boss room`.

### Task 4: Online, settings, quicksave and docs

**Files:**
- Modify: `game/src/settings*` (the "Bounties" help text), `game/src/online_sync.*` only if step 1 fails,
  `server/README.md`, `docs/EOS_STATUS.md`, `docs/HANDOFF.md`, `docs/USER_CHECKS.md`
- Test: `tests/test_online_sync.cpp` or `tests/test_online.cpp` (whichever covers result retries),
  `server/test_server.py`; create `tests/scenarios/challenge_quicksave.txt`

- [ ] **Step 1: Failing or pinning tests:** `a_second_result_is_refused_and_not_repeated`: server: `won` after `lost` for
  one token answers 400 `changed` and the news holds one `lost` line; client: a result answered 400 leaves the task
  queue. If both already pass, note it in the ledger and keep them.
- [ ] **Step 2: Failing scenario** `challenge_quicksave.txt`: quicksave in the room with the leader down, resume, defeat
  the rest: expects `^bounty: resumed \(3\)$` then `^bounty: won$`.
- [ ] **Step 3:** Implement what fails. Bounties help text:
  `Another player's team may become an outlaw job, or take the places in a challenge letter.` (keep any sentence the
  current text has about sharing); update the settings pictures and look at them.
- [ ] **Step 4:** Docs. `USER_CHECKS.md` Verify: on a save with Spinda's Cafe open and a deployed server, receive a
  challenge letter in the cafe: the offer names the other leader and reads like a challenge; play it; lose once and try
  again; a save before that check would also let it be tested headless. HANDOFF roadmap and an EOS_STATUS dated section.
  State there that in the original game such a letter shows an unrelated title and text.
- [ ] **Step 5:** `./dev port build`; `./dev port test -R 'bounty|challenge|invasion|online|ledger|job'`. Expected: all
  PASS. `python3 tools/check_no_game_data.py`. Expected: clean.
- [ ] **Step 6:** Commit `bounties: team challenges online, quicksave, docs`.
