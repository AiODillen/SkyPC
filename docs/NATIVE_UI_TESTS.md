# Native UI test suite

Goal (user, 2026-12-01): render the game's menus both natively and by the game itself, and check that everything the native
UI draws agrees with what the game holds. Three layers, all in `ctest`:

1. **The live checker** (`game/src/native_ui_check.{hpp,cpp}`, on with `EOS_UI_CHECK=1`; `tools/scenario_test.py` sets it).
   Every frame, for each window the native UI draws, it compares the line the game's own row arrow points at (the window's
   input cursor context, EU 0x022A845C + slot * 0x30: screen px) with the line the native panel highlights:
   - panels drawn from the glyph journal (rich, advanced, collection, moves lists): the bar line (`Snapshot::bar_line`) against
     the journal line under the arrow;
   - Simple/Parent menus drawn from rows: the selected row's label against the text of the journal line under the arrow.
   A difference that lasts 3 frames is logged once as `native check: FAIL frame N <what>`; every scenario forbids such a line.
   It would have caught the Destination list's lost cursor and the job board's bar on the wrong line.
   Unit tests: `tests/test_native_ui_check.cpp` (`ctest -R native_ui_check`).
2. **Menu scenarios** (`tests/scenarios/native_menus_*.txt`). One scenario per menu branch, always from a fresh save (the game
   remembers its menus' rows, so chained branches drift). Each takes `pair` pictures: the native picture and, from a second run
   with the game's own rendering from the start (F4 "show original"), the same frame (`<label>_original.png`). References are
   game art (`scenarios/goldens/`, local, git-ignored); look at each new pair yourself when you make it with `--update`.
3. **Unit tests** of the model/draw code (`native_ui`, `native_ui_text`, `native_ui_draw`, `native_ui_check`).

Scenario commands added for this: `pair FRAME LABEL` (native + original picture), `dump NAME` (replay a local bug dump to its
checkpoint, then the steps; see HANDOFF).

## Coverage

| Menu (window update fn, kind) | How it is reached | Scenario |
| --- | --- | --- |
| Dungeon X menu (0x0202B8BC simple) | X on a floor | `native_menus_dungeon_main` |
| Moves list (0x02030DDC) | X > Moves | `dungeon_moves_panel`, `dungeon_move_wheel`, `dungeon_moves_panel` |
| Bag list, item actions, Info box | X > Items, A | `native_menus_dungeon_items`, `dungeon_bag_item_details` |
| Team list, member submenu, summary pages | X > Team | `native_menus_dungeon_team` |
| Others / Dungeon hints | X > Others | `native_menus_dungeon_others` |
| Ground message, stairs prompt | X > Ground, stairs cheat | `native_menus_dungeon_ground` |
| Ground X menu | X in the crew room | `native_menus_ground_main` |
| Ground bag + actions | X > Items | `native_menus_ground_items` |
| Team list, member, summary, Check IQ (0x0202C058 advanced) | X > Team | `native_menus_ground_team` |
| Others > Options / Window / Game Hints (collection lists) | X > Others | `native_menus_ground_others` |
| Job Bulletin Board menu + job list (0x0202CAFC collection, two lines per job) | story point 6 walk, `eos-board` save | `job_board_list` |
| Outlaw Notice Board (menu, list of outlaw jobs, row changes, a job's accept) | `eos-board`, story point 6 walk, Right 25, Up 60 | `native_menus_board_outlaw` |
| Crossroads Destination list (0x0202C058 advanced, resumed) | bug dump `bug-destination-cursor` | `destination_cursor` |
| Duskull Bank (Store / Take / Info / Cancel, money box) | story point 14 walk, `eos-board` | `native_menus_town_bank` |
| Electivire Link Shop (Proceed / Info / Cancel) | the same, Left 420 | `native_menus_town_link` |
| Kecleon Shop (items; Gummis, berries; goods list + item info) | Left 825, Up 150 | `native_menus_town_shop` |
| Kecleon Wares (orbs, TMs) | Left 800, Up 150 | `native_menus_town_wares` |
| Kangaskhan Storage (Treasure Bag list, Store/Info/Exit) | Left 1230, Right 66, Up 120 | `native_menus_town_storage` |
| Chansey Day Care (Check Egg / Info / Cancel) | pokes: story 29.94 + an Egg (species at 0x022A5508, hatch timer 0x022A550C) | `native_menus_town_daycare` |
| Save prompt, quick tips | bedtime scene | `save_prompt_first_night` |
| Title menu | boot | `boot_*`, `eos_native_ui_title*` fixtures |
| Questionnaire, team-name keyboard, quiz | new game | `opening_layouts`, `chapter2_*` (pictures only) |

## Reaching the town (the walk every town scenario starts with)

`save eos-board` + `--story-point 14` + A every 45 frames until frame 14290: the guild-poster scenes play (M13A0101, M13A0104)
and free walking starts in Treasure Town (map 323) at frame 14284, the leader right of the Duskull Bank. From there (frames
from 14500; Left/Right/Up/Down hold N frames): bank = Left 100, Up 150, Right 16, Up 40, A; Link Shop = Left 420, Up 200, A;
Kecleon Wares = Left 800, Up 150, A; Kecleon Shop = Left 825, Up 150, A; Kangaskhan = Left 1230, Right 66, Up 120, A. East lies the
crossroads (Chimecho stops you). South (the road below the bank is fenced): Left 350, Down 300, Right 150, Left 45, Down 700
reaches the Day Care and the Dojo yard; then Left 80, Up 40 = Chansey, Right 150, Up 100 = into the Dojo (Marowak's
first-visit talk: A every 60 frames from 16700 to 19250, then Left 14, Up 30, A at 19600 talks to him again; it loops).
Chansey's menu needs the story at 29.92+ (script variable SCENARIO_MAIN at 0x022AB9EC + 0xBC/0xBD, poked at frame 14400) AND an
Egg in the game state (species s16 at 0x022A4164 + 0x13A4, hatch timer +0x13A8; a bag item does not count). Positions are within a
tile: probe three values and look. The story point 14 start (a late story state) opens every shop.

## Not covered yet

- Xatu (appraisal), Croagunk Swap Shop, Spinda's Juice Bar: the totem stalls at the town's south-east; the road was not found (the
  roads east and south end at Chimecho at the crossroads).
- The Dojo's own menu (the maze list behind the cave arch at the top of the Dojo). Marowak's first-visit talk is ~2400 frames and
  restarts while A is held; the arch was not reached after it.
- Chimecho's assembly (MENU_TEAM_ASSEMBLY) is the morning scene's team standing in line, not a menu window.
- The post-dungeon screens of a story dungeon (Drenched Bluff finish) are reward talk boxes, no results menu; the exploration
  results (MENU_DUNGEON_EXPLORATION_RESULTS) appear after a free dungeon or a job: needs a job-run scenario.
- Wonder Mail / SOS menus, the bank's amount entry (needs money: patch the save's money).

Add each from the pattern above (the save, a walk, `pair` pictures).

## Adding a menu

1. Get to it with a save or a bug dump (`EOS_SCENE_TRACE=1`, shots every 100 frames, walk with `press Dir N`).
2. Write `tests/scenarios/native_menus_<where>_<menu>.txt`: `X`/`A` to open, `Down` through every row, `pair FRAME LABEL` at
   each state, extra `B` presses to close; frames at least 150 apart (the game needs time to draw).
3. `../work`-style loop: run with `--update`, look at every pair (native left, original right), then run without `--update`.
4. If the checker prints `native check: FAIL`, the native menu disagrees with the game: fix the model/panel, not the test.
