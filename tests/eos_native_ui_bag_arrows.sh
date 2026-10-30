#!/usr/bin/env bash
# Native page arrows on the 3-page bag: clicks native-list-next/prev through --ui-script. Usage (from port/): tests/eos_native_ui_bag_arrows.sh OUTDIR
# Trap: tests/eos_native_ui_bag_pages.txt also presses Right at 6400/6800, so keep the run short (7000 frames) and read the page from the title.
set -euo pipefail
out=$1; shift
args=()
for i in $(seq 2 19); do a=$((0x22A4164 + i*6)); for v in "0 1" "1 0" "2 1" "3 0" "4 109" "5 0"; do set -- $v; args+=(--poke-at-frame 6100 $(printf '0x%x' $((a+$1))) $2); done; done
EOS_SAVE=scenarios/eos-guild/start/game.sav bash tools/eos_smoke.sh tests/eos_native_ui_bag_pages.txt 7000 "$out" 100 --no-settings --scale 1 --mix-real-input --ui-script tests/eos_native_ui_bag_arrows_ui.txt --ui-shots "$out/ui" --set-at-frame 1 interface.native_ui=supported "${args[@]}"
