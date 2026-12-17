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
| Online account (once made) | `online_key.bin` (your account: never share it or put it in a bug report); `online_key.bin.forgotten-*` (an account you set aside: never share it either); `online_account.json` (your tag) and `pins.json` (other players' keys), plain lines of text despite the names |
| Online sessions | `online_relay_*.bin`, `online_e2e_*.bin` (session keys: never share them); `online_scratch/` (requests on their way) |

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

## Online play

Playing together over the internet goes through a `skypc-server`. There is no public server and the addresses are empty
by default: you need the addresses of one that somebody runs ([operator run-book](../server-rs/docs/RUNBOOK.md)).
This is new and has not been played over a real network yet. (The switches in Settings → Online are for item histories and
teams, not for playing together.)

**Set up.** Open the **Online** window: **Settings** → **Online** tab → **Account, friends and games** (Settings is on the start screen too), or F1 → **Online** in the game.

1. *Settings* tab: switch *Online play* on, enter the *Server address* (`https://...`) and the *Relay address*
   (`host:port`). *Signing name* stays empty unless the server's operator gives you one. *Test connection* checks the
   server address only, not the relay.
2. *Account* tab: type a name (1 to 10 letters or digits), *Create account*. No e-mail, no password. You get a tag such
   as `Riolu#1234`.
3. Save the recovery key: the game offers it once, right after the account is made, and *Account* → *Show recovery key*
   shows it at any time. The key on your computer is the only credential. The recovery key is the only way to get the
   account back, or to move it to another computer (*Import from clipboard* / *Import from a file*, which replaces the
   account there). Whoever has it can be you.

**Playing.** All players need the same SkyPC version and ROM; up to four.

- *Friends*: add by tag, the other accepts. A new account has to wait 30 minutes (the server's default) before it can
  send friend requests or list a game publicly.
- *My game* → *Open my game* lists your game; others use *Find a game* → *Ask to join*, or you invite a friend. *My
  game* also shows who asks and who is in, with *Remove from game* and *Leave the game*.
- The mode is the host's (Co-op window → *Mode*). **Seamless**: open or join at any time; you meet in town, and into a
  dungeon the others come only when you set out and they vote to join. **Story together**: open and join on the start
  screen; the guest plays the host's save. The places are the *Players* of the Co-op window, and the game comes off the
  list once it has begun: nobody can join after that.
- **Nobody joins a dungeon that is already running.** If your connection is gone for more than about 30 seconds, or your
  game restarts, you are out and join again as new; you do not get your place in a running dungeon back.

**What is shared.**

- The server and its relay see your IP address. The other players are not given it: all game traffic goes through the
  relay. The server does not store it.
- Game data between players is end-to-end encrypted: the relay forwards it and cannot read it. The first time you meet a
  tag, your game takes the key the server names for it and remembers it; if it changes later, you are warned and can
  trust the new one or leave.
- The server keeps your public key, your tag, friends, blocks and reports. Friends see your status (online, in town, in a
  dungeon, open game) unless you choose *Appear offline*, for everyone or for one friend. With a US or JP ROM they see
  only "online".
- A listed game shows its preset title, tags and free places, and your tag only with *Show my tag* on. **Players you
  accept see your tag either way.** There is no chat and no free text.
- Reports only mute (the player's public games are hidden for a while); they never ban by themselves.

**Deleting the account.** *Account* → *Delete account* removes the account and friends on the server and the key on this
computer. It does not lift a ban, and the server keeps reports about the account for a while (30 days by default).
*Forget this account* (shown only when the server does not accept the account) sets the key aside in the data folder
(`online_key.bin.forgotten-...`) and tells the server nothing. A server that refuses the account can also mean a wrong
*Server address* or *Signing name*: check *Settings* first. To get a set-aside account back, rename the file to
`online_key.bin` while the game is closed.

## Problems?

- **The ROM is rejected**: it has to be exactly the dump in the table above; the start screen shows its SHA-1 next to
  the expected one.
- **The game fails to build**: Settings → Game files → *Set up again*; `logs/skypc.log` says why.
- **Anything else**: F1 → *Bug dump* (describe what happened; the dump stays on your PC), then open an
  [issue](https://github.com/AiODillen/SkyPC/issues) with the dump, the log, a screenshot and what you did.
