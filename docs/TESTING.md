# Testing: scenarios, perf logs and frame hashes

How to reproduce a performance or visual problem, measure it, and check that a change fixed it (or broke nothing else).
Everything here runs on your own machine with your own ROM and save: no game data is ever committed (docs/LEGAL.md).

## The idea

The emulation is **deterministic**: the same save, the same settings and the same input give the same game, frame for
frame (the DS clock starts at 2000-01-01 on every boot, and the program feeds the game its input once per emulated
frame). So a problem does not have to be described: you *record* the input that leads to it, once, and anyone with the
same save can replay it any number of times, faster than real time, with measurements switched on.

Portable emulator savestates are not supported: melonDS serializes the emulated console, but the recompiled game's
live host fiber stacks and continuations are outside that state (docs/ARCHITECTURE.md). A replay boots the game, but
can load an in-game save or dungeon quicksave to skip the quiz and opening story.

## EoS dungeon checkpoint

A local EU Beach Cave B1F quicksave is kept at `scenarios/eos-beach-cave/start/game.sav` (git-ignored).
From `port/`, resume it without modifying the baseline:

```sh
EOS_SAVE=scenarios/eos-beach-cave/start/game.sav bash tools/eos_smoke.sh tests/eos_resume_smoke.txt 9001 /tmp/skypc-resume 600 --scale 1
```

The game resumes the dungeon by frame 4800; the smoke ends at 9001. Extend `tests/eos_resume_smoke.txt` for subsequent
tests, using frame numbers relative to this new boot. The helper always passes `--read-only-save`, so consuming the
quicksave or saving during a test cannot change the baseline. Use a separate copy when testing save writes.

To regenerate the checkpoint with your own EU ROM and no existing save at the target path:

```sh
cat tests/eos_opening_smoke.txt tests/eos_quicksave_tail.txt > /tmp/eos-create-checkpoint.txt
mkdir -p scenarios/eos-beach-cave/start
build/game/skypc "../Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds" --input-script /tmp/eos-create-checkpoint.txt --save-file scenarios/eos-beach-cave/start/game.sav --unpaced --scale 1 --exit-after-frames 76001
```

This selects Rest → Quicksave → Yes after the opening replay. Let the run exit normally to flush the save to disk.
The tested save is 131072 bytes. Save files, screenshots and extracted state stay local; commit only scripts and docs.

## Beach Cave completion and normal-save tests

`tests/eos_beach_cave_smoke.txt` starts from the Beach Cave checkpoint, traverses B1F-B4F, defeats Koffing/Zubat,
and returns to ground mode. Run it for 45001 frames with the helper. Useful shots: B2F at 7800, B3F at 10200,
B4F at 17400, boss combat at 25800, post-victory dialogue at 29400, beach at 39000.

Two more local checkpoints now exist (all are 131072-byte cartridge saves, not emulator savestates):

| Scenario | State | SHA-256 |
|---|---|---|
| `eos-drenched-bluff` | First guild job, B1F quicksave | `8ad5eb47e8de7bc456cd12dcd7ea397cf4925e0539ae75be17032afe4c9e506f` |
| `eos-guild` | Crew Room normal save; Beach Cave cleared, team registered | `c39d9e9b342b99a8c18f891bf9c1cd7af6114f027a414be44a0a680e59d1c79c` |

Use `EOS_SAVE=scenarios/eos-guild/start/game.sav` with `tests/eos_resume_smoke.txt` for ground-mode or layout tests.
The tested fresh-process reload reaches the Crew Room by frame 6000 and completes 9001 frames without modifying the file.

To regenerate the Drenched Bluff checkpoint, concatenate `tests/eos_beach_cave_smoke.txt` and
`tests/eos_guild_checkpoint_tail.txt`, start with a **copy** of the Beach Cave save, and run the concatenated script
for 100001 frames with a writable `--save-file`. It registers the team, follows Chatot's introduction and quicksaves
in Drenched Bluff. That job is not cleared by this setup.

