# W2: native sprites before OAM constraints

`graphics.native_world=off|shadow|supported` controls sprites together with W0/W1; default off. Shadow observes and
checks without changing the picture. Supported draws eligible complete WAN groups with owned assets and dynamic native
geometry inside the existing OBJ compositor. Native UI/HUD settings remain independent.

## Authoritative inputs

Passive scopes bracket `DisplayAnimationControlCurrentFrame` (EU 0x0201C660) and `AddWanFragmentToOam` (0x0201B770).
They own the selected animation control, frame/direction, complete ordered ten-byte WAN fragment sequence, sixteen-byte
draw parameters and optional OAM adjustments. The existing tile resolver's return is observed at 0x0201B694; the existing
WAN lookup at 0x0201C484 supplies image-header bounds/identity. There are no additional guest calls. Signed positions,
anchors, depth, palettes, priority, flips, affine and blend flags are reconstructed before screen tests and coordinate
packing. Ground/dungeon cameras are passive provenance; selected draw coordinates drive the renderer.

The host never advances animations. Main RAM/DTCM reads and producer scopes are bounded, with scopes separated by guest
execution context/CPU mode. DTCM matters: the game builds its draw parameters on that stack. No simulation, visibility/AI
range, PRNG, guest memory, input, earlier caller decisions, aspect cap or generated game source is changed.

## Independent assets and groups

`native_sprites_wan.cpp` owns the selected WAN byte assemblies at the existing display callback, including literal/zero
runs and negative indices reusing the previous assembly. Each new assembly has its **own** starting tile; subtracting a
frame-wide base is incorrect. Header/control table and palette identity, image index/count, source pointers, terminators,
alignment, payload size, fragment coverage and palette rows are checked. Limits: 4,096 image entries, 1,024 assembly
records / 128 KiB per assembly, 128 fragments / 512 KiB per group and 16 MiB of captured WAN payload across the journal.
The game already decompresses/loads these files; no additional ROM decompressor, assets or dependency is needed.

Whole selected groups survive the game's culling and OAM-capacity returns, even with no emitted hardware objects.
Successful objects are checked against reconstructed attributes, followed through priority sorting and hardware copies.
The actual layout is **112 world slots + 16 cursor slots per engine**, not one 128-slot transfer. Each batch has its own
selected-group commit witness and hardware range. Missing/duplicate/stale witnesses or an unsupported fragment reject
its entire group. No group is split between original and native fragments.

The runtime request includes the renderer's full latched OAM snapshot, compiled slot mapping, affine matrices, source
serial/engine/viewport and immutable tile/palette snapshots. Pending OBJ uploads are separate from data committed at
`PrerenderSprites`; live RAM can already contain the next sprite segment. Latched OAM must agree with hardware/descriptor
commits. Existing emitted fragment pixels are checked against committed tile data before independent ownership; pending
assets keep the original. Captured WAN images supply fragments that have no OAM/VRAM allocation to sample.

## Palette ownership and timing

Captured WAN RGBA palettes can be used independently of DS palette-bank residency when the game's logical palette
controller proves no colour effect is active. Passive hooks observe completed palette refresh (0x0200A510) and upload
(0x0201B0A0). The supported policies are direct BGR555 conversion and the ordinary fade transform at full intensity.
Buffer/colour-pointer/VRAM identity and a bounded palette-list scan reject overlapping writers and unknown effects.

An upload completion records a minimum **later GPU palette-commit version**. Only a GPU snapshot at or after that version,
with the same current controller policy, admits owned palettes. Physical bank reuse by another actor does not change the
logical controller's policy. Ordinary emitted actors still wait for their palette witness; known OAM pressure and
unemitted groups can use independently owned colours without requiring their DS bank to remain resident. Per-fragment
palette overrides/tints that are not proved retain the original. This preserves fade timing rather than reading a future
palette from live RAM. Production rendering has no diagnostic GPU readback.

## Native submission and composition

`native_sprites_pass.cpp` prepares a private dynamic atlas/vertex buffer before any original object is skipped. Upload/
shader failure retains the original. It draws complete groups directly into the existing OBJ target and shared depth
buffer, with signed positions, flip/affine/double-size transforms, transparent pixels and semitransparency metadata.
There is no dependence on a hardware OAM slot or nine-bit position for native fragments. The bounded native pass supports
up to 4,096 fragments, subject to device texture limits; it is not capped at the DS's 112/128 objects.

