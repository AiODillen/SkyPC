#!/usr/bin/env bash
# Developer-only EU smoke run. EOS_SAVE selects a checkpoint; otherwise start fresh. Saves are read-only.
set -euo pipefail
if (( $# < 3 )); then
    echo "usage: $0 INPUT_SCRIPT FRAMES OUTPUT_DIR [SHOT_STEP [GAME_ARGS...]]" >&2
    exit 2
fi
script=$(realpath "$1")
frames=$2
output=$(realpath -m "$3")
step=${4:-600}
if (( $# >= 4 )); then shift 4; else shift 3; fi
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
rom=${EOS_ROM:-"$root/../Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds"}
[[ $frames =~ ^[1-9][0-9]*$ && $step =~ ^[1-9][0-9]*$ ]] || exit 2
mkdir -p "$output"
if [[ -n ${EOS_SAVE:-} ]]; then
    save=$(realpath "$EOS_SAVE")
    [[ -f "$save" ]] || { echo "Missing checkpoint: $save" >&2; exit 2; }
else
    save="$output/fresh.sav"
    if [[ -e "$save" ]]; then
        echo "Expected nonexistent save: $save" >&2
        exit 2
    fi
fi
cd "$root"
# Screens side by side (top left, bottom right) by default, to see both. EOS_LAYOUT=default uses the player's layout.
layout_args=(--layout side --no-swap-screens)
[[ ${EOS_LAYOUT:-side} == default ]] && layout_args=()
# Wayland: a window rule on this app id gives smoke runs a fixed size (see docs/TESTING.md).
export SDL_APP_ID=${SDL_APP_ID:-skypc-smoke}
# Drawing is cheap except around the screenshots (docs/TESTING.md). EOS_PERF=1 adds --perf (full quality throughout).
perf_args=()
[[ -n ${EOS_PERF:-} ]] && perf_args=(--perf)
exec "${SKYPC_PORT_BUILD:-build}/game/skypc" "$rom" --input-script "$script" --save-file "$save" --read-only-save \
    --unpaced --exit-after-frames "$frames" --shots "$output" 3000 "$((frames - 1))" "$step" \
    "${layout_args[@]}" "${perf_args[@]}" "$@" > "$output/run.log" 2>&1
