# Native UI glyph observation (N2, in progress)

Completed `DrawChar` calls now feed owned per-window glyph journals. These are observations of CPU tile-buffer writes,
not a complete semantic page, a Unicode string or proof of visibility. Original graphics retain ownership.
[Actual VRAM commits/indexed bitmaps](NATIVE_UI_TRANSFER.md) are now separate owned snapshots. Visibility, other raster
producer ownership, native palette/shadow/composition and selective suppression remain open.

## Interfaces and facts

- `native_ui_text.*`: `GlyphAtlas` copies 28-byte normal/small-font records from ROM-loaded guest RAM. Assets are
  keyed by copied contents, mode, height and shadow state, never a guest pointer. Immutable assets survive cache resets.
  Coverage is a 12x12 mask: little-endian 16-bit rows, LSB first; rows past the active height are zero.
- `GlyphAtom`: requested raw guest code, local pixel x/y, palette index, actual returned advance and shared const asset.
  The record's code can differ from the request (fallback/special mapping). Neither field claims Unicode semantics.
- `Window::text`: ordered completed glyph calls since the last observed reset, with `from_clear` and `unsupported`.
  Neither flag establishes complete producer coverage. Repeated/overlapping draws remain in drawing order.
- Bounds: 20 window slots, 2,048 atoms per journal, 4,096 cached assets, normal/small modes 0/1, height 1–12 and width
  at most 12. Invalid reads, modes, counts, records, missing stack colour or mismatched returned metrics fail closed;
  unsupported/overflow journals must retain original output. No guest helper calls, writes or control-code execution.

EU lookup follows `sub_02025C7C` at **0x02025F48**. Font state is **0x020B0620**, mode at +4, shadow enable at +0;
tables at **0x022A8394** hold record bases at +0/+4, count pointers +8/+12 and heights +16/+20.
Normal dictionaries are sorted 28-byte records. The F800 private-code indexing and 82BD special record are separate
paths; missing dictionary codes use the guest fallback record. Extended code E9 is verified in the English opening.
Modes 2/3 use the separately observed indexed-bitmap path described in NATIVE_UI_TRANSFER.md. Other locales remain unverified.

### Completion and resets

The recompiler supports `after` in hooks.txt. Signature: `void hook(NtrCpu*, const uint32_t entry_registers[16])`.
A generated host wrapper copies the 16 entry registers, runs the original emitted body, then calls the hook after a
normal host return. Returned registers/flags remain available. Nested calls have independent host-local argument copies;
conditional returns and completed tail calls share the exit. Abandoned/nonreturning calls do not produce completion.
Entry arrays are borrowed only during the callback; game extraction copies their values and never stores the pointer.

DrawChar **0x02026A50** completion supplies the real advance; its unchanged caller stack slot supplies the fifth colour
argument. Bounded host lookup copies the font record and cross-checks its advance against that returned value.
This does not substitute an independent host reveal timer or parse/execute the source dialogue string.

Reset coverage includes both **ClearWindow 0x02027E4C** and **clear-and-transfer 0x02027E10** (`sub_02027B1C`).
The latter is the ordinary dialogue reset path: omitting it retained “Welcome” over the next message (55 foreground
pixel mismatches at frame 4800). After both paths return, the empty journal binds to the actual live header.
NewWindow completion also binds its zeroed buffer to its returned slot. Existing before hooks revoke lifecycle/input
identity; delete/reuse/scene/session/diagnostic changes clear journals. A scene change can conservatively discard initial
observations; that incomplete window must remain original until a verified reset/rebuild.

## Trace, audit and evidence

`EOS_UI_GLYPH_TRACE=/tmp/glyphs.trace` enables extraction without the diagnostic overlay. Default gameplay has no font
reads/journaling. `interface.native_ui_debug` also enables journals in its snapshots. Both retain original rendering/input.
Trace lines are `P frame slot generation from_clear unsupported count reveal=N screen=N`, followed by a complete ordered
set of `G frame slot x y requested_hex colour advance mode height shadow record_hex`; `D frame slot` revokes a window.
Only changed journals are written. Files contain game data: keep traces/RAM/previews outside git.

From `port/`, prepend `EOS_UI_GLYPH_TRACE=/tmp/glyphs.trace` to the fresh opening smoke in HANDOFF; capture frame 4800,
17736 and 19560 with `--dump-ram-at-frame` and `--screenshot-at-frame`. Stop at 19801 with isolated data/read-only saves.

```sh
ctest --test-dir build -R '^(after_hook|native_ui|native_ui_text)$' --output-on-failure
python3 tools/native_ui_glyphs.py /tmp/glyphs.trace 4800 --slot 0 --ram /tmp/early.ram --out /tmp/early-glyphs.png
python3 tools/native_ui_glyphs.py /tmp/glyphs.trace 19560 --slot 1 --ram /tmp/pilot.ram
```

The tool compares foreground palette indices in the actual tiled window buffer, respecting clipping, draw order and tile
boundaries. Its PNG is a monochrome **local-buffer** preview, excluding shadows, window position/animation and all other
producers. Pillow is optional for PNG output; parsing/auditing uses the Python standard library.

Final evidence: `/tmp/skypc-n2-text/final-story/` (19801 frames, exit 0): 68 early-dialogue atoms / **701** matching pixels,
32 page-wait atoms / **314** pixels, 23 coloured-prompt atoms / **239** pixels, 7 Yes/No atoms / **72** pixels;
zero mismatches. Inspected original and foreground PNGs. Glyph journals stay identical throughout waits at
12820–12864 (45 frames), 12889–12948 (60), 12970–13059 (90), then advance at 12865/12949/13060.
The page wait at 17736 preserves its 32 atoms through 17920; the guest resumes at 17921 after A at 17900.
`audit.json` records these checks. Final observer gate preserves all 9000 N0 RAM/clock/picture hashes.

N1's 19801-frame F1/No-click fixture also passes unchanged: Down at 19598 and A at 19602; returned/after-click PNGs
inspected. All 20 ctest cases passed (audio separately). Baseline saves are unchanged; no dependency or asset added.

Tests include compiled emitted-C after-hook execution (conditional return, nested arguments, completed tail call),
synthetic font bits/metrics/modes/accent/private/fallback/bounds/cache lifetime and immutable/reset/overflow journals.
Next: use the now-verified VRAM commits and indexed assets to propagate complete per-window draw ownership through the
compact queue/cursor paths, including visibility and palette/composition. Native UI suppression remains disabled.
