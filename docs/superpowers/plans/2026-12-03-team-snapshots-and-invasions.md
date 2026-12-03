# Team snapshots and invasions Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** With online on, a player can share their dungeon team, and another player's team can appear on an ordinary
random floor as enemies; beating all of them pays a reward and the owner of the team is told.

**Architecture:** A team is one compact text string, used unchanged by the server, the client, the input timeline and
the replays. The client's host side fetches candidates and decides when to ask for an invasion; that request is recorded
as an input-script command and carried out by guest code from the leader's input loop, so replays need no server. A
sidecar beside the save, snapshotted per written save like the ledger, remembers which monsters are invaders.

**Tech Stack:** C++20 (port, recompiler hooks), Python 3.12 standard library (server), SQLite, CMake/ctest,
`tools/scenario_test.py`.

**Spec:** `docs/superpowers/specs/2026-12-02-soft-online-design.md`, section 1d; spike facts:
`docs/superpowers/specs/2026-12-02-invader-spike-results.md`. Spike code to read (never merge): `git diff
$(git merge-base spike/invaders online) spike/invaders -- game`.

## Global Constraints

- Branch `online` only. No merge, no push, no deployment without the owner.
- EU ROM only. Addresses below are EU.
- The original save format does not change; a save with invaders in it must still load.
- Online off, unreachable or broken: ordinary play unchanged. Network work never blocks the game thread.
- Sharing your team and being invaded are two separate settings, both **off by default**, both under `online.enabled`.
- Everything that changes the game is on the input timeline; recordings and bug dumps replay without a server.
- Ordinary random floors only: never story, boss, fixed or special floors, floors with a mission target, teams with a
  guest or escort client, or co-op.
- No invasion in a dungeon the save has not cleared yet, retries of a first clear included (owner, 2026-12-03). Each
  dungeon id counts for itself.
- At most one invasion per dungeon run. The chance per floor comes from the server; the player picks rare/normal/often.
- Invaders: normal enemy AI, cannot be recruited, do not evolve, normal experience. Their held item cannot be obtained
  by any means: the reward is the prize (owner, 2026-12-03, after trying it the other way).
- Losing costs nothing beyond the normal defeat. Beating the whole team pays an item from the server's table, recorded
  in the ledger as `invader_reward`. Leaving the floor with invaders alive is no result.
- Every field of a received team is range-checked before it reaches guest memory. A team that fails is dropped whole.
- Achievements stay on: `invade` and `reward` in live play must not call `achievements_casual`.
- No new dependency. No game code or data in the server, the repository or a release.
- Tests: targeted (`./dev port test -R <regex>`), not the full suite. Every new reference picture is looked at.

## Calls made in this plan (owner: change any of these before execution)

1. Invaders only carry items of category 4 (equipment: scarves, bands, specs). Berries, seeds, orbs and thrown items
   are left off.
2. Item-taking moves treat an invader as if it had Sticky Hold (owner confirmed 2026-12-03).
3. (Replaced by the owner, 2026-12-03: "reward, but no waiting".) The reward goes into the bag, or drops at the leader's
   feet when the bag is full, at the moment of winning. No storage, nothing owed. So the server sends the reward item
   with the candidate and the `invade` step carries it; the result is still reported.
4. Every Pokémon a team can hold is shared and accepted, forms included (Castform, Cherrim, Deoxys, Shaymin, Kecleon).
   Only entries that are not Pokémon (the decoy, statues) are refused.
5. Hidden Land to Temporal Pinnacle (`dungeon+0x75E`) count as story floors.
6. Score: per member `level*10 + hp + atk + spa + def + spd + iq/20 + (sum over moves of power*min(accuracy,100)/100 +
   boost)/4`; the team's score is the sum, integer division throughout.
7. Reward table (item id, weight): Reviver Seed 73 (30), Max Elixir 99 (30), Ginseng 88 (15), Life Seed 77 (15),
   Joy Seed 89 (10).

## Interfaces fixed here

**Team string** (the only form a team ever travels in; characters `[0-9a-f./_-]`, at most 2048):

    team    = "1" "/" teamname "/" member { "/" member }          ; 1 to 4 members
    member  = species "." level "." hp "." atk "." spa "." def "." spd "." iq "." skills "." item "." nick "." moves
    moves   = move { "_" move }                                    ; 1 to 4
    move    = id "-" boost "-" power "-" accuracy
    teamname, nick = hex of 1-10 game bytes ("" allowed for nick) ; skills = 18 hex (IQ skill bits) ; item = 0: none

