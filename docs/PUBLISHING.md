# Publishing SkyPC (public repo + RecompLauncher)

Survey and plan of 2026-11-05. Clones of every project below were analysed in `/tmp/dsports` (re-clone if gone).
Packaging mechanics themselves are in [PACKAGING.md](PACKAGING.md); licence rules in [LICENSING.md](LICENSING.md).

## 1. RecompLauncher (github.com/elripalda/RecompLauncher, GPL-3, Tauri/Rust)

- Lists recomps from `recomplauncher.com/pc-catalog.json` (713 apps, 11 DS); installs straight from the project's GitHub
  releases. Submit the repo on the site ("Submit a Game").
- **Asset names:** one file per OS, OS + arch in the name: `SkyPC-v0.5.0-Windows-x64.zip`, `SkyPC-v0.5.0-Linux-x64.AppImage`.
  Pre-releases are only shown as betas. Files with `debug|symbols|pdb|source` in the name are ignored.
- **`recomplauncher.json` at the top of the zip** (none of the DS repos keeps one in git; it ships in the release):
  - Level 1: `game` (`kind: "iso"` also takes a `.nds` file; `dumps` = name/size/CRC32 for the "verified" badge) + `start`.
  - Level 2: `config` (INI is supported: our `settings.ini`), `settings` (choices/sliders/bindings), `saves`, `folders`
    (`logs`: newest `.log` goes into crash reports), `exit_codes`.
  - Level 3: `prepare` = headless setup run, prints `progress 0.4 text` lines on stdout, exit 0 = ok. Ours: `--setup-only
    --setup-rom {game}` exists but prints `[ 40%] text` on stderr: change the format.
  - Env it sets: `RECOMPLAUNCHER=1`, `RECOMPLAUNCHER_MODE=bigpicture|desktop` (start fullscreen + skip our start screen in
    bigpicture), `RECOMPLAUNCHER_PAD=xbox|playstation` (button glyphs).
