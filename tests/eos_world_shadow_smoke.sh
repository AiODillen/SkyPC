#!/usr/bin/env bash
# W0 regression. From port/: bash tests/eos_world_shadow_smoke.sh /tmp/w0-check [--desktop]
# Original/shadow runs use the same read-only quicksave and input. Artifacts stay in OUT; no game data is committed.
set -euo pipefail
out=$(realpath -m "${1:?output directory required}")
export SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy LP_NUM_THREADS=2 EOS_LAYOUT=default
[[ ${2:-} == --desktop ]] && export SDL_VIDEO_DRIVER=wayland
export EOS_SAVE=scenarios/eos-beach-cave/start/game.sav
mkdir -p "$out"
sha256sum "$EOS_SAVE" > "$out/save-before.sha256"
bash tools/eos_smoke.sh tests/eos_world_shadow_scroll.txt 6401 "$out/original" 6400 --scale 1 --no-settings \
    --set-at-frame 1 display.aspect=4:3 --frame-hash "$out/original/hashes.txt" \
    --screenshot-at-frame 5500 "$out/original/game.png"
EOS_WORLD_SHADOW_DIR="$out/shadow/layers" EOS_WORLD_SHADOW_START=4800 EOS_WORLD_SHADOW_STEP=60 \
    bash tools/eos_smoke.sh tests/eos_world_shadow_scroll.txt 6401 "$out/shadow" 6400 --scale 1 --no-settings \
    --set-at-frame 1 display.aspect=4:3 --set-at-frame 1 graphics.native_world=shadow \
    --set-at-frame 6100 graphics.native_world=off --set-at-frame 6250 graphics.native_world=shadow \
    --frame-hash "$out/shadow/hashes.txt" --screenshot-at-frame 5500 "$out/shadow/game.png"
sha256sum --check "$out/save-before.sha256"
python3 tests/check_world_shadow.py "$out"