Original objects keep their ranks. Native insertions use witnessed batch, priority-group and submission order between
those ranks. OBJ depth storage is D24 (formerly D16), so dense fractional native ranks stay distinct; original ranks/order
are unchanged. Original/unowned sprites and OBJ-window masks remain in the original pass. The same compositor still
owns BG priority/wall occlusion, windows, blending, master brightness, darkness, weather, shadows/status icons and 3D.
Guest OAM and original atlases are never written. Temporary original config, skip flags and changed GL state are restored.

The earlier committed-group atlas path remains useful for supported four/eight-bit indexed assets and palette effects
that cannot yet use independent WAN submission: it decodes the exact committed source and replaces **whole** groups in a
private copy of the original atlas. Unknown cases keep every original fragment.

## Dungeon sprites (2026-11-05)

Dungeon monsters are 8bpp OBJs with extended OBJ palettes. Their WAN data is 4bpp; the game expands it on upload (VRAM index =
WAN palette row * 16 + nibble, in the extended palette of the attribute's bank), so native decoding reads the 4bpp WAN bytes at half
the VRAM offset and colours from `SpriteAssets::ext_palette`. Owned palettes stay 4bpp-only. Requests for split-frame segments are
served (drawn under the segment's scissor); every dungeon frame is split.

## Explicit fallbacks

- Independent WAN submission accepts checked 1D indexed groups: 4bpp, and 8bpp expanded from 4bpp WAN data (dungeon monsters). Other supported indexed groups can use
  the committed-group atlas path. Bitmap/OBJ-window/mosaic/extended-palette/unknown-shape groups retain the original.
- Unknown/pending palette or tile state, unwitnessed affine matrices, invalid ownership, split sprite segments, upload/resource bounds and non-GL
  backends retain the original group or scene. Legacy `hud_edges` / non-100 `hud_scale` uses the committed path, preserving
  its existing HUD transforms. The native HUD's own size controls do not trigger that legacy fallback.
- Earlier game caller visibility decisions and current world/aspect caps remain. Native descriptors come from existing
  selected rendering callbacks; do not widen simulation or invoke visibility helpers to manufacture unseen actors.
  W3 owns the broader viewport/effects rollout; other OS/device/region coverage remains separate. No speedup claim.

## Checks

```sh
cmake --build build -j12
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --test-dir build --output-on-failure
bash tests/eos_native_sprites_smoke.sh /tmp/w2-check
EOS_LAYOUT=default EOS_SAVE=scenarios/eos-beach-cave/start/game.sav \
  EOS_SPRITE_TRACE=1 EOS_SPRITE_SHADOW_DIR=/tmp/w2-wide/sprites \
  bash tools/eos_smoke.sh tests/eos_beach_cave_smoke.txt 14601 /tmp/w2-wide 2000 \
  --scale 1 --no-settings --aspect 21:9 --set-at-frame 1 graphics.native_world=supported \
  --screenshot-at-frame 8000 /tmp/w2-wide/floor.png --screenshot-at-frame 11550 /tmp/w2-wide/attack.png
```

The smoke gate requires 6,400 identical RAM/clock/picture hashes per off/shadow/supported mode, identical PNGs, multi-fragment
comparisons, actual independent-pass use, off/on toggles and an unchanged quicksave. GL/model tests additionally render
150 actors / 151 fragments with no OAM slots, 150 distinct owned palettes sharing one DS bank, both beyond-packed edges,
atomic multi-fragment fallback, dense overlap ordering, flips, affine/double-size transforms, blend metadata and poisoned
GL state. Real floor/combat/town replay evidence is recorded in EOS_STATUS.md; game-derived artifacts stay outside git.

`EOS_SPRITE_TRACE=1`: journal/capture, independent submission, palette proof and substitution counts.
`EOS_SPRITE_DESCRIPTOR_TRACE=1`: selected frame/direction/anchor/camera per group.
`EOS_SPRITE_WAN_TRACE=1`: direct WAN/committed-asset checks (`PENDING` is a guarded transfer fallback, not ownership).
`EOS_SPRITE_SHADOW_DIR=DIR`: enables passive capture even in off mode, audits the original GPU atlas's exact consumed
six-bit RGB/full-alpha payload, reports raw-byte differences and writes local native/original/diff PNGs. The smoke's off
baseline has no sprite observer enabled. Normal supported play does not read back the GPU.