`tests/eos_ground_save_smoke.txt` tests normal saving from a **writable disposable copy** of that Drenched Bluff save:
intentionally retreat, return to the bedroom, step off/on the bed, select Save and Return to Top Menu. Run for 24001
frames, then quit normally to flush the save. Shots at 17400 (Save completed) and 24000 (Crew Room record) verify it.
The normal save menu defaults to Don't Save; one Up selects Save and Return to Top Menu. Loading the resulting file
in a fresh process verifies persistence. The read-only helper can exercise the UI, but cannot persist the new save.

## A scenario

`tools/scenario.py` keeps scenarios in `scenarios/` (git-ignored):

```
scenarios/NAME/start/      cfie.sav, cfie.wfc, settings.ini exactly as the recording began (never changed afterwards)
scenarios/NAME/rec.txt     the recorded input
scenarios/NAME/notes.md    yours
scenarios/NAME/results/    one folder per replay
scenarios/config.json      optional: {"exe": "...", "rom": "...", "data_dir": "..."}
```

Replays and recordings run in a scratch data folder made from `start/`; your real save and settings are never touched
(and the real game folder is linked, not copied).

### Record

```
python tools/scenario.py record water-lag --save path/to/cfie.sav
```

- Starts the game from a *copy* of that save (default: your real one) with your current settings, and records every frame.
- Play to the problem. **Press F12 where it shows** (as often as you like; a toast confirms). Marks tell the analysis
  which part of a long recording to look at. Then quit the game normally.
- A development build needs the ROM: `--rom "path/to/Explorers of Sky.nds"` (or `rom` in `scenarios/config.json`).
  Otherwise `--data-dir` is the folder the setup wizard built the game in (default: the usual one).
- What the recording does *not* contain is what changes between machines: it holds the input, not the picture.

The recording is a text file (the format is described in `game/src/input_script.hpp`). It begins with comments that say
what it needs, and a replay refuses to run with other emulation settings (`--ignore-require` overrides):

```
# skypc-recording 1
# rev 0.1.0 (e25b912)
# save cfie.sav 524288 bytes, crc32 1a2b3c4d
# require analog_movement=multiplayer aspect=0 cpu_speed=4 fast_loading=1 fast_saving=1 skip_logos=1
# mark 18240
10 press A 4
...
# warning: frame 9000: cpu_speed changed to 1: the replay drifts after this frame
```

Spell element picks (the right-stick radial or the number keys) are recorded as `spell N` (0-5, the gems top to bottom)
and replayed from it; a hand-written script can push the right stick with `rstick x,y [frames]` (percent, y down), which
opens the radial in screenshots too. The radial's sounds change the emulated memory like the menu's, so for state hashes
compare runs with the same setting.

The analog stick is recorded exactly (`analog x,y`), so a replay with a gamepad plugged in or a mouse moved gives the same
game: **a replay ignores the real keyboard, mouse and gamepad** (`--mix-real-input` adds them again). Changing an
emulation setting (CPU speed, fast loading, ...) in the menu while recording is noted as a `# warning:`.

### Replay and measure

```
python tools/scenario.py replay water-lag --label before          # unpaced, perf log and hashes
python tools/scenario.py replay water-lag --label after --exe other/skypc.exe
python tools/scenario.py replay water-lag --shots-at marks        # screenshots around the marks
python tools/scenario.py replay water-lag --paced                 # in real time, to see it
python tools/scenario.py replay water-lag --display-hz 144 --extra --display-rate
```

A replay runs until a little past the last mark. Each result folder holds `perf.csv`, `hashes.txt`, `shots/`,
`input.txt` (the recording as replayed), `stderr.log`, `meta.json` (exe, git revision, options) and `summary.json`.

```
python tools/scenario.py summary water-lag           # the latest result
python tools/scenario.py compare water-lag:before water-lag:after
```

