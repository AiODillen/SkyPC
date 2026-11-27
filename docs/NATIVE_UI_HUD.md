# H1: adjustable dungeon HUD and map

F1 → Settings → Interface now has **Native dungeon HUD**, **Dungeon HUD size** (team cards and text; was "Team cards and text size") and **Minimap size**.
The two sizes persist as `display.team_size` / `display.minimap_size` (50–200, default 100); the HUD switch
is the existing `display.team_overlay`. These are separate from the inherited renderer `display.hud_size`.
Typed values and sliders use the normal settings save/reset path. Turning the HUD off disables its size controls.

`overlay::Input` takes independent card/text and map scale requests. Geometry keeps the left-column limit
(at most 20% of the window), cards at the top, floor/map at the bottom and a clear middle of at least 15%.
Width and height constraints reduce effective sizes; a requested increase can stop having an effect when the column
is full. Map padding stops growing at the width limit so increasing the request cannot shrink the map image there.
Map cropping/aspect and leader-cell alignment still use the same image transform; portrait dimensions remain square.

The host's HUD overlap check now also reserves native menu/dialogue/list/portrait placements, including the relocated
talk box and cut-in, before checking original DS windows. It retains the existing whole-panel hiding policy when
obstructed; it does not move cards elsewhere. New N3 placements must also be added to `native_ui_bounds_` in
`place_native_ui` until placement/occlusion is centralized.
The entire dungeon HUD is hidden while F1/settings/modal documents are visible, so it cannot cover their controls.

`DisplayUi` also publishes the current guest window-warning phase: red for low HP and orange for an empty belly,
with low HP taking priority. Native card, floor and map rims follow that phase. Removing the border override restores
the theme after recovery; there is no host-time warning animation or additional gameplay call.

The leader icon uses the guest's blink phase, observed at `FlashLeaderIcon` entry. EU disassembly checks the dungeon
hide flag (`DUNGEON_PTR + 0x1A249`), increments `ov29_0237CFB8 + 1` (`0x0237DBB9`) and tests bit 3. The hook observes
the upcoming phase without advancing it; the original function still updates the counter. Presentation no longer
advances this animation with wall-clock time. HUD snapshots currently sample it every three guest frames.

Verification:

- `settings` covers distinct persisted sizes, HUD off, invalid input and range limits. `overlay_layout` sweeps 1–4
  cards, all six aspect policies, portrait/landscape/odd window sizes, three map shapes and nine scale combinations;
  it also checks that independent requests change their own panel when space permits.
- `tests/eos_hud_settings_ui.txt` exercises real typed settings and the enable/disable switch without a ROM.
  Run with `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy build/game/skypc --prelaunch --first-run
  --data-dir /tmp/h1-settings --ui-script tests/eos_hud_settings_ui.txt --ui-shots /tmp/h1-settings/shots`.
  After exit, `settings.ini` contains team size 150, minimap size 75 and the HUD enabled.
- `tests/eos_hud_sizes_input.txt` resumes the Beach Cave quicksave, then idles. Use with `EOS_LAYOUT=default`,
  `EOS_SAVE=scenarios/eos-beach-cave/start/game.sav`, `EOS_FAKE_TEAM=4`, `bash tools/eos_smoke.sh`, `--scale 1`,
  `--no-settings` and `--set-at-frame 1 display.team_size=200` / `display.minimap_size=200` for size captures.
  Evidence and completed runs are in the newest H1 entry in EOS_STATUS.

- Physical Wayland check: `tests/eos_hud_desktop_ui.txt` with the idle quicksave input, `--mix-real-input` and
  `--ui-shots OUT/ui`; requests 200% card/map sizes and four cards (`EOS_FAKE_TEAM=4`). Actual window 1280x720 logical /
  1600x900 physical, desktop fullscreen 1536x960 / 1920x1200, both at 1.25x; fullscreen return and unobstructed F1 settings
  reviewed. Set `EOS_HUD_TRACE=1` to log logical/pixel sizes, display scale, fullscreen state and guest warning flags.
  Synthetic UI-script F11 does not update SDL's polled key state; use `key:Alt+Return` for fullscreen.
- Warning regression: dump RAM at frame 5000 of the idle quicksave input (`--dump-ram-at-frame 5000 OUT/ram.bin`),
  then run `python3 tests/eos_hud_warnings.py OUT/ram.bin OUT/warnings`. It derives the leader's addresses from the dump,
  changes only that test process, checks both blink phases, low-HP-over-starvation priority and recovery by screenshot
  pixels, and verifies the read-only save hash. It uses the existing developer Pillow installation, with no runtime dependency.
- Dungeon portrait overlap: `tests/eos_hud_partner_talk.txt` (7001 frames, screenshots every 500, supported UI and four
  cards at 200%). Hold Y before adding Down to turn in place; pressing both for two frames can move/swap instead.
  The partner portrait/talk box hides the obstructed map while the cards remain readable. Multi-speaker story coverage
  uses `eos_opening_smoke.txt`; dated evidence is in EOS_STATUS.

H1 acceptance is scoped to the current EU build on Linux/Wayland (one physical 1.25x display), plus the automated
size/aspect matrix. Offscreen live window growth clips its GL framebuffer; fresh larger captures and physical Wayland
fullscreen growth work. This is still a limitation of offscreen testing. Optional drag editing is not implemented.

For timed HUD toggles, use `--set-at-frame N display.team_overlay=false` / `true`; boolean settings do not accept
`off` / `on` (those names apply to the `interface.native_ui` enum only).
