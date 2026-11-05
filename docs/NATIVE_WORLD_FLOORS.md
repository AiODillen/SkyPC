# W1: guarded native floor, grid and ground sources

`graphics.native_world=off|shadow|supported` defaults to `off`. F1 > Settings > Interface > Native world selects it,
independently of menus and HUD. `shadow` retains the W0 dungeon comparison; `supported` supplies native source textures
inside melonDS's existing compositor. Existing aspect limits and fallback framing remain in force.

## Ownership and timing

`Runtime::set_bg_layer_provider` installs a runtime/GPU-owned, rendering-thread callback. `BgLayerRequest` owns the current
engine/layer metadata, render serial, segment bounds, format/bases and scanline coordinates. `BgLayerReplacement` must match
serial, engine, layer, dimensions and the six-bit-RGB/full-alpha encoding. A missing or invalid response keeps the original.
The provider runs after background rendering and before compositor GL setup. Its textures survive the current composition;
original source textures are never changed. Runtime destruction unregisters the callback for its own GPU only.

The EoS provider accepts complete, uniform-scroll, single-segment 512x256 text sources. It reads current committed tile
indices/palettes and validates every map cell sampled by the current viewport, including wide margins, against authoritative
descriptors. A pending commit, stale descriptor or missing coverage causes fallback. Each engine/layer has a separate owned
snapshot/model, projected-map content generation and renderer. Tile/palette/map content is checked before texture reuse;
a previous frame's texture is not taken as evidence of current content. Production draws have no diagnostic readback.

Composition still owns priorities, windows, blending, brightness, capture, darkness, sprites and 3D. Native sources enter at
`BGLayerTex[i]` binding, not as a floor painted over a final screen. Unknown effects keep their original source. GL state is
restored across native uploads/draws, including poisoned pixel buffers and texture/sampler state.

## Authoritative descriptors

`native_world_scene.*` observes only existing safe game rendering callbacks. It performs RAM reads and owned host writes;
it does not invoke extra guest helpers, write guest memory, advance the PRNG, widen simulation or change AI visibility.

- **Dungeon floor:** `floor_begin` snapshots all 56x32 world tiles, nine entries per tile, plus the game's out-of-bounds tile.
  A passive selector uses map terrain, exploration/hallucination flags, trap/stair state and bazaar state. `floor_verify`
  checks its selected address against the actual resolver calls already made by `draw_floor`; disagreement invalidates that
  snapshot and logs `world resolver MISMATCH`. The default tile global is a **pointer**. The full map is independent of the
  64x32 hardware ring buffer. At composition it is projected into the current source coordinates and checked against commits.
- **Grid:** the existing `entry_set` decisions (including guest standability/visibility checks) are copied as nine-entry sets
  keyed by world tile before ring-buffer writes. Clear/hide has an explicit descriptor. Unevaluated cells have no ownership:
  they cause fallback if sampled. No visibility helpers are called for unseen cells merely to fill a native map. Thus the
  grid journal has world coordinates but intentionally does not assert complete visibility coverage of the entire floor.
- **Ground:** `draw_map_window` snapshots all loaded chunk-map entries and their nine-entry tile sets, per persistent
  bg_screen identity and engine/layer. Projection preserves each map_render's origin, wrapping and the existing mirrored-edge
  policy. Picture strips/excluded layers are filtered by the established ground-layer identity mask. Unknown vertical edge
  data or unprepared source columns cause fallback. Palette/tile animation is read from the current committed source assets.

Descriptor state resets on attach and supported-mode transitions. Floor allocation/id/floor identity is checked before use;
ground requires overlay 11 and its own engine/layer ownership. Entry equality checks are still required after identity checks.
Descriptors may contain unseen map data, but only the original committed entries can pass the visible gate, and the original
visibility/darkness passes remain in charge.

## Wider than the hardware map (2026-11-05)

