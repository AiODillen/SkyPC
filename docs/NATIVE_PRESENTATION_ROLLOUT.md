# W3: integration and rollout

W3 is in progress. Native menus and world rendering remain independent, opt-in settings; their defaults are `off`.
The verified slice targets EU/OpenGL. F1 > Settings > Interface describes the supported classes and fallback limits.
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
source/capture/extracted saves and player settings must remain unchanged. The existing `bug_report` test retains
the incompatible-build and corrupt-memory rejection checks.

## Effects coverage

| Case | Evidence / current policy |
| --- | --- |
| Native floors/sprites with native menu and HUD | Report gate above; original compositor retains layer ordering |
| Wide movement/combat, floor transitions, ground clouds/shops | W1/W2 gates and recorded evidence in EOS_STATUS; broad combined coverage still open |
| Original 3D darkness over native floors/sprites | `python3 tests/eos_native_darkness_smoke.py /tmp/w3-darkness`; forced render flag/alpha, not a natural dark-floor fixture |
| Master brightness/fades on native UI | N3 opening evidence; a combined world/UI fade comparison remains open |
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

## Remaining rollout gates

1. Natural dark/weather scenes, masks/display capture and combined fade comparisons, with inspected screenshots.
2. Expand N3's common-window coverage matrix and complete its default-off regression gate; keep deferred story cases explicit.
3. Accept native UI defaults only after the window/input coverage matrix passes. World defaults remain a separate scene decision.
4. Broader viewport limits require replacements for each protected floor/sprite/effect case; leave current caps until then.
