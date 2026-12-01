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
| Crossroads Destination list (0x0202C058 advanced, resumed) | bug dump `bug-destination-cursor` | `destination_cursor` |
| Save prompt, quick tips | bedtime scene | `save_prompt_first_night` |
| Title menu | boot | `boot_*`, `eos_native_ui_title*` fixtures |
| Questionnaire, team-name keyboard, quiz | new game | `opening_layouts`, `chapter2_*` (pictures only) |

## Not covered yet (needs a state we have no save for)

Kecleon Shop / Wares, Kangaskhan Storage, Duskull Bank, Croagunk Swap Shop, Spinda's Juice Bar, Xatu appraisal, Wynaut/Electivire
(Link Shop), Marowak Dojo, Chansey Day Care, Outlaw Notice Board with jobs, Chimecho's assembly (team members), the post-dungeon
reward/result screens, the Wonder Mail / SOS menus, the bank amount box. The shop and storage windows were checked by hand on
a dump from 2026-10-31 (fixtures `tests/eos_town_*_post.txt`, `eos_native_ui_collection*_ui.txt`); that dump is gone. Each needs
a patched save near it (like `scenarios/eos-board`) or a bug dump: add a scenario per menu from this table's pattern.

## Adding a menu

1. Get to it with a save or a bug dump (`EOS_SCENE_TRACE=1`, shots every 100 frames, walk with `press Dir N`).
2. Write `tests/scenarios/native_menus_<where>_<menu>.txt`: `X`/`A` to open, `Down` through every row, `pair FRAME LABEL` at
   each state, extra `B` presses to close; frames at least 150 apart (the game needs time to draw).
3. `../work`-style loop: run with `--update`, look at every pair (native left, original right), then run without `--update`.
4. If the checker prints `native check: FAIL`, the native menu disagrees with the game: fix the model/panel, not the test.
