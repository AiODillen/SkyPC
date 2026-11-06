# W3: integration and rollout

W3 is in progress. Native menus and world rendering remain independent settings. **All native rendering is on by default
(user, 2026-11-07: "vanilla is for debugging only"): `interface.native_ui = supported`, `graphics.native_world = supported`,
native HUD on. Off/Shadow are switched only in F1 > Debug (Rendering tab; per class/layer in the other tabs; F4 = all original);
Settings > Interface no longer offers them.** Gates that need the original pass `native_ui=off` / `native_world=off` themselves.
The verified slice targets EU/OpenGL. F1 > Debug describes the supported classes and fallback limits.
F1 > Debug switches each class/layer (and everything at once: F4) back to the original live, for comparisons.
Do not remove existing width/visibility workarounds or enable defaults from this integration gate alone.

## Replay gate

With the local EU ROM and Beach Cave quicksave configured:

```sh
cmake --build build -j4
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy LP_NUM_THREADS=2 \
  ctest --test-dir build -R '^native_presentation_report$' --output-on-failure
```

The test is registered only when `scenarios/eos-beach-cave/start/game.sav` exists. It resumes that read-only save,
opens the dungeon root menu and clicks Items in the native window. The report must contain routed navigation/A
presses without guest touch leakage, actual native floor/sprite substitution and no claimed-but-undrawn windows.
It captures an F1 report, extracts the ZIP and restores the checkpoint to its own RAM/clock hash in three fresh
processes: 1280x720/60 Hz, 640x360/60 Hz and 2560x1080/144 Hz. Capture uses 1280x720/60 Hz and enables display-rate
interpolation at frame 5000, after the boot/resume sequence. The original settings and guest width timeline remain authoritative; changing host output size does
not change the recorded gameplay viewport. These are virtual refresh rates under `--unpaced`, not physical display tests.
`--window-size` survives recorded settings events; both resized replay PNGs must have the requested pixel dimensions.
Run this gate alone on software GPUs: the verified llvmpipe run took 956.57 s. Each restore allows 600 s;
the complete test allows 1800 s. These are correctness checks, not performance claims.

Artifacts: `build/tests/native_presentation_report/{capture.log,replay*.log,shots,extracted}`. Inspect `shots/root.png`,
`shots/items-picked.png` and `extracted/screenshot.png`. The initial save/profile must survive ZIP extraction;
source/capture/extracted saves and player settings must remain unchanged. The same-size fresh replay PNG must match
the captured PNG exactly, and the progress dialog must close before checkpoint screenshots. The existing `bug_report` test retains
the incompatible-build and corrupt-memory rejection checks.

## Effects coverage

| Case | Evidence / current policy |
| --- | --- |
| Native floors/sprites with native menu and HUD | Report gate above; original compositor retains layer ordering |
| Wide movement/combat, floor transitions, boss and ground | 45000 exact state hashes; exact full pictures outside widened ground, exact common DS world in ground; named open renderer-change difference at 43945 (see below) |
| Original 3D darkness over native floors/sprites | Natural room bands and corridor circle asserted by the transition gate; `tests/eos_native_darkness_smoke.py` adds forced alpha 16/24 coverage |
| Master brightness/fades on native UI/HUD | RGB coverage and completed-frame phase; natural black/white dungeon/ground comparison plus GL/RmlUi pixel tests |
| Weather palette effects and unsupported sprite formats | `tests/eos_native_weather_smoke.py`: seven weathers then clear, using weather-move counters and the game’s own update/palettes/overlays; ROM-weather floors still need a later-story save |
| Window masks, display capture and scanline changes | W3 branch census of opening 64500 + Beach Cave 45000 found no hardware windows, HBlank DMA, BG mosaic or display capture; split brightness only at boot frame 12. Guards stay; later scenes remain unverified |
| Interpolated presentation | Virtual 60/144 Hz report gate; physical refresh/device checks remain separate |
| Picture sheets/title | Proportional 4:3, also engine-A ground art at most 11 chunks wide (`screens N`); ordinary maps can widen |
| Later-story/custom windows | Unrecognized windows retain original graphics; day care/job boards deferred by user |
| Other regions/backends/OS | No rollout claim; EU/OpenGL first |

