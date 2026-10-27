# Explorers of Sky port status

## 2026-10-27 (late): handoff set up
- **Done:** `docs/HANDOFF.md` (build/run, debugging recipe, traps, roadmap); skill `skypc-port` shared by Claude
  (`.claude/skills/`) and Codex (`.agents/skills/` symlink); root `AGENTS.md`/`CLAUDE.md` point to it; Claude Stop hook
  `.claude/hooks/skypc-handoff-check.sh` blocks finishing with uncommitted `port/` changes and no status update.
- **Open:** Codex has no hook equivalent, so it relies on AGENTS.md + the skill text.
- **Next:** see HANDOFF.md roadmap; start with the last interpreter fallback (entry 022e3ac0) and input/menu smoke tests.

Build: `cmake -S . -B build -DSDL_X11_XSCRNSAVER=OFF -DFFCC_ROM=<eu rom>`; `cmake --build build -j`; run
`build/game/ffcc <rom> --exit-after-frames 600 [--trace-calls] [--perf]` (binary still named ffcc, to be renamed).
`-DFFCC_TRACE_ENTRY=ON` adds a "last function entries" dump to fatal errors.

## Done
- ROM registered (C2SP, EU). Recompiler handles ARM9 + ITCM + 36 overlays: 12,250 functions, 553k instructions, 1 s.
- `tools/import_pmdsky.py` builds `game/config/eosEU/functions.txt` from the pmd-sky ELF (addresses/sizes/mode/names).
- Hooks: OS_SaveContext/LoadContext/InitContext (fibers), HardwareInterrupt -> ReturnFromInterrupt (IRQ).
- Boots on melonDS runtime, runs ~213 frames (4x CPU, GL renderer).

## Milestone 2026-10-27: intro + title screen run natively
Frames 0-3000 run (opening cutscene, "Pokemon Mystery Dungeon" title, demo dungeon on the PiP second screen) with the
recompiled ARM9/overlays. Fix that got there: pmd-sky labels some switch bodies in the middle of a function as
functions (e.g. `ov11_022E2A78`, which falls through from `ov11_022E2480`); seeding them gave them their own frame.
`tools/import_pmdsky.py` now drops such fragments (falls through from the previous function, or is only reached by `b`,
no `bl` target, no `push {..., lr}` prologue).

## Open
- 1 interpreter fallback left: entry 022e3ac0 returns to 022ddb74 (another fragment/jump-table case in overlay 11).
- Input, sound, saves, menus not yet tested; no custom EoS layout/widescreen yet (FFCC code is inert).
- Rename binary/module/config keys from ffcc/cfie; strip Wii-disc, spell-ring, movie, WFC code; own UI art.
- US and JP configs (importer works per region ELF; ROM entries needed).

## Notes
- Addresses in pmd-sky `asm/*.s` comments are US addresses; the EU ELF/ROM differ per overlay (ov11 EU = US + 0x940).
- ov0 = DWC/Wi-Fi, shares 0x022bd3c0 with ov10/ov35; ov11/ov29/ov34 share 0x022dcb80.
