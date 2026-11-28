#!/usr/bin/env bash
# One survey run of the cutscene layout page (tools/scene_page/README.md) with the frozen binary in $W/bin: KIND NAME (KIND = opening|beach|guild|story).
# Writes $W/runs/NAME/{survey.csv,shots/,frames/ every 60 frames,run.log}. Read-only saves, offscreen, silent.
set -euo pipefail
kind=$1 name=$2
P=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd); W=${SCENE_PAGE_WORK:-$P/../work/survey}; out=$W/runs/$name
rom=${EOS_ROM:-"$P/../roms/Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds"}
rm -rf "$out"; mkdir -p "$out"
common=(--read-only-save --unpaced --layout side --no-swap-screens --no-settings --scale 1 --window-size 512x192
        --renderer software --no-interpolate --no-display-rate --set-at-frame 1 debug.show_original=true)
case $kind in
  opening) frames=64501; script=$P/tests/eos_opening_smoke.txt; save=$out/fresh.sav; extra=() ;;
  beach)   frames=45001; script=$P/tests/eos_beach_cave_smoke.txt; save=$P/scenarios/eos-beach-cave/start/game.sav; extra=() ;;
  guild)   frames=9001;  script=$P/tests/eos_resume_smoke.txt; save=$P/scenarios/eos-guild/start/game.sav; extra=() ;;
  story)   frames=45001; save=$P/scenarios/eos-town/start/game.sav; script=$out/input.txt
           { echo '# require cpu_speed=4 fast_loading=1'; echo '3100 press A 2'; echo '3400 press Start 2'; echo '3800 press A 2'
             for (( f = 4700; f < frames; f += 90 )); do echo "$f press A 2"
               (( f % 900 < 90 )) && echo "$(( f + 40 )) skipfloors"; (( f % 6000 < 90 )) && echo "$(( f + 60 )) levelup 10"; done; } > "$script"
           extra=(--acting-at-frame 3900 "common/$name") ;;
esac
cd "$P"
start=$(date +%s)
EOS_SCENE_TRACE=1 EOS_SCREEN_SURVEY="$out/survey.csv" EOS_SCREEN_SURVEY_SHOTS="$out/shots" \
SDL_AUDIO_DRIVER=dummy SDL_VIDEO_DRIVER=offscreen SDL_APP_ID=skypc-smoke \
"$W/bin/skypc" "$rom" --input-script "$script" --save-file "$save" --exit-after-frames "$frames" \
    --shots "$out/frames" 60 "$((frames - 1))" 60 "${common[@]}" "${extra[@]}" > "$out/run.log" 2>&1 || echo "exit=$?" >> "$out/run.log"
echo "$name done in $(( $(date +%s) - start ))s, $(ls "$out/shots" 2>/dev/null | wc -l) scene shots"
