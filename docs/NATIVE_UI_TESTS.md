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
| Job Summary beside the job lists (the DS's lower screen): outlaw list, accept, X > Job List, actions, Yes/No; 16:9, 4:3 with 200% menu and HUD sizes, 21:9 | the walk of `native_menus_board_outlaw` | `job_summary`, `job_summary_4_3`, `job_summary_21_9` |
| Outlaw Notice Board (menu, list of outlaw jobs, row changes, a job's accept) | `eos-board`, story point 6 walk, Right 25, Up 60 | `native_menus_board_outlaw` |
| Deleting an accepted job (Job List, job actions, Yes/No, unavailable row after), from the board | as the board, accept a job | `native_menus_board_delete` |
| The same from the main menu (X > Job List) | as the board, accept a job, close, X | `native_menus_x_job_delete` |
| Crossroads Destination list (0x0202C058 advanced, resumed) | bug dump `bug-destination-cursor` | `destination_cursor` |
| Duskull Bank (Store / Take / Info / Cancel, money box) | story point 14 walk, `eos-board` | `native_menus_town_bank` |
| Electivire Link Shop (Proceed / Info / Cancel) | the same, Left 420 | `native_menus_town_link` |
| Kecleon Shop (items; Gummis, berries; goods list + item info) | Left 825, Up 150 | `native_menus_town_shop` |
| Kecleon Wares (orbs, TMs) | Left 800, Up 150 | `native_menus_town_wares` |
| Kangaskhan Storage (Treasure Bag list, Store/Info/Exit) | Left 1230, Right 66, Up 120 | `native_menus_town_storage` |
| Chansey Day Care (Check Egg / Info / Cancel) | pokes: story 29.94 + an Egg (species at 0x022A5508, hatch timer 0x022A550C) | `native_menus_town_daycare` |
| Croagunk Swap Shop (menu, received list, Swap/Info/Exit, item info; View List: team list 0x02031530, exclusive items) | `acting enter/G01P04A` | `native_menus_town_croagunk`, `native_menus_town_croagunk_list` |
| Spinda's Juice Bar (Order / Info / Cancel, no food) | `acting enter/P01P04A` | `native_menus_town_spinda` |
| Recycle Shop (menu, item list and actions) | `acting enter/P01P04A` | `native_menus_town_recycle` |
| Xatu appraisal (menu, no boxes) | `acting enter/T01P02A`, story 18.1 | `native_menus_town_xatu` |
| Marowak Dojo (menu, maze list and its pages, Yes/No) | `acting enter/T01P03A` | `native_menus_town_dojo` |
| Dojo maze: entry question, defeat log, exploration results | the Dojo walk, Normal/Fly Maze, `skipfloors` | `native_menus_dungeon_results` |
| Bank amount entry (digit input: selected digit, Take) | the bank walk, money poked | `native_menus_town_bank_amount` |
| Xatu appraising boxes (box list, actions, question, result, money) | boxes and money poked into the bag | `native_menus_town_xatu_boxes` |
| Spinda order (ingredient list, who drinks, member actions, drink messages) | food poked into the bag | `native_menus_town_spinda_order` |
| Croagunk swap (swappable rows, questions, cauldron, result) | exclusive items 898 + 899 and money poked | `native_menus_town_croagunk_swap` |
| Chimecho Assembly (menu, member list, actions, moves, move info) | `acting menu/25/16` at Xatu | `native_menus_assembly` |
| Guild Q&A list, Sunflora's diary, Bidoof's journal | `acting menu/25/69`, `/68`, `/67` | `native_menus_guild_faq`, `native_menus_diary_*` |
| Accepting a recruit (question, nickname keyboard) | `acting menu/25/65` | `native_menus_accept_member` |
| Title: Wonder Mail S (Send/Receive, ways, password keyboard) | A, A, Down on the title | `native_menus_title_wonder_mail` |
| Title: Other (Adventure Log, Delete Save Data's record box and question) | A, A, Down, Down | `native_menus_title_other` |
| Title: Other with every entry (8 rows), Sky Jukebox (song list, pages, playback controls, "Buttons locked" box) | title pokes (below) | `native_menus_title_jukebox` |
| Title: Nintendo WFC, friend code entry (code box + digit pad + question, typing) | title pokes (below) | `native_menus_title_friend_code` |
| Options menu and Window option box (options menus 0x0202D90C) | X > Others | `native_menus_ground_options`, `native_menus_dungeon_options` |
| Defeat without rescue: "The Last Outing" record | bug dump `bug-destination-cursor`, Beach Cave, `faint` | `native_menus_dungeon_defeat` |
| Defeat with rescue: question, quicksave notices, awaiting-rescue title menu, Friend Rescue, Rescue Mail / Get Help, SOS mail ways and password | the same, two pokes (below) | `native_menus_dungeon_sos` |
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

## Unlocking every title entry

`--poke-at-frame 470` of 0xFF to 0x022ABB7B..0x022ABB7E (performance progress flags) on `eos-board`, before the title menu is
built (A at 300 and 420): Friend Rescue, Trade Items, Trade Team and Sky Jukebox appear.

## Finding menus that are not native

- `EOS_UI_CLAIM_TRACE=1`: every window's native / game-drawn decision (`CLAIM ... orig` that stays on screen = the old menu).
- `EOS_UI_VANISH_TRACE=1`: windows hidden by the port but not drawn (`VANISH`): the player sees nothing. Every scenario runs
  with it and fails on `VANISH`. The port draws one talk box, one panel per kind and up to 6 text boxes: a second window of a
  kind needs a place of its own.
- Window kinds the game can create: the `Create*Menu` / `Create*Box` functions (pmdsky-debug symbols). Each has its own update
  function; one the port does not know stays game-drawn. Not native on purpose: the debug menu, the end credits (ov28).
- Script menus: all ids 0-95 were opened through the Xatu patch (2026-12-02); those that opened anything are native.

## Other ground maps

`step F acting enter/LEVEL` (level name or number) walks into a ground map the way a town exit does (GROUND_ENTER + EVENT_DIVIDE);
it waits for free walking with no script running. All new town scenarios enter at frame 14500 from the story-14 start, then walk
from the map's entrance (positions are in each scenario). Levels: T01P01A (bank, Electivire, Chansey), T01P02A (shops, storage,
Xatu), T01P03A (Dojo), P01P04A (Spinda's bar, Recycle), G01P04A (guild B1, Croagunk). Xatu needs story 18.1 (poke 0x022ABAA8 = 18,
0x022ABAA9 = 1 at frame 14400): at 14 townsfolk block the path. Money: carried u24 at 0x022A54F8, bank at 0x022A5504.

`step F acting menu/OLD/NEW` rewrites every loaded script's `message_Menu(OLD)` to open menu NEW (script opcode 157; ids as
SkyTemple's: 16 TeamAssembly, 35 SOSMailPicker, 65 AcceptTeamMember, 67/68 diaries, 69 guild Q&A, 4 TeamName, 13 Storage, 21
evolution). A talk script is loaded only when the talk starts: patch after the A press that starts it and before the menu opens
(Xatu: A at 15730, patch at 15850), and `expect` "in 1 places". The script gets the other menu's answer, so what follows a choice
is not that menu's real follow-up (the diaries show nothing after an entry, in both renderings).

Bag items for a test (EU): 6 bytes per slot from 0x022A4164: flags 1, held 0, quantity u16 (a box's content), item id u16.

Scripted presses reach the game only, not the port's own dialogs; `EOS_TEST_WONDER_MAIL_AGREE=1` answers the achievements
warning before the password screen.

`step F faint` defeats the leader at its next turn (the game's HandleFaint, damage source "hunger"; test commands count as
casual play for achievements). Rescue is off in the early dungeons (`DUNGEON_RESTRICTIONS[id].max_rescue_attempts`, 255; Beach
Cave: EU byte 0x020A11F8) and Friend Rescue is a title entry only with performance progress flag 4 (byte 0x022ABB7B; 0x12 keeps
flag 1): poke both before the faint. `--poke-at-frame` steps after a dump's checkpoint apply to the replay.

## Not covered yet

- SOS Mail beyond sending the first mail by password: receiving mails, A-OK and thank-you mails, the wireless and Wi-Fi ways,
  the in-town SOS picker (menu 35).
- Sending Wonder Mail S (needs an accepted job that qualifies).
- The ticket lottery (menu 33 opens nothing through the Xatu patch, even with tickets in the bag).
- Chimecho's assembly with recruits to add or remove (the test save has only the hero and partner); evolution at Luminous Spring
  beyond its refusal message.

## Adding a menu

1. Get to it with a save or a bug dump (`EOS_SCENE_TRACE=1`, shots every 100 frames, walk with `press Dir N`).
2. Write `tests/scenarios/native_menus_<where>_<menu>.txt`: `X`/`A` to open, `Down` through every row, `pair FRAME LABEL` at
   each state, extra `B` presses to close; frames at least 150 apart (the game needs time to draw).
3. `../work`-style loop: run with `--update`, look at every pair (native left, original right), then run without `--update`.
4. If the checker prints `native check: FAIL`, the native menu disagrees with the game: fix the model/panel, not the test.