- **The launcher is Windows-only today** ("Linux is next"): a Windows zip is what makes the listing useful.
- Updates unpack over the install folder: never ship `settings.ini` in the zip (we don't); `portable.txt` must win.

## 2. DS ports surveyed

| Project | Approach | Licence | Release / setup | Worth taking |
|---|---|---|---|---|
| JonathanDC64/FFCCEOT-Recomp (our upstream) | ARM9 recomp + melonDS, built on player PC | GPL-3 | Win zip, AppImage, tag workflow | nothing new: last commit 10-17, our fork (10-27) has all of it; `.recomp.json` format |
| ClickingMaster/ssrecomp (archived) + pokeheartgold-single-screen | pret decomp build → recomp to C++ + vendored patched melonDS; decomp gets a `SINGLE_SCREEN` build mode that publishes menu state | GPL-3 | Tk setup program per OS, builds 20-40 min, Android | closest to us. README wording: AI disclosure + "do not send anything to pret"; `SHA256SUMS.txt`; `.recomp.json` |
| power-pudu/egg-of-time (Chrono Trigger) | dsd analysis + own C runtime (no emulator), clang in `kit/` | MIT | Win zip, Linux tar.gz, tag workflow | README structure (SmartScreen note, "where your files are" table, updating); LCD/Scale2x filters later |
| matheus2x/ie3ogre-nds-recomp | ARM→C++ recomp, own launcher (prepare/mods/saves/update) | MIT | Win zip; tag must equal `VERSION` | `VERSION` check in release workflow; later: local achievements, Discord RP, mods as folders/zips, save states + rewind |
| sackchief/dqix-enhanced | recomp + rebuilt hardware, pixel-checked vs emulator | GPL-3 | AppImage builder in CI with checksum-pinned appimagetool | "Classic vs Enhanced" framing (= our Original/Enhanced presets); Dynamic Widescreen moves windows clear of the map, same as our goals |
| AlonsoTlol/DS-Kart-Recompiled | ARM9+ARM7 recomp, own runtime | MIT | launcher downloads Python+clang | later: 3D frame interpolation to 240 fps, instant replay |
| Yokimitsuro/khdays-port | decomp C + full HLE (no ARM code runs), Vulkan, own SSEQ synth | MIT | Win zip, CTest + ASan/UBSan CI | later: sanitizer CI job; HLE audio ideas |
| mstan/MetroidPrimeHuntersRecomp, supermario64dsrecomp | on ndsrecomp + shared recomp-ui launcher | MIT wrappers, framework PolyForm-NC | Win zip, AppImage | `SOURCE.txt` in the package (exact source pins): adopt for GPL source offer |
| RetroPortingToolKit/ndsrecomp | the DS static recompiler | **PolyForm Noncommercial**: do NOT copy code | source only | ideas only |
| cybervisi0n/pokeplatinum (libntr) | pret decomp + SDK replacement | no licence file (libntr MIT) | Win zip | "forking guidelines" section; no AI PRs accepted (don't send ours) |
| xgcModding/platinum | pokeplatinum fork, Lua mods | no licence: do not copy | Win/Linux/mac | nothing |
| BountyHunterKanden/SecondHunt | C# reimplementation (MphRead fork) | MIT | Win/Android | update-check opt-out wording |

How each one runs the DS hardware:

| Hardware | Projects |
|---|---|
| melonDS core as the hardware (like us) | FFCCEOT-Recomp (submodule + configure-time patches), ssrecomp (vendored melonDS 1.1 + 1182-line patch) |
| own runtime with parts translated from melonDS (3D, Wi-Fi) | ndsrecomp (+ MPH, SM64DS), DQIX Enhanced |
| own runtime from GBATEK, melonDS only as reference | Egg of Time, DS Kart, Inazuma 3 |
| no emulation (decomp + HLE / SDK replacement / rewrite) | khdays-port, pokeplatinum (libntr), xgc platinum, Second Hunt |

### Tech worth adopting later (licence-compatible with GPL-3)
1. **ssrecomp melonDS speed-ups** (GPL-3; patch is against 1.1, ours is a newer upstream pin, so port by hand): 2D renderer
   redraws a line only when its inputs changed; 512-cycle CPU slices instead of 64; ARM7 direct RAM/WRAM reads; SPI/card
   wait loops skipped to the slice end; FreeBIOS IRQ path recompiled. ~20-30% less frame time. Only if Steam Deck needs it.
2. **ssrecomp scene detection** (which game functions ran in the last N frames → layout, with hysteresis) and
   touch buttons moved into a bottom strip: ideas for the remaining second-screen windows / P0 single screen.
3. **ssrecomp wide 3D** (`GPU3D_Wide.cpp`: polygons re-submitted with a squeezed clip, own rasteriser at output size,
   `BoxTest` against the wide view so objects do not pop in at the DS edge): only if EoS 3D layers pop in at the sides.
4. **60+ fps** (GOALS P2): ssrecomp/DS Kart interpolate 3D polygons; for EoS (2D) the native world renderer could
   interpolate scroll and sprite positions itself instead.
5. **Display filters** (Egg of Time, MIT; lcd3x shader public domain): Scale2x, Sharp, LCD grid. GOALS P2 smoothing.
6. **HD asset replacement** (khdays `docs/HD_SCREENS.md`, `HD_FONTS.md`, MIT): format ideas for HD sprite/portrait mods,
   now that sprites and windows are drawn natively.
7. **Save states + rewind, achievements, Discord Rich Presence** (Inazuma 3, MIT); melonDS savestates already exist.

Conclusion: **no engine/runtime code needs adopting before the first public release.** Every DS port that plays well
went its own way under the hood; ours (melonDS + native UI/world replacement + rewritten game code) is the right fit for
EoS and nothing above is a drop-in. What is worth adopting first is release presentation and launcher integration (§3).

## 3. Plan

### A. Blockers (before anything is pushed)
1. **Game art in git:** `hover.png` (repo root) is a screenshot of the EoS title art; it is in history (`de5cb07`). The
   copyright guard passed it: `check_no_game_data.py` needs to reject images/fonts outside an allowlist.
2. **History:** 194 of 198 commits carry a work e-mail address; history also holds `hover.png` and old FFCC art/site files.
   Publish with a **fresh history** (one initial commit, GitHub noreply author).
3. **Rebrand leftovers:** `README.md` and `docs/LEGAL.md` are still FFCC's; FFCC names in `runtime/src/instance_lan.cpp`,
   `runtime/src/local_wireless.cpp` (mutex names), `tools/scenario.py` (data dir), `tools/import_dsd.py`; `.recomp.json`
   targets; `report::kRepositoryUrl` (`game/src/report.hpp`) empty until the repo exists.
4. **Windows build** has not been built since the fork (no evidence in EOS_STATUS); RecompLauncher needs it.
   CI (`build.yml`) has never run on this fork either.

### B. Adopt before the first release (small)
5. `recomplauncher.json` in both packages (levels 1-3), `progress <f> <text>` on stdout from `--setup-only`,
   `RECOMPLAUNCHER_MODE`/`_PAD` handling, documented exit codes, `saves`/`logs` paths.
6. RecompLauncher asset names in `tools/package.py`; `SHA256SUMS.txt` (release.yml already) and `SOURCE.txt` (commit + melonDS pin).
7. Release workflow checks tag == version; README rewritten in the shape the others use (what it is, no game data,
   AI disclosure, pret notice, install per OS, SmartScreen, where files are, controls, building, credits, legal).
8. Developer docs: agent logs (`EOS_STATUS.md`, `HANDOFF.md`, `USER_CHECKS.md`, plan docs) go to `docs/dev/` or stay private.

### C. After publishing (feature ideas, not blockers)
Frame interpolation (DS Kart), achievements + Discord Rich Presence (ie3ogre), mods as folders/zips, LCD/Scale2x filters
(Egg of Time), sanitizer CI job (khdays), macOS.
