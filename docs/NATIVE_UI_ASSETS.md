# Native UI assets (N2, in progress)

The portrait asset portion and [completed glyph journals/ROM font masks](NATIVE_UI_TEXT.md) are implemented.
[Actual VRAM commits and indexed bitmap assets](NATIVE_UI_TRANSFER.md) are implemented too. Visibility, palette/composition,
draw ownership and selective suppression remain open. Original game windows still own their graphics. N3 has not started.

## Portrait contract

`PortraitTable::resolve(species, expression, try_flip, allow_default)` returns an optional `PortraitKey`.
`rgba(key)` returns cached opaque 40x40 RGBA pixels or null. The one-argument `rgba(species)` remains available.
Resolved keys contain actual asset species/expression, dedicated ROM flipped-asset selection and hardware mirroring.
The UI image store, texture source and team-card decorator all carry this complete key. Layout is separate from image identity.
Normal expression/unflipped texture IDs retain the species number; the upper bits distinguish expression and flip variants.
Invalid source IDs, including trailing junk, are rejected by the texture loader.

EU `LoadPortrait` (0x0204DBF4; reference US assembly symbol at 0x0204D8BC) establishes these format/search facts:

- Each species row has 40 signed offsets: normal/flipped pairs for 20 expressions, indexed by `2 * expression`.
- Negative offsets mark absent assets and still supply absolute end boundaries for the preceding asset.
- Missing dedicated flipped art uses the normal asset with hardware mirroring. Dedicated flipped art is already oriented.
- Try the requested expression at species, species-600, etc. Only then try expression zero when `allow_default` permits it.
- A selected malformed asset fails decoding; it does not silently become a different expression.

The decoder bounds the pointer table by its first positive data offset, checks adjacent signed asset boundaries,
compressed length, AT4PX magic and exactly 800 decoded bytes. Unsupported/malformed tables and terminal entries without
an end boundary fail closed. Loading another file clears both successful and failed decode cache entries.
This is runtime extraction from the user's ROM; no game asset is checked in and no dependency was added.

Snapshots expose render-state expression/layout, `portrait_try_flip`, `portrait_has_flip`, hardware `portrait_flip`,
`portrait_allow_default`, state and `portrait_asset_candidate`. State 3 with no hide request is only a committed *candidate*;
it does not establish successful asset loading, visibility or draw ownership. Frame 38374 retains a valid mirrored
asset while no portrait is visible in the original picture; never turn a retained asset into a native visible window. Read the render parameters at contents +8,
not the pending request at +0x18. Never replace a complete window based on these fields alone.

## Checks and local reproduction

`portrait_variants` uses invented KAO/PX bytes for interleaving, signed boundaries, distinct flip assets, exact
mirrored pixels, inheritance/default ordering, invalid IDs/lengths, texture-key round trips and load/cache invalidation.
`portrait_table` additionally checks every resolvable expression/flip request in the local EU ROM:
**3,878 unique variants, 1,828 hardware mirrors, 111 dedicated flipped assets, zero failures**.
The normal-expression search returns 1,153 species portraits, including inherited assets.
`native_ui` verifies immutable render/request metadata and hidden/uncommitted portrait state.

From `port/`:

```sh
ctest --test-dir build -R '^(portrait_variants|portrait_table|native_ui)$' --output-on-failure
rom="../Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds"
label=/tmp/skypc-n2-story
mkdir -p "$label"
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy LP_NUM_THREADS=2 \
  build/game/skypc "$rom" --no-settings --data-dir "$label/data" \
  --save-file "$label/fresh.sav" --read-only-save --input-script tests/eos_opening_smoke.txt \
  --renderer software --unpaced --scale 1 --window-size 640x480 --exit-after-frames 45301 \
  --dump-ram-at-frame 19560 "$label/pilot.ram" \
  --dump-ram-at-frame 38374 "$label/flipped.ram" \
  --dump-ram-at-frame 45280 "$label/expression.ram" \
  --screenshot-at-frame 19560 "$label/pilot.png" \
  --screenshot-at-frame 38374 "$label/flipped.png" \
  --screenshot-at-frame 45280 "$label/expression.png"
build/tests/test_portrait_table "$rom" "$label/variants.ppm" \
  "$label/pilot.ram" "$label/flipped.ram" "$label/expression.ram"
```

The optional PPM is a contact sheet of species 1/25, expressions 0–19, requested flip off/on; absent images are dark.
Optional RAM inputs verify the resolved flips and all RGB pixels against the actual guest-loaded palette/AT4PX buffer
at PortraitBox contents +0x30. This checks the live asset choice independently of the source string/request parameters.
RAM, extracted assets and pictures must stay outside git. Current evidence is under `/tmp/skypc-n2/`.

Next: committed text/glyph observation and font/icon metrics, then complete queue/cursor/content/portrait ownership.
Use NATIVE_UI_INVENTORY.md's EU producers and NATIVE_UI_FOUNDATION.md's lifecycle/input contracts. Keep original output
until the complete window has verified assets and ownership; unknown drawing remains a whole-window fallback.
