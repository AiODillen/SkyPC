# User checks and bug list

**Rule (user, 2026-11-06):** finish the native implementation (native UI) and the native renderer (world: floors, sprites,
effects) first. Bugs are only collected here, not investigated, unless they block that work. Agents: add every look/feel check
you cannot do headless to **Verify**, and every bug you notice (or the user reports) to **Bugs**, one line each, then keep going
with the native work. Tick/remove items when the user confirms them.

## Verify (the user does these in the real game)

Settings for the wide checks: F1 > Debug > Rendering: Native game windows = Supported, Native world = Supported; window
2560x720 or fullscreen 32:9/21:9 (F10 cycles DS / 16:9 / 21:9).

- [ ] Treasure Town at 32:9: NPCs, totems, Kecleon drawn to both picture edges, each with its shadow; no stray shadows inside the edge blur.
- [ ] Ground map ends: stepped edge + dim blur on both sides; exits at the side show the mosaic band (Treasure Town west/east, Crew
      Room, guild, beach, Sharpedo Bluff). Small rooms: outer wall repeated, no second copy of the room.
- [ ] Cutscene entrances at 32:9: Koffing/Zubat (beach, chapter 1) walk in from past the right edge, shadows under them all the way.
- [ ] Dungeon at 32:9: floor/darkness to both edges; team members and monsters in the sides keep their shadow / yellow circle; items
      on the floor in a lit room are visible in the sides; stat-drop arrows over a monster in the sides.
- [ ] Dungeon at 32:9: throw an item sideways (bag > item > Throw): item and its shadow fly all the way to the picture's edge.
- [ ] Cheats in a dungeon: Page Down (onto the stairs, prompt), Page Up (team +5 levels, incl. a "forget a move?" prompt with 4
      moves), End (last floor; again on the last floor: dungeon done; refused in a boss fight). Try an upward dungeon ("3F").
- [ ] Keys on a physical keyboard: F4 (show original), F10 (DS/16:9/21:9), Shift+F10 (layout), Shift+F4 (side-screen position), Tab
      (speed-up; sound pitch rises with speed), Grave (controls overlay).
- [ ] F1 > Debug: each native part switched off/on live looks like the original / the native version.
- [ ] Dungeon HUD at your own window size and aspect: cards top left, map bottom left, both inside the picture (not in the bars).
- [ ] Dungeon team-info box (the box under the menu when X opens it): names/HP and the right column (Belly, Money, Weather, Play time); root menu above it.
- [ ] Dungeon menus (native game windows Supported): X > Team: names in colour with the hearts and the close button; member > Check IQ
      and Tactics meeting lists; their Info boxes (title, line, text, close button) look like the game's; closing them works.
- [ ] Beach scene, chapter 1: Piplup's "Yes / No / Wh-what should I do?" menu appears native at once (no green bar until it can be picked).
- [ ] Scene layouts (single layout, native windows Supported), opening: the aura reading shows the bow with its instruction talk
      box over it; the aura result shows the coloured bow with "a stately ..." over it; after the storm, "Where... where am I?" is
      over the sea picture. F1 > Debug > Game windows > Scene layouts off: those texts are gone again. Rows to change or add:
      `game/src/scene_layouts.txt` (or a `scene_layouts.txt` next to settings.ini); scenes: docs/SCREEN_SURVEY_RESULTS.md.
- [ ] Menu columns (16:9 or wider): Crew Room X menu (menu left, area name + rank right), bag (list, description right), item
      submenu; dungeon X menu (team info right), bag, Team + member submenu; Kecleon shop (goods, money/description right). Picture
      dimmed behind; nothing jumps while menus open/close; mouse clicks on rows still work. F1 > Debug > Game windows > Menu columns off: the
      game's places again.
- [ ] Settings > Interface > Game text = Smooth: talk boxes, menus, lists, shop goods and team cards in the smooth font, nothing
      overlapping; Talk box size 150%: talk box larger, text re-wrapped, Yes/No and answer menus above it.
