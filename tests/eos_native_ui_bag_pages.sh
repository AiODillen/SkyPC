#!/usr/bin/env bash
# Adds 18 apples (item 109) to the EU bag at frame 6100 (BAG_ITEMS 0x022A4164, 6-byte items: flags, held_by, quantity u16, id u16)
# so the Treasure Bag has 20 items = 3 pages. Usage (from port/): tests/eos_native_ui_bag_pages.sh OUTDIR [extra game args]
set -euo pipefail
out=$1; shift
args=()
for i in $(seq 2 19); do a=$((0x22A4164 + i*6)); for v in "0 1" "1 0" "2 1" "3 0" "4 109" "5 0"; do set -- $v; args+=(--poke-at-frame 6100 $(printf '0x%x' $((a+$1))) $2); done; done
EOS_SAVE=scenarios/eos-guild/start/game.sav bash tools/eos_smoke.sh tests/eos_native_ui_bag_pages.txt 7500 "$out" 100 --no-settings --scale 1 --set-at-frame 1 interface.native_ui=supported "${args[@]}"
