# Copyright and content policy

*Pokémon Mystery Dungeon: Explorers of Sky* is © Nintendo, The Pokémon Company and Spike Chunsoft. Pokémon is a trademark
of its owners. This project is not affiliated with or endorsed by any of them. It contains **no** game code, assets or data.
To use it you need your own legally obtained copy of the game.

## What may be committed

- Original source code (recompiler, runtime, UI, hooks, tools, tests).
- **Facts about the game**: addresses, function boundaries, names, sizes, offsets, hashes (SHA-1/CRC of the ROM, for
  verification), struct layouts. Recomp and decomp projects routinely commit symbol and config files like these.
  Names and layouts come from [pmdsky-debug](https://github.com/UsernameFodder/pmdsky-debug) (GPL-3.0) and the build
  output of [pret/pmd-sky](https://github.com/pret/pmd-sky); only facts are taken, never their code.
- Original art, fonts, sounds and UI made for this project, or third-party assets under a compatible free licence. Every
  picture, font or sound is listed with its source in `tools/media_allowlist.txt`.

## Online data

The online features (off by default) send a player's own team name, item history and, with *Share my team* on, a team
description made of numbers (species, moves, stats, item numbers) and the names the player typed (with only invasions on, the numbers without names, which the server does not keep). A shared
team is taken back when sharing is switched off, as soon as the server can be told. No ROM content: names
of Pokémon, moves and items are read from each player's own ROM.

## What must never be committed

- The ROM or any part of it: binaries (`arm9.bin`, overlays, `arm7.bin`), NitroFS files (`*.sdat`, `*.narc`, sprite,
  portrait and font files, …), or anything decompressed or converted from them (sprites, tiles, portraits, audio, text dumps).
- **Generated C code** from the recompiler. It is a translation of the game's code and is always produced locally under `build/`.
- Disassembly listings of game code beyond short, necessary excerpts in issues or docs (prefer describing behaviour).
- Nintendo / Pokémon / Spike Chunsoft logos, artwork, fonts or music, including inside the UI theme. (The game's DS icon
  is read from the player's own ROM on their machine and used only there; never in the repo or a release.)
- Screenshots of the game, save files, or golden images rendered from game data, also not as test fixtures. (Test
  scenarios live in `scenarios/`, which is git-ignored; an input recording is text and can be shared, but only works with
  the save it was made from.)
- Links to ROM downloads.

Exception: the README shows a few screenshots of the port running, to illustrate it. They are uploaded to a GitHub release
page (or as GitHub attachments) and linked by URL; the image files themselves are never committed.

## How this is enforced

1. `.gitignore` excludes ROMs, extraction folders, build output and asset file types.
2. `tools/check_no_game_data.py` scans tracked or staged files for ROM/NDS headers, known game file signatures, oversized
   binaries, generated recompiler output and any picture, font or sound not in `tools/media_allowlist.txt`. It runs in CI
   on every push and PR, and can be installed as a pre-commit hook (`python tools/check_no_game_data.py --install-hook`).
3. CI never receives a ROM. Tests that need game data run only on developers' machines.
4. `tools/package.py` scans every package for game data before it is written.

## Distribution

- The released program contains only our code and third-party libraries. On first launch the player selects their ROM;
  the program verifies it against known-good dump hashes and recompiles the game code **on the player's machine** with
  the compiler that comes in the package.

## Licence

The project is licensed under **GPL-3.0-or-later** (see `LICENSE`), as is FFCCEOT-Recomp, which it is forked from, and
melonDS. Third-party components keep their own licences, listed in [LICENSING.md](LICENSING.md).
