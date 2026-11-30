<div align="center">

# SkyPC

**Pokémon Mystery Dungeon: Explorers of Sky, running natively on your PC.**

[![Latest release](https://img.shields.io/github/v/release/AiODillen/SkyPC?include_prereleases&label=download)](https://github.com/AiODillen/SkyPC/releases)
[![Build](https://github.com/AiODillen/SkyPC/actions/workflows/build.yml/badge.svg)](https://github.com/AiODillen/SkyPC/actions/workflows/build.yml)
[![License: GPL-3.0-or-later](https://img.shields.io/badge/license-GPL--3.0--or--later-blue)](LICENSE)
![Platforms: Windows, Linux, Steam Deck](https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20Steam%20Deck-informational)

**[Download](https://github.com/AiODillen/SkyPC/releases)** · [Features](docs/FEATURES.md) · [Player guide](docs/PLAYING.md) ·
[Building](docs/BUILDING.md) · [Contributing](CONTRIBUTING.md) · [Credits](docs/CREDITS.md)

<img src="https://github.com/AiODillen/SkyPC/releases/download/v0.5.5-alpha/1-guild-talk-16x9.png" alt="The guild front in 16:9 with the port's own talk box" width="860">

</div>

SkyPC is a native port of the 2009 Nintendo DS game. It is not an emulator running the game: the game's ARM code is
*statically recompiled* to C and compiled on your PC from **your own ROM**, with
[melonDS](https://github.com/melonDS-emu/melonDS) supplying the rest of the DS hardware. Because the port runs the game's
code itself, it can change how the game looks and plays: widescreen that shows more of the world, its own HUD and menus,
and quality-of-life options from the SkyTemple community.

> [!WARNING]
> **Early alpha.** The game plays from the title screen through the opening, Treasure Town and the first chapters,
> with sound and saves. Nobody has played it to the end yet, so expect rough edges and back up your save.

> [!IMPORTANT]
> **The game is not included.** This repository and its releases contain no game code, graphics, sound or text. You
> need your own dump of the **European** release (more below).

## Highlights

- **One screen, widescreen.** The two DS screens become one picture at 16:9 or 21:9 (up to 32:9). Towns, maps and
  dungeons are drawn *past* the DS's screen edges: more of the world, not a stretched picture.
- **A HUD and menus made for a PC.** Team cards, the minimap and a mission tracker on screen; menus, dialogue, shops and
  the bag redrawn at full resolution and clickable with the mouse.
- **Less waiting.** Speed-up (Tab), dungeon and text speed up to 4x, no tutorial tips, skipping cutscenes you've seen,
  appraising all boxes at once.
- **Modern controls.** Full gamepad play, everything rebindable, the mouse as the stylus, moves on keys 1-4 or L + a
  face button, auto-explore (E).
- **Optional gameplay tweaks** from SkyTemple patches: complete team control, Exp. Share, push allies, choose your
  starter, and more. All off by default: out of the box it plays like the DS.
- **Bug dumps.** F1 → *Bug dump* saves a screenshot, your description and a replayable checkpoint.

The full list is in **[docs/FEATURES.md](docs/FEATURES.md)**.

<table>
  <tr>
    <td width="50%"><img src="https://github.com/AiODillen/SkyPC/releases/download/v0.5.5-alpha/2-dungeon-hud-16x9.png" alt="A dungeon at 16:9 with the team cards, minimap and battle log"></td>
    <td width="50%"><img src="https://github.com/AiODillen/SkyPC/releases/download/v0.5.5-alpha/4-dungeon-menu-tracker.png" alt="The dungeon menu with the mission tracker"></td>
  </tr>
  <tr>
    <td align="center">Dungeon HUD and battle log at 16:9</td>
    <td align="center">Dungeon menu with the mission tracker</td>
  </tr>
  <tr>
    <td colspan="2"><img src="https://github.com/AiODillen/SkyPC/releases/download/v0.5.5-alpha/3-dungeon-21x9.png" alt="The same dungeon at 21:9, showing more of the floor"></td>
  </tr>
  <tr>
    <td colspan="2" align="center">The same moment at 21:9: more of the floor, not a stretched picture</td>
  </tr>
</table>

<sub>Screenshots are of the game © Nintendo / The Pokémon Company / Spike Chunsoft, shown to illustrate the port; they
are hosted on the release page, not stored in this repository.</sub>

## Quick start

1. **Get your ROM.** Dump the game from your own cartridge. Only this dump is supported so far (USA and Japan are
   planned):

   | Region | Game code | SHA-1 |
   |---|---|---|
   | Europe | C2SP | `c838a5adf1ed32d2da8454976e5b1a1aa189c139` |

2. **Download** the package for your system from [Releases](https://github.com/AiODillen/SkyPC/releases):
   - **Windows:** extract the zip to a folder you can write to (not Program Files) and run `skypc.exe`.
   - **Linux / Steam Deck:** make the `.AppImage` executable and run it (glibc 2.35 or newer).
3. **Choose your ROM** on the start screen. The game is built on your PC in a minute or two, once; nothing else to install.
4. Pick a preset (*Original* or *Enhanced*) and press **Play**. **F1** opens the menu, **H** lists the hotkeys.

Controls, where saves are kept and troubleshooting: **[docs/PLAYING.md](docs/PLAYING.md)**.

## Status

- Regions: Europe works; USA and Japan are planned.
- Platforms: Windows and Linux (Steam Deck included); macOS later.
- Story: played into chapter 3, no full playthrough yet.
- The native menus and world renderer are on by default and still being extended.

Known bugs and open checks are in [docs/USER_CHECKS.md](docs/USER_CHECKS.md); the development log is
[docs/EOS_STATUS.md](docs/EOS_STATUS.md). Found a problem? Make a bug dump (F1 → *Bug dump*) and
[open an issue](https://github.com/AiODillen/SkyPC/issues).

## For developers

- **[docs/BUILDING.md](docs/BUILDING.md):** build from source, the project layout, release packages
- **[CONTRIBUTING.md](CONTRIBUTING.md):** the copyright guard, tests, pull requests
- **[docs/README.md](docs/README.md):** every technical document (architecture, testing, native renderer, handoff)

> [!NOTE]
> **Made with heavy use of AI.** Most of the code, documentation and testing was done by AI coding assistants (Anthropic's
> Claude through Claude Code, and OpenAI's Codex), directed and play-tested by the maintainer. Review it with that in mind
> before reusing it.

## Credits

SkyPC is a fork of [FFCCEOT-Recomp](https://github.com/JonathanDC64/FFCCEOT-Recomp) by JonathanDC64, whose recompiler,
runtime, setup, packaging and interface it builds on. It uses [melonDS](https://github.com/melonDS-emu/melonDS) for the
DS hardware, function names and layouts from [pmdsky-debug](https://github.com/UsernameFodder/pmdsky-debug) and
[pret/pmd-sky](https://github.com/pret/pmd-sky), and ideas from [SkyTemple](https://github.com/SkyTemple/skytemple-files),
the EoS community patch authors and [eos-eu-speedup](https://github.com/steph-lion/eos-eu-speedup). Everyone is listed in
**[docs/CREDITS.md](docs/CREDITS.md)**.

## Legal

Pokémon Mystery Dungeon: Explorers of Sky is © Nintendo, The Pokémon Company and Spike Chunsoft. Pokémon is a trademark of
its owners. This project is not affiliated with or endorsed by them. Do not ask for ROMs in the issues.

SkyPC is licensed under GPL-3.0-or-later; see [LICENSE](LICENSE), [NOTICE.md](NOTICE.md) and [docs/LEGAL.md](docs/LEGAL.md).