The darkness probe runs paired 21:9 off/supported world replays with native UI/HUD enabled in both. It forces the
existing darkness render flag and alpha bytes in disposable RAM without changing sight radius or simulation range.
`EOS_EFFECT_TRACE=1` witnesses actual darkness draws at alpha 16 and 24. All 6400 RAM/clock/picture hash rows and four
paired PNGs must agree; the cartridge save stays unchanged. Guest pokes are developer probes, not reportable gameplay
fixtures (bug reports intentionally do not replay pokes).

## Native brightness and natural transitions

Native windows and the dungeon HUD transform RGB towards black or white while preserving alpha coverage. Opacity
fading is incorrect for opaque panels because it reveals the already-faded world underneath. Existing RmlUi GL3
colour filters implement this without new assets/dependencies; the white transform is `1 - (1 - colour) * (1 - fade)`.
The HUD reads engine A brightness every frame independently of its slower team/map data refresh. Screen-1 dialogue
and portrait follow engine B. Application menus, toasts and controls remain outside the game brightness group.
The completed texture supplies the effect phase, with uniform/split-scanline evidence; live registers may already
hold the next frame's fade. GL's current six-bit expansion displays white at 252, so native filters use that endpoint
(the software fallback retains 255). This does not change the original compositor or its pixels.
Native wait-arrow blink/bob and name-entry caret/key pulses use `Snapshot::frame` at the game's 60 Hz, preserving
their visual cycles while making pause, interpolation and different host speeds repeatable. Application animations
retain their wall-clock timing. Guest reveal, key-wait state and cursor positions remain authoritative.
Selected rows change padding immediately with the guest cursor; the former 80 ms wall-clock transition is removed.

`game_brightness_gl` tests the real GL3/RmlUi composition of opaque and translucent pixels over a coloured background,
black/white partial/full fades, factor clamping, reserved mode, recovery and application isolation. HUD children are
absolutely positioned: the parent needs explicit viewport bounds or a filter clips its zero-sized paint area.

```sh
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy LP_NUM_THREADS=2 \
  ctest --test-dir build -R '^game_brightness_gl$' --output-on-failure
python3 tests/eos_native_transitions_smoke.py /tmp/w3gate/transitions
```

The transition gate runs the existing Beach Cave quicksave script through frame 45000 (exit at 45001) with native UI/HUD enabled
in both world modes, at 640x360 / 21:9. All 45000 RAM/clock hashes must agree, with four floors, boss exit
and ground, native dialogue/portrait, natural partial dungeon/ground fades and real floor/sprite substitution.
Whole presented pictures must agree whenever the completed frames' actual renderer spans agree (including dungeons
and 4:3 ground). Ground at wide aspect intentionally differs since native wide ground landed:
`main.cpp::wanted_extra` caps original ground at 96 extra pixels/side, native at 216; the 21:9 preset requests 100.
Original dungeons allow 112, so the whole dungeon picture remains comparable at this preset. `cfie_hooks.cpp`'s
`native_wide`/`side_reach` keeps guest visibility independent of the rendering choice; `native_world_bridge.cpp::provide`
substitutes committed map layers and `native_world_scene.cpp::project_ground` unwraps the larger native map window.
`video.cpp::draw_views` scales these different ground spans (448 versus 456 DS pixels) and draws the map-edge frame.
Thus even central **host-window** crops differ in scale, letterboxing and UI placement.
The completed span is authoritative: at frame 23736, the last unequal-width ground picture is presented after the
host has already cleared its live ground flag. Unequal spans are accepted only in ground or its immediately following
frame, and only the expected off/supported pair of 96/100 extra DS pixels per side; other span differences fail.

`EOS_WORLD_CENTRE_TRACE=FILE` supplies exact per-frame hashes of **both completed GL textures' central 256x192 DS areas**
at 1x, before host scaling, native UI or the map-edge blur/mosaic. The gate requires this evidence on all 45000 frames
and exact equality of the common world. There is no resampling or pixel tolerance. This detects broken common ground
without prohibiting intentionally wider sides; it does not certify new side art or map-edge styling. Native ground floor
substitution and positive `sprites USE independent=` witnesses are required during the log's ground-mode intervals;
provider serials are not treated as game-frame numbers. Paired PNGs still check size and exact equality where applicable;
the original natural darkness, fade, HUD colour and census assertions remain.

