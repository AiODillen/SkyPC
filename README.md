# SkyPC

A native PC port of **Pokémon Mystery Dungeon: Explorers of Sky** (Nintendo DS, 2009), made by statically recompiling
the game: its ARM code is translated to C and compiled on your PC from your own ROM, with
[melonDS](https://github.com/melonDS-emu/melonDS) supplying the rest of the DS hardware.

**[Download the latest alpha](https://github.com/AiODillen/SkyPC/releases)** (you bring your own ROM).

> [!WARNING]
> **Early alpha.** The game boots and plays from the title screen through the opening, Treasure Town and the first
> dungeons, with sound and saves. It has not been played through, so expect rough edges and back up your save.

> [!IMPORTANT]
> **The game is not included.** This repository and its releases contain no game code, graphics, sound or text. The
> program asks for your own dump of the game and builds everything it needs on your PC.

> [!NOTE]
> **Made with heavy use of AI.** Most of the code, documentation and testing was done by AI coding assistants (Anthropic's
> Claude through Claude Code, and OpenAI's Codex), directed and play-tested by the maintainer. Review it with that in mind
> before reusing it.

## Features

- **Plug and play.** Download, run, choose your ROM. The game is built on your PC in a minute or two, once; the compiler
  comes in the package, nothing else to install.
- **One screen.** The DS's two screens become one picture: **F10** cycles between the DS view (both screens side by
  side), 16:9 and 21:9. Other layouts (main + side, stacked, picture-in-picture) are under **Shift+F10**.
- **Widescreen that shows more of the world.** Towns, ground maps and dungeons are drawn past the DS's screen edges
  (16:9, 21:9, up to 32:9): backgrounds, Pokémon, items, shadows and effects, not a stretched picture.
- **Dungeon HUD drawn by the port**: team cards, floor and a minimap at the left edge of the screen, instead of the top
  screen's panels.
- **Native game windows (in progress).** Menus, dialogue, shops, the bag and move lists redrawn by the port at full
  resolution with a pixel font, and clickable. Settings → Interface → *Native game menus*; still off by default.
- **Sharp at any size**: nearest, linear or sharp scaling up to 16x the DS resolution, fullscreen (F11).
- **Modern controls**: full gamepad play, keyboard and gamepad rebinding, the mouse as the stylus, button names for Xbox,
  PlayStation and Nintendo controllers.
- **Speed-up** (Tab): 2x to 8x, or as fast as your PC goes.
- **Bug dumps**: F1 → Bug dump saves a screenshot, your description and a replayable checkpoint, so a problem can be
  looked at exactly as you saw it.

## You need your own copy of the game

| Region | Code | Dump | SHA-1 |
|---|---|---|---|
| Europe | C2SP | `Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds` | `c838a5adf1ed32d2da8454976e5b1a1aa189c139` |

Only the European version is supported so far; the USA and Japanese versions are planned. Dump the game from your own
cartridge. Do not ask for ROMs in the issues.

## Install and play

1. Download the package for your system from the [Releases](https://github.com/AiODillen/SkyPC/releases) page.
   - **Linux** (Steam Deck included): make the `.AppImage` executable (`chmod +x`, or the file's properties) and run it.
     It needs glibc 2.35 or newer.
   - **Windows**: not released yet.
2. Choose your ROM on the start screen (or drop it on the window). It is checked, a copy is kept in the data folder, and
   the game is built with the compiler that comes in the package. That happens once; an update that changes how the
   game is built rebuilds it by itself from the kept copy.
3. Pick a preset (*Original* or *Enhanced*) and press Play.

The start screen tells you when a newer release is out (it asks GitHub once at start and sends nothing but the program's
name and version; turn it off in Settings → Interface). It never downloads anything by itself.

**Where your files are**

| What | Where |
|---|---|
| Settings, saves, logs, bug dumps | Linux: `~/.local/share/SkyPC/ExplorersOfSky`; Windows: `%APPDATA%\SkyPC\ExplorersOfSky` |
| The same, portable | put a file named `portable.txt` next to the program (next to the `.AppImage`): a `data` folder beside it is used |
| The same, from RecompLauncher | `recompdata` in the game's folder in your Recomp Library (the launcher backs up and cloud-syncs `saves`); the first start there copies in the saves and settings from the folders above |
| The game's save | `saves/cfie.sav` in that folder (the cartridge's own save) |
| The log | `logs/skypc.log` |

On the start screen, Settings → Game files → *Open data folder* opens it, and *Set up again* rebuilds the game.

## Controls

| DS button | Keyboard | Gamepad (Nintendo positions) |
|---|---|---|
| D-pad | Arrow keys | D-pad, left stick |
| A / B / X / Y | X / Z / S / A | Right / bottom / top / left face button |
| L / R | Q / W | Shoulder buttons |
| Start / Select | Enter / Right Shift | Start / Back |
| Touch screen | Mouse | (not needed) |

Every button and every hotkey can be rebound: F1 > Settings > Input > Configure Inputs (hold Shift with a key for a
Shift hotkey). **H** in the game, or Settings > Input > Hotkeys, lists every hotkey with its current key.

| Hotkey | Default key | What it does |
|---|---|---|
| Open menu | F1 | Settings and more, over the game |
| Show hotkeys | H | The list of hotkeys |
| View | F10 | One screen at 16:9 or 21:9, or both DS screens side by side |
| Layout | Shift+F10 | Single, main + side, stacked, side by side, or a second window |
| Side screen position | Shift+F4 | Main + side layout: the side screen at the top, middle or bottom |
| Swap screens | F2 | Which DS screen is the main one |
| Show other screen | F3 | Single layout: the other screen as a small picture |
| Fullscreen | F11 (or Alt+Enter) | |
| Controls overlay | ` (the key left of 1) | Which keys press the DS's buttons |
| Original rendering | F4 | The game's own pictures instead of the native ones |
| Renderer | F5 | Software (exactly as the DS) or OpenGL |
| Resolution down / up | F6 / F7 | OpenGL resolution; past 1x or 16x it matches the window |
| Filter | F8 | Nearest, linear or sharp scaling |
| 3D frame rate | F9 | 30 fps, smoothed to 60 fps, or to your display's rate |
| Speed-up | Tab | The game runs faster while on (2x to 8x, Settings > Game) |
| Dungeon speed | D | Walking, messages and animations in dungeons, 1x to 4x |
| Use move 1-4 | 1-4 | In a dungeon: the leader uses that move |
| Auto-explore | E | In a dungeon: the leader explores the floor on its own |
| Cheats | Page Down / Page Up / End | In a dungeon: onto the stairs / team +5 levels / last floor |

The menu works with the mouse, the keyboard (arrows, Enter, Q/E for tabs) or a gamepad.

## Problems?

- **The ROM is rejected**: it has to be exactly the dump in the table above; the start screen shows its SHA-1 next to
  the expected one.
- **The game fails to build**: Settings → Game files → *Set up again*; `logs/skypc.log` says why.
- **Anything else**: F1 → *Bug dump* (describe what happened; the dump stays on your PC), then open an
  [issue](https://github.com/AiODillen/SkyPC/issues) with the log, a screenshot and what you did.

## Building from source

**What you need**

- Git, CMake 3.28 or newer, Ninja, Python 3.
- **Linux:** clang and libstdc++ 13 or newer (C++20 `<format>`), plus the X11 or Wayland, EGL, ALSA and PulseAudio
  development packages SDL3 needs (the list is in `.github/workflows/build.yml`).
- **Windows:** Visual Studio 2022 Build Tools (C++ workload) and LLVM's clang-cl, from an "x64 Native Tools" prompt.
- Your own ROM, only to build the game itself.

**Build the program** (no ROM needed; this is what a release contains)

```sh
git clone --recursive https://github.com/AiODillen/SkyPC.git
cd SkyPC                                # in an existing clone: git submodule update --init
cmake --preset linux-release            # Windows: cmake --preset release
cmake --build --preset linux-release
ctest --preset linux-release
build/linux-release/game/skypc
```

The start screen asks for your ROM and builds the game exactly as a player's copy does. It needs clang and lld: it looks
in `<program>/toolchain`, then on your PATH (`--toolchain <dir>` names one).

**Build the game into the build folder** (for development: the recompiler runs as part of the build)

```sh
cmake -S . -B build -G Ninja -DFFCC_ROM="path/to/your/dump.nds"
cmake --build build
build/game/skypc "path/to/your/dump.nds"
```

The recompiler (`ntr-recomp`) turns the ROM into C under `build/` (never committed). Only facts about the game live in
the repository (`game/config/eosEU`: function addresses, sizes and names; `hooks.txt`). Install the copyright guard
before your first commit:

```sh
python tools/check_no_game_data.py --install-hook
```

**Release packages** are made by hand with `python tools/package.py linux` (in Docker) and `python tools/package.py
windows`: see [docs/PACKAGING.md](docs/PACKAGING.md).

**Where things are**

| Folder | What |
|---|---|
| `recompiler/` | `ntr-recomp`: ARM/Thumb decoder, function analysis and the C emitter |
| `runtime/` | The hardware model around melonDS, NitroSDK threads as fibers, IRQ handling, video, audio |
| `game/` | The program: window, settings, input, UI (`game/src/ui`), native windows and world renderer, setup from a ROM, hooks, `game/config` |
| `common/` | Code shared by the recompiler and the runtime |
| `third_party/` | melonDS (a submodule, patched at configure time) and the build files for the other libraries |
| `tools/` | The packager, the copyright guard, smoke-test and screenshot scripts, ROM info |
| `tests/` | Unit tests, UI and smoke-test scripts, the recompiler's differential tests against Unicorn |

## Documentation

- [docs/HANDOFF.md](docs/HANDOFF.md): how to build, run and debug the port, traps, roadmap (start here)
- [docs/EOS_STATUS.md](docs/EOS_STATUS.md): the development log, newest first
- [docs/GOALS.md](docs/GOALS.md): what the finished port should be
- [docs/USER_CHECKS.md](docs/USER_CHECKS.md): known bugs and what still needs checking in the real game
- [docs/TESTING.md](docs/TESTING.md): scenarios, replays, bug dumps and frame hashes
- [docs/PACKAGING.md](docs/PACKAGING.md): the start screen, ROM setup, building packages
- [docs/NATIVE_PRESENTATION_PLAN.md](docs/NATIVE_PRESENTATION_PLAN.md) and `docs/NATIVE_*.md`: the native windows, HUD and world renderer
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md), [docs/ROADMAP.md](docs/ROADMAP.md): inherited from FFCCEOT-Recomp
- [docs/RESEARCH.md](docs/RESEARCH.md), [docs/PUBLISHING.md](docs/PUBLISHING.md): prior art and other DS ports
- [docs/LEGAL.md](docs/LEGAL.md), [docs/LICENSING.md](docs/LICENSING.md): what may be committed, and every component's licence

## Contributing

Issues and pull requests are welcome. Install the copyright guard first (see above): it refuses a commit that contains
anything of the game. Run the build and `ctest` before you open a pull request.

## Credits

- [FFCCEOT-Recomp](https://github.com/JonathanDC64/FFCCEOT-Recomp) by JonathanDC64 (GPL-3.0): SkyPC is a fork of it.
  The recompiler, runtime, setup, packaging and user interface are its work.
- [melonDS](https://github.com/melonDS-emu/melonDS) (GPL-3.0): the Nintendo DS hardware model.
- [pmdsky-debug](https://github.com/UsernameFodder/pmdsky-debug) (GPL-3.0) and [pret/pmd-sky](https://github.com/pret/pmd-sky):
  function names, addresses and data layouts (facts only). SkyPC is not part of pret; do not send anything from here
  there, since pret does not accept AI-written work.
- [Dusklight](https://github.com/TwilitRealm/dusklight) (CC0): the start screen and settings UI, via FFCCEOT-Recomp.
- [eos-eu-speedup](https://github.com/steph-lion/eos-eu-speedup) by steph-lion: which game timers to shorten for the
  dungeon and text speed settings (idea and patch sites, no code copied).
- [SkyTemple](https://github.com/SkyTemple/skytemple-files) and the
  [EoS community patch](https://github.com/Frostbyte0x70/EoS-asm-patches) authors (GPL-3.0); their behaviour is re-done as
  hooks in the port's optional settings:
  - Frostbyte0x70: DisableTips, NoWeatherStop, MoveShortcuts, SameTypePartner
  - Cipnit: ReduceJumpcutPauseTime, CompleteTeamControl, PartnersTriggerHiddenTraps
  - Adex: PitfallTrapTweak
  - SkyTemple anonymous_asm_mods: FastChimecho, AddExperienceShare, PushAllies, DisarmOneRoomMonsterHouses, ChooseStarter
- [SDL3](https://libsdl.org) (zlib), [RmlUi](https://github.com/mikke89/RmlUi) (MIT), [FreeType](https://freetype.org)
  (FTL), [LLVM clang and lld](https://llvm.org) (Apache-2.0 with LLVM exceptions).
- Fonts: [Jersey 10](https://github.com/scfried/soft-type-jersey), [Cinzel](https://github.com/NDISCOVER/Cinzel) and
  [Alegreya Sans](https://github.com/huertatipografica/Alegreya-Sans) (SIL OFL 1.1), the
  [Material Symbols Rounded](https://github.com/google/material-design-icons) icons (Apache-2.0).

The full list with versions is in [docs/LICENSING.md](docs/LICENSING.md) and [NOTICE.md](NOTICE.md).

## Legal

Pokémon Mystery Dungeon: Explorers of Sky is © Nintendo, The Pokémon Company and Spike Chunsoft. Pokémon is a trademark of
its owners. This project is not affiliated with or endorsed by them. Licensed under GPL-3.0-or-later; see [LICENSE](LICENSE).
