#!/usr/bin/env bash
# Developer-only EU two-screen survey of one story routine (docs/SCREEN_SURVEY.md "Later chapters").
# Starts common routine ROUTINE (e.g. EVENT_M05_01_02) in place of Continue's EVENT_DIVIDE from a ground save, presses A
# every 90 frames (cheats: skipfloors every 900, levelup 10 every 6000 in dungeons) and writes OUT/survey.csv, OUT/shots
# (each run's first frame), OUT/frames (every 600 frames) and OUT/run.log (EOS_SCENE_TRACE). Silent, offscreen, read-only.
# Usage: tools/eos_story_survey.sh ROUTINE OUT [FRAMES]   (save: EOS_SAVE, default scenarios/eos-town/start/game.sav)
set -euo pipefail
(( $# >= 2 )) || { echo "usage: $0 ROUTINE OUT [FRAMES]" >&2; exit 2; }
routine=$1
out=$(realpath -m "$2")
frames=${3:-45001}
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
rom=${EOS_ROM:-"$root/../Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds"}
save=$(realpath "${EOS_SAVE:-$root/scenarios/eos-town/start/game.sav}")
mkdir -p "$out"
{
    echo '# require cpu_speed=4 fast_loading=1'
    echo '3100 press A 2'
    echo '3400 press Start 2'
    echo '3800 press A 2'
    for (( f = 4700; f < frames; f += 90 )); do
        echo "$f press A 2"
        (( f % 900 < 90 )) && echo "$(( f + 40 )) skipfloors"
        (( f % 6000 < 90 )) && echo "$(( f + 60 )) levelup 10"
    done
} > "$out/input.txt"
cd "$root"
EOS_SCENE_TRACE=1 EOS_SCREEN_SURVEY="$out/survey.csv" EOS_SCREEN_SURVEY_SHOTS="$out/shots" \
SDL_AUDIO_DRIVER=dummy SDL_VIDEO_DRIVER=offscreen SDL_APP_ID=skypc-smoke \
exec build/game/skypc "$rom" --input-script "$out/input.txt" --save-file "$save" --read-only-save --unpaced \
    --exit-after-frames "$frames" --shots "$out/frames" 4800 "$((frames - 1))" 600 --layout side --no-swap-screens \
    --no-settings --scale 1 --window-size 512x192 --renderer software --no-interpolate --no-display-rate \
    --set-at-frame 1 debug.show_original=true --acting-at-frame 3900 "common/$routine" > "$out/run.log" 2>&1
