# W0: native world shadow renderer and compositor contract

Completed 2026-11-02 for the EU dungeon-floor pilot. `graphics.native_world=off|shadow` is independent of native menus
and HUD settings, defaults off, and participates in the existing settings/report serialization. This document records W0;
W1 now adds guarded `supported` mode: see [NATIVE_WORLD_FLOORS.md](NATIVE_WORLD_FLOORS.md). Original rendering remains
authoritative and visible in both W0 modes.

## Implemented path

1. `third_party/patches/bg_layer_*.inc`, applied by `third_party/CMakeLists.txt`, passively record the GL renderer's
   pre-compositor layer texture, format, bases and per-scanline scroll. The probe has an explicit enable switch and GPU/thread
   ownership; it does not draw, filter layers, modify registers or change guest timing.
2. `Runtime::enable_bg_probe` / `bg_layer_view(engine,layer,BgLayerView&)` expose this generic evidence. No EoS address
   is in the runtime/melonDS interface. A texture is borrowed only at the current frame boundary, before the next frame or
   interpolated rendering; all captured metadata is copied. Unsupported backends return false.
3. `native_world_bridge.cpp` recognizes a live EoS dungeon (overlay 29), then independently reads committed engine A BG3
   tilemap, tile indices and palette data. It uses only passive runtime peeks: no extra guest helpers, replacement floor calls,
   guest writes or expanded simulation. The scene key includes dungeon allocation/id/floor, with resets on attach/overlay exit
   and off/shadow toggles. RAM/clock hashes around each capture/render must agree.
4. `native_world_model.*` owns the snapshot: row-major map cells, a 1024-tile index atlas and palette. Separate tile/map/palette
   generations compare actual content, rather than guest addresses. Map screen-block order, VRAM wrapping, flips, palette
   banks, index-zero transparency and ordinary/extended palettes are decoded here.
5. `native_world_renderer.*` renders two private GL targets: the complete source tile layer and a 256x192 scrolled view.
   Tile/map/palette textures upload only after their generation/epoch changes. Independent CPU rasterization and the original
   isolated BG texture are the two oracles. No native target is supplied to the visible presenter/compositor.

The renderer restores the program, VAO, draw/read FBO, viewport, polygon mode, colour mask, relevant enables, active texture,
texture/sampler bindings and pixel pack/unpack buffers/strides/skips/byte swapping. Timestamp queries do not replace a caller's
active elapsed-time query. Explicit shutdown runs while the GL context is alive.

## Exact layer format and comparison

melonDS's text BG texture is RGBA8 **encoding** a six-bit RGB payload. Its compositor consumes RGB with `byte >> 2`
(`2DCompositorFS.glsl`), and alpha selects transparency. The comparison checks those exact payload bits and full alpha;
it is not a floating-point tolerance. CPU colour decoding also preserves palette bit 15's extra green bit.

AMD and llvmpipe can differ by one in unused low RGB bits on synthetic palette colours. JSON therefore records raw RGBA8
byte mismatch counts/max delta separately, rather than hiding them. The actual Beach Cave fixture matches raw bytes too.
Synthetic GL tests prove that a changed consumed colour bit fails, while a changed padding bit passes the payload check and
is still reported as a byte difference. Native writes must never alter the original source texture.

Artifacts are `frame-N-{native,original,viewport,reference-viewport,diff}.png` and `comparison.jsonl`. Layer row zero means
game/map y=0, so these are not flipped like a final-window GL screenshot. Diff images show payload/alpha differences.
The layer images exclude actors, HUD, darkness, blending and other final composition; compare them with their layer reference,
not a screenshot of the complete game.

## Coverage and fallback

| Case | W0 result |
|---|---|
| Engine A BG3 text, 4bpp/8bpp, 256/512 dimensions, tile flips/banks, wrapped uniform scroll | Shadow comparison supported; actual EU pilot is 512x256 4bpp |
| Tile/palette changes, unchanged content, reused addresses after a scene/enable reset | Separate generations/cache invalidation; covered synthetically and by scroll/toggle replay |
| Affine/bitmap/mosaic, changing per-scanline scroll, split-frame configuration, missing original texture | Explicit SKIP; original continues |
| Non-dungeon scenes, wide runtime output | Pilot does not compare; wide output logs the 4:3 requirement |
| Software backend | No GL BG evidence; explicit SKIP, original continues |
| Weather/darkness/windows/sprites/blend/brightness/capture | Original renderer/compositor still handles them; W0 does not claim an effects or final-composition replacement |

