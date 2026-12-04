# Bounty Spike Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Find out, on the running game, how an outlaw job and a challenge letter take another player's team, so that
the two bounty builds can be planned on facts.

**Architecture:** Throwaway switches and hooks on `spike/bounties` write jobs and teams into guest memory and log what
the game does with them. Only the results document is kept.

**Tech Stack:** C++ (port hooks), `tools/scenario_test.py` scenarios, headless runs with screenshots.

**Spec:** `docs/superpowers/specs/2026-12-04-bounties-design.md` ("Build order", item 1). Wanted team (A) and team
challenge (B) each get their own plan after this one.

## Global Constraints

- `spike/bounties` branches from `online` and is never merged. Only the results document is committed to `online`.
- No merge into `main`, no push, no deployment.
- EU ROM only; addresses below are EU. The save format does not change.
- All builds and runs through `./dev` from the workspace root; agent runs use `SDL_AUDIO_DRIVER=dummy`. End on `online`
  with `./dev port build`, so the dev build is not a spike build.
- Targeted tests only. No game data, saves or pictures in git; spike runners and pictures go in `../work/bounty-spike/`.
- Every new hook also needs its name in `cfie_hooks.cpp`'s hook table; one hook per kind per address.
- Owner rules the spike must test against: every member of a team must be defeated (both kinds); a wanted team has one
  attempt, a challenge may be retried; invaders' held items cannot be obtained; no recruiting.

## Review Focus

This plan builds no product code, so there is nothing to pin with tests. Each risk below is a question in Task 1 or 2:
a job the game rejects on load (Q3); the job completing while a follower stands (Q2); a failed job staying listed (Q4);
a boss room with no place for a fourth (Q6); a quicksave resumed on either floor (Q5, Q8).

## Facts to start from

- Job lists, from the pointer at `0x020B13BC`: `+0x000` Job Bulletin Board (8), `+0x100` Job List (8), `+0x200` Outlaw
  Notice Board (8), `+0x300` cafe (1), `+0x320` further single slots. 32 bytes per job.
- `struct mission`: status u8 @0 (5 accepted), type u8 @1 (10 arrest, 11 challenge), subtype @2, dungeon @4, floor @5,
  description number s32 @8, map u8 @0xC, client s16 @0xE (challenge: leader), target s16 @0x10 (challenge: second),
  backup s16 @0x12 (challenge: third), reward type u8 @0x16, reward item @0x18 (`../pmd-sky/include/mission.h`).
- Functions: `GenerateDailyMissions` 0x0205E94C, `IsMissionValid` 0x0205CDBC, `CheckMonsterForMissionType` 0x0205D384,
  `GetBaseForm` 0x020543A0, `AddMissionToJobList` 0x0205F434, `WasMissionCompletedToday` 0x0205F494,
  `IsOutlawOrChallengeRequestFloor` 0x02349DC4, `LoadMissionMonsterSprites` 0x02349FF8,
  `MissionTargetEnemyIsDefeated` 0x0234A070, `SetTargetMonsterNotFoundFlag` 0x0234A2C4, `GetMissionTargetEnemy`
  0x0234A220, `GetMissionEnemyMinionGroup` 0x0234A238, `GetOutlawSpawnData` 0x022FEE1C.
- Placing a team: `game/src/invasion_hooks.cpp` (merged work on `online`).
- Saves: `scenarios/eos-board` (boards reachable; route in `tests/scenarios/job_board_list.txt`),
  `scenarios/eos-drenched-bluff` (in a dungeon).

---

### Task 1: Outlaw jobs (wanted team)

**Files:**
- Branch: `spike/bounties` from `online`
- Modify (spike only): `game/config/eosEU/hooks.txt`, `game/src/cfie_hooks.cpp`, `game/src/invasion_hooks.cpp`
- Create (kept, on `online` in Task 3): `docs/superpowers/specs/2026-12-04-bounty-spike-results.md`

