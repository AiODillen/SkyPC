# Building SkyPC from source

Back to the [README](../README.md) · Contributing: [CONTRIBUTING.md](../CONTRIBUTING.md) · All technical docs:
[docs/README.md](README.md)

## What you need

- Git, CMake 3.28 or newer, Ninja, Python 3.
- **Linux:** clang and libstdc++ 13 or newer (C++20 `<format>`), plus the X11 or Wayland, EGL, ALSA and PulseAudio
  development packages SDL3 needs (the list is in `.github/workflows/build.yml`).
- **Windows:** Visual Studio 2022 Build Tools (C++ workload) and LLVM's clang-cl, from an "x64 Native Tools" prompt.
- Nothing to install for online play: libsodium is fetched and built from source by CMake (like SDL3), so the first
  configure needs network access (see `third_party/CMakeLists.txt`).
- Your own ROM, only to build the game itself.

## Build the program

No ROM needed; this is what a release contains.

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

## Build the game into the build folder

For development: the recompiler runs as part of the build.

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

How to run, debug and test the port (smoke runs, screenshots, scenarios, replays) is in [HANDOFF.md](HANDOFF.md) and
[TESTING.md](TESTING.md).

## Release packages

Made by hand with `python tools/package.py linux` (in Docker) and `python tools/package.py windows`: see
[PACKAGING.md](PACKAGING.md).

## Where things are

| Folder | What |
|---|---|
| `recompiler/` | `ntr-recomp`: ARM/Thumb decoder, function analysis and the C emitter |
| `runtime/` | The hardware model around melonDS, NitroSDK threads as fibers, IRQ handling, video, audio |
| `game/` | The program: window, settings, input, UI (`game/src/ui`), native windows and world renderer, setup from a ROM, hooks, `game/config` |
| `common/` | Code shared by the recompiler and the runtime |
| `third_party/` | melonDS (a submodule, patched at configure time) and the build files for the other libraries |
| `tools/` | The packager, the copyright guard, smoke-test and screenshot scripts, ROM info |
| `tests/` | Unit tests, UI and smoke-test scripts, the recompiler's differential tests against Unicorn |