**Named known difference: `renderer-change-43945` (open).** Only frame 43945's picture/centre comparison is exempt:
the Chapter 2 title-card -> guild renderer change produces a corrupt picture in both modes. `summary.json` records its
picture hashes, whether full/centre differences reproduced, and both `renderer-change.png` paths. Every other eligible
picture/centre difference fails. State hashes, presentation trace and effect census have no exception, even at 43945.
This is a gate pass with a reported known difference, not a claim that the transition bug is fixed.

**Result 2026-11-07 (`/tmp/w3g`, GPU, both modes captured in parallel then `--mode check`): FAIL.** State equal on all 45000
frames; whole pictures equal on all 24834 eligible frames (18992 dungeon, 1596 ground at 4:3); 280 ground floor and 68 ground
sprite substitution witnesses. The common DS centre differs on 325 ground frames outside 43945: 23639-23726 (white fade before
the Beach Cave Pit, sub brightness 0x8010) and 43952-44188 (Chapter 2 card -> guild), plus single scene-change frames 20275,
44215, 44527. Cause not investigated (parked, USER_CHECKS); host PNGs cannot show it (different spans scale differently).
`EOS_PRESENTATION_TRACE=FILE` writes passive per-frame scene/HUD/window/brightness CSV; `EOS_PRESENTATION_SHOTS=DIR`
captures changing half/full brightness states. Source save/profile hashes must stay unchanged.
Artifacts include `summary.json`, `comparison.json` (also written before unexpected-pixel rejection), each mode's
`centre.csv`, `presentation.csv`, `hashes.txt`, `run.log` and `fades/*.png`.
Use a fresh output directory. `--mode off` and `--mode supported` capture separately; `--mode check` validates both
against their recorded input hashes. The default runs both sequentially. Do not run timing-sensitive audio checks alongside it.
Historical pre-wide-ground evidence `/tmp/w3-deterministic-transitions`: all 45000 hashes and 352 paired PNGs exact; 657 partial-fade frames,
339 with native dialogue, 279 with HUD, 477 completed/live phase differences; full-black and partial black/white HUD
pixels checked. Source save/profile unchanged. The corresponding report gate reproduces its captured PNG exactly.

## Effect census, weather and default-off gates

`EOS_EFFECT_CENSUS=FILE` writes passive per-frame CSV from frame-end register reads: DISPCNT/WININ/BLDCNT/BG mosaic bits of
both engines, ARM9 HBlank DMA channels, the VCount IRQ enable, the darkness pass by form (`dark_room`, `dark_corridor`,
counted in `eos_dungeon_darkness`), its flag/alpha and the dungeon's current/natural weather (EU `DUNGEON_PTR` + 0xCD38).
Display captures clear themselves before the frame ends: count them with `--fps-probe` (`capture N/60`).
`EOS_SPRITE_TRACE` now also logs `sprites USE` per engine once per 600-serial interval: eligible requests and how many were drawn by
the independent pass or the atlas. Split-frame segments count as separate requests. The older single-line traces sample one engine at `serial % 120`; do not use them as
evidence of use.

```sh
python3 tests/eos_native_transitions_smoke.py /tmp/w3merge/transitions   # also asserts natural room/corridor darkness
python3 tests/eos_native_weather_smoke.py /tmp/w3merge/weather           # 640x360 21:9, 9800 frames, ~1 min per mode
python3 tests/eos_native_off_regression.py /tmp/w3merge/off --baseline ../port-df49752 --aspect 4:3
```

The weather fixture walks in Beach Cave B1F's first room and writes one weather-turn counter (`dungeon + 0xCD3A + 2 * id`,
what `DoMoveRainDance` and the other weather moves write) every 600 frames; the game's per-turn TryActivateWeather does the
rest. The dungeon pointer is fixed in this deterministic replay and is checked through the census.

The default-off gate runs the same replays with this build and a baseline worktree (`df49752`, before N3), native HUD off
in both, and `EOS_BEHAVIOURS_FROM=<last frame + 1>` for this build: it keeps off the deliberate ground behaviours that change guest memory
and are recorded per bug dump (including HEAD’s redraws, nativewide, edges, objects and the added screens key; bisected:
`0367da3` changes frame 386 of the opening otherwise). Historical W3 branch result at 4:3: opening 64500 and Beach Cave clear 45000 frames,
every state **and** picture hash identical. At the default (wide) aspect Beach Cave state is still identical; the opening
differs from 23317 in OAM x positions (widescreen sprite placement since the baseline, same picture at that frame).

