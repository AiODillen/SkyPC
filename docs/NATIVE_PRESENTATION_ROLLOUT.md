# W3: integration and rollout

W3 is in progress. Native menus and world rendering remain independent, opt-in settings; their defaults are `off`.
The verified slice targets EU/OpenGL. F1 > Settings > Interface describes the supported classes and fallback limits.
F1 > Debug switches each class/layer (and everything at once: F4) back to the original live, for comparisons.
Do not remove existing width/visibility workarounds or enable defaults from this integration gate alone.

## Replay gate

With the local EU ROM and Beach Cave quicksave configured:

```sh
cmake --build build -j12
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
| Wide movement/combat, floor transitions, boss and ground | 45000 exact state/picture hashes with native UI/HUD enabled; W1/W2 retain town/cloud/shop evidence |
| Original 3D darkness over native floors/sprites | `python3 tests/eos_native_darkness_smoke.py /tmp/w3-darkness`; forced render flag/alpha, not a natural dark-floor fixture |
| Master brightness/fades on native UI/HUD | RGB coverage and completed-frame phase; natural black/white dungeon/ground comparison plus GL/RmlUi pixel tests |
| Weather palette effects and unsupported sprite formats | Whole-group original/committed-source fallback; natural weather fixture still required |
| Window masks, display capture and scanline changes | Retain original compositor and existing source guards; targeted fixtures still required |
| Interpolated presentation | Virtual 60/144 Hz report gate; physical refresh/device checks remain separate |
| Picture sheets/title | Proportional 4:3; ordinary supported world scenes can widen within existing caps |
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
python3 tests/eos_native_transitions_smoke.py /tmp/w3-transitions
```

The transition gate runs the existing Beach Cave quicksave script through frame 45001 with native UI/HUD enabled
in both world modes, at 640x360 / 21:9. It requires all 45000 RAM/clock/picture hashes to agree, four floors, boss exit
and ground, native dialogue/portrait, natural partial dungeon/ground fades and real floor/sprite substitution.
`EOS_PRESENTATION_TRACE=FILE` writes passive per-frame scene/HUD/window/brightness CSV; `EOS_PRESENTATION_SHOTS=DIR`
captures changing half/full brightness states. Every paired PNG must be exact and source save/profile hashes unchanged.
Artifacts include `summary.json`, each mode's `presentation.csv`, `hashes.txt`, `run.log` and `fades/*.png`.
Use a fresh output directory. `--mode off` and `--mode supported` capture separately; `--mode check` validates both
against their recorded input hashes. The default runs both sequentially. Do not run timing-sensitive audio checks alongside it.
Verified `/tmp/w3-deterministic-transitions`: all 45000 hashes and 352 paired PNGs exact; 657 partial-fade frames,
339 with native dialogue, 279 with HUD, 477 completed/live phase differences; full-black and partial black/white HUD
pixels checked. Source save/profile unchanged. The corresponding report gate reproduces its captured PNG exactly.

## Remaining rollout gates

1. Natural dark/weather scenes and masks/display capture/split-scanline effects, with inspected screenshots.
2. Expand N3's common-window coverage matrix and complete its default-off regression gate; keep deferred story cases explicit.
3. Accept native UI defaults only after the window/input coverage matrix passes. World defaults remain a separate scene decision.
4. Broader viewport limits require replacements for each protected floor/sprite/effect case; leave current caps until then.
