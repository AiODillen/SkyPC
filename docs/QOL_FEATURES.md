# Quality-of-life features: summary and caveats

Written 2026-11-26. Covers the QoL work listed in `GOALS.md` (tiers 1-3), all done on 2026-11-26 for the EU ROM. Technical details,
hook addresses and test recipes are in `HANDOFF.md`; the day-by-day log with evidence is in `EOS_STATUS.md`; open user checks are in
`USER_CHECKS.md`.

## How these features are built (applies to all of them)

- Every feature is a **port setting or key, off by default** (except the intro skip), so the game plays as on the DS unless you turn
  it on. Most settings are under **Settings > Game**; keys can be rebound under **Controls**.
- They are made as **hooks into the game's own code** (hooks.txt + `game/src/speed_hooks.cpp`), many of them reimplementing known
  SkyTemple / community ASM patches (credited in `LICENSING.md`). The ROM and save format are not changed.
- **Replays and bug dumps stay exact.** Gameplay-changing settings are "emulation settings" written into each recording. Presses
  made for you (the intro skip's Start, a cutscene skip's A, auto-explore's D-pad) are recorded as normal input. Recorded steps
  (`move N`, `explore 1|0`, `sceneskip N`) repeat the rest. Old dumps replay unchanged with every option off.
- **New text is English in every game language** (Push allies' message, Appraise all's menu entry and lines). The game's own text is
  used wherever it exists.
- **EU only.** All addresses are for the European ROM; the US/JP versions are not supported by these hooks.

## Tier 1: port QoL

### Dungeon speed (1x-4x) — Settings > Game > Dungeon speed, key D cycles it
Dungeons run faster by shortening the game's own timers rather than running more frames: walking, the pause after each message,
battle-log scrolling, animations, floor title cards, fades, camera pauses, thrown items. Music and sound stay at normal speed.
- Caveats: only applies in dungeons (town and cutscenes keep their timing). Battle-log scrolling, fights, thrown items, floor cards
  and fades at 2-4x were not watched in a replay yet (user check).

### Text speed (1x-4x, Instant) — Settings > Game > Text speed
Characters per step of the text engine, everywhere in the game. Instant shows each page at once. Spinda's Café text is covered by
this (no separate patch is needed).
- Caveat: speeds up how text appears, not the waits for a button press.

### Fewer pauses — Settings > Game > Fewer pauses (each a toggle, off)
- **No dungeon tips** (DisableTips): no tutorial tip boxes in dungeons. Verified across the full opening: the "Head for the
  stairway!" tip shows only without the setting.
- **Weather does not stop running** (NoWeatherStop): weather damage messages no longer stop a running leader.
- **Short camera pauses** (ReduceJumpcutPauseTime): 12 frames instead of 60 before the camera cuts to another Pokémon.
- **Fast Chimecho Assembly** (FastChimecho): add/remove/leader actions at the Assembly go straight back to the list.
- Caveats: weather, Chimecho and camera pauses were not reached by any test save; they need a check in real play (USER_CHECKS).

### Skip the logos / skip the intro — Settings > Game (both on by default)
The logos are skipped to the title screen; the opening movie is skipped by pressing Start for you while it plays.
- Caveats: live play only (a recording already contains the presses). `--no-skip-logos` keeps both for tests that need the real boot.

### Appraise all boxes — Settings > Game > Fewer pauses > Appraise all boxes
Xatu's menu gains an **Appraise all** entry: one confirmation with the total price ("All your boxes? And you will pay 450?"), then
every box goes through the game's own appraisal step (money, sounds, items added): the first with the full reveal, the rest with one
line each, then back to "What more do you wish?". Built on a new **custom text** hook that lets the port add or temporarily replace
game strings, which later features can reuse.
- Caveats: **not enough money for all boxes** and **a box held by a team member** were not tested (user check). The native menu draws
  the 4-entry menu with slightly smaller text than the game's 3-entry one (native UI row sizing; listed as a bug). New lines are English.

### Skip cutscenes already seen — Settings > Game > Skip cutscenes already seen (off)
Story scenes you have watched to the end (in any save) are recorded in `seen_scenes.txt` in the data folder. When one plays again it
runs as fast as possible and silent, dialogue is advanced for you, and the game's ground logic runs 16 times per frame. It is a
fast-forward, not a cut, so every story flag the scene sets is still set. It **stops for any menu or question** (story choices, name
entry) so you still choose, and **Start** lets you watch the scene instead. Test: a chapter-5 chain took 1,304 frames instead of 6,033
(about 10 seconds).
- Caveats:
  - Only scenes watched with this build are known; there is no list of scenes from earlier play, so a first playthrough skips nothing.
  - Dungeon cutscenes (e.g. boss conversations) are a different kind of script and are **not** skipped.
  - Map fades and loads still take their normal number of frames; a long chain of scenes is quick but not instant.
  - Start-to-watch and stopping at the name entry were not tried in live play (user check).
  - The seen list is shared by all saves on the machine and is not part of the save.

## Tier 2: gameplay options (Settings > Game > Gameplay options, all off by default)

### Move keys 1-4 — Controls: Use move 1-4 (keys 1-4)
In a dungeon, the leader uses that move slot directly, through the game's own "use set move" path. Verified: "used Tackle!".
- Caveat: moves with no PP, sealed or linked moves follow the game's own handling and were not tested.

### L + A/B/X/Y use moves (Settings > Game > Gameplay options, 2026-11-27)
For gamepads: hold L and press A, B, X or Y for move 1-4 (the same path as the keys 1-4). While L is held in a dungeon, A/B/X/Y do
nothing else, so the game's L + A (use the set move) and L + B (message log) are gone with it on; L + R (throw) stays. Holding the
button uses the move once. Verified: L+A Tackle (once over 80 frames held), L+B Leer (no log), L+X Quick Attack (no menu).
- Caveat: an empty slot does nothing; no on-screen hint of which button is which move.

### Complete Team Control (Cipnit's patch)
Start on the leader's turn switches manual mode: you play every team member's turn; partners stay where you moved them.
- Caveats: only one turn exchange was watched. Fainting, items, orbs, more than 2 members and the quicksave block are untested.

### Exp. Share — Off / 25% / 50% / 100%
Recruited Pokémon not in the team get this share of the team's dungeon experience.
- Caveats: they level up only the next time they join a dungeon (until then their summary shows 0 Exp. to the next level), as in the
  original patch. Not in special episodes or dungeons that reset levels. No real enemy defeat was watched (tested with injected
  experience). The patch's Spinda drink part is not ported. **MoveGrowth was skipped** (unfinished upstream, needs new graphics, breaks saves).

### Push allies
Walking into a partner pushes it one tile instead of swapping ("… pushed Piplup!"). B + direction still swaps.
- Caveats: chains of 3+ allies, diagonal/side pushes in corridors and a blocked push were not tested. The message is English.

### Partners set off hidden traps / Pitfalls drop you a floor / No one-room Monster Houses
Three SkyTemple patches: partners trigger hidden traps they step on; a pitfall in an upward dungeon drops you a floor (as in
downward ones) instead of sending you up; floors that are a single room never become a Monster House.
- Caveats: **none of the three cases was reached in a test** (only verified that normal play is unchanged, frame-for-frame). A bug
  dump made mid-pitfall-fall would draw the UI for that one floor.

### Starter / Partner may share your type
Pick the hero directly ("From the quiz" or any of the 19 starters; the female form if you answer "girl"), and optionally allow a
partner of the same type. Verified: a Charmander hero is revealed with its portrait, the partner list drops Fire types, the hero is
Charmander on the beach.
- Caveats: set it before the quiz; the in-quiz choice menu of the original patch is replaced by this setting. "Same type" also allows
  the hero's own species, as the original patch does.

### Not needed on EU
FixEvolutionGlitch is NA-only; FixMemorySoftlock and AntiSoftlock are not needed for the unmodified EU ROM, so they were not added.

## Tier 3: PC-only

### Auto-explore — Controls: Auto-explore (dungeon), key E
The leader explores the floor on its own, one step per turn, to the nearest item or unexplored tile, and walks to the stairs when the
floor is done (the game's stairs prompt follows). The port presses the D-pad for you, so the game's own walking applies: items are
picked up, partners are swapped past in corridors, visible traps are walked around. It stops with a message when **an enemy comes into
view**, **HP is at a quarter or less**, **at the stairs**, or when nothing reachable is left. Any button except B stops it (B only moves
messages on, e.g. "grew to Level 6!").
- Caveats:
  - It refuses to start (stops at once) while an enemy is in view, so clear or lose the enemy first.
  - Paths are planned for normal walkers only: a leader that can cross water or lava does not route over it.
  - Hunger is not checked.
  - "Unexplored" is the game's visited flag for each tile, including tiles you have not seen yet, so it knows the floor's layout.
  - Messages that wait for a button (level-ups, tips) pause it until you press B or A.
  - Not yet tried in a Kecleon shop, a Monster House or with a water-walking leader (user check).

### Exact move power and accuracy — Settings > Game > Exact move power and accuracy (off)
A move's Info page ("Detailed Information") shows the exact number after the game's stars: "Hit Ratio: ★★★★★★★★ 95%",
"Power: ★★★★ 6". Done without changing the game's font (the SkyTemple ChangeMoveStatsDisplay patch draws bars with a modified
markfont.dat instead).
- Caveats: power is the move's base power, without Ginseng boosts. "Sure shot" and "No Damage" lines get no number. Type was already
  shown by the game. Only checked in a dungeon's Moves > Info in English; town move lists and other languages are a user check.

### Item details — Settings > Interface > Item details (on)
In the wide views, a panel beside the bag list (under the game's one-line description box) follows the highlighted item: its name,
category, buy and sell price, the game's full description (what Start would show, with its colours), and for a TM the move's
type/category, power, accuracy and PP. Display only; it changes nothing in the game.
- Caveats: needs the native game windows (Interface > native UI); at 4:3 there is no room, so no panel. Labels (category, Buy/Sell,
  Power, Accuracy, PP) are English; names and descriptions follow the game's language. The rarity star shows as a yellow `*`.
  Tested in the town bag only (incl. a TM and an exclusive item); the dungeon bag, shops and storage are a user check. IQ skills not
  done yet.

The same panel shows **IQ skills**: in a team member's IQ skill list, the highlighted skill's name and full description.
- Caveat: whether the skill is switched on is not shown (the list's check mark shows it). Tested in town only.

### Dropped
- In-game timer / FPS on the HUD and a soft reset key (user, 2026-11-27). Tier 3 is complete.
- In-game timer / FPS on the native HUD.
- Soft reset (back to the title) key.

## Known test issue (not caused by these features)

`ctest native_presentation_report` fails when the suite runs with the offscreen video driver (`./dev port test`): 12 pixels of the
native team panel differ by up to 3 levels. It fails the same way on the commit before auto-explore and passes with the desktop
driver; listed under Bugs in USER_CHECKS.md.