`EOS_HASH_REFERENCE=<hashes.txt>` logs `hash-reference: frame N differs (state …, picture …)` for every frame that differs
from an earlier `--frame-hash` run (use `--frame-hash` in the comparison run too) and saves that frame's picture next to the reference file.

The weather gate automatically references the off capture during the supported run, saving a diagnostic PNG
next to `off/hashes.txt` for each mismatch. The transition gate disables this full-picture reference dumping because
wider ground would create about 19000 intentional-difference PNGs; it keeps targeted scene/fade PNGs and per-frame hashes.
Both gates force `EOS_LAYOUT=default` and `--layout single`; `tools/eos_smoke.sh` otherwise uses `--layout side`,
which suppresses HEAD’s native HUD. Run from the worktree root, with the Beach Cave save above present. The off-regression
harness runs one pair at a time (two game processes maximum; `--jobs 1` leaves a slot for another gate); its baseline must already be built. Saves are read-only,
`--no-settings` is always passed, and each run uses its own output/data directory. Use fresh absolute output paths.

### W3 branch findings and integration decisions

- The apparent stale ground layer at 43945 was traced to replacing melonDS’s renderer during a width change, leaving its
  3D framebuffer uninitialised. Ported `apply_video`’s redraw of the current polygon list after replacement; no speculative
  ground-descriptor workaround. The gate captures `renderer-change.png` at 43945 for direct comparison.
- HEAD’s 6df1530 already supplies dungeon 8bpp/extended OBJ palettes, WAN row decoding and split-frame substitution;
  34125d6 adds committed-VRAM fallback/retry and invisible-row handling. Kept those implementations instead of W3’s older
  row-witness scan and synthetic extended-palette read address. Added `sprites USE`, both-engine atlas-audit sampling and missing positive extended-palette/interleave unit checks
  adapted to HEAD’s palette-vector API.
  HEAD also already exposes `--fps-probe`; no duplicate parser/runtime path was needed.
- HEAD had picture-sheet detection but lacked 5be91e6’s one-screen-art rule. The branch surveyed all 64 maps at most
  11 chunks (264 pixels) wide: story art, logos, warnings and skies, no walkable rooms. Ported engine-A-only detection to
  avoid mirrored copies/the hidden-strip seam at the guild close-up (bg 338). Engine B’s sky cannot constrain the main map.
  The `screens N` key preserves old dump timing and joins HEAD’s existing `EOS_BEHAVIOURS_FROM` mechanism.
- Historical branch bug: intermittent missing 2x2 quads, mostly native window borders on AMD radeonsi/Phoenix. Stage
  hashes localised most losses to the RmlUi overlay; two readbacks of the final framebuffer agreed. Also rarely seen with
  native UI off, and once in melonDS output. Software EGL: 0/18 runs. Ruled out or insufficient: DCC/HiZ, raster/binning,
  shader variants, glthread, transforms, gradients, shadows, MSAA, stencil clear, finishes/barriers and 1x1 readback.
  Full readback each frame hid it by stalling. Forced high GPU clocks still lost one frame (3989) in 64 runs (7a24015);
  this is unresolved, not evidence that a power setting fixes it. Parked; do not deep-dive during native rollout.
- Historical branch cosmetic issue: wrong side margins for 2–3 frames after the Chapter 2 widen (43945–43947), independent
  of native mode. Delaying the widen moved it; BG3’s committed layer was exact. Not explained by map loading/tilemap upload.
  Keep separate from the uninitialised 3D framebuffer fix and report any recurrence.

## Current-worktree evidence (2026-11-06)

Configured/built this worktree in Release with local dependencies and at most four build jobs. The missing melonDS
checkout was populated from the pinned local submodule commit (7d8dea42), without network or main-checkout edits.
The sandbox exposes no `/dev/dri`; these are offscreen software-OpenGL checks, not a hardware-driver claim.
Git staging/commit is blocked: creating `port/.git/worktrees/port-wt-w3merge/index.lock` returns “Read-only file system”.
The worktree changes and `/home/niklas/dev/personal/SkyPC/work/w3merge/w3-port.patch` carry the port for the orchestrator.

