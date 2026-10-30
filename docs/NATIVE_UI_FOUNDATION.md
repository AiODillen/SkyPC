# Native UI foundation (N1)

N1 adds an opt-in diagnostic/input foundation. Original game graphics still own every window.
N2 implements committed text/glyphs, assets and selective suppression; N3 implements the native visual slice.
N2 portrait assets/flip metadata and completed glyph journals/font masks are now implemented; see
[asset contract/checks](NATIVE_UI_ASSETS.md), [glyph API/checks](NATIVE_UI_TEXT.md) and
[VRAM commits/indexed bitmap checks](NATIVE_UI_TRANSFER.md).
See NATIVE_UI_INVENTORY.md for EU source facts and fixtures.

## Interfaces and lifetime

`game/src/native_ui_model.hpp` defines the shared internal interfaces:

- `Key`: session, scene epoch, allocation/activation generation, engine and slot.
- `Window`: kind, DS pixel bounds, priority, state/page/selection, owned menu rows, portrait/reveal metadata,
  original graphics ownership and an explicit fallback reason. No guest pointer or RmlUi element escapes extraction.
- `Row`: copied ASCII label, stored guest result value, enabled state and identity. Results are observed, never written.
- `Snapshot`: owned const publication with an emulated frame number. `target()` rejects ambiguous/nested/unknown menus.
- `Action`: copied target key, page, row index and row identity; no direct guest operation.
- `Router`: bounded ordinary Up/Down/A pulses separated by neutral frames; revalidates the target and selection each frame.

`native_ui_bridge.cpp` alone binds extraction to Runtime::peek* on the game thread. Snapshots publish at `show_frame`
after guest updates and before host input sampling. Both engine IDs are included, independent of physical-screen swap
and presenter layout. Bounds are DS pixels; diagnostic panel bounds are host pixels. Priority is observed; complete
render order/provenance is still N2 work. Dialogue metadata does not imply a safe visible text prefix.

Lifecycle before hooks cover NewWindow (first-free-slot rule), DeleteWindow and alternate deletion (EU 0x02028520),
ClearWindow, menu resumption (Simple/Parent/Advanced), and global window initialization (EU 0x0202716C;
memset of WINDOW_LIST at 0x02027188). Deletion/reallocation at an identical address between frame snapshots still
changes the key. Callback/contents changes detected during extraction also revoke identity. Overlay-set changes
advance the scene epoch; attach/detach, mode changes and checkpoint resume advance the session epoch.
Unknown allocation paths and custom classes remain unsupported. N2 must add explicit semantic text reset/commit state.

All reads are bounded to main RAM. Unknown encodings/tokens, malformed headers/pointers, unsupported pages/flags,
partial menus and ambiguous menus keep original input/graphics. Physical pointer capture is released on button-up
or an observed idle mouse, including a release lost while the window was unfocused. A failed header read cannot expose another menu below it.
N1 does not claim ownership of copied draw-queue descriptors, cursor sprites, portraits or text pixels.

## Diagnostic input scope

`interface.native_ui` = `off` (default) | `shadow` | `supported` (replaces the former boolean `native_ui_debug`). Any non-off mode runs
the N1 observer/input pilot. `shadow` also draws a native copy of the verified two-row SimpleMenu (Yes/No) **beside** the original
for comparison; `supported` draws it opaque **over** the original's rectangle (window + 8 DS px frame, `place_native_ui` in main.cpp).
Supported is a cover, not suppression: the guest still draws underneath and still owns input/results. Real hiding needs BG text-map
ownership (EU 02028758/02028AD4), still open. The setting participates in settings/report serialization. Enable it with
`--set-at-frame 1 interface.native_ui=shadow` (or `supported`) and `--no-settings` for isolated testing. The passive document lives
outside F1's modal stack. Its panel shows engine/slot/class/generation metadata and rows for the verified input pilot.
Closing application documents does not close this game diagnostic view. RML text insertion escapes copied labels.

Only an unambiguous two-row, single-page SimpleMenu in committed active state 4 is actionable. Flags must allow A,
normal navigation and visible selection. ASCII labels with no control tokens are bounded to 256 bytes per row.
The actual resolved input context is used: flags at contents +0x14 and option-state pointer at **+0xB0**,
verified against EU IsMenuOptionActive (0x02032768); config padding at +0x160 is not that pointer.
With option states present, only state 0 is considered enabled. Other classes/row counts/pages remain original.