With native floors a dungeon picture may be wider than the 64-column ring holds (up to `kMaxNativeExtra`, 32:9). The provider then
returns an **unwrapped** replacement (`BgLayerReplacement::unwrapped`, `origin_x`): one strip from the picture's left to right edge
in source coordinates, sampled by the compositor without the 512-pixel wrap. Cells within the ring's reach are the committed ones;
past it they come from the whole-floor descriptors (grid: evaluated cells only, else blank). Without a replacement, map layers are
blank past `ffcc_ring_extra` rather than repeating. Segments of split frames are served when the layer's scroll is uniform within them.
Ground (2026-11-05, late): with native floors a ground map is as wide as 32:9 too. `project_ground` places the window's chunks as
`draw_map_window` would past the 64-column tilemap (mirrored edges/wrap as there); within the tilemap's reach every sampled cell
must still equal the commit. The last three captures per layer are kept (`kGroundHistory`) and the one matching the commit is used:
the window is often a draw ahead of the commit while the camera crosses a chunk (74 fallbacks in a Treasure Town walk before, 4 after;
the rest at scene changes, on blank screens). With the `edges` key the map past its left/right edge is its outer wall repeated, or a
4-chunk band mirrored back and forth where the edge does not repeat (`cfie::edge_column`, `edge_periods`), in the guest window and here.

## Fallback matrix

| Situation | Result |
|---|---|
| Dungeon floor with verified resolver/current commits | Native engine A BG3 source |
| Grid with evaluated visibility cells/current commits | Native engine A BG2 source |
| Loaded ground chunks with current identity/commits | Native source for the matching engine/layer |
| Scene/floor change, pending commit, stale/unknown cells | Original until descriptors and commits agree |
| Bitmap/affine/mosaic, split/scanline effects, other source sizes | Original |
| Engine B extended palette (no runtime palette reader) | Original |
| Ground pictures, unrelated layers, software/compute backend | Original |
| Sprites, windows, weather/darkness/effects composition | Existing original compositor passes |

`EOS_WORLD_TRACE=1` logs `SUBSTITUTE` and changed `FALLBACK` reasons. Commit mismatches during transitions are expected
fallback, not resolver mismatches. No fallback silently suppresses the original. Native world remains experimental/opt-in;
there is no speedup claim or global aspect-cap removal.

## Checks

```sh
cmake --build build -j12
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --test-dir build --output-on-failure
bash tests/eos_world_supported_smoke.sh /tmp/w1-check
# W0 comparison remains available:
bash tests/eos_world_shadow_smoke.sh /tmp/w0-check
# Wide grid / edges, compare off and supported captures:
EOS_WARP_OFFSET=-3,0 EOS_LAYOUT=default EOS_SAVE=scenarios/eos-beach-cave/start/game.sav \
  EOS_WORLD_TRACE=1 bash tools/eos_smoke.sh tests/eos_tile_grid_smoke.txt 6801 /tmp/w1-grid 400 \
  --scale 1 --no-settings --aspect 21:9 --set-at-frame 1 graphics.native_world=supported
# Stair transitions and off/on lifecycle, read-only save:
EOS_LAYOUT=default EOS_SAVE=scenarios/eos-beach-cave/start/game.sav EOS_WORLD_TRACE=1 \
  bash tools/eos_smoke.sh tests/eos_world_transitions.txt 10601 /tmp/w1-stairs 400 --scale 1 --no-settings \
  --aspect 16:9 --set-at-frame 1 graphics.native_world=supported \
  --set-at-frame 10000 graphics.native_world=off --set-at-frame 10200 graphics.native_world=supported
```

Synthetic checks cover resolver branches/bounds/bad pointers, floor identity/commit rejection, unknown grid coverage,
ground engine separation/mirrored chunks/excluded layers, provider identity/generation/encoding rejection, current native
pixels, GL-state isolation, content cache and resource reinitialization. Actual save/replay evidence is in EOS_STATUS.md.
No game data or new dependencies are included in this change.