- `python3 tests/eos_native_weather_smoke.py /tmp/w3merge/weather`: PASS, 9800 exact state/picture hashes, nine exact
  PNG pairs, identical census and unchanged save/profile. Activations: 5174 rain, then 5774 fog, 6374 sandstorm,
  6974 hail, 7574 cloudy, 8174 sunny, 8774 snow, 9374 clear. Native floor and independent sprites used under all eight;
  this supersedes W3’s historical tinted-actor fallback observation for this fixture on HEAD’s newer sprite code.
  Inspected all eight `supported/{5400-rain,...,9600-clear}.png`. Fog/sandstorm show a tint cutoff near x=608 of 640 in
  both modes; parked as a visual issue, not investigated here.
- `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy LP_NUM_THREADS=2 ctest --test-dir build -E
  'background_audio|ui_smoke|bug_report|native_presentation_report' -j2`: PASS, 25/25, including the adapted positive
  extended-palette/interleave checks. Full output: `/tmp/w3merge/ctest.log`.

- Transition captures: `python3 tests/eos_native_transitions_smoke.py /tmp/w3merge/transitions-serial --mode off`,
  then `--mode supported`, then `--mode check`: both captures complete 45000 hash rows; **check FAILS** with 18844
  picture-only differences, zero state differences. First: frame 20164 (Beach Cave Pit ground card), state
  `1ad4a1190d87b557`, off picture `f797da14800cf953`, supported `b2443e7fabc76f08`. Inspected the saved supported PNG
  `off/hashes.txt.differs-20164.png`; the reference-capture path works on real mismatches. No root-cause investigation.
  Ranges: 20164–20166, 20275–23736, 26836–27423, 27472–29763, 29835–41612, 43945–44188, 44212–44214, 44527–45000.
- **Frame 43945 still differs:** matching state `142ec6618ea22777`, off picture `400e77b00e735993`, supported
  `3c536158c3d9bf61`. Both `renderer-change.png` files were inspected: title-card/guild/company-logo imagery and corrupt
  right columns remain, with a visible horizontal difference between world modes. Porting the renderer redraw alone
  does not close this finding on current HEAD. Both `guild-picture.png` shots (44400) show a proper 4:3 close-up.
  Also inspected the corridor and boss shots. 29 of 354 normal paired PNGs differ; no exact-transition-pass claim.
- Independently checked the full transition census after the hash assertion failed: both 45001-row censuses are exact,
  room-band frames 10796, corridor-circle frames 4668 (first 5072, corridor shot 11600 witnessed), no hardware windows,
  HBlank DMA, BG mosaic or display captures. Save/profile hashes unchanged. Full counts/ranges and PNG differences:
  `/tmp/w3merge/transitions-serial/analysis.json`; failing gate output: `/tmp/w3merge/transitions-check.log`.
- Two earlier concurrent transition attempts ended externally with status 143, at frames 12546 and 5475, without crash
  diagnostics. The separate serial captures above finish normally. The long off-regression run was stopped at 9377 HEAD
  frames to leave one game process running; no full off-regression pass is claimed.
- Short off-mode validation: compared the first 9000 HEAD Beach Cave frames (`EOS_BEHAVIOURS_FROM=45001`, HUD off,
  4:3) with a fresh 9000-frame `df49752` baseline capture, using identical arguments otherwise: **zero state and picture
  differences**. `/tmp/w3merge/off43/beach/short-summary.json`. The default harness still covers Beach Cave 45000 +
  opening 64500; that full pair was not completed in this sandbox.

## Remaining rollout gates

1. Keep the transition gate's common-world/full-picture contract; the named renderer-change bug at 43945 remains open before full rollout acceptance.
2. Later-story ROM-weather floors and any scene using hardware masks/display capture/HBlank DMA, with inspected screenshots.
3. N3’s main-screen survey and state-only off gate are complete on HEAD; retain the full state/picture off-regression gate and deferred second-screen/day-care/job-board cases.
4. Accept native UI defaults only after the window/input coverage matrix passes. World defaults remain a separate scene decision.
5. HEAD already widens floors, actors and simple objects beyond OAM/map-ring limits. Retain per-effect fallback guards; broader scene/default rollout still needs coverage.
