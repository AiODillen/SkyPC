# Two-screen scene survey (EU, testing only)

`EOS_SCREEN_SURVEY=FILE` enables a passive frame-end inventory; unset means a cached
boolean gate, with no survey allocation, memory scan, readback or file access.
`EOS_SCREEN_SURVEY_SHOTS=DIR` also saves a 512×192 PNG at each run's **first** frame
(physical top left, bottom right). All outputs belong outside the repository.

```sh
export SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy
# Native UI/world off (the --no-settings defaults); original DS pictures, read-only save.
EOS_SCREEN_SURVEY=/tmp/survey/opening.csv EOS_SCREEN_SURVEY_SHOTS=/tmp/survey/opening/shots \
  bash tools/eos_smoke.sh tests/eos_opening_smoke.txt 64501 /tmp/survey/opening 1500 \
  --no-settings --scale 1 --window-size 512x192 --renderer software --no-interpolate --no-display-rate
# Same command with EOS_SAVE=scenarios/eos-beach-cave/start/game.sav,
# tests/eos_beach_cave_smoke.txt, 45001; or scenarios/eos-guild/start/game.sav,
# tests/eos_resume_smoke.txt, 9001. Use a different output directory each time.
python3 tools/screen_survey.py /tmp/survey/*.csv -o /tmp/survey/scenes.md
```

The helper passes the EU ROM and `--read-only-save`. Direct invocations also need the
ROM, `--no-settings`, a disposable save path and `--read-only-save`. Both software and
OpenGL renderers work. Software avoids GPU readback and keeps shots at DS resolution.
The survey only reads `Runtime::peek*`, completed images and the existing passive
window/text model; it never calls guest functions or changes guest memory/registers.

Later chapters (no save needed past the town): `tools/eos_story_survey.sh ROUTINE OUT` starts a story routine (e.g.
`EVENT_M12_01`; names in HANDOFF "Scene jump") from `scenarios/eos-town`, presses A and writes the same outputs.

## Content and CSV rule

Uniform RGB output, including any solid colour or a full fade, is **blank** even if
invisible window allocations remain. Otherwise, a screen with a uniform central
224×160 rectangle and no game window or on-screen OBJ is **backdrop-only**: decoration
confined to the outer 16 pixels does not count. Everything else is content. Detailed
still pictures count: a static sunset or story illustration can matter to the layout.
This deliberately conservative spatial rule needs no future frames or timing cutoff.

A row is one maximal consecutive run with content on both screens **and the same
scene key**. Frame numbers are one-based and inclusive; even a one-frame gap splits
a run. Shutdown flushes an unfinished run. Each screen lists the union of enabled BG
layers, whether BG0 was enabled as 3D, the min/max on-screen enabled OAM entries, and
the union of windows (slot, update function, kind, pixel rectangle, glyph journal
present yes/no). The same allocation can appear with both text=no and text=yes as
printing begins. `ControlsChart` names EU UpdateControlsMenu explicitly.

`single_screen` records physical top/bottom with inclusive frame subranges. It
predicts Single layout using the supplied swap/auto settings and a shadow of the
presenter's six-frame, three-sample black-screen debounce. **The smoke helper forces
`--no-swap-screens`**, so its prediction prefers top; the application's factory
single-screen preference is bottom. Pass `--swap-screens` after the helper arguments
to survey that preference. Shots always keep top on the left regardless of preference.

## Stable scene key and sources

No heap address, frame number, window generation, opcode PC, RNG or save-slot ID is
part of the key. Keys are EU/ROM-specific. Sources below are from local
`ref/pmdsky-debug/symbols/{arm9,overlay11,overlay13,overlay29}.yml`; unnamed fields
were checked against the matching `pmd-sky` assembly and EU ELF symbols.

