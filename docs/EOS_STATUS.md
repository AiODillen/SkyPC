# Explorers of Sky port status

Build: `cmake -S . -B build -DSDL_X11_XSCRNSAVER=OFF -DFFCC_ROM=<eu rom>`; `cmake --build build -j`; run
`build/game/ffcc <rom> --exit-after-frames 600 [--trace-calls] [--perf]` (binary still named ffcc, to be renamed).
`-DFFCC_TRACE_ENTRY=ON` adds a "last function entries" dump to fatal errors.

## Done
- ROM registered (C2SP, EU). Recompiler handles ARM9 + ITCM + 36 overlays: 12,250 functions, 553k instructions, 1 s.
- `tools/import_pmdsky.py` builds `game/config/eosEU/functions.txt` from the pmd-sky ELF (addresses/sizes/mode/names).
- Hooks: OS_SaveContext/LoadContext/InitContext (fibers), HardwareInterrupt -> ReturnFromInterrupt (IRQ).
- Boots on melonDS runtime, runs ~213 frames (4x CPU, GL renderer).

## Blocker (frame 213, overlay 11 loading)
`ov11_022E2A78` (EU 022e33b8) ends with `pop {..., pc}` returning to 022ddb74, which differs from the entry LR
(022e4c64), so the runtime treats it as a jump, finds no function at 022ddb74 (a mid-function return point in
FuncThatCallsRunNextOpcode) and falls into the interpreter, which dies in OS_SaveContext.
Next: find why entry LR != saved LR (suspect: a tail call through a function the recompiler treats as returning
normally, or a jump-table case the analysis mis-sizes), then make returns to a mid-function address valid
(resume at a recompiled return point / treat as longjmp-like unwind).

## Notes
- Addresses in pmd-sky `asm/*.s` comments are US addresses; the EU ELF/ROM differ per overlay (ov11 EU = US + 0x940).
- ov0 = DWC/Wi-Fi, shares 0x022bd3c0 with ov10/ov35; ov11/ov29/ov34 share 0x022dcb80.
