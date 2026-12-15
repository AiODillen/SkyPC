# Notices

SkyPC is released under the GNU General Public License, version 3 or later (`LICENSE`). It contains **no** game code or
data: you supply your own copy of *Pokémon Mystery Dungeon: Explorers of Sky*, © Nintendo, The Pokémon Company and Spike
Chunsoft. This project is not affiliated with or endorsed by them. Pokémon is a trademark of its owners.

SkyPC is a fork of [FFCCEOT-Recomp](https://github.com/JonathanDC64/FFCCEOT-Recomp) (© its authors, GPL-3.0): its
recompiler, runtime and user interface are the base of this project. Function names and data layouts come from
[pmdsky-debug](https://github.com/UsernameFodder/pmdsky-debug) (GPL-3.0) and the build output of
[pret/pmd-sky](https://github.com/pret/pmd-sky) (facts only, no code). SkyPC is not part of either project; please do
not send anything from here to pret, whose rules do not accept AI-written work.

The program and the release packages include the following software. Their licence texts are in the `licenses` folder
of a release package; [docs/LICENSING.md](docs/LICENSING.md) has the full list.

| Component | Used for | Licence |
|---|---|---|
| [melonDS](https://github.com/melonDS-emu/melonDS) (with its blip-buf, dolphin, fatfs, libslirp and teakra parts) | The Nintendo DS hardware model: CPU interpreter fallback, graphics, sound | GPL-3.0 (and the permissive licences of the parts named) |
| [SDL3](https://libsdl.org) | Window, input, audio | zlib |
| [RmlUi](https://github.com/mikke89/RmlUi) | The menus | MIT |
| [FreeType](https://freetype.org) | Text rendering in the menus | FreeType Licence (FTL) |
| [libsodium](https://libsodium.org) (built with [libsodium-cmake](https://github.com/robinlinden/libsodium-cmake)) | Online play: signatures, key exchange, encryption | ISC |
| Cinzel, Alegreya Sans, Jersey 10 | Menu and game-window fonts | SIL Open Font Licence 1.1 |
| Material Symbols (Rounded) | Menu icons | Apache-2.0 |
| UI code adapted from [Dusklight](https://github.com/TwilitRealm/dusklight) | The start screen and settings windows | CC0 |
| [LLVM](https://llvm.org) (clang, lld and clang's headers) | Builds the game on your PC from your ROM | Apache-2.0 with LLVM exceptions |
