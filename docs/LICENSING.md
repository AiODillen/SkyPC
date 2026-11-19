# Licensing of SkyPC port

The port is a fork of FFCCEOT-Recomp and is therefore distributed under **GPL-3.0-or-later** (`LICENSE`).
This is required, not a choice: FFCCEOT-Recomp and melonDS are both GPL-3.0.

| Component | Source | License | How used | Obligations |
|---|---|---|---|---|
| FFCCEOT-Recomp (recompiler, runtime, UI shell) | github.com/JonathanDC64/FFCCEOT-Recomp | GPL-3.0 | forked into this repo | keep GPL-3, keep copyright notices and `NOTICE.md`, mark our changes, publish source of releases |
| melonDS 1.1 (+ blip-buf, fatfs, libslirp, teakra) | github.com/melonDS-emu/melonDS | GPL-3.0 (parts permissive) | git submodule, linked into binary | ship license texts + source offer |
| SDL3 | libsdl.org | zlib | fetched at build | none beyond notice |
| RmlUi | github.com/mikke89/RmlUi | MIT | fetched at build | ship notice |
| FreeType | freetype.org | FTL | fetched at build | credit in docs |
| Cinzel, Alegreya Sans | fonts | OFL-1.1 | UI fonts (to be replaced by our own choice) | ship OFL text |
| Jersey 10 (+ derived Bold) | github.com/scfried/soft-type-jersey (via google/fonts); Bold made by `tools/make_bold_font.py` (no reserved font name) | OFL-1.1 | pixel font of the native game windows, HUD and menus | ship OFL text (covers both) |
| Material Symbols | Google | Apache-2.0 | icons | ship notice |
| UI code from Dusklight | TwilitRealm/dusklight | CC0 | adapted | none |
| stb_image | nothings/stb | MIT/PD | Wii cutscenes (to be removed) | none |
| LLVM clang/lld | llvm.org | Apache-2.0 + LLVM exception | bundled to compile on user's PC | ship notice |
| pmdsky-debug (reference only) | UsernameFodder/pmdsky-debug | GPL-3.0 | we take only facts: addresses, names, struct layouts | GPL-compatible; credit |
| pmd-sky (pret) | pret/pmd-sky | MIT-style repo; game code is Nintendo/Chunsoft IP | developer-only: build output used to extract addresses/names; never shipped | commit facts only |
| NumPy, Pillow (developer tools only) | numpy.org, python-pillow.org (via `uv run --with`) | BSD-3-Clause / MIT-CMU (HPND) | `tools/picture_sheets.py` and the image tools in `tools/` (edge_band_scan, gen_start_art, ...); never shipped | none |
| skytemple-files (developer tool only) | github.com/SkyTemple/skytemple-files (pip, in a throwaway venv) | GPL-3.0 | `tools/eos_decompile_scripts.py` decompiles the user's ROM scripts to ExplorerScript for research; never shipped, output never committed | none (GPL-3 compatible) |
| libntr, pokeplatinum, ssrecomp | reference clones in `ref/` | MIT / GPL-3 | read only, **no code copied** | none; if code is ever copied, add it here first |

## Rules
1. No ROM, no ROM-derived data, no generated C, no Nintendo/Spike Chunsoft/Square Enix art or fonts in repo or releases.
2. FFCC-specific assets were removed from the fork (art, icon, `cfie`/`cfip` configs). Still to purge/rebrand:
   Wii-disc code, DS Protect hooks, FFCC text strings, site/, release packaging names.
3. Any new dependency or copied snippet gets a row above before it is merged. Only GPL-3-compatible licenses.
4. Release builds include `licenses/` with all texts and a link to the exact source commit.
5. `tools/check_no_game_data.py` stays in CI.
6. The name "Pokémon" is a trademark; use a neutral project name for the release (working name: SkyPC).