- [ ] Arrange dungeon HUD (Settings > Interface): drag the cards and the map anywhere (also to the right side), resize by the
      corner and the wheel, keyboard/gamepad moves; Esc saves; in the dungeon the panels stay where put at 16:9, 21:9 and after
      F10; R puts them back in the left column. Outside a dungeon placeholder outlines show.
- [ ] Gamepad only, new game: at the aura reading a "Hold A to press the bow" hint shows; holding A (no stick/mouse) completes the reading.
- [ ] Fresh profile (no settings.ini): native windows, native world and native HUD are on from the start; Settings > Interface
      has no native/vanilla switches any more; F1 > Debug > Rendering switches each back to the original (F4: everything).
- [ ] Story scene with several speakers: native portraits/expressions, text boxes open/close/advance without a glitch frame.
- [ ] Intro: storm and sunset beach stay 4:3; aura text box styled; questionnaire edges clean; name entry field visible.
- [ ] Sound: listening test (music/effects normal, no crackle); audio keeps running when the window is in the background.
- [ ] Input on real hardware: gamepad (stick as stylus + trigger), mouse as touch, keyboard rebinding.
- [ ] Saves: save in bed, quit, restart, continue (and an original-game save loads).

## Bugs (collected, parked until the native work is done)

### Found by the user
- (add here: what, where, how to reproduce; an F1 bug dump name if there is one)
- 2026-11-06: the talk box text glitch of the beach scene (text jumping for a few frames while it prints; fixed there 2026-11-02, see
  EOS_STATUS "talk box line jumping to the centre") also happens in the game's intro before the questionnaire, and in the text
  boxes after the aura questions and in the Wigglytuff Explorer-kit (Pokémon box) scene, including the item-received messages
  there, and the "Would you like to save?" box after going to sleep and the exploration tip shown after saving (Crew Room bed; fixture
  `scenarios/eos-guild/start/game.sav`)
  (user, same day). No dump yet. Start:
  the centring rule in `game_ui.cpp` on the intro's text (narration, no speaker tag); replay `tests/eos_opening_smoke.txt` with
  per-frame shots over the intro text and scan the text's left edge as on the beach (`/tmp/ub2` method).
- 2026-11-06: questionnaire (intro): after an answer is picked, the question's text box flashes for one frame. No dump yet. Start:
  `tests/eos_opening_smoke.txt` (quiz ~12800+) with per-frame shots around each answer; `EOS_UI_WIN_TRACE=1` /
  `EOS_UI_VANISH_TRACE=1` to see whether the box is unclaimed (original drawn) or the native box drops out/reappears for a frame.
- 2026-11-06 (2026-11-07: probably fixed by the scene layout rows for maps 316/317: the result talk box was on the top screen and
  the native box left that screen black, so the automatic choice hid the bow; the user should re-check the "broken background" part):
  intro, after the aura reading: the screen stays black (what should show there is unclear: the aura result /
  "this is your aura" picture?), and the next screen (partner selection?) has a broken background. No dump yet (user's settings:
  single layout, 16:9, native UI + native world Supported). Start: `tests/eos_opening_smoke.txt` shots ~17000-19700 (aura talk box on
  screen 1 is native since 2026-11-03; partner-screen edge band fix 2026-11-03 in HANDOFF roadmap); compare `debug.native.*` off/on
  and native world off to find the part; dump `bug-20261102-160003-19690` is just after this point.
- 2026-11-06: partner selection (intro): the last page of the partner list (the one with Munchlax) is drawn by the game (vanilla
  look), the other pages are native. Probably the claim rule refuses that page (advanced menu 0x0202C058, `tests/eos_native_ui_partner_ui.txt`):
  run `EOS_UI_CLAIM_TRACE=1` / `EOS_UI_ORIG_TRACE=1` on the partner screen, page to the end; look for a bad glyph/icon or row count.
