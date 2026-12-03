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
- **The launcher supports Windows and Linux** (owner, 2026-11-24; this file once said Windows-only): ship both, the Windows zip and the Linux AppImage.
- **It is also kept at the top of the repo** (2026-12-03): the developer page on recomplauncher.com asks for it there,
  although the launcher itself reads GitHub games' copy from the release.
- **Corrections (2026-11-28, from the launcher's docs/DEVELOPERS.md and its schema, recomplauncher.com/schema/recomplauncher.json):**
  - Where the manifest is read, first found wins: `/recomplauncher.json` at the **AppImage root** (ours was only in
    `usr/share/doc/skypc` until 0.5.3), the top of a release zip, the catalog copy, a Gitea/Forgejo repo (never GitHub).
  - A manifest that does not fit the schema is **skipped whole**: ours had `prepare.timeout` (no such key) from 904d091
    to 0.5.2. Check with `work/validate_rl.py work/recomplauncher-schema.json port/recomplauncher.json`
    (`./dev x uv run -q --no-project --with jsonschema python ...`).
  - Top-level `game` is deprecated: the ROM is `inputs[{id:"game"}]` (`check.ids: ["C2SP"]`, `dumps`), passed as
    `{input:game}` (`{game}` is not a placeholder). Places (`config[].file`, `folders.*`) are arrays of `{path, if}`.
  - `RECOMPLAUNCHER_DATA` = `{data}` = `{install}/recompdata`, made before every step. SkyPC uses it as its data folder
    (after `--data-dir`, before `portable.txt`); top-level `saves: ["{data}/saves"]` is what backups and **cloud saves**
    copy (entries match by position, so one OS-independent path). `prepare.done` = `{data}/game/manifest.ini`. Every new
    release runs `prepare` again with the player's ROM.
  - On Linux the launcher always runs the unpacked AppImage from a plain folder (`APPIMAGE` unset): `start`/`prepare`
    name `AppRun`.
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

## 3. Plan and state

Owner's decisions (2026-11-05): name **SkyPC**, repo **github.com/AiODillen/SkyPC** (account inferred from
`~/dev/infra/nix`'s remote: change `report::kRepositoryUrl`, `recomplauncher.json`, `tools/package.py`,
`.recomp.json` and the README if it is another one), author address **dillen@aio.rest**, **history kept**, all port docs
public, **releases by hand only** (no release workflow).

### How the public repo is made
- Development stays in `port/`; the public line is the branch **`publish`** (worktree `../port-publish`).
- `../tools/publish_sync.sh` (in the maintainer's workspace, not in this repo) clones `publish`, rewrites it with
  git-filter-repo (every address → dillen@aio.rest; `hover.png` dropped from all commits) and fast-forwards
  `~/dev/personal/SkyPC-public` (`origin` = git@github.com:AiODillen/SkyPC.git). The rewrite is deterministic, so a
  re-run only adds the new commits; it never pushes.
- To publish new work: merge it into `publish`, run the script, push from `SkyPC-public`.

### A. Blockers
1. [x] `hover.png` removed from the tree and from the exported history; the guard now rejects any picture, font or
   sound not listed in `tools/media_allowlist.txt`, and knows the EoS ROM hash.
2. [x] History kept, addresses rewritten by the export script (no work address left).
3. [x] Rebrand: README, LEGAL, NOTICE, mutex names, scenario data dir, `kRepositoryUrl`, `.recomp.json`; ARCHITECTURE
   and ROADMAP marked as inherited; unused stb_image removed. Kept on purpose: `cfie.sav`/`cfie.nds`/`libcfie_game.so`,
   `cfie_hooks.cpp` and `ffcc_*` identifiers (renaming would orphan existing saves and data folders).
4. [x] **Windows build** (2026-11-24/25): cross-built on Linux in the dev container, no Windows PC needed:
   `./dev x python tools/package.py windows --accept-ms-license` (clang-cl + lld-link + Microsoft CRT/SDK from `xwin`, see
   PACKAGING.md). Verified under Proton: setup (65 units built with the bundled clang), boot, start screen. Not yet run on a
   real Windows PC (`USER_CHECKS.md`). A manual CI job `package-windows` (build.yml) exists as a second way; it has never run.
   CI (`build.yml`, `guard.yml`) has never run on this fork: watch the first push.

### B. Adopted for the first release
5. [x] `recomplauncher.json` (schema-valid; ROM + verified-dump CRC, `prepare`, config paths per system and
   portable, saves/logs folders, six settings); `--setup-only` prints `progress <f> <step>` on stdout;
   `RECOMPLAUNCHER=1` skips the start screen and our own update check; `RECOMPLAUNCHER_MODE=bigpicture` starts
   fullscreen. Not done: `RECOMPLAUNCHER_PAD` (our button names already follow the connected pad), `exit_codes`.
6. [x] Asset names `SkyPC-<ver>-Windows-x64.zip` / `SkyPC-<ver>-Linux-x64.AppImage`; `SOURCE.txt` and
   `recomplauncher.json` in every package; `SHA256SUMS.txt` by hand (PACKAGING.md §0).
7. [x] Version from `CMakeLists.txt`, a tag must match it; README rewritten (AI disclosure, pret notice, no game data,
   install, files, controls, building, credits, legal).
8. [x] All port docs public as they are; `GOALS.md` copied into `docs/`.

### C. Left for the owner
- Push: `cd ~/dev/personal/SkyPC-public && git push -u origin main` (create the empty GitHub repo first, no README).
- Release: tag `v0.4.0-alpha`, upload `dist/SkyPC-0.4.0-alpha-Linux-x64.AppImage` + `SHA256SUMS.txt` as a pre-release.
- RecompLauncher: "Submit a Game" on recomplauncher.com with the repo; for the AppImage (no zip to carry it) send
  `recomplauncher.json` with the submission.
- Merge `publish` into the port's working line once the other session's uncommitted edits are committed
  (`main.cpp` is touched by both), then make `../GOALS.md` point at `port/docs/GOALS.md` and update the skypc-port skill.

### Achievements (2026-11-30)
- Recomp Achievements (RecompLauncher's own system, alpha) is supported as an **events** game: `game/src/rl_channel.cpp`
  speaks the channel from SPEC.md (their C library is not GPL-compatible, so it is not linked). The list for the launcher is
  `tools/recomp-achievements.json`, made from `game/src/achievements.txt` with `skypc --achievement-list FILE` (ctest
  `achievements` fails when they differ). The launcher hosts lists: send the file with the submission or write it in the
  developer hub (recompstore.com/hub) once the recomp is claimed. Open: our launcher id is assumed to be `skypc` (sent in
  `hello` and the list's `game`); `console` "nds" is not in SPEC.md's list yet; `versions` is ">=0.6.5" (the first release
  with achievements).

### D. After publishing (feature ideas, not blockers)
Frame interpolation (DS Kart), achievements (done 2026-11-30) + Discord Rich Presence (ie3ogre), mods as folders/zips, LCD/Scale2x filters
(Egg of Time), sanitizer CI job (khdays), macOS.