| Field | Source (EU address and offsets) |
| --- | --- |
| `mode` | `GAME_MODE` byte, **0x020B088C** (normal/rescue/special-episode game mode). |
| `ov` | Runtime loaded-overlay IDs as a hex bitmask (bit N = overlay N), not code addresses. |
| `main` | Derived from overlay IDs: 29 dungeon, 13 with a live PERSONALITY_TEST_PTR questionnaire, 1 top menu, 11 ground, else other. Overlay 13 can remain loaded after the quiz; a null pointer means ground. Title art is a ground script/map. |
| `level` | Loaded script station level: `ov11_02324F74` (NA label), **0x02325AB4 +6**, signed halfword. Loader `ov11_022E544C` = **0x022E5D8C** sets it. IDs index `EVENTS` **0x020A5BD8** (`script_level_id` EU enum); `LEVEL_LIST` is **0x020A4CEC**. |
| `map` | `GROUND_STATE_MAP` **0x02325800 +4** points to map state; signed halfword at state +0 is the displayed level ID (may differ from `level`). |
| `script` | `GROUND_STATE_PTRS` **0x02325834 +0** points to the main routine/controller (0x124 bytes). Accepted request at +0xF4: types 1/2 use common coroutine ID +0xF8 (`common_routine_id`/`C_ROUTINES`); types 3/4 use script level +0xFA; 5/6/9 also use bounded eight-byte filename +0xFC; 7 uses filename and +0x106, 8 uses IDs +0x106/+0x108. Unused stale bytes are excluded. EU `ov11_022F7188` = **0x022F7B28** queues a common ID; `ov11_022F766C` = **0x022F800C** accepts and dispatches requests. This root request is retained through waits/completion while actors finish; nested calls/PC are intentionally excluded. |
| two `bg` fields | `GROUND_STATE_MAP` **0x02325800 +0** and `GROUND_STATE_WEATHER` **0x0232580C +0** point to ground_bg; signed halfword +0x1BE is MAP_BG/bg_list ID (same field as `EOS_LOG_CAM`). Missing/invalid pointer gives -1. These are map/weather objects, not physical screen numbers. |
| `quiz` | While overlay 13 is loaded: `PERSONALITY_TEST_PTR` **0x0238D9E0**, state word +0x20. Separates quiz/aura/partner phases without depending on randomly selected questions. |
| `dungeon`, `floor` | While overlay 29 is loaded: `DUNGEON_PTR` **0x02354138**, bytes +0x748/+0x749 (`dungeon::id`, `floor`). |
| windows | `WINDOW_LIST` **0x022A921C**, 20 × 0xE0; +0 update function, +4..7 tile rect ×8, +8 engine/screen byte, +0xB6 allocation validity. Kinds/glyph journals use `native_ui_model`; byte 0 means engine A, not physical top. Physical mapping uses POWCNT1 **0x04000304** bit 15 (`engine_a_on_top`). |
| BG/OBJ | DISPCNT **0x04000000/0x04001000**, bits 8..11 BG enables, A bit 3 3D, bit 12 OBJ enable; OAM **0x07000000/0x07000400**, 128 entries/engine; disabled/offscreen entries excluded. |

## Limits and evidence

This is a candidate inventory, not a visibility proof: patterned/animated empty
backdrops, loading/fade fragments and covered windows can be false positives. BG
enables do not prove opaque pixels; OAM counts do not inspect sprite alpha or BG
occlusion. Text=yes means completed glyph calls, not a text OCR or visibility claim.
Use native rendering **off**: raw DS images omit host-rendered claimed windows when
native UI is supported. Live scene IDs/registers/windows can lead the completed
picture by one frame at transitions. The shadow Single choice approximates the
presenter's downsampled black probe; layout changes, skipped presents, wide edges or
refresh-rate interpolation can move its debounce boundary. Metadata uses the centre
256 DS pixels, not extra widescreen content. Unvisited chapters/windows remain unsurveyed.

Run results, inspected screenshots and passive-hash evidence: [SCREEN_SURVEY_RESULTS.md](SCREEN_SURVEY_RESULTS.md).