- 2026-11-06: stormy sea movie (intro, storm bg 330, a picture sheet kept 4:3): the borders (sides beside the 4:3 picture) look
  broken. Same (user, same day) in the chapter title card after forming the team (title card bg 286 `S11P02C`, also a 4:3 still
  picture), in the scene where Wigglytuff gives the team the Pokémon box (Explorer kit; user), and in the Dugtrio scene before the guild (user; check whether that one is a still picture too, `EOS_LOG_CAM=1`
  bg id vs `game/src/picture_sheets.inc`). Also at 21:9 in Wigglytuff's room and the Crew Room (normal small ground maps, not still pictures; Crew
  Room fixture: `scenarios/eos-guild/start/game.sav` + `tests/eos_resume_smoke.txt`): borders
  broken / jagged, i.e. the map-edge frame itself (stepped edge + dim blur past the room's end, `Presenter::set_map_edges`) looks wrong
  to the user. So likely one cause for the side areas in general, not only still pictures. Suspects: the new map-edge frame (stepped edge + dim blur, `Presenter::set_map_edges`, 2026-11-06) or edge repeat/mirror
  (`edges` key) applied to a still picture, or the blurred bar fill. Start: `tests/eos_opening_smoke.txt` shots during the storm at
  16:9; try `EOS_NO_EDGE_FRAME=1`, and `EOS_LOG_CAM=1` for the bg id.
- 2026-11-06: beach cutscene where the Krabby start blowing bubbles (chapter 1): (a) a black bar on the right side of the picture;
  (b) at 21:9 the bubbles do not start offscreen (they appear inside the wide picture instead of floating in from past its edge).
  Start: dump `bug-20261102-162113-45460` (beach) or `tests/eos_opening_smoke.txt`, shots at 21:9; (a) map width vs picture
  (`edges`/mirror, `EOS_LOG_CAM=1`); (b) bubbles are effect sprites (VRAM-sourced groups since 2026-11-06) placed by the game
  relative to the DS screen: probably need a `wide_entrance`-style start past the wide edge, like cutscene actors.
- 2026-11-06: same beach part, after the partner stares at the bubbles: one glitched frame between that cutscene and the return to
  the beach scene (a scene/map switch). Start: per-frame shots over the transition (dump 45460 or opening replay); check whether
  the picture of that frame is the old map at the new camera (HANDOFF trap: ground picture shows the previous frame's camera,
  `shown_edges_`) or native floors/sprites one frame stale; compare native world off.

- 2026-11-06: the move replace screen ("forget a move" when a team member learns a 5th move, e.g. after Page Up level-up) has no
  cursor: the native list does not show which row is selected. Start: dungeon level-up with 4 known moves (Beach Cave save +
  `levelup 5` script step, A presses); `EOS_UI_WIN_TRACE=1` / `EOS_UI_CLAIM_TRACE=1` for the window kind (moves list 0x02030DDC
  or a menu), then the cursor source (input cursor contexts 0x022A845C, HANDOFF trap) for its selection bar.

### Found by agents while testing
- Native world supported, wide ground (21:9): the central DS area differs from native world off on 325 frames of the Beach Cave
  replay: 23639-23726 (white fade before the Beach Cave Pit) and 43952-44188 (Chapter 2 card -> guild), plus scene-change frames
  20275, 44215, 44527 (`tests/eos_native_transitions_smoke.py`, `/tmp/w3g/comparison.json`). Not looked at: dump the GL centre
  of both modes at 23705 (`EOS_WORLD_CENTRE_TRACE` gives hashes only) and compare native floors off/on.
- Weather in a dungeon (fog, sandstorm) at 640x360 21:9: the tint stops near x=608 of 640 in both world modes (Codex w3merge,
  `tests/eos_native_weather_smoke.py`, `/tmp/w3merge/weather/supported/`).
- Transition replay frame 43945 (Chapter 2 title card -> guild, a renderer change frame): picture corrupt for a frame in both world
  modes (`tests/eos_native_transitions_smoke.py`, `renderer-change.png`).
- Fullscreen (`display.fullscreen = true`, F11) under Umbriel shows nothing: the window becomes a column tile (1536x960 at y 44)
  and the screen shows only the wallpaper; XWayland (SDL's default here) and `SDL_VIDEO_DRIVER=wayland` alike. Windowed is fine.
  User hit it 2026-11-06 ("just a blank window"); fullscreen switched off in their settings.ini (backup /tmp/settings.ini.bak-fullscreen).
- `ui_smoke` (ctest) times out on the real desktop display; passes with `SDL_VIDEO_DRIVER=offscreen`.
- One-frame picture difference at frame 4386 (dungeon fade-in) between native world off/supported at 21:9; did not reproduce.
- (fixed 2026-11-07 by the scene layout row `map=12 show=bottom`) Single layout with `display.swap_screens=false`: in the Koffing/Zubat
  beach scene the view showed the top screen (sunset) while the action is on the bottom.
- Ground map edge frame: exits at the top/bottom of a map are not marked; no setting to turn the frame off (`EOS_NO_EDGE_FRAME` only).
- Past a map's edge the tiles under the blur are still the repeated wall / banded mirror.
- An actor left standing at a DS edge in a still cutscene stays hidden until it or the camera moves.
- "Match the window" (auto aspect): a window taller than 4:3 always has bars.

## Native work left (in order; details in HANDOFF roadmap / NATIVE_PRESENTATION_PLAN.md)

**Open design decision (user, 2026-11-06): how to show scenes that use both DS screens in single-screen play.** Example: after the
stormy sea cutscene the picture is on one screen and the narration text on the other (only the picture is seen). Related: the
Koffing/Zubat beach scene, second-screen windows left original by N3 (top-screen TextBoxes, Controls chart). GOALS P0 already says
useful top-screen content becomes in-game overlays.
**Decided (user, 2026-11-06): hand-made layout per scene** (GOALS.md): a table, one row per scene (shown screen, where the other
screen's text/windows go, drawn natively); unlisted scenes keep the automatic choice. Steps: (a) survey tool listing every moment
both screens carry content, keyed by the game's scene id, with both screens' pictures [x] (`EOS_SCREEN_SURVEY`,
docs/SCREEN_SURVEY.md, 81 keys in docs/SCREEN_SURVEY_RESULTS.md); [x] (b) the table format + loader
(`game/src/scene_layouts.txt`, 2026-11-07); [x] (c) the hidden screen's native windows drawn over the shown one (talk boxes at its
bottom/top, others at their DS place); (d) [x] opening rows (2026-11-07); later chapters from dumps/saves (run the survey on each, add rows).
Not decided yet (user): the opening montage/logos (both screens one tall picture), the storm-movie tail, the moonlit bubble
pictures (map 412) and the guild cutaway (map 337) keep the automatic choice; footprint-stone / Relic Fragment inserts on the top
screen during beach scripts M01A0104/M01A0702 are not seen while the bottom is shown (no sub-scene id inside one script yet).

1. [x] Native renderer coverage (2026-11-06): all sprite groups in town/Beach Cave native; shadows, floor items, stat arrows,
   thrown-item shadows past OAM's reach. Leader action icon (ov29_022F2B74) is drawn at the leader (centre): nothing to widen.
   Thrown items in flight: user check above.
2. [x] N3 native windows (2026-11-06): survey (`EOS_UI_ORIG_TRACE`) of the opening, town scenes and dungeon menus: every main-screen
   window with text is native (new: hidden-cursor menus, dungeon team list, Info scroll boxes; IQ/tactics lists were already native).
   Off-mode gate vs pre-N3 passes. Second-screen windows left original are only the game's Controls charts (name entry,
   dungeon, walking): never shown (user, 2026-11-07: both screens only for atmospheric/map content). Left: day care / job boards
   and later-story shops (deferred by the user; need later saves).
4. [x] Dungeon HUD drag to place (2026-11-07): Settings > Interface > Arrange dungeon HUD (user check above).
3. W3 rollout: natural weather and dark-floor fixtures, window masks / display capture / split effects, coverage gate, then
   native UI on by default and native world per scene.
