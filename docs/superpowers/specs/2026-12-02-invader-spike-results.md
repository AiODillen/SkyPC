# Invader placement spike: results (2026-12-02)

Throwaway code: branch `spike/invaders` (never merged). Switch `EOS_SPIKE_INVADERS="species,..."`; runner scripts and
pictures in `../work/spike/` at the workspace root (local only: game art). All runs headless from `eos-drenched-bluff`.

## Verdict

**Placement (i) works for 4 invaders.** Spawning them with the game's own `SpawnMonster` (0x022FDA80) after
`LoadMonsterSprite` (0x022F800C), from the leader's input loop, then overwriting the monster struct, is enough. No need for
the mission fallback.

## Questions

1. **Four species not on the floor:** render and animate (`four/spawned.png`: 6, 94, 149, 248; `floors/spawned.png`: 384,
   416, 487, 488, including a very large sprite).
2. **Sprite memory:** the floor's sprite byte total (dungeon +0x2CB0C) was 52160 before, 93195 with four mid-size invaders,
   116555 with the four large ones (B1F and again on B2F, where it starts at 52160, so it resets per floor), 217076 with
   eleven added species. Everything loaded and drew. **Free memory was not measured and the limit was not found**; four
   invaders are well inside what worked.
3. **Slots:** floors started with 2-5 of the 16 enemy slots used. Asking for 14 filled 16/16; further `SpawnMonster` calls
   returned null with no crash. Invaders occupy ordinary slots, so wild spawning has that much less room.
4. **Moves:** invaders used the moves written into them under the normal AI ("Charizard used Flamethrower!"); level, HP,
   stats and held item stuck.
5. **Recruiting and drops:**
   - Without suppression a defeated invader **dropped its held item** (`kill/k3.png` of the first kill run).
   - Clearing the held item in a `before` hook on `ApplyDamage` (0x02309A0C; r1 = defender) stopped the drop. The real
     design should instead hook the drop block inside `ApplyDamage` (`pmd-sky/src/overlay_29_02308FBC.c`,
     `held_item.flags`), so the item keeps working during the fight, and also skip `TrySpawnEnemyItemDrop` (0x0231044C).
   - `joined_at = DUNGEON_CLIENT` is **not** usable as an invader mark: it gave invaders the ally ring and map colour.
   - Recruiting: **not observed** (no recruit can happen in this test dungeon). By code, an `instead` hook on
     `RecruitCheck` (0x0230E644) returning false is enough.
   - Beating an invader gave normal experience.
6. **Quicksave with invaders present:** saved, and resumed in the port with the four invaders in place and acting
   (`resume/r1.png`..`r3.png`).
7. **That save without the spike switch:** the resume above ran with the switch off, so the save needs no spike code to
   load. **melonDS and real hardware were not tried**, nor was a build without the port.

## For the invasion plan

- Invaders need a mark that survives a quicksave and does not change behaviour. Candidate: keep the invaders' `unique_id`
  (monster +0xB0) in the sidecar beside the save; that it survives a quicksave is unverified.
- After resuming, each invader showed a downward arrow marker and "is watching carefully!". Cause not found (the spike's
  moves were disabled for the AI in that run); check with normal moves.
- Not tried: fixed or special floors, Monster Houses, dark floors, species with form tables (Deoxys, Castform, Shaymin),
  invaders beside a full team of four.

## Measured for the plan (2026-12-03)

A quicksave keeps each monster's `unique_id` (+0xB0): four invaders were 1033-1036 before and after resuming, same
species and HP, and the leader's monster struct was at the same address. Marks are matched on the id alone (not the
species: forms change it).
Resumed with their normal AI (Splash only), no arrow or "watching carefully" line showed (`scenarios/goldens/invasion_quicksave/resumed.png`, local).
