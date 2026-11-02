# W2: native sprite descriptor and committed-group pilot

`graphics.native_world=off|shadow|supported` controls sprites together with W0/W1. The default remains off. Shadow
captures and checks without changing visible output; supported can replace complete, verified WAN groups inside the
existing sprite compositor. Native UI and HUD settings are independent.

## What is captured

Passive callbacks bracket `DisplayAnimationControlCurrentFrame` (EU 0x0201C660) and `AddWanFragmentToOam` (0x0201B770).
They own the selected 124-byte animation control, frame/direction, ordered ten-byte WAN fragments, sixteen-byte draw
parameters and optional OAM adjustments. The existing tile resolver's return is observed at 0x0201B694; no extra guest
helper is called. Signed fragment coordinates are reconstructed before the guest's screen checks and nine/eight-bit
packing, including anchors, depth, palette adjustments, priority, flips, affine flags and blend mode. Ground cameras are
observed in the existing camera callback; dungeon cameras come from the current dungeon allocation. Camera/anchor
provenance is diagnostic; the selected signed draw coordinates are authoritative for rendering.

The selected animation is never advanced by the host. Reads accept bounded main RAM and DTCM (where the game builds
its draw parameters). Scopes are separated by native guest execution context/CPU mode; scopes, groups, fragments and
OAM batches have explicit bounds. Attach and observation off/on transitions revoke ownership. No simulation/visibility distance,
PRNG, input, guest memory, aspect cap or generated game source is changed.

## Complete groups and commits

The journal compares reconstructed attributes against actual appended objects, follows the game's priority grouping,
then verifies the hardware OAM transfer and current attributes. Group eligibility requires its entire selected fragment
sequence through the WAN last-fragment marker, exactly one matching hardware witness per fragment and every fragment
present in the renderer's current list. One missing, duplicated, stale, unverified or unsupported fragment rejects the
whole group. Allocation addresses alone confer no ownership. Unsupported groups retain all their original fragments.

The runtime exposes a GPU-local, current-segment sprite source provider. Requests own the original atlas identity,
serial, engine, attributes, compiled slot mapping, affine matrices and immutable committed tile/palette snapshots.
Pending OBJ uploads are separate from the snapshots committed at `PrerenderSprites`: live RAM can already belong to
the next sprite segment. Native decoding uses those committed snapshots, not later RAM or a readback of original
sprite pixels. Four-bit and ordinary eight-bit indexed tiles support one/two-dimensional mapping and palette banks;
bounds and index-zero transparency are checked. The game already expands the WAN bytes into these committed assets,
so this pilot needs no second ROM WAN decompressor or new assets/dependency.

Native CPU decoding produces independent fragment images. A private GPU atlas copies unowned original cells and
uploads every fragment of each owned group. Signed native positions and the atlas are substituted for the current
sprite pass, with serial/engine/index validation; original config and GL state are restored afterward. The existing
compositor still owns ordering, BG priority/wall occlusion, flip/affine transforms, semitransparency, OBJ windows,
brightness, darkness, shadows, status icons and 3D effects. Original atlas and guest OAM are never overwritten; the original host config is restored after the pass.
The GL tests poison pixel buffers, strides, bindings, scissor and other state, then check both original and unowned
pixels, per-frame refresh, invalid patches and resource reinitialization.

## Boundaries and remaining W2 gate

This is the **committed-group pilot**, not the completion of the full W2 constraint-removal gate:

- Entirely culled actors, partially emitted groups, OAM overflow and groups removed by earlier game visibility checks
  keep the original. Their pre-cull fragment calls can be observed, but they do not acquire native ownership.
- Native coordinates are signed and synthetic tests cover x=-350/+400; existing world/aspect caps remain. Rendering
  actors beyond the existing cull/packing range still needs an independent native submission list, ordering witnesses
  and owned WAN bytes/palettes for fragments without committed allocations. Do not widen simulation to obtain them.
- OBJ windows, bitmap OBJ, mosaic, extended OBJ palettes, split sprite segments, unknown shapes and software/compute
  rendering keep the original. Affine and semitransparent supported indexed groups retain the original compositor's
  transform/blend metadata; unusual real-game effect fixtures remain an acceptance gap.
- No speedup claim: supported decoding and atlas copy/upload add work. Independent native submission and the missing
  edge/effect fixtures must pass before calling full W2 complete or beginning the combined W3 rollout.

## Reproducible checks

```sh
cmake --build build -j12
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --test-dir build --output-on-failure
bash tests/eos_native_sprites_smoke.sh /tmp/w2-check
# Read-only 21:9 walking, floors and attacks, with original-atlas comparisons:
EOS_LAYOUT=default EOS_SAVE=scenarios/eos-beach-cave/start/game.sav \
  EOS_SPRITE_TRACE=1 EOS_SPRITE_SHADOW_DIR=/tmp/w2-wide/sprites \
  bash tools/eos_smoke.sh tests/eos_beach_cave_smoke.txt 14601 /tmp/w2-wide 2000 \
  --scale 1 --no-settings --aspect 21:9 --set-at-frame 1 graphics.native_world=supported \
  --screenshot-at-frame 8000 /tmp/w2-wide/floor.png --screenshot-at-frame 11550 /tmp/w2-wide/attack.png
```

`EOS_SPRITE_TRACE=1` reports journal/capture counts and substitution; `EOS_SPRITE_DESCRIPTOR_TRACE=1` additionally logs
selected frame/direction/anchor/camera per group. `EOS_SPRITE_SHADOW_DIR=DIR` enables passive capture even in off mode
and compares sampled native fragments to the original GPU atlas's exact consumed six-bit RGB/full-alpha payload.
Reports include raw byte differences separately. Native/original/diff PNGs stay in that local directory. Production
supported rendering has no diagnostic GPU readback. The smoke script's off baseline has no sprite observer enabled.
The script checks 6,400 identical RAM/clock and composited-picture hashes per mode, identical screenshots, multi-fragment
comparisons, off/on transitions, no descriptor mismatches and an unchanged read-only quicksave.

Start the remaining work in `native_sprites.*`, `native_sprites_bridge.cpp` and `ntr/sprite_layer.hpp`; do not remove
whole-group/commit checks just to draw a missing fragment. Evidence for this pilot is recorded in EOS_STATUS.md.
