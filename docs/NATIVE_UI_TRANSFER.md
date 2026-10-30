# Native UI transfer and indexed bitmap observation (N2)

N2 now distinguishes completed CPU drawing from an actual completed VRAM copy. Indexed bitmap assets and mixed
glyph/bitmap ordering are also observed. Original rendering/input remain authoritative; no suppression is enabled.

## Transfer contract

- `Window::text` remains the pending CPU-side journal. `Window::transferred` owns the last accepted `RasterCommit`:
  serial, engine, dimensions, copied journal and complete 8bpp tile bytes, including shadows and other raster producers.
- `Window::raster_current` means those exact bytes, engine, dimensions and destination still match mapped VRAM at the
  frame boundary. It does **not** establish visibility, palette/composition, semantic page ownership or producer coverage.
- CPU-only clears revoke input identity and reset the pending journal, retaining the previous VRAM commit. A subsequent
  full transfer publishes the next immutable commit. Delete/reuse, changed contents/callback, scene/session resets discard it.
- Partial/ambiguous copies, malformed metadata, bad reads or RAM/VRAM disagreement revoke the previous full-image claim.
  Later unobserved writes/remapping are detected by the frame-boundary comparison; unknown drawing still stays original.

EU `UpdateWindow` **0x02027DE4** only fills header +0x24/+0x28/+0x2C (source/destination/length). The consumer is
`sub_02028A64` **0x02028D58** with a nonzero argument. Its actual copy calls **Memcpy32 0x0200330C**, returning to
**0x02028F8C**, then advances the source/destination and clears length. The passive after hook accepts only that return PC,
matches exactly one live pending window, and copies/checks the source and mapped VRAM **before** the header advances.
It never calls a guest helper or changes registers, guest memory, copy scheduling or emulated cycles.

Accepted copies must cover the exact allocated tile buffer: 1–32 columns/rows, at most 65,536 bytes; bounded main-RAM
source, correct engine-A (06000000–0607FFFF) or engine-B (06200000–0621FFFF) BG destination and matching allocation length.
No guest address escapes through the immutable commit API. The frame comparison also guards against a changed destination.

## Indexed assets and stack arguments

The bitmap producer is EU **0x02026E00** (`sub_02026B1C`); the guest mapper **0x02026F4C** (`sub_02026C68`) already selects
the actual index. Observe that producer's completed result instead of interpreting/executing text controls again.
Font modes 2/3 delegate DrawChar to this path; the outer completion is not recorded twice.

`IconAtlas` copies the ROM-loaded four-byte directory (width, height, signed offset) and linear palette-index pixels from
the table pointed to by EU font state +8. Directory extent, signed offsets, reads, 1–64 pixel dimensions, returned advance
and clipping are bounded/checked; unsupported/clipped requests keep the journal unsupported. Assets are content-keyed,
immutable and limited to 512 entries. Glyph and bitmap atoms carry common ordinals to preserve mixed draw order.
Bitmap index zero is a real CPU-buffer write, not an instruction to skip an underlying glyph. Palette-to-RGBA conversion
and hardware transparency/brightness remain composition work; the stored indices alone do not establish native colours.

Dungeon glyph drawing uses cooperative **DTCM stacks**. The fifth DrawChar colour argument now accepts aligned main RAM
or EU DTCM **027E0000–027E3FFF** through a separate bounded reader. Font records/contents still use main-RAM-only reads.
Missing this previously dropped dungeon glyphs and marked otherwise valid move windows unsupported. The corrected move
tooltip/list contain 30/59 glyphs plus 3/6 bitmaps, with zero audited pixel mismatches.

## Trace and independent audits

`EOS_UI_GLYPH_TRACE` retains P/G CPU records and adds I bitmap records. G/I include an ordinal. C identifies the last
VRAM commit (serial, dimensions, engine, current flag, full tile FNV-1a hash, journal counts/reset/support flags); J/B contain
its owned glyph/bitmap atoms. Zero C serial revokes a commit; D revokes the window. Bounded U records diagnose unsupported
glyph requests, including stack/mode metadata. Trace data belongs outside git.

`tools/native_ui_glyphs.py --committed` selects C/J/B, independent of newer P/G/I journals. `--vram` checks raw tile hashes
and observed palette-index writes against a separate dump; `--ram` supplies matching window headers. RAM debug dumps now
also write `.subbgvram` (engine B's 128 KiB); existing `.bgvram` remains engine A's first 64 KiB. Example from `port/`:

```sh
python3 tools/native_ui_glyphs.py /tmp/ui.trace 3510 --committed --slot 2 \
  --ram /tmp/controls.ram --vram /tmp/controls.ram.subbgvram --vram-base 0x06200000 --out /tmp/controls-mask.png
python3 tools/native_ui_glyphs.py /tmp/ui.trace 6600 --committed --slot 2 \
  --ram /tmp/moves.ram --vram /tmp/moves.ram.bgvram
python3 tests/test_native_ui_glyphs.py
```

Use the fresh opening replay for 5201 frames, with side-by-side layout and RAM/PNG captures at **3510** for the B-engine
controls (created at 3506). Use the Beach Cave `eos_ui_dungeon_inventory.txt` replay for 11201 frames, capturing 6600/7800.
Keep settings/data isolated and saves read-only. The PNG tool previews write coverage in local-buffer coordinates; it does
not reproduce palette colours, shadows, engine brightness, positioning or animation.

Evidence under `/tmp/skypc-n2-transfer/`: `audit.json` checks **7,122** observed writes and full tile hashes across **98,816**
bytes in eight window snapshots. B-engine controls: 112 glyphs/eight distinct bitmaps, 35,840 bytes, 2,291 writes match.
Dungeon tooltip/list/page 2: 807/1,346/1,352 writes match; normal dialogue/page wait/pilot Yes-No also match. Both engine
screenshots and previews inspected. Fresh story 19801, dungeon 11201, both-engine probe 5201 all exit 0.
Final gate: all **9000** N0 RAM/clock and picture hash rows match; baseline saves unchanged. Full 19-case run excluding
audio, final affected C++ reruns and separate audio pass: all 20 ctest cases have passed. Two Python synthetic tests cover
pending-vs-committed selection, mixed zero writes, tile boundaries, full-hash mutation, deletion, malformed and legacy traces.

Copied descriptor/cursor provenance is now implemented: see [NATIVE_UI_DRAW.md](NATIVE_UI_DRAW.md). Next: bind BG
text-map placement/order and OBJ tile/palette pixels, then verify visibility and palette/composition on the pilot.
Retain whole-window fallback until every owned draw producer is known.
