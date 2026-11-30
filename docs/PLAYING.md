# Player guide

Installing, controls, where your files are, and what to do when something goes wrong.

Back to the [README](../README.md) · What the port adds: [FEATURES.md](FEATURES.md)

## You need your own copy of the game

| Region | Code | Dump | SHA-1 |
|---|---|---|---|
| Europe | C2SP | `Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds` | `c838a5adf1ed32d2da8454976e5b1a1aa189c139` |

Only the European version is supported so far; the USA and Japanese versions are planned. Dump the game from your own
cartridge. Do not ask for ROMs in the issues.

## Install and play

1. Download the package for your system from the [Releases](https://github.com/AiODillen/SkyPC/releases) page.
   - **Windows:** extract the zip to a folder you can write to (not Program Files) and run `skypc.exe`. The program is
     not signed, so SmartScreen or your antivirus may warn the first time: choose *More info*, then *Run anyway*.
   - **Linux** (Steam Deck included): make the `.AppImage` executable (`chmod +x`, or the file's properties) and run it.
     It needs glibc 2.35 or newer.
2. Choose your ROM on the start screen (or drop it on the window). It is checked, a copy is kept in the data folder, and
   the game is built with the compiler that comes in the package. That happens once; an update that changes how the
   game is built rebuilds it by itself from the kept copy.
3. Pick a preset (*Original* or *Enhanced*) and press Play.

## Where your files are

| What | Where |
|---|---|
| Settings, saves, logs, bug dumps | Linux: `~/.local/share/SkyPC/ExplorersOfSky`; Windows: `%APPDATA%\SkyPC\ExplorersOfSky` |
| The same, portable | put a file named `portable.txt` next to the program (next to the `.AppImage`): a `data` folder beside it is used |
| The same, from RecompLauncher | `recompdata` in the game's folder in your Recomp Library (the launcher backs up and cloud-syncs `saves`); the first start there copies in the saves and settings from the folders above |
| The game's save | `saves/cfie.sav` in that folder (the cartridge's own save) |
| The log | `logs/skypc.log` |
| Achievements | `achievements.txt` (what you unlocked; RecompLauncher keeps its own copy for its profile) |

On the start screen, Settings → Game files → *Open data folder* opens it, and *Set up again* rebuilds the game.

## Controls

| DS button | Keyboard | Gamepad (Nintendo positions) |
|---|---|---|
| D-pad | Arrow keys | D-pad, left stick |
| A / B / X / Y | X / Z / S / A | Right / bottom / top / left face button |
| L / R | Q / W | Shoulder buttons |
| Start / Select | Enter / Right Shift | Start / Back |
| Touch screen | Mouse | (not needed) |

Every button and every hotkey can be rebound: F1 → Settings → Input → Configure Inputs (hold Shift with a key for a
Shift hotkey). The menu works with the mouse, the keyboard (arrows, Enter, Q/E for tabs) or a gamepad.

## Hotkeys

**H** in the game, or Settings → Input → Hotkeys, lists every hotkey with its current key.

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
| Speed-up | Tab | The game runs faster while on (2x to 8x, Settings → Game) |
| Dungeon speed | D | Walking, messages and animations in dungeons, 1x to 4x |
| Use move 1-4 | 1-4 | In a dungeon: the leader uses that move |
| Auto-explore | E | In a dungeon: the leader explores the floor on its own |
| Cheats | Page Down / Page Up / End | In a dungeon: onto the stairs / team +5 levels / last floor |

With *L + A/B/X/Y use moves* on (Settings → Game → Gameplay options), holding L in a dungeon and pressing A, B, X or Y
uses move 1-4. This replaces the game's own L + A (set move) and L + B (message log); L + R still throws.

## Problems?

- **The ROM is rejected**: it has to be exactly the dump in the table above; the start screen shows its SHA-1 next to
  the expected one.
- **The game fails to build**: Settings → Game files → *Set up again*; `logs/skypc.log` says why.
- **Anything else**: F1 → *Bug dump* (describe what happened; the dump stays on your PC), then open an
  [issue](https://github.com/AiODillen/SkyPC/issues) with the dump, the log, a screenshot and what you did.