`summary`: percentiles (mean, p50, p95, p99, max) of the emulation time, the frame interval, the present time, the GPU
time and the 3D blending time, the slowest frames with their numbers, and the same for the window around each mark.
`compare`: whether the emulated memory is identical, the first frame where the memory and where the picture differ,
a difference image at the first differing screenshot, and the timings side by side.

## What the logs contain

`--perf-log <file.csv>` (with `--perf-from-frame <n>` to leave the boot out): one row per emulated frame (`E`) and one per
picture shown (`P`; display-rate 3D shows several per emulated frame, `k` counts them). Times in milliseconds.

| column | meaning |
|---|---|
| `frame`, `kind`, `k`, `t_ms` | emulated frame number, `E` or `P`, which picture of the frame, time since the log opened |
| `emu_ms` | `E`: host time spent emulating the frame (without the frontend's pacing and presenting) |
| `present_ms` | `P`: time `present()` took: drawing, the overlay, the swap; with vsync it includes waiting for the refresh |
| `interp_ms` | `P`: time to blend the 3D for this picture (display-rate 3D) |
| `gpu_ms` | `P`: GPU time of the drawing (timer queries read a few presents late; empty where the driver has none) |
| `late_ms` | `E`: how late the pacing let the frame start (paced runs). `P`: how late the picture came against its refresh or timer |
| `steps` | `E`: instructions the interpreter ran |

An unpaced run measures how much work a frame is, not whether it keeps up: compare `emu_ms` with a DS frame (16.7 ms). A
`--paced` run measures the hitches a player would see (`late_ms`, the `frame_interval`).

`--frame-hash <file>`: one line per emulated frame, `frame state_hash picture_hash`. `state_hash` covers main RAM, both
work RAMs and the CPU clock, so it changes with anything the game computes; `picture_hash` covers the window as presented
(every picture of the frame), so it also changes with rendering. The first differing line between two runs says where
they part ways: a memory difference is the game going another way (other settings, another build, a nondeterminism bug);
a picture-only difference is drawing (widescreen, HUD, interpolation, shaders). The same build twice must give identical
files; runs at different `--display-hz` must give identical `state_hash` columns.

`--shots <dir> <from> <to> <step>` saves the window as `frame_000120.png`, ...; `<frame> shot file.png` in a script and
`--screenshot-at-frame` stay.

## Screenshot runs draw cheaply between the shots

An `--unpaced` run that has screenshots scheduled (`--shots`, `--screenshot-at-frame`, `shot` steps of an input script)
draws at 1x without interpolation and does not compose the window until 30 frames before each shot, then fully. On a
machine without a GPU this is 5 to 8 times faster. The window size, the picture's width (widescreen) and the game itself
are unchanged. The run says so in its log; `--full-quality` turns it off. The same applies to an `--unpaced` run with
an input script and `--exit-after-frames` but no screenshot (a test that only reads the log).

A `--ui-script` run stays at full quality, so on a machine without a GPU its `until:frame=N` waits need a generous
`timeout:` (about 15 frames a second).

Full quality throughout, automatically: paced runs, `--perf-log`, `--perf`, `--fps-probe`, `--frame-hash` (it hashes
every picture, so `scenario.py compare` stays meaningful), `--dump-movie-frames`, `--ds-compare`, `--record-input`,
`--report-at-frame`, bug-dump replays, and `--ui-script` runs (their sleeps are wall-clock and the interface only
advances when it is drawn). So `tools/ui_shots.py` is unaffected. `scenario.py replay --shots-at` leaves the perf and
hash logs off unless asked (`--perf`, `--hash`); `eos_smoke.sh` passes `--perf` only with `EOS_PERF=1`. Scenario tests
with `vram_growth` pass `--full-quality`.

After a change to drawing that carries state from frame to frame, check it again (saves in `scenarios/`):

```sh
./dev x python3 port/tools/shot_ab.py --exe port/build-rel/game/skypc --rom "$PWD/<EU>.nds" --out work/shot_ab
```

It runs boot, guild, town and two dungeon cases both ways and compares screenshots and `layout:` log lines
(`--warmup N ...` tries other warm-ups; `EOS_CHEAP_WARMUP=N` sets it for any run).

The offscreen video driver resizes properly through a patch to SDL (`third_party/CMakeLists.txt`): no Xvfb is needed
for `--resize-at-frame` or a UI script's `resize:`.

In unpaced test runs without `--ui-script` (also with `--full-quality`) popups and interface animations run on emulated
frames, not real time, so a picture does not depend on how fast the machine is.

## What breaks determinism

- A different save (`cfie.wfc` too: it holds the Wi-Fi friend code), a different ROM, or a different emulation setting
  (`# require` catches the setting ones).
- Another running instance (the wireless MAC depends on how many are running: run one at a time while you record and replay).
- Changing an emulation setting during a recording (noted as a warning); video settings only change the picture.
- A different window size changes `picture_hash` (it hashes the window), not the game.
- A different build of the program: the recording stays valid as long as the game logic is the same; comparing builds is
  what `compare` is for.

## By hand

The scenario tool is a thin wrapper; the options are all on `skypc.exe` (`skypc --help`, "testing"):

```
skypc.exe <rom.nds> --data-dir run --input-script rec.txt --read-only-save --unpaced --exit-after-frames 20000 \
         --perf-log perf.csv --frame-hash hashes.txt
```

`--no-settings` ignores `settings.ini`; `--save-file <copy>` uses another save; `--set-at-frame <n> key=value` changes a
setting mid-run (not CPU speed or fast loading). A script is one step per line, see `game/src/input_script.hpp`;
`python tools/scenario.py new-from-script NAME --script s.txt --save cfie.sav` makes a scenario from one.

## Checks that run without a ROM

`ctest` runs `test_input_script` (a recording read back gives the input it was made from, bit for bit; marks, warnings and
the `# require` check) next to the other unit tests; `tools/check_no_game_data.py` keeps saves and screenshots out of commits.

## Local bug reports and checkpoint reload

Open **F1 > Screenshot** to save a PNG under the data folder's `screenshots/`. **F1 > Bug dump** opens a multiline
form; **Create bug dump** writes `reports/bug-<timestamp>-<frame>/` and an adjacent ZIP. The folder contains
`screenshot.png`, `description.txt`, system/log information and a loadable `state.sky` checkpoint with its boot save,
console profile, input history and settings/viewport timelines. Nothing is uploaded. The save and console profile
are included in the report; review the report before sharing it. Settings > Interface > Data folder locates the data folder.

In the game, **F1 > Load dump** lists the newest local dumps; picking one restarts the program at that dump's checkpoint
(same as the command below with `--ignore-bug-state-version`).

Extract the ZIP, then run the same SkyPC build with the same ROM:

```sh
build/game/skypc "$R" --load-bug-state /path/to/extracted/state.sky
# Automated check, exits 0 only on an exact emulated RAM/clock match:
build/game/skypc "$R" --load-bug-state /path/to/extracted/state.sky --verify-bug-state
# Form, multiline description, standalone PNG, ZIP extraction and fresh-process reload regression:
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --test-dir build -R '^bug_report$' --output-on-failure
```

This is a **replay checkpoint**, not a melonDS `.mln` snapshot: native C/fiber stacks must be rebuilt by replaying
from boot. Loading runs unpaced and muted, pauses at the captured frame, checks main/shared/ARM7 RAM plus the emulation
clock, then offers Resume. Replay never writes cartridge saves, console profiles or player settings. A wrong build/ROM,
missing checkpoint files or a divergent replay is rejected. Long sessions take longer to reconstruct; external/network
activity and developer-only memory pokes or environment overrides are not captured and can cause a mismatch.
For developer verification of a fix, `--ignore-bug-state-version` permits a report from another build. It logs the
version difference; ROM and emulated RAM/clock verification still apply. Normal report loading retains the build check.
The local session input recording is removed on a clean exit; an interrupted process can leave one under `sessions/`.

**Driving a dump headless (coverage of later-story places).** `tools/eos_dump_run.sh DUMP POST_SCRIPT OUT END [STEP]` replays a dump
to its checkpoint (no dialog), then plays `POST_SCRIPT` (absolute frames after the checkpoint) and writes `OUT/frame_*.png` + `run.log`
(check `memory/clock MATCH`). The dump's own settings apply (the user plays with `interface.native_ui=supported`; the controls overlay can stay visible). Example: `EOS_UI_VANISH_TRACE=1 tools/eos_dump_run.sh ~/.local/share/SkyPC/ExplorersOfSky/reports/bug-20261031-025241-7893
tests/eos_town_bank_post.txt /tmp/skypc-bank 10100 100` = Treasure Town, Duskull Bank store/take (~5 min). The dump's `initial.sav` loads in
the Crew Room (the game saves only there), so it is no shortcut to town.
Extra game arguments after STEP pass through; `--set-at-frame N key=value` with N after the checkpoint applies (e.g. `interface.native_ui=off`
for the original look of the same scene).
`--ui-script FILE --ui-shots DIR` also works there: real/UI input reaches the game from the checkpoint on (the runner passes
`--mix-real-input`), e.g. `tests/eos_town_storage_open_post.txt` + `tests/eos_native_ui_collection_ui.txt` (native list clicks).


## Background audio / focus pacing

`SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --test-dir build -R '^background_audio$' --output-on-failure`
runs `tests/eos_background_audio.txt`: paced boot, focus loss for 300 frames, focus regain and a screenshot. It checks
real emulation/presentation counts and wall time, nonzero audio production while unfocused and resumed display redraw.
`focus:lost` / `focus:gained` in a UI script inject window events; they do not change the actual desktop focus.

For a listening check, restart the desktop build, let music play, switch to another window (also try covering/minimizing
the game), then return. The background window should still animate when visible, with continuous audio. The automated
check uses dummy audio and cannot verify the user's sound server/device. Optional diagnostics: `--audio-stats --perf-log
/tmp/audio-focus.csv`; the log marks `background, frame timer` / `foreground, display pacing` with transition frame numbers.


## Questionnaire wide-background flicker (user report fixture)

The local git-ignored `scenarios/eos-questionnaire-flicker/report/` is a copy of the user's report from build `f19e7b8`.
Its checkpoint is frame 6600; the reported error is alternating black bands at the sides of the questionnaire background.
From `port/`, with `R` set to the local EU ROM:

```sh
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy build/game/skypc "$R" \
  --load-bug-state scenarios/eos-questionnaire-flicker/report/state.sky \
  --ignore-bug-state-version --verify-bug-state --no-settings --data-dir /tmp/skypc-quiz-replay \
  --window-size 640x360 --shots /tmp/skypc-quiz-replay/shots 6560 6600 1
```

Require `frame 6600, memory/clock MATCH`, then inspect all 41 consecutive PNGs. Before the fix, each odd frame has black
side bands; after, both sides remain filled. In a 640x360 shot, rectangles x=0..40 / x=600..640, y=160..210 sample those
bands clear of the controls panel and menus. The central region x=84..556, y=150..350 remains pixel-identical to the
original replay. `--verify-bug-state` exits at the checkpoint; omit it to pause there and offer Resume.

Root cause: comparing the latest map-camera scroll against scanline scroll values from a different frame classified
an actual map BG as a UI layer every other frame. The ground hook now marks the physical BG by its tilemap-buffer
identity and hardware scroll register, independently for both engines. The shader uses that stable mask.
