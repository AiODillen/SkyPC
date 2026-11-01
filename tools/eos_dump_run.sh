#!/usr/bin/env bash
# Replay a local F1 bug dump to its checkpoint, then drive it headless with an input script (absolute frames, starting after
# the checkpoint) and take screenshots. Never writes a save. Developer-only; see docs/TESTING.md.
# usage: tools/eos_dump_run.sh DUMP_DIR POST_SCRIPT OUTPUT_DIR END_FRAME [SHOT_STEP [GAME_ARGS...]]
# Example (Treasure Town, Duskull Bank): tools/eos_dump_run.sh ~/.local/share/SkyPC/ExplorersOfSky/reports/bug-20261031-025241-7893 \
#   tests/eos_town_bank_post.txt /tmp/skypc-bank 10100 100
# Env passes through (EOS_UI_VANISH_TRACE=1, EOS_UI_GLYPH_TRACE=file, ...). Check run.log for "memory/clock MATCH".
set -euo pipefail
if (( $# < 4 )); then
    echo "usage: $0 DUMP_DIR POST_SCRIPT OUTPUT_DIR END_FRAME [SHOT_STEP [GAME_ARGS...]]" >&2
    exit 2
fi
dump=$(realpath "$1"); post=$(realpath "$2"); output=$(realpath -m "$3"); end=$4; step=${5:-100}
if (( $# >= 5 )); then shift 5; else shift 4; fi
[[ -f "$dump/state.sky" ]] || { echo "Missing $dump/state.sky" >&2; exit 2; }
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
rom=${EOS_ROM:-"$root/../Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds"}
checkpoint=$(awk 'NR==3{print $2}' "$dump/state.sky")
mkdir -p "$output"
cd "$root"
# Dumps without behaviours.txt (before 2026-11-01) were recorded with the ground behaviours on from boot.
[[ -f "$dump/behaviours.txt" ]] || export EOS_REPLAY_NEW=${EOS_REPLAY_NEW:-1}
export EOS_RESTORE_AUTORESUME=1 EOS_POST_SCRIPT="$post"
export SDL_VIDEO_DRIVER=${SDL_VIDEO_DRIVER:-offscreen} LP_NUM_THREADS=${LP_NUM_THREADS:-2}
exec build/game/skypc "$rom" --load-bug-state "$dump/state.sky" --ignore-bug-state-version --unpaced --mix-real-input --no-settings \
    --window-size 1280x720 --set-at-frame "$((checkpoint + 2))" display.controls_overlay=false \
    --shots "$output" "$((checkpoint + 3))" "$end" "$step" --exit-after-frames "$((end + 1))" "$@" > "$output/run.log" 2>&1