The ring buffer is an observation source for W0 only. It is not a complete dungeon map and does not remove its coverage limit.
W1 must generate viewport-independent floor descriptors from the game map/tile resolver at an existing safe guest callback.

## Chosen visible-substitution contract for W1 (implemented separately)

Use **source-layer texture substitution**, inside `GLRenderer2D::RenderScreen`, at the `BGLayerTex[layer]` binding before
priority, window/mosaic, blend and brightness processing. Never paint a floor over the final DS screen or suppress a whole
unrelated engine/layer. Keep the original tile/grid/OBJ/3D/compositor paths available.

The proposed generic runtime provider request contains `{engine, layer, render_generation, segment_y0, segment_y1,
source_width, source_height, encoding, config}` and returns an optional `{texture, matching_generation, size, encoding}`.
It is called on the GL/emulation thread after current source assets are committed and before that segment is composited.
The provider consumes prepared owned descriptors and performs no guest calls. The runtime validates identity, generation,
dimensions and encoding; a missing/unsupported result retains the original texture for that segment.

W1 implements and tests this interface (NATIVE_WORLD_FLOORS.md). In particular, a post-frame W0 texture must **not** be blindly reused as the next
frame's current floor: updates/VRAM commits can occur between them. W1 must hand off descriptors at the guest floor-render
callback and match the current source/config generation before claiming ownership. Existing compositor transforms and
effects stay in charge; each newly supported effect needs its own replacement/fallback comparison gate.

## Reproduction and evidence

From `port/`, after building:

```sh
ctest --test-dir build -R '^(native_world|native_world_gl|settings)$' --output-on-failure
bash tests/eos_world_shadow_smoke.sh /tmp/w0-check             # headless offscreen
bash tests/eos_world_shadow_smoke.sh /tmp/w0-desktop --desktop  # physical Wayland/GPU
```

The smoke runner uses the read-only Beach Cave quicksave, 4:3 and `tests/eos_world_shadow_scroll.txt`; it compares original
and shadow runs through frame 6401, checks save SHA-256, all 6400 RAM/clock **and picture** hashes, and an RGB-exact visible PNG.
It also checks multiple scroll positions, exact layer/viewport payloads, cache hits and invalidation across off/shadow.
`EOS_WORLD_SHADOW_DIR`, `EOS_WORLD_SHADOW_START`, `EOS_WORLD_SHADOW_END`, `EOS_WORLD_SHADOW_STEP` control diagnostics;
default sampling is every 60 frames. With no output directory shadow still compares/logs, without saving art.

Evidence `/tmp/w0-hardware`: 24 matching samples, seven camera/scroll positions, epochs 2/4, raw-byte mismatch zero,
6400 identical state and picture hashes, PNG identical, checkpoint unchanged. Full ctest 23/23 passed. The GL isolation
test passed on AMD Radeon 740M and llvmpipe, including poisoned caller state, content caching and resource reinitialization.
`/tmp/w0-software-fallback` exits normally with an explicit SKIP. PNGs were visually inspected.

Radeon warm medians (first sample excluded; diagnostic sampling, **not a speedup claim**):

| Work | ms |
|---|---:|
| Capture/decode/content generations, CPU | 0.177 |
| Upload submission, CPU | 0.122 |
| Upload GPU timestamp interval | 0.002 |
| Two offscreen draw submissions, CPU | 0.005 |
| Two offscreen draws, GPU | 0.068 |
| Readback and reference-view preparation, CPU | 1.986 |
| Pixel/CPU-oracle verification, CPU | 6.133 |

Payload sizes: owned snapshot 79,512 bytes; GL texture payload 798,720 bytes; audit CPU buffers/temporary oracle peak
1,966,080 bytes. These exclude GL driver allocation overhead, PNG encoder internals and the fixed eight-record passive
probe table. Readback/verification and artifact I/O are diagnostic costs, not the production native-draw cost.
State-hash scans and PNG I/O are outside the stage timings above.
