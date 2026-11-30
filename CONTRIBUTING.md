# Contributing to SkyPC

Issues and pull requests are welcome.

## Reporting a bug

Make a bug dump in the game (F1 → *Bug dump*: it saves a screenshot, your description and a replayable checkpoint), then
open an [issue](https://github.com/AiODillen/SkyPC/issues) with the dump, `logs/skypc.log` and what you did. Where the
log is: [docs/PLAYING.md](docs/PLAYING.md#where-your-files-are). Do not ask for or attach ROMs.

## Pull requests

1. Build from source: [docs/BUILDING.md](docs/BUILDING.md).
2. **Install the copyright guard first:** `python tools/check_no_game_data.py --install-hook`. It refuses a commit that
   contains anything of the game. No ROMs, generated C, saves or game art may be committed; only facts about the game
   (addresses, sizes, names). What may be committed: [docs/LEGAL.md](docs/LEGAL.md).
3. New dependencies or copied code need a GPL-3-compatible licence and a row in
   [docs/LICENSING.md](docs/LICENSING.md).
4. Run the build and `ctest` before you open a pull request; the scenario tests are described in
   [docs/TESTING.md](docs/TESTING.md).

How the port works and where to start: [docs/README.md](docs/README.md) (start with
[HANDOFF.md](docs/HANDOFF.md)).

## A note on pret

Function names and layouts come in part from [pret/pmd-sky](https://github.com/pret/pmd-sky). SkyPC is not part of pret;
do not send anything from here there, since pret does not accept AI-written work.
