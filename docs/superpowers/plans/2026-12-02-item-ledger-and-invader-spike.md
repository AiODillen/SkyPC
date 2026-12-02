# Invader Spike and Item Ledger Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Answer whether another player's team can be placed on a dungeon floor, and give every item the player owns an ID and a history in a file beside the save.

**Architecture:** The ledger is a pure C++ class that is fed snapshots of the game's item places once per guest frame; hooks on the game's item movers add hints that say which of several identical items moved, and call sites say where new items came from. It only reads guest memory. The spike is throwaway code on its own branch.

**Tech Stack:** C++ (port's existing CMake/ctest), `hooks.txt` hooks, `tools/scenario_test.py` scenarios.

**Spec:** `docs/superpowers/specs/2026-12-02-soft-online-design.md` (sections 1a and 1b). Server (1c) and invasions (1d) get their own plans after Task 1's results.

## Global Constraints

- The save format is not changed and the ledger never writes guest memory; recordings and bug dumps replay as before.
- EU ROM only. All addresses below are EU.
- Ledger recording is local and always on. Nothing is sent anywhere in this plan.
- Item and event IDs: random 128-bit, 32 lowercase hex characters, made on the host.
- Money (item category 6) is not tracked. Stacks are categories 0 and 1 (one ID per unit of `quantity`); every other item has one ID (for boxes and TMs `quantity` is not a count).
- A ledger problem never blocks, delays or alters a save or play.
- All builds and tests through `./dev` from the workspace root; run `./dev port build` after every change in `port/`. Agent-started game runs use `SDL_AUDIO_DRIVER=dummy`.
- No game data, saves or pictures in git (`python3 tools/check_no_game_data.py` stays clean).
- Every new hook also needs its name in `cfie_hooks.cpp`'s hook table; one hook per kind per address.
- Commits in `port/` as `dillen@aio.rest`, on branch `online` (from `coop`).

## Review Focus

- The save was played in the original game or replaced by another save: the ledger reconciles to unknown/lost-track items, with no crash and no duplicate ID (Task 3).
- The ledger file is truncated, garbage or from a newer version: it is kept as `<name>.ledger.bad`, a fresh one starts, the save is untouched (Task 3).
- An older save or quicksave is loaded again: that save's ledger snapshot is restored, so no ID is both held and used (Task 3).
- Several identical items, one removed from the middle: exactly that ID ends (Task 2).
- An add fails (bag or storage full): no phantom item, and the waiting origin does not stick to a later unrelated item (Task 2).

## File Structure

| File | Responsibility |
|---|---|
| `game/src/item_ledger.hpp/.cpp` | Pure ledger: places, observe, hints, origins, ends, settle |
| `game/src/item_ledger_store.hpp/.cpp` | Pure file format and per-save snapshots |
| `game/src/ledger_hooks.cpp`, `ledger.hpp` | Reads guest memory, guest hooks, trace, host entry points |
| `game/src/ledger_origins.txt` | Call-site table: return address to origin (compiled in like `achievements.txt`) |
| `tests/test_item_ledger.cpp` | ctest `item_ledger` |
| `tests/scenarios/ledger_*.txt` | Scenarios |

---

### Task 1: Invader placement spike (throwaway)

**Files:**
- Branch: `spike/invaders` from `coop`; its code is never merged.
- Create (on `online`): `docs/superpowers/specs/2026-12-02-invader-spike-results.md`

**Interfaces:**
- Produces: the results document, which the server and invasion plans depend on.

- [ ] **Step 1:** On `spike/invaders`, add an env switch `EOS_SPIKE_INVADERS="species:level,..."` (up to 4) that, once per floor from a guest hook in dungeon mode, spawns those monsters near the leader with `SpawnMonster` (0x022FDA80; r0 = `struct spawned_monster_data`, 16 bytes, see `ref/pmdsky-debug/headers/types/dungeon_mode/dungeon_mode.h`; r1 = 1), loading sprites first (`LoadMonsterSprite` 0x022F800C; see how `LoadMissionMonsterSprites` 0x02349FF8 does it). Then overwrite level, stats, moves, IQ and held item in the monster struct.
- [ ] **Step 2:** From save `eos-drenched-bluff`, run headless with 1, 2, 3 and 4 species that do not appear on that floor. Take screenshots and look at them.
- [ ] **Step 3:** Answer each in the results document, with the command or screenshot as evidence: (1) do 4 distinct unloaded species render and animate; (2) sprite memory used and free, with two different floors; (3) how many of the 16 enemy slots stay free and what happens on a full floor; (4) do invaders use the given moves under the enemy AI; (5) can recruiting and held-item drop be suppressed, and where; (6) quicksave with invaders present, resumed in the port; (7) the same save opened without the spike code (stands in for the original game: say that melonDS or hardware was not tried unless it was).
- [ ] **Step 4:** State a verdict: placement (i) works for N members, or fall back to (ii). **If N < 4, stop and ask the owner before any invasion plan.**
- [ ] **Step 5:** Commit the results document on `online`.

### Task 2: Ledger core

**Files:**
- Create: `game/src/item_ledger.hpp`, `game/src/item_ledger.cpp`, `tests/test_item_ledger.cpp`
- Modify: `tests/CMakeLists.txt` (target `test_item_ledger`, ctest `item_ledger`, as `test_menu_layout`)

**Interfaces:**
- Produces (namespace `ledger`):

```cpp
enum class Box : uint8_t { Bag, BagEpisode, BagRescue, Storage, Held, Floor };
struct Place { Box box; uint32_t index; auto operator<=>(const Place&) const = default; };  // Held: team slot; Floor: x | y << 16
struct Item { uint16_t kind = 0, quantity = 0; uint8_t flags = 0; bool stack = false; bool operator==(const Item&) const = default; };
using Snapshot = std::map<Place, Item>;            // occupied places only
enum class Hint : uint8_t { None, RemovedCompact, RemovedInPlace };
struct Origin { std::string type = "unknown"; std::string detail; uint16_t dungeon = 0; uint8_t floor = 0; std::string run; };
struct Event { std::string id; Origin origin; int64_t time = 0; };
struct Record { std::string id; uint16_t kind = 0; std::string event; std::string state = "held"; };  // held, used, lost, sold, given, lost_track
struct Entry { Item item; std::vector<std::string> units; };
class Ledger {
 public:
  using IdSource = std::function<std::string()>;
  explicit Ledger(IdSource ids);
  void hint(Hint h, Place p);                       // applies at the next observe, only if p's box differs from what the ledger holds
  void expect_origin(uint16_t kind, Origin o, uint64_t frame);
  void expect_end(uint16_t kind, const std::string& state, uint64_t frame);
  void observe(std::span<const Box> covered, const Snapshot& now, uint64_t frame, int64_t time);
  void settle(uint64_t frame);                      // ends what stayed unclaimed for kSettleFrames; drops stale expectations
  static constexpr uint64_t kSettleFrames = 30;
  const std::map<Place, Entry>& places() const;
  const std::map<std::string, Record>& records() const;
  const std::map<std::string, Event>& events() const;
};
std::string random_id();
```

`observe` rules, in order: (1) apply pending hints (compact: the entry at `p` goes to limbo and later entries of that box shift down one; in place: it goes to limbo); (2) places whose kind and stack-ness are unchanged keep their units, adjusting only quantity; (3) pool the units of every changed or vanished entry with limbo, per kind; (4) fill changed and new places from the pool in the old place order, so identical items keep their relative order; (5) what is still unfilled gets new IDs under the oldest matching expected origin, else `unknown`; (6) left-over units wait in limbo. `settle` gives limbo units the expected end state for their kind, else `lost_track`.

- [ ] **Step 1: Write the failing tests** (counter IdSource; kind 70 non-stack, kind 5 stack). Each test also asserts that no ID is in two places.

| Test | Setup and action | Assert |
|---|---|---|
| `first_sight_is_unknown` | observe bag {0:70, 1:70} | two IDs, origin type `unknown` |
| `remove_middle_of_identical` | bag A,B,C; `hint(RemovedCompact,{Bag,1})`; observe two; settle at +30 | places hold A,C; B `lost_track` |
| `in_place_removal` | A,B,C; place 1 vanishes | A, C keep places |
| `use_sets_state` | as above plus `expect_end(70,"used")` | B `used` |
| `deposit_keeps_id` | bag A; observe bag empty; 5 frames later storage {0:70} | storage holds A |
| `sort_keeps_relative_order` | 0:A(70), 1:X(71), 2:B(70); observe 0:A',1:B',2:X | order A, B, X |
| `stack_split_and_merge` | stack of 10; observe 6 and 4 in two places; then one stack of 10 | same 10 IDs throughout |
| `stack_throw_one` | quantity 10 to 9, `expect_end(5,"used")` | 9 units held, 1 `used` |
| `new_item_takes_origin` | `expect_origin(70,{"shop"})`, then it appears | origin `shop` |
| `failed_add_leaves_nothing` | `expect_origin(70,{"shop"})`, no change, settle at +30, then 70 appears | origin `unknown` |
| `nested_hint_applies_once` | same hint, observe, same hint again, observe unchanged | only B left, once |
| `uncovered_box_untouched` | bag and storage filled; observe covering Bag only, empty | storage unchanged |

- [ ] **Step 2:** Run `./dev port test -R item_ledger`. Expected: build failure, `item_ledger.hpp` not found.
- [ ] **Step 3:** Implement the interface above.
- [ ] **Step 4:** Run `./dev port test -R item_ledger`. Expected: PASS.
- [ ] **Step 5:** Commit `ledger: item ID core`.

### Task 3: Ledger file and save binding

**Files:**
- Create: `game/src/item_ledger_store.hpp`, `game/src/item_ledger_store.cpp`
- Modify: `item_ledger.hpp/.cpp` (state export/import), `tests/test_item_ledger.cpp`

**Interfaces:**
- Produces:

```cpp
struct State { std::map<Place, Entry> places; std::map<std::string, Record> records; std::map<std::string, Event> events; };
State Ledger::state() const;  void Ledger::restore(State);   // restore clears limbo, hints, expectations
std::string save_hash(std::span<const uint8_t> save);        // FNV-1a 64, 16 hex characters
class Store {
 public:
  static constexpr size_t kSnapshots = 16;
  bool load(const std::filesystem::path& file);              // missing: true, empty; unreadable: renamed to *.ledger.bad, false, empty
  void commit(const std::string& hash, const State& s);      // newest last; keeps kSnapshots
  std::optional<State> find(const std::string& hash) const;
  std::optional<State> newest() const;
  bool write(const std::filesystem::path& file) const;       // temp file then rename
};
```

The file is versioned line-based text (`skypc-ledger 1`). Events and records are shared across snapshots; each snapshot stores only places and record states. IDs ever issued are never deleted from the file.

- [ ] **Step 1: Failing tests:** `round_trip` (write, load, states equal, including a detail containing spaces); `reload_older_save` (commit h1 with A held, h2 with A used; `find(h1)` has A held and in a place); `unknown_hash_uses_newest_then_reconciles` (restore newest, observe a different bag: matches keep IDs, others `unknown`/`lost_track`); `truncated_file` and `garbage_file` and `newer_version` (each: `load` false, `.ledger.bad` exists, state empty); `keeps_16` (commit 20, oldest 4 not found).
- [ ] **Step 2:** `./dev port test -R item_ledger`. Expected: compile failure.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Same command. Expected: PASS.
- [ ] **Step 5:** Commit `ledger: file and per-save snapshots`.

### Task 4: Live ledger for bag and storage

**Files:**
- Create: `game/src/ledger.hpp`, `game/src/ledger_hooks.cpp`, `tests/scenarios/ledger_baseline.txt`
- Modify: `game/CMakeLists.txt`, `game/src/main.cpp` (`on_save` ~1852, `flush_save` ~3407, boot/save load, per-frame tick)

**Interfaces:**
- Consumes: Task 2, Task 3.
- Produces (namespace `ledger`):

```cpp
void attach(const std::filesystem::path& save_path, std::span<const uint8_t> save, bool read_only);  // at boot
void tick(NtrCpu* c, uint64_t frame);                    // once per guest frame: read, observe, settle
void on_save(std::span<const uint8_t> save);             // remembers the state at this write
void flushed(std::span<const uint8_t> save);             // commits it under save_hash and writes <save>.ledger
```

Guest layout: `P = [0x020AFF70]`; bag i (0 main, 1 special episode, 2 rescue) is 50 items of 6 bytes at `P + i * 0x12C` (`u8 flags` bit 0 = exists, `u8 held_by`, `u16 quantity`, `s16 id`); storage is `s16 id[1000]` at `P + 0x38A` (0 = empty) and `u16 quantity[1000]` at `P + 0xB5A`. Category: call the game's lookup once per kind (`0x0200E8D8`, as `speed_hooks.cpp` `find_box`) from a guest hook and cache it. Do nothing until a game has been entered from the title menu (the same condition `achievements_tick` uses).

`held_by` and flags are part of `Item::flags` for matching only through kind and stack-ness: a change of holder or stickiness never changes IDs.

With `read_only` the ledger runs in memory and writes no file. `EOS_LEDGER_TRACE=1` logs, one line each: `ledger: new <id> kind <n> origin <type> at <box>:<index>`, `ledger: move <id> <box>:<index> -> <box>:<index>`, `ledger: end <id> <state> at <box>:<index>` (the last place it had), and after each save commit `ledger: commit <hash> held <n> unknown <n> lost_track <n>`.

- [ ] **Step 1: Write scenario** `ledger_baseline`: `save eos-drenched-bluff`, the steps of `dungeon_bag_item_details`, `env EOS_LEDGER_TRACE=1`, `expect ^ledger: new [0-9a-f]{32} kind \d+ origin unknown at bag:0`, `forbid ^ledger: end`.
- [ ] **Step 2:** `./dev port test -R scenario_ledger_baseline`. Expected: FAIL, expected line missing.
- [ ] **Step 3:** Implement. A save whose hash is unknown restores `newest()`.
- [ ] **Step 4:** Same command. Expected: PASS. Also run `./dev port test -R "achievements|dungeon_bag"`: PASS (nothing else moved).
- [ ] **Step 5:** Commit `ledger: live bag and storage`.

### Task 5: Exact movement in bag and storage

**Files:**
- Modify: `game/src/ledger_hooks.cpp`, `game/config/eosEU/hooks.txt`, `game/src/cfie_hooks.cpp`
- Create: `tests/scenarios/ledger_use.txt`, `ledger_sort.txt`, `ledger_storage.txt`, `ledger_save_reload.txt`

**Interfaces:**
- Consumes: `Ledger::hint`, `Ledger::observe`.

Each hooked mover gets a `before` hook that records its hint and an `after` hook that observes at once (so nested and repeated calls each resolve). Read the matching C in `pmd-sky/src/main_0200F390.c`, `main_0200F370.c`, `main_0200F798.c`, `main_0200F874.c` before choosing each hint. Note the names: `NoHole` means the list is compacted.

| Function | Address | Hint |
|---|---|---|
| RemoveItemNoHole | 0200F438 | RemovedCompact at r0 |
| RemoveItem | 0200F4AC | RemovedInPlace at r0 |
| RemoveHeldItemNoHole, RemoveItemByIdAndStackNoHole, RemoveEquivItem, RemoveEquivItemNoHole, RemoveItemNoHoleCheck | 0200F4FC, 0200F57C, 0200F600, 0200F6A8, 0200F7C0 | find the removed index as the C does, then compact or in place as the C does |
| RemoveEmptyItemsInBag, RemoveEmptyItems | 0200F418, 0200E698 | observe before and after (empties only move) |
| SortItemList, SortItemsInBag | 0200E428, 0200FCCC | observe before and after |
| RemoveItemAtIdxInStorage | 02010248 | as the C does, at r0 |
| RemoveItemInStorage, RemoveBulkItemInStorage | 02010308, 0201028C | observe before and after |
| AddItemToBag, AddItemToStorage, AddBulkItemToStorage, SortItemsInStorage | 0200F92C, 02010454, 020103C4, 020104CC | observe before and after |

- [ ] **Step 1: Write the scenarios.** Record inputs with screenshots (`--shots`) and check each picture shows the intended action. Every one: `env EOS_LEDGER_TRACE=1`, `forbid ^ledger: end \S+ lost_track`.
  - `ledger_use` (`eos-drenched-bluff`): eat the second of two items of one kind (poke a duplicate with `--poke-at-frame` if the save has none; pokes happen before the first observe). `expect ^ledger: end \S+ used at bag:<second item's index>$`.
  - `ledger_sort`: sort the bag. `expect ^ledger: move`, `forbid ^ledger: (new|end)` after the first frame's listing.
  - `ledger_storage` (`eos-board`): deposit two items, withdraw one at Kangaskhan Storage. `expect ^ledger: move \S+ bag:\d+ -> storage:\d+` and the reverse.
  - `ledger_save_reload`: save, then run again from the written save and ledger. The second run's trace has no `new` lines. If `scenario_test.py` cannot run twice on one data folder, add a `then` directive that starts a second run on the first run's save and ledger (read-only off).
- [ ] **Step 2:** `./dev port test -R scenario_ledger`. Expected: the new ones FAIL (`lost_track` or missing `used`).
- [ ] **Step 3:** Add hooks; call `expect_end(kind, "used")` for use paths reached here and `"sold"` / `"given"` in Task 7.
- [ ] **Step 4:** Same command, then `./dev port test -R "native_menus"`. Expected: PASS.
- [ ] **Step 5:** Commit `ledger: bag and storage movers`.

### Task 6: Dungeon: held items, floor, use, throw, defeat

**Files:**
- Modify: `game/src/ledger_hooks.cpp`, `hooks.txt`, `cfie_hooks.cpp`
- Create: `tests/scenarios/ledger_drop_pickup.txt`, `ledger_throw.txt`, `ledger_held.txt`, `ledger_defeat.txt`, `ledger_quicksave.txt`

**Interfaces:**
- Produces: `Box::Held` (team slot) and `Box::Floor` coverage; `Origin::dungeon/floor/run` filled in dungeons.

- Held: team entities at `[0x02354138] + 0x12B28` (4 pointers); monster = `[entity + 0xB4]`; held item at monster `+0x62`.
- Floor: only items the player already owns are tracked. `SpawnItem` 02346120 (r0 position, r1 item) puts a limbo item of that kind at `Floor(x,y)`; `RemoveGroundItem` 023462A8 (r0 position) takes it out. Natural floor items get no ID until they reach bag or hand, with origin `floor_pickup`. Leaving the floor ends tracked floor items as `lost`.
- Use and throw: `UseSingleUseItem` 022F5CB4, `UseThrowableItem` 022F5E78, `RemoveUsedItem` 022EBFBC, when the user is a team member, set `expect_end(kind, "used")`. A thrown item that lands on a tile (`SpawnDroppedItem` 023466C4) moves to the floor instead.
- Defeat: items vanishing between the leader's defeat and the return to town end as `lost`.
- Run: a new random `run` ID when dungeon mode starts with a new dungeon; a resumed quicksave keeps the ID stored in that snapshot (add `run` to `State`).

- [ ] **Step 1: Write scenarios**, all with `forbid ^ledger: end \S+ lost_track`:
  - `ledger_drop_pickup`: place an item, step off and on, pick it up. `expect ^ledger: move \S+ bag:\d+ -> floor:`, `expect ^ledger: move \S+ floor:\d+ -> bag:`.
  - `ledger_throw`: throw one of a stack and one single item at a wall. Expect the unit to end `used` or move to `floor:`.
  - `ledger_held`: give an item to the partner and take it back. Expect the same ID in `held:1` and back.
  - `ledger_defeat`: script `faint`. `expect ^ledger: end \S+ lost at `.
  - `ledger_quicksave`: quicksave on B2F holding items, resume. The resumed run has no `new` lines.
- [ ] **Step 2:** `./dev port test -R scenario_ledger`. Expected: new ones FAIL.
- [ ] **Step 3:** Implement.
- [ ] **Step 4:** Same command; then `./dev port test -R "coop|dungeon"`. Expected: PASS apart from the known `coop_fight` / `coop_two_players` picture failures.
- [ ] **Step 5:** Commit `ledger: dungeon items`.

### Task 7: Where items come from

**Files:**
- Create: `game/src/ledger_origins.txt`, `tests/scenarios/ledger_origin_shop.txt`, `ledger_origin_box.txt`, `ledger_origin_pickup.txt`, `ledger_origin_drop.txt`, `ledger_origin_reward.txt`, `ledger_sell.txt`
- Modify: `ledger_hooks.cpp`, `game/CMakeLists.txt`, `tests/test_item_ledger.cpp`

**Interfaces:**
- Produces: `std::vector<CallSite> parse_origins(std::string_view)` and `const CallSite* origin_for(uint32_t lr, int overlay)`, where `struct CallSite { std::string module; uint32_t lr; std::string type, detail; };`. Line format: `MODULE LR TYPE [detail]`, `#` comments.

Types: `floor_pickup`, `enemy_drop` (detail: species), `mission_reward`, `box` (the box's record ends `used`; detail: box ID), `shop`, `swap`, `recycle`, `gift`, `wonder_mail`, `invader_reward` (reserved), `unknown`. End states from call sites: `sold`, `given`, `used`.

Method: the `after` hooks on the three add functions pass `lr` (entry register 14). With the trace on, an unmatched add logs `ledger: callsite <module> <lr>`. Visit each source in the game, name each logged address from the pmd-sky / pmdsky-debug symbol containing it, and add a row. Items written without these functions (the origin stays `unknown`) get their own hook or a listed gap.

- [ ] **Step 1: Failing tests:** unit `parse_origins` (comments, detail with spaces, bad line rejected with its number); scenarios, one per source above that a test save can reach, each `expect ^ledger: new \S+ kind \d+ origin <type>` (and `end \S+ sold` for `ledger_sell`).
- [ ] **Step 2:** `./dev port test -R "item_ledger|scenario_ledger"`. Expected: new ones FAIL.
- [ ] **Step 3:** Implement; fill the table. List in the file's header every source type no test save can reach, as an open gap.
- [ ] **Step 4:** Same command. Expected: PASS.
- [ ] **Step 5:** Commit `ledger: item origins`.

### Task 8: Whole-suite check and documents

**Files:**
- Modify: `docs/EOS_STATUS.md`, `docs/HANDOFF.md`, `docs/FEATURES.md`, `docs/USER_CHECKS.md`, `tests/CMakeLists.txt` if labels need it

- [ ] **Step 1:** `./dev port build` and `./dev port test -j6 > ../work/check-ledger.log`. Expected: only the known co-op picture failures.
- [ ] **Step 2:** In that log, `grep -c "lost_track"` over the ledger scenarios' run logs returns 0.
- [ ] **Step 3:** Write the docs: ledger file and trace in HANDOFF.md; one line in FEATURES.md (item history is recorded beside the save, nothing is sent); status section; open origin gaps and "play a session, then check the ledger counts" in USER_CHECKS.md.
- [ ] **Step 4:** `python3 tools/check_no_game_data.py`. Expected: clean.
- [ ] **Step 5:** Commit `docs: item ledger`.
