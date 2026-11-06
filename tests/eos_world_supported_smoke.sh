#!/usr/bin/env bash
# Current-segment visible replacement gate. From port/: bash tests/eos_world_supported_smoke.sh /tmp/w1-check
set -euo pipefail
out=$(realpath -m "${1:?output directory required}")
export SDL_VIDEO_DRIVER=${SDL_VIDEO_DRIVER:-offscreen} SDL_AUDIO_DRIVER=dummy LP_NUM_THREADS=2 EOS_LAYOUT=default
export EOS_SAVE=scenarios/eos-beach-cave/start/game.sav
mkdir -p "$out"
sha256sum "$EOS_SAVE" > "$out/save-before.sha256"
for mode in original supported; do
    args=(--set-at-frame 1 graphics.native_world=off)  # (native world is on by default)
    if [[ $mode == supported ]]; then
        args=(--set-at-frame 1 graphics.native_world=supported --set-at-frame 6100 graphics.native_world=off
              --set-at-frame 6250 graphics.native_world=supported)
    fi
    EOS_WORLD_TRACE=1 bash tools/eos_smoke.sh tests/eos_world_shadow_scroll.txt 6401 "$out/$mode" 6400 \
        --scale 1 --no-settings --set-at-frame 1 display.aspect=4:3 "${args[@]}" \
        --frame-hash "$out/$mode/hashes.txt" --screenshot-at-frame 5500 "$out/$mode/game.png"
done
sha256sum --check "$out/save-before.sha256"
python3 tests/check_world_supported.py "$out"