Priority and input contract:

1. Application UI cancels queued/in-flight native actions. Closing F1 requires held input to release.
2. Diagnostic clicks carry the identity of the **displayed** snapshot. Current snapshot validation rejects stale targets.
   Physical mouse gestures over the panel are captured until release and cannot touch the game underneath.
   A resize/scene change cannot retarget an old click to an unseen current row. Other-window clicks are not claimed.
3. Existing keyboard/gamepad/touch input passes through; manual input cancels a pending native action.
4. Injection resolves before both recorders and Runtime::set_buttons. Only final DS input is recorded.
   Exclusive replay discards host actions and uses the recorded DS stream, including recorded touch/analog input.
   Checkpoint resume cancels all host actions; no DOM or original viewport is needed for replay.

Actions expire after 90 emulated frames / 16 pulses. The router never calls guest code or writes menu results.
Diagnostic mouse hover does not change guest selection; selection markers follow the guest.

## Reproduction and verification

From `port/`, use the EU ROM and existing dependencies. Keep outputs under /tmp and saves read-only.

```sh
label=/tmp/skypc-n1-pilot
mkdir -p "$label"
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy LP_NUM_THREADS=2 \
  build/game/skypc "../Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds" \
  --no-settings --data-dir "$label/data" --save-file "$label/fresh.sav" --read-only-save \
  --input-script tests/eos_native_ui_pilot.txt --mix-real-input \
  --ui-script tests/eos_native_ui_pilot_ui.txt --ui-shots "$label/shots" \
  --renderer software --scale 1 --window-size 640x480 --unpaced \
  --set-at-frame 1 interface.native_ui=shadow --exit-after-frames 19801 \
  --record-input "$label/recorded.txt" --frame-hash "$label/hashes.txt"
```

The fixture leaves the Yes/No confirmation to the diagnostic: a queued No click is intercepted by F1, then the
original Yes selection is checked after closing F1. A second No click sends Down then A and returns to partner selection.
`tests/test_native_ui.cpp` uses synthetic RAM/labels for immutable copies, same-address reuse, reset/overlay identity,
both engines, nested/disabled/paged menus, malformed pointers/reads/tokens, stale clicks, release/F1 priority,
manual-input arbitration and final-input recording. `settings` covers the opt-in default and saved round trip.

Final verification: 17/17 ctest; 19801-frame pilot capture and fresh replay both exit 0, all 19800 RAM/clock rows
match at different resolutions with diagnostics absent on replay (final hash 038a825ac9b54b36). Evidence is under
`/tmp/skypc-n1/{pilot-checked,replay}`; screenshots were inspected. More detail is in the newest EOS_STATUS section. Hardware controls, broader menu classes, localized
text, portrait asset variants and rendering ownership remain subsequent verification work.

Replay the recorded stream in a fresh process without the diagnostic view or UI script:

```sh
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy LP_NUM_THREADS=2 \
  build/game/skypc "../Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds" \
  --no-settings --data-dir "$label/replay-data" --save-file "$label/replay-fresh.sav" --read-only-save \
  --input-script "$label/recorded.txt" --renderer software --scale 1 --window-size 512x384 --unpaced \
  --exit-after-frames 19801 --frame-hash "$label/replay-hashes.txt"
```

Compare frame numbers and the second (RAM/clock) column of the two hash files. Picture hashes differ because the
viewport and diagnostic/application UI differ. Keep any initial `.wfc` profile alongside the save for non-fresh fixtures.

## SimpleMenu result protocol (traced 2026-10-30, EU)

Contents `+0x1A0` = a choice was made, `+0x1A1` = it was a cancel (set when the state leaves 4 → 5). `GetSimpleMenuResult`
(0x0202B870) returns `rows[selected]` value (row stride 0x104, value at +0x100) for a choice, or the **terminator row's value**
(row `count`, empty label) for a cancel. Snapshot fields: `has_result`, `cancelled`, `chosen_result`, `cancel_result`
(read in any state, bounded). Partner Yes/No: Yes=1, No=2, **cancel (B) = 2** (flag +0x1A1 set, same value as No); state 4→5 at the
frame of A/B, 7 one frame later. Trace with `EOS_UI_RESULT_TRACE=1`. Other menus have their own terminator values (seen 2,3,4).