Numbers are decimal. Ranges: species 1-1154 with `species % 600` in 1-554 and a Pokémon (call 4); level 1-100;
hp 1-999; atk, spa, def, spd 0-255; iq 1-999; item 0 or 1-1399; move id 1-558, no id twice; boost 0-99;
power 0-999; accuracy 0-125. Name bytes: 0x20-0x7E or 0xA1-0xFF, never `[` or `]` (text tags).

**Server API** (added to v1; same errors; all with `Authorization: Bearer`):

| Request | Body | Answer |
|---|---|---|
| `PUT /v1/team` | `{"team": str}` | `{"score": n}` |
| `DELETE /v1/team` | | `{"deleted": true}` |
| `POST /v1/candidates` | `{"team": str}` (the asker's own, for the score) | `{"chance": 0-100, "candidates": "<token> <team>\n..."}` |
| `POST /v1/results` | `{"token": 32 hex, "result": "won"\|"lost"}` | `{"reward": item id or 0}` |
| `POST /v1/news` | `{}` | `{"news": "<won\|lost> <teamname hex>\n..."}` |

Candidates: other accounts that share a team, score within 0.8-1.2 of the asker's, at random, at most 3. `chance` is
`--invasion-chance` (default 15). A token belongs to the asker; at most 20 open per account (oldest dropped), 7 days.
Repeating a result gives the same answer; a different result for a used token is 400 `changed`. `result` is the
asker's: `won` means the invaders were all beaten. News tells the team's owner and is returned once.

**Input-script commands** (also what the recorder writes): `invade TOKEN TEAM` and `reward TOKEN ITEM`.

**Guest facts** (EU; from the spike and the decomp):
dungeon pointer `0x02354138`, leader pointer `0x0235415C`; dungeon +0x748 id, +0x749 floor, +0x75E hidden land,
+0x760 mission floor flag (bool), cleared dungeons: bit `id % 8` of byte
`0x022AB9EC + 0x1F7 + id / 8` (the game's DUNGEON_CONQUEST_LIST, as the achievements read it), +0x40DA fixed room id (0: random), +0x12B28 four team entities, +0x12B38 sixteen
enemy entities. Entity +0 type (1 monster), +4/+6 tile x/y, +0xB4 monster. Monster +0x2 species, +0x6 not on the team,
+0xA level, +0xE iq, +0x10 hp, +0x12 max hp, +0x16 max hp boost, +0x1A atk, spa, def, spd, +0x62 held item (6 bytes:
flags, held by, u16 quantity, s16 id), +0x9C IQ skills (9 bytes), +0xB0 unique id, +0x124 four moves of 8 bytes
(+0 flags 0x05 = exists and AI may use it, +4 id, +6 pp, +7 boost), +0x153 should evolve, +0x161 cannot be given items
(guests). `LoadMonsterSprite` 0x022F800C (species, 1); `SpawnMonster` 0x022FDA80 (data, 1) with 16 bytes of data:
s16 species @0, s16 level @8, s16 x @0xA, s16 y @0xC, u8 1 @0xE; `GetTile` 0x02336CCC (x, y): u16 @0 & 3 == 1 normal
floor, u32 @0xC monster. `RecruitCheck` 0x0230E644. `ApplyDamage` drop block: from 0x0230B058 (r7 = the fallen
monster) to 0x0230B108. Move data `[0x020AFFB0]`, 26 bytes each: u16 power @0, u8 pp @8, u8 accuracy @0xA. Item data
`[0x020AFF78]`, 16 bytes each: u8 category @4. Team name `0x022AC258`, 10 bytes.

## Review Focus

- Quicksave, quit and resume in the middle of an invasion: still invaders, still counted, no second invasion in the
  run; reloading never pays a reward twice into one save. (Tasks 5, 6)
- No room: fewer free enemy slots or tiles than the team has members: nobody spawns and the run's invasion is not used
  up. (Task 3)
- A hostile or damaged team (species 0 or 9999, `[` in a name, 100 KB, five members): dropped, play unchanged. (Tasks 1, 3)
- Answers that arrive late (candidates for a dungeon already left, a reward after quitting): discarded or asked again,
  never applied to the wrong run. (Tasks 6, 7)

---

### Task 1: The team string and its checks

**Files:** Create `game/src/invasion_model.{hpp,cpp}` (pure: no guest memory, files or network),
`tests/test_invasion_model.cpp`; modify `tests/CMakeLists.txt`, `game/CMakeLists.txt`.

**Interfaces:** Produces, in `namespace invasion`:
`struct Move { uint16_t id; uint8_t boost; uint16_t power; uint8_t accuracy; };`
`struct Member { uint16_t species; uint8_t level; uint16_t hp; uint8_t atk, spa, def, spd; uint16_t iq;
std::array<uint8_t, 9> skills; uint16_t item; std::string nick; std::vector<Move> moves; };`
`struct Team { std::string name; std::vector<Member> members; };`
`std::string encode(const Team&); std::optional<Team> parse(std::string_view);` (parse enforces every range above)
`bool excluded_species(uint16_t species); bool name_ok(std::string_view bytes);`

- [ ] **Step 1: Failing tests:** `round_trip_four_members`; `one_member_one_move`; `rejects_out_of_range` (table: each
  field one below and one above its range); `rejects_five_members_and_none`; `rejects_five_moves_and_repeated_move`;
  `rejects_text_tags_and_control_bytes`; `rejects_over_2048`; `rejects_trailing_rubbish_and_empty`;
  `rejects_non_pokemon_both_genders`; `accepts_forms` (Castform, Cherrim, Deoxys, Shaymin, Kecleon).
- [ ] **Step 2:** `./dev port test -R invasion_model` fails to compile.
- [ ] **Step 3:** Implement. Take the ids of the entries that are not Pokémon from the EU monster names in the ROM data,
  not from memory, and name each in a comment.
- [ ] **Step 4:** Passes. - [ ] **Step 5:** Commit `invasions: team string`.

### Task 2: Server

**Files:** Modify `server/skypc_online.py`, `server/test_server.py`, `server/README.md`.

**Interfaces:** Produces the API above; `serve` gains `--invasion-chance`. New tables `teams(account PK, team, score)`,
`encounters(token PK, asker, owner, result, reward, created)`; news is encounters with a result not yet told.

- [ ] **Step 1: Failing tests:** `test_team_stored_with_score` (a fixed team and its score by call 6);
  `test_team_checked` (every rejection of Task 1's tables: 400); `test_candidates_by_score` (0.8 and 1.2 in, outside
  out, never oneself, at most 3); `test_no_candidates` (empty string); `test_result_pays_once_and_repeats`;
  `test_result_needs_own_token` (another account: 400); `test_changed_result_refused`; `test_lost_pays_nothing`;
  `test_news_once_to_owner`; `test_unshare_and_delete_account_remove_everything`; `test_open_tokens_bounded`;
  `test_daily_and_size_limits_apply_to_new_routes`.
- [ ] **Step 2:** `./dev port test -R online_server` fails.
- [ ] **Step 3:** Implement the checks again in Python (the server trusts nothing); reward drawn with `secrets`.
- [ ] **Step 4:** Passes. - [ ] **Step 5:** Commit `invasions: server`.

### Task 3: Placing a team on the floor

**Files:** Create `game/src/invasion_hooks.cpp`, `game/src/invasion.hpp`; modify `game/src/speed_hooks.cpp`
(`eos_move_combo` calls `invasion::leader_frame`), `game/src/input_script.{hpp,cpp}` (`invade`), `game/src/main.cpp`,
`tests/test_input_script.cpp`, `game/CMakeLists.txt`; create `tests/scenarios/invasion_spawn.txt`,
`invasion_hostile.txt`, `invasion_no_room.txt`, `invasion_replay.txt`, `invasion_first_clear.txt`,
`invasion_forms.txt`.

**Interfaces:** Consumes Task 1. Produces: `void invasion::request(const std::string& token, const std::string& team)`
(game thread, queued); `void invasion::leader_frame(NtrCpu*)`; `std::vector<invasion::Event> invasion::take_events()`
with `struct Event { enum Type { Spawned, Won, Lost, RewardGiven } type; std::string token; uint16_t item = 0; };`
Log lines: `invasion: team <token> arrived (<n>)`, `invasion: refused (bad team|floor|first clear|no room|used)`.

- [ ] **Step 1: Failing scenarios** from `eos-drenched-bluff` with `step 1300 invade <32 hex> <team of 4>`; every one
  except `invasion_first_clear` first sets the dungeon's cleared bit by `--poke-at-frame` (same for later tasks).
  `invasion_first_clear` leaves it unset: `refused \(first clear\)`. `invasion_forms` sends Castform, Cherrim, Deoxys
  and Shaymin Sky, then in a second step set Kecleon: each arrives as the form sent (picture).
  `invasion_spawn` expects `arrived (4)`, a picture after the announcement; `invasion_hostile` sends species 9999:
  `refused \(bad team\)`, picture identical to the same run without the command; `invasion_no_room` (all sixteen slots
  filled by `--poke-at-frame`, or by invading on a floor poked as fixed room): `refused`, and a later valid `invade`
  still arrives; `invasion_replay`: `again` run with the recorded input gives the same `arrived` line and picture.
- [ ] **Step 2:** they fail.
- [ ] **Step 3:** Implement from the spike. A request is dropped when the floor changes. Refuse unless: dungeon mode, not
  co-op, the dungeon cleared before, floor eligible (Global Constraints and call 5; guest team member = team entity with
  +0x161 set), run's
  invasion unused, and enough free slots **and** tiles for all members (count first, spawn second). Tiles: normal floor,
  empty, 3-6 from the leader, else 2. Write level, hp, max hp (boost 0), stats, iq, skills, moves (pp from move data),
  held item only if its category is 4. Forms: call
  `LoadMonsterSprite` with 1 as second argument (the exact id, not the floor's Deoxys); it loads every Castform and
  Cherrim form itself; for Shaymin load both 534 and 535 (it can revert in a fight; verify the ids). Check that
  `SpawnMonster` keeps the id asked for and that a Kecleon invader is no shopkeeper (+0x9 is 0). A species or move without data in the
  player's ROM (a move with 0 pp) refuses the whole team. Announce with the dungeon log (`kLogMessageWithPopup`, 0x0234C0BC) and a toast:
  "Team <name> has appeared!". Names go through `name_ok` again before use. `recorder.command` and the checkpoint
  recorder get the line; live play is not marked casual.
- [ ] **Step 4:** `./dev port build && ./dev port test -R "invasion|input_script"` passes; look at the pictures: four
  invaders, drawn, no ally ring.
- [ ] **Step 5:** Commit `invasions: place a team`.

### Task 4: What invaders may not do

**Files:** Modify `game/config/eosEU/hooks.txt`, `game/src/cfie_hooks.cpp` (hook table),
`game/src/invasion_hooks.cpp`, `game/src/ledger_hooks.cpp` (the HandleFaint hook also tells invasions); create
`tests/scenarios/invasion_beaten.txt`, `invasion_recruit.txt`, `invasion_thief.txt`.

**Interfaces:** Consumes Task 3. Produces `bool invasion::is_invader(NtrCpu*, uint32_t monster)`; events `Won` (every
invader of the floor fainted) and `Lost` (the leader defeated, not revived, while one is alive).

- [ ] **Step 1: List the ways out for a held item.** In `pmd-sky/src` and `asm` for overlays 29 and 31, find every write
  of another monster's `held_item` (+0x62): Takeaway (0x0232CD80, Thief and Covet), Knock Off (0x0232B158),
  Trick/Switcheroo, and any other. Record the list with addresses in a comment above the hooks.
- [ ] **Step 2: Failing scenarios** with hp-1 invaders holding a category-4 item: `invasion_beaten` (kill all four:
  `invasion: won`, the ledger trace shows no `new` item of their kind, no item drawn on the floor);
  `invasion_recruit` (a save poked so a recruit would be offered: no recruit prompt; if no way to force the chance is
  found, a unit test of the hook's decision and a note in USER_CHECKS); `invasion_thief` (leader's moves poked to
  Thief, Knock Off, Trick, each used on an invader with hp 999: bag and floor gain nothing).
- [ ] **Step 3:** they fail (the held item drops).
- [ ] **Step 4:** Implement: `instead` on `RecruitCheck` returning 0 for an invader target; `jump` hook
  `ov029 0230b058 jump 0230b108` when r7 is an invader (covers `TrySpawnEnemyItemDrop` too); for each item-taking path
  a jump into that function's own Sticky Hold (or failure) branch; invaders' `should evolve` stays 0.
- [ ] **Step 5:** `./dev port test -R "invasion|ledger"` passes. - [ ] **Step 6:** Commit `invasions: protections`.

> **Owner changes after Task 4 (2026-12-03), override Tasks 4-8 where they differ:** the reward is given on the spot (bag,
> else at the leader's feet); invaders' held items stay unobtainable (Task 4 as written; the item each came with is kept
> across a quicksave). Task 5: no `Claim` list, only the run (with its reward item) and marks. Task 6: `invade TOKEN REWARD TEAM`,
> `/v1/candidates` returns the reward, `/v1/results` only records; no `reward` step, no storage, no `invasion_reward_full`
> waiting (it checks the item at the leader's feet instead). Task 7: no `take_rewards`, no re-reporting after a load.

### Task 5: Invaders survive a quicksave

**Files:** Create `game/src/invasion_store.{hpp,cpp}`, `tests/test_invasion_store.cpp`,
`tests/scenarios/invasion_quicksave.txt`; modify `game/src/invasion_hooks.cpp`, `game/src/main.cpp` (beside
`ledger::attach` / `on_save` / `flushed`; `checkpoint_files` adds `initial.invasion`; dump loading restores it).

**Interfaces:** Produces `struct Mark { uint32_t unique_id; uint16_t species; uint8_t level; uint16_t max_hp; bool alive; };`
`struct RunState { std::string run, token, team; uint16_t floor_key = 0; std::vector<Mark> marks;
};`
`struct Claim { std::string token; bool won = false, answered = false, given = false; uint16_t item = 0; };` one per
finished invasion, kept apart from the run so a later run never overwrites an owed reward (the last 32; unanswered
and owed ones are dropped last);
a store of `{RunState, std::vector<Claim>}` keyed by `ledger::save_hash`, last 16, in `<save>.invasion`, written like the ledger (temporary file, rename;
damaged file kept as `.invasion.bad`); `void invasion::attach(path, save, read_only)`, `on_save()`, `flushed(save)`.

- [ ] **Step 1: Measure.** With a scratch trace, quicksave with invaders and resume: do monsters keep +0xB0? Record the
  answer in the spike results file. Kept: match on unique id and species. Not kept: match on species, level, max hp.
  Also note whether the resumed invaders show the "is watching carefully!" marker with their normal AI moves; if they
  do, compare a quicksave with ordinary enemies before treating it as ours.
- [ ] **Step 2: Failing tests:** unit: round trip, 16 snapshots, damaged file, an owed claim survives 40 later ones; `invasion_quicksave` (steps of
  `ledger_quicksave` after `invade`): second run expects `invasion: resumed (4)`, then a second `invade` is
  `refused \(used\)`, and beating them still gives `won`.
- [ ] **Step 3:** fail. - [ ] **Step 4:** Implement. - [ ] **Step 5:** `./dev port test -R "invasion|ledger|bug_report"` passes.
- [ ] **Step 6:** Commit `invasions: quicksave`.

### Task 6: The reward

**Files:** Modify `game/src/invasion_hooks.cpp`, `game/src/input_script.{hpp,cpp}` (`reward`), `game/src/ledger.hpp`,
`game/src/ledger_hooks.cpp`, `game/src/main.cpp`; create `tests/scenarios/invasion_reward.txt`,
`invasion_reward_full.txt`.

**Interfaces:** Produces `void invasion::reward(const std::string& token, uint16_t item)`;
`void ledger::next_items_from(NtrCpu*, Origin)` (the origin for the add that follows).

- [ ] **Step 1: Failing scenarios:** `invasion_reward` (win, then `reward <token> 73`): ledger trace
  `new .* kind 73 origin invader_reward`; a second `reward` for the same token adds nothing; item 6000, money, or a
  token that did not win adds nothing. `invasion_reward_full` (bag and storage poked full): message, `reward_given`
  false; a later invasion keeps it owed; after one slot is freed it is given at the next floor.
- [ ] **Step 2:** fail.
- [ ] **Step 3:** Implement: check the id against item data; `AddItemToBagNoHeld`, else `AddItemToStorage`, from the
  leader's frame or the ground loop; toast "Reward: <item name>", or "Reward waiting: your bag and storage are full". `Claim::given` is the record; the
  host asks again for owed claims at each new floor and each return to town (a recorded `reward`).
- [ ] **Step 4:** `./dev port test -R "invasion|ledger"` passes. - [ ] **Step 5:** Commit `invasions: reward`.

### Task 7: Client: share, fetch, report

**Files:** Modify `game/src/online.{hpp,cpp}`, `game/src/settings.{hpp,cpp}`, `game/src/main.cpp`,
`tests/test_settings.cpp`, `tools/scenario_test.py` (fake server answers the new routes: `server invader` serves one
fixed team with chance 100 and reward 73); create `game/src/invasion_snapshot.{hpp,cpp}` (reads the running team through
`ntr::Runtime` peeks), `tests/scenarios/invasion_online.txt`, `invasion_online_off.txt`, `invasion_online_late.txt`.

**Interfaces:** Consumes Tasks 1-6. Produces: `std::optional<invasion::Team> invasion::read_own_team(ntr::Runtime&)`
(excluded species and non-category-4 items left out; no members left: none);
`void online::entered_dungeon(std::string run, std::string team)`, `std::optional<online::Candidate>
online::take_candidate(const std::string& run)` (`struct Candidate { std::string token, team; int chance; };`),
`void online::result(const std::string& token, bool won)`, `std::vector<std::pair<std::string, uint16_t>>
online::take_rewards()`, `std::vector<std::string> online::take_news()`.
Settings `online.share_team` (false), `online.invasions` (false), `online.invasion_rate` (0 rare, 1 normal, 2 often:
the server's chance halved, as is, doubled, at most 100).

- [ ] **Step 1: Failing scenarios** (`EOS_ONLINE_LIVE=1`): `invasion_online`: `PUT /v1/team`, `POST /v1/candidates`,
  `invasion: team .* arrived`, kill them, `POST /v1/results`, ledger `invader_reward`. `invasion_online_off` (online on,
  both new settings off): no request to `/v1/team` or `/v1/candidates`, no invasion. `invasion_online_late`
  (`server slow` for candidates, the dungeon left first): nothing arrives. Settings test for the three keys.
- [ ] **Step 2:** fail.
- [ ] **Step 3:** Implement: team read and sent at the run's first floor. The host rolls once per floor change with its
  own random numbers (no candidates are fetched and nothing rolled in a dungeon not yet cleared) and, on success, calls `invasion::request` and records it; replays roll nothing. Rewards become
  `invasion::reward` (recorded). A claim not yet answered is reported again after a load.
  News at each dungeon entry, one toast per line: "Your team beat an explorer!" / "Your team was beaten." (`lost` /
  `won`). Switching `share_team` off sends `DELETE /v1/team`. Candidates are tagged with the run they were asked for.
- [ ] **Step 4:** `./dev port test -R "invasion|online|settings"` passes. - [ ] **Step 5:** Commit `invasions: client`.

### Task 8: Settings window and documents

**Files:** Modify `game/src/ui/` (the Online tab), `tests/eos_online_ui.txt`, `tests/scenarios/online_ui.txt`,
`docs/FEATURES.md`, `docs/HANDOFF.md`, `docs/EOS_STATUS.md`, `docs/USER_CHECKS.md`, `docs/LEGAL.md`, `server/README.md`,
the spec's status line.

- [ ] **Step 1: Failing UI scenario:** three rows under Online: "Share my team", "Let other teams invade",
  "Invasions: Rare / Normal / Often"; the upload notice names the team snapshot and Pokémon names.
- [ ] **Step 2:** fails. - [ ] **Step 3:** Implement; rows disabled while Online is off.
- [ ] **Step 4:** `./dev port test -R "online|invasion|ledger|settings|input_script|bug_report|ui_smoke"` passes; the
  Windows cross build of HANDOFF.md compiles.
- [ ] **Step 5:** USER_CHECKS: a real session with a deployed server; a save with invaders opened in melonDS or on
  hardware; an invasion in a Monster House, on a dark floor and beside a full team of four (not tried in the spike). Commit `invasions: settings and docs`.
