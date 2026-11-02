# H1: adjustable dungeon HUD and map

F1 → Settings → Interface now has **Native dungeon HUD**, **Team cards and text size** and **Minimap size**.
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

Remaining H1 acceptance: physical high-DPI/fullscreen checks; low-HP/starvation and multi-speaker portrait overlap
fixtures. Offscreen live window growth produced a clipped GL framebuffer in the test; use fresh processes for larger
capture sizes, and verify desktop live growth separately. Optional drag editing is not implemented.

For timed HUD toggles, use `--set-at-frame N display.team_overlay=false` / `true`; boolean settings do not accept
`off` / `on` (those names apply to the `interface.native_ui` enum only).