**Interfaces:**
- Produces: answers Q1-Q5, each with the command or picture that shows it, and the hook address and registers for every
  behaviour a build must change.

- [ ] **Step 1:** Add `EOS_SPIKE_BOUNTY="arrest:<dungeon>:<floor>:<leader species>"`: writes an accepted arrest job
  (status 5, type 10, subtype 0, client 81) into Job List slot 0 before the floor is made, by copying a game-generated
  outlaw job from `+0x200` where one exists. Log the 32 bytes.
- [ ] **Step 2 (Q1, names):** Write a leader species into a job on the Outlaw Notice Board from `eos-board`. Screenshot
  poster, details, job list, dungeon X-menu tracker, the floor's messages and the reward dialogue; list every place
  that shows the species, and any that still shows something else.
- [ ] **Step 3 (Q2, whole team):** On the target floor add 3 followers with the invasion placement. Defeat the leader
  first, then the followers; then in another run followers first. Record what ends the floor or marks the job done, and
  find the hook that holds completion back until all four are down. A prototype of that hook must show both orders.
- [ ] **Step 4 (Q3, species):** Call `CheckMonsterForMissionType` (type 10, target) for every id 1-1154 from a spike
  hook and log the refused ones; for each refused Pokemon give the stand-in that passes (`GetBaseForm`, 279 -> 278,
  Primal Dialga -> Dialga, female ids). Save a job with a female and a stand-in species, reload, and show it survives
  `IsMissionValid`.
- [ ] **Step 5 (Q4, one attempt):** Fail the accepted job three ways: defeat on the target floor, escape orb there,
  defeat before reaching it. Record the job's status after each (this also checks the claim, unverified so far, that
  vanilla keeps a failed job), and show a way to remove it from the Job List that survives a save and reload.
- [ ] **Step 6 (Q5, quicksave):** Quicksave on the target floor with the leader down and followers up, resume, finish.
- [ ] **Step 7:** Write Q1-Q5 into the results document.

### Task 2: Challenge letters (team challenge)

**Files:** as Task 1.

**Interfaces:**
- Consumes: Task 1's job writer and whole-team hook.
- Produces: answers Q6-Q8 in the same form.

- [ ] **Step 1 (Q6, boss room):** Extend the switch with `challenge:<dungeon>:<leader>:<second>:<third>` (type 11,
  subtype 0). Reach the boss room, swap in a snapshot's moves, stats and items for all three, then add a fourth.
  Screenshot the room with four; record what counts as winning there and whether it already requires everyone.
- [ ] **Step 2 (Q7, cafe):** Find which step creates a normal challenge letter, in which slot, and when the cafe offers
  it (hook `GenerateMission` results of type 11 over repeated days). Show the cafe dialogue naming a swapped leader.
- [ ] **Step 3 (Q8, retry and quicksave):** Lose the challenge and show the job still listed and replayable; quicksave
  in the boss room with four, resume, finish.
- [ ] **Step 4:** Write Q6-Q8 into the results document. If the cafe or boss room cannot be reached from any save in
  `scenarios/`, say so with what was tried, and what save is needed; do not claim an answer.

### Task 3: Verdict and clean up

**Files:**
- Create on `online`: `docs/superpowers/specs/2026-12-04-bounty-spike-results.md`
- Modify: `docs/EOS_STATUS.md`

- [ ] **Step 1:** State a verdict per kind: buildable as designed, or what in the design has to change. **Stop and ask
  the owner** if the boss room cannot take a fourth, if completion cannot be held back for followers, or if a failed
  job cannot be removed cleanly.
- [ ] **Step 2:** Check out `online`, add the results document and an EOS_STATUS entry, run `./dev port build`
  (Expected: build succeeds) and `python3 tools/check_no_game_data.py` (Expected: clean).
- [ ] **Step 3:** Commit.

```bash
git add docs/superpowers/specs/2026-12-04-bounty-spike-results.md docs/EOS_STATUS.md
git commit -m "docs: bounty spike results"
```
