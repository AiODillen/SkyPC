# Bounty spike: results (2026-12-04)

Throwaway code: branch `spike/bounties` (never merged). Switches `EOS_SPIKE_BOUNTY=arrest:<dungeon>:<floor>:<species>`,
`EOS_SPIKE_FOLLOWERS`, `EOS_SPIKE_HOLD`, `EOS_SPIKE_KILL`, `EOS_SPIKE_REMOVE`, `EOS_SPIKE_RESTORE`, `EOS_SPIKE_SPECIES`,
`EOS_SPIKE_DUMP`; runner `work/bounty-spike/run.sh NAME` at the workspace root (local only). All runs headless. Dungeon
runs start from `eos-drenched-bluff`, a story visit: the spike wrote the job and set the visit to ordinary
(`dungeon+0x798` = 1; jobs only count then).

## Outlaw jobs (wanted team)

**Q1, names.** Writing the species into a job changes: the board's Job Summary "Objective: Arrest <species>", the X-menu
tracker, the floor's "Knocked out outlaw <species>!". The one real arrest job compared had flavour text that names nobody and stays right
(`flav_orig` / `flav_swap`). The Wonder Mail S code in the summary changes with it. Female ids show the plain name.
Not verified: the reward dialogue in town (no run reached it: the dungeon save is a story visit).
**Found:** in the default single-screen layout the Job Summary (on the DS bottom screen) is not shown on the bulletin
board; `--layout side` and `stacked` show it. The board menu's "Job List" does work once a job is accepted (an earlier
reading that it showed nothing was a mis-driven test).

**Q2, whole team.** Works. An `instead` hook on `MissionTargetEnemyIsDefeated` (0x0234A070) returning 0 while a follower
stands holds the job back; with followers spawned by the invasion placement. Leader first: no prompt until the followers
fall. Followers first: prompt when the leader falls. Never killing them: no prompt. Without the hook the prompt comes at
the leader's defeat with followers standing (`nohold`). Defeats were forced with `HandleFaint` (0x022F8938).
The pending completion is `dungeon+1`; the leader's defeat is in the mission destination (`dungeon+0x760..`).

**Q3, species.** `CheckMonsterForMissionType` (types 10 and 11, same list) refuses: Unown forms 202-228 (stand-in 201),
Castform 380-382 (379), Deoxys 419-421 (418), Cherrim 461 (460), 535 (534), 536 (529): `GetBaseForm` gives all these.
It also refuses 279 (use 278) and 384 (use 383), which `GetBaseForm` does not map; 537-600, which are no player
Pokemon; and female ids (600+) of species that have no female form. Female ids of the forms above map to 201/379/418
or their female base (979 for 980-982). An existing female id passes: a female Gengar (694) job spawned, was
quicksaved and loaded again unchanged.

**Q4, failed attempts.** Vanilla keeps the job: status stays 5 after a defeat on the target floor, a defeat before it,
and an Escape Orb on it. (A completed job went to status 7.) Removal: `ClearMissionData` (0x0205FD34) on the slot, then
the job array compaction `sub_0205E48C(8, list)` (0x0205E808). The empty slot survived a quicksave and reload and the
tracker showed no job. The build needs a guest-side point after the run ends (town) to call it.

**Q5, quicksave.** The job and the leader-defeated flag survive; the follower stays on the floor. **The pending
completion (`dungeon+1`) is not saved:** after a resume the job never completes by itself. Writing it back after the
resume completed it (`restore`). The build keeps it, and the followers' ids, beside the save.

## Challenge letters (team challenge)

The job was written as type 11, subtype 0, with `unique_map_id` 0x96 (one of `CHALLENGE_NORMAL_FIXED_ROOM_IDS`,
0x96-0x9A), from the same story-visit save; the floor became the boss room (fixed room 150).

**Q6, boss room.** The three native members appear; their level, HP and moves can be overwritten (stats and items by the
same writes were not repeated here). A fourth, added with the invasion placement, appears and fights. **Vanilla wins by
the leader alone:** the job completes with the other two standing. The two others alone complete nothing. The Q2 hold
works here too: with all three down and the fourth up there is no prompt; it comes when the fourth falls. The messages
and tracker name the written leader ("Challenge from Charizard", "Knocked out challenger Charizard!").
From the job check's code, not run: all three species fields must name a valid Pokemon, so **a team of one or two cannot
be written into a challenge letter as it is**.

**Q7, cafe.** `GenerateDailyMissions` (0x0205E94C) creates normal letters in the cafe slot (`+0x300`), from mission
category 27 (cafe weight 10, 28 templates, no rank or progress requirement of its own). The letter's leader must be a
species the player has fought: none in 300 generated days in `eos-board` as it is; with
`HasMonsterBeenAttackedInDungeons` (0x0204D540) forced true, 17 of 300 days (7 of 300 with all progress flags set).
**Not answered:** the cafe offering and its dialogue. No save in `scenarios/` has Spinda's Cafe open (a story walk was
not attempted); needed: a save in town with the cafe open, best with a challenge letter on offer.

**Q8, retry and quicksave.** After a defeat in the boss room the job stays accepted (status 5); walking in a second time
from town was not run. A quicksave in the boss room with the leader down resumed with the other three there; with the
pending completion (`dungeon+1`, not saved, as in Q5) written back, defeating them finished the job.

## Verdict

- **Wanted team: buildable as designed.** Needed: the completion hold, the pending completion and member ids beside the
  save, a town-side call that removes the job after a failed attempt, the stand-in species list.
- **Team challenge: buildable, fourth member included.** The same hold is needed because vanilla wins by the leader.
  **Owner's call:** teams of one or two (skip them for challenges, or fill the places and remove the extras on the floor).
- **Owner's call:** the board's Job Summary, the only place a wanted job names its villain before accepting, is not
  shown in the default single-screen layout.

## Not tried

A job accepted from a real board and played from town; the reward and cafe dialogue; walking to the Outlaw Notice Board;
the no-recruit and held-item rules on the game's own outlaw and challenge monsters (the build must mark them like
invaders); an Escape Orb or a removal in the boss room; melonDS or hardware.

## Corrections (found while building, 2026-12-04)

- Spinda's Juice Bar and the Outlaw Notice Board **are** reachable headless: `tests/scenarios/native_menus_town_spinda.txt`
  (`acting enter/P01P04A` from `eos-board`) and `native_menus_board_outlaw.txt`. The cafe's challenge **offer** is still
  not seen.
- The outlaw's species in the dungeon's mission destination is at `dungeon+0x76E`.
- Job summaries beside the lists are shown in single-screen play since `fix/job-summary` (merged into `online`).
