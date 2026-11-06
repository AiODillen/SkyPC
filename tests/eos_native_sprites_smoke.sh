#!/usr/bin/env bash
# Exact dungeon replay + live atlas audit; game data and artifacts stay local.
set -euo pipefail
out=$(realpath -m "${1:?output directory required}")
export SDL_VIDEO_DRIVER=${SDL_VIDEO_DRIVER:-offscreen} SDL_AUDIO_DRIVER=dummy LP_NUM_THREADS=2 EOS_LAYOUT=default
export EOS_SAVE=scenarios/eos-beach-cave/start/game.sav
mkdir -p "$out"
sha256sum "$EOS_SAVE" > "$out/save-before.sha256"
for mode in off shadow supported; do
    extra=(--set-at-frame 1 graphics.native_world=off)  # (native world is on by default)
    audit=()
    if [[ $mode != off ]]; then
        audit=("EOS_SPRITE_SHADOW_DIR=$out/$mode/sprites")
        extra=(--set-at-frame 1 "graphics.native_world=$mode" --set-at-frame 6100 graphics.native_world=off
               --set-at-frame 6250 "graphics.native_world=$mode")
    fi
    env EOS_SPRITE_TRACE=1 "${audit[@]}" bash tools/eos_smoke.sh \
        tests/eos_world_shadow_scroll.txt 6401 "$out/$mode" 6400 --scale 1 --no-settings \
        --set-at-frame 1 display.aspect=4:3 "${extra[@]}" --frame-hash "$out/$mode/hashes.txt" \
        --screenshot-at-frame 5500 "$out/$mode/game.png"
done
sha256sum --check "$out/save-before.sha256"
python3 tests/check_native_sprites.py "$out"
