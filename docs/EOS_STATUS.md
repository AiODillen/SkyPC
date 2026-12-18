# Explorers of Sky port status

## 2026-12-18: no well menu (owner)

The in-game well menu (plan 3) is dropped: the game menu (F1 > Online) and Settings > Online are enough. Wherever the online
design mentions the well, that part is not built.

## 2026-12-18: co-op turn indicator (branch `online`)

**Done** (owner: "hard to understand what happens move-order wise"; design in `docs/COOP.md` "Turn indicator")
- A pill at the top centre of co-op / seamless dungeons with 2+ players: headline + a chip per player (colour, number, nickname,
  state). Never in town or alone. Setting `interface.turn_indicator` (Settings > Interface, default on). Picture only.
  `YOUR TURN` / `Waiting for Player N (NAME)` / `PLAYER N: NAME` (one PC) / `Free roam: walk freely` / `Moves resolving...` /
  `Player N is answering a question` (`You are answering...`) / `Player N (AI)`; chips done, choosing, waiting, no turn, AI, free.
- State: `game/src/coop_turn.{hpp,cpp}` (pure; ctest `turn_state`, 6-frame hold). New records only, nothing reads them into the
  game: `cfie::coop_input_phase`, `coop_acts_mask` (`coop::fraction_acts`), `turns::answering_player()`, `turns::gone()`.
- Seen (software pictures, 1280x720 and 512x384, looked at): free roam; P1 choosing (sky-blue frame, `PLAYER 1: aaaaaaaaa`); P2 choosing
  (orange frame, P1 chip dimmed `done`); moves resolving; the pill hidden under the dungeon menu and back after it (P1's and P2's menu);
  a guest's own character chip reads `Guest`; classic netplay (`netplay_rooms`): host `YOUR TURN` -> `Waiting for Player 2 (Piplup)`,
  guest the mirror image, same frames; seamless `--recruit`: the asked player `You are answering a question`, the other `Player 2 is
  answering a question`; seamless after a player left `[free,AI]`.
- Tests: `turn_state`, `overlay_layout` (pill, all sizes/aspects), `settings`, scenarios `coop_fight` / `coop_free_roam` / `coop_two_players` /
  `coop_one_player` (trace expects + pictures), new `coop_turn_menu`, `coop_guest_character`, `netplay_rooms` (`--expect-host/--expect-guest`),
  `netplay_loopback`, `seamless_test.py --run` (a free-roam state with N chips in every log; `--recruit`: the answering state per side).
- Run (this Linux box, `build-rel`): `ctest -E "scenario|netplay_town|scene_layout_table|background_audio|seamless_four"`: **86 of 86 passed**
  (incl. `netplay_rooms` with the pill expects, `seamless_run/leave/recruit/learn/...`); `ctest -R scenario_coop`: 6 of 6 passed (goldens made
  fresh with `--update`). One earlier full run had `seamless_leave` fail ("turn 25: strayed"): the indicator then still called
  CalcSpeedStageWrapper (which stores its result); now it only reads the stored `speed_stage` (checked equal to the called value in a
  fight run, value 1 only), and `seamless_leave` passed twice since. Cause not proven; `seamless_*` are paced and known to be flaky.
- **Pictures changed:** the dungeon pictures of the co-op scenarios now show the pill: their `scenarios/goldens` (git-ignored) need
  `--update` on your machine (this worktree had none; mine were written fresh).

**Broken / open**
- Not verified: three or four players (chips for 3-4 not seen in a picture; `seamless_four` not run), a real remote guest's `(AI)` state in
  classic (guests do not learn who left; host shows it), real network, Windows/macOS, a real eye on readability. USER_CHECKS "Turn indicator".
- The pill hides under the dungeon menu (top centre); the game's own windows then say who acts. A seat that left: classic host steers it
  although the pill says `(AI)`.
- Not built (owner): turn timeout / "follow me": a thinking player still holds the round.
- `docs/superpowers/plans/2026-12-15-online-well-menu*.md` in this worktree are another agent's uncommitted work, not part of this.

**Next**
- Owner: look at the pill in a real two-player dungeon (USER_CHECKS), tell me size / wording / hiding changes.
- If wanted: move the pill aside instead of hiding it under menus; per-seat online account tags in the chips (needs the seat of other joiners).

## 2026-12-16 (2): online client: docs, checks, test run (branch `online`)

**Done** (plan `docs/superpowers/plans/2026-12-15-online-client.md`: libsodium, signed API client, end-to-end relay link,
Online window, play through `server-rs/`, old relay removed, docs)
- Player docs (PLAYING "Online play", FEATURES), USER_CHECKS "Online client", LICENSING rows checked (libsodium and every
  direct crate of `skypc-server` have one), plan 3 stub `docs/superpowers/plans/2026-12-15-online-well-menu.md`.
- Run of 2026-12-16 on the code of 03c8ad4, this Linux box:
  - `cmake --build build-rel`, then `ctest --test-dir build-rel -E scenario`: 87 tests, **85 passed, 2 failed** (below).
    Passed among them: all 16 `online_*` (with `online_interop` against the real server), `netplay_online`,
    `netplay_online_leave`, `netplay_online_kick`, `seamless_online`, `seamless_four`, `background_audio`, `ui_smoke`.
  - Failed, both on the known baseline: `scene_layout_table` (golden pictures absent); `netplay_town` (also alone: the guest
    is in team place 1, the test expects place 2; co-op teams have no AI partner since 13a7db9 of 2026-12-11, so the
    expectation looks stale). The `scenario_*` golden tests were left out by `-E scenario`.
  - Smoke, 600 frames with the EU ROM on `build-rel`: exit 0, the screenshot shows the opening scene.
  - `./dev server test`: **408 passed, 0 failed**, 11 ignored (load and soak runs). `./dev server deny`: ok.

**Broken / open**
- **Not verified:** online dungeon runs, a real network or NAT, a relay host name, three or four players online, the UI
  flows by hand (start screen, invite accept, remove, leave, pin-change accept, toasts in play), Windows and macOS builds.
  The new Winsock and WinHTTP code has never been compiled. No server is deployed.
- Nobody joins a dungeon that is already running (co-op: nobody joins later; seamless: only at the dungeon-start vote).
- Two settings are called "Online": Settings > Online (item histories, `server/`) and the Online window (`server-rs/`).
- Small, known: ending a session can block up to 2 s; the E2E
  state file is synced on the game thread; relay names are IPv4 only; `seamless_four` is flaky.

**Next**
- **Reconnecting to a running dungeon (owner requirement, 2026-12-16), not built.** Both modes (co-op and seamless), also
  after a crash or restart: the AI holds the character meanwhile and the returning player takes the controls back. Today
  a drop under 30 s stalls and resumes; a longer drop or a restart means out. Needs its own design: how the returning game
  gets onto the same floor state (snapshot or replay, to be tested).
- Owner: deploy the server, then the USER_CHECKS "Online client" list. Plan 3: in-game well menu (spike first).

## 2026-12-16: online play through the new server (branch `online`)

**Done**
- The game plays through `server-rs/` (`docs/COOP.md` "Online play"): Open my game, Find a game, invitations; seamless at
  any time, story together from the start screen. `game/src/online_play.{hpp,cpp}` drives `skyonline::RelayLink` as the
  netplay session's carrier. Join/invite toasts, players in "My game" (remove/leave), presence status.
- Removed: `--coop-relay`, room codes, `coop.relay`, `server/skypc_relay.py` and its test and Dockerfile. LAN
  (`--coop-join address:port`) is unchanged.
- Server: `join_accepted` now carries the host's tag (deploy the server before the clients; nothing is deployed).
- ctest `netplay_online` and `seamless_online` pass: two game processes through a local `skypc-server` on loopback.

**Broken / open**
- Not tried over a real network, on Windows or macOS, or by a person. Story together online from the start screen's UI is
  not covered by a test (the test uses `EOS_ONLINE_TEST`).
- No reconnect to a running game after a restart or after 30 s of silence (owner asked for it 2026-12-16: own design).

**Next**
- Design reconnecting to a running dungeon (co-op and seamless).

## 2026-12-13: online server image, run-book, licensing (branch `online`)

**Done**
- `server-rs/Containerfile`: static musl build on `FROM scratch` (6.8 MB), user 65532, one volume `/data`; checked by
  `./dev server image-test` (read-only root, `/healthz`, one signed request, admin CLI inside, SIGTERM exit 0).
- `GET /healthz` (no auth, no store access); `skypc-server admin backup <path>` (`VACUUM INTO`, mode 0600, refuses an existing target).
- `server-rs/deploy/`: systemd unit, example configs (every key; a test keeps them in step with `config.rs`), nginx and Caddy snippets,
  nftables (`notrack`, fragments), sysctl, `THIRD-PARTY.txt`. `server-rs/docs/RUNBOOK.md` rewritten as one operator run-book.
- `docs/LICENSING.md`: server licence statement, musl and build-stage rows. `./dev server deny` and `audit` pass (123 crates, no advisory).

**Open**
- The client side (plan 2) does not speak the new server yet; no server is deployed. Pre-launch checklist: RUNBOOK section 17.

## 2026-12-11 (5): seamless: questions and menu settings synced (branch `online`)

**Done**
- "Forget which move?" and yes/no questions: one player answers for all games. `--learn`: the answer arrived and the move
  lists were identical, the next question came up in both.
- Tactics, IQ skills and move settings go with each turn (not covered by a test of their own).
- Tests use a fixed dungeon seed (`EOS_TEST_RUN_SEED`).

**Broken / open**
- Shop buy/sell, recruit questions and the name keyboard are hooked the same way but **untried** (no scripted run reaches
  them): hooks.txt `eos_ask_*`.
- `--learn` does not show play going on after all questions: the blind key script cannot finish the chain of menus.
- Not played by hand or over a network.

**Next**: play it by hand on two PCs; try a shop and a recruit.

## 2026-12-11 (4): seamless runs use turn sync (branch `online`)

**Done**
- Lockstep and its drift are gone from seamless runs: only choices are sent (docs/COOP.md "turn sync"). Scripted runs
  with 2 and 4 players, stairs, clearing, story together, defeat and lost connection: same turns, no stray.
- Cheat keys are off in online play (owner).

**Broken / open**
- In-dungeon questions other than the stairs are not synced (list in COOP.md). Not played by hand or over a network.
- ctest `seamless_*` not rerun since turn sync.

**Next**: recruit / learn-move / shop prompts: owner of the turn answers, the others get the answer.

## 2026-12-11 (3): seamless, the open problem (branch `online`)

**Done**
- Vote window over the game; a story dungeon's scenes play for everyone (own story advances only if it was the next step,
  otherwise only watched); going straight on with the same company; money split; a joiner can lose the held item on
  defeat; progress from a second run in one session is kept. `seamless_story` and `seamless_leave` pass.

**Broken / open**
- **Runs drift now and then** (`coop: DESYNC`). 4 players, 2026-12-11: the three joiners agree, only the starter differs
  (dungeon PRNG and monsters from frame 2460). Likely (not proven): joiners reach the dungeon from another memory state
  than the starter, timing differs by a frame and a press lands differently. 2 players: rare (28 of 28 short runs clean).
- `--lost`, `--defeat`, `--on` of tools/seamless_test.py fail; a dungeon menu is often open at the end of unattended
  runs (opener unknown), so those tests prove nothing yet. Money split and defeat loss are untested.

**Next**
- Owner's decision (asked): everyone, the starter too, restarts from the same data at dungeon entry (as normal co-op),
  or keep the instant entry and hunt causes. Dumps: `SEAMLESS_DUMP=1 tools/seamless_test.py ...` (`EOS_HASH_DUMP`).

## 2026-12-11 (2): seamless play, first version (branch `online`)

**Done**
- One game per player on their own save, others visible in town; the player entering a dungeon asks, others join from
  their own town, run in lockstep, come home with XP; a same-chapter story visit advances the joiner's story. Co-op
  window has a Mode switch. Details and the list of what is missing: docs/COOP.md "Seamless".

**Broken / open**
- Not played by hand or over a real network; only 2 players, one dungeon (Mt. Bristle), one save pair per test.
- Joiners elsewhere in the story see no cutscenes; defeat costs joiners nothing; boss scenes in a run are untested.

**Next**
- Owner plays it (docs/USER_CHECKS.md). Then: defeat rules, scenes between floors, cutscenes with seen flags
  (`game/src/coop_run.cpp`, `main.cpp run_tick`).

## 2026-12-11: co-op: progress home, ready check, town walking (branch `online`)

**Done**
- A guest's XP, new moves and items (cleared dungeons) come home, partner levelled to match; kept when leaving midway.
- Online dungeons begin with a ready check.
- Guests walk their own Pokemon in town with own cameras; the host leads between maps. Seen with two processes: crew
  room, guild scene into a dungeon, Treasure Town and a second town map, no differences. Four in the crew room.
- 18 of 21 co-op tests pass; `scenario_coop_fight/free_roam/two_players` have no reference pictures in this worktree.

**Broken / open**
- Not played by hand; the full test suite has not been run on `online`. Guests cannot talk, shop or change maps alone;
  story scenes do not include them. A guest's "forget which move?" menu is answered by the host (unchecked).

**Next**
- The owner's checks in docs/USER_CHECKS.md; then merge `online` or take guests' talk/shops (`game/src/coop_ground.cpp`).

## 2026-12-10 (5): co-op for up to four players (branch `online`)

**Done**
- `game.coop_players` 2-4: turns, cameras, hosting, Co-op window; `netplay_four` passes (docs/COOP.md "Up to four players").

- Fights scale with 3-4 players (HP and enemy density, docs/COOP.md "Fights with more players"); not tuned by playing.

- A one-page bag per player (docs/COOP.md "Bags"); pick-up, use and dungeon end with guest items untested.

- Guests' own characters join the host's dungeons (docs/COOP.md "Own characters"); the host's team keeps its gains, and
  the guest's experience comes home with the partner levelled to match (ctest netplay_character).

## 2026-12-10 (4): co-op online, own camera per player (branch `online`)

**Done**
- Host follows team slot 0, guest slot 1; both see enemies, attacks, messages and items around their own Pokemon in
  different rooms, and the map is shared. `netplay_loopback`, `netplay_relay`, `netplay_rooms`, `coop_camera`, `netplay`
  pass. Details: docs/COOP.md "Own views online".
- Owner's fairness decisions recorded in docs/COOP.md ("Owner's decisions, 2026-12-10").

**Broken / open**
- The game's main menu opened with no button pressed after the warp cheat put the leader elsewhere (also on one PC,
  without netplay; USER_CHECKS bugs).
- Weather 1-7, dark floors and stairs pass (`netplay_dark`, `netplay_stairs`). Untested: thrown items and moves between
  rooms, camera pans, per-Pokemon vision effects (docs/COOP.md "Own views online").

**Next**
- 4 players with the fairness rules: start at `coop::owner` (game/src/coop_hooks.cpp, slots 0-1 hard-coded).

## 2026-12-10 (3): co-op Host / Join screens (COOP.md step 6)

**Done**
- Start screen > Co-op window, waiting screen with room code and Cancel (`COOP.md` "The Co-op screens"). Run here by
  `--ui-script`: window opens (keys), a relay room code shows and Cancel ends it; Host from the window restarts the
  program and a second one joins it. main merged in; `netplay_loopback`, `netplay_relay`, `ui_smoke` and the
  settings and online unit tests pass.

**Broken / open**
- Not covered by ctest: the screens. Not tried with a mouse or pad by a person (a scripted mouse click does not press
  the start screen's buttons, Settings neither), nor Join from the window, nor the "ended" message.
- The full suite was not run on this branch; not built on Windows or macOS; not pushed.

**Next**: two people on two machines (USER_CHECKS); deploying the relay waits for the owner.

## 2026-12-10 (2): co-op guest takes the host's settings, earns no achievements

**Done**
- The guest applies the host's settings line (`apply_emulation_settings`); settings files are left alone in a session.
  `netplay_loopback` and `netplay_relay` pass with a guest that starts with other text/dungeon speed and co-op off
  (run by hand with `--save`: this worktree has no test save, so ctest skips them).

**Next**: the Host / Join screen (COOP.md step 6).

## 2026-12-10: co-op netplay over loopback (COOP.md step 4)

**Done**
- `--coop-host` / `--coop-join`: two processes play one dungeon in lockstep; the guest's presses walk the partner.
  `netplay_loopback` passes here: equal state hashes at frames 600 and 1200, identical final picture. `netplay` unit test
  passes (also under ASan/UBSan). `netplay_relay` (the same through a local relay, by room code) passes. Details and limits: `COOP.md` "Netplay, step 4".

**Broken / open**
- Only these two tests and the build were run for this change, not the full suite. Not built on Windows or macOS.
- Not tried by a person or over a real network; not pushed.

**Next**: the Host / Join screen (COOP.md step 6), settings sent to the guest instead of matched by hand.

## 2026-12-09 (7): co-op relay server (branch `online`)

**Done**
- `server/skypc_relay.py` (`docs/COOP.md` Network): room codes, peer addresses for direct connection, UDP relay fallback,
  limits; protocol `docs/superpowers/specs/2026-12-09-coop-relay.md`. `server/test_relay.py` 25/25 (ctest `online_relay`),
  Docker image built and answered locally. Both services now stop at once on SIGTERM (`test_server.py` 42/42).

**Broken / open**
- No client: netplay (COOP.md build steps 4 and 6) is not built. Nothing is deployed. Choices marked **(call)** in the
  protocol doc were made while the owner was away.

**Next**
- Netplay over loopback (build step 4), then a client for the relay. Deploying either service: ask the owner.

## 2026-12-09 (6) Full suite on `online` (788912e)

**Done:** `./dev port test -j4`: 205 of 208 passed on the first run; the 3 failures (`scenario_coop_fight`, `scenario_coop_two_players`, `scenario_no_rescue_title`) were picture-only. Their references dated from 2026-12-01, before main's talk-box and camera layout changes (looked at the pictures: same scene, shifted framing and shorter talk box). References (git-ignored goldens) renewed; the three rerun green. No logic failure. Run was on the untagged commit.
**Broken / open:** unchanged: real cafe offer unverified (USER_CHECKS), forms shown as written base form, no toast for challenges.
**Next:** owner review of `online`; co-op plan for the `coop` branch if asked; `online` stays off `main`.

## 2026-12-09 (5): owner rulings: challenge loss is final; co-op rules (branch `online`; not built or tested yet)

**Done** 
- Owner: a lost team challenge is final (random dungeon each time, same as the scrapped friend rescue). `failed()` in
  `bounty_model.cpp` now lists any attempted bounty, so the job is removed in town like a wanted team's; unit test
  `attempted_challenges_are_failed`; `challenge_retry` became `challenge_lose` (expects `job removed (slot 0)`). Spec, plan,
  `server/README.md`, `USER_CHECKS.md` updated.
- Owner's co-op rules (4 players, own inventory, seamless outside dungeons, ready check before dungeons) recorded in
  `docs/COOP.md` (top) and project memory.

**Verified** (after the build): `bounty_model`, `scenario_challenge_lose`, `bounty_lose`, `bounty_two_jobs`, `bounty_elsewhere` pass; the
`bounty|challenge` run before the change (`../work/online-t5.log`) was 20/21, the one failure was the renamed `challenge_retry`.

**Broken / open**
- Not automated: a real cafe offer. Retry is no longer wanted.

**Next**
- Owner: review the `online` branch; the full suite has not run on it.

## 2026-12-09 (4): challenge quicksave scenario via test hooks (branch `online`)

**Done**
- Owner's rule: cheat the encounter together to save run time, but automate every test. New test hooks in `bounty_hooks.cpp`
  (the game's own HandleFaint): `EOS_TEST_BOUNTY_BEATEN=n` faints the first n challengers when a team has arrived;
  `EOS_TEST_BOUNTY_FINISH=1` faints all still up once a resumed floor is up.
- `challenge_quicksave` passes (restored (1), resumed (1), testing faints 1, won, reward 73); pictures looked at.
- Trap: with Complete Team Control on, X opens the bag and later keys go to the partner's turn; four B presses before the X
  (as `bounty_quicksave` has) bring the menu back. Replaces the slow draft (`../work/challenge_quicksave_draft.txt`).

**Broken / open**
- Still not automated: re-entering the room after a defeat (`challenge_retry` only checks the job stays), a real cafe offer.
- Co-op research (read-only, nothing built) is in the session's answer, not in a file.

**Next**
- Targeted ctest `bounty|challenge` after the hooks (`../work/online-t5.log`); a retry test needs a scripted way back into the
  dungeon from town (e.g. a test hook that re-runs the dungeon entry), then ask the owner about reviewing the branch.

## 2026-12-09 (3): challenge task 4 done except the quicksave scenario (branch `online`)

**Done**
- Targeted run `bounty|challenge|invasion` (`../work/online-t3.log`): 39/41; the two failures (`invasion_beaten`,
  `invasion_quicksave`) were pictures only (talk-box size of 0.6.9-3); looked at, references updated.
- Server test `test_a_second_result_is_refused_and_not_repeated` (42/42 server tests); the client already leaves a 400 out of
  its queue (`online.cpp`, `out.again`), no unit test for that (needs an HTTP seam).
- Settings help text for Bounties names challenge letters; `server/README.md` and `USER_CHECKS.md` (Verify: team challenges).
  `ctest -R 'online|bounty_model|bounty_director|ledger|job'` (`../work/online-t4.log`): 32/42; the 10 failures were 17 pictures
  only (0.6.9-3 talk boxes and layout, looked at); references updated, those 10 rerun: `../work/online-t4b.log`.

**Broken / open**
- `challenge_quicksave` is not in the tests: in a scripted run the leader's level-up messages swallow the quicksave menu keys
  and the fourth challenger's fight timing is hard to hold. Draft `../work/challenge_quicksave_draft.txt` (three beaten
  with `hp 1`, the fourth `30.400.1.1.200.200.500`). The resume path is the wanted team's (`bounty_quicksave` passes).
- A re-entry after a lost challenge, forms shown as their written base form, the toast: see (2).
- Not seen in a real game: the cafe's offer (USER_CHECKS).

**Next**
- Owner reviews the branch; decide about the quicksave scenario (needs a quieter script, e.g. a save made with the beaten
  challengers) before anything is merged. `main` has no online work.

## 2026-12-09 (2): challenge boss room, task 3 (branch `online`; targeted ctest still running at this commit)

**Done**
- Arrival: in a challenge room the three native monsters (one per written species, none twice) are dressed as members 1-3,
  the rest wait and are placed (`arrive_challenge`, `bounty_hooks.cpp`); message "Team X challenges you!". `floor_bounty`
  matches a challenge by the destination's species word (`dungeon+0x76E` = the letter's client). Lost: the job and bounty stay.
- Measured (`EOS_BOUNTY_TRACE=1`, new `room destination` / `room enemy` lines): the room spawns the three written species,
  behaviours 4-5. `EOS_TEST_BOUNTY_JOB=D:F:challenge` writes an accepted challenge (team of 3+).
- Scenarios (pictures looked at): `challenge_win` (4 members, all beaten, reward paid), `challenge_forms` (Deoxys Speed x2 +
  384 written as 418 418 383), `challenge_retry` (defeat: no job removed / forgotten in town).

**Broken / open**
- Forms: a member whose real form the job check refuses (Deoxys Speed) appears as the written base form (418), not as its
  real form: no hook found to spawn the real form (the outlaw hook `GetOutlawSpawnData` is not used for the room).
- `challenge_retry` does not walk back in: the scripted defeat writes no save, so a reload shows nothing and re-entering is
  not scripted. The arrival path ignores `attempted`, so the retry should arrive again (not tested).
- The "toast" of the plan is not done (message only). The ctest run of `bounty|challenge|invasion` (`../work/online-t3.log`)
  had not finished when this was committed; the three new scenarios passed alone.

**Next**
- Check `../work/online-t3.log`; then task 4 (server keeps the first result, quicksave in the room `challenge_quicksave`,
  settings help text, docs): plan `docs/superpowers/plans/2026-12-04-team-challenge-bounties.md`.

## 2026-12-09: 0.6.9-3 merged into `online`; challenge task 2 verified (branch `online`)

**Done**
- `main` (0.6.9-3) merged into `online` (docs/test_layout conflicts only); dev build compiles. `main` has no online work.
- Task 2 (a team of 3+ takes the cafe's challenge letter): `ctest -R 'bounty|challenge'` 17/17 after references updated
  (`../work/online-t2.log`, `online-t2b.log`). Looked at `challenge_letter/job_list` + `active`: title "A challenge from
  Charizard!", duel text, Challenger Charizard, Job Taken. Updated bounty_elsewhere/quicksave/win pictures: only the talk-box
  size from 0.6.9-3 changed.

**Broken / open**
- Tasks 3 (boss room) and 4 (online results, quicksave, docs) not started. No full suite run on `online`.

**Next**
- Task 3, step 1 (measure the room's spawns with `EOS_BOUNTY_TRACE=1`): plan `docs/superpowers/plans/2026-12-04-team-challenge-bounties.md`.

## 2026-12-10: cheap drawing between screenshots: identical to full quality

**Done**
- All 39 scenarios that draw cheaply, run in both modes on 47a66e1: 181 pictures, none differs by a pixel; no failure
  except the missing reference pictures. Scenario run time 45 min against 4 h 25 min at full quality (5.9x).
- Differences found on the way and their causes: popups/animations ran on real time and the interface stopped on
  skipped frames (`ui::advance_frame_time`, `skip_present`); restoring full drawing recalculated the internal
  resolution where a full run had not (`sync_video(true)`); a menu pixel row from renderer objects made late (UI drawn
  every 8th skipped frame).
- Tests without the `scenario` label: 37/38 (`background_audio` fails as before this change: this box is too slow).

**Broken / open**
- Auto internal resolution can lag a layout change (game behaviour unchanged; `USER_CHECKS.md` Bugs).
- No reference pictures on this box. Ones made with the wall-clock interface may differ in popups from new ones.

**Next**: on a machine with the reference pictures, run `ctest -L scenario` and look at popup differences.

## 2026-12-09: cheap drawing between screenshots (validating)

**Done**
- Unpaced screenshot runs draw at 1x, no interpolation, window not composed, until 30 frames before each shot
  (`main.cpp` `update_cheap`; `--full-quality` opts out). Also scripted `--exit-after-frames` runs with no shots.
- `tools/shot_ab.py`: boot, guild, town, two dungeons identical at warm-up 30 (boot differs at 24), 5x to 12x faster.
- Offscreen driver resizes through an SDL patch (resized = native size, 0 px different).
- Full ctest on this box (no GPU, no reference pictures): 85 passed or skipped; the failures are missing references,
  `background_audio` (also before this change: too slow), and two timeouts from slowness, since fixed
  (`achievements_dungeon_clear`: cheap now; `achievements_wonder_mail`: UI script timeout 600 s).

**Broken / open**
- Running: every cheap scenario again at full quality, pictures compared (`../work/scenario_ab/run.sh`,
  results `../work/scenario_ab/summary.txt`).
- No reference pictures here (`scenarios/goldens/`), so picture checks of the suite say nothing on this box.

**Next**: read `../work/scenario_ab/summary.txt`; any DIFFERENT line is a cheap-mode bug (compare the two PNGs).

## 2026-12-08 (10): 0.6.9-3 tested and released

- Full suite on c12ea15: 130/130 (second run 89 passed, 41 with reviewed picture changes; references updated; rerun 41/41).
- `fix/stacked-talk` into `main`, tag `v0.6.9-3-alpha`, pre-release on GitHub with Linux and Windows packages.
- Open: `USER_CHECKS.md` Bugs. The Windows build has not been run on Windows.

## 2026-12-08 (9): 0.6.9-3 preparation: open bugs (branch `fix/stacked-talk`, c12ea15)

**Done**
- Fixed: update check (releases address was empty; found 0.6.9-2 when asked as 0.6.8), job menu text size, text cut at 200 %
  interface size, short talk boxes with tiny / cut text, team summary over the Chimecho command menu and the moves view.
- First full suite (on 15c7ce3): 91/130, the 39 failures all reference pictures; all 184 looked at (`../work/cmp0693/`).
  Second full run on c12ea15 in `../wt/port-release` (`../work/rel-0693-ctest2.log`).

**Broken / open** (not fixed, `USER_CHECKS.md`): stacked job board pixel noise; chapter card leftover text (also in Show
original); two one-frame renderer glitches in the transition replay; actor at a DS edge hidden in a still cutscene; bars in
windows taller than 4:3; Umbriel fullscreen; Krabby bubbles and player reports 171681 / 165794 (not reproducible without data).

**Next**: review pictures changed since run 1, update references, owner decides about the open ones, then tag + publish.

## 2026-12-08 (8): no bands above or below; side text only where it fits, centred (branch `fix/stacked-talk`)

**Done** (owner's rules in `GOALS.md`; replaces (7))
- Stacked pairs are always the window's height; a pair wider than the window loses part of its widescreen sides.
- At a 720 px high window (scales): box beside the pair if >= 250 px are free (220 px box + margins), at most 67 % of the
  game's width, pair and box centred. Else the pair stays stacked and the normal DS-sized box sits on its screen.
- Name tag no longer covers the first line of a small box (12 px floor).
- Checked: ctest `menu_layout`, `layout`, `native_ui`; `../work/talk/after_stack3.png` (4:3 to 32:9), `after_set.png`
  (Stacked setting). `fit.py` long messages ran before the 12 px floor; looked at one sheet.

**Broken / open**
- Bands remain with the Side by side and Main + side settings and in windows narrower than 4:3 (filling them would cut DS content).
- The fallback box over a stacked pair is half scale (about 15 px text at 720): larger would hide more than the DS box.
- Stale scenario / scene-table references; dungeon boxes, top boxes, menus over a box not captured. Not on `main`.

## 2026-12-08 (7): game height first; side talk box at most 67 % of the game's width (branch `fix/stacked-talk`)

- Owner's priority rule (`GOALS.md`), replaces 80 % / 45 %. `menu_layout::side_talk`: the pair keeps its size while 0.4 window
  heights stay free beside it, shrinks only for that; box and portrait within the pair's height.
- Checked: ctest `menu_layout`, `layout`, `native_ui`; `../work/talk/after_stack2.png`: narrow scene full height at all four
  shapes; cave full at 21:9 / 32:9, about 90 % at 16:9 and 62 % at 4:3 (text smaller there to fit).
- My choice, owner to confirm: the 0.4 minimum column. Long messages re-rendered at 150 % (`fit.py`, 4:3 and 16:9 stacked): none overflows.
- Open as in (6): stale references; dungeon / top boxes / menus not captured; not on `main`.

## 2026-12-08 (6): talk boxes sized by the owner's rules, current design kept (branch `fix/stacked-talk`)

**Done**
- Owner: current design stays; only width and height follow vanilla (drafts N/S not used).
- One screen: box, plate, name tag and cut-in inside the game's drawn box, at the game's place (`menu_layout::talk_over`).
- Stacked: always beside the screens, 80 % of their width; wide pairs shrink (`menu_layout::side_talk`,
  `Presenter::set_scene_aside(x, max_w)`). The Stacked window layout keeps that room all the time.
- Talk box size: grows the text beside stacked screens; over one screen it has almost no effect (setting text says so).
- Checked: ctest `menu_layout`, `layout`, `native_ui`; pictures vs vanilla (`../work/talk/after_*.png`); 12 longest cutscene
  messages, one screen and stacked, 4:3 and 16:9, 100 and 150 %: none overflows (`fit.py`; looked at 3 of the 8 sheets).

**Broken / open**
- Scenario and scene-table references with talk boxes are now stale (not re-run, not updated). Needed before a release.
- Dungeon talk/message boxes, top-placed boxes and menus over a talk box: not captured.
- Over black stacked screens the box is still the old centred one (nothing to hide there).
- Not on `main`; 0.6.9-3 is still untagged and unpublished.

**Next**
- Owner tries it with `./dev game`; then update the references and ask about `main`.

## 2026-12-08 (5): talk box rules and drafts (no code change)

- Owner's rules recorded in `GOALS.md` (replaces the A/B width question below).
- Drafts N1-N3 (one screen) and S1-S3 (stacked): https://claude.ai/artifact/3cM5dG6jNFKvhVJvSUsiGC
  (`../work/talk/drafts.py`, PIL mock-ups over real pictures).
- Vanilla coverage, DS px: box window 16,136 224x40 (drawn about 235x49), portrait window 16,72 40x40 (about 47x47).
  Today's non-stacked box + cut-in covers about 20 % more: it breaks the rule.
- Next: owner picks one N and one S; build with tests in `menu_layout`; check the longest messages and Talk box size 150 %
  (it must not break the coverage rule).

## 2026-12-08 (4): talk box width cap, trial pictures for the owner

- Owner: the box over stacked screens must never be wider than the game's box would be (DS layout); not most of a wide window.
- Pictures of two readings (private page https://claude.ai/artifact/8JH8ixwXAw5vz1zCKnweNa): A = game box at the stacked
  screen's drawn size, B = at the window's height. Trial switch not committed; script `../work/talk/cap.py` needs it.
- Next: owner picks A or B, then build it with a test in `menu_layout`. A wraps more lines: check the longest messages fit,
  also at Talk box size 150%.

## 2026-12-08 (3): the two talk box timing bugs (branch `fix/stacked-talk`, from `main` bb3df1c)

**Done**
- Opening line jumping beside the scene: the box waits until the picture's width has settled (`menu_layout::hold_talk`).
- Short message over the sliding picture: the box and portrait slide in with it (`menu_layout::slide_in`, `Presenter::stacked_rect`).
- The slide follows the picture's right edge: it is still shrinking when the quiz's first line starts.
- Checked: ctest `menu_layout`, `layout`, `native_ui` pass; quiz first line every 8 frames at 16:9
  (`../work/talk/verify.py`, `verify/sheet.png`): no centred box, no overlap, at rest as before.

**Broken / open**
- Only that one scene and shape captured; `scene_layout_table` and the layout scenarios not re-run (user stopped the tests).
- While sliding, the box's right part is outside the window (0.8 s).
- 21:9 / 32:9: the box beside the scene is very wide (owner's design call, asked).
- 0.6.9-3 is on local `main` only (untagged, unpushed); this fix is not on it yet.

**Next**
- Owner's answer on the wide box; then ask whether to put this on `main` for 0.6.9-3.

## 2026-12-07 (8): three stacked talk box bugs from capturing every message at six window shapes

**Done**
- A screen fading out mid-message shrank the box to half size: talk windows are laid out on the glide's end
  (`Presenter::target_rect_of_screen`).
- A message while the scene's picture was still narrow moved the pair aside, then it jumped back: it must hold one width for 30
  frames first (`menu_layout::Settled`).
- 4:3/3:2: the footprint quiz's answers lay over the talk box; they move above it (`menu_layout::lift_above`).
- Tests `menu_layout`, `layout`, `native_ui` pass.

- Re-captured at six shapes (private check page, `../work/talk/bugs.py`). `scene_layout_table`: 3 references updated (the move
  aside starts later), passing.

**Broken / open**
- A line that opens a scene (the quiz's first) starts at the bottom and moves beside after half a second.
- At 21:9 and 32:9 the box beside the scene is very wide (design question).

**Next**
- The owner's notes on the check page.

## 2026-12-07 (7): talk box beside a stacked cutscene (owner's pick "H")

**Done** (branch `recycle-columns`)
- A narrow stacked cutscene pair glides left at the first message and stays until the cutscene ends; box beside it, portrait above
  (`menu_layout::side_talk`/`keep_aside`, `Presenter::set_scene_aside`). Only where the box keeps the centred box's text width:
  16:9 and 16:10 move, 3:2 and 4:3 do not; black screens do not.
- Every other stacked talk box (wide pairs, the stacked window layout) is slim at the bottom (0.85 high, usual text size).
- Checked: tests `menu_layout`, `layout`, `native_ui`; scenarios `layouts_ground`, `layouts_dungeon`, `opening_layouts`,
  `talk_box_large_smooth`; pictures of 22 scenes, four window shapes, a three-line message at 150%. `scene_layout_table`: 4 rows
  differed as meant (references still had the half-size box), updated and passing.

**Broken / open**
- A very short message is up while the picture is still sliding (0.8 s), over its right part.

**Next**
- Owner to try it in play; merge `recycle-columns` into main only when the owner asks.

## 2026-12-07 (6): owner rule for talk over stacked screens

- Rule (owner): a narrow stacked pair (under half the window wide) moves aside and the talk box goes in the free blurred area; a wide
  pair stays centred with the box over it. Not built yet: waiting for the owner's pick of the placement (F/G) and the wide style.
- Mock-up code is not committed. Open for the build: glide once at the first message and stay; all-black screens.

## 2026-12-07 (5): full-size talk box fixed for wide stacked pictures; talk box options A-E for the owner

- `full_view` keeps the window height for screens wider than 4:3 (the box came out about a third too small there).
- Trial variants B-E are not committed (`../work/talk/variants.patch`); the owner picks on a private claude.ai page.

## 2026-12-07 (4): talk boxes full size over stacked screens; S30A0701 back to automatic (branch `recycle-columns`)

**Done**
- User: talk boxes in a stacked layout as large as unstacked, everywhere: `menu_layout::full_view`, applied to the talk box, its
  portrait and narration when two screens are stacked (scene `show=both` or the Stacked layout). Test in ctest `menu_layout`.
- `S30A0701` row removed (owner changed the pick to `auto`).

**Broken / open**
- `scene_layout_table`, `layouts_ground`, `layouts_dungeon` not checked yet: stacked pictures with a talk box should differ.

**Next**
- Look at the differing pictures, update those references.

## 2026-12-07 (3): team summary as one panel; pictures and scenarios checked (branch `recycle-columns`)

**Done**
- User: the team summary's windows merged: one panel (`Window::side_merged`, `native-side-panel`), boxes drawn bare on it.
- ctest `native_ui`, `menu_layout`; scenarios `job_summary*` pass unchanged; `recycle_columns` and
  `native_menus_town_recycle` pass with new references (looked at).
- References written for the 35 new `scene_layout_table` rows; before/after in `../work/picks/` (`sheet1.png`, `sheet2.png`):
  7 rows change the picture at the test frame, 28 look the same there.

**Broken / open**
- Owner to judge: `S30A0701` `show=top` hides the juice bar behind the top screen's wallpaper while Spinda talks;
  `S31A3706` `show=both` makes the talk box very small.
- Full suite not run (release only). Not merged into `main`.

## 2026-12-07 (2): boxes of the other screen beside shop and team lists; owner's picks applied (branch `recycle-columns`, from `main`)

**Done**
- Recycle Shop (name, Trade Requirement, Info) and a team member's summary (header, stats, portrait) are copied in a column
  beside their list in single-screen play (`Snapshot::side_boxes`, `ui::game_ui::SideBox`, `place_native_ui`; generalised from
  the job summary). While such a list is open its own screen is shown (special episodes: that screen is black).
- Owner's picks from the picker page: 36 rows in `scene_layouts.txt`.
- Checked: ctest `native_ui`; pictures looked at (`../work/recycle/cmp_town.png`, `cmp_se.png`); new scenario
  `recycle_columns` log checks pass.

**Broken / open**
- Not finished: references for `recycle_columns`, the changed `native_menus_town_recycle` pictures and the 35 new
  `scene_layout_table` rows (`../work/picks/shots.sh` running; look at them), `job_summary*` scenarios not re-run yet.
- Not merged into `main`, not released.

**Next**
- Look at `../work/picks/{before,after}`, run `job_summary*` and `native_menus_town_recycle`, update references, owner's OK.
## 2026-12-08 (2): 0.6.9-3 release started, tests stopped by the user

**Done**
- `recycle-columns` fast-forwarded into local `main` + version commit (bb3df1c). NOT tagged, pushed or published.
- Notes `../work/release-notes-0.6.9-3.md`; `../wt/port-release` is at bb3df1c with the new references copied in.

**Broken / open**
- The user had the tests killed: the full suite on bb3df1c finished no test; the `online` run (`bounty|challenge`) has no
  recorded result, so challenge task 2 stays unverified.

**Next**
- Ask the user before running tests again or publishing without them.

## 2026-12-08: team challenge bounties, tasks 1-2 of 4 (branch `online`; task 2 not verified yet)

**Done**
- Task 1: the bounty state holds challenge letters (`bounty_model`); `ctest -R '^bounty'` 2/2 passed.
- Dev build is now `online`, without the unmerged `recycle-columns` work.

**Broken / open**
- Task 2 (a team of 3+ takes the cafe's challenge letter; wording hooks on 0x02060B80) is built, but
  `ctest -R 'bounty|challenge'` was still running at this commit; the pictures of `challenge_letter` are not made or looked at.
- `challenge_letter` / `challenge_small` were not seen failing before the code (only the director unit test was).
- No boss room yet: an accepted team challenge is not fought as the team.

**Next**
- Finish task 2, then 3 and 4: `docs/superpowers/plans/2026-12-04-team-challenge-bounties.md`; ledger
  `.superpowers/sdd/2026-12-04-team-challenge-bounties/progress.md`.

## 2026-12-07: owner's picker notes checked with the native UI on (branch `online`, no code change)

**Done**
- The survey renders with `debug.show_original` (native UI off), so the page cannot show whether a menu is native.
- Six noted scenes re-run with native UI, single layout (`../work/native-scenes/`, `run_native.sh`): dialogue, world-map message
  and Treasure Bag are native (notes on `2`, `22`, `S31A0104`, `S31A3706`).

**Broken / open**
- Recycle Shop (`S30A0601`, `EVENT_S30_06` f5160): the other screen's name / Trade Requirement / Info boxes are drawn original,
  under the native Item list. `S31A4001` (f5340): same with the summary page under the team list.
- Proposed to the owner, not started: copy those boxes in a column beside the list, as the job summary does
  (`Snapshot::job_summary`, `menu_layout::beside_summary`, `place_native_ui`).
- Picks not applied yet. `2` and `22` are generic script names: their rows need `map=156`, which `apply_picks.py` does not add.

**Next**
- Owner's OK on the column layout; branch from `main`; start from `tests/scenarios/native_menus_town_recycle.txt`.

## 2026-12-06 (4): 0.6.9-2-alpha published (issues #2, #3)

**Done**
- Published: `main` + tag `v0.6.9-2-alpha` (17ab294) pushed to origin and gitea; GitHub pre-release
  https://github.com/AiODillen/SkyPC/releases/tag/v0.6.9-2-alpha with AppImage, Windows zip (cross-built), SHA256SUMS.txt;
  notes `../work/release-notes-0.6.9-2.md`. Only the fix commits went to main; `online` is unchanged and unpushed.
  AppImage `37381972490cfa8ed0c9b9c8492e401d1792cc8fa3712b317311fb9556c00961`,
  zip `a6d94066aa863024b6fbc29da75458eb732d82d081506011cf42e3fd54aadf37`; downloaded assets match SHA256SUMS.txt.
- Evidence: full ctest on 17ab294 129/129 (`../work/release-0.6.9-2-ctest.log`, worktree `../wt/port-release`); Linux package
  smoke OK, start screen "Version 0.6.9-2-alpha" looked at; SOURCE.txt -> 17ab294; no ROM/save in the zip.
- Trap: run the release suite on the UNTAGGED commit. At an exact tag `FFCC_GIT_REV` is empty and the build acts as a release
  build, which pauses achievements for scripted runs: 7 `scenario_achievements_*` fail (log line "paused until the next start
  (release build)"). Tag after the suite passes.

**Open**
- The two GitHub issues are still open (owner closes them). Not run on Windows; the gamepad R + Start fix needs a real pad
  (USER_CHECKS).
- Special-episode layout survey still running (entry below); the picker page is not republished yet.

**Next**
- Survey finished -> build page data, republish the picker page, owner picks, `apply_picks.py`, rows in the next release.

## 2026-12-06 (3): survey widened to every special-episode routine (branch `online`)

**Done**
- User decision: do not limit the special-episode scenes to save runtime; every scene gets a pick. `tools/scene_page/jobs_special.txt`
  (13 first routines) and `jobs_special_rest.txt` (all other `EVENT_S*`, ~135, names taken from the game's strings; `EVENT_STATION`
  left out) run with `run_one.sh` (4 + 4 parallel, logs `../work/survey/special.log`, `special_rest.log`). The first runs play from
  the main save (chapter 29.x, scripts `S01P0101`...), so the routines work from `scenarios/eos-town`.

**Broken / open**
- The runs were still going when this was written; consecutive routines replay shared scenes (the page builder groups by script).
- `EVENT_N*` ("other stories", 170 names) are not surveyed; ask the owner whether to.

**Next**
- When both logs end with `finished`: `python3 tools/scene_page/build_page_data.py ../work/survey/page`, copy `index.html`, publish to
  the same artifact (keeps picks, `capabilities: {db: {}}`), owner picks, `apply_picks.py`.
- 0.6.9-2 release steps are unchanged (see the entry below).

## 2026-12-06 (2): 0.6.9-2 release in progress; special-episode layout survey started (branch `online`)

**Done**
- 0.6.9-2 (issues #2, #3) is on local `main` (17ab294) with tag `v0.6.9-2-alpha`, NOT pushed, NOT published yet. First full
  suite on the code before the chord fix: 129/129. The suite is re-running on 17ab294 (`../work/release-0.6.9-2-ctest.log`,
  worktree `../wt/port-release`); then package linux/windows from a plain clone (`../work/rel-069-2`), smoke, SHA256SUMS,
  push main + tag, GitHub pre-release. The Linux AppImage of the earlier tag commit was built and smoke-tested (start screen
  "Version 0.6.9-2-alpha"); it must be rebuilt, the tag moved after it.
- Root cause of #3 found late: the gamepad menu chord R + Start also reached the game (R = talk with partner): `MenuChordFilter`
  (`game/src/menu_chord.hpp`, `update_input`), unit test in ctest `input`; the pad wiring cannot be tested headless.
- Special episodes have no rows in `scene_layouts.txt` (only dungeons, `ovl=29`, are covered). Survey started for the picker page:
  `tools/scene_page/jobs_special.txt` (first routine of each S group, 13 runs, `run_one.sh`, frozen binary `../work/survey/bin`,
  log `../work/survey/special.log`); `build_page_data.py` labels `EVENT_S*` runs. The `EVENT_N*` "other stories" are not surveyed.

**Broken / open**
- Not known yet whether the `common/EVENT_S*` routines run from the main-story save (`scenarios/eos-town`): check `runs/EVENT_S*/run.log`.
- The page (https://claude.ai/artifact/QVKJYYodPjcdXH8wKi5SRo) is not republished with the new scenes yet.

**Next**
- When the survey ends: `python3 tools/scene_page/build_page_data.py ../work/survey/page`, publish the page from `../work/survey/page`
  with `capabilities: {db: {}}` (same artifact, keeps the picks); the owner picks; `apply_picks.py`.
- Finish the 0.6.9-2 release as above. Layout rows for special episodes are a later release, not 0.6.9-2.

## 2026-12-06: GitHub issues #2 and #3 fixed (branch `fix/issues-2-3` from main; also on `online` for the dev build)

**Done**
- #3 (Start/R shows the game's Controls chart, then L3 flips between it and the world): root cause: the gamepad menu chord
  R + Start also reached the game, which read R ("talk with partner" in town) before the menu opened (`MenuChordFilter`,
  `main.cpp update_input`, ctest `input`; the pad wiring itself is not testable headless: USER_CHECKS). Then the game
  puts its chart on one screen:
  the game puts its chart on one screen. The single layout only avoided a chart when the preferred screen was blank
  (`Presenter::compute_layout`); now a chart screen is never the main view or the inset while the other screen is not blank
  or a chart too, whatever the swap setting. Test: `scenario_partner_talk_chart` (the reporter's inputs and settings from
  the bug dump, local save `scenarios/issue3-town`, seen failing with `Controls chart shown (frame 1311)` first) and
  `test_layout` `test_chart_screen_is_never_main`.
- #2 (special episodes: Bidoof and Snover cards read "<hero>" and "<partner>" of the main story): the dungeon team panel
  (`team_overlay.cpp read_team`) read nicknames from `active_team_rosters` row 0 (main team). It now follows the team table's
  `active_roster` pointer (+0x984C), checked to be the start of one of the three rows (`active_roster_row`, ctest
  `team_overlay`). Checked by replaying the reporter's recording (see below).

**Open**
- Other port code that names team members from the main team's table: only `invasion_director` (already uses `active_roster`)
  and `speed_hooks` (Exp. Share skips special episodes) were found; no others looked at.

**Next**
- The user's release decision; the two issues can be closed once a build with these commits is published.

## 2026-12-04: bounty branch reviewed, four findings fixed (branch `online`)

**Done** (fresh review of 594d755..bc1c6ba; each fix with a test seen failing first)
- A quicksave below the team's floor left the run stuck: now cleared at the first dungeon turn, and a defeat anywhere is
  "lost" (`scenario_bounty_elsewhere`).
- The server dropped tokens of jobs taken days earlier: the client asks only for what is missing (`count`), 40 may be
  open (`online_server`, `bounty_director`).
- An ordinary arrest job on the same floor could have its outlaw dressed as the team (`scenario_bounty_two_jobs`).
- A damaged sidecar with more followers waiting than the team has is refused (`bounty_model`).

**Open, minor:** bonus lost if the leader entity is stale at the last faint; the leader's real form spawns in co-op
(undressed); a refused team is used up; a hand-made `--record-input` of a session with stored bounties needs the sidecar
beside the save.

**Next:** your check of a real bounty with a deployed server (`USER_CHECKS.md`); then the plan for team challenges.

## 2026-12-04: wanted-team bounties built (branch `online`, not merged, not pushed, not deployed)

**Done** (plan `docs/superpowers/plans/2026-12-04-wanted-team-bounties.md`, spec `.../specs/2026-12-04-bounties-design.md`)
- Setting Online > **Bounties** (off): wanted teams are fetched at a dungeon's first floor (`POST /v1/bounties`), kept in
  `<save>.bounty`, and in town one a day is written into a plain arrest job in a cleared dungeon on the Outlaw Notice
  Board. On the job's floor the outlaw is the team's leader (real form too) and the others appear; the invaders' rules
  hold; the job completes only when all are down; the bonus (stronger teams only) goes to the bag. One attempt: after a
  defeat the job leaves the list. Quicksave and resume keep the attempt. Result and news reach the team's owner.
- Evidence: scenarios `bounty_board`, `_real`, `_floor`, `_form`, `_rules`, `_win` (with replay), `_lose`, `_before`,
  `_quicksave`, `_online`, `_online_off`; ctests `bounty_model`, `bounty_director`, `online_sync`, `online_server`.
  `bounty_real` pictures: board, taking the job and the Job List all name the team's leader.
- Also merged: `fix/job-summary` (Job Summary beside job lists in single-screen play); 8 job/board scenarios pass.
- Recordings now hold scripted `warp` and `move N`.

**Broken / open**
- Not driven: a job taken from a real board **played** (walk to the dungeon, tracker, floor, reward dialogue); floor and
  win are tested from a dungeon save with `EOS_TEST_BOUNTY_JOB`. The director's own attach in town runs only in live play.
- `bounty_lose` does not save and reboot after the removal (the story save reaches no save point).
- Team challenge (part B) has no plan yet. No server deployed.

**Next**
- Final review of the bounty branch work (range from 594d755), fixes; then part B's plan.

## 2026-12-04 (2): wanted-team bounties, step 5 in progress (branch `online`)

**Done**
- Step 4 closed: `-R '^scenario_(bounty|invasion)'` passed (22 scenarios). Step 5 builds; `scenario_bounty_before` passes.
- Script `warp` and `move N` are now recorded on the timeline (the win scenario's replay stopped differing in a run).
- The reward is now paid from the last member's faint (the leader gets no turn before the game offers to leave).
- Job summary on boards: finished on `fix/job-summary` (4817d9c, c0995a6; worktree `../wt/port-job-summary`), not
  merged into any branch yet, so not in the dev build.

**Broken / open**
- `bounty_win`: "won" logged, reward line not yet seen; the run was still in level-up messages at its end (a run with
  faster A presses was in progress). `bounty_quicksave`: the quicksave menu steps have not saved yet (shots `m0`..`m6`
  added to see why). `bounty_lose`: win/loss lines pass, but no save is made after the defeat, so its sidecar check
  fails. No reference pictures for `bounty_win`, `_lose`, `_quicksave`.

**Next**
- Read `build/scenario_out/bounty_quicksave/m*.png` and `bounty_win/run.log`, fix, finish step 5; merge
  `fix/job-summary` into `online` (its report lists the references to copy); then steps 6 and 7.

## 2026-12-04: wanted-team bounties, steps 1-4 of 7 (branch `online`); step 5 is unbuilt work in progress

**Done** (plan `docs/superpowers/plans/2026-12-04-wanted-team-bounties.md`)
- Model + sidecar `<save>.bounty` (ctest `bounty_model`), server `POST /v1/bounties` (ctest `online_server`), `bounty`
  timeline step writing a team's leader into an Outlaw Notice Board job (`scenario_bounty_board`, picture shows "Arrest
  Gengar"), and the team on the job's floor: outlaw dressed, followers placed, held item cannot be taken, a form no job
  may name spawns as itself (`scenario_bounty_floor`, `_form`, `_rules`; passed one by one, pictures looked at).
- Rulings so far: `.superpowers/sdd/2026-12-04-wanted-team-bounties/progress.md` (local).

**Broken / open**
- **Step 5 (win, loss, job removal, quicksave) is committed as WIP: never compiled or run.** Scenarios
  `bounty_win`, `_lose`, `_before`, `_quicksave` are written, with no reference pictures.
- Step 4's closing run (`-R '^scenario_(bounty|invasion)' -j3`, checks the invasion refactor) had not finished when this
  was written. The dev build is the step 4 build.
- Not built yet: client, setting "Bounties", director (step 6); a job played from a real board (step 7).
- Job Summary on the boards: fixed on branch `fix/job-summary` (commit 4817d9c, worktree `../wt/port-job-summary`), by
  a separate agent whose report is still outstanding; not merged anywhere.

**Next**
- Read the step 4 run; `./dev port build`; `./dev port test -R '^scenario_bounty'`; fix step 5; look at its pictures.
  Step 5's range starts at commit 80a0251. Then steps 6 and 7.

## 2026-12-04: bounty spike done (branch `online`; spike code only on `spike/bounties`)

**Done**
- Spike plan run. Results: `docs/superpowers/specs/2026-12-04-bounty-spike-results.md`. Both bounty kinds can be built;
  the challenge boss room takes a fourth. Spike pictures: `../work/bounty-spike/pictures/` (local).
- Dev build rebuilt from `online` (no spike code).

**Open**
- Owner (2026-12-04): challenge letters take only teams of 3-4. Open: the Job Summary is on the DS bottom screen and
  single-screen layout does not show it on the job boards (all jobs, not only bounties); owner to say when to build it.
- Not tried: see the results file's "Not tried" (a job from a real board, cafe dialogue, reward dialogue, ...). Needed
  from the owner or a story walk: a save with Spinda's Cafe open.

**Next**
- Owner answers the two calls; then the wanted-team plan (superpowers:writing-plans).

## 2026-12-04: bounties design drafted (branch `online`)

**Done**
- Owner: bounties are vanilla jobs with a shared leader and team as the villains, both as outlaw jobs and as cafe
  challenge letters. Design: `docs/superpowers/specs/2026-12-04-bounties-design.md`. No code changed.

- Approved: whole team must fall; one attempt for wanted teams, retries only for challenges. Spike plan:
  `docs/superpowers/plans/2026-12-04-bounty-spike.md`.

**Open**
- Spike not started; floor and boss-room behaviour unverified.

**Next**
- Owner reviews the spike plan and picks how to run it.

## 2026-12-04: HANDOVER. Invasions done, friend rescue removed (branch `online`, not merged, not pushed)

**Done**
- Friend rescue removed (`no_rescue_hooks.cpp`). Wider run after it: 15/15 (title menu, defeat, no_rescue, boot,
  opening, wonder mail, invasion_lost, ledger_defeat, online_off). After the invasion review fixes: 55/55.
- Team snapshots and invasions: all tasks, one branch review, fix pass. The rescue finding from that review is moot now.
- Dev build current. Full suite not run (releases only).

**Open**
- Nothing failing. `online` is not merged into `main`, nothing pushed, the server is not deployed: owner's call.
- Owner checks: `docs/USER_CHECKS.md`. `port/build/scratch` can be deleted by hand (a safety check refused it here).
- The Windows `skypc.exe` link is unchecked with these changes (objects before the rescue removal compiled).

**Next**
- Owner reads the decisions below and says what to change, merge or release.

**Decisions taken on the owner's behalf in the invasions plan (with cost if wrong)**
- Ruling: work in place in port/ on branch online, no separate worktree — the dev build must stay current (owner rule) and online is already the unmerged feature branch — cost: none unless the owner works in port/ at the same time
- Task 3: Ruling: invasion_no_room uses a test cap EOS_TEST_INVASION_ROOM instead of poking 16 slots (slot pointers are heap addresses) — cost: the real count path is only exercised with free slots
- Task 3: Ruling: the scenario runner gained `replay LABEL` (record, then replay the recording) because `again` replays the script, not the recording — cost: none
- Task 3: Ruling: one invasion per run means forms and Kecleon are two scenarios, not two steps — cost: none
- Task 3: Ruling: invasion::tick(mem,dungeon,ground) added to follow the run and drop stale requests (not named in Interfaces) — cost: none
- Task 4: Ruling: invasion_recruit is not a separate scenario: RecruitCheck is reached by invasion_beaten's kills (`invasion: no recruit`) — cost: no proof a recruit prompt would otherwise have appeared in this dungeon
- Task 4: Ruling: the drop block is skipped only while the invader holds its own item or none; an item it came to hold in play drops as usual (plan said skip for any invader) — cost: an invader with no item then gets no random drop but returns what it caught or stole
- Task 4: Ruling: Trick/Switcheroo fail when either side is an invader (an invader user would hand its item over) — cost: invaders cannot use Trick
- Task 4: Ruling: added scenario invasion_lost for the Lost event (no test named for it) — cost: none
- Task 6: Ruling: the reward item is sent with the candidate and carried by `invade` (given on the spot at the win) — a drop at the leader's feet needs the item while still on the floor — cost: the server's results answer no longer decides the reward; /v1/candidates changes
- Task 5: Ruling: marks are the unique ids alone (measured: kept across a quicksave; forms change species), so RunState = {dungeon, floor_key, token, name, up}: no Mark struct, no run id, no Claim list (owner: no waiting) — cost: Task 7 tags candidates with the ledger's run id itself
- Task 5: Ruling: the dump file is initial.sav.invasion (the path attach reads), not initial.invasion — cost: none
- Task 5: Ruling: runner gained `again FRAMES UPTO` and `then step|repeat|shot|arg` for second-run steps — cost: none
- Task 6: Ruling: the ledger gained Ledger::appeared: a reward dropped at the leader's feet gets its ID and origin on the floor (the floor is otherwise not observed) — cost: none; leaving it there ends it as lost
- Task 6: Ruling: a reward owed when the run ends before the leader's next turn (an ally's kill with the leader already on the stairs) is lost — owner: no waiting — cost: rare lost reward
- Ruling: restored Task 4's hooks; the ordinary random enemy drop stays off for invaders too (original plan: "covers TrySpawnEnemyItemDrop") — cost: beaten invaders leave nothing at all; RunState.up keeps each invader's item (id:item)
- Task 7: Ruling: read_own_team takes ledger::Mem (not ntr::Runtime) and lives with a pure invasion::Director in invasion_director.{hpp,cpp}, unit tested on a fake memory — cost: none
- Task 7: Ruling: online::take_candidate() takes no run; Candidate carries run and reward; the Director drops answers of other runs — cost: none
- Task 7: Ruling: a held team stays held until it has arrived, so a floor the game refuses (boss, mission) does not use it up; one roll per floor, the first being the floor the answer arrives on — cost: invaders can appear mid-floor
- Task 7: Ruling: results are queued in memory and retried until answered (400: dropped); not kept across a quit (owner change removed claims) — cost: an owner misses a news line
- Task 7: Ruling: the team is shared in uncleared dungeons too (only fetching is limited to cleared ones); read after 60 frames on the first floor — cost: team strength shared from story runs without guests' members
- Task 7: Ruling: news asked only with sharing or invasions on; toast title is the line, body "News of your shared team." — cost: none
- Task 8: Ruling: Windows check = every changed game object compiles in build/wintest; the full cross build stops at tests/after_fixture (a Windows host tool cannot run on Linux; not from this branch) — cost: skypc.exe link not checked
- Task 8: Ruling: tests/eos_online_ui.txt also covers disabled rows, sharing (PUT) and taking back (DELETE /v1/team); delete dialog and help text name the shared team — cost: none
- Task 8: Ruling: first completion run 51/53; the two failures were stale Online-tab pictures (online_ui_address, _down), re-made and looked at; code unchanged, so the completion run repeats only the online/settings/ui group, not the 40-minute ledger/invasion part — cost: none expected
- Final: Ruling: review range starts at the plan's first commit, not merge-base with main (earlier plans on `online` had their own final reviews) — cost: nothing new looked at older code
- Final: fixed failed reward drop reported as at the feet — invasion_reward_lost RED→GREEN; Ruling: it is said to be lost, not kept for later (owner: no waiting) — cost: a rare lost reward
- Final: fixed shared team not taken back (switched off while not running, quit before retry) — online_take_back RED→GREEN, account file flag `shared`; Ruling: switching online features off alone sends nothing and leaves the team there, said in the help text — cost: a player must switch sharing off while online
- Final: Ruling: not fixed "protection ends at a defeat" — a rescue regenerates the floor from the dungeon's saved PRNG preseed (dungeon_init +0x18 -> rescue_prng_preseed), so invaders are not brought back; keeping marks by unique id could instead protect ordinary monsters of the new floor; not run headless, in USER_CHECKS — cost if wrong: after a rescue, invaders recruitable and their equipment drops
- Final: Ruling: (declined to judge) a hostile server can hand out any non-money item — cheat prevention is a spec non-goal — cost: a bad server gives free items to its own users
- Final: Ruling: (declined) guest stack frames not 8-byte aligned — recompiled code does not need it, tests pass — cost: none on this runtime
- Final: Ruling: (declined) sprite memory on a busy floor with four new species — spike question, in USER_CHECKS — cost: possible crash or missing sprite there
- Final: Ruling: (declined) partial placement uses up the run — room is counted first — cost: a smaller team
- Final: Ruling: (declined) earlier rulings on recruit scenario, Trick, owed reward, mid-floor arrival, results across a quit, sharing in uncleared dungeons stand — costs as recorded
- Final: Ruling: (declined) Latin-1 team names in toasts are cosmetic — cost: odd letters
- Final: Ruling: (declined) Windows skypc.exe link unchecked — objects compile; CI/release builds link — cost: a link error found at release

(The "protection ends at a defeat" finding is moot: there is no rescue any more.)

**Deferred minors**
- test_invade() runs only when the de_DE locale exists
- a failed result/take-back is retried every 30 s without backoff and holds later requests
- a resumed quicksave after a restart asks and rolls again; refused "(used)"
- server opens 3 tokens per question, client uses 1
- co-op sharing includes player 2's partner
- invaders can appear on stairs or traps
- news lines carry the invaded player's name, unused by the client

## 2026-12-04: invasions reviewed, three findings fixed (branch `online`, not merged)

**Done**
- Whole-branch review: no critical findings. Fixed, each with a test that failed first: a reward that cannot be put
  down is said to be lost (`invasion_reward_lost`); a shared team is taken back also after sharing was switched off
  with the game closed (`online_take_back`, `shared` flag in `online-account.txt`); the question for opponents sends
  no names (`invasion_online`). Dev build made.

**Open**
- Minor, left: `test_invade()` runs only with a German locale; result retries have no backoff; a resumed quicksave
  asks the server again; server opens 3 tokens per question; co-op sharing includes player 2's partner; invaders may
  stand on stairs; news carries an unused name.
- Not run: rescue after a defeat by invaders, Monster House / dark floor / full team, a real server (USER_CHECKS).

**Next**
- Owner decides: deploy the server, merge `online` or keep it, release.

## 2026-12-03: team snapshots and invasions built, tasks 1-8 (branch `online`, review pending)

**Done**
- Client: team shared at a dungeon run's first floor (`invasion_director`), another team fetched in cleared dungeons,
  one roll per floor, `invade` recorded; results reported, news toasts. `invasion_online`, `_off`, `_late` pass.
- Settings > Online: "Share my team", "Let other teams invade", "Invasions" (Rare/Normal/Often), off by default,
  disabled while online is off; the notice and delete dialog name the shared team. `online_ui` passes, pictures looked at.
- Windows: the changed game objects compile in `build/wintest` (the full cross build stops at `after_fixture`, which
  runs a Windows host tool; not new). Dev build made.

**Open**
- The Task 8 completion run (online, invasion, ledger, settings, input_script, bug_report, ui_smoke), then one
  whole-branch review. Nothing deployed, nothing merged or pushed.

**Next**
- Read that run; review (superpowers:executing-plans final review); owner decides merge/deploy.

## 2026-12-03: invasions: held items unobtainable again; reward works (branch `online`)

**Done**
- Owner: with a reward, invaders' held items must be unobtainable by any means. Drop, Thief/Covet, Knock Off,
  Trick/Switcheroo and recruiting are all blocked (also no ordinary random drop); the item each came with is kept across
  a quicksave (`<save>.invasion`). `invasion_beaten`, `_thief`, `_quicksave` failed first, pass now.
- Reward: bag, else dropped at the leader's feet, ledger origin `invader_reward` in both places (`Ledger::appeared`);
  money refused. `invasion_reward`, `_full`, `_refused` pass, pictures looked at. Dev build made.

**Open**
- The Task 6 completion run `-R "invasion|ledger|input_script|online_server"` had not finished when this was written.

**Next**
- Read that run; Task 7 (client: share, fetch, report; plan note "Owner changes after Task 4").

## 2026-12-03: invasions, Task 5 done, Task 6 (reward) in progress (branch `online`)

**Done**
- Loot drops and can be stolen (owner). Quicksave keeps the invaders (`<save>.invasion`, `invasion_store`); the wider run
  `-R "invasion|ledger|bug_report"` passed 32/32 at `1d45cf2`.
- Task 6 written: `/v1/candidates` sends the reward item, `invade TOKEN REWARD TEAM`, the reward goes to the bag or at the
  leader's feet at the leader's next turn, ledger origin `invader_reward`. Server tests 32/32; dev build made.

**Broken / open**
- `invasion_reward`, `_full`, `_refused` failed in the first run: the scripts ended before the leader's next turn after
  the win (still in level-up messages). Scripts lengthened, not yet rerun; their reference pictures do not exist yet.
- The rest of that run (`-R "invasion|input_script|online"`, log `build/task6.log`) had passed up to `online_replay`
  and was still running.

**Next**
- Rerun the three reward scenarios, make their pictures with `--update` and look at them, commit, mark Task 6; then
  Task 7 (client: share, fetch, report) with the plan's "Owner change after Task 4" note.

## 2026-12-03: owner change to invasions: loot drops and is stealable (branch `online`)

**Done**
- Owner: invaders may drop their held item and be robbed; the reward comes "with no waiting" (bag, else at the leader's
  feet; no storage, no reward side file). Plan, spec and the plan ledger updated.
- `invasion_beaten` and `invasion_thief` rewritten for that (tests first).

**Broken / open**
- The code still blocks drops and stealing (`21b0914`), so those two rewritten scenarios fail until the hooks
  `eos_invasion_{drop,takeaway,knock_off,swap}` are removed.
- The wider run `-R "invasion|ledger|input_script"` was still going. So far the one failure is `invasion_thief` before
  its rewrite: the `facing` picture differed (shot since removed; likely the toast, which is timed by the wall clock).

**Next**
- When the run ends: see `invasion_beaten`/`invasion_thief` fail, remove the four hooks, `./dev port build`, new
  pictures (look at them), rerun, commit; then Task 5 with the plan's "Owner change after Task 4" note.

## 2026-12-03: invasions, Tasks 1-4 of 8 (branch `online`, not merged, not pushed)

**Done**
- Team string (`invasion_model`), server (`teams`, `candidates`, `results`, `news`; 32 server tests OK).
- A team named by the input step `invade TOKEN TEAM` appears on a cleared random floor (`invasion_hooks.cpp`);
  refusals, forms, Kecleon and record/replay have scenarios; pictures looked at.
- Protections: no drop of the invader's own item, no recruit, Thief/Covet, Knock Off and Trick/Switcheroo fail as under
  Sticky Hold, no evolution hook; `invasion: won` / `lost` events. Scenarios `invasion_beaten`, `invasion_thief` pass;
  `invasion_lost` failed with its call disabled and passes with it. Dev build made after the last edit.

**Open**
- The wider run `./dev port test -R "invasion|ledger|input_script"` had not finished when this was written: Task 4 is
  not yet marked complete in the plan ledger.
- No scenario reaches the evolution hook, or the fixed-room, mission-floor and guest refusals.
- Not client-facing yet: nothing fetches or shares a team, no settings or UI.

**Next**
- Read the wider run's result; then Task 5 of `docs/superpowers/plans/2026-12-03-team-snapshots-and-invasions.md`
  (quicksave marks, `invasion_store`). Progress: `.superpowers/sdd/2026-12-03-team-snapshots-and-invasions/progress.md`.

## 2026-12-03: plan for team snapshots and invasions (branch `online`)

**Done**
- Plan `docs/superpowers/plans/2026-12-03-team-snapshots-and-invasions.md` (spec 1d, 8 tasks). Nothing of it is built.

**Open**
- The plan's "Calls made in this plan" need the owner: invaders carry equipment items only, act as under Sticky Hold,
  reward goes to bag or storage (owed if both full), score formula, reward table.
- Owner, same day: no invasions before a dungeon's first clear; forms must work (plan changed: all Pokémon shared).
- To be measured in Task 5: whether a monster's unique id survives a quicksave; the "watching carefully" marker.

**Next**
- Owner reviews the plan and picks how to execute it; then Task 1.

## 2026-12-03: RecompLauncher settings rehooked (on `main`, pushed)

**Done** (`main` `92ff8f2`, picked onto `online`)
- `recomplauncher.json`: Native game menus / Native world removed; Language, Text speed, Dungeon speed, Skip logos,
  Skip intro, Volume added. Schema 0 errors.
- Under the launcher the Welcome presets leave `display.aspect` alone (`ui/preset.cpp`).
- Passed on `main`: settings, recomplauncher_settings, ui_smoke, hotkeys_ui, scenario_achievements_launcher,
  scenario_preset_{launcher_enhanced,launcher_original,own_enhanced}.

**Open**
- Not tried in the launcher app. A player who picked "Off" there for native menus/world keeps it in settings.ini
  (F1 > Debug switches it back).
- Changes reach players with the next release.

**Next**: pushed to GitHub with the owner's yes; players get it with the next release (PACKAGING.md section 0).

## 2026-12-03: RecompLauncher "can't use your recomplauncher.json" notice

**Done**
- Checked 0.6.9: the release's manifest = `tools/recomplauncher.json`, 0 schema errors; the site's public check
  (`recomplauncher.com/api/submit.php?a=sdk-check&repo=AiODillen/SkyPC`) says Easy Setup, no problems; `pc-catalog.json`
  lists `sdk: release`, set up by its developer.
- Branch `fix/rl-linux-start` (from `main`, also picked onto `online`): `start`/`prepare` also name `SkyPC.AppImage`,
  as the launcher's DEVELOPERS.md asks for Linux. Not merged to `main`, not pushed, not released.

**Update (same day)**: the owner found the cause: the developer page wants `recomplauncher.json` in the repo itself.
`fix/rl-linux-start` now moves it from `tools/` to the top folder (`tools/package.py` copies it from there; schema 0
errors, copyright guard clean). Picked onto `online`.

**Pushed (same day, owner's yes)**: `main` = `origin/main` = `143b424`; the site's public check now says
`in_repo: true`, no problems. `online` stays separate (owner). No new release.

**Next**
- Owner runs Check the Repo on the developer page. The `SkyPC.AppImage` entry reaches players with the next release.

## 2026-12-03: handover for a new session

**State**
- `main` = `origin/main` = `b54fe74` (0.6.9-alpha, published). `online` (this checkout, local only) contains `main` and
  `coop`. Nothing from either is on `main`.
- Soft online, step 1: 1a invader spike, 1b item ledger and 1c server and account are built. Nothing deployed.
- Dev build is current with `online`.

**Rules from the owner**
- Co-op and online stay off `main` until the owner says; fixes come first and are made from `main`.
- The full test suite is for release versions; otherwise run the tests that cover the change.
- No merge or push without the owner.

**Next (the owner picks)**
- Spec 1d, team snapshots and invasions: needs its own plan. Read the spec
  (`docs/superpowers/specs/2026-12-02-soft-online-design.md`) and `2026-12-02-invader-spike-results.md` (open there: an
  invader mark that survives a quicksave, the "watching carefully" marker after resume, fixed floors, form species).
- Or deploy the server (`server/README.md`; read the open items in the section below first).
- Before an auction house: account deletion must not free item IDs for re-registration.
- Open cleanup, not approved by the owner: `work/` (15 GB, workspace root), `dist/` (7 GB), `build-ctr/` (612 MB). Keep
  branch `spike/invaders`.
- Known test failures on this branch: `coop_fight` and `coop_two_players` pictures (co-op camera).

## 2026-12-03: online server and account reviewed (branch `online`)

**Done**
- Final review of `33cdeeb..86f9c18`: no critical finding, one important: server storage had no effective bound. Fixed:
  per-account history cap, daily record budget per address, database size ceiling (deletion still works), IPv6 counted
  by /64, bounded limit tables. Five new server tests seen failing, then passing.

- Tests: last full run on `86f9c18` was 151/154 (the two co-op pictures failing before this work, and the pickup
  picture's wall-clock notice, since allowed for). After the server fix only `online_server` and `http` were run: the
  full run was stopped, the user limits full runs to releases.

**Broken / open**
- Nothing deployed. Windows network code cross-compiled, not run.
- Minor findings left (see `server/README.md` before deploying): add `--trust-forwarded` when running without Docker
  behind a proxy and limit connections there; server log prints control characters; backups keep deleted accounts; a
  crash mid-request can leave a `.http-*` file with the secret in the data folder; address spellings with and without
  a trailing slash are separate accounts; display name fixed at first join; a full account is retried for ever.

**Next**
- Owner: decide about merging or deploying; then spec 1d (team snapshots and invasions) needs its own plan.

## 2026-12-03: online server and account, all five tasks built (branch `online`)

**Done**
- F1 > Settings > Online: toggle, server address, the upload notice, status, "Delete my online data". Scenarios
  `online_ui`, `online_ui_down`, `online_ui_address` (seen failing without the tab); pictures looked at. All
  `scenario_online*` and `ui_smoke` pass (9/9).
- Fixed: confirming the deletion cancelled its own request (the settings change arrives a frame later).

**Broken / open**
- The Online UI pictures allow 8 % difference: the game animates behind the window.
- The Windows network code is cross-compiled, not run. Nothing is deployed.

**Next**
- Full suite, final review of the branch since `33cdeeb`, one fix pass.

## 2026-12-03: online server and account, tasks 1-4 of 5 (branch `online`)

**Done**
- `server/` (accounts and item histories, Python standard library, SQLite; ctest `online_server`).
- `online_sync` (what to send, `<save>.online`), `http` (system curl / WinHTTP, cross-compiled for Windows only).
- `online.{hpp,cpp}`: settings `online.enabled` (off) and `online.server` (empty), account in
  `<data>/online-account.txt` (0600), upload after each ledger commit. Scenarios `online_upload`, `online_off`,
  `online_replay`, `online_down`, `online_rubbish` (fake server in `scenario_test.py`); they passed with
  `ledger_save_reload` and `settings`.

**Broken / open**
- A wider test run (`-R "online|ledger|settings|http|release_info|crash|report"`) had not finished at this commit.
- No Online tab yet: the settings are set in settings.ini. Nothing is deployed.

**Next**
- Read that run, then Task 5 of `docs/superpowers/plans/2026-12-03-online-server-and-account.md` (Online tab,
  deletion, docs), full suite, final review.

## 2026-12-03: main (0.6.9 menu fixes) merged into `online`

**Done**
- `main` (v0.6.9-alpha menu fixes) merged: conflicts in the native UI files (taken from main, which has the same earlier fixes
  plus the new ones), `game/CMakeLists.txt` (online's co-op source kept) and `tools/scenario_test.py` (`again` and `VANISH` both).
- `./dev port build` OK, unit tests 37/37. Changed menu references copied from `port-menus/scenarios/goldens`.

- Full ctest on `online` after the merge: 140/143 (`../work/online-merge-full.log`). Failures: `coop_fight` /
  `coop_two_players` pictures (known) and `ledger_origin_pickup`, whose only difference was the 3-second "Auto-explore stopped"
  notice, which runs on wall-clock time: reference updated to the picture without it, rerun alone passed.

**Broken / open**
- Notices expire by wall-clock time, so a picture taken within seconds of one depends on the machine's speed.

## 2026-12-03: plan for the online server and account (branch `online`)

**Done**
- Plan `docs/superpowers/plans/2026-12-03-online-server-and-account.md` (spec 1c). Nothing of it is built.
- Cleanup: the finished `port-menus` worktree and branch `menus` (contained in `main`) are removed.

**Next**
- Owner reviews the plan; then Task 1. `main` (`b54fe74`) is merged into `online`.

## 2026-12-03: item ledger finished (branch `online`)

**Done**
- Full suite after the review fixes (`3e5fe96`): 135/137. `native_menus_dungeon_sos` passed within the limit. lost_track
  appears only in `ledger_origin_box` and `ledger_origin_swap` (they poke items over one the save holds).

**Broken / open**
- `scenario_coop_fight` and `scenario_coop_two_players` fail on pictures, as before the review fixes.
- Deferred ledger limits as listed in the entry below; a real play session watching lost_track is in USER_CHECKS.

**Next**
- Owner decides how to integrate `online` (branch `menus` adds replay key `panels N`; watch `main.cpp` on merge).
- Then separate plans: server, then team snapshots and invasions.

## 2026-12-03: item ledger review fixes complete; full suite running (branch `online`)

**Done**
- The thrown-stack fix of (11) did not work (a bag stack is counted down in place). Now what leaves during a throw and
  does not land ends used; `ledger_throw_stack` passes.
- The ledger copies what it holds for a save only when something changed (was 457 copies for one save);
  `ledger_save_reload` and unit tests, seen failing first. `ledger_storage_identical` passes.
- USER_CHECKS says which actions are still expected to raise the lost_track count.

**Broken / open**
- The full suite had not finished at this commit.
- Deferred: town item use, TMs, giving up a quicksave and partner/escort defeats end lost_track; a box's "box <id>" can
  name another waiting item; origin gaps in `ledger_origins.txt`; per-frame ledger cost not measured.

**Next**
- Read the suite result, finish the branch; then plans for the server and for invasions.

## 2026-12-02 (11): item ledger, fixes from the final review (branch `online`, verification running)

**Done**
- Final review of the branch (Opus): 0 critical, 2 important, 8 minor; two minors raised to important.
- A thrown stack item that hits now ends used (hook on DecrementStackItem; scenario `ledger_throw_stack`, seen failing).
- Storage closing a gap keeps identical items apart (hooks on MaybeUpdateStorage; `ledger_storage_identical`, seen failing).
- Ledger file format 2: a snapshot stores only the states that changed (version 1 files are still read). A file that puts
  one item in two places is set aside as damaged. Unit tests seen failing, then passing.

**Broken / open**
- The run of all ledger scenarios and the full suite after these fixes had not finished at this commit.
- Not yet looked at: the ledger copies its whole state on each save write request.
- Origin gaps as in (10); some losses (items used in town, TMs, giving up a quicksave) still read lost_track.

**Next**
- Finish verification, record the deferred minors; then plans for the server and for invasions.

## 2026-12-02 (10): item origins done; docs for the ledger (branch `online`)

**Done**
- Origins: floor pickups (leader and partners), Kecleon shop buy and sale, Croagunk swap, Xatu box appraisal (the box ends
  used, the content names it). All 16 ledger tests passed.
- HANDOFF, FEATURES and USER_CHECKS describe the ledger.

**Broken / open**
- Origins without a row (no test save reaches them): enemy drops (read as floor pickups), mission rewards, gifts, Wonder
  Mail, Recycle prizes, Sell All and storage sales, the dungeon shop. List in `game/src/ledger_origins.txt`.
- The whole test suite was running at this commit; the final review of the branch is still to come.

**Next**
- Read the suite result, final review and one fix pass; then plans for the server and for invasions.

## 2026-12-02 (9): item origins, work in progress (branch `online`)

**Done**
- Origin table parser (`game/src/ledger_origins.{hpp,cpp,txt}`, unit test passes) and read-only hooks that find the call
  behind each add and removal; unknown ones log `ledger: callsite <overlay> <address>` with `EOS_LEDGER_TRACE`.
- Traced in town: Kecleon buy (ov022 0238b0dc), Kecleon sale (ov022 0238ed94), Croagunk swap (ov021 0238bb88 takes the
  parts, ov021 0238bcc0 adds the result).

**Broken / open**
- The table is still empty, so `ledger_origin_shop`, `ledger_sell`, `ledger_origin_swap` and `ledger_origin_box` fail
  (written first on purpose; the box run was still going at this commit). Floor pickup origin has no scenario yet.
- Likely gaps without a test save that reaches them: mission rewards, enemy drops, gifts, recycle prizes, Wonder Mail.

**Next**
- Fill the table from the traces, add the pickup scenario, run `item_ledger|scenario_ledger`; then task 8 and the review.

## 2026-12-02 (8): item ledger follows items in dungeons (branch `online`)

**Done**
- The bag and storage step (section 7) is closed: its 42 ledger and native menu tests passed.
- Dungeons: items put or thrown on the floor keep their ID and get it back when picked up by the leader or a partner;
  throws that hit end "used"; what a defeat takes ends "lost"; floors left behind end their items "lost"; new items carry
  dungeon, floor and a run ID that a resumed quicksave keeps. Held items need nothing: in a dungeon they are bag items.
- Scenarios `ledger_drop_pickup`, `ledger_throw`, `ledger_held`, `ledger_defeat`, `ledger_quicksave` pass run one by one.

**Broken / open**
- Step closed: all 11 ledger tests pass; in the `ledger|coop|dungeon` run only the known `coop_fight` /
  `coop_two_players` pictures differ. `native_menus_dungeon_sos` hit its 900 s limit while another session's sweep loaded
  the machine and passed when run without the limit (836 s): the limit has little room.
- Not tested: a throw that hits a Pokemon, revival by a Reviver Seed, pickup by the leader's own walk, held items in town.
- Where items come from and sales are not recorded yet.

**Next**
- Task 7 (origins), then task 8 (full suite, docs) and the final review.

## 2026-12-02 (7): item ledger follows bag and storage moves (branch `online`)

**Done**
- Plan tasks 1-4: invader spike (`docs/superpowers/specs/2026-12-02-invader-spike-results.md`: 4 invaders can be placed),
  ledger logic, ledger file beside the save, live bag and storage reading.
- Task 5 code: guest hooks look at the items after each bag/storage mover; `RemoveEmptyItems` closing a gap keeps the
  order of identical items; what vanishes during `RemoveUsedItem` ends as "used". Scenarios `ledger_use`, `ledger_sort`,
  `ledger_storage`, `ledger_save_reload` pass when run one by one; scenario files gained `again` (a second run on the
  same save).

**Broken / open**
- Task 5 is not closed: the `ledger|native_menus` ctest run was still going at this commit (no failure in the part done).
- Not followed yet: held items, floor items, throws, defeat (task 6); where items come from and sales (task 7).

**Next**
- Read that test run, close task 5, then task 6.

## 2026-12-02 (6): soft online approved; first plan written

**Done**
- Owner approved the soft online design. Plan for the invader spike and the item ledger:
  `docs/superpowers/plans/2026-12-02-item-ledger-and-invader-spike.md` (branch `online`). Docs only.

**Broken / open**
- Awaiting the owner's review of the plan and choice of how to execute it.

**Next**
- Task 1 of the plan (spike on branch `spike/invaders`), then Task 2.

## 2026-12-02 (5): soft online design written

**Done**
- Design for "soft online" (invaders, bounties, party finder, auction house, item ledger):
  `docs/superpowers/specs/2026-12-02-soft-online-design.md`. Docs only; nothing built.

**Broken / open**
- Awaiting the owner's approval of the design. Section (4)'s items are still open.

**Next**
- After approval: write the implementation plan for step 1, starting with the invader placement spike (section 1a); add the
  online goals to `GOALS.md`.

- 2026-11-25: dump replay that differs (MISMATCH, e.g. after a viewport fix) now offers "Continue anyway" in the dialog instead of only Close (which quit the game). Use it to verify fixes against an old dump.

## 2026-12-04: 0.6.9-1-alpha published (job board fix)

**Done** (user: "please publish the fix for the mission boards via an agent as 0.6.9-1")
- Tag `v0.6.9-1-alpha` on 227d538 (`main`): `fix/job-summary` (fast-forward) + the version commit; also on `main` since
  0.6.9: the three RecompLauncher commits (manifest at the repo's top, AppImage name in start/prepare, settings that match
  the game). No online / bounty work.
- Fix releases of one version: `SKYPC_VERSION_REVISION` (CMakeLists.txt) gives `x.y.z-N-alpha`; empty it at the next
  version bump. RecompLauncher's `version_key` and our `is_newer` order it after `x.y.z-alpha` (strict SemVer would not).
- main + tag pushed to origin and gitea; GitHub pre-release
  https://github.com/AiODillen/SkyPC/releases/tag/v0.6.9-1-alpha with AppImage, Windows zip (cross-built) and
  SHA256SUMS.txt; notes `../work/release-notes-0.6.9-1.md`.
  AppImage `04b6922cb444962d0d0bccf6622511aaf6c1f623ca399a699b3c4aad47a083cd`,
  zip `17085acf7f0165fc62e6da7a920c0c58e5567bba63f78c188bd662a27a19c77e`.
- Evidence: full ctest on the release code 127/127 (`../work/release-0.6.9-1-ctest.log`, -j4; worktree
  `../wt/port-release`); job board pictures looked at; Linux package tests 31/31, SMOKE OK, start screen "Version
  0.6.9-1-alpha" looked at; SOURCE.txt in both packages -> 227d538; recomplauncher.json schema-valid; downloaded assets
  match SHA256SUMS.txt.

**Broken / open**
- Not run on Windows. Older player bug dumps not replayed against this version.
- The in-game update check does nothing in any release so far: `kReleasesUrl` in `game/src/update_check.cpp` is still
  empty (since 0.4.0), so players are not told about new versions by the game itself.
- `main` not merged into `online` (the `port/` dev build): `port/` was in use.

**Next**
- Merge `main` into `online` (version commit: `CMakeLists.txt`, `game/CMakeLists.txt`, `release_info.cpp`), `./dev port build`.
- Decide about the update check (set `kReleasesUrl` to the repository's releases API).

## 2026-12-04: the Job Summary beside the job lists (branch `fix/job-summary`; released as 0.6.9-1-alpha, above)

**Done** (user: single-screen play showed the job list but never what a job asks or pays)
- The DS's lower-screen "Job Summary" is drawn right of the list and follows the highlighted job: Job Bulletin Board, Outlaw
  Notice Board, the board's Job List, X > Job List, also with the actions menu and Delete's Yes/No open (nothing covered).
  Only in the single-screen layout with native UI on; presentation only (no guest writes). `menu_layout::beside_summary`,
  `Snapshot::job_summary`, main.cpp `place_native_ui`; the Wonder Mail S letters are placed one by one (`spaced_rows`).
- New scenarios, pictures looked at: `job_summary` (16:9), `job_summary_4_3` (menu and HUD size 200%), `job_summary_21_9`.
  Units: `native_ui`, `menu_layout`. The pictures of `job_board_list`, `native_menus_board_outlaw`, `native_menus_board_delete`
  and `native_menus_x_job_delete` change (the summary is there now).
- Against the commit before: native UI off gives identical pictures and frame hashes (20801 lines compared); stacked layout
  gives identical state hashes (18900 frames), pictures equal up to the run-to-run noise noted in USER_CHECKS (Bugs).

**Broken / open**
- Not covered: a summary shown without a list (Wonder Mail S received by password, ov06 accept screens): still hidden there.
- The dungeon's Others > Mission objectives has no lower-screen summary: unchanged.
- References are in this worktree's `scenarios/goldens/` only (git-ignored): copy the seven job folders to `port/scenarios/goldens/`
  at the merge. Full ctest not run. Not in the `port/` dev build (another branch is checked out there).

**Next**
- Merge `fix/job-summary` into the branch the next release comes from (`main.cpp` and `game_ui.cpp` also change on `online`),
  copy the references, `./dev port build`, run `ctest -R 'job_|native_menus_board|native_menus_x_job|menu_layout|native_ui'`.

## 2026-12-03: 0.6.9-alpha published (jobs can be deleted; menu fixes)

**Done** (user: "merge the fixes we did ... then publish a new version with all the fixes")
- Tag `v0.6.9-alpha` on 34bd69e (`main`). main + tag pushed to origin and gitea; GitHub pre-release
  https://github.com/AiODillen/SkyPC/releases/tag/v0.6.9-alpha with AppImage, Windows zip (cross-built) and SHA256SUMS.txt;
  notes `../work/release-notes-0.6.9.md`.
- Evidence: full ctest on the release code 118/120, the 2 failures being the intended picture changes (references updated after
  looking, rerun passed); Linux package tests 30/30, SMOKE OK, start screen "Version 0.6.9-alpha" looked at; SOURCE.txt in both
  packages -> 34bd69e; downloaded assets match SHA256SUMS.txt.
- `main` merged into `online` (dev build).

**Broken / open**
- Not run on Windows. Older player bug dumps not all replayed against this version.
- Menus not covered: receiving rescue mails, sending Wonder Mail S, the ticket lottery, menu styles other than the tested one.

**Next**
- Full ctest result of `online` after the merge: see that branch.

## 2026-12-03 (menus 2): jobs could not be deleted; the same fault elsewhere

**Done**
- Job list > job > Delete showed neither menu: the Yes/No is a second plain menu over Take Job / Delete / Exit, both were taken
  from the game and the port had one plain-menu panel, so it drew none (default "No": A cancelled). Reproduced from `eos-board`;
  no player report file was found. Now the menu waiting for input has the panel and the others are drawn beside it
  (`stack_plain_menus`). Both places checked against the original: notice board and main menu (X > Job List).
- Same fault class for any two windows of one kind (3 rich menus; second list/collection/advanced/moves/talk box/alert): all
  drawn now. Unit test `test_everything_drawn`; `Snapshot::drawn()` is the one list of what the port draws.
- An unavailable row under the cursor ("Job List" with no job) looked selectable (pale text on the green bar): dull bar, red text.
- Dungeon move actions (Use / Set / Shift) showed every entry unavailable and could not be clicked: the option states are on the
  stack in DTCM, which the model refused to read; and only bit 0 means unavailable (EU IsMenuOptionActive). `guest_data` now.
  The grey/red difference was under the default picture limit: give menu pictures a 0.05 limit.
- Every scenario now runs with `EOS_UI_VANISH_TRACE=1` and forbids `VANISH`. The `skip_seen_scenes` portrait line was a false
  alarm of the trace (a window the game had destroyed kept its claim; native and original frames 1055-1095 match): fixed.
- New scenarios, pictures looked at: `native_menus_board_delete`, `native_menus_x_job_delete`.

**Next**: see the newest section for the release; `online` needs `main` merged (`main.cpp` conflicts possible: behaviour keys).

## 2026-12-02 (menus 1): full menu coverage pass: friend code, Sky Jukebox, Options menus (branch `menus`)

**Done** (user: "Try to get full coverage of all menus in the game"; worktree `../port-menus`, because `port/` is in use)
- Friend code entry (title > Other > Nintendo WFC): the digit pad and the question box were hidden and never drawn. Causes: only
  the first journal panel / talk box of a kind is drawn, while every one was claimed. Now the entry windows are drawn as text
  boxes with their cursor, the main screen's talk box comes first, and the other screen's stays original beside it.
- Sky Jukebox (song list, playback controls, "Buttons locked", "Locked"), Options (ground and dungeon) and Window Option were
  game-drawn: native now (`journal_panel`, behaviour key `panels N`). Title "Other" with 8 entries kept inside the picture.
- Script menus 0-95 opened through Xatu: those that open anything are native (before this change's build for ids 0-15).
- New scenarios, pictures looked at: `native_menus_title_{jukebox,friend_code}`, `native_menus_{ground,dungeon}_options`.
- Full ctest on this code, hidden-window detector on: 111/118; the other 7 were pictures of menus that touched the top edge and
  moved a few pixels down with the rim margin (compared by eye, references updated), rerun 7/7 (`../work/menus-{full,rerun}.log`).

**Broken / open**
- Not in the `port/` dev build and not released: `port/` is on `online` with another session's work.
- The updated and new references are in `port-menus/scenarios/goldens/` only (not in git): copy them to `port/scenarios/goldens/`
  at the merge (title_other, title_wonder_mail, ground_others, board_outlaw, job_board_list, opening_layouts, dungeon_sos, and the
  four new scenarios).
- Not checked: receiving rescue mails / A-OK / thank-you, sending Wonder Mail S, the ticket lottery, SOS picker, evolution
  beyond the refusal, the other four menu styles. End credits and the debug menu are game-drawn on purpose.
- The Window Option frame type has no visible effect on native panels (they use the menu style).

**Next**
- Merge `menus` into the branch the next release comes from (`main.cpp` also changes on `online`: behaviour keys), copy the
  references, `./dev port build`, full ctest.

## 2026-12-02: 0.6.8-alpha published (menu fixes)

**Done** (user: "Publish the new fixes and tests under a new version")
- Tag `v0.6.8-alpha` on 4c8ef49 = main (0.6.7) + six UI fix / test commits from `coop` (code identical) + version; no co-op
  code. main + tag pushed to origin and gitea; GitHub pre-release
  https://github.com/AiODillen/SkyPC/releases/tag/v0.6.8-alpha with AppImage (227.7 MB), Windows zip (94.3 MB, cross-built)
  and SHA256SUMS.txt; notes `../work/release-notes-0.6.8.md`.
- Evidence: full ctest on the release code 114/114; Linux package tests 30/30, SMOKE OK, start screen "Version 0.6.8-alpha"
  looked at; SOURCE.txt in both packages -> 4c8ef49; downloaded assets match SHA256SUMS.txt.
- The release also carries testing aids (`faint`, `acting enter/menu`, EOS_TEST_WONDER_MAIL_AGREE); inactive in normal play.

**Broken / open**
- Not run on Windows. Older player bug dumps not all replayed against this version.

**Next**
- Merge main into `coop`. Menus not covered: receiving rescue mails, sending Wonder Mail S, the ticket lottery.

## 2026-12-02 (5): right alignment limited to a lone amount

**Done**
- Full `ctest` after (4): 119 tests, only the known `coop_fight` / `coop_two_players` failures (`../work/check-all6.log`).
  `native_menus_dungeon_{sos,defeat}` pairs looked at: the original pass shows the game's pictures, content matches.
- Comparing pictures by eye found a regression from (3) that the default tolerance let pass: shop prices and the bag count
  ("1/ 16") touched their window's right edge. Right alignment now applies only to a number alone on its row (money box).
  Shop / wares / storage list pictures now have a 0.05 % limit. Dev build rebuilt.

**Broken / open**
- Not yet verified: the affected scenarios are being rerun (`../work/zz_ex/upd3.sh`).
- To check: `dungeon_auto_explore` passed in ctest although its output pictures (256x192) and references (1280x720) differ in size.

**Next**
- Read the rerun's results; then receiving rescue mails, sending Wonder Mail S, the ticket lottery.

## 2026-12-02 (4): the original pass of dump scenarios showed the native picture

**Done**
- Cause: a `--load-bug-state` replay dropped every `--set-at-frame` dated before its checkpoint, including the comparison run's
  `debug.show_original=true` (and scenario `setting` lines). They now apply on the first frame after the checkpoint (main.cpp).
- `tools/scenario_test.py` fails a scenario whose original pass drew the same pictures as the native one. Dev build rebuilt.

**Broken / open**
- Not yet verified: `native_menus_dungeon_{sos,defeat}` are being rerun with `--update`; the references written for section (3)
  had native pictures in the `_original` files.
- Full `ctest` still not run since section (3).

**Next**
- Look at the new pairs (`../work/zz_ex/pairs.py`), then `./dev port test -j6 > ../work/check-all6.log`.

## 2026-12-02 (3): money numbers; defeat and SOS mail tests

**Done** (user: "okay next. and do make the monex box nicer")
- Native numbers no longer show a hole after the thousands comma ("5,000", "Exp. Pts.: 1,679"); the money box's amount ends at
  the box's right edge as in the original (looked at: Xatu money box, bank boxes, "The Last Outing").
- New test command `faint` (input_script, `cfie::request_faint`). A `--dump` replay now keeps `--poke-at-frame` pokes that lie
  after its checkpoint (they were all cleared).
- New scenarios `native_menus_dungeon_defeat`, `native_menus_dungeon_sos` (local dump `bug-destination-cursor`): rescue question,
  quicksave notices, awaiting-rescue title menu, Friend Rescue, Rescue Mail / Get Help, send ways, Friend Rescue Password: all
  drawn natively (single-run pictures looked at).

**Broken / open**
- Full `ctest` not yet run on this change (the number join and right alignment can move other pictures with amounts or prices).
- Not covered: receiving mails / A-OK / thank-you, in-town SOS picker, sending Wonder Mail S, the ticket lottery.
- Known failures from before: `coop_fight` / `coop_two_players` pictures.

**Next**
- `./dev port test -j6 > ../work/check-all6.log`; look at every changed picture before `--update`.

## 2026-12-02 (2): paid services with items, assembly, guild books; the record box's rule

**Done** (user: "alright continue with the rest")
- Scenarios `native_menus_town_{xatu_boxes,spinda_order,croagunk_swap}`, `native_menus_{assembly,guild_faq,diary_sunflora,
  diary_bidoof,accept_member}`: all native, checker silent, pictures looked at. New command `acting menu/OLD/NEW`.
- Fixed: the [BAR] text tag's line (title rule of the "Adventure Record" box) was not observed: new hook 0x02026354
  (`eos_ui_bar_completed`, presentation only).
- Full `ctest`: 117 tests (`../work/check-all5.log`), no `native check` line; the only failures are the known `coop_fight` /
  `coop_two_players` pictures (co-op camera).

**Broken / open**
- (fixed in section (3)) the money box's "5, 000" gap.
- Not covered: SOS mail, sending Wonder Mail S, the ticket lottery (docs/NATIVE_UI_TESTS.md).

**Next**
- SOS mail needs a way to lose in a rescue-able dungeon (a test command that faints the team).

## 2026-12-02: the rest of the menu tests; five native menu defects fixed

**Done** (user: "continue the work on the tests for native menus for the parts that we left out")
- New scenarios: Croagunk (two), Spinda, Recycle, Xatu, Dojo, bank amount entry, Dojo maze results, title Wonder Mail S, title Other
  (docs/NATIVE_UI_TESTS.md). New script command `acting enter/LEVEL`.
- Fixed: Recycle "Item" list and Croagunk "Swap/Info/Exit" were drawn by the game (menu flag partial_menu 0x400000); Croagunk's team
  list too (team selection menu 0x02031530, advanced-menu layout); the Dojo maze list ghosted behind the native one
  (ResumeAdvancedMenu wipes the journal: a slot that was ours stays ours while it has no text). These write the guest's map list
  differently: replay behaviour "menus N", off for older dumps.
- Fixed (presentation): the bank's amount entry had no mark on the selected digit (now the green bar); the "Adventure Record" box
  lost its title and lower labels (printed before "Name:", read as a page turn: a glyph filling an empty row below other text is
  not one; unit test in tests/test_native_ui.cpp).
- Full `ctest`: 109 tests (`../work/check-all4.log`), no `native check` line. Failures: `coop_fight` / `coop_two_players` pictures (known,
  co-op camera) and two references that showed the old defects, refreshed and rerun to PASS: `native_menus_town_link` (the Link Shop's
  team list is 0x02031530, now native) and `destination_cursor` (the faint "Destination" ghost noted 2026-12-01 is gone).

**Broken / open**
- The "Adventure Record" box has no rule under its title (the original has one); not chased.
- Not covered: see "Not covered yet" in docs/NATIVE_UI_TESTS.md.

**Next**
- User checks in docs/USER_CHECKS.md; then Xatu/Spinda with items, SOS mail.

## 2026-12-01: Game Hints and ghost-title fixes, town menu scenarios

**Done** (user: "fix the 2 bugs and then go to the next targets ... walk to town")
- Game Hints (and any tall menu): the native panel never grows past the picture and stays inside it (main.cpp place_native_ui).
- Ghost titles: a window the game drew itself earlier (claim said no, e.g. the team list under the summary pages) and the port
  draws now left its old text on the displayed map. `suppress_text_map` now always lists a claimed window's rectangle so its
  zeroes reach the displayed map (native_ui_bridge.cpp; it writes the guest's list, so it is a replay behaviour: behaviours.txt
  "ghosts N", off for older dumps). Found with the claim trace: team list orig at frame 1952, native again at 2355. The
  team-list ghost is gone (`native_menus_ground_team` iq pictures).
- Town: story point 14 from `eos-board` lands in free walking in Treasure Town; scenarios `native_menus_town_{bank,link,wares,shop,
  storage}` (walk recipe and positions in docs/NATIVE_UI_TESTS.md). Checker silent on all of them.
- `native_menus_ground_team` now reaches Check IQ (IQ Skills list with description).
- Full `ctest` after all this: 97 tests, 95 passed; only `coop_fight` / `coop_two_players` pictures differ (the co-op branch's camera;
  no `native check` line anywhere) (`../work/check-all3.log`).

**Broken / open**
- Not reached yet: Xatu, Croagunk, Spinda, Dojo, Day Care (south/east of the town; the roads east and south end at Chimecho in
  the crossroads), Outlaw board with jobs, Chimecho's assembly, result screens.
- The faint "Destination" title in `destination_cursor` stays: it is in the restored dump's maps, drawn by the game at its own
  position about 12 DS px left of the native panel (the panel and the original window are offset in that 21:9 dump). Not
  chased further; a fresh run (a save, not a dump) would show whether the panel placement is off.
- Outlaw Notice Board scenario added (`native_menus_board_outlaw`). Results after a story dungeon are talk boxes only.
- Dojo: Marowak's first-visit talk (~2400 frames, loops while A is held); the maze list behind the cave arch is not reached.
- Day Care: needs story 29.92+ and an Egg in the game state; both poked: `native_menus_town_daycare` (done).

**Next**
1. Find the Dojo/totem-stall roads (explore with 150-frame pictures), then their scenarios; Outlaw board; assembly; results.

## 2026-12-01: native UI test suite (checker, menu scenarios), job list and disabled-row fixes

**Done** (user: "I would say we build a Testsuite for the native ui ... check if everything renders correctly", "Yes do all that")
- Live checker `native_ui_check` (docs/NATIVE_UI_TESTS.md): the game's own row arrow (input cursor context) against the native
  bar, every frame, `native check: FAIL` lines fail every scenario (`EOS_UI_CHECK=1`, set by scenario_test.py). Unit test
  `native_ui_check`. `Snapshot::bar_line` is the one rule for the bar line, used by the panels and the checker.
- Job list fix (player report 171681): the bar follows the game's arrow, not `selected` as a line number (two lines per job).
  The job-board save now has 7 jobs (DUNGEON_REQUEST_LIST 1-4 patched in; the save spots in both data folders are updated).
  Test `job_board_list`. Unavailable menu rows are in the game's red (was dim green).
- Destination cursor fix and `dump NAME` scenario command (earlier today, see below).
- Scenario runner: `pair FRAME LABEL` = native picture + the same frame from a second run with the original rendering from the
  start (switching to original mid-run leaves the windows empty). 9 menu scenarios: `native_menus_dungeon_{main,items,team,
  others,ground}`, `native_menus_ground_{main,items,team,others}`; every pair looked at; checker clean on all of them.
- Full `ctest` (83, checker on in every scenario): 81 passed; the 2 failures are `coop_fight` / `coop_two_players` pictures (the co-op
  branch's shared camera framed them differently; no `native check` line). The 9 menu scenarios + `job_board_list` +
  `destination_cursor` re-run without `--update`: 15/15 (`../work/check-all.log`).

**Broken / open** (found by the pairs; also in USER_CHECKS Bugs)
- Ground X > Others > Game Hints: the native list is drawn 1.6x at the top-left, cut off at the bottom, without the original's
  frame, title ("Game Hints") or close icon (ParentMenu 0x0202AEF0, 8 rows in an 18x18-tile window, flags 0x411833).
- A faint game-font ghost title ("Poképalsaa", "Destination") shows behind some native submenus (member menu over the team
  list; the Destination list after reopening).
- Scenario `coop_two_players` / `coop_fight` references are from before the co-op branch's shared camera (other session).
- Not covered: shops, storage, bank, day care, dojo, link shop, Outlaw board with jobs, Chimecho's assembly, result screens
  (docs/NATIVE_UI_TESTS.md "Not covered yet").

**Next**
1. Fix Game Hints and the ghost titles; then more menus (each needs a save or dump: shops and storage first).

## 2026-12-01: crossroads Destination list had no cursor (bug dump bug-20261201-184022-80179)

**Done** (user: "check the latest bug dump"; dump text "indicator for dungeon selection broken", 0.6.5, RecompLauncher)
- Cause: the Destination list is an advanced menu (0x0202C058) made display-only (no_cursor 0x800000, state 8) and then
  resumed for input. ResumeAdvancedMenu clears the bit only in the menu's own flags (struct advanced_menu +0xFC); the
  native model read the input context's copy (+0x14), which keeps it, so no bar or arrow was drawn while Up/Down worked.
- Fix: native_ui_model.cpp reads the advanced menu's flags at +0xFC (trace: 0x809833 in state 8, 0x9833 once resumed).
  Collection menus also clear the bit on resume, but the native collection menu does not use it.
- Test `scenario_destination_cursor`: new scenario command `dump NAME` (scenario_test.py) replays a local bug dump in
  scenarios/NAME (all its settings-N.ini are needed) and runs the steps from the checkpoint. It closes the list, walks right
  to open it again, presses Down/Up: pictures beach_cave / drenched_bluff / beach_cave_again (looked at, the bar follows).
- Possibly part of player report 171681 ("cursor usually invisible"): other display-then-resumed advanced menus had the same.

**Broken / open**
- In the replay a faint game-font "Destination" title with a rule shows above the native panel; not in the user's 0.6.5
  screenshot. Not checked whether it comes from reopening the menu in the replay or is new (the dump's settings timeline
  overrides `setting` lines, so a native_ui=off comparison from the dump did not work).
- Job list two-line rows (report 171681) still open.

**Next**
1. The user checks the Destination list (and the faint title) in a real session.
2. Job list rows with the `job-board-test` save spot.

## 2026-12-01: a save with jobs on the board, for player report 171681

**Done** (user: "can you reproduce a save from a story jump where we can see the board? so i can verify myself?")
- Why the boards were empty after story jumps: GenerateDailyMissions needs PERFORMANCE_PROGRESS_LIST[3], set only by
  chapter 3's board scene (HANDOFF trap). Patched save `job-board-test.sav` (flag 3 + Mt. Bristle open/conquered; both
  save copies and checksums fixed) put in both data folders' `save_spots/` and in `scenarios/eos-board`.
- Checked headless: F1 save spot equivalent (`--story-point 6`, auto Continue): the dungeon return generates the jobs, the
  story jump runs from free walking, and the Job Bulletin Board opens with a job (Deliver Oran Berry, Beach Cave B2F).
  No crash (`../work/zz_bd/run.log`).

**Broken / open**
- Only one job is generated at this story point, so "Down lands on the location line / stops at job 2" needs more
  jobs (a later story point or a few in-game days). Not fixed yet.
- Saving in bed after a story jump did not work in scripted runs (the bed's save script never started).

**Next**
1. The user checks the list with the save; then fix the native list's row mapping (two lines per job) with a scenario
   test on `eos-board`.

## 2026-12-01: player report 171681 (menu cursor, job board) - not reproduced yet

**Done** (user: "new bug report ... cursor in the new menus is usually either invisible or doesn't function correctly")
- Log only (Downloads/skypc-report-171681-skypc.log): RecompLauncher, NVIDIA RTX 4070, 8x, ARM9 4x, display-rate 3D, a
  save past Mt. Bristle, no errors. Moves list cursor checked headless: visible in classic/soft/cards/rim/glass and at
  ARM9 4x. Ground X menu cursor fine.
- Scripted route to the guild B1F boards found (story point 6 from eos-town-user, ~14300 frames; file in USER_CHECKS).
  Both boards are locked there (red in the original), so the job list could not be opened.
- Found on the way: native menus show disabled items almost like enabled ones (USER_CHECKS Bugs).

**Broken / open**
- Job list bar on the job's second (location) line, bar stopping at job 2: needs a state with jobs.

**Next**
1. A save with jobs on the board (user's later save or the player's dump), then fix the list row mapping (two lines per job)
   with a scenario test; check disabled-item colour at the same time.

## 2026-12-01: save prompt after the first night was invisible (top-first single screen)

**Done** (user: "after the wigglytuff talk where we create our team, after going to sleep the save prompt is not visible on the main screen")
- Cause: the bedtime scene M02A0113 fades both screens to black, then the save prompt ("Would you like to save your
  adventure?", HANYOU_SAVE_FUNC) and the Quick Tip lines come as native windows of the bottom screen. The scene has no
  layout row (automatic): with `display.swap_screens=false` both blank screens leave the top shown, and automatic scenes
  never drew the hidden screen's windows, so the prompt and tips were lost (all-black shots 20500-20800 before the fix).
- Fix (main.cpp `place_native_ui`): a scene with no row overlays the hidden screen's windows like `other=overlay`; rows
  that must keep them away (walking, dungeon, top menu, team-name keyboard) already say `other=hide`. This also covers
  any other unlisted cutscene whose talk sits on the screen not shown (e.g. a picture on top with top-first play).
- Other save prompts checked: C00A0201 (chapter 3 morning, crew room) shows the map's screen; dungeon-entrance `enterNN`
  prompts run under the walking rows (show=bottom, the prompt's screen).
- Test `scenario_save_prompt_first_night` (eos-guild, story point 3, swap off): picture of the prompt and of the tip,
  looked at. Full `ctest -L scenario` 45/45 (`../work/savepr_scen.log`).

**Broken / open**
- Nothing known. Rows with `other=hide` and `show=auto` (C00A0201) would still hide a window on a hidden blank screen.

**Next**
- Continue the co-op work below.

## 2026-12-01 (51): co-op shared camera between the two players (branch `coop`)

**Done** (user: "continue with coop", then "wait at the next possible place")
- In co-op the dungeon camera's position sits halfway between team slots 0 and 1; the camera target stays the leader
  (`coop_hooks.cpp` `camera_at`, same four UpdateCamera point hooks). `EOS_COOP_CAMERA_SLOT=N|mid` overrides it for tests.
- ctest `coop_camera` now checks the `mid` mode: same game as without the hook at 9100-9900, camera halfway
  (e.g. frame 9100: camera 112, leader 124, partner 100). PASS.

**Broken / open**
- Not run yet: the other co-op scenarios (`coop_two_players`, `coop_one_player`, `coop_free_roam`, `coop_fight`); their
  screenshots will change with the moved camera, so goldens need a look and a refresh.
- Players far apart still leave the picture (no zoom / clamp); AI slots 2-3, menus on player 2's turn untested.

**Next**
1. `./dev port test -R coop -L scenario`, look at the new pictures, refresh goldens.
2. Netplay over loopback (build step 4).

## 2026-12-01 (50): co-op fight test; leader fix during player 2's action (branch `coop`)

**Done** (user: "ok next")
- `scenario_coop_fight`: a Shellos comes up on Drenched Bluff B1F; player 1 attacks, player 2's turn waits for player 2
  (no free-roam pass with an enemy in view, even while player 1 holds Right), then player 2 attacks; trace `coop: slot N
  action 50`, both hit pictures looked at (`../work/coop/fight_goldens.png`).
- Fix: `eos_tc_action_begin` used `tc_manual` instead of `tc_manual_on()`, so co-op left player 2's member as the leader
  during its own action (a faint there would have ended the run).
- Test helpers: `go N` now lasts N frames (was 1); `go`'s stairs position read as 16-bit (was garbage x 37027857).
  `input_script` checks `go 300`.
- The user's agent added the online infrastructure decision (relay/rendezvous on the aio server) to COOP.md; committed here.
- Tests: unit 35/35 (`native_presentation_report` failed once while another agent rebuilt `build/game/skypc` mid-run; passes alone), scenarios 44/44 incl. `coop_fight`.

**Broken / open**
- Camera stays on player 1 (player 2 can leave the picture). AI slots 2-3 and menus on player 2's turn still not tested.
- A `pass` request waits until its slot's turn (fine for the router, a trap for scripts; COOP.md "Fight test").

**Next**
1. Shared-screen camera between the two players (COOP.md "Each player's own view"; position-only hooks are safe).
2. Netplay over loopback (build step 4): two processes, host/join arguments, from `ds_compare.cpp` / `follow_frame`.

## 2026-12-01 (49): co-op step 2c, free roam (branch `coop`)

**Done** (user: "alright nexrt")
- With no enemy in view, an idle player passes while the other walks (host asks, recorded as `pass N`; guest jump hook
  `eos_coop_pass` 0x022F1AC4 -> the game's pass path 0x022F1D48). Details: COOP.md "Step 2c".
- Evidence: `scenario_coop_free_roam` (P1 alone x 7->10, P2 alone y 26->22, ~25 frames a step; picture
  `scenarios/goldens/coop_free_roam/roamed.png` looked at), recording with 8 passes replays identically (`../work/coop/r2`,
  `r3`), `input_script` pass test (first version reused a Script and failed; fixed); `ctest -LE scenario` 35/35, full `-L scenario` 43/43 (`../work/coop/scenarios-2c.log`).
- COOP.md: the "Team members" heading lost in the 2b edit is back.

**Broken / open**
- Camera stays on player 1: player 2 walking away leaves the picture.
- Enemy-in-view switch (back to waiting for both) not covered by a test; needs a save near an enemy.

**Next**
1. A save next to an enemy: test the switch back to turns together and both players attacking (2a/2b/2c in a fight).
2. Shared-screen camera between the players (or per-player views, build step 5), then netplay over loopback (step 4).

## 2026-12-01 (48): co-op step 2b, both players' moves shown together (branch `coop`)

**Done** (user: "okay after the run 2b")
- The full scenario run for 2a: 42/42 passed (`../work/coop/scenarios-all.log`).
- 2b: on player 2's turn the game no longer shows player 1's move first or moves the camera; both moves play together on
  player 1's next turn. A round of two steps takes ~25 frames instead of 82 (trace: three rounds done at guest frame
  1042, was 1236). Hooks `eos_coop_skip_display` (RunLeaderTurn 0x022ECD48), `eos_coop_skip_camera` (SetLeaderAction
  0x022F18E0); `eos_tc_partners` skips its flush in co-op; `coop::switch_to` clears the input when the turn changes hands
  (needed now that no frame passes between the turns). Details: COOP.md "Step 2b".
- Evidence: `scenario_coop_two_players` (with the new timing expect) and `scenario_coop_one_player` pass; mid-step pictures
  `../work/coop/b2/grid.png` show both walking at once; a recording replays with the same trace (`b3`/`b4`);
  `ctest -LE scenario` 35/35, full `-L scenario` 42/42 (`../work/coop/scenarios-2b.log`).

**Broken / open**
- One person playing both members now picks the partner's move before the leader's step is shown.
- Not seen: attacks and items on player 2's turn with player 1's move pending, AI slots 2-3, menus on player 2's turn.

**Next**
1. 2c free roam (no enemy in view: each player walks without waiting for the other), COOP.md "How actions become turns".
2. A fight test (a save next to an enemy) for 2a/2b: both players attack, the log shows both hits.

## 2026-12-01 (47): co-op step 2a, two players turn by turn (branch `coop`)

**Done** (user: "ok next")
- Setting `game.coop` (Gameplay options > Two players (co-op)): in a dungeon the leader's turns take player 1's input, the
  partner's turns the second gamepad's (script `p2 press|tap|stick`); slots 2-3 keep the AI; no player 2 = player 1 plays
  both. Code: coop.hpp, coop_hooks.cpp (`coop::owner`, `note_leader_frame`, AI-loop skips), speed_hooks.cpp (team control
  hooks include co-op), main.cpp `coop_player2` / `coop_route`, input_script `player`. Details: docs/COOP.md "Step 2a".
- First try routed one turn late (P2's Up moved the leader): the game reads a turn's input in the frame it starts. Fixed by
  clearing DUNGEON_BUTTON_INPUT on the first loop frame of another slot's turn.
- Evidence: `scenario_coop_two_players` (leader x 7->10, partner y 26->23; picture `scenarios/goldens/coop_two_players/
  walked.png` looked at), `scenario_coop_one_player`, `input_script` p2 test, `ctest -LE scenario` 35/35, a recording
  replayed without p2 steps gives the same trace (`../work/coop/c1`, `c2`). Full `-L scenario` run: see the next section
  or `../work/coop/scenarios-all.log`.

**Broken / open**
- Not seen: AI slots 2-3 (test save has 2 members), menus opened on player 2's turn, a "Player 2" turn sign.
- Turns are sequential (each member's step ~41 frames).

**Next**
1. 2b: both players act together (COOP.md "How actions become turns").
2. A test save with a 3-4 member team for the AI slots.

## 2026-12-01 (46): co-op step 1, the camera check (branch `coop`)

**Done** (user: "alright start on a new branch")
- Branch `coop` in port/. `game/src/coop_hooks.cpp` + hooks.txt "Co-op": with `EOS_COOP_CAMERA_SLOT=N` (testing only)
  UpdateCamera's four position stores take team slot N's position; the camera target stays the leader.
- Result: same game. ctest `coop_camera` (new, label scenario, `tools/coop_camera_test.py`, script
  `tests/coop_camera_walk.txt`) passes: Drenched Bluff walk + move 1, dungeon RAM equal at 9100-9900 except display
  data, the camera is on the partner (e.g. (28, 460) at 9700). Pictures looked at: `work/coop/s1/frame_009700.png`
  (camera on Piplup) vs `work/coop/s0/` (on the leader), same positions.
- First try moved display_data::camera_target instead: the team stopped walking at frame 9024 (the game re-points the
  camera at the leader with a pause); runs never re-met. Recorded in COOP.md: never move the target.
- `ctest -LE scenario` 35/35, `scenario_dungeon_team_control` + `scenario_widescreen_dungeon` pass.

**Broken / open**
- Not checked: dark floors (light circle around the camera?), camera pans to enemies, floor changes, the minimap.

**Next**
1. COOP.md build order step 2: per-member ownership + simultaneous turns, two pads, local
   (`eos_tc_*` in speed_hooks.cpp; router before `runtime_->set_buttons` in main.cpp `update_input`).
2. Extend `coop_camera_test.py` to a dark floor and a fight when a save with one exists.
- (done: 0.6.6-alpha, section above)

## 2026-12-01 (45): co-op design agreed (both players lead)

**Done** (user: "i want the players both to feel like they are the party leader", "track the timestamp of a players action
and recreate the game inputs on the host", "yes okay write that")
- `docs/COOP.md` rewritten: host's game is the authority (no separate state server: it would reimplement the dungeon engine
  or need the game on a server), lockstep input stream ordered by host arrival, free roam out of combat + simultaneous
  turns in combat, clock effects once per round, own camera/HUD/port-drawn menus per player, shared cutscenes/stairs.

**Next**
1. Camera check (COOP.md build order step 1): two lockstep processes, one with the camera on team slot 1, compare
   `state_hash()` on Drenched Bluff.
2. Ownership + simultaneous turns, local, two pads (`eos_tc_*` in speed_hooks.cpp, router in main.cpp `update_input`).

## 2026-12-01 (44): co-op mode design study (no code)

**Done** (user: "look into how we could implement a coop mode (splitscreen and online)")
- `docs/COOP.md`: P2 plays the partner in dungeons on top of Complete Team Control (per-member ownership + an input router
  choosing the pad by the acting member); online = delay-based lockstep reusing the DS-window follower path (inputs only,
  each player's own ROM, ROM CRC + build id checked, host save sent read-only, settings and guest width locked, state-hash
  desync check); split screen needs a second render-only lockstep process or a native dungeon renderer (research).

**Broken / open**
- Not checked yet: whether the dungeon camera follows the swapped leader pointer during a manual partner turn.
- Open for the user: achievements on the client side of netplay (casual or not); local co-op only, or online too.

**Next**
1. Local co-op: `game.coop` + per-member ownership in `eos_tc_partners` (speed_hooks.cpp) + router before
   `runtime_->set_buttons` (main.cpp `update_input`), scenario with a `p2` step.
2. Netplay over loopback (two processes), starting from `ds_compare.cpp` and `follow_frame`.

## 2026-12-01 (43): 0.6.5-alpha published (achievements)

**Done** (user: "push the accievcements as version 0.6.5")
- **0.6.5-alpha published:** tag `v0.6.5-alpha` on 9e660d5; main + tag pushed to origin and gitea; GitHub pre-release
  https://github.com/AiODillen/SkyPC/releases/tag/v0.6.5-alpha with the AppImage (227.6 MB), the Windows zip (94.2 MB,
  cross-built) and SHA256SUMS.txt (also `dist/SHA256SUMS-0.6.5.txt`); notes `../work/release-notes-0.6.5.md`.
- Evidence: full `./dev port test` on 9e660d5 74/74, none skipped. Linux package tests 29/29, SMOKE OK, start screen "Version
  0.6.5-alpha" looked at (`dist/smoke-linux.png`). SOURCE.txt in both packages -> 9e660d5; the packager's game data scan ran
  on both; `check_no_game_data.py` clean (472 files). The published files were downloaded and match SHA256SUMS.txt.
- The launcher list's `versions` was ">=0.7.0", which left this release out: now ">=0.6.5" (main.cpp, test_achievements.cpp,
  `tools/recomp-achievements.json`, PUBLISHING.md).
- The first full run was 59/74 (15 pictures differed). No game code was at fault; only tests changed:
  - 14 older scenarios: the new achievement pop-up covered the pictures (outside it at most 32 pixels differed). They now set
    `interface.achievement_toasts=false`; their references are unchanged (`achievements_unlock` tests the pop-up).
  - `achievements_wonder_mail`: the warning opens over 0.2 s of real time but the script waited 20 unpaced frames, and its
    reference was itself taken mid-animation (pictures at waits of 16-24 frames pass through it towards the settled window).
    Now `sleep:800`, the password step moved to frame 3000, and that one reference remade and looked at (old one:
    `../work/golden-backup-0.6.5/`).

**Broken / open**
- Still untested: late-game flags set by the game itself, the real RecompLauncher, this version on Windows or Proton.
- Toasts show one at a time: `dungeon_team_control` showed that an achievement pop-up delays the "Team control: Manual"
  note behind it. Not changed.

**Next**
1. The user checks 0.6.5 (USER_CHECKS.md: achievements, Windows zip).
2. Submit `tools/recomp-achievements.json` with the RecompLauncher entry (PUBLISHING.md "Achievements").
3. Decide whether gameplay notes should go ahead of achievement pop-ups.

## 2026-11-30 (42): the player is warned before achievements are turned off

**Done** (user: "we need to warn the player before disabling the achievements in any case")
- Wonder Mail S: when the game's password screen asks for the password, a warning opens (Keep achievements / Use Wonder
  Mail S). Nothing is turned off without "Use": a password typed otherwise is refused through the game's own check (it says
  the password is wrong) with a note. Scenarios `achievements_wonder_mail` (Use: blocked, picture) and
  `achievements_wonder_mail_keep` (Keep: refused, not blocked, later unlocks still work).
- Release builds: the cheat keys, Debug story/scene jumps, Load bug dump and a save spot with a story point ask first
  ("Achievements will pause", Cancel / Continue). Scenario `achievements_release_confirm` (Cancel queues nothing, Continue
  jumps and pauses; picture). Development builds never pause, so they do not ask.
- `ctest -R achievements` 11/11, `ctest -LE scenario` 35/35; both warning pictures looked at.

**Broken / open**
- The cheat keys' question is tested only through the shared function (the menu path): UI-script key presses do not reach
  game hotkeys.

## 2026-11-30 (41): 70 achievements (legends, treasures, funny, glitched); Wonder Mail turns them off per save

**Done** (user: "think of more convoluted achievements, like getting all 10 legendary treasures, or their legendary guardians
in your team. or full pokedex, or some other funny stuff. also maybe we can add some that you can only get with glitches.
also disable achievements if wonder mail is used")
- New rule source: the game's own Adventure Log feats (59 entries: story feats, special episodes, the 7 treasures, dojo,
  challenges, Zero Isle, 36 legendaries "joined"), bit layout from the decomp (SetAdventureLogCompleted). Time Restored,
  Into the Darkness, On Top of the World and Side Stories moved to feats (ids kept).
- 32 new (ids 39-70): The Seven Treasures, Keepers of the Treasures (the legendaries of the treasures' dungeons: Articuno,
  Mew, Kyogre, Groudon, Rayquaza, Heatran, Giratina), 13 legendary groups up to all 36, story/post-game feats (Hot Spring,
  Fogbound Lake, the future, graduation, Aegis Cave, dojo, challenges, all of Zero Isle), funny ones (100 faints, 50 on one
  floor, Big Treasure jackpot, 250 item kinds, 99,999 carried, full Duskull Bank, partner with your own name, 300 kinds
  joined) and one glitched (Bookkeeping Error: the moves-learned counter bug).
- Wonder Mail S: hook on the game's password check; the save is blocked for good (all builds), RecompLauncher told Casual.
- Tests: ctest `achievements` (every row at its goal, feat ranges, Wonder Mail blocks kept and per save, list in sync);
  `scenario_achievements_all` regenerated by tools/gen_achievements_all.py: all 70 unlock in the game at their own frame;
  `scenario_achievements_wonder_mail` (the game converts a password: blocked, a later flag unlocks nothing). All 9
  achievement tests and `ctest -LE scenario` 35/35 pass. Window pictures remade and looked at (6 tabs, 3/70).

**Broken / open**
- Full Pokedex: not added; the number of kinds that can join in EoS is not known here (a wrong number makes it impossible).
  Highest now: 300 kinds joined.
- Glitch knowledge is thin (Bulbapedia/speedrun.com refused automated reads; TCRF returned text aimed at AI agents, ignored);
  only one glitched achievement. The user may know more glitches.
- "10 legendary treasures": the game has 7 (its own "Collect 7 Treasures"); 4 more rare items are on Zero Isle.
- Late-game flags still only tested by writing them.

**Next**
1. The exact joinable-species count (ROM data or a 100% save) for a full-Pokedex achievement.
2. More glitched achievements from glitches the user knows (each needs a trace in the save or RAM).

## 2026-11-30 (40): every achievement tested; dev builds unlock despite cheats; older saves

**Done** (user: "test every achievement. build it so that our dev builds can achieve achievements regardless of cheating.
make sure that saves from previous versions also get the achievements")
- Every achievement: ctest `achievements` checks each of the 38 rows one short of and at its goal, and that
  `scenario_achievements_all` names every key; that scenario unlocks all 38 in the running game (the save's 3 at load,
  then 35 steps each writing one condition into game memory, each unlocking alone at its exact frame). Live from the game:
  `scenario_achievements_dungeon_clear` (Drenched Bluff finished with the skipfloors cheat; the game sets the cleared bit
  at frame 7920, Pearl Diver unlocks at 7950).
- Dev vs release: cheats, debug jumps, memory writes and replays always tell RecompLauncher (Casual); a development build
  keeps unlocking, a release build pauses until the next start (`scenario_achievements_release_cheat`, EOS_ACH_RELEASE=1).
- Older saves: 4 saves made by older versions (town, guild, quicksaves in Beach Cave and Drenched Bluff) unlock exactly
  what their story point has done on load, in ground or dungeon mode (`_unlock`, `_old_save_guild`, `_old_save_none`,
  `_dungeon_clear`).
- Rank now capped at Master without the Guildmaster flag (as GetRank); found while writing the per-row test.
- `ctest -R achievements` 8/8, `ctest -LE scenario` all pass.

**Broken / open**
- Late-game flags are tested by writing them, not by the game setting them (no late save here); the addresses are from
  pmdsky-debug and the decomp, and the early ones were seen set by the game.

**Next**
- A late-game save would let `_all`-style checks read real flags (`EOS_ACH_TRACE=1`).

## 2026-11-30 (39): achievements, local and through RecompLauncher (after Dusklight)

**Done** (user: "work on implementing recomplauncher and non recomplauncher achievements. orient on what dusklight does")
- Dusklight's design (table of achievements with checks, progress + unlock file, toast, F1 > Achievements window with
  category tabs, progress bars, clear one/all, a pop-up setting) ported: `game/src/achievements.{hpp,cpp,txt}`,
  `ui/achievements_window.*`, Settings > Interface > Achievement pop-ups. 38 achievements (14 story incl. the win at
  Temporal Tower, 8 exploration incl. ranks, 9 team from the adventure log, 7 post-game); rules on the save state only.
- RecompLauncher (Recomp Achievements, events source): own channel client `rl_channel.cpp` (their library's license is
  not GPL-compatible, LICENSING.md). List for the launcher `tools/recomp-achievements.json` (`skypc --achievement-list`).
- Evidence: ctest `achievements` (parse, rules incl. EU rank table, tracker steady/persist/clear, list file in sync, the
  channel against a fake launcher socket); `scenario_achievements_unlock` (user town save: beach_cave, drenched_bluff,
  first_faint unlock at frame 900, one toast "3 achievements unlocked", F1 window Story/Team pictures, all looked at) and
  `scenario_achievements_launcher` (hello/casual/save_loaded/3 events/presence "Chapter 3" received, no own toast).
  `ctest -LE scenario` 35/35. Windows: test_achievements.exe cross-builds (named-pipe path compiles; not run).

**Broken / open**
- Only early-game addresses are seen working (conquest bits 1-3, the log). Rank points (TEAM_NAME+0xC) were 0 on every
  save here; special-episode bits and late dungeon ids (43 Temporal Pinnacle, 69, 66, 122, 102, 104, 191) are from
  pmdsky-debug, not seen set. A late-game save would check them (`EOS_ACH_TRACE=1`).
- Launcher side unchecked for real: our recomp id is assumed `skypc`; `console` "nds" is not in SPEC.md's list.

**Next**
1. With a later save: `work/ach/probe.txt` style run with `EOS_ACH_TRACE=1`, check rank and late dungeon bits.
2. Submit `tools/recomp-achievements.json` with the RecompLauncher entry (PUBLISHING.md "Achievements").
3. (done: achievements are in the 0.6.5 release notes)

## 2026-11-30 (38): README split into a landing page and linked docs

**Done** (user: "is the repo readme up to date? ... make it more presentable and split the technical information and other
blocks into own files")
- README.md is now a short landing page: badges, highlights, quick start, status table, links. Fixed outdated parts:
  Windows was "not released yet" (zip ships since 0.4.0), native game windows were "off by default" (on since then).
- New: docs/FEATURES.md (player-facing feature list, incl. HUD/mission tracker/move wheel/gameplay options), docs/PLAYING.md
  (ROM, install, data folders, controls, hotkeys, problems), docs/BUILDING.md (build, layout, packages), docs/CREDITS.md,
  docs/README.md (index of every doc), CONTRIBUTING.md. All relative links checked.

**Next**
- When a player-visible feature lands, add it to docs/FEATURES.md (and hotkeys to docs/PLAYING.md); README only for highlights.
- README screenshots (user's choice): 4 PNGs uploaded as assets of the v0.5.5-alpha release and linked by URL (LEGAL.md
  exception; files never in git). Deleting that release or its assets breaks them. Made with a scenario from a copy of the
  user's save (`work/readme_shots/final.txt`, story point 4 into Mt. Bristle, 1920x1080, OpenGL, sharp).

## 2026-11-30 (37): the user's layout-page picks for the full survey applied

**Done** (user: "done picking, apply them")
- The survey of the 176 remaining story routines finished (all ran; work/survey/runs/). Page rebuilt: 204 scenes, 21 per-map
  entries; republished to the layout page (picks kept). Page copy button now writes `map=N` for per-map entries.
- 63 picks read (ArtifactData `choices` -> work/survey/picks/choices), applied with `apply_picks.py`: 26 rows changed or
  added in game/src/scene_layouts.txt (9 new before `map=12`, 14 edited, 3 appended: M10A1209, M10A1211, QUIZ01 both).
  Seam pick: haze (the default). "Not decided" now only M19A0101.
- `apply_picks.py`: no repeated "(layout page)" in edited comments, no second section header when appending.
- New references for the 26 rows: `tools/scene_layout_test.py --update --only ...` (26/26); looked at QUIZ01 (stacked) and
  M02A0101_map198 (bottom). After the fix: `ctest -L scenario` 29/29, unit tests 34/34.
- Bug found by the table test: M05A0602 (now show=both) showed the Controls chart for 6 frames (2419-2425) as the scene
  started from walking: the top screen still had the chart and the bottom was blank, so both counted as "off" and the
  stacked layout drew both. `video.cpp`: the chart screen's view is left empty in show=both stacked layouts too (it was only
  in two-screen window layouts), and `apply_glide` keeps view opacity (it reset it to 1).
- chapter2_start_guild: shot `guild_front_both` renamed `guild_front` (now bottom). guild_entrance_width: the ladder room
  reference re-made (the old one had caught the stacked glide; the width changes are at the same frames, min_gap passes).

- **0.6.0-alpha published** (user: "publish that under 0.6.0 if all tests passed"; scenarios 29/29, unit 34/34): tag
  `v0.6.0-alpha` on 07356a7, packages rebuilt from the tag (start screen "Version 0.6.0-alpha", SMOKE OK), main + tag pushed
  to origin and gitea, GitHub pre-release https://github.com/AiODillen/SkyPC/releases/tag/v0.6.0-alpha with the AppImage,
  the Windows zip and SHA256SUMS.txt; notes from ../work/release-notes-0.6.0.md. (Host git push to GitHub has no
  credentials: push from the container, `./dev x` with `gh auth setup-git`.)

**Next**
- M19A0101 (map 378) still undecided. Coverage gaps from (34) remain.

## 2026-11-29 (36): layout page per map; survey of the remaining 176 story routines running

**Done** (user: "are there more scenes like the guild entry that we missed?"; "give them to me like yesterday")
- Cause of the guild-gate miss: the 2026-11-28 page grouped stretches by scene name; M02A0101 runs on map 337 (gate) then 198
  (guild front) and only the longer part was shown. `build_page_data.py` now makes one entry per map of such a scene (the
  map with most time keeps the old id and its picks; others `<id>_map<N>`, `ownMap`), `apply_picks.py` writes
  `script=NAME map=N` rows for those. On the 28 old runs: 5 per-map entries (M02A0101_map337 already has its new row).
- Re-check of the old survey against today's table per scene state (work/survey2/missed.py): besides the gate only
  M19A0101 map 378 (already "not decided" in the table) and the boot logos.
- Survey of the 176 routines not surveyed before (only each chapter's first routine was): running, `work/survey2/todo.txt`,
  `work/survey/run_one.sh story NAME` with the frozen binary, 8 at a time, log `work/survey2/all.log`.

**Next**
1. When it finishes: `python3 tools/scene_page/build_page_data.py ../work/survey/page`, copy index.html, republish to
   the page URL (tools/scene_page/README.md; >255 files: several publishes), tell the user; then apply their picks.

## 2026-11-29 (35): guild entrance width flicker, the guild gate on both screens, chapter cards checked

**Done** (user: "chapter intro screens ... text so smoothed out ... is that vanilla? also is the scene before the guild really
just 1 screen? there is also a 1 frame glitch after the guild door cutscene")
- Glitch: when the gate scene ends, the next scene (M02A0106) starts on the guild-front map and two frames later its own
  map 201 (a `fit` row) wants a narrower picture: at 21:9 the width went 100 then 72 px, a new renderer each time, the
  picture changing size twice in the fade-in (also at the guild hall, 7225). A new width now takes effect after holding
  for 6 frames (`settle_extra`, kWidthSettle; dungeon/ground switches at once). The width log line has the frame;
  scenario `guild_entrance_width` (min_gap 20) fails with kWidthSettle 0 (6973/6979) and passes with 6.
- The gate close-up before the guild (map 337) is one tall picture on the DS: the Wigglytuff tent face on top, the gate
  below. New row `map=337 show=both`; scenario `chapter2_start_guild`.
- Not bugs (checked against Debug > Show original, software renderer): the chapter cards' letters have grey edge pixels in
  the DS art itself, and the chapter 2 card is drawn over the dimmed crew room there too. The user's settings add
  `graphics.filter=linear` (softer when stretched); Nearest/Sharp is crispest. The gate opening shakes the screen every
  frame on the DS and in the port alike (37 changes in 44 frames).
- `scenario_test.py`: `min_gap FRAMES REGEX`. `ctest -L scenario` 29/29 (M01A0207 reference rewritten: only its blurred
  side bars changed with the later width change), `ctest -LE scenario` 34/34.

## 2026-11-29 (34): feature scenarios (19 more); Controls chart never shown in two-screen layouts; X-menu chart false alarm

**Done**
- 19 more scenarios (list and gaps: HANDOFF "Automated tests"): dungeon menu/tracker, moves panel, bag details, L wheel,
  auto-explore, dungeon speed 4x, move keys, L+A/B/X/Y, exact move stats, team control, aspect ratios (dungeon, ground),
  window layouts (dungeon, ground), boot with/without logos+intro, text speed instant, talk size 150 + smooth font, skip
  seen scenes. Every reference picture looked at. `ctest -L scenario` 27/27 (887 s at -j4), `ctest -LE scenario` 34/34.
- Two-screen layouts (main+side, stacked, side, windows) showed the game's Controls chart on the other screen: that view is
  now left empty while it shows only a chart (video.cpp layout()).
- The dungeon chart (text box 0x0202FD50 28x20) counts only when alone on its screen: with the X menu open the game puts its
  status boxes over it (no chart visible; it was a false "chart shown").
- Skip the intro acts under a script with `EOS_TEST_LIVE=1` (test only; live play unchanged).

**Next**
1. Scenarios for the gaps listed in HANDOFF (Exp. Share, push allies, traps, fewer pauses, appraise all, starter, Arrange HUD).
2. 0.6.0-alpha packages rebuilt from e33af14 (with these fixes; still untagged, not published): AppImage SMOKE OK,
   `dist/SHA256SUMS-0.6.0.txt` updated, notes `../work/release-notes-0.6.0.md` updated.

## 2026-11-29 (33): automated scenario tests with picture references; Beach Cave Controls chart and chart flashes fixed

**Done** (user: "build tests for all the things we do. with screenshot validation"; "tests for each feature ... also for the
whole cutscene screen table")
- Fresh game (default settings): every Beach Cave floor showed both screens with the game's Controls chart on top: the
  ground map number stays 12 (the beach) in the dungeon, so `map=12 show=both` matched before the dungeon row. The
  `ovl=29` dungeon row is now first in scene_layouts.txt. The dungeon chart (text box 0x0202FD50, 28x20) now counts as a
  chart too, so the automatic choice never shows it either (old table + new build: also correct).
- `show=top` scenes started from walking showed the walking Controls chart for ~20 frames (8 rows) or longer (9 rows,
  e.g. M03A0502): a forced screen with a chart now gives way to the other screen (video.cpp). `layout: Controls chart
  shown/gone (frame N)` is logged; scenario tests forbid it.
- Tests: tools/scenario_test.py + 8 scenarios (beach_cave_layout, chapter2_to_3, gpu_memory_width_changes,
  opening_layouts, story_chapter3_start, story_jump_station, story_jump_waits_in_dungeon) and tools/scene_layout_test.py
  (69 of 70 script rows played, 1 by opening_layouts). All references looked at. `ctest -L scenario` 8/8 (about 15 min
  with -j3), `ctest -LE scenario` 34/34. gpu_memory: +16 MB over 100 width changes now (about +850 MB before the fix).

**Broken / open**
- Black or near-black references (M14A0601, M25A1101, M23A0704, M24A0104; T02A0205 is a white flash): the row choice is
  checked, the picture says little. Scenes started alone lack their story's top pictures.

**Next**
1. Scenarios for every finished GOALS.md feature (dungeon speed, text speed, auto-explore, move keys, L+ABXY, moves panel
   and wheel, item/IQ details, exact move stats, team control, push allies, Exp. Share, fewer pauses, skip intro/logos,
   skip seen scenes, appraise all, widescreen/aspect, layouts, HUD arrange, mission tracker, bug dump).

## 2026-11-29 (32): 0.6.0-alpha built for the user to verify (not published, not tagged)

**Done**
- `b7de6ea` Version 0.6.0 (CMakeLists). `dist/SkyPC-0.6.0-alpha-Linux-x64.AppImage` (227.1 MB, SMOKE OK) and
  `dist/SkyPC-0.6.0-alpha-Windows-x64.zip` (93.9 MB, cross-built, SOURCE.txt -> b7de6ea); `dist/SHA256SUMS-0.6.0.txt`.
  Windows zip under Proton (~/skypc-wintest/v060): setup exit 0, Mt. Bristle 1F via the run3 script, no crash.
  Draft notes `../work/release-notes-0.6.0.md`.

**Broken / open**
- No tag yet, so the start screen says "Version 0.6.0-alpha (v0.5.5-alpha-18-gb7de6ea)".

**Next**
1. After the user's OK: tag `v0.6.0-alpha` on b7de6ea, rebuild both packages (clean version string), guard, publish.

## 2026-11-29 (31): GPU memory leak per picture-width change fixed (likely cause of report 165794); 0.5.5 Windows checks

**Done**
- Leak: every picture-width change makes a new melonDS GLRenderer (runtime set_video); its destructor deleted CaptureVRAMTex
  but never CaptureVRAMFB, which keeps the texture's storage alive (256*scale squared RGBA = 9.4 MB at 6x), plus the 3D
  index buffer (160 KB). Measured with amdgpu fdinfo (drm-memory-vram), display.aspect cycled every 10 frames on the Drenched
  Bluff save: 0.63 GB -> 5.7 GB over 483 changes at 6x (+0.7 MB/change at 1x, +3.3 at 3x); scale-only changes do not leak;
  same with --no-display-rate and EOS_NO_NATIVE_WIDE. Fix: two ffcc_patch lines in third_party/CMakeLists.txt (delete both).
  After: 0.46 -> 0.45 GB over 120 changes. ctest 34/34.
- The player of 165794 (GTX 1050 Ti 4 GB, fullscreen, wide, scale 3-6x) had 82 width changes in that session: running out of
  VRAM can crash inside the NVIDIA driver, which crash_report skips (only faults in skypc.exe are reported) and the log's tail
  is lost in the stderr pipe. Not proven without their crash files, but the only GPU-dependent fault found.
- Also checked, not a cause: the DXGI flip-model presenter (WGL_NV_DX_interop, NVIDIA path, never run under Proton/Mesa)
  frees and re-creates per size correctly; Lock/Present results are unchecked (device loss is not handled, no crash seen).
- 0.5.5 Windows zip (sha256 matches the release) under Proton (umu-run, Proton-CachyOS, ~/skypc-wintest/v055, portable):
  setup exit 0; Drenched Bluff quicksave + skipfloors + A presses: chapter 2 ending, "Chapter 3: The Scream", crew room
  (no crash, 90000 frames); guild save + SCENARIO_MAIN poke 4.0 + scene D03P11A/M03A0601: Mt. Bristle 1F played to a
  faint at ~39500 (no crash, crashes/ empty). Trap: without a ROM argument the Windows exe keeps its start menu over the
  running game (shots show the menu): pass the ROM and `--game-module data\game\build-*\cfie_game.dll`.
- Story jumps from free walking now also accept a station request (+0xF4 == 4, script over +0xEC == 0): the crew room
  after a chapter's first morning (C00A0201 ends in ExecuteStationCommon) never had F4 == 3, so jumps waited forever.
  `EOS_STORY_TRACE=1` prints the ground-state fields while a jump waits. (Landed in e31cdee with another session's commit.)

**Broken / open**
- Cause of 165794 still unconfirmed (need crash-*.txt/.dmp). Jumping to a mid-chapter routine (x:EVENT_M03_05_06) stalls
  on an empty crew room (story state missing); single scenes work.
- The crash handler ignores faults in other modules (GPU driver) and its text can be lost in the log pipe.

**Next**
1. Release the leak fix (next version) and ask the 165794 player to retry.
2. Report faults in any module (at least nvoglv64/atio6axx/ig*), and write the crash text straight to g_log_file.
3. Upstream: tell melonDS about the missing glDeleteFramebuffers(CaptureVRAMFB) in ~GLRenderer.

## 2026-11-29 (30): Story tab: chapter numbers as the game's chapter cards; a jump from a dungeon says it waits

**Done** (user: chose Chapter 3 in F1 > Debug > Story while in a dungeon and nothing loaded)
- The jump itself works: `--story-point 4` on a copy of eos-guild applies at Continue (`story jump: frame 1203 Start
  (EVENT_HA_KI) (at Continue)`), then "The next morning..." (work/ch3/g4/shots/frame_003000.png).
- Two GUI faults: (1) the chapter list used SCENARIO_MAIN as the chapter number, one ahead of the game's cards (story 2 =
  EVENT_M01 = Beach Cave = "Chapter 1"; story 3 = EVENT_M02 = guild + Drenched Bluff = "Chapter 2"; story 4 = Chapter 3).
  "Chapter 3" there was the game's Chapter 2 (guild intro, checked by screenshot). Labels are now "Chapter N-1  [story N]",
  story 1 "Prologue"; specs and --story-point keep SCENARIO_MAIN. (2) "Go to this point" on a dungeon floor waited silently
  until ground mode. It now shows a toast (in a dungeon: waits until town/guild; use Save spots with a non-dungeon save)
  and logs `acting: story:N waits for ground mode` once.

**Broken / open**
- A dungeon quicksave cannot start a chapter right away (Continue resumes the floor); only after the floor is left.
- Label offset verified for stories 2-4 only (scripts + screenshot); later chapters assumed to keep it.

**Next**
- User played the chapter 3 start (`--story-point 4`, eos-guild copy) on AMD/Mesa: no crash through frame 21251, then
  more jumps and a dungeon (work/ch3/play/run.log). Report 165794 does not reproduce here: likely NVIDIA/driver side.
1. Get crash-*.txt/.dmp from the player of report 165794.

## 2026-11-29 (30): smaller moves list group; move wheel also with the battle log shown

**Done** (user: the move details run into the window's edge, make the moves list and info smaller; the L wheel must show while the
battle log is on screen, as soon as it is the leader's (or the controlled partner's) turn)
- Dungeon moves list (main.cpp `keep_moves`): list, its help box and its action menu at 3/4 of the picture's scale; list + details
  panel centred as a pair between the HUD column and the right edge; the action menu over the panel's left side at the list's top.
  Evidence `work/mvsel/v_sm.png` (1820x917, 1280x720, 960x720, with the action menu).
- Move wheel: no longer hidden while any native window (the battle log) is shown; L is only recorded in the leader's input loop, and
  Complete Team Control makes the controlled member the leader. Not checked with a battle log on screen (no log in the test save's
  first room: walking onto the coin did not work from the script).

## 2026-11-29 (29): player crash report 165794 (chapter 3 start) looked at, cause not in the log

**Done**
- Read the player's skypc.log (Windows, GTX 1050 Ti, fullscreen, OpenGL, display-rate 3D, wide on). Ends in a ground cutscene
  after frame 204678 with no crash line. Reason: on Windows stderr reaches the log through a pipe and `tee_thread`
  (report.cpp start_log); the crash handler's output written just before the process dies is usually still in the pipe
  and gets lost. The stack is only in `<data>/crashes/crash-*.txt` (+ .dmp).
- Seen in the log: every width change makes a new GLRenderer (runtime.cpp set_video), and the scale goes back and forth
  between 3x and 6x: ~107 renderer set-ups in the session, the last one just before the log ends. Suspect (unproven): GL
  memory growth / driver failure on a 4 GB card.

- Manual check run for the user: `./dev game --save-file work/ch3/game.sav --story-point 3` (copy of eos-drenched-bluff). That save
  is a dungeon quicksave: Continue resumed Drenched Bluff instead of jumping to chapter 3. No crash in that session (work/ch3/run.log).

**Broken / open**
- Cause unknown until the player sends crash-*.txt/.dmp (USER_CHECKS Bugs).
- `--story-point` over a dungeon quicksave does not jump; use eos-guild/eos-town saves for story jumps.

**Next**
1. Get crash-*.txt/.dmp from the player; symbolise against the 0.5.1 Windows build.
2. Make the crash handler write its text straight to the log file as well (g_log_file), not only through the pipe.
3. Check GL memory over many renderer re-creations (switch width/scale repeatedly in a smoke run).

## 2026-11-29 (29): move wheel over the leader, move details panel, steady Info, themed check mark

**Done** (user: L + button moves shown above the leader with the buttons, as a modded game did; power/accuracy/range next to the
moves window without opening Info, all on one page; a one-frame glitch opening/closing a move's Info; a check mark in our theme)
- Move wheel: eos_move_combo records the guest frame while L is held in the leader's input loop (`cfie::l_held_frame`, also with
  game.move_combo off); team_update shows the leader's moves as the DS buttons (X top, Y left, A right, B bottom; with move_combo off
  only A = the set move, "No set move" if none) above the leader's head: leader pixel (entity +0xC/+0x10 >> 8) minus the camera's
  (dungeon +0x1A21C + 8, the DS view's top left; leader tile centre = DS 128,108), head 30 DS px up. Overlay `.move-wheel`; spent /
  sealed / disabled moves dimmed. Not while a window is open. Evidence `work/mvsel/v_wl.png`, `v_wl1.png`.
- Move details (Settings > Interface > Item details): beside the moves list (and the forget-a-move list: same window, untested),
  the highlighted move from the row the game's arrow points at (name matched in the row: `item_info::move_by_name`; PP and Ginseng
  "+n" from the row): type (coloured) and category, Power / Accuracy / PP (/ Hits) as numbers, range text, the description (Info's
  "Basic Information" page). EU ids: names 8176+id, Info 10148+id, ranges 10097+range_string_idx, types 13773+type; move table
  [0x020AFFB0]+id*26; accuracy as GetMoveActualAccuracy (mode +0xE: 0 acc1, 99 acc1*acc2/100, acc1 125 = acc2). `v_mi.png`.
- Info glitch: in columns the moves list moved aside for its action menu and jumped back for the 3 frames between the menu closing
  and the list closing (Info). The dungeon moves list now keeps the game's places; the details panel stays under the action menu;
  clear_of pushes only windows that would overlap (frames closer than 2 rims no longer count; the help box could not clear the map
  with the action menu open). Per frame (`work/mvsel/ib2/`): choosing Info changes only the action menu's area.
- Check mark (rich_rows icon 35; 34 is its blank place): a round green badge with a Material Symbols check. `ic_crop.png`.
- ctest 34/34.

## 2026-11-29 (28): the tracker keeps the last floor a secret

**Done** (user: on a story visit or before the first clear, do not show the number of floors)
- mission_tracker: "B1F of B6F" and a floor for the story goal only for a dungeon beaten before (DUNGEON_CONQUEST_LIST = script vars
  0x022AB9EC + 0x1F7, a bit per dungeon id; checked: Drenched Bluff save has 1 and 2, the town save 1, 2 and 3) and never on a story
  visit (objective 0). Jobs keep their floors (the job board shows them). Evidence: `work/mvsel/st_crop.png` ("B1F", "Story: reach
  the end"), ctest 34/34 (mission_tracker cases for story / not beaten / beaten).

## 2026-11-29 (27): no flicker when dungeon menus open and close

**Done** (user: after opening a submenu the map and other elements flicker; closing the menu flashes "Drenched Bluff" in the middle)
- The HUD (cards, map, floor tab, tracker; their hide/move decisions) was updated every 3rd frame in dungeons while windows change
  every frame: up to two frames of the previous windows' layout. team_update now runs every frame there (map picture still every 2nd).
- Between two menus (a few frames without any window) the game's map is blank: the kept map (`cfie::minimap_kept`) is now used
  whenever the game's map is blank on the same floor, not only with a window open (the map no longer drops out, the floor tab stays).
- Closing the X menu: the game removes the menu a frame before its boxes; that frame kept the boxes at the game's places (the area
  name box in the middle). The dungeon menu layout now also matches the boxes without the menu (tracker kept with them).
- No dimmed backdrop behind menus in a dungeon (the X menu has none; X menu <-> submenu flashed).
- Evidence: per-frame shots `work/mvsel/fl2/` (X, A = moves, B, B on Drenched Bluff): the cards never change, the map only where a
  window arrives beside it, the tracker once per open/close; `fl2_sheet.png` (closing frames). Before: `fl/` (map gone 9126-9131,
  area name box at 9061/9181). ctest 34/34.

## 2026-11-29 (26): "Open GitHub issues" and other link buttons work from ./dev game; a note when no browser opens

**Done** (user: the greeting's "Open GitHub issues" did not open the browser)
- Cause: links go through `xdg-open`, which the skypc-dev container does not have; `std::system(... &)` hid the failure.
- `./dev game` (workspace) now mounts `container/xdg-open-relay` as the container's xdg-open; it writes the link to a FIFO
  (`$DEV_HOME/.cache/skypc-open.fifo`) read by `open_relay` on the host, which runs the host's xdg-open (http(s)/file only;
  file paths in the container home are mapped to DEV_HOME / GAME_DATA).
- Game: `report::open_url` / `reveal` return false when no opener is on PATH (or ShellExecute fails); UI buttons use
  `ui::open_link` / `ui::reveal_path`, which copy the link (or folder) to the clipboard and show "Could not open the browser".
- Evidence: `./dev game --first-run` with a fake host xdg-open logged `https://github.com/AiODillen/SkyPC/issues` after a
  click on the button (`work/greet/click.txt`); without the relay `work/greet/shots3/after.png` shows the note; ctest 33/33.

**Next**: the owner clicks the button in `./dev game` (USER_CHECKS).

## 2026-11-29 (26): owner's dump: text in the map under the bag; dungeon name and lone menus

**Done** (dump bug-20261129-130045-13988, "artifacts when I open specific windows"; "the dungeon name formatting does not look nice")
- Artifacts: with a menu open the kept map (25) drew the kept cells from VRAM, but menus reuse the map layer's characters for their
  text ("Boosts Special Defense.", "Place", "Throw" inside the map). The hook now copies a cell's 64 pixels when the game blanks it
  (`cfie::minimap_kept_px`), and the kept map is drawn from those copies (team_overlay `read_minimap(cells, pixels)`).
- Dungeon name: the area name box over the centred X menu is not drawn (placement invalid; the guest window stays claimed); the
  tracker's header names the dungeon (bigger, one line) with "B1F of B6F" under it. The tracker is about a quarter of the window
  wide (right of the menu), capped in height above the info box; the info box uses the whole middle.
- Lone dungeon menus (Others, member submenus, ...) are centred at the X menu's scale (game size x picture scale), shrunk to fit
  between the HUD columns: they covered the map and pushed the cards aside (grown lone-menu size).
- Evidence: replay of the dump (`work/bugdump/run.sh`, 408 frames 9100-13988 every 12): no text in the map box (`r1/frame_013988.png`);
  `work/bugdump/v3.png` (X menu and Others at 1812x825 and 960x720), `work/mvsel/v_g.png` (tracker at three sizes). ctest 34/34.

## 2026-11-29 (25): first-start greeting (thanks, how to report bugs)

**Done** (user: a first-time greeting asking players to make bug dumps and attach them to GitHub issues; thank them)
- `ui::make_greeting()` (game/src/ui/preset.cpp): a modal "Thanks for playing!" shown once the game is up, before the Welcome
  presets: F1 (R + Start) > Bug dump, the .zip lands in the data folder's reports/, attach it to an issue at
  github.com/AiODillen/SkyPC/issues. Buttons "Let's play!" (or Esc) and "Open GitHub issues". Closing it sets
  `interface.greeting_shown` (new setting) and then shows the presets if still pending. Existing installs see it once too.
  Test runs skip it like the presets (`suppress_preset`); `--first-run` and a first setup reset it.
- Evidence: `work/greet/shots/greeting.png`, `presets.png` (Return on the greeting -> presets), settings.ini has
  `interface.greeting_shown = true`; recipe `work/greet/s.txt` with `--first-run --data-dir work/greet/data`; ctest 33/33.

**Next**: the owner reads the wording in the game (USER_CHECKS).

## 2026-11-29 (25): dungeon menu in the middle, map always shown, mission tracker

**Done** (user: the character is in the middle, so the X menu opens there; map shown at all times also in menus; info window at the
bottom; HUD left, menu and info middle, a mission tracker right with the dungeon's objectives, jobs' goals and floors, story goal)
- Dungeon menu layout (main.cpp `place_native_ui`, "dungeon_menu"): matched by the game's places (ParentMenu at DS 16,16, team info
  box 224x48, area name box 16 high, nothing else open, overlay 29). Menu centred, the area name as a label over it (at most 1.5x
  the menu's width), team info at the bottom middle (narrowed to the middle when needed), between the HUD column and the tracker
  column. No menu columns/backdrop for it. `EOS_NO_DUNGEON_MENU_LAYOUT=1` = the old placement.
- Mission tracker (`game/src/mission_tracker.{hpp,cpp}`, ctest mission_tracker; overlay.cpp `.tracker`, overlay.rcss): the dungeon
  name and floor / last floor, a story goal (objective 0: reach the end), another team's rescue (objective 2), each Job List job of
  this dungeon (goal in words, floor, "this floor" / "N floors ahead" / "passed" / done), suspended jobs left out, jobs elsewhere
  counted. EU data: Job List = `[0x020B13BC] + 0x100 + slot*0x20` (MISSION_LIST_PTR; GetAcceptedMission reads the label +0x18,
  not through MISSION_DELIVER_LIST_PTR), dungeon +0x748 id/+0x749 floor/+0x751 rescue floor/+0x798 objective, DUNGEON_DATA_LIST
  0x0209E924 (n_floors), DUNGEON_RESTRICTIONS 0x020A11E8 (bit 0 goes up); names text_e 8737+monster (600+ = female form), 6776+item,
  16567+dungeon. No test save has a job yet: `EOS_FAKE_JOBS="type,dungeon,floor,client,target,item[,status];..."` adds jobs.
- Map under menus: the game writes blank map cells when a menu opens. The hook keeps `cfie::minimap_kept` (cells without blank
  writes, reset on a new dungeon floor), and team_update draws from it while a native window is open, so replays match. Windows
  also move off the map (`clear_of` with the map box; a third option narrows a window to fit right of it, ctest menu_layout).
  A dialogue box without a portrait (the moves list's help) may move now; talk boxes with a portrait stay.
- Fixes found on the way: the minimap texture was made blank and the waiting image thrown away on its first frame (host.cpp
  update_minimap took the image before checking the texture): a replay's first frame showed an empty map. HUD boxes are reset
  outside dungeons (no stale keep-out boxes in town).
- Evidence: `work/mvsel/v_final.png` (16:9 and 4:3 with four members: menu centred, info bottom, tracker right, map shown; moves list
  at 4:3 with the help box narrowed beside the map), `v_op.png` (opening frames: no jumps), ctest 34/34 (native_presentation_report
  now also matches with the map in the picture).

**Next**: the owner tries the X menu with real jobs (USER_CHECKS); tracker always-on outside the menu if wanted.

## 2026-11-29 (24): moves list selection bar back

**Done** (user: the move selection had no indicator)
- Cause: the moves list (0x02030DDC) took "pages > 1 && count == pages" as the member summary (no row cursor); in the moves list the
  pages are team members and count = pages too (2 with a partner), so the cursor was off. Its own selection (+0xC0) also stays 0.
- Now the moves list always reads its input cursor context (EU 0x022A845C + slot*0x30) and draws the bar where the game's row
  arrow is (kind 1/2), as the "forget a move" list already did; no shown arrow = no bar (member summary unchanged).
- Evidence: `work/mvsel/r4/frame_009300.png` (bar on Quick Attack after two Downs), `frame_009400.png` (Piplup's page, bar on
  Pound); `work/mvsel/s1/frame_009400.png` (Stats page, no bar); ctest 33/33. Recipe: `work/mvsel/run.sh NAME FROM TO STEP FRAMES`
  with `work/mvsel/m_moves.txt` as m.txt (Drenched Bluff start save).

- Follow-up (user: the bar covered the white line above the row; make it uniform; do not hide the team cards while choosing a
  move): the bar (game_ui.cpp `rich_panel`, all rich panels) is 14 DS px from the row's glyph top, moved off any separator rule;
  it was row-2, which covered the rule 2 px above every row after the first (rules y 13/32/48, rows 18/34/50).
- At narrow pictures (aspect auto, window near 4:3) the moves panel reached the team cards and `under_window` hid them. Now
  `place_native_ui` moves the panel right of the cards (below them if no room; `hud_cards_box_` = last frame's cards box), and
  `under_window` skips guest window rects of windows drawn natively (`native_slots_`, read_main_windows skip mask): their
  placement is checked instead. Evidence: `work/mvsel/cmp43.png` (before: cards hidden), `w43/frame_009300.png` (after, 960x720),
  `cmpf.png` (EOS_FAKE_TEAM=4: X menu still hides the cards, moves list does not; bar on Leer and on page 2); ctest 33/33.

- Team cards in the X menu (user: keep the team HUD visible there too): the moves-only shift is now general. `menu_layout::clear_of`
  (pure, ctest menu_layout) moves the native windows that cover the cards right of them, or below them, pushing the windows they
  then meet (windows that overlapped in the game's layout move together; talk box, portrait, battle log are fixed), if all stay in
  the window. Where nothing fits (4:3 X menu: menu, area name and team info fill the top left), `team_update` moves cards in the
  automatic column to the nearest free place (24x24 scan of the HUD area, not over the map) while the windows are open; cards the
  player placed stay put. Evidence: `work/mvsel/v_a169f4.png` (16:9, 4 members: menu moved right), `v_a43.png`/`v_a43f4.png` (4:3:
  cards beside the menu under the area name), `v_au.png` (owner's settings), `v_op43.png` (opening: one frame with the cards over
  the menu, the existing one-frame lag of under_window). ctest 33/33.

**Next**: the owner checks the bar and the cards in the game (USER_CHECKS).

## 2026-11-28 (23): every hotkey bindable (Shift combos too) and a Hotkeys page

**Done** (user: a help page for all hotkeys; bind keys like the layout change in the settings)
- The fixed hotkeys in `main.cpp`'s `hotkey()` (Shift+F10 layout, Shift+F4 side screen position, F5 renderer, F6/F7
  resolution, F8 filter, F9 3D frame rate) are now app actions (input.hpp: CycleLayout ... CycleFrameRate) handled in
  `app_action`, with those keys as defaults; `hotkey()` is gone. New action ShowHotkeys (H) opens the Hotkeys page.
- Bindings take Shift: `Bindings::shift[]` (app actions only); F10 and Shift+F10 are two actions (a plain key does not fire
  with Shift held, a Shift key only with it). settings.ini keeps `controls.cycle_layout.key = shift+F10`. The capture in
  Configure Inputs records Shift held with a key; Shift alone (Select's right Shift) still binds when let go first.
  `assign_key` swaps only with the same form. A settings file without the new actions: each keeps its default unless the
  file gave that key to another action (then unbound), so a key the player chose does not do two things.
- Every action has a group and a sentence (input.cpp `kActions`): Configure Inputs shows the bindings under group headings;
  the controls window has a third page, Hotkeys (also Settings > Input > Hotkeys, `ui::open_hotkeys`): each hotkey's key,
  gamepad button (with a pad) and what it does, plus the fixed keys (Alt+Enter, Esc, F12 while recording). README: a hotkey
  table.
- Evidence: ctest 33/33 (new: settings `test_shift_bindings`, `test_new_actions_from_old_file`; `hotkeys_ui` = tests/
  eos_hotkeys_ui.txt through ui_smoke.cmake, now with -DNAME); `work/hotkeys/shots/hotkeys.png` (page, grouped headings).

**Open**: the in-game key handling (H, Shift+F10 on a running game) only checked by the logic and tests, not by a key press
in a running game (scripts cannot hold real keys).

- v0.5.5-alpha published (`577bebb`): AppImage 226.8 MB (manifest at its root, SMOKE OK, "Version 0.5.5-alpha"), Windows
  zip 93.7 MB (cross-built); SOURCE.txt -> 577bebb; SHA256 `dist/SHA256SUMS-0.5.5.txt`; guard clean (408). Pre-release
  https://github.com/AiODillen/SkyPC/releases/tag/v0.5.5-alpha, notes `../work/release-notes-0.5.5.md`.

**Next**: the owner tries H, Shift+F10 and a rebind in the game (USER_CHECKS).

## 2026-11-28 (22): the owner's cutscene layout picks in scene_layouts.txt; the layout page kept in tools/scene_page

**Done**
- The owner picked layouts for 41 scenes on the page (https://claude.ai/artifact/QVKJYYodPjcdXH8wKi5SRo, pinned; seam: haze).
  `tools/scene_page/apply_picks.py` wrote the 36 that differ: 20 rows edited (mostly bottom -> both: opening montage T02A0201-04,
  guild-front / cliff / Temporal Tower scenes M02A0101-05, M13A0101, M20A03xx, M21A0101, M24A0104, M25A04xx, M26A01xx/0503;
  M26A0601 -> auto), M01A0208 gets its own `show=bottom other=hide` before the shared beach `map=12` row, 11 scenes without a row
  get one at the end (M01A0102/0205/0207, M20A0307, M24A0201, M26A0606 both; M17A0101/0102, T02A0502, common/72 bottom;
  C00A0201 other=hide). Table 73 -> 85 rows, parses clean.
- Evidence: rebuilt page data with the new table: 0 picks differ from what the table does. Opening run with layouts on
  (`work/both/picks/`, EOS_SCENE_TRACE): T02A0201-04 match their rows; frames 900/1500 stacked (sky into the island art, no
  visible seam), 3300 title on the bottom screen. ctest 32/32.
- Survey runner, data builder, page and apply script are in `tools/scene_page/` (README: apply picks, remake and republish the
  page to the same URL, which keeps the picks). Screenshots and survey output stay out of git (`../work/survey`).

- v0.5.4-alpha published (`47fd18d`): AppImage 226.8 MB (manifest at its root, SMOKE OK, start screen "Version 0.5.4-alpha"
  over the stacked opening), Windows zip 93.7 MB (cross-built); SOURCE.txt -> 47fd18d; SHA256 `dist/SHA256SUMS-0.5.4.txt`; guard
  clean (407). Pre-release https://github.com/AiODillen/SkyPC/releases/tag/v0.5.4-alpha, notes `../work/release-notes-0.5.4.md`.

**Next**: the owner checks the stacked opening and guild scenes in the game (USER_CHECKS); more picks: tools/scene_page/README.md.

## 2026-11-28 (21): show=both seam "haze" (no more doubled shapes); cutscene survey redone for a layout page

**Done**
- User: at the guild front at sunset the stacked seam showed the guild twice. Cause: (16)'s crossfade laid each screen's edge rows
  over the other one, so the bottom screen's cut-off guild ears appeared again above the seam. `Presenter::draw_seam` now draws
  "haze" by default: the top screen melts into the blurred colour of its own edge rows over half a band above the seam, and that
  colour fades out over the bottom screen's first rows (band 10% of a screen's height): only colour crosses, downwards, so what the
  bottom screen cuts off fades into the sky. Shader mode `uSoft 3` (31 x 5 taps along the edge rows; 13 wider taps showed the art's
  columns as stripes); the seam fade now also applies to blurred draws. `EOS_SEAM=crossfade|mix` (testing) draws the old crossfade
  and a two-way colour mix, which smeared the guild's dark ears up into the sky.
- Evidence: opening 28200 (guild front) and Beach Cave 30600 (beach at sunset), 1600x900 single layout, each mode:
  `work/both/seam2/modes_guild.png`, `modes_beach.png`; before/after `work/both/seam2/cmp_028200.png`. ctest 32/32.
- Survey of all two-screen scenes redone (the /tmp/survey of 2026-11-06 was gone): opening, Beach Cave clear, Crew Room and the
  first routine of chapters M02-M26 (28 runs, `work/survey/run_one.sh`, frozen binary in `work/survey/bin`, shots every 60 frames),
  `work/survey/build_page_data.py` -> scene groups with the most detailed frame of each and the scene_layouts.txt row that applies
  (matched in Python: the survey runs with show_original, which turns the table off, so the trace always says "automatic").

**Open**: haze carries the top screen's bottom rows down too (beach: rock colour a short way into the sea), mild. The user picks per
scene on the layout page; their picks are in that page's db (`choices/<scene>`, `settings/seam`).

**Next**: read the picks back and write them into `game/src/scene_layouts.txt`.

## 2026-11-28 (20): v0.5.3-alpha published (RecompLauncher cloud saves)

**Done**
- Windows path of (19) checked under Proton (umu-run, GE-Proton, fresh prefix): old save in
  `%APPDATA%\SkyPC\ExplorersOfSky`, `RECOMPLAUNCHER_DATA=Z:\...\recompdata`, `skypc.exe --setup-only` exit 0; cfie.sav sha256
  identical in recompdata, wfc + settings copied, original kept, game built there.
- Version 0.5.3 (`b1e1ea3`, tag `v0.5.3-alpha`). AppImage 226.8 MB (`/recomplauncher.json` at its root; SMOKE OK, start screen
  "Version 0.5.3-alpha"), Windows zip 93.7 MB (cross-built). Both manifests validate (0 errors), SOURCE.txt -> b1e1ea3. SHA256 in
  `dist/SHA256SUMS-0.5.3.txt`. Guard clean (401). Pre-release https://github.com/AiODillen/SkyPC/releases/tag/v0.5.3-alpha,
  notes `../work/release-notes-0.5.3.md`.

**Open**: recomplauncher.com catalog copy of the manifest is still the old one (owner: resubmit `tools/recomplauncher.json`).
Launcher GUI not tried. Windows zip not run on real Windows.

**Next**: the RecompLauncher item in USER_CHECKS.md (update, Play rebuilds, save present, Saves tab, cloud save on a 2nd PC).

## 2026-11-28 (19): RecompLauncher cloud saves ({data}), manifest made schema-valid and embedded in the AppImage

**Done**
- `RECOMPLAUNCHER_DATA` is SkyPC's data folder when set (after `--data-dir`, before `portable.txt`; main.cpp data-folder
  block). First use copies `saves/` and `settings.ini` in from the portable or per-user folder (`adopt_earlier_data`,
  copy not move; the game is not copied: the launcher re-runs `prepare` after every update).
- `tools/recomplauncher.json`: top-level `saves: ["{data}/saves"]` (what backups and cloud saves copy: one path, same on
  every OS, so a Windows save restores on a Deck); `config`/`folders` -> `{data}`; `prepare.done` = `{data}/game/manifest.ini`;
  `game` -> `inputs` (`check.ids C2SP`, same dumps) with `{input:game}`; removed `prepare.timeout`. Validates against the
  launcher's schema with 0 errors (was 4, incl. the old `timeout`, which makes the launcher skip the whole file).
- `tools/package.py`: the AppImage now also has `/recomplauncher.json` at its root (only place the launcher reads there;
  0.5.2 and older Linux builds fell back to the catalog copy).
- Evidence: `./dev port build` ok, `./dev port test` 32/32. `dist/SkyPC-0.5.3-test-Linux-x64.AppImage` (not a release)
  unpacked as the launcher does, bare ubuntu:22.04 + Mesa, `RECOMPLAUNCHER=1 RECOMPLAUNCHER_DATA={install}/recompdata`:
  upgrade case (old save + settings in ~/.local/share) prepare exit 0 "saves copied from ...", cfie.sav sha256 identical,
  wfc + settings copied, old folder untouched, start 1500 frames exit 0 (title screen); new player: nothing written to $HOME.

**Open**: not tried in the launcher app itself (GUI). The catalog copy on recomplauncher.com is still the old manifest
(players of 0.5.2 and older Linux builds use it): send the new file there too. Changes reach players only with a release.

**Next**: release 0.5.3 (PACKAGING.md §0), then the USER_CHECKS RecompLauncher item; resubmit the manifest on recomplauncher.com.

## 2026-11-28 (18): RecompLauncher Linux fix, v0.5.2-alpha published

**Done**
- RecompLauncher on Linux: "Add ROM" failed with "that didn't work" and an empty setup log. The launcher unpacks the AppImage
  into a plain folder whose only top-level program is `AppRun` (binary in `usr/bin/skypc`), and `tools/recomplauncher.json`
  listed only `skypc.exe`/`skypc` for `prepare` and `start`, so nothing ran. Both now list `["skypc.exe", "AppRun", "skypc"]`
  (a7026cc; the same change went to GitHub first as f9a616d and is merged back in f3b845e so the export fast-forwards).
- Clean check of the 0.5.1 AppImage unpacked like the launcher does, in a bare ubuntu:22.04 with an empty `$HOME`: `AppRun
  --setup-only --setup-rom` from another cwd, no network = exit 0 (65 units); `AppRun` headless with Mesa = title screen.
- Version 0.5.2 (`c9f2a38`, tag `v0.5.2-alpha`) = the fix + the unreleased menu style / talk box / show=both work (entries
  13-17). `dist/SkyPC-0.5.2-alpha-Linux-x64.AppImage` (226.8 MB, `./dev package --smoke` = SMOKE OK, start screen "Version
  0.5.2-alpha") and `SkyPC-0.5.2-alpha-Windows-x64.zip` (93.6 MB, cross-built, not run). Both carry the fixed manifest and
  SOURCE.txt -> c9f2a38; SHA256 in `dist/SHA256SUMS-0.5.2.txt`. Copyright guard clean (401 files).
- Public export fast-forward, pushed main + tag; pre-release https://github.com/AiODillen/SkyPC/releases/tag/v0.5.2-alpha,
  notes `../work/release-notes-0.5.2.md`.

**Open**: the launcher itself not re-tried with the fix (needs the GUI); if it still fails, the copy of the manifest sent to
recomplauncher.com needs updating. Windows zip not run.

**Next**: user retries "Add ROM" in RecompLauncher with 0.5.2.

## 2026-11-28 (17): menu styles on every native window

**Done**
- Soft / Cards / Double rim / Glass now cover all native windows, not only the answer box: bag and shop lists, item details, the
  game-layout panels (moves, collection, rich and advanced menus, alerts, text boxes), name entry key highlight, list title and
  item-name tags, the framed portrait (cut-in keeps its tilt). Rim's arrow cursor is also in lists (`#native-list-cur`) and in
  the game-layout panels (`.selcur` inside `.selrow`). Cards: the step and slant are now set per row by game_ui.cpp so the
  staircase stays inside the box (was running off the dungeon menu's left edge); other panels get the green under-plate.
- Evidence: `work/both/allmenus.sh <style>` (inside the container from port/) renders guild ground menu + bag (eos_native_ui_bag_pages),
  Beach Cave dungeon menu (eos_low_hp_menu) and partner name entry (opening smoke); `work/both/am_sheet.png` (5 styles),
  `work/both/am_rim_pair.png`, `work/both/cards_fix.png`. ctest 32/32.

**Open**: moves/collection/shop panels only seen through shared CSS (their fixtures need local dumps); team HUD cards unchanged.

**Next**: user check in the real game; Kecleon shop and moves list with a dump (`tools/eos_dump_run.sh`).

## 2026-11-28 (16): menu styles setting (Double rim default), no scanlines, plain crossfade at the show=both seam

**Done**
- Stray horizontal lines in talk box and panels: they were the "faint scanlines" decorator (repeating-linear-gradient every 4 dp) in
  `native_ui.rcss`; removed. Fill is one colour now (`work/both/flat/frame_007270.png`).
- Settings > Interface > Menu style (`interface.menu_style` = classic|soft|cards|rim|glass, default **rim**, user's pick from the design
  page). `game_ui.cpp` sets body class `ms-<name>`; the rules sit at the end of `native_ui.rcss` (Classic = the old base rules).
  Non-classic: answer/menu rows capped at 1.8x the text, box shrunk to them; a box above a shown talk box keeps its bottom edge
  (10 px clear of the rims). Rim: arrow cursor `#native-yn-cur` (Material Symbols U+E037), bobs on Snapshot::frame/24. Cards: rows
  slanted and stepped via :nth-child, text in a `<span>` turned upright. Glass uses backdrop-filter blur.
  Evidence: `work/both/styles_sheet.png` (5 styles x 3 questionnaire frames), `work/both/rim_zoom2.png`. ctest 32/32.
- show=both seam: `draw_seam` now crossfades unflipped edge rows (user: no mirroring); `work/both/fade/frame_030600.png`.

**Open**: styles only checked on the questionnaire; bag list, moves, shop, name entry and dungeon menus not looked at in each style.

**Next**: user picks/feedback per style; shots of the dungeon menu and bag list in Rim (`tests/eos_beach_cave_smoke.txt`).

## 2026-11-27 (15): centred talk-box text from the game's [CN] tags, exact from the first letter

**Done**
- The model splits the dialogue's text (contents +0x128) into pages ([C] / [P]) and lines (line breaks), tags removed, the speaker
  block [STS]..[STE] left out: `Window::text_lines` (`centred` = the line has [CN]; `measurable` = no [M:] icon / two-byte symbol)
  and `cursor_page`. game_ui.cpp matches each drawn row to a line of the cursor's page or the page before (shown while it waits:
  the cursor is already past its [C]); the printed text must be the line's start. Matched: centring comes from [CN] (no margin
  guess) and a measurable row starts at (area - full line width) / 2 from its first letter. The face is fetched at the size set
  this frame (on a size change the element's face is still the old one: was a 6 px jump on the first frame). Unmatched or
  unmeasurable rows keep the old margin heuristic and learnt ratio.
- Evidence: opening narration (tests/eos_opening_smoke.txt, frames 4600-5400 every 4, `work/ww/c3`): rows' left edges fixed while
  printing (461 / 467, then 473 / 456), finished rows centred on x 639.5 at 1280x720; `EOS_UI_CENTRE_TRACE` shows one start per
  row (matched=1). `EOS_UI_PAGE_TRACE=1` prints the dialogue's text when it changes. ctest 32/32.

**Open**: rows with icons ([M:] in the line) still use the estimate. Other languages unchecked.

**Next**: user check (USER_CHECKS).

## 2026-11-27 (15): show=both seam, width from the art, questionnaire answers anchored; chapter card checked

**Done** (user feedback on show=both, the chapter card and the questionnaire)
- Seam: where the stacked screens meet, `Presenter::draw_seam` draws each screen's edge rows mirrored over the other, fading from
  half opacity at the seam to nothing over 4% of a screen's height (shader uniforms uFade/uFadeOn). `work/both/seam.png`: the rock
  bases fade into the sea instead of a cut.
- Width: stacked scenes ask for a picture as wide as a half-window slot (or twice the chosen aspect), no wider than the real art both
  screens' ground maps have past their sides: `cfie::engine_room[engine]` (eos_ground_camera: min(camera x, max_x - x), 0 for still
  pictures, full for wrapping maps; `EOS_ROOM_TRACE=1`), read each frame in main.cpp (`engine_room_`, kept 30 frames). Both screens
  are shown at the narrower width (`ScreenView::crop` cuts the top's sides if only it is wide). The glide widens its start when the
  width changes so the pixels keep their size (`from_extra_`). Beach at sunset: top bg 332 has 128 px each side, the beach 216 ->
  extra 128 (was 40 at 16:9, 96 at 21:9): `work/both/w169/frame_030600.png` (16:9, 1200 of 1600 px wide), `work/both/w219/` (21:9
  setting, 1637x1090: full height); glide `work/both/sheet169.png`.
- Questionnaire / Yes-No: a menu the game lines up with its talk box's right edge (within 8 DS px) keeps that edge on the native talk
  box, grows left, and is narrowed at the picture's edge instead of moving right (main.cpp after the talk box placement). Before: the
  long answer list was pushed right off the line (`work/both/quiz_cmp.png`), after: `work/both/quiz_after.png`.
- Chapter card ("Chapter 2 / The New Guild Recruits", frame 44060 of the Beach Cave smoke): text sharp at the user's size with the
  default Linear filter and with Sharp (`work/both/filters.png`, small difference). What hurts readability is the previous screen's
  "The Pokemon Company / CHUNSOFT / PRESENTS" left visible in teal under the title, also with debug.show_original (not the native
  renderer): listed as a bug in USER_CHECKS.
- ctest 32/32.

**Open**: the chapter card's leftover credits text (cause unknown: a BG layer/text canvas not cleared; check on melonDS with the
original ROM to see whether the DS shows it too).

**Next**: user checks; the leftover text (compare `--set-at-frame 1 debug.show_original=true` frame 44060 with a stock melonDS run).

## 2026-11-27 (14): talk box: a word that will not fit starts on the next row

**Done** (user: a word typed at the end of a row, then jumped to the next row once too long)
- The model reads the whole word at the dialogue's print cursor from the game's text (contents +0x128, cursor +0x98; raw text with
  [tags], Latin-1): `Window::typing_word` (native_ui_model.cpp). game_ui.cpp puts the printed part of that word plus its unprinted
  rest (visibility:hidden) in one inline-block, which RmlUi moves to the next row whole; without a word being typed the text flows
  as before. A space alone in its colour run goes to the previous run (RmlUi drops whitespace-only spans). `EOS_UI_WORD_TRACE=1`
  logs the word per snapshot.
- Evidence: opening replay (tests/eos_opening_smoke.txt, frames 13240-13600 every 3, `work/ww/sheet4.png`): "Lift your finger from
  the Touch Sc" shows "Sc" on row 2 from its first letter. ctest 32/32.

**Open**: centred text (signs, [CN]) and tables keep the game's rows (unchanged). Not checked in other languages.

**Next**: user check (USER_CHECKS).

## 2026-11-27 (14): scene layouts show=both: scenic two-screen scenes stacked, with a glide

**Done** (user: show the top screen above the main one like the DS in scenic scenes, without an abrupt change)
- New `show=both` in `game/src/scene_layouts.txt`: while both screens are in use the single layout stacks them (top above,
  bottom = main view, `Presenter::set_scene_both`); while one is blank or shows a Controls chart only the other is shown (both blank,
  e.g. a fade: stays stacked). The change between one and two screens glides over 0.8 s (cubic ease): the absent screen starts or
  ends just off the window next to its partner, so the two move as one tall picture (camera pulling back / moving in). Stepped once
  per emulated frame (`step_glide` from update_scene_layout), so replays/screenshots are deterministic. Native windows stay on their
  own screen (rect_of_screen). Rows set to both: beach wake-up M01A0103, guild front at sunset M01A0104, beach at sunset map=12,
  M20A0101, M12A1201.
- Evidence: Beach Cave smoke (`tests/eos_beach_cave_smoke.txt`, single layout 1600x900): map=12 row matched at 29833; frames
  30600/36600 show the sunset sea stacked over the beach with the native talk box (`work/both/bc/`); glide frames `work/both/glide/` 29838-29958 (contact sheet `work/both/sheet.png`): beach full window, then pulls back while the sunset slides in from above, settled by ~29890.
- The code landed in 021f89b (the parallel talk-box session committed the working tree together with its change); docs here.

**Open**: at 16:9 the stacked pair is half the window height (blurred fill beside it). Wide extension in stacked mode not looked at
(top/bottom widths may differ when only the top is wide). Only the rows above use both; others still show=bottom.

**Next**: user check (USER_CHECKS); pick more scenic rows (`docs/SCREEN_SURVEY_RESULTS.md` "sky / sea on top"); maybe a setting
to turn show=both off.

## 2026-11-27 (13): v0.5.1-alpha published

**Done**
- Version 0.5.1 (`9f5ec2b`, tag `v0.5.1-alpha`): the HUD/battle-log fixes (eec5ca9), Save spots auto-Continue (f30ac56) and the
  OpenGL 3.3 startup check (c5ac168). `dist/SkyPC-0.5.1-alpha-Linux-x64.AppImage` (226.7 MB, `./dev package --smoke` = SMOKE OK,
  start screen "Version 0.5.1-alpha") and `dist/SkyPC-0.5.1-alpha-Windows-x64.zip` (93.5 MB, cross-built, SOURCE.txt -> 9f5ec2b;
  not run on Windows/Proton). SHA256 in `dist/SHA256SUMS-0.5.1.txt`.
- Public export: hashes unchanged, only dillen@aio.rest, copyright guard clean (401 files); pushed main c5ac168..9f5ec2b + tag.
  Pre-release https://github.com/AiODillen/SkyPC/releases/tag/v0.5.1-alpha, notes `../work/release-notes-0.5.1.md`.

**Open**: Windows zip not run. **Next**: watch the GitHub `build` run for this push.

## 2026-11-27 (12): Debug > Save spots in a dungeon: no more endless attacks

**Done**
- A save made in a dungeon (Beach Cave, Drenched Bluff) loaded through Debug > Save spots attacked every 40 frames for good:
  `--auto-continue` presses A every 40 frames until ground mode, and a dungeon quicksave resumes into a dungeon, never ground.
  It now also stops once overlay 29 (dungeon) is loaded (main.cpp). Recording of the Drenched Bluff save with --auto-continue:
  A presses end at 1201 (dungeon at 1206); screenshots 1500/2000/2500 idle (`work/ac/s3`).
- Not a bug: the dungeon menu then opens by itself at frame 3146 (both saves, no input). The game's own idle timer: SetLeaderAction
  (EU 0x022F2764: [sp+0x6C] >= limit) opens the menu with the status window; found with a temporary point hook on InitDungeonMenu
  (ov31 0x02383420) logging lr (OpenMenu call at 0x022F3448).

**Open / Next**: nothing new.

## 2026-11-27 (11): bug dump 20261127-122731 (dungeon HUD, empty log box)

**Done** (replay: `work/bd2/run.sh OUT FIRST LAST STEP` = the dump's inputs/save/settings; dump copy in `work/bd2/dump`)
- Game's own "B1F Lv HP" line drawn over the native HUD, and no floor tab: hooks.txt had two `instead` hooks on DisplayUi
  (0x0233645C: eos_dungeon_hud and the pitfall tweak's eos_pitfall_ui, fc73da9); only the second ran. eos_dungeon_hud now calls
  eos_pitfall_ui first; the recompiler refuses a second hook of the same kind at one address ("a second 'instead' hook at ...").
  `work/bd2/s4/frame_004400.png`: no game line, "B1F" tab above the map.
- Empty vanilla-style box after Kabuto is defeated (frame 7724): the coin icon of "The 20 [coin] fell on the ground." scrolls into
  the battle log from below the box; icon_completed treated it as clipped (bad_icon) and the log (0x02030568) went original with
  its text already blanked. Vertical overflow no longer counts as clipped for the battle log. `work/bd2/s3/frame_007744.png`:
  native log with the coin line (EOS_UI_CLAIM_TRACE shows no orig switch).
- HUD bigger: text 2.7% of the picture height at 100% (was 2.1%); HP numbers at the card's full text size (were 0.8em). The size
  setting is now named "Dungeon HUD size" (Settings > Interface, 50-200%, still `display.team_size`). At 16:9 the left column
  (<= 20% width) still limits the cards. ctest overlay_layout updated (font factor); full ctest otherwise passed.

**Open**: in the dungeon menu the map hides but the "B1F" tab stays alone at the bottom left (intended: floor stays visible).

**Next**: user checks in USER_CHECKS (HUD size, battle log with icons).

## 2026-11-27 (10): GitHub CI `build` failures found and fixed

**Done** (both failed since before v0.4.0; the release packages were never affected)
- Windows job: tests/test_layout and test_overlay_layout compile game/src/video.cpp, which presents through the D3D flip model
  on Windows, without flip_present.cpp and d3d11/dxgi/opengl32 (only skypc had them): undefined video::FlipPresenter::*. Now added
  for both on WIN32 (tests/CMakeLists.txt). Checked with a local cross-build of the tests (`build/wintest`, FFCC_BUILD_TESTS=ON):
  fails with CI's error before, links after.
- Linux job, "Recompiler differential tests (vs Unicorn ARM946)": segfault in the recompiled test code. The generated funcs.h
  defines NTR_GAME_MODULE, so runtime calls go through `ntr_host`, which tests/difftest/stub.c never filled: the first test that
  calls out (e.g. `ands lr, ...` then `bx lr` -> ntr_jump) called NULL. The stub now builds an NtrHostApi and calls ntr_game_load.
  All 14 categories x 500 = 7000 tests ok locally (unicorn 2.1.4). `DIFFTEST_TRACE=1` prints each test before it runs.
- Next CI run (46003087733): Linux green, Windows built; its unit tests ran for the first time and ui_smoke crashed (access
  violation, rip 0) on the GPU-less runner: SDL fell back to Windows' OpenGL 1.1 context, every GL 3 function NULL. Presenter::init
  now requires GLAD_GL_VERSION_3_3 (fails with "cannot create an OpenGL 3.3 context: ...", which ui_smoke treats as skipped), and a
  release build shows an error box ("needs OpenGL 3.3", not in --ui-script runs) instead of closing silently.

## 2026-11-27 (9): v0.5.0-alpha published

**Done**
- Version 0.5.0 (`e2f9c9b`, tag `v0.5.0-alpha`). Packages from that commit: `dist/SkyPC-0.5.0-alpha-Linux-x64.AppImage` (226.7 MB,
  ctest in the release build passed, `./dev package --smoke` = SMOKE OK, start screen shows "Version 0.5.0-alpha") and
  `dist/SkyPC-0.5.0-alpha-Windows-x64.zip` (93.5 MB, cross-built, SOURCE.txt -> e2f9c9b; not run on Windows/Proton this time).
- Public export (`../tools/publish_sync.sh` in the container, into `../work/SkyPC-public`): hashes unchanged (e2f9c9b), only
  dillen@aio.rest, copyright guard clean (401 files). Pushed main 10ff541..e2f9c9b and the tag from the container (`gh` login).
- Pre-release https://github.com/AiODillen/SkyPC/releases/tag/v0.5.0-alpha with both packages + SHA256SUMS.txt; notes in
  `../work/release-notes-0.5.0.md`. Workspace repo pushed to skypc-workspace (ef47c63). pmd-sky had nothing new.
- Host git has no GitHub login: push from the container (`./dev x git push ...`).

**Open**: GitHub `build` workflow failed again (run 46000745236; not a release blocker, the packages are built locally): Windows
links tests/test_layout and test_overlay_layout with video.cpp but not flip_present.cpp (undefined video::FlipPresenter::*);
Linux "Recompiler differential tests (vs Unicorn ARM946)" crashes (exit 139). Copyright guard passed.
Windows zip not run. recomplauncher.com submission still the owner's.

**Next**: check/fix the CI `build` workflow; run the Windows zip under Proton or on a PC.

## 2026-11-27 (8): README credits for the QoL patch sources

**Done**: README "Credits" now names eos-eu-speedup (steph-lion) and the SkyTemple / EoS-asm-patches authors (Frostbyte0x70,
Cipnit, Adex, anonymous_asm_mods) with the patches each one's behaviour came from, matching docs/LICENSING.md. RecompLauncher
description and credits text drafted for the submission (in chat, not in the repo). Docs only, no build change.

**Open**: nothing new.

**Next**: RecompLauncher submission (PUBLISHING.md §3C).

## 2026-11-27 (8): flaky ctest native_presentation_report explained and fixed

**Done**
- Not intermittent: it failed every time under `SDL_VIDEO_DRIVER=offscreen` (what `./dev port test` sets) and passed with the
  desktop driver (my earlier "passes alone" reruns used the desktop driver). The captured and replayed checkpoint pictures differ in
  12-28 pixels by 1-15 levels at the same spots of each team card (above the portrait, the XP bar's end).
- Cause: RmlUi's box-shadow texture. The same replay run twice gives different pictures (3 runs, 2-3 hashes); with the cards'
  `box-shadow` removed, 3 runs are identical. The texture holds the card's 94% background, so its noise shows faintly. Ruled out:
  the SaveLayerAsTexture scissor (patched, still varies), MSAA (RMLUI_NUM_MSAA_SAMPLES=0, still varies), clipped texture region
  (no RmlUi message; `EOS_UI_LOG_ALL=1` now shows RmlUi info messages). Exact GL cause not found.
- Fix: the test compares with `tests/image_diff` (new, SDL3 PNG loader) allowing 64 pixels / 32 levels instead of an exact SHA.
  Measured: 12 pixels, delta 2-3; a different picture gives 921600 pixels (fails). 3 runs pass; full ctest 32/32.

**Open**: the box-shadow noise itself (invisible) remains; replacing box-shadow in overlay.rcss would make the picture exact.

**Next**: nothing queued.

## 2026-11-27 (7): map change at 21:9: no Controls chart while loading, hero visible on arrival

**Done** (user report on the same dump; replay `work/bd1/walk.txt` = the dump's inputs + `21330 press B+Left 400`, run with
`INPUTS=../work/bd1/walk.txt work/bd1/run2.sh`: Treasure Town -> west town -> Sharpedo Bluff)
- Controls chart during loading: single layout's auto main screen switched to the other DS screen once the shown one was black for
  3 probes (~18 presented frames); during a live map load (more presents per emulated frame than an unpaced replay) that was the
  walking Controls chart. Now main.cpp marks screens showing a Controls chart (window fn 0x02030204) and `Presenter::layout` never
  switches to them (`set_chart_screens`; also for show=top's give-way). In the replay the chart mask is the top screen throughout,
  including the loads. Not reproducible headless (the replay showed black), so: user check.
- Hero missing after the map change until it moved: the cutscene entrance rule (cfie_hooks.cpp `wide_entrance`) parked the hero,
  placed at the map's east edge (DS x ~285, inside the 21:9 side). It now applies only outside free walking (`cfie::free_walking` =
  script request/3/ or request/5/, set in main.cpp). Shinx + Piplup both shown at 21780 (`work/bd1/w8/frame_021780.png`; before:
  Piplup only, also with native sprites off). Cutscenes are request/6 (Koffing/Zubat M01A0208) and keep the entrances.
- ctest 31/32 (native_presentation_report flaky, passes alone).

**Open**: chart fix unverified live. NPCs placed at a map edge in free walking now show at once (they were hidden until the camera moved).

**Next**: user check (USER_CHECKS).

## 2026-11-27 (6): bug dump "screen glitches walking left" fixed

**Done**
- Dump `bug-20261127-091735-21320` (Treasure Town, 21:9, native world, running left): every 6th frame the native floor was a chunk
  (24 DS px) off for one frame, sprites in place. Cause: melonDS's GL 2D renderer composites a section (RenderScreen) before it
  uploads the VRAM written since the last scanline, but the native provider read live VRAM: when the game rewrote the ground tilemap
  for the next chunk, the new map was drawn with the section's old scroll. Fix: `SkyPcShadowBgVram` (bg_layer_probe.inc, patched
  into the BG upload loop) keeps each engine's BG VRAM as uploaded; `BgLayerView::vram` hands it to the provider and
  `native_world::Model::capture` reads it instead of guest VRAM.
- Replay of the dump's inputs (`work/bd1/run.sh`, settings-15.ini): before, 16 jump frames in 19550-19600 (`work/bd1/seq.png`,
  frame 19563); after, none (`work/bd1/jump.py work/bd1/s6`: 0), smooth scroll (`work/bd1/strip6.png`). Native floors off had
  no jumps (confirms the provider). ctest 31/32 (native_presentation_report flaky; passes alone, twice).

**Open**: the parked "native world vs off differ on 325 frames of the Beach Cave replay" (USER_CHECKS, agents) may be this same
cause; not re-measured.

**Next**: re-run `tests/eos_native_transitions_smoke.py` to see if those 325 frames are gone.

## 2026-11-27 (5): 4-row menu text fixed; L + A/B/X/Y move shortcuts

**Done**
- Bug "native menus with 4 rows draw smaller text": the 4-row Xatu menu could not grow (1.6x) without covering the Money box, so it
  stayed 1.0x and the text (half the row height) shrank. Now the width grows on its own (main.cpp `kWide`) and the font follows the
  width scale, capped by the row height (game_ui.cpp). Xatu menu with/without Appraise all: same text size (`work/qol/m4b`, `m3b`).
- `game.move_combo` (Settings > Game > Gameplay options > "L + A/B/X/Y use moves", off): hook `eos_move_combo` (HANDOFF). Drenched
  Bluff: L+B "used Leer!" and no message log (off: the log opens; `work/qol/cb1`, `cb0`); L held + A held 80 frames: Tackle once;
  L+X: Quick Attack, no menu (`work/qol/cb2/sheet.png`). Closes the GOALS "quick-cast with L + button" item.
- ctest 31/32: native_presentation_report (the known intermittent one) failed in the full run, passed alone (7.7 s).

**Open**: no on-screen hint which button is which move; empty slot / no PP / sealed moves not tried with the combo.

**Next**: none queued; ask the user.

## 2026-11-27 (4): session end; QoL tiers 1-3 complete

**Done**: user dropped the soft reset key too (2026-11-27): GOALS tier 3 is complete (auto-explore, move stats, item/IQ details).
**Open**: user checks for the QoL features (USER_CHECKS.md); the intermittent ctest native_presentation_report (Bugs).
**Next**: none queued; ask the user. Summary of every QoL feature and its caveats: docs/QOL_FEATURES.md.

## 2026-11-27 (3): IQ skill details; timer/FPS dropped

**Done**
- The details panel also shows IQ skills: in the IQ skill list (advanced menu 0x0202C058, which shows no description) the selected
  row's label is matched against the IQ names (string 9959 + id, ids 1-68, `item_info::iq_skill`); the panel shows the name, "IQ skill"
  and the description (10028 + id). The panel now narrows to the room beside a list (down to ~14 letters a line) instead of needing
  the list's width.
- Town save, Team > leader > Check IQ (`work/qol/iq3.txt`): "Course Checker" with its description right of the list
  (`work/qol/iq4/frame_001770.png`); the bag panel unchanged (`ii8`). ctest 31/32 (the known native_presentation_report pixels).
- User (2026-11-27): no in-game timer / FPS display; removed from GOALS.

**Open**: IQ in the dungeon menu and other languages not tested; whether a skill is on (the check mark) is not shown in the panel.

**Next**: tier 3 left: soft reset key (if still wanted).

## 2026-11-27 (2): item details panel (tier 3)

**Done**
- `interface.item_info` (Settings > Interface > Item details, on; display only): beside the native bag list, under the game's
  one-line description box in the menu columns (else right/left of the list where nothing else is), a panel with the item's name,
  category, buy/sell price, a TM's move (type/category, power, accuracy, PP) and the game's full description (colour codes kept, help
  lines and later pages cut). The item: `record_item_info` in the GetStringFromFile hook sees the cursor read the short description
  (string 12107 + item id) and records GetItemCategory / prices / GetItemMoveId + move data ([0x020AFFB0] + id*26). Name/description
  strings from the ROM's MESSAGE/text_?.str (item_info.cpp). Shown only while the selected row contains that item's name; the last
  panel stays up to 10 frames over a cursor move.
- Town save bag, 16:9 (`work/qol/uirun.sh`, `bag2.txt`): Zinc Band, Big Apple, Silver Bow, Iron (`work/qol/ii2`, `ii4`); a TM put in
  slot 0 by a temporary switch (removed): "Fighting/Physical · Power 55 · Accuracy 100% · PP 8" (`ii6`); exclusive item rarity/Item
  for lines (`ii7`). ctest 31/32: native_presentation_report, the same 12 team-panel pixels as before (empty bag there, no panel).

**Open**: labels (category, Buy/Sell, Power...) are English. The rarity star is a yellow `*` (no star in the font). Shop / storage
  lists (collection menus), the dungeon bag and other languages not tested. IQ skill details not done. 4:3: no room, no panel.

**Next**: IQ skill details the same way (if wanted), timer/FPS on the HUD, soft reset.

## 2026-11-27: exact move power and accuracy (tier 3)

**Done**
- `game.move_stats` (Settings > Game > Fewer pauses > "Exact move power and accuracy", off, emulation setting): `after` hooks on
  SetStringAccuracy 0x020245C0 / SetStringPower 0x02024688 (buffer, description id 0x27A4 + move) append " N%" / " N"
  (GetMoveActualAccuracy / GetMoveBasePowerFromId) after the game's stars; "Sure shot" / "No Damage" are left as they are. Simpler than
  ChangeMoveStatsDisplay (bars in a modified markfont.dat): no font change.
- Drenched Bluff, X > Moves > Info > Down (`work/qol/ms3.txt`): Tackle "Hit Ratio: 8 stars 95%", "Power: 4 stars 6"; off: stars only
  (`work/qol/ms3pair.png`); Leer "100%", "No Damage" unchanged (`ms4.png`). ctest 32/32 (native_presentation_report passed: intermittent).

**Open**: power is the move's base power (no Ginseng boosts). Item / IQ details in the right info column (GOALS same line) not done.

**Next**: timer/FPS on the HUD, soft reset; item/IQ details.

## 2026-11-26 (16): QoL summary written

**Done**: `docs/QOL_FEATURES.md` sums up every QoL feature (tiers 1-3), where it is in the settings, and its caveats/untested cases.
**Open / Next**: as (15): move stats display, timer/FPS on the HUD, soft reset.

## 2026-11-26 (15): Auto-explore (tier 3)

**Done**
- Action `auto_explore` (key E, Controls; script step `explore 1|0`, recorded): in a dungeon the leader explores on its own. At each
  frame of the leader's turn `eos_auto_explore` (speed_hooks.cpp, called from eos_leader_cheats at 0x022F3318) picks a step on the
  shortest path (tile +8 walkable-direction bits) to the nearest item or unvisited tile (tile +2 bit 1), then the stairs; the
  frontend presses that D-pad direction next frame (`cfie::explore_dir`), so the game's own walk runs (partner swaps, pick-up).
  Stops with a toast: enemy in sight (CanSeeTarget), HP <= 1/4, at the stairs, nothing reachable; any button but B stops it.
- Test (`work/qol/exrun.sh`, Drenched Bluff save, dungeon speed 4, no tips): stops when an enemy comes into sight (`ex4`); with
  `EOS_EXPLORE_IGNORE_ENEMIES=1` (testing) it explored B1F, picked up the Poke, swapped past Piplup in a corridor and ended on the
  stairs with the stairs prompt ("At the stairs", `ex10`, frame 12500). Record + replay: state hashes equal over 12600 frames.
- ctest: 31/32; native_presentation_report fails with SDL_VIDEO_DRIVER=offscreen on the previous commit too (12 pixels, max 3
  levels, in the native team panel; passes on the desktop driver): listed under Bugs.

**Open**: mobility 0 paths only (a Water-type leader does not plan over water). Unvisited tiles count even if never visible on
  the map. Hunger is not checked.

**Next**: tier 3: move stats in the moves menu (ChangeMoveStatsDisplay), timer/FPS on the HUD, soft reset.

## 2026-11-26 (14): Skip cutscenes already seen (tier 1 done)

**Done**
- `game.skip_seen_scenes` (Settings > Game, under Skip the intro; off): story scenes (acting requests, type 6) seen to their end are
  listed in `seen_scenes.txt` in the data folder (all saves). A seen one runs unpaced and silent, A pressed on dialogue, and the
  ground logic 16 times a frame (`eos_ground_repeat`, hooks.txt "Skip cutscenes already seen"); any input window (menu, name entry)
  stops it until it closes; Start watches the scene. Recorded as `sceneskip N` steps.
- Test (`work/qol/scrun.sh`, town save, `--acting-at-frame 1 common/EVENT_M05_01_02`, A every 40 frames): scenes M05A0101-0203
  took 6033 frames watched, 1304 skipped (about 10 s at ~8 ms/frame here); it stopped at Chatot's "Understood / Please explain
  again" menu (`work/qol/sk6pair.png`, frame 1600) and ended in free walking as the watched run did. Recording replayed with the
  same state hash on all 2200 frames (`rA`/`rB`). ctest 32/32.
- Tier 1 is complete.

**Open**: only scenes seen with this build are known (no list from earlier play). Dungeon cutscenes (boss talk) are not acting
  scenes and are not skipped. Start-to-watch not tried live (USER_CHECKS).

**Next**: tier 3: auto-explore, move stats in the moves menu, timer/FPS on the HUD, soft reset.

## 2026-11-26 (13): Appraise all and custom text

**Done**
- Custom text: `main 02025a54 instead eos_custom_string` (GetStringFromFile, through which every text_e.str string is read). Ids
  from 0xFF00 are ours (text_e.str has 18483); a feature may also stand in its own text for a game string while it runs
  (`custom_text()` in speed_hooks.cpp). English in every language.
- `game.appraise_all` (Settings > Game > Fewer pauses > Appraise all boxes): Xatu's menu gets "Appraise all" (result 8). One
  confirmation with the total ("All your boxes? And you will pay 450?"), then the game's own appraisal step 17 for each box: the
  first with the full reveal, the others with one line each, then "What more do you wish?". 8 hooks in overlay 25 (hooks.txt
  "Appraise all"). Test (temporary trigger, removed): the town save with 3 Gorgeous Boxes put in the bag, LoadXatuAppraisalOverlay
  called and the script's menu-result flag cleared each frame: steps 16, 29, 17, 19, 20, 17, 17, 1; Stick (10), Oran Berry, Plain
  Seed; money 5363 -> 4913 (`work/qol/aa7`). "No": "You won't, eh...?", the next single appraisal has the game's text and 150
  (`aa8`). Off: the game's 3-entry menu (`aa9`). ctest 32/32.
- Tier 1: only "skip cutscenes already seen" is left.

**Open**: not enough money for all boxes and a box held by a team member were not tried (USER_CHECKS). The native menu shows the
  4-entry menu with smaller text than the game's 3-entry one (the native UI's row sizing, not this change).

**Next**: tier 1 "skip cutscenes already seen" (Cutsceneless Hack lists the scenes); tier 3: auto-explore, move stats display,
  timer/FPS on the HUD, soft reset.

## 2026-11-26 (12): starter options (tier 2 done)

**Done**
- `game.starter` (Settings > Game > Gameplay options > Starter: "From the quiz" or one of the 19 starters; the female form, +600, if
  the player answers girl) and `game.same_type_partner`: 5 hooks in overlay 13 (HANDOFF "Starter options"). Opening replay
  (`work/qol/run9.sh`, fresh save): with Charmander the reveal says "Will be a Charmander!" with its portrait
  (`work/qol/scmp8.png`), the partner list drops Fire types and offers Shinx (`scmp3.png`), and the hero on the beach is Charmander
  (`scmp7.png`); with same_type_partner the Shinx hero's list offers Shinx (`stp.png`).
- Tier 2 is complete (MoveGrowth skipped, AntiSoftlock not needed).

**Open**: same_type_partner also allows the hero's own species, as Frostbyte's patch does. ChooseStarter's in-quiz menu is replaced by
  the setting (set before the quiz).

**Next**: AppraiseAll (tier 1's last item; menu + text); tier 3: auto-explore, move stats display, timer/FPS on the HUD, soft reset.

## 2026-11-26 (11): trap and floor options (tier 2)

**Done**
- `game.partner_traps` (PartnersTriggerHiddenTraps), `game.pitfall_tweak` (PitfallTrapTweak), `game.no_one_room_mh`
  (DisarmOneRoomMonsterHouses): Settings > Game > Gameplay options, off by default, emulation settings; 5 hooks (HANDOFF "Trap and
  floor options"). Drenched Bluff + `work/qol/push.txt` with all three on: all 9800 frame hashes equal the run without them
  (`work/qol/t1`, `p0`), so normal play is untouched.

**Open**: none of the three cases was reached in a test (no save has a hidden trap under a partner, an upward dungeon, or a one-room
  floor): USER_CHECKS. AntiSoftlock stays out (only for hacked ROMs, see (7)). `pitfall_fell` is host state: a bug-dump checkpoint made
  mid-fall would draw the UI for that one floor.

**Next**: ChooseStarter / SameTypePartner (tier 2's last item; needs menus + text), then AppraiseAll; tier 3 auto-explore.

## 2026-11-26 (10): Push allies (tier 2)

**Done**
- `game.push_allies` (Settings > Game > Gameplay options, off by default, emulation setting): PushAllies as 2 jump hooks (HANDOFF
  "Push allies"). Drenched Bluff + `work/qol/push.txt` (Left at 9100 and 9400, into the partner): off, leader and partner swap; on, the
  partner is pushed one tile left, the leader steps after it and the log shows "aaaaaaaaa pushed Piplup!" both times
  (`work/qol/pcmp009300.png`, `pmsg.png`).
- ctest: all pass except the parked native_presentation_report (flaky: it passed in (9)).

**Open**: B + direction swap, chains of 3+ allies, diagonal/side pushes in corridors, a blocked push (turn kept) not tested (USER_CHECKS).
  The log text is English in every language (the patch replaces ROM string 299; we log our own text via LogMessageWithPopup).

**Next**: ChooseStarter / AppraiseAll (new menus + text: native UI); remaining tier 2 traps/softlock options; tier 3 auto-explore.

## 2026-11-26 (9): Exp. Share (tier 2)

**Done**
- `game.exp_share` (Settings > Game > Gameplay options, Off/25/50/100 %, emulation setting): AddExperienceShare as 5 hooks (HANDOFF
  "Exp. Share"). Drenched Bluff test with a temporary injection (not committed; no enemy is near either quicksave): one defeat's share of
  50 exp -> assembly slots 0/1 128/133 -> 178/183 at 100 %, unchanged at 0; the leader given 500 stored exp then EnemyEvolution: level
  5 -> 6, "grew to Level 6!" without a "gained 0 Exp." line (`work/qol/x100/frame_009200.png`); at 0 it stays level 5.
- ctest: 32/32 pass.

**Open**: no real enemy defeat watched (the hook site is the patch's, 0x0230B238 after the team's AddExpSpecial loop). Stored exp
  levels a member only when EnemyEvolution runs (after a defeat, dungeon+0xF set), as in the patch. The patch's ov19 Spinda drink part
  is not ported. MoveGrowth skipped: SkyTemple marks it unfinished, it needs new graphics and breaks saves.

**Next**: PushAllies (needs the push dialogue string: native menu or a new text), ChooseStarter, AppraiseAll; tier 3 auto-explore.

## 2026-11-26 (8): Complete Team Control (tier 2)

**Done**
- `game.team_control` (Settings > Game > Gameplay options, off by default, emulation setting): Cipnit's CompleteTeamControl as hooks
  (HANDOFF "Complete Team Control"). All 13 hook functions are in the generated code (17 sites). Drenched Bluff + `work/qol/tc.txt`: with
  the setting the toast "Team control: manual" shows after Start, the HUD switches between the leader (33 HP) and the partner (35 HP) and
  the partner stays where it was moved instead of following (`work/qol/tc.png`, `tc1z.png`); without it the partner follows as before.
- `--no-skip-logos` keeps the intro too (the intro skip broke ctest background_audio, which runs live with `--ui-script`). ctest: all
  pass except the parked native_presentation_report.

**Open**: only one turn exchange watched; fainting, items, orbs, more than 2 members, quicksave block untested (USER_CHECKS).

**Next**: ChooseStarter (anonymous_asm_mods/choose_starter, 411 lines + strings) or AppraiseAll as native menus; tier 3 auto-explore.

## 2026-11-26 (7): move keys 1-4 (tier 2); tier 2 bug fixes not needed on EU

**Done**
- Actions `use_move_1..4` (keys 1-4), script step `move N`, hook `eos_move_key` (HANDOFF "Move keys"). Drenched Bluff quicksave +
  `work/qol/move.txt` (`move 1` at 9000): "used Tackle!" at frame 9030; same run without the step: no move (`work/qol/move.png`).
- FixEvolutionGlitch / FixMemorySoftlock / AntiSoftlock checked: not needed on the EU ROM (HANDOFF).

**Done (6, tips)**: full opening with/without `game.no_tips`: identical until 52330 (Beach Cave B1F); at 52500 the tip box "Head for the
  stairway!..." shows only without the setting (`work/qol/o0`, `o1`, `work/qol/tips2.png`).

**Open**: Move keys: no-PP / sealed / linked
moves only follow the game's own path, not tested.

**Next**: tips result; then CompleteTeamControl (cipnit_asm_mods/completeteamcontrol.asm, 363 lines) or ChooseStarter.

## 2026-11-26 (6): QoL tier 1: fewer-pauses toggles and intro skip

**Done**
- Settings > Game > Fewer pauses (off by default, emulation settings): `game.no_tips` (DisplayDungeonTip skipped), `game.weather_no_stop`
  (weather damage does not call the stop-running function from LogMessage), `game.short_camera_pauses` (60 -> 12 frames),
  `game.fast_chimecho` (ov17 Assembly states). Hooks in speed_hooks.cpp / hooks.txt "Fewer pauses", after the SkyTemple patches (LICENSING row).
  Every hook is in the generated code (grep of build/recomp_generated: counts as in hooks.txt). Builds.
- `game.skip_intro` (default on): Start pressed every 60 frames while the opening movie's script (T02A01-04) runs, live play only.
  Empty input script: title at frame ~650 instead of ~2100, stays on "press to start" (`work/qol/i2`, `work/qol/intro2.png`).

**Open**
- No dungeon tips: the Beach Cave quicksave shows no tip either way (hashes equal over 9000 frames); full-opening comparison
  (`work/qol/o0` vs `o1`, tests/eos_opening_smoke.txt, `--frame-hash`) was running when this was written.
- Weather, Chimecho and camera pauses: no fixture reaches them (USER_CHECKS). AppraiseAll not done: it needs a new menu entry and
  replaced strings; do it as a native menu.

**Next**: read `paste work/qol/o0/hash.txt work/qol/o1/hash.txt` for the first differing frame (a tip skipped) and look at the shots there;
then tier 2 options (GOALS.md Gameplay changes), starting with FixEvolutionGlitch/FixMemorySoftlock.

## 2026-11-26 (5): QoL tier 1 started: dungeon speed and text speed

**Done**
- GOALS.md lists the QoL features found in other EoS hacks (user, 2026-11-26): tier 1 port QoL, tier 2 gameplay options, tier 3 PC-only.
- `game.dungeon_speed` 1-4 (Settings > Game, key D cycles it with a toast) and `game.text_speed` 1-4/instant, `game/src/speed_hooks.cpp`
  (HANDOFF "Dungeon / text speed"). Evidence (Drenched Bluff quicksave + `work/qol/walk.txt`): walking the same corridor takes 74 frames at
  1x, 20 at 4x, ending on the same tile (`work/qol/w1`, `w4`, frame 9100); state hashes equal to 1x until the dungeon starts. New game
  opening at frame 3900: 1x shows "Wel", instant "Welcome!" (`work/qol/cmp3z.png`). ctest 31/32 (only the parked native_presentation_report).

**Open**: battle log scrolling, fights, thrown items, floor cards and fades at 2-4x not yet looked at in a replay (user check added).
One offscreen run died with "amdgpu: The CS has been rejected (-125)" (GPU reset, passed on rerun; not from this change).

**Next**: rest of tier 1: tips off (DisableTips), weather no stop (NoWeatherStop), shorter jump cuts (ReduceJumpcutPauseTime), fast Chimecho,
quick Spinda text, intro skip, AppraiseAll. Read the SkyTemple patch sources (skytemple-files `patch/handler` + its asm) for the sites.

## 2026-11-26 (4): guild front black bar fixed by fit_maps (verified in the replay)

**Done**
- Traced replay (`work/story/bd6b/run3.log`): the dump's scene is **map 195** (guild front in chapter 4.3; 480 px wide, camera max 224), not 198,
  so the `fit map=198` row never matched. With `display.fit_maps` (every ground map fits) the clamp acts: `CAMCLAMP x=31 -> 100 max=224 sides=3
  reach=100`; `work/story/bd6b/shots3/frame_028100.png` shows the whole guild front, no black, actors in place (user's bug: 69 DS px black at the left).

**Open**: only this map checked; user test of other maps tomorrow (USER_CHECKS). native_presentation_report still parked.

**Next**: user retest; if a map looks wrong with fit, a `nofit` row type or turning the setting off are the ways out.

## 2026-11-26 (3): "fit" for every ground map (setting display.fit_maps, default on); guild front still black in the replay

**Done**
- User (2026-11-26): no black past map ends anywhere. New setting `display.fit_maps` (Settings > Display > "Keep the view inside maps", default on):
  `scene_fit_` is true for every ground scene (overlay 11 loaded), not only scene_layouts.txt `fit` rows (main.cpp, scene key update). The rows stay for
  the setting's off state. Builds; ctest 31/31 pass (all but the parked native_presentation_report).
- Replay of the dump's inputs (`work/story/bd6b`, see HANDOFF "A dump from an older build") reproduces the bug picture exactly (shots2/frame_028100.png).

**Broken / open**
- **The `fit map=198` row did NOT remove the guild front's black bar** in that replay (shots2/frame_028100.png, same 69 DS px of black at the left as
  the user's screenshot). Not yet known why: either the fit is not applied there (map key, picture/engine checks in `eos_ground_camera`:
  `scene_room_extra`/`scene_max_x` are only set for a non-picture map on engine 0) or the black is not past the map's end. A traced replay was
  running when this was written: `work/story/bd6b/run3.log` (EOS_SCENE_TRACE, EOS_CAMPOS_TRACE `CAMCLAMP`, EOS_LOG_MAP), shots in `shots3/`.
- fit_maps is untested in game; the user tests tomorrow.

**Next**
1. Read `work/story/bd6b/run3.log`: is the SCENE line map 198, is there a CAMCLAMP with sides=3, what are max/reach; look at shots3.
2. If the camera is clamped but black remains: the left 69 px are inside the map's camera range but not drawn (check the map's chunk width vs max_x).

## 2026-11-26 (2): guild front black bar at 21:9 (bug dump bug-20261126-002641-28125)

**Done**
- User: "black bar on the left side of the scene" walking left on the guild front (map 198) at 21:9. Same cause as the ladder room: no screen
  transition on that side, so the 2026-11-07 rule showed black past the map. Added `fit map=198` (scene_layouts.txt). **Did not fix it, see (3).**
- Replay: inputs.txt + initial.sav + the dump's last settings as `--data-dir` (`work/story/bd6b`, shots `shots2/`), since `--load-bug-state` from an
  older build stops at the checkpoint (the `--exit-after-frames` run hit the timeout).

**Open**
- `native_presentation_report` ctest fails before this change too (checked with HEAD~1 sources: "native checkpoint picture differs"); parked in USER_CHECKS.
- Two dumps now ask for no black past map ends: if more rooms show it, consider making "fit" the default for every ground map instead of per-map rows.

**Next**: user retest of the guild front at 21:9; collect other rooms with black bars (`EOS_SCENE_TRACE=1` prints the map).

## 2026-11-26: sprite smoothing (native sprites, upscaled without losing the pixel-art look)

**Done**
- New setting `graphics.sprite_smoothing` = off | sharp | pixel-art (`--sprite-smoothing`, Settings > Graphics > "Sprite smoothing", default off). Global
  `eos::sprites::smoothing` (native_sprites_pass.hpp) set in main.cpp next to texture_smoothing; the fragment shader in native_sprites_pass.cpp does it.
  Sharp = sharp-bilinear on the texel grid (alpha-weighted, cut-out stays hard). Pixel-art = EPX corner rounding on a half-texel grid, then the same
  sharp blend; only neighbour colours are copied, so palette and outlines are kept.
- Evidence: beach-cave replay frame 11550, scale 4, 16:9, native_world=supported: `work/spr/off.png` vs `work/spr/pixel-art.png`, crop `work/spr/cmp.png`
  (corners rounded, outlines crisp). `./dev port build` OK. Run needs `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy` and `EOS_ROM=../roms/...`.

**Open**: only sprites on the native path (`native_world=supported`, OpenGL) are affected; portraits, menu icons and fallback sprites are not. Sharp mode and
affine/double-size sprites not looked at; no unit test for the new setting key. User check: look at pixel-art in the dungeon and in town at 4x+.

**Next**: user feedback on pixel-art vs sharp; then portraits (drawn elsewhere) if wanted.

## 2026-11-25 night 8: fit scenes move the game's camera too

**Done**
- User: off-screen black fixed, but walking left of the carpet in the ladder room moved wrongly. Cause: the first fit clamp moved only the map's
  copy of the camera (`eos_ground_camera`), while actors read the game's camera 0 (+0x48); background and Piplup drifted apart. `eos_ground_camera_clamp`
  now clamps the game's camera too for `cfie::scene_fit` (as an exit on both sides). Built in build/ and build-ctr/.

**Open**: verification replay (hold Left after the dump's checkpoint, work/story/bd6) was running when this was written; user check pending.

**Next**: if movement is still off, compare actor screen positions with EOS_CAMPOS_TRACE=1.

## 2026-11-25 night 7: ladder room, camera fixed for "fit" scenes

**Done**
- Bug dump bug-20261125-151857-15841 (user: "still black bars on the left"): the picture was 72 px wider per side but the camera still followed the
  player to x=0, so the left 72 px were past the map (black). `fit` scenes now clamp the camera to [extra, max_x-extra] in `eos_ground_camera`
  (`cfie::scene_fit`, set from main.cpp with `scene_fit_`), so the view never leaves the map.
- Bug-dump mismatch dialog has "Continue anyway" (Close quit the game). Committed earlier (09e7c91).
- Trap: `./dev x` cannot read `~/.local/share/SkyPC/...` dumps ("invalid bug checkpoint" is the file not opening); copy the dump under work/ first.

**Open**: replay of the new dump at 21:9 (work/story/bd5dump, shots in work/story/bd5) was still running when this was written; not yet looked at.
The user also suggested filling past-map areas with the void's blue instead of black (not done; the camera clamp makes it moot for fit rooms).

**Next**: look at work/story/bd5/*.png; if bars remain, fill instead of clamp.

## 2026-11-25 (night 6): guild ladder room in widescreen (user bug dump bug-20261125-115335-12229)

- **Bug:** map 201 (guild ladder room) at 21:9 showed black bars either side of the room (and navy void). Cause: the room is a 408 px
  wide map (camera range 152); with native world on the view reach is the aspect's 100 px per side (456 px), so 24 px per side were
  past the map's edge = black (the 2026-11-07 "black past the map's end" rule).
- **Done:** `fit` rows in `scene_layouts.txt` (`fit map=201`): a scene whose view is cut to the map's own width (`cfie::scene_room_extra` =
  max_x/2/8*8, set in `eos_ground_camera`; `wanted_extra` takes the minimum; `Table::fits`). The window's bars are then the blurred
  picture and the camera hardly moves (reach 72 instead of 100). Evidence: replay of the user's dump (with the jump added to its
  inputs.txt: memory/clock MATCH at frame 12233 before the fix) at `--aspect 21:9`: `work/story/bd4/frame_012220.png`: room filling the
  width, no black bars; ctest scene_layout covers the parser.
- **Open:** other small ground rooms with the same black bars are not listed: add `fit map=N` rows as found (a bug dump per room, or
  EOS_SCENE_TRACE for the map number). The replay of a dump after a fix is a MISMATCH by design (width changes guest code).

## 2026-11-25 (night 5): story jumps are recorded in bug dumps and replays

- **Why (user):** a bug dump made after a story jump/scene start replayed a different game (the jump was not part of the recorded input),
  so the dump showed another map than the bug. 
- **Done:** new input-script command `acting SPEC` (input_script.hpp). Every jump/routine/scene applied by `queue_acting` is recorded
  (`recorder` + `checkpoint_recorder_`, so recordings and dumps) as `<frame> acting <spec>` at the frame loop frame it was applied; a script
  or dump replay queues it at the same place of the frame loop. Evidence: a headless session with `--story-point 11` wrote
  `1318 acting story:11` into the dump's inputs.txt; replaying that inputs.txt as an input script reproduces `story jump: frame 1318 Start
  (EVENT_M10_01) (at Continue)`.
- **Broken / open:** loading a dump made in a headless `--no-settings --renderer software` run hangs before "bug state:" (idle process,
  also seen for the 62000-frame dump earlier, before this change); dumps from the real GUI replay fine. Not investigated (parked).
  Dumps made before this change do not contain the jump (replay with `--acting-at-frame F story:SPEC` plus `--ignore-bug-state-version`).

## 2026-11-25 (night 4): "Load this save" closed the window (dev container killed the new process)

- **Cause:** Debug > Save spots (and Load dump) start the program again with `proc::spawn` and quit. In the dev container the container
  ends when its main process (the game) exits, which killed the freshly started child (its empty `logs/skypc.log` was the trace).
- **Done:** `proc::respawn`: with `SKYPC_RELAUNCH_FILE` set it writes the new arguments (NUL-separated) there instead of spawning;
  `./dev game` runs the game in a loop that restarts it from that file. Normal installs (no variable) still spawn.
- **Evidence:** headless: a UI-script click on "Load this save" -> run 2 started with `--save-file .../spot_run/game.sav --auto-continue`
  (`work/story/load_run2.log`, 2500 frames, exit 0). Wrapper loop also tested with a stub. The user must restart the game once
  (the running one has the old code).
- **Open:** DS comparison window (second window next to the first) still uses `spawn`, which is fine in the container while the leader runs.

## 2026-11-25 (night 3): every cutscene on demand; single scenes return to the map

- **Cause of the "black after the first lines" of single scenes:** the scene's last opcode is `screen_FadeOut`; the scene was started
  without a story routine around it, so nothing continued after it (accepted request `gs+0xF4` stays 6, `gs+0xEC` 1 -> 0 when the
  script ends) and no Enter lifted the fade. The scene itself played fine (Chatot's talk box waits for A).
- **Done:** `end_scene()` (main.cpp): when a scene we started has run (`gs+0xEC`) and ended, the map vars (GROUND_MAP/ENTER/PLACE) are put
  back and an Enter request (type 3, level = that map) is issued: the Crew Room came back with a fade-in (`work/story/sc4_sheet.png`,
  log `scene over: frame 2496 back to map 211`).
- Story table now has **1249 scene rows** (`scene CH - LEVEL NAME`, from `tools/eos_story_points.py`: all m/n/s/t/c/quiz scripts of the
  ROM's level folders): Debug > Story > Chapter N lists its cutscenes after the routines (M05* = chapter 6 ...), plus pseudo chapters
  "Special episodes" (S*), "Other stories" (N*), "Title and common scenes" (T*/C*/QUIZ*). Spec `s:LEVEL/SCENE`
  (`--story-point s:V05P01A/M05A0102`); works from free walking (waits for it; with `--auto-continue` right after Continue).
- **Evidence:** headless eos-town run: `acting: frame 1321 level V05P01A (360) scene M05A0102`, `scene over: frame 2496 back to map 211`;
  ctest story_jump passes.
- **Broken / open:** not every scene is expected to work stand-alone: scenes that need actors/flags of their story step (or a dungeon
  entry) may stall or show wrong actors; list those as found. `gs+0xEC` as "script running" was inferred from one scene (M05A0102);
  scenes that start other scenes (ExecuteActingSub chains) not checked. The UI scene list itself was not clicked in a run.
- **Next:** go through a chapter's scenes from a save spot at that chapter, note the ones that stall (USER_CHECKS), make spots for later chapters.

## 2026-11-25 (night 2): Debug > Save spots, --auto-continue

- **Why saves, not bug dumps (user asked):** a save loads in ~20 s through Continue, survives rebuilds and is the game's own format; a bug
  dump replays the whole session from frame 1 (25+ min, hung today) and is refused after any rebuild without `--ignore-bug-state-version`.
  Limit: saves only exist at save points (town/guild), not mid-dungeon (use dumps for that).
- **Done:** Debug window tab **Save spots**: list (data dir `save_spots/**/*.sav` + `scenarios/*/start/game.sav` next to the program),
  "Load this save", "Load it and go to the Story tab's point" (chapter/scene chosen there), "Save the running game as a spot"
  (copy of the current save named `chN.S-mapM-<time>`). Loading starts the program again on a COPY (`<data>/spot_run/game.sav`, the spot is
  never written) with `--auto-continue` (new flag: A every 40 frames from frame 1000 until ground mode) and `--story-point SPEC`.
- **Evidence:** `--save-file <copy of eos-town> --auto-continue --story-point 11` headless: ground mode at frame 1284, `story jump: frame 1318
  Start (EVENT_M10_01) (at Continue)`; UI shot `work/story/ui2/shots/spotlist.png` lists the six scenario saves.
- **Broken / open:** the Load buttons themselves (process restart from the UI) were not clicked in a run, only their command line;
  "all cutscenes on demand" is NOT done: single scenes (`LEVEL/SCENE`, 518) are only on the command line (`--acting-at-frame F LEVEL/SCENE`) and
  stay black after the first lines (fade never lifted); the Story tab only has chapter routines (201). Spots for later chapters do not
  exist yet (make them from the running game once there).
- **Next:** (1) fix the black fade for scenes started from free walking, (2) a LEVEL/SCENE browser in Debug > Story (list from the ROM's
  SCRIPT folders), (3) make spots for later chapters by jumping and saving.

## 2026-11-25 (night): full chapter select + Debug window cleaned up

- **Done:**
  - F1 > Debug is now three tabs (was five): **Story** (first), **Rendering**, **Native parts** (the old Game windows + HUD + World tabs
    merged, with sections: Game windows / Scenes and menus / Dungeon HUD / World). Rendering has sections too (Compare with the
    original / Native rendering master switches / All parts at once). Help texts point to "Native parts". No test referenced the
    old tabs. Redundancy check: no setting is bound twice in the settings window; Debug "View" is a preset over Video's Aspect
    ratio + layout (kept, documented); the Interface sizes depend on the Debug "Native dungeon HUD" switch (not a duplicate).
  - **Chapter select** (Story tab): chapter (1..27) -> scene list -> "Go to this point". Per chapter: Start (through EVENT_DIVIDE),
    Back from dungeon X, and every scene routine EVENT_Mxx_* (201 routines, requested directly with SCENARIO_MAIN = chapter.0).
    Table `game/src/story_points.txt` (260 rows, from `tools/eos_story_points.py`); specs `11`, `r9:11`, `x:EVENT_M10_03`.
    The panel shows the current chapter/map (`story_state`).
  - Evidence: ctest 30/30; UI shots `work/story/ui/shots/{story,chapters,scenes}.png` (chapter list, per-chapter scene list).
- **Broken / open:** routine rows are new and untried in the game (they skip EVENT_DIVIDE's setup, so some may need earlier state);
  chapter 1 has routines only (no Start row). Chapters 28+ (after-story) are not in the table (EVENT_DIVIDE_AFTER cases not parsed).
  Rendering/Native parts tab screenshots were not looked at.
- **Next:** try a few routine rows and Back rows from `scenarios/eos-town` (`--story-point x:EVENT_M10_03`); add chapters 28+.

## 2026-11-25 (late): story jump verified in the game (user)

- **Done:** test saves copied from the Ventoy stick (root folders `eos-*`) into `port/scenarios/` (git-ignored). `./dev game --save-file
  <ABSOLUTE path to a copy of scenarios/eos-town/start/game.sav> --story-point 11`, Continue: log `story jump: frame 1392 Chapter 11
  start (EVENT_M10_01) (at Continue)`; the user confirmed they were in chapter 11 playing normally.
- **Broken / open:** only the at-Continue path and chapter 11 are verified. The from-free-walking path (F1 > Debug > Story), the
  return-from-dungeon rows and other chapters are untested (black fade / missing state still possible). `./dev game` runs in
  `port/`: pass absolute save paths. Work files in `work/story/` (new-game bot scripts) are not needed any more.
- **Next:** try F1 > Debug > Story from the town and a few other chapters/`r` rows; note which fall back to the Crew Room.

## 2026-11-25 (story jump): go to any story point on demand (built, unit-tested; NOT yet run in the game)

- **Asked (user):** continue scripting the story; be able to go to any story point on demand for debugging.
- **Done:**
  - Found how the game routes: Continue starts EVENT_DIVIDE, which reads SCENARIO_MAIN = chapter.step (script vars +0xBC/+0xBD),
    SCENARIO_MAIN_BIT_FLAG[3] (back from a dungeon, byte +0x11C bit 3) and DUNGEON_ENTER (+0x62).
    `tools/eos_story_points.py EXPS_DIR > game/src/story_points.txt` derives 59 rows (27 chapter starts, return-from-dungeon rows)
    from the decompiled `COMMON/unionall.exps` (identifiers only). Decompile here: `./dev x` with `uv pip install skytemple-files`
    in `work/stv`, then `tools/eos_decompile_scripts.py ROM work/exps` (work/ is git-ignored; /tmp is not kept between `./dev x` runs).
  - `game/src/story_jump.{hpp,cpp}` (table, spec parser, labels), ctest `story_jump` passes (30/30 target; ran story_jump+scene_layout).
  - main.cpp `queue_story`: sets those variables and, from free walking, requests EVENT_DIVIDE (ExecuteCommon 60); at Continue's own
    EVENT_DIVIDE request only the variables are set. Entry points: `--story-point SPEC`, `--acting-at-frame F story:SPEC`,
    F1 > Debug > **Story** (choose a point, "Jump"). Specs: `9`, `9.2`, `r9` (back from its dungeon), `r9:11`.
  - Port builds (`./dev port build`).
- **Broken / open:**
  - Not run in the game: this machine had no ground-mode save, so a fresh replay (`tests/eos_opening_smoke.txt`, software renderer,
    ~62k frames, slow) was still running with `--report-at-frame 62000` into `work/story/` when I stopped. Unknown yet: whether a jump
    from free walking shows black (known from the older `common/NAME` jumps: MASTER_BRIGHT 0x8010), whether bit 3 is LSB-first,
    and whether later chapters need more state (team, items, unlocked dungeons; M07/M08/M11 fell back to the Crew Room before).
  - Steps inside a chapter (walking triggers) are not in the table; use `--acting-at-frame F common/NAME` or `LEVEL/SCENE` for those.
- **Replay result:** frame 60900 of the opening replay is inside Beach Cave B1F (dungeon), not ground mode, so its 62000 checkpoint
  cannot take a jump (needs free walking). A ground checkpoint needs the Beach Cave clear (`tests/eos_beach_cave_smoke.txt`, 45001 frames
  from a Beach Cave save) after it, then `--report-at-frame` in the Crew Room/town.
- **New-game bot (2026-11-25, evening):** `work/story/new_to_ground2.txt` (opening script to frame 59960, then A/B alternating +
  `skipfloors` every 1800 frames; no `levelup`: it opens a "forget a move" menu the presses cannot close) played New Game -> quiz ->
  Beach Cave (cleared by frame 63144) -> beach scenes -> Drenched Bluff B1F, then stuck from ~65600 to 99600 at the Koffing/Zubat
  boss fight (`skipfloors` is refused in boss fights, A/B presses do not win it). ~55 min per run (software renderer). The story jump
  never fired (no free walking reached). Reloading the 62000 bug checkpoint with `--load-bug-state` hung (0.7% CPU for an hour).
  The user's test saves (`scenarios/`) are not on this machine nor on the Ventoy stick (only an October pmd-sky/ref copy): they are on the old PC.
- **Next:** (0) copy `scenarios/` (eos-town = chapter 4.3 Crew Room) from the old PC into `port/scenarios/`, then
  `EOS_SAVE=scenarios/eos-town/start/game.sav` + `--story-point 11`; or script the Drenched Bluff fight (attack the boss with A while facing it, then
  `tests/eos_drenched_bluff_clear.txt` for the floors); then (1) get a ground-mode checkpoint as above, then from it (`--load-bug-state work/story/<report>/state.sky`) run
  `--story-point 8` and look at the frames (`--shots`); fix the black fade if it shows; (2) try every row, note which need extra
  state; (3) optionally a checkpoint-library script (replay + `--report-at-frame` per chapter) for exact states.

## 2026-11-25 (late night): opening movie still jumped with display-rate interpolation (user's settings)

- **Done:** reproduced only with `graphics.display_rate = true` (default in settings.ini; `--no-settings` turns it off, which is why
  the earlier check passed). Every 24 frames one emulated frame (1107, 1131, 1155, ...) was shown ~11 px displaced: with no 3D
  polygons `Streams::render_between` re-rendered the whole frame (`GlBetween`) from the current 2D state instead of presenting the
  emulated frame. Fix in `runtime/src/gx_stream.cpp`: no polygons in the last and the current scene -> return 0 (present the frame as is).
  Evidence: shifts between consecutive frames 1100-1112 and 1000-1400 (`--display-hz 144 --shots`) are all steady, no 13/-21 spikes;
  `./dev port test` 30/30. Test with the user's settings: put a copy of settings.ini into the container home
  (`~/.local/share/skypc-dev/home/.local/share/SkyPC/ExplorersOfSky/`) and do NOT pass `--no-settings`.
- **Broken / open:** other purely-2D scenes were not scanned for the same re-render artefact (only the movie); the Lapras/treasure
  pictures are the ones checked. The cause of the re-render showing a different 2D state (scroll latching in `GlBetween::render`) is not understood.
- **Next:** user re-check; if other 2D scenes jump, look at `GlBetween::render` (runtime) for 2D state taken at render time.

## 2026-11-25 (night): opening movie jumped up/down (automatic screen choice flipped)

- **Done:** the movie before the title menu (scripts T02A0201-0205, T02A0301-0303) is one tall picture over both DS screens; with no
  scene row the automatic choice switched the shown screen mid-pan (e.g. frames 1073-1078 showed the top/sky, 1079 on the bottom/sea),
  which looked like the picture jumping. Added rows `script=T02A02xx/T02A03xx show=bottom other=hide` to `game/src/scene_layouts.txt`.
  Evidence: frames 1000-1400 at 1-frame steps, no consecutive-frame jump (mean luma diff <= 8), Lapras pan is a steady 4 px/frame;
  `./dev port test` 30/30.
- **Broken / open:** the pan is shown on the bottom screen only (the sky part on the top screen is not shown; a true tall
  composite of both screens is the open design decision). Frames 2020-2174, 2542-2554, 2694-2706, 2860, 2994, 3054 still have large
  frame differences: not checked, probably the montage's own cuts/flashes. Not checked at 21:9/32:9 or in the user's own settings.
- **Next:** user re-check of the movie (USER_CHECKS Verify); if it still jumps, send layout + F1 bug dump.

## 2026-11-25 (evening): v0.4.0-alpha published on GitHub

- **Done:** public repo https://github.com/AiODillen/SkyPC (main = export of port `main` at 63caabd, history rewritten to
  `dillen@aio.rest`) and pre-release `v0.4.0-alpha` (tag on 76b8543) with `SkyPC-0.4.0-alpha-Linux-x64.AppImage`,
  `SkyPC-0.4.0-alpha-Windows-x64.zip`, `SHA256SUMS.txt`. `gh` is logged in as AiODillen inside the dev container
  (token in the container home, scopes repo + workflow). Workspace repo committed (89debf3).
- **Broken / open:** recomplauncher.com "Submit a Game" form not filled (owner; submit the repo, attach
  `tools/recomplauncher.json`). GitHub CI (`build.yml`, `guard.yml`) has now run for the first time on push: read the
  results in the Actions tab and fix failures. Windows still unchecked on a real PC.
- **Next:** (1) submit on recomplauncher.com; (2) check the Actions runs, then try `package-windows` (workflow_dispatch);
  (3) later pushes: `../dev x tools/publish_sync.sh <port> main <work/SkyPC-public>` then push from there.

## 2026-11-25 (later): release candidate v0.4.0-alpha built, public export checked, waiting for GitHub login

- **Done:**
  - Both packages built from `76b8543` (tag `v0.4.0-alpha`, local only, not pushed): `dist/SkyPC-0.4.0-alpha-Linux-x64.AppImage`
    (226 MB, `./dev package` + `--smoke` = SMOKE OK, `dist/smoke-linux.png` = start screen with the first-run preset dialog) and
    `dist/SkyPC-0.4.0-alpha-Windows-x64.zip` (93 MB, cross-built; setup/boot verified under Proton on the previous commit).
    `dist/SHA256SUMS.txt` written. Windows zip `SOURCE.txt` names `76b8543`.
  - `tools/package.py`: podman/docker `run` now uses `--security-opt label=disable` (Fedora/SELinux denied `/src`).
  - Dev image rebuilt: `gh` 2.105.0 and `uv` present. `../tools/publish_sync.sh` ran in the container into
    `../work/SkyPC-public` (same hash 76b8543): 274 commits, all `dillen@aio.rest`, no `hover.png` in history, guard clean
    (390 files), no secrets; only `git@git.aio.rest` (private Gitea host) appears in docs.
  - PUBLISHING.md / PACKAGING.md corrected (Linux supported by the launcher; Windows cross-build).
- **Broken / open:**
  - Not done (needs the owner): `gh auth login` in the container (not logged in), creating the public repo
    `AiODillen/SkyPC`, pushing, the pre-release with the two files + SHA256SUMS.txt, the recomplauncher.com "Submit a Game"
    form. No real Windows PC run; Windows gameplay beyond the start screen untested.
- **Next:** (1) `./dev shell` then `gh auth login`; (2) `gh repo create AiODillen/SkyPC --public` (no README), push
  `work/SkyPC-public` main + tag; (3) `gh release create v0.4.0-alpha --prerelease` with the dist files; (4) submit the repo on
  recomplauncher.com (send `tools/recomplauncher.json`); (5) decide whether to drop `git.aio.rest` mentions from docs first.

## 2026-11-25: cross-built Windows package verified under Proton (umu-run on the host)

- **Done:**
  - `./dev x python tools/package.py windows --accept-ms-license` finished: `dist/SkyPC-0.4.0-alpha-Windows-x64.zip`
    (93 MB); `scan` (no game data) and `check_no_build_paths` passed.
  - Run on the host with `umu-run` + Proton-CachyOS (prefix `~/skypc-wintest/prefix`, `portable.txt` in the package):
    1. `skypc.exe --setup-only --setup-rom <EU.nds>`: progress lines to 1.00, exit 0, bundled `clang.exe` built all 65
       game units and linked `cfie_game.dll` (so the shipped toolchain works).
    2. `skypc.exe --shots <dir> 300 900 300 --exit-after-frames 901` (no ROM argument: the program finds the built game in
       `data/game/`): exit 0, OpenGL 4.6 Mesa on the RX 7900 XTX, 4x upscale, `frame_000900.png` = the SkyPC start screen
       ("ROM ready", PLAY/SETTINGS/QUIT, Version 0.4.0-alpha).
  - Console output of the GUI exe under Proton: run it through `cmd /c run.bat` with `> out.txt 2>&1`.
- **Broken / open:**
  - Not tried: real input/gameplay beyond the start screen, sound, a real Windows machine. Under Proton "flip model
    unavailable: no WGL_NV_DX_interop" (falls back to OpenGL swap; expected, real Windows may differ).
  - Passing the ROM as a positional argument without a prior setup fails: "cannot load the game module cfie_game.dll
    (error 126)" (module is looked up next to the exe; setup puts it in `data/game/build-*`). Use `--setup-only` first.
  - GitHub repo/tag/release/submission and CI `package-windows` are still untouched.
- **Next:** (1) press PLAY through the opening on Windows or Proton (`USER_CHECKS.md` Verify, Windows item);
  (2) rebuild the dev image (`gh`), run `../tools/publish_sync.sh` in the container; (3) create the GitHub repo, tag
  `v0.4.0-alpha`, attach the zip + AppImage + `SHA256SUMS.txt`, submit on recomplauncher.com; (4) fix PUBLISHING.md
  (launcher supports Linux; Windows is built in the dev container).

## 2026-11-24 (later): Windows package cross-built on Linux in the dev container

- **Done:**
  - `cmake/windows-cross.cmake` (clang-cl + lld-link + Microsoft CRT/SDK from `xwin`) and `tools/package.py windows` now
    work on Linux: `./dev x python tools/package.py windows --accept-ms-license`. xwin (pinned 0.10.0, SHA-256) unpacks
    the CRT/SDK into `build/pkgcache/xwin-sdk` (gitignored; the flag records acceptance of Microsoft's licence terms).
    The repo is bind-mounted at `/tmp/skypc` in a private mount namespace (`unshare -rm`) so no builder path lands in the PDB.
  - Evidence: configure + full build of `skypc.exe` (763 steps) succeeded; `file` = PE32+ x86-64 GUI, `llvm-readobj`
    Machine AMD64, subsystem WINDOWS_GUI; the exe holds no builder path. Unit tests are skipped in a cross build
    (they run Windows programs).
  - `container/dev.Containerfile` (workspace): `gh` 2.105.0 pinned by SHA-256 (image not rebuilt yet; `uv` was already there).
- **Broken / open:**
  - The full `package.py windows` run (LLVM Windows archive download, bundling, game-data scan, zip) had not finished when
    this was written: not verified end to end. A symlink as neutral path does NOT hide paths (compiler/linker use the
    physical cwd); only the bind mount does. `skypc.exe` has never been run on Windows (no Wine here).
  - `check_no_build_paths` result for the final stage dir is not yet seen. CI `package-windows` job is still unrun.
- **Next:** (1) read `dist/` output of the run (`dist/SkyPC-0.4.0-alpha-Windows-x64.zip`) and fix what `scan`/`check_no_build_paths`
  report; (2) run the exe on a real Windows PC (`USER_CHECKS.md` Verify); (3) rebuild the dev image for `gh`, then
  `../tools/publish_sync.sh` in the container; (4) PUBLISHING.md: launcher supports Linux, Windows can be built here.

## 2026-11-24: publishing check, Windows package job in CI

- **Done:**
  - New workspace machine set up (`../dev bootstrap`; EU dump in `../roms/`, SHA1 c838a5ad; `../dev rom eu` prints OK).
    Two bugs in `../dev` fixed (silent exit without a ROM; `bootstrap` called `./dev` after `cd`).
  - Publishing review against `docs/PUBLISHING.md`: manifest, package script, names, licence docs are in place.
    RecompLauncher also supports Linux now (PUBLISHING.md still says Windows-only: not yet corrected).
  - `.github/workflows/build.yml`: new manual job `package-windows` (workflow_dispatch only, windows-2022) runs
    `python tools/package.py windows` and uploads `dist/SkyPC-*-Windows-x64.zip` as an artifact. Not a release workflow:
    releases stay by hand. YAML parses; the job has **not run**.
- **Broken / open:**
  - Windows build never built since the fork (package.py exits on non-Windows); expect fixes on first CI run
    (LLVM download, `subst` neutral drive, MSVC-only code).
  - Public GitHub repo, tag `v0.4.0-alpha`, release upload and the "Submit a Game" form are not done. `uv` (needed by
    `../tools/publish_sync.sh`) and `gh` are not installed on this machine; `~/dev/personal/SkyPC-public` does not exist.
  - Not run this session: Linux `../dev package --smoke <ROM>`, `../dev port build|test`.
- **Next:** (1) `../dev package --smoke roms/<EU>.nds` and look at `dist/smoke-linux.png`; (2) install `uv`, dry-run
  `../tools/publish_sync.sh` into a temp dir; (3) create the GitHub repo, push, run `package-windows` from the Actions
  tab and fix what fails; (4) check recomplauncher.com "Submit a Game" requirements, correct PUBLISHING.md.

## 2026-11-19 (afternoon): repo on Gitea, history cleaned, package.py for the workspace dev container

- **Done:**
  - The port has a remote now: `git@git.aio.rest:dillen/skypc-port.git` (public, remote name `gitea`), all 8 branches pushed.
    Before: HEAD was detached with 163 commits on no branch; `main` was fast-forwarded to it.
  - History rewritten on every branch (git-filter-repo, same mailmap as `../tools/publish_sync.sh`): all commits are
    `ndillenberger <dillen@aio.rest>`, `hover.png` (game title art) is gone from all history. `publish` now has the same
    hashes as the `~/dev/personal/SkyPC-public` export. Raw pre-rewrite bundle: `~/skypc-backup/port-raw-20261119.bundle`.
    `user.email` is set in this repo's config. `tools/check_no_game_data.py`: 388 files clean.
  - `tools/package.py`: `SKYPC_ENGINE=podman|docker` (default docker) and `linux --prepare-only` (only builds the
    `skypc-linux-build` image). The SkyPC workspace dev container (`../dev`, `../container/dev.Containerfile`) is built FROM
    that image, so dev builds use the release LLVM 22.
  - `main` did not build with the release compiler (LLVM 22): the two clang fixes lived only on `publish`. Cherry-picked
    onto main: `1799ccc` (narrowing in `team_overlay.cpp` / `native_ui_bridge.cpp`, no C++20 module scan) and `f7e2f63`
    (`-fno-vectorize` for clang >= 22). Host dev builds use gcc (`/usr/bin/c++`), which only warns, so nobody saw it.
  - In the dev container (`SKYPC_PORT_BUILD=build-ctr ../dev port build|test|smoke`, Docker, LLVM 22.1.8): full build
    944/944; `ctest` **31/31** passed (offscreen); smoke 3000 frames OK, `work/smoke/frame_003000.png` = opening cutscene
    (Grovyle/Dusknoir/Sableye) correct; Mesa radeonsi on the real GPU via `/dev/dri`. `../dev game` opens a real window
    with `SDL_VIDEO_DRIVER=wayland` and `x11` (300 frames each, exit 0).
  - `../dev package` (Docker): AppImage `dist/SkyPC-0.3.1-alpha-x86_64.AppImage` 226 MB; `--smoke` = SMOKE OK
    (`dist/smoke-linux.png`: start screen, "ROM ready"). Podman runs the game window on Wayland as well.
- **Broken / open:**
  - (done: user confirmed sound + window from `./dev game` under Podman, 2026-11-19)
  - (done 2026-11-19 evening, user: "just merge them in") `publish` merged into `main`; `main` is the one line now
    (package.py output ownership, RecompLauncher, rebrand, media guard). Conflicts only in the three docs (both sides
    kept). Container: build OK, ctest 31/31, smoke 3000 frames (opening cutscene), guard 389 files clean.
    `../tools/publish_sync.sh` now exports `main` by default.
- **Next:** port work continues as in the section below; build/run through `../dev port build|test|smoke` / `../dev game`
  once the container checks pass (workspace `DEVENV.md`).

## 2026-11-19 (night): DS comparison window (original DS game next to the single screen, in lockstep)

- **Asked (user):** a debug view: one window the DS version, the other our single-screen version (chosen: a second game process
  in lockstep, since the aspect changes guest code and one game cannot be both).
- **Done:**
  - F1 > Debug > Rendering > "DS comparison window" (toggle), `--ds-compare`, `--ds-compare-at-frame N`. The leader writes a
    checkpoint (bug-dump format) to `<data>/compare/` and starts `skypc ROM --load-bug-state .../state.sky --follow-input
    --window-size 1024x384`; the follower replays to that frame unseen, then gets every frame's input over its stdin
    (`game/src/ds_compare.*`). Follower: DS view, original rendering, muted, read-only save, no settings written.
  - Fix found on the way: a library switches LC_NUMERIC (de_DE here) mid-run, so `%f` text broke; the pipe sends float bits and
    input_script's `analog` lines use to_chars/from_chars (was a latent bug-dump replay drift for stick input).
- **Evidence:** Beach Cave save, leader 16:9 single, window opened at frame 3600, walking 9000-9900, 10200 frames: follower
  "caught up at frame 3600, following", both exit 0, 20 + 20 shots `/tmp/dsc/lead`, `/tmp/dsc/ds`; side by side
  `/tmp/dsc/cmp_frame_009300.png` / `009900.png`: same room, same team positions. ctest input_script/settings/input pass
  (input_script fails 6 checks under de_DE without the fix).
- **Broken / open:** not yet tried on the real desktop by the user (USER_CHECKS Verify). Emulation-setting changes after opening
  are not forwarded. Drift where wide-only guest code differs is possible and not yet measured over a long session.
- **Next:** user check; then back to the special-episode survey (previous entry's Next).

## 2026-11-19 (later): every main-story routine surveyed; 25 more scene rows; show=top gives way to a blank top

- **Done:**
  - The remaining 154 story routines (EVENT_M03_* .. EVENT_M26_*, all that play scenes; list `/tmp/story/list2.txt`) ran with
    `tools/eos_story_survey.sh` (6 in parallel, muted, offscreen, ~70 min, all exit 0): 34 new two-screen scene keys. The decompiled
    scripts (`tools/eos_decompile_scripts.py`) tag each with its top-screen use (`back2_SetMode` 3 world map, 4 picture, 5 close-up).
  - 25 rows in `game/src/scene_layouts.txt` (block "All later routines"). Rule: show=top only when the bottom has no actors (world
    map / picture / close-up over talk on black or a bare wall); a picture the team looks at while standing below stays bottom.
  - `Presenter::layout` (video.cpp): a forced **top** screen gives way to the bottom while the top is blank and the bottom is not
    (the black probe now also runs for show=top). Found on EVENT_M19_10: M19B1001 lasts ~15000 frames, Dialga is on top for ~170;
    the old forced top hid the whole scene (actors and talk below, top black).
- **Evidence:** sheets `/tmp/story/sheets2/sheet00..04.png` + strips `strip_*.png`, index `/tmp/story/sheets2/index.txt`; real
  layout 16:9 native on (`/tmp/story/verify/`): M08A1002 world map with Piplup's talk, M09A0606 waterfall pool below, M19B1001 the
  cave scene below then the Dialga picture on top (`m19v.png`, trace "layout: top screen is in use"). ctest 29/29 offscreen
  (without background_audio/ui_smoke).
- **Broken / open:** undecided (user): M10A1209/M10A1211 (crystal spire, one tall picture), QUIZ01 (sentry-duty footprint quiz:
  footprint on top, choices below: needs both screens), plus M17A0101/M17A0102/M19A0101, M26A0606 from before. Only mid-fade frames
  seen: M20A0307, M24A0201 (automatic). show=bottom has no such fallback on purpose (a blank bottom during fades would flash the
  Controls chart on top).
- **Next:** special episodes (common routines EVENT_S*/N*, same tool); then the user's verify list. Day care / job boards stay
  postponed.

## 2026-11-19: later chapters surveyed (story routines started from the town save); scene layout rows M04-M26

- **Asked (user):** continue the native work (agent runs muted, in the background); then (user choice) script the story to reach
  later chapters instead of waiting for a save.
- **State found:** every open native item needed later-story content. Newest test save `scenarios/eos-town` = SCENARIO_MAIN 4.3
  (Crew Room after Drenched Bluff); the user's `c2sp.sav` has no adventure (top menu: New Game only).
- **Done:**
  - `--acting-at-frame F common/NAME` (main.cpp `queue_acting`): the story routine NAME (ov11 common-routine table EU 0x0231D208,
    701 names: EVENT_M04_01 .. EVENT_M26_01_08, S*/N* special episodes, ...) replaces Continue's EVENT_DIVIDE (common/60) request,
    so the game plays that chapter step's own scene chain (maps, actors, top screen, story variables). `LEVEL/SCENE[/N]` queues
    one scene (ExecuteActing) during free walking (only its first lines show, then black).
  - `tools/eos_story_survey.sh ROUTINE OUT`: one routine with the screen survey, A presses and dungeon cheats.
  - Survey of the first routine of every chapter M04..M26 (23 runs x 45001 frames): 51 two-screen scene keys reviewed; 22 rows in
    `game/src/scene_layouts.txt` ("Later chapters"): walking types 4/5 bottom+hide, type 9 bottom; top for the sentry-duty grate,
    world maps, wanted poster, a close-up; bottom for guild front / cliff / Temporal Tower scenes (docs/SCREEN_SURVEY_RESULTS.md).
  - Tileset weather (open since 2026-11-09): not a separate draw path. RenderWeather3D draws every layer type with the same 3 x 3
    loop (`eos_weather_columns` hooks it); type 9 only changes the scroll update (sine wobble, NA 0x02338BBC). Covered.
- **Evidence:** traces `/tmp/story/EVENT_*/run.log` (chapter 5.1 .. 27.0 reached), sheets `/tmp/story/sheets/sheet00..06.png`;
  real layout 16:9 native on: M04A0103 bottom with talk, M04A0106 grate (4:3) with Loudred's talk over it, M05A0202 world map with
  Chatot's talk (`/tmp/story/verify.png`, `verify2.png`). ctest 29/29 offscreen (without background_audio/ui_smoke).
- **Broken / open:** a routine's chain stops at the first walking pause (the player must walk to the next trigger), so later
  scenes of each chapter are not surveyed yet (start the next routine by name). M07/M08/M11 fell back to the Crew Room (need earlier
  story flags). Undecided (user): M17A0101/M17A0102/M19A0101 (one tall picture over both screens), M26A0606 (map 412).
  Single-scene jumps stay black after the first lines (the walking fade is never lifted; MASTER_BRIGHT 0x8010).
- **Next:** survey the remaining routines of each chapter (`tools/eos_story_survey.sh EVENT_M05_03 /tmp/story/EVENT_M05_03`, ...,
  list in HANDOFF "Scene jump"), review the sheets, add rows; then special episodes (EVENT_S*). Day care / job boards stay postponed.

## 2026-11-09: 3D weather (fog, sandstorm) across the whole wide dungeon picture

- **Asked (user):** continue the native work; is all of it done? Not yet: this session took the dungeon weather gap (roadmap
  "Dungeon wide view ... [ ] weather"; USER_CHECKS agent bug "tint stops near x=608 of 640").
- **Cause:** RenderWeather3D (EU ov29 0x02339694, US 0x02338AC4) draws each of two layers as a 3 x 3 grid of 128 x 128 tiles
  (render_3d_element_64 at layer + col * 0x40 + row * 0xC0) at x = col * 128 + scroll, scroll -128..0: 384 px from the scroll,
  so a wide picture's sides were covered on one side by up to 128 px and on the other by what was left (21:9: 96 left, 33 right).
- **Done:** `eos_weather_columns` (cfie_hooks.cpp), point hook EU 0x02339750 (after each row's column loop: sl = row, r9 = y,
  r4 = scroll x 24.8): more columns left and right, from the row's first tile moved across (Render3dElement64 copies it into
  RENDER_3D's queue), as far as the darkness reaches (same width rule as `eos_dungeon_darkness`). Only with 3D sides on
  (`ffcc_wide_3d_sides`). Behaviours key `weather` (old dumps replay without it). Queue use at the weather draw: at most 18/128 (32:9).
- **Evidence:** `python3 tests/eos_native_weather_smoke.py /tmp/wg`: PASS (9800 frames, original vs native world exact, 9 PNGs
  identical). Shots `/tmp/wx/supported/{6000-fog,6600-sandstorm}.png` (21:9) and a 32:9 copy of the fixture (`/tmp/wx32/supported/`):
  tint/streaks to both picture edges, no seam/double tint; centre pixels and clear/rain frames unchanged vs before
  (`/tmp/w3merge/weather/supported/`). ctest 29/29 offscreen (without background_audio/ui_smoke). Dump 45460 memory/clock MATCH.
- **Open:** tileset weather (floors with their own 3D weather, layer type 9 = the sine wobble path) not seen yet: needs a later
  dungeon save. Native work still left: W3 transition gate's 325 frames (parked as a bug), later-chapter scene layout rows, day
  care / job boards (postponed by the user): all three need later saves or are parked.
- **Next:** user look check (USER_CHECKS Verify, weather line); a later-story save to cover tileset-weather floors and the
  later-chapter scene layouts (`EOS_SCREEN_SURVEY`).

## 2026-11-07 (night 8): user retest: talk box page turn, 4:3 guild/bed, beach entrance and bubbles

- **Asked (user, retesting):** (1) talk boxes show a different text for a frame or so after advancing (prominent after the aura
  check); (2) beach scene (Piplup goes down from the guild, Koffing/Zubat follow), wide: Piplup does not walk in from off screen,
  the Krabby bubbles appear inside the picture at the right (spawn moves with the camera) and vanish too early at the left (21:9);
  (3) some scenes 4:3 with blurred bars again: the bed scene wide at first then not, the guild not wide. Also: agent game runs silent.
- **Done:**
  - **Page turn** (`game_ui.cpp`, `native_ui_model.cpp`): after A the game scrolls the finished page up out of the box row by row
    (Model::scroll) before printing the next; the rows left were re-wrapped into "may make mistakes more often..." / "And what a
    waste..." for ~10 frames. `TextPage::scrolled` (px since the last glyph); while > 0 the page as last drawn slides up by the same
    share, cut at the text area (`#native-dlg-text.scrolling`: overflow hidden + clip always). Deterministic: seen in unpaced runs.
  - **4:3 guild** (`cfie_hooks.cpp`, main.cpp): the night-6 story-picture list matched the sunset sky over the guild front (bg 339)
    and the cutaway sky (bg 341) on engine B; `still_picture` then stayed set (only that ground_bg cleared it) until ground mode
    ended. Now per engine (`still_picture[2]`, cleared by any non-picture map on that engine) and only the shown screen's engine
    counts (`shown_still_picture`). The one-screen rule (<= 11 chunks) no longer needs engine A for the same reason.
  - **Piplup's entrance:** the beach scene starts ~10 frames before the picture is wide again after the 4:3 Krabby close-ups, so the
    actor was placed at reach 0 and never parked. `entrance_reach()` = max(side_reach, reach_extra) (gated by key `reach`).
  - **Bubbles:** ground routine EU ov11 0x02315C58 (US ov11_02315278) keeps each bubble in screen coordinates and wraps at the DS
    edges (mode 1: x < -96 -> +368; modes 0/2+: x < -48 -> +340; mode 0: y < -224 -> x 280). Point hooks (hooks.txt
    0x02315D7C/DA8/DD8/DFC) move each wrap `side_reach()` further out on both sides. Behaviours key `bubbles`.
- **Evidence:** opening replay at 21:9 (`--no-settings --swap-screens --aspect 21:9 --window-size 1260x540`): page turn 18444-18458
  slides and clears, no foreign text (`/tmp/tb/v/t_*.png`; before: `/tmp/tb/u`, user settings); beach 33794-34600: Piplup parked
  from the first frame (x 1000), starts at 431 (edge 352) and walks in (`/tmp/tb/v`); bubbles wrap -197 -> 370 (before -97 -> 270).
  Beach Cave save + `eos_beach_cave_smoke.txt` + `eos_guild_checkpoint_tail.txt` at 16:9: guild front (map 198), guild floors
  (201/202/204/207) and Wigglytuff's room wide again (`/tmp/tb/bed`; before: 4:3 from 44704 on, `/tmp/tb/bed0`). ctest 29/29
  offscreen (without background_audio/ui_smoke); dump 45460 memory/clock MATCH.
- **Open:** the bed scene itself not reached by the fixture (its replay stalls at the team-name entry); same cause assumed (a night
  picture on the hidden screen), user check. Bubble modes 0/2+ not seen on screen (only mode 1 on the beach). Mode 0's
  "y > 0: x += 256" branch left as is.
- **Next:** user re-check (USER_CHECKS Verify); then back to native work.

## 2026-11-07 (night 7): map edges: black past the map, camera stops at exit sides (edge frame removed)

- **Asked (user):** no jagged edges; where a map is not large enough for the picture keep it black; at a side with a loading zone
  limit the view to the map's edge so the scene is left at the left/right picture edge.
- **Done:**
  - Presenter: past `cfie::map_edges` left/right the picture is black (straight edge). Stepped edge, dim blur, exit mosaic, the
    quarter-size blur pre-pass (`uBox`/`uBlur`/edge FBO) and `MapExit` removed; `set_map_edges(on, screen, left, right)`.
  - Camera: `eos_ground_camera_clamp`, an `after` hook on the ground cameras' update (ov11 EU 0x022EBD30; camera 0 at
    0x02389D38, x/y +0x48/+0x4C, read by the map (via 0x022EBD08) and the actors alike). Sides with a screen transition =
    live events (0x02325838 + 0x10) whose box touches x <= 8 / >= width - 8 (`map_exits`). Left exit: x >= reach, right exit:
    x <= max - reach, both and too narrow: centred; always within [0, max] (the game's range; sprites follow). Reach =
    max(view_extra, reach_extra) (native-independent). Scene map (max, GROUND_MAP id) cached by `eos_ground_camera` (engine A,
    not a picture). Behaviours key `exits`.
  - Trap found: writing the map_render's camera (`pos`, ground_bg + 0x200) moves only the map, not the actors (the old 4:3 clamp
    path only looked right where its value equalled the game's); clamp the camera table instead.
- **Evidence:** guild save + walk left (`/tmp/fx/walk.txt`): 21:9 the Crew Room's left edge stays at the picture's edge, characters
  between the beds as at 4:3, the hero leaves at the left edge into the morning assembly; 32:9 the room is narrower: black both
  sides. Dump 7893 + `tests/eos_town_kecleon_post.txt` (MATCH): Treasure Town west, the bridge at the picture's left edge, the
  team walks off it. ctest 28/28; dumps 45460, 47314 MATCH (7893 MATCHes via `tools/eos_dump_run.sh`, which sets
  `EOS_REPLAY_NEW=1` for dumps without behaviours.txt: my earlier "MISMATCH" was a plain `--load-bug-state` without it).
- **Open:** user look check; maps whose exit boxes do not reach within 8 px of the side are not detected (seen none);
  top/bottom exits unchanged (the picture never passes those).
- **Next:** user re-check (USER_CHECKS Verify).

## 2026-11-07 (night 6): user bug list fixed (text jumping, quiz flash, aura black screen, partner page, borders, Krabby, glitch frame, move cursor)

- **Asked (user):** fix the bugs they reported (USER_CHECKS "Found by the user"), all before Wigglytuff's guild. Fixtures: opening
  replay (`tests/eos_opening_smoke.txt`), Beach Cave save + `tests/eos_beach_cave_smoke.txt` + `tests/eos_guild_checkpoint_tail.txt`
  (Explorer kit ~59000-61500, bed save / tip ~65000-65700), Beach Cave save + `levelup 5` steps (forget-a-move ~10000). Runs with
  `--no-settings --swap-screens --aspect 16:9|21:9 --window-size 960x540|1260x540 --scale 1`, per-frame `--shots`, text-edge scans.
- **Done:**
  - **Text jumping** (`game_ui.cpp`): the "centred" rule checked a still-printing row's margins (equal by chance for a frame) and
    a key wait inside the text (wait 1) counted as finished. Now: rows indented (x >= 8) with no speaker are centred text; the last
    row while printing (wait != 2) only needs its start; centred text keeps the game's rows (not re-wrapped); a row's start is fixed
    when it appears (printed width via RmlUi `GetStringWidth` + unprinted part at a learnt host/DS width ratio, 0.62 at first)
    and kept when finished (a few px off centre at most); rows that appear whole are centred exactly. Evidence: left-edge scans
    of every frame 3880-6400 (intro), 17000-19400 (aura result), 59000-61500 (Explorer kit, item messages), 65000-65730 (save
    prompt, tip): only page turns change a row's start.
  - **Questionnaire flash:** `Snapshot::dialogue()` dropped a box whose journal was just cleared (6563: original keeps its empty
    box); empty boxes are drawn now, the speaker tag kept. 6550-8600 per frame: no box-less frame except where the game closes one
    box and opens the next (8186-8188, same in the original).
  - **Black screen after the aura reading:** the "Your aura has now been identified" talk box is on the top screen while the
    questionnaire row hid every top-screen window. New scene-layout value `other=talk` (only the hidden screen's talk box +
    portrait); chapter 1.0 row uses it (`scene_layouts.txt`, `rect_for(guest, talk)` in main.cpp).
  - **Waves' broken right edge** (questionnaire, partner screen): the map-edge frame was switched on by the waves' first
    non-wrapping draw and never off; a wrapping redraw of the same map_render now clears `cfie::map_edges`.
  - **Partner list last page** (one partner): `visible` (+0xC4) is that page's row count there; `advanced_rows_on_page` accepts it
    (count = (pages-1) * per + visible). Claim + model use the same function.
  - **Blocky / flickering bars beside 4:3 pictures** (storm, title card, aura result, Explorer kit): the bar fill was a 64x48
    copy sampled with plain bilinear (aliased, blocky). Shader `uSoft`: the shrink averages each pixel's whole footprint, the
    stretch is a tent filter over 1.6 texels.
  - **Krabby close-ups (bg 334/335) black bar + mirrored Krabby at 21:9:** single story pictures (BMA V.., <= 13 chunks) are 4:3
    still pictures now: `tools/picture_sheets.py --write-pictures game/src/story_pictures.inc` (85 ids), behaviours key `pictures`.
  - **Glitch frame after a 4:3 picture** (33799, 34831, 35851: beach after the Krabby/sea pictures): (1) the map window was drawn
    for the old 4:3 width, stale tiles at the sides: `cfie::reach_extra` (the width ignoring a still picture) is used for the
    window too (key `reach`); (2) the fade stretch `ffcc_wide_3d_sides` followed the renderer's width a tick late: now the wanted
    width; (3) the first frame after a width change has 3D set up for the old width: `show_frame` holds it (previous picture stays;
    `EOS_HOLD_TRACE=1`). Scan 33790-36100 at 21:9: no bright-side/dark-centre frame.
  - **Forget-a-move list without cursor:** that list has no list input (count 0); the row comes from the window's input cursor
    context (kind 1 choosing, 2 under the submenu, screen y). Tackle -> Leer -> Quick Attack follows Down presses.
  - Testing aid: `--dump-ram-at-frame F FILE` also writes `FILE.io` (both engines' display registers, latched BG scroll).
- **Evidence:** ctest 28/28 offscreen (without background_audio/ui_smoke/bug_report); dumps 45460, 47314 MATCH; screenshots
  `/tmp/fx/` (ephemeral).
- **Open:** Krabby bubbles "not starting offscreen" at 21:9 not reproduced (USER_CHECKS); 21:9 room edge look needs the user's
  word (the stepped edge is the 2026-11-05 design); dump 7893 MISMATCH also before these changes (not looked at).
- **Next:** user re-check (USER_CHECKS Verify); then back to native work / later-chapter scene rows.

## 2026-11-07 (night 5): drag-to-place dungeon HUD (Arrange dungeon HUD); top-screen Controls charts stay hidden (user)

- **Asked (user):** continue the native work. Survey of the windows left original on the second screen (opening replay,
  `EOS_UI_CLAIM_TRACE=1`, `scr=1`): only the game's **Controls charts** (name-entry TextBox 0x0202FD50 28x20 at 19702/43296/52313,
  dungeon chart, chart window 0x02030204 at 3506). **User decision:** never show key/button charts; both screens are only shown or
  combined for atmospheric or map content (GOALS.md). So nothing to convert there. Dungeon HUD: user chose **drag to place**.
- **Done:**
  - `overlay::layout` takes `cards_at` / `map_at` (fractions of the free room in the HUD area, 0 = left/top edge, 1 = right/bottom;
    negative = the automatic column). Map and floor tab move as one group (`Layout::map_group`, tab right-aligned in the right
    half: `floor_right`). A placed panel keeps the column's size at 100% (moving never resizes) but may grow to 30% of the window;
    placed panels only need to fit the height alone. `overlay::position_of` converts a box back. ctest `overlay_layout`:
    `check_placed` over all sizes/aspects + a 200% growth case.
  - Settings `display.hud_cards_at` / `display.hud_map_at` (`auto` or `x,y` in thousandths; ctest `settings`).
  - `ui/hud_arrange.{hpp,cpp}`: Settings > Interface > **Arrange dungeon HUD** (`#hud-arrange`). Outlines over the live HUD
    (placeholders outside a dungeon: 4 cards + map); drag a panel to move, its corner (`#hud-arrange-cards-grip`) or the wheel to
    resize; arrows/D-pad move, +/- or L/R resize, Tab/A other panel, R = both back to the column at 100%, Esc/B done (saves, back to
    Settings). Help bar picks a free band (top / bottom / middle). While open (`ui::hud_arranging()`) the HUD shows over the
    interface and is not hidden under game windows.
  - UI scripts: `move:X,Y` (absolute pointer move, for drags).
- **Evidence:** `tests/eos_hud_arrange_ui.txt` (Beach Cave save, 1280x720): settings.ini gets `hud_cards_at = 0,0`,
  `hud_map_at = 1000,1000`, `team_size = 200`; shots `/tmp/ha/run/ui/arrange{0,1,2}.png`, `back.png` (Settings shows 200%),
  `game.png` (cards top left 200%, map bottom right with its tab). Same settings at 2560x720 and 1024x768 keep the edges; keyboard
  path (Tab, Up x3, Left, =) moves/grows the map; R resets (`/tmp/ha/sizes.png`). ctest 31/31 offscreen (background_audio alone).
- **Open:** user look/feel check (USER_CHECKS); the floor tab's size follows the card size (as before), so at 200% cards the tab
  is wider than a 100% map; positions are per window shape-independent fractions, not per-aspect presets.
- **Next:** later-chapter scene rows (needs saves past chapter 3: ask the user for a dump), or the parked bug list once the user
  lifts the native-first rule. Remaining native roadmap items are user decisions (per-menu layout presets, GOALS P2).

## 2026-11-07 (night 4): gamepad-only play - the aura reading by holding A (touch actions)

- **Asked (user):** next. Taken: GOALS P1 "Gamepad-only play (touch actions mapped to buttons)".
- **Found:** the aura reading (questionnaire, chapter 1.0, map 316: "press your fingertip gently on the Bow") is touch-only:
  holding A for 4000 frames does nothing (`/tmp/cml/opa.png`). Every other step of the game seen so far (menus, name entry,
  partner list, dungeon, shops) works with buttons, so this was the one place a gamepad player needed the stick-stylus.
- **Done:** touch actions (main.cpp `kTouchActions` + `touch_action`, after `script_input`, before the recorder): while the scene
  matches (chapter/step/map from the scene key), holding A also touches the spot (bow: DS 128,96) like a stylus; recorded as touch,
  so replays repeat it. A hint toast once a session ("Hold A to press the bow (or touch it).", 8 s). Live input only; scripts
  keep their recorded input unless `EOS_TOUCH_ACTIONS=1`. New touch-only spots: add a row to `kTouchActions`.
- **Evidence:** opening replay with `12800 press A 4000` instead of the touch, `EOS_TOUCH_ACTIONS=1`: the bow glows (13000), the
  reading completes, coloured bow (17000) and the result text follow (`/tmp/cml/opa2.png`, `opa3.png`). ctest 31/31.
- **Open:** later-story touch-only spots not surveyed (none known); keyboard/gamepad on real hardware still a user check.
- **Next:** later-chapter scene rows (needs saves past chapter 3) or the parked bug list (USER_CHECKS) once the user lifts the
  native-first rule.

## 2026-11-07 (night 3): clearer / larger text options (Smooth game text, talk box size)

- **Asked (user):** next. Taken: GOALS P1 "Larger / clearer text and menus option" (no user decision needed beyond the goal).
- **Done:** Settings > Interface:
  - **Game text: Pixel / Smooth** (`interface.game_font`): Smooth = Alegreya Sans (already bundled, OFL, LICENSING.md) for every
    native game window (body class `smooth`, native_ui.rcss) and the dungeon team cards/floor (overlay.rcss `.smooth`). Rich panels
    keep the game's run positions; columns (team info Belly/Money) stay aligned at 1280x720.
  - **Talk box size 100-150%** (`interface.talk_size`): the native talk box (and portrait cut-in) grows, text re-wrapped; pages
    unchanged. A menu over a bottom talk box (questionnaire answers, Yes/No) is moved up to end above it (main.cpp, after the
    dialogue placement).
  - Menus/lists are not enlarged by the option: they draw the game's fixed layout (menu columns already size them to the window).
- **Evidence:** `/tmp/cml/smooth.png` (smooth + 130%: dungeon root/bag/team, questionnaire, partner list), `/tmp/cml/talk150.png`
  (150%: Yes/No, answers, Male/Female above the box, title help). ctest 31/31 offscreen.
- **Open:** user look check; frameless narration keeps its DS-size text (only the font changes); HUD card text size is the
  existing "Team cards and text size".
- **Next:** later-chapter scene rows (needs saves past chapter 3), or gamepad-only play (touch actions on buttons; GOALS P1).

## 2026-11-07 (late night 2): custom menu layout - open menus spread in columns over the whole window

- **Asked (user):** next on the native port. Taken: HANDOFF roadmap "Custom menu layouts". User decision (2026-11-07, asked with
  mockups): **columns across the width** - menus at the left, the list in the middle, description/info boxes at the right, picture
  dimmed behind (not a side panel, not just bigger DS spots).
- **Done:** `game/src/menu_layout.{hpp,cpp}` (pure geometry, ctest `menu_layout`) + the pass at the end of `place_native_ui`
  (main.cpp). Columns: Menu = menu() (simple/parent menus, submenus), List = bag list, moves, collection (shops/storage), rich
  menu (team list), advanced (partner list, IQ), Info = textboxes (descriptions, area name, rank, money, dungeon team info). Each
  window keeps its DS proportions; one scale for all, from a reference set (menu 96 + list 144 + box 144 DS px) and fixed anchors
  (menus at the left edge, list after the menu slot, boxes right-aligned, fixed top), so a window appearing a frame later never moves
  the others (trace: scale 3.04 constant through root menu -> bag -> item submenu -> team -> member submenu at 1280x720). Packed
  fallback only for oversized sets (never larger). Area at most 2:1 of the height (32:9 stays central). Dim backdrop
  (`#native-backdrop`, pointer-events none). Not used: a lone menu (title New Game, Yes/No prompts), a talk box unless a list is
  open (shop: columns end above it), a talk box at the top, frameless narration, the name-entry keyboard, the battle log, or where
  the scale would drop below 0.7x the picture's / 2 px per DS px (a 4:3 picture, e.g. Continue screen: game's places). Boxes
  left over for a few frames after a columns menu closes stay in columns (`menu_columns_`). F1 > Debug > Game windows "Menu columns"
  (`debug.native.menu_columns`), `EOS_NO_MENU_COLUMNS=1`, `EOS_MENU_COLUMNS_TRACE=1` (decision + windows per change).
- **Fixed on the way:** short bag lists (dungeon "One-item inventory") drew tiny text (row height = box height / 11); now from the
  DS scale (12.4 DS px a row, at most what the box holds). The 8-row ground bag is unchanged.
- **Evidence:** Crew Room bag (`tests/eos_native_ui_bag_pages.sh`, `/tmp/cml/bag5`), Beach Cave X menu/bag/submenu/team
  (`/tmp/cml/dun2.txt` + apples poked into BAG_ITEMS at 5500, `/tmp/cml/dun7`), 21:9 and 32:9 (`/tmp/cml/wide.png`), Kecleon shop
  (dump 7893 + `tests/eos_town_kecleon_post.txt`, `/tmp/cml/kec.png`, MATCH), opening to 25000 (title, questionnaire, partner list,
  name entry unchanged or as intended, `/tmp/cml/op1.png`, `op2.png`). Columns on vs `EOS_NO_MENU_COLUMNS=1`: 7300/7300 state
  hashes equal. ctest 31/31 offscreen (incl. native_presentation_report, bug_report).
- **Open:** look not checked by the user (USER_CHECKS); a menu column wider than 96 DS px or a list wider than 144 packs instead
  (scale may change between submenus there); day care / job boards / later shops not seen; HUD cards hide under the menu column at
  21:9 (existing under_window rule); Settings > Interface has no switch (only F1 > Debug).
- **Next:** user look check; then dungeon HUD/minimap placement (rest of the same roadmap line) or later-chapter scene rows.

## 2026-11-07 (late night): all native rendering on by default; vanilla only in F1 > Debug

- **Asked (user):** "we want all native renderings to be on by default. vanilla is for debugging only".
- **Done:** `native_world` defaults to Supported too (native UI since `d5bbe0d`, HUD and every F1 > Debug part already on). The
  Native game menus / Native world / Native dungeon HUD rows left Settings > Interface (HUD sizes stay); F1 > Debug > Rendering
  keeps them with debugging help texts, plus the per-class/layer tabs and F4. Smokes that need the original now say so:
  `eos_world_supported_smoke.sh`, `eos_native_sprites_smoke.sh`, `eos_native_off_regression.py`; `eos_hud_settings_ui.txt` no
  longer toggles the HUD in Settings. Existing settings.ini values are kept (the user's own file already has both Supported).
- **Evidence:** ctest 26/26 + bug_report; `tests/eos_world_supported_smoke.sh /tmp/wss` PASS (6400 identical hashes); fresh
  `--no-settings` Crew Room run at 2560x720: native world substituted (125 SUBSTITUTE lines), 32:9 picture `/tmp/defw/s.png`.
- **Open:** native_presentation_report ctest not re-run; parked transition-gate centre differences now affect the default.
- **Next:** custom menu layouts (HANDOFF roadmap) or later-chapter scene rows (survey on new saves).

## 2026-11-07 (night): native game windows on by default (still switchable)

- **Asked (user):** next = native UI on by default, "but keep them togglable".
- **Done:** `Settings::native_ui` defaults to Supported (settings.hpp); Settings > Interface "Native game menus" (no longer
  "experimental") keeps Off / Shadow / Supported, F1 > Debug > Game windows keeps each class and the scene layouts; F4 still shows
  the original. Existing settings.ini files keep their saved value; bug dumps replay their recorded settings. Native world stays
  off by default. `tests/eos_native_off_regression.py` now passes `interface.native_ui=off`.
- **Evidence:** fresh `--no-settings` opening run without any native flag: native top menu/help box (3700) and "Where..." over the
  sea (25450), `/tmp/defgrid.png`. ctest 26/26 (test_settings checks the new default).
- **Registration rows verified:** survey2's replay (Beach Cave save -> guild hall, 72601 frames, top preferred), table on/off: state
  identical; on shows Diglett's footprint talk, guild front with the team, the team-name keyboard and the guild hall, off shows
  the vine wall, an empty sunset sky and Controls charts (`/tmp/reggrid.png`).
- **Open:** bug_report / native_presentation_report ctests not re-run (they set their settings explicitly).
- **Next:** native world default (user decision; parked centre differences in the transition gate) or custom menu layouts.

## 2026-11-07 (evening): scene layouts for walking, talking, dungeons and guild registration; Codex tasks finished by hand

- **Asked (user):** finish the two Codex tasks stopped by the usage limit myself.
- **Done (survey2 rows, reviewed and generalised):** `script=` takes a trailing `*` (prefix). New rows: `request/3/*` (walking),
  `request/8/*` (talking while walking), `UM02` (guild hall), `ovl=29` (every dungeon floor), M02A0104/0105/0110 (guild
  registration, team-name keyboard); the per-map `request/3/211` row is replaced. Survey of the later fixtures (/tmp/survey2/runs):
  with the bottom screen preferred every scene was already right (top = Controls chart / help box / sky); the rows fix the
  top-preferred case.
- **Evidence:** top screen preferred, 1280x720, native UI supported, table on vs off (`/tmp/sv/run.sh`, `/tmp/svgrid.png`): Crew Room
  6001 frames, town save 12202, Drenched Bluff 12001: state hashes identical; on = the game, off = only the Controls chart.
  ctest scene_layout passes (wildcard cases).
- **Broken / open:** survey2's bug-dump runs failed (exit 2, not looked into); registration rows (M02A01xx, UM02) still being checked
  with survey2's 72600-frame replay.
- **Transition gate rework merged (`wt/w3gate`, Codex design, run by hand):** state exact on 45000 frames, whole pictures exact on
  all 24834 frames with equal spans (dungeons, 4:3 ground), native ground substitution witnessed; **FAIL** on 325 ground frames
  whose common DS centre differs (two fades + three scene-change frames; parked in USER_CHECKS, details in
  NATIVE_PRESENTATION_ROLLOUT.md).
- **Next:** registration rows check (`/tmp/sv/run.sh registration ...`); then W3 rollout defaults (user decision; the gate's
  centre differences are parked) or custom menu layouts.

## 2026-11-07 (later): scene layouts for two-screen scenes (table + survey + opening rows); Codex port workers

- **Asked (user):** continue the native work, Codex subagents allowed. Taken: the two-screen scene plan (USER_CHECKS bottom,
  steps a-d) myself + Codex; the unmerged `w3-rollout` gates (weather/darkness/effect census) and a later-fixture survey by Codex.
- **Done:**
  - Table `game/src/scene_layouts.txt` (compiled in; user file `scene_layouts.txt` next to settings.ini replaces it): rows of
    `chapter= map= enter= ovl= script=` -> `show=top|bottom|auto other=overlay|hide`. `Presenter::set_forced_main` fixes the shown
    screen (no inset); `place_native_ui` puts the hidden screen's native windows on the shown view (talk boxes at its bottom/top).
    F1 > Debug > Game windows > Scene layouts; `EOS_SCENE_TRACE=1`, `EOS_NO_SCENE_LAYOUTS=1`. Presentation only.
  - Survey (Codex, `62fbc2a`): `EOS_SCREEN_SURVEY=FILE` + `_SHOTS=DIR`, `tools/screen_survey.py`; 81 scene keys over the opening,
    Beach Cave clear and Crew Room (docs/SCREEN_SURVEY_RESULTS.md); passive (6000/6000 hashes equal).
  - Opening rows (12): top menu, questionnaire (SCENARIO_MAIN 1.0), aura reading/result (maps 316/317: their talk boxes are on the
    top screen), beach wake-up, guild front, Krabby cutaways, sunset beach (map 12), Crew Room.
- **Evidence:** opening replay 51001 frames at 1280x720, native UI supported, bottom preferred: state hashes identical table on/off;
  `/tmp/sc4grid.png` (on|off pairs): aura instructions over the bow (8900, 12000), "a stately silver!" (17300), "Where..." (25450)
  only with the table; other scenes unchanged. ctest scene_layout/layout/settings pass.
- **W3 gates merged (Codex, `wt/w3merge`; supersedes branch `w3-rollout`, not merged itself):** `EOS_EFFECT_CENSUS=FILE`,
  `EOS_HASH_REFERENCE=<hashes.txt>`, `sprites USE` witness (`EOS_SPRITE_TRACE`), `tests/eos_native_weather_smoke.py` (9800 exact
  hashes off vs supported world, 9 PNG pairs, eight weathers inspected), `tests/eos_native_off_regression.py` (now
  `EOS_BEHAVIOURS_FROM`; 9000 frames exact vs `df49752` at 4:3, full run not done), renderer-swap redraw (runtime.cpp), and keyed
  behaviour `screens N`: ground art at most 11 chunks wide on engine A stays 4:3 (aura result / storm cliff now plain 4:3 with bars,
  `/tmp/sc5grid.png`; state differs from before only in the questionnaire, frames 3866-20698). ctest 26/26 after the merge.
  Transition gate: 45000 frames, 0 state differences; **its exact-picture rule is outdated for ground** (native wide ground draws past
  the original's reach since 2026-11-05: 18844 ground frames differ by design, dungeon frames equal); frame 43945 still differs.
- **Open:** transition gate should compare pictures only where native world does not widen (dungeon) or compare state + substitution
  in ground; frame 43945 (renderer change, Chapter 2 card -> guild) still corrupt in both modes; opening montage/logos, storm tail, moonlit bubbles (412), guild cutaway (337) keep the automatic choice (user decision:
  a tall picture over both screens); top-screen inserts inside one script (footprint stone, Relic Fragment) not shown while the
  bottom is; "broken background" of the partner screen still to re-check by the user.
- **Stopped (Codex usage limit, 2026-11-06 10:52, resets 14:32):** two workers left unfinished, uncommitted work in their worktrees:
  `../port-wt-survey2` (7 unverified rows in `game/src/scene_layouts.txt`: Crew Room partner talk, guild registration M02A0105 /
  M02A0110 team-name keyboard, guild hall UM02, Drenched Bluff floors `chapter=3.3 ovl=29`; survey runs under /tmp/survey2) and
  `../port-wt-w3gate` (transition gate rework, prompt `../work/port_task_w3gate.md`).
- **Next:** (1) resume or redo those two tasks (`../tools/codex_port_worker.sh survey2|w3gate ../work/port_prompt_<name>.md`
  reuses the worktree); verify survey2's rows on/off before merging; (2) W3 rollout defaults (user decision) or custom menu
  layouts (HANDOFF roadmap).

## 2026-11-07: cheat keys for fast story progress (stairs, +5 levels, skip floors); recompiler `jump` hooks

- **Asked (user):** a key to teleport to the stairs, one to level the team up 5 levels (on-screen messages / move learning fine),
  and one to skip to the last floor / boss or finish the dungeon.
- **Done:** bindable actions (F1 > Controls), dungeon only (toast otherwise), recorded as script steps so bug-dump replays repeat them:
  - **Page Down** (`stairs`): leader warped onto the stairs (TryWarp exact) + the game's stairs prompt (StairsMenuAfterStep).
  - **Page Up** (`levelup 5`): LevelUpItemEffect (Golden Seed) for each team member: level messages, stats, new moves.
  - **End** (`skipfloors`): floor = last-1 + `end_floor_flag` -> the game loads the last floor; on the last floor it ends the
    dungeon (story continues normally). Refused during a boss fight (IsCurrentFixedRoomBossFight; toast).
  - All run in `eos_leader_cheats`, a new **`jump` hook** (hooks.txt `<mod> <addr> jump <fn> <target>`: int point hook, nonzero
    = `goto` target; recompiler parse/analysis/emit) at SetLeaderAction's idle wait (EU 0x022F3318) -> loop exit 0x022F3324.
- **Evidence:** Beach Cave save, scripts `/tmp/cheat4.txt`/`cheat5.txt` (resume script + steps; 17501 frames): team Lv 5 -> 10
  (both, "learned Charge"), stairs prompt -> Proceed -> B2F, skip on B2F -> B4F ("floor 2 of 4"), skip on B4F -> Beach Cave Pit
  cutscene + boss, skip in the boss fight refused. Shots `/tmp/cheat4_grid.png`. ctest 26/26 (without background_audio/ui_smoke/bug_report).
- **Open:** not tried in an upward dungeon, a dungeon with several segments, or with a full move list (forget-a-move prompt).
- **Next:** unchanged: W3 rollout (natural weather / dark-floor fixtures).

## 2026-11-05 (night): public repo SkyPC prepared (branch `publish`, export to ~/dev/personal/SkyPC-public), Linux release built

- **Asked (user):** publish as SkyPC, author dillen@aio.rest, keep history, all port docs public, releases by hand only.
- **Done (branch `publish`, worktree `../port-publish`; port's own line and its uncommitted edits untouched):**
  `hover.png` (game title art) removed, guard rejects unlisted media (`tools/media_allowlist.txt`); rebrand (README,
  LEGAL, NOTICE, repo URL github.com/AiODillen/SkyPC, mutex names); RecompLauncher (`tools/recomplauncher.json`,
  `progress` lines from `--setup-only`, `RECOMPLAUNCHER*` env); package names/SOURCE.txt/version check; release workflow
  removed; GOALS.md in docs. Export: `../tools/publish_sync.sh` (filter-repo, deterministic, ff-only, never pushes).
- **Found and fixed:** the port only built with gcc: two clang narrowing errors, CMake module scanning, and an
  **LLVM 22.1.8 loop-vectorizer miscompile** at -O2 (bisected to `loop-vectorize`; caught by `native_world_scene` in
  the package build; `-fno-vectorize` for clang >= 22, HANDOFF trap).
- **Evidence:** public repo 204+ commits, every address dillen@aio.rest, `hover.png` in no commit, re-export gives the
  same hashes; clean clone build with clang 18: 23/23 ctest; `package.py linux`: 23/23 in Docker (LLVM 22), AppImage
  225 MB; `--smoke`: setup from the EU ROM with the bundled compiler (73 `progress` lines, 65 files), boots to the start
  screen; with `RECOMPLAUNCHER=1` it goes straight to the game. `recomplauncher.json` validates against the schema.
- **Broken / open:** Windows build never tried (RecompLauncher is Windows-only today); Big Picture fullscreen not seen
  (xvfb window = screen); CI never run on GitHub; `RECOMPLAUNCHER_PAD`, `exit_codes` not used.
- **Next:** user pushes and releases (USER_CHECKS Verify); merge `publish` into the port's line after the other
  session commits (conflicts likely only in `game/src/main.cpp`, `native_ui_bridge.cpp`); Windows build on a Windows PC.

## 2026-11-06 (night): N3 survey - every main-screen window native in town, dungeon and the opening; Info boxes and dungeon team list native; off-mode gate passes

- **Asked (user):** next (native work list step 2: N3 window survey, convert the common ones, dungeon IQ/tactics, off-mode gate).
- **Survey tools (testing):** `EOS_UI_ORIG_TRACE=1` prints runs of a window with text the port does not draw (`ORIG`/`ORIG-END f= slot= fn=
  frames=`); `EOS_UI_CLAIM_TRACE=1` prints each change of a slot's claim decision with its inputs (live, state, flags, counts, bad glyph/icon).
  Runs: opening to 64500, Beach Cave inventory fixture, Drenched Bluff coin fixture, five town scenes of dump 7893, dungeon team/IQ/tactics
  scripts (inline in this section's evidence: X, Down, Down, A, A, then Down x2/x3 + A).
- **Found and converted:**
  - Menus with a hidden cursor (`invisible_cursor` 0x4000000 / `no_cursor` 0x800000; Piplup's Yes / No / Wh-what should I do? while
    his line still prints) stayed original until the cursor appeared: now native without the selection bar, no clicks (`Window::cursor`).
  - Dungeon team list (ParentMenu, labels `[CS:Y]name[CR][CLUM_SET:80][M:H7]`: column stop + heart icon) was original: label codes now
    accepted by `rich_label_code` (model + claim); drawn from the journal with the hearts and close icon.
  - Scroll boxes (EU UpdateScrollBox 0x0202E9FC: the "Info" descriptions of IQ skills, tactics, items, moves) were original
    (kind Unknown): new `Kind::ScrollBox`, drawn as a TextBox (title, rule, text, close icon; `part::TextBoxes`), still an input window
    (interactive, never actionable, so no click reaches the list under it).
- **Left original (not shown in single-screen play):** second-screen windows: the Controls chart (0x02030204, top screen) and
  top-screen TextBoxes (sky passcode on the continue screen, questionnaire/name-entry help). Menu "ORIG" runs of 1-2 frames are menus
  closing after a pick (screenshots 6560-6563: nothing original drawn). IQ list state 8 for 6 frames: the game closes it before the Info box.
- **Off-mode gate (open since 2026-11-03) passes:** new test env `EOS_BEHAVIOURS_FROM=N` keeps every keyed guest change off until frame N in
  a normal run. With `EOS_BEHAVIOURS_FROM=100000`, `interface.native_ui=off`, `--no-settings`, 1280x720, `--frame-hash`: beach-cave
  `tests/eos_resume_smoke.txt` 9001 frames and `tests/eos_opening_smoke.txt` 24001 frames: state hash identical to pre-N3 `df49752`
  (worktree `../port-df49752`, already built) on every frame. Without the env: 6965 diffs from frame 386 (the keyed widescreen changes).
- **Evidence:** `/tmp/n3p/grid2.png`..`grid4.png` (IQ/tactics lists, tactics and IQ Info native), `/tmp/n3p/team/b.png` (team list),
  `/tmp/n3p/o51360.png` (menu without cursor). Vanish trace 0 on all scans. ctest 29/29 (test_native_ui: `rich_label_code`).
  Dumps 7893, 19690, 45460, 47314 MATCH.
- **Next:** native work list step 3 (W3 rollout): natural weather / dark-floor fixtures first (`docs/NATIVE_PRESENTATION_ROLLOUT.md`).

## 2026-11-05 (late): publishing survey (RecompLauncher + 13 DS ports); no code changes

- **Asked (user):** package the port as a public repo for RecompLauncher; first compare other DS ports and decide whether to adopt work.
- **Done:** RecompLauncher's integration (`recomplauncher.json`, asset naming, `prepare`) and 13 DS ports cloned and compared:
  [PUBLISHING.md](PUBLISHING.md). Verdict: no engine code to adopt first; adopt the release/launcher conventions.
  Follow-up: which ports use melonDS and a ranked list of tech to adopt after release (PUBLISHING.md §2).
- **Broken / open (publishing blockers):** `hover.png` (EoS title art) is tracked and passed `tools/check_no_game_data.py`;
  194 commits carry a work e-mail address; README/LEGAL still FFCC's; Windows build and CI never run since the fork.
- **Next:** user decisions (repo name/folder, author identity, fresh history, which docs go public), then PUBLISHING.md §3 A→B.

## 2026-11-06 (evening): every sprite group in town and Beach Cave drawn natively (VRAM-sourced groups, retry, invisible rows)

- **Asked (user):** next (native work list step 1, renderer coverage). Rule now: native first, bugs only listed in USER_CHECKS.md.
- **Found (`EOS_SPRITE_WHY`, reasons now printed):** groups left on OAM were `wan-images: WAN assembly index` (effects such as the
  beach bubbles: first fragment has no image index, tiles resident in VRAM), `non-2D WAN`, `WAN palette mode/bounds`; then
  `y-range` (a fragment above/below the screen rejected its group) and `committed-pixels` (WAN pixels differ from the committed
  ones: palette effects).
- **Done (`build_scene`):** a group without owned WAN images takes its fragments' committed VRAM pixels (like simple objects); a WAN
  group that fails its own pixels/committed check is tried once more from VRAM (`vram-retry`); fragments outside rows -64..191 are
  skipped (their original copy, if any, stays). New `EOS_SPRITE_WHY` keys: `vram:<reason>`, `vram-retry`, `y-range-skipped`.
- **Evidence:** Beach Cave clear script, 45000 frames at 16:9, native world off vs supported: 0 state and 0 picture hash differences;
  every selected group native (no rejection keys left). Beach dump 45460 at 16:9, 1230 frames: 0/0. Town dump 7893: only native.
  Dumps 7893, 19690, 45460, 47314 MATCH; ctest 29/29 (test_native_sprites_gl: WAN group without images uses VRAM).
- **Next (native list step 1 rest):** leader action icon ov29_022F2B74 (simple object, leader-centred); thrown items need a throw
  fixture; then step 2 (N3 window survey).

## 2026-11-06 (later): thrown-item shadows and stat-change arrows past the DS edge

- **Asked (user):** next (= DisplayThrownItemShadow and the unknown simple objects).
- **Found:** callers of AddSimpleObjToOam in a 45000-frame Beach Cave clear (temporary trace, removed): ground shadows, monster
  shadows, floor items, and ov29_022DD0A4 (EU 0x022DD9E4) = the yellow stat-change arrow over a monster ("Attack fell", seen at
  13400, `/tmp/wst2/frame_013400.png`), drawn only for -32 <= x < 255. ov29_022DC820 is its caller; ov29_022F2B74 comes from
  SetLeaderAction (leader-centred, not widened).
- **Done:** `eos_thrown_shadow` (instead, DisplayThrownItemShadow EU 0x022E9E38: -16 <= x < 271 widened by `side_reach()`; same
  template table as monster shadows, shared `add_dungeon_shadow`). Stat arrows: `eos_stat_arrow_range` (point 0x022DDA94, r5) /
  `eos_stat_arrow_object` (point 0x022DDE34) via the new `widen_x`/`restore_x` helpers (items use them too; restore adds whatever the
  code added to the moved x). All under the `objects` key. Test aid `EOS_TEST_SIMPLE_DX=N`.
- **Evidence:** Beach Cave clear script at 2560x720, `EOS_TEST_SIMPLE_DX=-250/-300`: arrow drawn at x -130 (OAM) and -180 (parked,
  native only), `/tmp/war.png`. Off vs supported, Beach Cave clear script 24001 frames at 2560x720: 0 state-hash differences. Dumps
  7893, 19690, 45460, 47314 MATCH; ctest 29/29.
- **Open:** a thrown item in flight and its shadow not seen in a run (no throw in the fixtures); thrown items themselves go through
  DisplayItem (r2 = 0: no tile/sight test), so they use the item hooks.
- **Next:** (1) a fixture with a throw (bag > item > Throw in Beach Cave) to see thrown items/shadows at 32:9; (2) user look check at
  32:9 in town and a dungeon; (3) back to the parked N3 Info boxes or W3 rollout (HANDOFF roadmap).

## 2026-11-06: dungeon floor items drawn past the DS edge in wide pictures (and past OAM's reach)

- **Asked (user):** next (= the open item: `DisplayItem` the same way as shadows).
- **Cause:** DisplayItem (ov29 EU 0x023463B4) draws an item only with -32 <= x <= 287 (screen x in r8), then writes x & 0x1FF into
  its template (0x0237D464) for AddSimpleObjToOam. In a wide dungeon picture items in the sides were not drawn at all (16:9 too).
- **Done:** `eos_item_range` (point 0x0234646C, before `cmp r8, r2`): an x within `side_reach()` is moved into the range, the true x
  kept; `eos_item_object` (point 0x023465F8, before the call): true x into the template, parked at y 192 past OAM's reach, announced
  with `eos::sprites::simple_object` (native copy from committed VRAM). Behaviours key renamed `shadows` -> **`objects N`**
  (`cfie::wide_objects`; no dump had the old name). Test aids: `EOS_WARP_ITEM=n,dx[,dx2..]`, `EOS_TEST_ALL_IN_SIGHT=1` (HANDOFF).
- **Evidence:** Beach Cave B1F quicksave, 2560x720, native world supported, `/tmp/item_warp.txt` (tile grid script + a 2nd warp at
  5500), `EOS_TEST_ALL_IN_SIGHT=1 EOS_WARP_ITEM=0,1,N`: Poké drawn at DS x -88 (N=9, `/tmp/wiv9/frame_005800.png`), -168 and -192
  (N=12/13, parked in OAM, native only: `/tmp/wiv_far.png`). Off vs supported (N=12): 0/7001 state-hash differences; off picture has no
  item and no ghost (`/tmp/wih_cmp.png`). Dumps 7893, 19690, 45460, 47314 MATCH; ctest 29/29.
- **Not a bug:** without the test switch, Beach Cave is dark: an item 7+ tiles from the leader is in another room and out of sight
  (the game hides it; its rooms are too small for an in-sight item past 96 px).
- **Open:** thrown items in flight (HandleRegularProjectileThrow/HandleCurvedProjectileThrow call DisplayItem with r2 = 0: they pass
  the same hooks, not seen) and DisplayThrownItemShadow; ov29_022DC820/022DD0A4/022F2B74 (unknown simple objects); a lit dungeon
  fixture to see items in the sides naturally.
- **Next:** (1) DisplayThrownItemShadow the same way (or check where thrown shadows go); (2) identify ov29_022DC820 / 022DD0A4 /
  022F2B74 (`EOS_SPRITE_WHY` + a trace); (3) user look check at 32:9.

## 2026-11-05 (night, last): sprites and entrances past 96 px checked at 32:9; shadows drawn past OAM's reach

- **Asked (user):** continue on the native rendering (open item: ground sprites/entrances past 96 px with `nativewide`).
- **Checked (no change needed):** Treasure Town dump 7893 at 2560x720, native world supported: NPCs drawn to both picture edges
  (Taillow at DS x -208 cut at the left edge, `/tmp/gs2/frame_008200.png`; totem at x 447 on the right, `/tmp/gs2/frame_008620.png`).
  Koffing/Zubat entrance (dump 45460 + opening input after 45463, single layout, `display.swap_screens=true`): parked at x 1000, start
  at x 506 (past the 464 edge) at 46529 and walk in (`/tmp/kz32c`). With `swap_screens=false` the single view shows the top screen
  (sunset) in that scene: the user plays with swap on.
- **Bug found and fixed: shadows vanished past 96 px** (ground and dungeon, also the yellow team circle). Shadows are simple objects
  (AddSimpleObjToOam, EU 0x0201BA94): the caller writes the x cut to 9 bits into a template, no WAN group, so the native pass never
  had them and OAM cannot hold them past -(256-w)..255+w (w = ffcc_wide_obj <= 96); beyond that melonDS showed them on the other side
  (ghost shadows inside the right edge blur in town). Dungeon: DisplayMonsterShadow (ov29 0x02304888) draws nothing outside x -32..287.
  - `eos_ground_shadow` (point, main 0x02058F78 in sub_02058AFC): true x from pos.x and the template's 9-bit x; `eos_monster_shadow`
    (instead): the game's body with the range widened by `side_reach()`. Both call `eos::sprites::simple_object(x, y, parked)`; the
    journal turns the next ungrouped object of that context into a one-fragment `Group::simple`; `build_scene` takes its pixels
    from committed VRAM (`pixels`). Outside OAM's reach the game's copy is parked at y 192 (template). Guest-visible: behaviours key
    **`shadows N`** (`cfie::wide_shadows`); 4:3 unchanged. (Renamed to `objects` / `cfie::wide_objects` in the next entry.)
- **Evidence:** Koffing/Zubat shadows at x 378-445 (`/tmp/kz32c/frame_0466{26,46}.png`; before: none until x < 352). Beach Cave 32:9,
  partner warped 12 left: yellow circle drawn (`/tmp/wsh/frame_005800.png`). Native world off vs supported, Beach Cave 7000 frames at
  2560x720 with the warp: 0 state-hash differences. Town 8200: right-edge ghost shadows gone (`/tmp/gs_diff.png` top before, bottom
  after). Dumps 7893, 19690, 45460, 47314 MATCH. ctest 29/29 (+ `simple_object` case in test_native_sprites_gl).
- **Open:** other simple objects (dungeon items `DisplayItem`, thrown-item shadows, trap/stairs hallucinations) still go through OAM
  only: past 96 px they are not drawn natively (no true x hook). Many ground WAN groups count `wan-images` in `EOS_SPRITE_WHY` in the
  beach scene (bubbles?), so they stay on OAM: not checked.
- **Next:** (1) `DisplayItem` (ov29) the same way, so items on the floor show past 96 px; (2) find what the beach scene's `wan-images`
  groups are (`EOS_SPRITE_WHY=1` on dump 45460) and whether they are visible past 96 px; (3) user look check at 32:9.

## 2026-11-05 (night, later): the end of a ground map is framed: stepped edge, dim blur; exits dissolve in a mosaic

- **Asked (user):** mirrored or repeated map past the edge looks odd ("make it look intentional, not broken"); then "blur with a
  jagged or pixelated edge fitting to the game so it's clear that a screen transition is happening there"; then "hook the position
  of screen transitions".
- **Done (presentation only, no guest state):** `draw_map_window` records the map's edges on screen (`cfie::map_edges`: -x,
  width*24 - x, top -y). The picture shows the **previous** frame's camera (measured at an exact 2x window: drawn edge = hook N-1
  on every scrolling frame), so show_frame passes the previous frame's edges. Screen transitions = the scene's live events
  (EU 0x02325838 + 0x10, 32 x `live_event`, used when `hanger` != 0, trigger box 1/256 map px) touching the map's left/right edge.
  `Presenter::set_map_edges` -> screen shader (`uEdges`, `uExits`): past the edge, per 8-px map row, a stepped edge (0/8/16 px out,
  fixed per row), then a dim desaturated blur (quarter-size 4x4 box-averaged copy, `uBox` pre-pass); on exit rows first a 2/4/8-px
  mosaic band (DS-transition look) and a lighter dim. Applied to the physical screen showing the ground engine (engine A is on the
  bottom screen in ground scenes).
- **Evidence:** Treasure Town west exit (dump 7893 + tests/eos_town_kecleon_post.txt, 32:9): `/tmp/ge/frame_008900.png`; Crew Room
  `/tmp/gw/supported/frame_009000.png`. ctest 28/28 (offscreen); dumps 7893, 47314 MATCH.
- **Open:** the tiles under the effect are still the repeated wall / banded mirror (only the blur's colours come from them). Exits at
  the top/bottom of a map are not marked (the picture never reaches past those edges). No setting to turn the effect off yet
  (`EOS_NO_EDGE_FRAME` for testing).
- **Next:** user look check; then the long fresh ground run at 32:9 (sprites/entrances past 96 px).

## 2026-11-05 (night): past a ground map's edge its outer wall repeats instead of the whole map mirrored

- **Asked (user):** "if we get to the edge of the map, then just repeat the full wall tiles enough times, so that it looks nice"
  (at 32:9 the mirrored edge showed a second copy of the Crew Room).
- **Done:** behaviours key `edges` (`cfie::repeat_edges`, with `mirror_edges`). `draw_map_window` (guest tilemap, so keyed) and the
  native `ground_entry` use `cfie::edge_column`: per side the smallest block of 1-4 chunk columns that repeats in the map itself (all
  layers' tiles, at most 1 row in 8 differing; `eos::world::edge_periods`) is repeated as often as needed; an edge that does not
  repeat (a river bank) shows its outer 4 chunks alternately mirrored and not (seamless, never more than 96 px of the map).
  A one-column repeat on Treasure Town's river edge made stripes (its second layer differs on 20 of 21 rows), hence the band.
- **Evidence:** Crew Room 32:9 right side = the map's plain border repeated (`/tmp/gw/supported/frame_009000.png`); Treasure Town
  river edge (`/tmp/gt3/frame_008900.png`). Crew Room 9000 frames native off vs on: state identical. Dumps 7893, 19690, 45460, 47314
  MATCH. test_native_world_scene: edge_column cases + an unwrapped repeated ground strip, checked against the commit within reach.
- **Broken / open:** `ui_smoke` times out on the real display (also on e3d3275; passes with `SDL_VIDEO_DRIVER=offscreen` in 4 s):
  the desktop session, not this change. Ground sprites past 96 px with `nativewide` still not seen.
- **Next:** (1) user look check of edges in more maps (guild, beach, Sharpedo Bluff); (2) long fresh ground run with the keys at 32:9
  (sprites/entrances past 96 px); (3) parked N3 Info boxes.

## 2026-11-05 (late): ground maps fill 32:9 with native floors; the game's reach no longer depends on the native setting

- **Done:** ground past 96 px. `wanted_extra` lets a ground map reach `kMaxNativeExtra` with native floors (mirrored-edge maps;
  `map_extra_limit` is no longer 96 there). `project_ground` (native_world_scene.cpp) builds an unwrapped strip from the window's
  chunks as `draw_map_window` places them (mirror/wrap), checking every sampled cell within the tilemap's reach against the commit.
  The game's own window/camera is unchanged (its hooks keep `min(wide_extra, 96)`).
- **Done:** ground descriptor history (`kGroundHistory` = 3 captures per layer; the one matching the commit is used). The window is
  often a draw ahead of the commit when the camera crosses a chunk; at 32:9 such a fallback shows black sides. Treasure Town walk
  (dump 7893 + tests/eos_town_kecleon_post.txt): 74 fallbacks before, 4 after (scene load and change).
- **Done:** `cfie::view_extra` = `wanted_extra(true)`: the picture's width as native floors would draw it, set whatever the native
  setting. With `nativewide`: `side_reach()` (dungeon display rect/visibility, ground sprite cull, wide entrances, clouds) and the
  dungeon darkness use it. Clouds wrap at `-512 - min(e, 96)` so the wrap point stays outside a 32:9 picture.
- **Evidence:** 32:9 Crew Room (town save + tests/eos_resume_smoke.txt, 9000 frames): off vs supported state hash identical on every
  frame (`/tmp/gw/*/hashes.txt`), picture fills (`/tmp/gw/supported/frame_009000.png`). 32:9 Beach Cave 12000 frames: state identical
  (before: different at 32:9 because the reach followed the drawn width). Treasure Town filled to the edges (`/tmp/gt/frame_008900.png`).
  Dumps 7893, 19690, 45460, 47314 MATCH; ctest 28/28 (background_audio failed once under load, passes alone).
- **Open:** mirrored map edges in small rooms (Crew Room) show a second copy of the room at 32:9 (mirroring reaches 9 chunks
  instead of 4). Ground sprites past 96 px with the `nativewide` key not yet seen (needs a fresh run, dumps predate the key).
- **Next:** (1) decide the look past a small map's edge (limit mirror depth to ~96 px, then backdrop colour?); (2) a long ground
  run with the key (new game to town) checking sprites/entrances at 32:9; (3) the parked N3 Info boxes.

## 2026-11-05 (evening): native sprites now draw in dungeons; monsters shown to the edges of a wide picture

- **Found:** native sprites had never substituted in dungeons (any width). Three causes: (1) the sprite provider refused split
  frames (every dungeon frame is split at lines 4-5); (2) dungeon monsters are **8bpp OBJs with extended OBJ palettes** (DISPCNT bit
  31), which `wan_pixels` refused; (3) their WAN data is 4bpp: the game expands it on upload, VRAM index = WAN palette row * 16 +
  nibble (0 transparent) in the extended palette of the attribute's bank, so the WAN offset is half the VRAM one.
- **Done:** provider takes segments (drawn under the segment's scissor); `SpriteAssets::ext_palette` (the 16 extended OBJ palettes
  melonDS uploads, patch in third_party/CMakeLists.txt); `wan_pixels`/`pixels` decode 8bpp + extended palettes; owned palettes stay
  4bpp-only. Every emitted fragment is still compared with the committed VRAM decode: all pass (`EOS_SPRITE_WHY=1`: native=600/600).
- **Done:** `ShouldDisplayEntity` (ov29 0x022E2EB4) has its own camera rectangle (-32/-64 .. 255+32/64 px): monsters vanished 64 px
  past the DS edge even at 16:9. Point hook `eos_display_rect` (0x022E2F40) moves the x offset in by `side_reach()`;
  `eos_visible_on_screen` uses the same reach. Reach = the picture (`max(wide_extra, ffcc_wide_obj)`) with behaviours key
  `nativewide`, else `ffcc_wide_obj` (as before). Not tied to the native world setting (rendering does not change the game at
  21:9 or narrower); without native sprites a monster past 96 px is shown to the game but culled by OAM.
- **Evidence:** 32:9 Beach Cave, partner warped 12 tiles left / 2-3 up (`EOS_WARP_WHO=1 EOS_WARP_OFFSET=-12,-2`): drawn at DS x
  about -160, past OAM's reach (`/tmp/wn_strip3.png`). 21:9 native world off vs supported, 12000 frames: 0 state differences; 1
  picture difference at 4386 (dungeon fade-in) that did not reproduce on a rerun (both modes equal there). ctest 28/28; dumps
  7893, 19690, 45460, 47314 MATCH.
- **Test aid:** `EOS_SPRITE_WHY=1` prints why sprite groups stay original (or `native`), every 600 scenes.
- **Open:** a natural monster in the far sides not seen yet (only the warp test); the one-frame 4386 picture difference (watch for
  a race in segmented native draws); ground native sprites now also take segments/8bpp: no dedicated ground off/supported run yet;
  ground still capped at 96.
- **Next:** (1) ground past 96: unwrapped strip from `ground[engine][layer]` descriptors in `scene_project` (mirrored edges/wrap),
  then lift `kMaxWideExtra` with native floors; ground sprite culling (`eos_ground_sprite_cull`, `kMaxWideObj`) by `side_reach`-like
  rules; (2) a long off/supported comparison through ground (`tests/eos_native_transitions_smoke.py`).

## 2026-11-05 (later): wider world view - dungeons fill 32:9 with native floors; native sprites do not run in dungeons (found)

- **User decision:** next native part = wider world view (lift the width caps with the native world).
- **Done (dungeon floors):** with `graphics.native_world=supported` (floors part on, OpenGL, not "show original") a dungeon picture
  may be up to `kMaxNativeExtra` 216 px wider per side (32:9 = 214) instead of `kMaxDungeonExtra` 112 (the 64-column ring).
  - API: `ntr::BgLayerReplacement::unwrapped` + `origin_x`: a texture wider than the hardware map, column 0 = source x origin, no
    x wrap (text-mode only). melonDS patch: `uUnwrap[4]` per layer in the compositor, `SkyPcLayerCoord` in the BG fetches;
    `ffcc_ring_extra`/`uRing`: a map layer the provider did not supply is blank past the hardware reach instead of repeating.
  - `scene_project` (dungeon BG3 floor, BG2 grid): past the ring's reach an unwrapped strip from the picture's left to right edge;
    within the reach the game's committed cells (what the original shows, also while a descriptor is stale), beyond them the
    whole-floor descriptors (`floor_begin` re-snapshots all 56x32 tiles on every column/row draw). Grid cells never evaluated: blank.
  - Native floors now also serve **split frames** (`Model::capture(..., y0, y1)`: this layer's scroll uniform within the segment).
    Every dungeon frame is split at lines 4-5 and every message box splits more; before, those frames silently used the original
    (invisible then, black bands now).
  - Darkness (`eos_dungeon_darkness`) reaches the full picture past 112 px: guest-visible, behind `behaviours.txt` key
    **`nativewide N`** (`cfie::native_wide`). Guest code otherwise keeps its clamps (ring draws 112, OAM 96, ground 96).
- **Evidence:** Beach Cave 32:9 (2560x720): `/tmp/w32a/frame_006000.png` before (bars past 112), `/tmp/w32b/frame_006000.png` and
  `/tmp/w32-final/frame_009400.png` after (floor + darkness to both edges). Walk to 24000 at a shot every 10 frames
  (`/tmp/w32h`, band scan): no blank bands except title cards; the boss room ("Pit") shows black where its map ends (no art there).
  21:9 native world off vs supported, Beach Cave walk 12000 frames: 0 state / 0 picture hash differences (split-frame
  substitution is pixel-exact). ctest 28/28 (+ unwrapped checks in `test_native_world`); dumps 7893, 19690, 45460, 47314 MATCH.
- **Broken / open:**
  - **Native sprites never substitute in dungeons** (any width): the provider refused split frames (`q.y0!=0 || q.y1!=192`), and
    with that relaxed (tried, reverted) `build_scene` selects 2 groups and rejects them in the per-fragment checks (cause not found).
    So monsters past OAM's 96 px are not drawn; the visibility widening (`eos_visible_on_screen`) was tried and reverted (it
    would mark monsters seen without drawing them). Test aid used: warp `EOS_WARP_WHO=1 EOS_WARP_OFFSET=-12,0`; Beach Cave is
    not lit, so the game's sight rule hides other rooms anyway (correct).
  - Ground scenes still capped at 96 (`kMaxWideExtra`, 21:9 needs 100, 32:9 214): same unwrapped path for ground descriptors not done.
  - Map edges past the floor (outside tile) show the out-of-bounds tile / black, as the game would.
- **Next:** (1) dungeon native sprites: allow split segments in `native_sprites_bridge.cpp` `provide`, then find which check in
  `build_scene` (`native_sprites_pass.cpp`) rejects the 2 selected groups (add a reason per `valid=false`); then widen
  `eos_visible_on_screen` to the picture when native sprites draw (guest change: key). (2) ground: unwrapped strip from
  `ground[engine][layer]` descriptors (mirrored edges/wrap as `scene_project`), lift `kMaxWideExtra` with native floors.

## 2026-11-05: N3 - dungeon team-info box keeps its Belly/Money/Weather/Play column; root menu growth no longer covers it

- **Bug (seen 2026-11-04):** the native dungeon team-info box (TextBox 0x0202FD50 under the root menu) showed only names and HP.
  **Cause:** the game prints the right column first, then the names/HP from the top left; `Model::record_glyph`'s page-turn rule
  (a glyph above and not right of the previous one restarts the journal) threw the right column away. **Fix:** a glyph left of
  everything drawn so far starts a new column, not a page (mirror of the name-entry keyboard rule). If a later glyph lands on that
  earlier text at another x (a new page whose first line is wider than all old lines, e.g. centred narration), the earlier text
  goes after all; a redraw at exactly the same place (play time) does not count. `TextPage::column_glyphs/column_icons`.
- **Bug:** the native root menu (grown 1.6x up-left) was checked for overlap before the clamp to the screen top; the clamp then
  pushed it down over the team-info box (names hidden). The overlap check now uses the clamped rectangle (`place_native_ui`).
- **Evidence:** `tests/eos_ui_dungeon_inventory.txt` from the Beach Cave quicksave, 1280x720, native UI supported:
  `/tmp/ti4/frame_009700.png` (full box, coloured names, coin icon, play time 0:18:49 as the original `/tmp/ti0/frame_009700.png`;
  menu shrunk to fit above the box); `EOS_UI_VANISH_TRACE` 0. Unit test (`test_native_ui`): left column kept, same-place redraw,
  ordinary page turn, wider centred page. ctest 28/28 (all but the report gate). Dumps 7893, 19690, 45460, 47314: MATCH.
  Opening replay to 64000 (native UI supported, 1280x720, `--frame-hash`) vs HEAD 1a2161f: 64000/64000 state hashes equal; pictures
  equal except 60804-61201 = exactly while the dungeon root menu is open (X at 60800, B at 61200): dialogue/narration paging unchanged.
- **Broken / open:** remaining Passive/Info boxes not yet surveyed (`EOS_UI_WIN_TRACE`, kind=Info); other advanced-menu uses
  (dungeon IQ/tactics); off-mode gate vs `df49752`.
- **Next:** (1) survey still-original windows: run the town dump 7893 and the dungeon fixture with `EOS_UI_WIN_TRACE=1` and list
  fns not handled by `claimed_window_impl` (native_ui_bridge.cpp); (2) convert the common ones; (3) off-mode hash gate.

## 2026-11-04 (night): dungeon HUD stays on the picture when it is letterboxed

- **User report:** at 16:9 / 21:9 the blurred bars above/below the picture hold the team cards and map. **Cause:** the bars are only
  there because the window's shape differs from the fixed aspect (user's window 752x906, portrait); `overlay::layout` used the full
  window height. **Fix:** vertically the HUD stays within the picture (`overlay_layout.cpp`); sideways it may still use a side bar
  (deliberate H1 rule). `tests/test_overlay_layout.cpp` checks the new rule over all sizes/aspects.
- **Evidence:** 752x906 Beach Cave B1F at 16:9, 21:9, auto: `/tmp/hb-all.png` (cards at the picture's top, map at its bottom).
  ctest 29/29. Presentation-only (no guest state).
- **Open:** "Match the window" (auto) avoids bars for windows at least as wide as 4:3; a window taller than 4:3 always has them.

## 2026-11-04 (evening): Shift+F10 fixed; Tab speed-up

- **User report:** Shift+F10 did nothing. **Cause:** app actions read the held key without modifiers, so F10's view action ran in the
  same frame and replaced the layout Shift+F10 had just set (same for Shift+F4 vs F4). **Fix:** keyboard app actions do not fire while
  Shift is held (unless bound to Shift itself), `update_input` in main.cpp.
- **User request:** speed-up on a hotkey. **Done:** action `speed_up` (Controls "Speed-up (on/off)", default **Tab**, toast);
  Settings > Game > **Speed-up** `game.speedup` = 2x/3x/4x/8x/as fast as possible (default 4x). While on: timer pacing at
  speedup x 60 fps (`pace()`), display-rate presenting bypassed, at most 60 presents per second, sound sped up by the stream's
  frequency ratio (none at "as fast as possible"). Wall-clock only: not a setting, nothing in dumps.
- **Evidence:** paced runs, Beach Cave save, 2400 frames, Speed-up switched on at frame 600 (`EOS_SPEEDUP_AT=600`): 28.8 s normal,
  10.0 s at 4x, 8.0 s as fast as possible; final screenshots identical; per-frame state hashes of normal vs speed-up: 2400/2400 equal.
  ctest 29/29.
- **Broken / open:** Tab/F10/F4/Shift+F10 not pressed on a physical keyboard (ui-script keys do not reach app actions or Shift state).
  Speed-up audio pitch rises with the speed (by design, as emulators do).
- **Next:** user check of the keys on the desktop.

## 2026-11-04 (later): F10 view switch - DS screens side by side -> 16:9 -> 21:9 single screen

- **User request:** a hotkey between the classic side-by-side view in real DS screen dimensions and the widescreen single screen:
  DS -> 16:9 -> 21:9 -> DS.
- **Done:** bindable action `cycle_view` (Controls "View: DS / 16:9 / 21:9", default **F10**) + toast; row **View** in F1 > Debug >
  Rendering. DS = `display.layout=side`, top screen left, `display.aspect=4:3`; wide = single layout (the previous single-screen
  layout is restored: `Settings::single_layout`, not saved) with aspect 16:9 / 21:9. Any other combination goes to DS first.
  Old fixed hotkeys F10 (layout cycle) and F4 (side-screen position) moved to Shift+F10 / Shift+F4 (F4 alone is "show original").
- **Done:** the native dungeon HUD (cards, floor, minimap) is only used in the single layout; in the DS view the game draws its own
  HUD line and map (the native column covered the top screen). Guest-visible, so behind `behaviours.txt` `redraws N`.
- **Evidence:** F1 > Debug > View clicks in Beach Cave B1F (1280x720): `layout: picture is 0 / 43 / 100 px wider on each side`;
  `/tmp/view/all.png` (DS with game HUD/map, 16:9 and 21:9 with native HUD). Dump with 5 view switches mid-dungeon replays
  `frame 6454, memory/clock MATCH`; user dumps 7893/19690/45460/47314 and the earlier live-switch dump still MATCH; ctest 29/29.
- **Broken / open:** F10/F4 untested on a physical keyboard (ui-script keys do not reach app actions). The view does not resize the
  window: 21:9 in a 16:9 window is letterboxed (blurred bars), DS view letterboxed too.
- **Next:** user check of F10/F4 on the desktop.

## 2026-11-04: F1 > Debug - native vs original rendering, per part, switched live

- **User request:** a debug menu to switch native vs vanilla rendering for testing/debugging, everything at runtime.
- **Done:** F1 tab **Debug** (`DebugWindow`, settings_window.cpp) with tabs Rendering / Game windows / HUD / World.
  - **Show original rendering** (`debug.show_original`, hotkey **F4** = action `show_original`): everything drawn by the game, whatever
    the native settings; native UI keeps capturing and world keeps observing, so switching back is instant.
  - Mode rows (native UI, native world, native HUD = the Settings rows) plus "All native parts on/off".
  - Per part (`debug.native.*`, struct `NativeParts`, default all on = old behaviour): menus, rich menus, paged (advanced) menus,
    shop/storage lists, bag, moves/amount boxes, talk box, portraits, text boxes, battle log, top-screen talk boxes; HUD cards+floor,
    minimap; world floors, sprites. Bridge: `eos::native_ui::set_parts(mask)` gates `claimed_window` per class; `place_native_ui`
    draws only the same classes (`ui_part`), so claim and draw stay paired. World: `Shadow::supported(rt, on, floors, sprites)`.
  - Live switching while a window is open: the frontend sets the game's own redraw request (bit 0 of the word at 0x020B0670, EU
    sub_020287C4) when the claimed classes change; during that one frame `suppress_text_map` also registers the zeroed rectangle in
    the buffer's copy list (otherwise the zeroes never reach the BG object). Minimap switched mid-floor: `restore_minimap_layer`
    puts the game's entries back / blanks them, only on cells that hold the other mode's value (BG1 is shared with window text).
  - Both guest writes are behind `behaviours.txt` key **`redraws N`** (old dumps: off until their checkpoint).
- **Evidence:** dungeon fixture `tests/eos_ui_dungeon_inventory.txt` from the Beach Cave quicksave with `--set-at-frame` switches while
  the root menu / moves list / talk box are open: original <-> native both ways with text, no ghosts, no vanishes (`EOS_UI_VANISH_TRACE`
  silent); show_original round trip with menus open clean (`/tmp/dbg6/orig.png`, `/tmp/dbg4/*.png`). HUD: original HUD line/map back
  at once and native back (`/tmp/dbg1`). World: `EOS_WORLD_TRACE` shows substitution stop/resume at the switch frames (`world parts:`
  line logs each change). Dump captured with 9 live switches (incl. menus/textboxes off while the root menu is open) replays
  `frame 6374, memory/clock MATCH`; user dumps 7893, 19690, 45460, 47314 still MATCH. ctest 29/29 (report gate and
  background_audio run alone). Debug window screenshots: `/tmp/dbgui/shots`, `/tmp/dbgui2/tabs.png`.
- **Broken / open:** F4 cannot be driven by `--ui-script` (app actions read `SDL_GetKeyboardState`; pushed key events do not set it,
  same as F2/F3), so the hotkey is unverified on a real keyboard. Native world floors/sprites are pixel-identical to the original
  by design, so their switch shows only in traces (and performance). Seen while testing (pre-existing, not from this change): the
  native dungeon team-info box (0x022FF944) drops the Belly/Money/Weather/Play column (frame 9700 of the inventory fixture).
- **Next:** user check of F4 on the desktop; use the Debug tab to bisect native-UI look bugs (e.g. the team-info box column above).

## 2026-11-03: Snapshots step 1 - guest threads resume from guest state alone (native resume points)

- **User request:** dumps that load from a save instead of starting over (option 2, after the faster replay).
- **Done:** a guest thread's host fiber can be destroyed and rebuilt from guest memory/registers, with the game continuing
  bit-exactly. Every place a thread can be suspended records where its host continuation would go on (`GuestFiber::guest_pc`):
  `OS_LoadContext`'s LR (the voluntary switch), the poll where an IRQ switched threads away (`NtrCpu::pc`, now set by
  `POLL_AT(pc)` in generated code), a dungeon task save's LR, and for the running thread the instruction after its halt (mcr/swi
  set `NtrCpu::pc`). The recompiler emits **resume points** per function (after each call, polled loop heads, after mcr/swi): an
  `R_xxxxxxxx` label (constant tracking cleared, no cycle charge, so the code and its cycle accounting are identical) and a
  `switch (c->resume)` at entry; table `ntr_recomp_resume_points` (`NtrGameInfo`, ABI 2, recompiler revision 2). `resume_guest`
  enters the innermost frame there; a resumed frame's returns and tail calls go to `ntr_jump` with entry LR `NTR_RESUMED`,
  which hands back the address it returned to: the next frame. Function entries (an IRQ at an entry poll) are just called.
- **Ruled out first:** resuming on melonDS's interpreter (with native calls) ran, but diverged at the first frame: it charges
  melonDS's cycles, polls after any instruction and reads I/O through melonDS directly instead of the runtime's bus.
- **Test:** `EOS_SNAP_REBUILD=<frame>[,<every>]`: at frame ends where the running thread halts and every other thread is parked at a
  resume point, all host fibers are destroyed and rebuilt (root fiber loop in `run()`). Rebuilding every 37 frames from 500:
  dumps 7893 (~200 rebuilds), 19690 (~500), 45460 (~1200, Beach Cave and its dungeon tasks), 47314 (~1250) all reach their
  checkpoint with `memory/clock MATCH`; per-frame hashes of 7893 with one rebuild at 3000 equal the plain run.
- **Cost:** game module 18.2 -> 22.4 MB (64k resume cases); dump 45460 load 94 s (old) vs 96 s (new) side by side under the
  same load, i.e. within noise. ctest (all but `native_presentation_report`): 28/28 (`background_audio` failed under `-j3`,
  passes alone: the known flake).
- **Broken / open:** threads suspended inside interpreted code (ITCM block decoder) or inside host code that calls guest code and
  continues (`call_guest`, hooks calling `ntr_call`) are not resumable; `snapshot_point()` refuses interpreted PCs, the rest is
  untested beyond the dumps. A resumed frame of a function with an `after` hook gets its hook with the registers at resume.
- **Next (step 2, serialization):** write a snapshot at a `snapshot_point()` frame end: melonDS `NDS::DoSavestate` + runtime state
  (`NtrCpu`, banks, `fibers_` alive/saved/guest_pc, `current_fiber_`, `stack_contexts_`, `halt_pc_`, frames, input latch, keys/touch,
  video/cpu-speed settings, melonDS patch globals `ffcc_wide_*`) + port state that reaches guest memory (cfie globals, native UI
  claims/journals, floor/sprite/world caches, wide-entrance records: audit `game/src` statics). Restore at start-up (fibers built with
  `rebuilt = true`), then check: snapshot at F, restore, run to the dump checkpoint == replay (MATCH). Then F1 > Load dump: cache a
  snapshot next to each dump (`state.snap`) on first load, and write one with every new dump.

## 2026-11-03: W3 - native fades follow completed compositor frames; game UI animation clock

- **Done:** native windows and HUD fade RGB while preserving alpha, instead of revealing the world through opacity.
  The HUD parent has explicit viewport bounds (absolute children otherwise leave a zero-size filtered paint area).
- **Done:** passive per-output-texture compositor brightness metadata (`Frame::presentation`, `third_party/frame_presentation.inc`)
  records both engines, complete row coverage and uniform/split effects. Native fades use this phase, not live registers after
  VBlank. Reset/resize/destruction clear it. GL white endpoint is 252; software fallback retains 255. No original pixels or guest state changed.
- **Done:** native wait-arrow blink/bob and name-entry caret/key pulses use `Snapshot::frame`; application animation stays wall-clock.
  The first long comparison found picture-only differences starting at 20442 from wall-clock native decorations, with identical
  state/clock and saved scene PNGs. The remaining one-frame difference at 43866 was the save prompt's 80 ms selection-padding
  transition; selection now follows the guest immediately. Frame-driven decorations preserve their visual cycles.
- **Evidence:** GL/RmlUi tests cover opaque/translucent black/white fades, both white endpoints, HUD bounds, recovery,
  application isolation and replay/pause at different host times. `frame_presentation` covers completed/front/back buffers,
  split rows, incomplete/invalid coverage and texture reuse. Both focused tests pass. `/tmp/w3-deterministic-transitions/supported/fades/fade-6526.png`
  is fully black (all RGB extrema zero); the old live-register capture at 6525 retained world pixels up to 12.
- **Evidence:** `python3 tests/eos_native_transitions_smoke.py /tmp/w3-deterministic-transitions --mode check` PASS:
  45000 exact RAM/clock/picture hashes and 352 exact paired PNGs, B1F-B4F -> boss -> beach/guild. 657 partial-fade frames,
  including 339 with native dialogue and 279 with HUD; 477 live/completed brightness-phase differences observed. Eight fully
  black frames and 15 partial black/white HUD-border samples verified; save/profile unchanged. Inspected floor/boss/black/white,
  narration and guild captures. Earlier raw-register vs completed-frame runs preserve 24281 state/clock rows exactly.
- **Evidence:** native report gate PASS in 398.94 s (`/tmp/w3-fades-report.log`): frame 6064 RAM/clock MATCH in all three fresh
  output sizes, actual PNG dimensions checked, same-size replay PNG byte-identical to capture. Replay progress now closes before
  checkpoint pictures. Inspected `build/tests/native_presentation_report/replay.png`. Remaining ctests 28/28 PASS in 128.36 s,
  including audio run alone (`/tmp/w3-fades-final-ctest.log`); build passed. No new dependency, assets, guest helpers or generated edits.
- **Broken / open:** natural weather/dark-floor fixtures, masks/display capture,
  split-scanline native UI adaptation and the N3 default/off-mode gate remain open. Defaults and visibility/width caps stay.
- **Next:** (1) natural weather/dark-floor fixtures and targeted masks/display capture per `docs/NATIVE_PRESENTATION_ROLLOUT.md`;
  (2) N3 off-mode regression vs `df49752` and remaining common-window coverage; (3) independent UI/world default and viewport decisions.

## 2026-11-03: F1 > Load dump (relaunch at a bug dump's checkpoint)

- **User request:** a debug entry in F1 to load a dump directly; and dumps that load from a save instead of starting over.
- **Done:** F1 tab **Load dump** (only when `<data>/reports/bug-*/state.sky` exist): the 8 newest dumps (date, frame, first line of
  the description), newest first, then Cancel. Picking one starts this program again (`proc::self_exe` + `proc::spawn`, detached;
  Windows CreateProcessW, POSIX double fork) with `<rom> --load-bug-state <dump>/state.sky --ignore-bug-state-version [--data-dir]`
  and quits; dumps without `behaviours.txt` get `EOS_REPLAY_NEW=1` (as `tools/eos_dump_run.sh`). The new process replays to the
  checkpoint and pauses there with Resume (existing loader).
- **Evidence:** headless UI script (F1 -> Load dump -> row 1 / row 2) with a data dir holding dumps 45460 and 7893: the relaunched
  process reports `frame 45463, memory/clock MATCH` and `frame 7897, memory/clock MATCH` (`/tmp/ld2-*.log`, list `/tmp/ld1/list.png`).
  Without the `EOS_REPLAY_NEW` rule 7893 MISMATCHed (pre-behaviours dump).
- **Faster loading (user: option 1 first, snapshots after):** frames before the checkpoint now run unseen: no presenting (a
  "Loading bug dump" dialog with frame/percent every 16 frames, Quit button), the GPU draws nothing (`Runtime::set_skip_render` ->
  melonDS `FfccSkipRender` patch in GPU.cpp: no DrawScanline/DrawSprites/Start3DRendering; timing, HBlank DMA, IRQs unchanged) until
  3 frames before the checkpoint, and no 3D frame interpolation replays (`gx_stream.cpp`). `EOS_RESTORE_SHOW=1` keeps drawing;
  screenshots due during the replay are still drawn. Dump 45460: 98 s -> 93 s (no presenting) -> 47 s (no drawing) -> 41 s (no
  interpolation); 47314: 54 s, 19690: 25 s. All MATCH (45460, 47314, 19690, 7893, questionnaire 6600); the picture right after the
  checkpoint is correct (`/tmp/sh45a.png`). The rest is emulation (recompiled ARM9, ARM7 interpreter, SPU), which the state depends on.
- **Tests:** ctest with the concurrent W3 worktree changes: `native_presentation_report` fails (replay PNG 752x906 instead of the
  requested 640x360). Isolated in a clean worktree (`/tmp/wt-head`): HEAD passes, HEAD + only this change passes (66 s instead of
  115 s); the failure comes from the other agent's uncommitted edits, not from this change.
- **Snapshot plan (option 2):** a melonDS savestate holds the console; missing is everything on the host: (1) guest threads on host
  fibers: take snapshots only when every game thread is parked in the scheduler (OS_SaveContext stored a fiber token as PC; also record
  the real guest return PC/regs there), and resume each thread on restore in the interpreter fallback at that PC, with calls to
  recompiled functions dispatched natively (the interpreter today runs every callee instruction by instruction); (2) runtime state
  (fiber table, tokens, current thread, HLE IRQ state, overlay residency, input latch); (3) port state (cfie globals, native UI model
  journals/claims, sprite/world caches, wide-entrance records). Check: snapshot at F, restore, run to F+N == replay to F+N (RAM/clock hash).
- **Snapshot feasibility probe** (`EOS_SNAP_PROBE=1`, `runtime.cpp` frame end: `SNAP f= halt= cur= others= saved= tasks=`):
  opening replay to 64500: at 64299 frame ends (99.7%) the ARM9 is in halt() (idle) and every other live guest thread (12-13) has a
  saved context; `tasks` (suspended dungeon/stack contexts, also host continuations) is 1 at 12119 of them. So snapshot points
  exist almost every frame; the running thread there is the idle loop. Next spike: resume a parked thread from its guest PC in the
  interpreter with native dispatch of calls to recompiled functions (`RuntimeImpl::interpret` runs callees instruction by instruction).
- **Snapshots (option 2, next):** a dump is a replay from the session's boot save (`initial.sav`) because the
  recompiled game's thread stacks live on host fibers that a melonDS snapshot does not hold (TESTING.md). Cost = frames since boot:
  45463 frames took 98 s (~460 frames/s); 7897 frames (boot from a Crew Room save) ~20 s. A snapshot would need the host fiber
  stacks rebuilt (research). Options: faster replay (skip 2D/3D rendering while reconstructing; must keep display-capture VRAM writes),
  or real snapshots. `perf` is blocked here (perf_event_paranoid 4), so where the 98 s go is not measured yet.
- **Next:** option 2, real snapshots: design how to rebuild the host fiber stacks (ARCHITECTURE.md threads/fibers); then N3.

## 2026-11-03: W3 - native UI/HUD/world integration, replay output size and darkness gate

- **Commit:** W3 implementation and final evidence landed with concurrent F1 dump-loading work in `00ba26b`; history retained.
- **Done:** real native root-menu click -> empty-bag dialogue -> F1 report capture/ZIP extraction. Input is recorded as
  Down/A, with no stylus leak; native floor and independent sprite use is required, and claimed-window vanishes fail the gate.
  New ctest `native_presentation_report` uses the local read-only Beach Cave quicksave. Final gate PASS (956.57 s on llvmpipe):
  three fresh processes at 1280x720/60 Hz, 640x360/60 Hz and 2560x1080/144 Hz all report frame 6071 memory/clock MATCH.
  Actual resized PNG dimensions pass; capture/report/low/high screenshots inspected. Source/copy/extracted saves and settings unchanged.
- **Done:** `--window-size` now survives bug-report settings timeline events. Only host output dimensions are overridden;
  the recorded guest width timeline still drives gameplay. The gate checks actual 640x360 and 2560x1080 PNG dimensions.
- **Done:** `/tmp/w3-darkness-final`: 6400 exact off/supported RAM/clock/picture hash rows at 21:9 with native UI/HUD enabled;
  four paired PNGs exact, save unchanged. `EOS_EFFECT_TRACE=1` proves original 3D darkness draws at alpha 16 and 24.
  Inspected native dark/darker/recovery pictures; this forces render state in disposable RAM, not a natural dark-floor fixture.
- **Done:** F1 Interface help now describes current native windows/sprites and fallback restrictions; menus and world stay
  independently opt-in. Current commands, effect matrix and rollout gates: [NATIVE_PRESENTATION_ROLLOUT.md](NATIVE_PRESENTATION_ROLLOUT.md).
- **Validation:** build passed; all 26 existing ctests passed in the full run. The new report gate initially hit its software-GPU
  timeout; final isolated rerun passes after enabling display-rate interpolation in gameplay (frame 5000) and allowing 600 s per restore.
  Final logs: `/tmp/w3-report-final.log`, `build/tests/native_presentation_report/replay*.log`, `/tmp/w3-darkness-final.log`.
- **Broken / open:** natural weather/dark floors, masks/display capture and combined UI/world fades still need fixtures/gates.
  Existing width/visibility caps and defaults remain. N3's off-mode regression/common-window coverage still gates UI defaults;
  later-story shops/job boards remain deferred. No broader backend/OS/region or speedup claim.
- **Next:** (1) paired combined fade/transition runs from `tests/eos_beach_cave_smoke.txt` through boss exit/ground;
  (2) natural dark/weather and mask/display-capture fixtures; (3) N3 off-mode gate vs `df49752`, then scene-specific/default decisions.

## 2026-11-03: N3 - advanced menus native (partner list, IQ skills); summary pages without a row cursor

- **Summary pages 1-3** (0x02030DDC, Stats / Features / Info) were native but drew the selection bar on their first row; the original
  has no cursor. Count = pages (one item per page) -> `Window::cursor` false (flags 0x60089C3B carry no no_cursor bit).
- **Advanced menu** (EU UpdateAdvancedMenu 0x0202C058; struct advanced_menu: input context at contents+4 as the menus, state +0x19C):
  Check IQ ("IQ Skills", title flag 0x800, partial menu: A toggles a skill) and the opening's partner list (6 of 19 per page, no title)
  were original. **Now:** `Snapshot::advanced()` drawn by `rich_panel` (`#native-adv`) from the journal: title line if flags & 0x800,
  then one line per row of the page (`advanced_rows_on_page`: last page short); selection bar unless no_cursor/invisible_cursor
  (0x800000/0x4000000); actionable in state 3 (4 = picked): row clicks (`native-adv-row-N`) and page buttons through the router.
  Claim mirrors it (live, sane context, `Model::text_lines` = rows + title, no bad glyph/icon). Guest-memory change -> key `advanced N`.
- **Evidence:** town dump 7893 + `/tmp/sum_post2.txt` (team -> Summary -> page 2 -> back -> Check IQ): summary without bar, IQ list native
  with the original's text (`/tmp/sum7/cmp.png`, original look `/tmp/sum4` via `--set-at-frame 7900 interface.native_ui=off`), 0 vanishes.
  Opening (`--mix-real-input` + `tests/eos_native_ui_partner_ui.txt`): partner list native (`/tmp/adv2/frame_019460.png`), next-page
  click -> page 2, row-2 click -> Bulbasaur picked ("Is Bulbasaur who you want"), 0 vanishes.
- **Gates:** ctest 26/26; dumps 45460, 47314, 19690 (partner list before its checkpoint: key off there) and questionnaire 6600 MATCH;
  collection and team UI fixtures MATCH, 0 vanishes; opening replay 16:9 supported to 64500: 0 vanishes.
- **Trap:** UI clicks in a plain `--input-script` run are ignored (the router passes recorded input through); add `--mix-real-input`.
- **Next:** (1) other advanced-menu uses as they come up (dungeon IQ / tactics, Sentry Duty, ...): watch `EOS_UI_VANISH_TRACE`;
  (2) remaining Passive/Info boxes (`EOS_UI_WIN_TRACE`, kind=Info); (3) off-mode hash gate vs `df49752`; (4) day care / job boards later.

## 2026-11-03: N3 - team list (coloured names), area-name and team-info boxes native; portrait ring closed

- **User decision:** day care / job boards postponed; next N3 items: portrait ring, then status/summary windows.
- **Portrait ring - closed, no change needed:** the DS's animated portrait frame is replaced by the native cut-in frame (style pass
  2026-11-02). Opening replay to 64500 with `EOS_UI_PORTRAIT_TRACE`/`EOS_UI_WIN_TRACE`: every portrait is state 3 + candidate (17294
  captures, claimed and native), 2 (loading) or 4 (closing); none shown without an active dialogue. Standalone portraits not seen.
- **Status/summary windows:** the stats summary (0x02030DDC) was already native. Still original in the ground menu were:
  - team list: ParentMenu 0x0202AEF0 with labels `[CS:Y]name[CR]` and the team name as title. **Now:** `Window::rich` (labels with
    `[CS:x]`/`[CR]` codes or cp1252 letters >= 0xA0); `Snapshot::rich_menu()` draws it via `rich_panel` from the glyph journal (colours,
    title, close icon) with row clicks (`native-rmenu-row-N`, router as for other menus). Needs journal lines == rows (+1 title):
    `Window::row_line`; the claim mirrors it (`rich_menu_lines_ok`, `Model::text_lines`, no bad glyph/icon). `menu()` takes only plain
    menus, `rich_menu()` only rich ones, so a plain submenu over the team list is drawn too.
  - area name (Passive 0x02030080) and ov11 team info (Passive 0x022FF944: rank, points, money + coin icon): **now** drawn as
    TextBoxes (`passive_box`, `Snapshot::textboxes`, up to `kTextBoxes` = 6), claimed when no bad glyph/icon (0x022FF944 only with ov11).
- **Evidence:** town dump 7893 + `tests/eos_town_team_open_post.txt` + `tests/eos_native_ui_team_ui.txt` (`/tmp/team5/ui`): team list
  native with blue/yellow names, click on row 1 selects the partner and opens Summary/Moves/Check IQ (MENU sel=1, state 4 submenu), 0
  vanishes; ground menu with native area name + rank/money box (`/tmp/team4/s.png`). Collection fixture (pages + row click) and Kecleon
  run: MATCH, 0 vanishes. ctest 26/26. Dumps 45460, 47314, 19690 and questionnaire fixture 6600: MATCH.
  Opening replay 16:9 supported mode to 64500 with `EOS_UI_VANISH_TRACE=1`: 0 vanishes.
- **Open:** rich menus are claimed only at one-line-per-row journals; other rich layouts stay original. Other summary pages (2/3, 3/3) and Check IQ
  not looked at yet.
- **Next:** (1) look at Summary pages 2-3 and Check IQ in the town dump (`tests/eos_town_team_open_post.txt` + more inputs); (2) other
  Passive boxes that stay original (`EOS_UI_WIN_TRACE`, kind=Info); (3) off-mode hash gate vs `df49752`; (4) day care / job boards later.

## 2026-11-03: Picture-sheet maps stay 4:3 (storm, sea; list generated from the ROM)

- **User decision:** option 1 of the previous section: scan the ROM's maps once and generate the list.
- **Tool:** `tools/picture_sheets.py ROM [--write game/src/picture_sheets.inc] [--png DIR]` (`uv run --with numpy`, Pillow for
  `--png`). Reads MAP_BG/bg_list.dat, renders each map from BPL/BPC/BMA (decompressors as in pmd-sky `ground_bg.c` /
  `ground_bg_1.c`; the BMA stores the BPC's layers last first). A map n x c chunks wide (c 11..14) is a sheet if at a cell
  boundary the column-to-column colour change is >= 4.5 x the nearby median (+4), and the seam covers >= half the height or
  neighbouring cells look alike (animation frames). ~20 s for 471 maps.
- **Result (all checked by eye in renders):** 277 S05P01A, 330 V01P02A, 356 V03P12A, 369 V12P01A, 383 V19P03A, 384 V19P04A,
  386 V19P06A, 398 V24P03A, 400 V24P05A, 413 V26P05A, 434 V38P03A, + 286 S11P02C by hand (`EXTRA`: the same wall twice, it
  tiles without a seam; the old comment's name S07P02A was wrong). Rejected near misses: d32p11a-13a (a room wall ends on a
  boundary), d80p41a (plain sand). Vertical-only stacks (one picture wide) are not listed: their sides are mirrored map edges.
- **Port:** `is_still_picture` uses the generated list; bug-dump key `sheets N` (older dumps: only 286 until their checkpoint).
- **Evidence:** opening replay 16:9 (`/tmp/sh2`, `/tmp/sh3`, `EOS_LOG_CAM` + `EOS_BG_TRACE`): 4:3 during the storm (frames
  20760-21020, 23700-25100, incl. the lightning cuts to x 287) and the sea/bubbles sheet (34560-35000, 35580-; bg 413 is the
  bottom screen, cycling its 8 pictures every ~5 frames - the flicker), wide again in between. One blue DS column at the left of
  the lightning picture is the game's camera (x 287, picture starts at 288), as on DS. ctest 26/26; questionnaire fixture 6600,
  dumps 45460, 47314, 19690: MATCH.
- **Next:** user check of the intro storm/beach and the aura box/questionnaire; then N3 day care/job boards.

## 2026-11-03: Aura text box native; questionnaire edge glitch fixed (wrapping maps); intro picture-sheet edges open

- **User report:** the aura text box is not styled; the questionnaire background sometimes glitches at the screen edge; the
  same happens in the intro cutscenes. Asked for the underlying fix, not per-scene ones.
- **Aura box - cause:** the aura reading's talk box is a dialogue window on screen 1 (engine B, shown on top: POWCNT swap);
  native UI only claimed screen-0 windows. Screen-1 windows have no 3D frame: their text is in map object 0x022A8440 (engine B
  BG0) and a 9-slice frame is drawn once at window open by EU 0x02027E7C into 0x022A8424 (BG1); EU 0x0200B340 copies a dirty
  map object to VRAM (waits for the DMA).
- **Aura box - fix:** dialogue (and its portrait) may be claimed on screen 1 (`claimed_window_impl`, `Snapshot::dialogue/portrait`).
  The game's buffers are untouched: `sub_map_copy_begin` (before EU 0x0202917C) decides the claimed rectangles and marks both
  objects dirty when they change; `sub_map_copied` (after 0x0200B340) clears those cells (text rect, frame rect +1) in VRAM.
  Key-wait cursor skipped when its context screen (+0x2A) equals its window's. Text colours from engine B BG0's extended
  palette (`Runtime::peek_sub_bg_ext_palette`, bank H; `Snapshot::palette_of`), fade from engine B master brightness.
  Guest-memory change -> `behaviours.txt` key `subwindows N` (older dumps: off until their checkpoint).
- **Questionnaire edge - cause:** its wavy background is a wrapping ground map (16x16 chunks, camera wraps 383 -> 0). With
  the camera within `extra` of x 0 the window starts at chunk -1/-2 and `draw_map_window` used C++ `%`: negative chunk
  indexes read the chunk map before the row -> garbage/black left band for ~20-30 frames every 768 frames. Also hit the
  narrated intro before the quiz and the partner/name screens (all wrapping maps with col < 0 in the opening run).
- **Fix:** floored modulo for wrapping maps (`cfie_hooks.cpp` draw_map_window). Guest-memory change -> key `wraps N`.
- **Evidence:** opening replay 16:9 (`/tmp/aura5`, `/tmp/aura7`, `/tmp/aura9`): aura boxes native, white text + cyan "aura",
  no original frame in 2500 per-frame shots 12000-14500 (`/tmp/aura8`), `EOS_UI_VANISH_TRACE` 0. Edge scan
  (`tools/edge_band_scan.py`, side band vs inner strip) frames 7140-11010 per frame: 176 bad frames before (`/tmp/edge2`), 0 after
  (`/tmp/edge3`). ctest 26/26. Questionnaire fixture 6600 MATCH; dump 45460 MATCH; dump 7893 MISMATCH also on HEAD 6033fa2
  with the same command (`--window-size 640x360`, not from this change; the earlier MATCH used another invocation).
- **Open - intro cutscenes:** the storm (bg 330 V01P02A: two pictures side by side, camera 0 / 287 for the lightning) and
  the beach/bubbles scene (bg 413 V26P05A: 3x3 pictures, camera x 27/339/651, y 0/240/480, the two screens alternate
  pictures) are picture sheets like bg 286: the wide sides show the gap (solid blue / black) or the neighbouring picture,
  and the bottom screen flickers between two. Only bg 286 is handled (`is_still_picture`, 4:3). bg_list names do not mark
  sheets. Needs a decision: id list (286, 330, 413, ... ) or a generic detection (camera cut by >= 256 px, separator columns).
- **Next:** user check of the aura box and questionnaire; decide the picture-sheet approach; then N3 day care/job boards.

## 2026-11-03: Wide cutscenes - Koffing/Zubat (and Piplup) walk in from past the wide edge

- **User report:** in the intro cutscene Koffing and Zubat do not walk in from offscreen.
- **Cause:** the scene places actors that walk in at or just past the DS edge (`supervision_Acting 1` -> layout loader US
  `ov11_022F7E78` / EU 022f8818; Koffing x 261, Zubat 253), waits 30 frames, then `MovePositionMark` walks them ~20 px in.
  The DS edge hides that; the 16:9 picture (to x 299) showed them standing there, then barely moving. Piplup's beach
  entrance at the start of Chapter 1 (spawn x 282) had the same problem.
- **Fix (`wide_entrance`, `cfie_hooks.cpp`):** `after` hook on the layout loader records new actors. At the ground sprite cull
  point, an actor first drawn within 16 px of a DS edge or in the side beyond it stays hidden while unmoved (and the camera
  still). When it starts a scripted Move*/Slide* inward (not the random ones), it is moved e + 48 px further out. Move targets
  are fixed at the move start (RunNextOpcode, routine +0x58), so it walks the longer way to the same place. Teleport, camera
  move, outward/random move: shown where it is. Simulation change, so dumps version it: `behaviours.txt` now has
  `entrances N`; older dumps keep it off until their checkpoint.
- **Evidence:** dump 45460 + user input: memory/clock MATCH; per-frame shots `/tmp/kz8` (Koffing/Zubat enter at the right
  edge 46130-46150, same end spots, "Ouch!" bump as before). Fresh 16:9 opening from boot (`--set-at-frame 1
  display.aspect=16:9`, `/tmp/kz-open2`) still reaches Zubat's line at 47400; only Piplup/Koffing/Zubat are parked. Town
  bank dump 7893: MATCH, nothing parked. ctest 26/26.
- **Open:** an actor left standing at a DS edge in a still scene is hidden until it moves or the camera moves (none seen).
  Scenes with a moving camera during the entrance keep the old look. Scene timing is a little longer at 16:9+.
- **Next:** user check; N3 day care/job boards.

## 2026-11-02: N3 - talk box line jumping to the centre while printing / Zubat's line centred: fixed

- **User report:** the text sometimes glitches for a few frames as a speaker's text advances; in the dump
  (`reports/bug-20261102-232001-47314`, beach) Zubat's line "Heh-heh-heh! Can't figure it out?" is centred.
- **Cause:** the "centred text" rule (every row with equal margins, for signs) ran after the speaker "Name:" was cut off the first
  row. The rest of that row starts ~50 DS px in, so a row whose right margin is also ~50 px counted as centred: one frame while
  printing (Piplup "OK. Well, you don't seem to be a", frame 45636) or for good (Zubat's one-line text).
- **Fix:** `game_ui.cpp` decides centring on the guest's rows before the name is cut, and never with a speaker tag.
- **Evidence:** user's inputs after 45463 replayed on the 45460 dump (`/tmp/user-beach-post.txt`, per-frame shots `/tmp/ub2`, MATCH):
  45636 stays left, Zubat (47300-47327) left; a scan of the text's left edge over 45466-47330 finds no other one-frame jumps (only
  bubbles and box open/close). ctest 26/26.
- **Next:** user check; N3 day care/job boards.

## 2026-11-02: W2 - supported native sprites before OAM constraints complete

- **Done:** independent selected WAN assets, palettes and dynamic native sprite submission. Captures precede fragment
  culling/packing and preserve game-selected animation, anchors/cameras, priority and transforms. Complete groups can draw
  without OAM slots; original/unowned objects remain in the existing OBJ compositor. The first committed-group checkpoint
  (`5271ebb`, below) is now extended rather than left as the final W2 result. `graphics.native_world=off|shadow|supported`.
- **Done:** bounded WAN image-header/control identity, literal/zero assemblies, reused indices and per-assembly tile bases;
  112+16 OAM batch witnesses; independent no-effect palettes with controller/upload and later GPU palette-commit versions.
  Original ranks are preserved, native insertions use producer order and D24 depth. Upload failure, unknown source/FX or
  unwitnessed transforms retain the original whole group/scene. No extra guest calls, simulation/visibility changes,
  dependencies, shipped assets or generated-file edits. Contract: [NATIVE_WORLD_SPRITES.md](NATIVE_WORLD_SPRITES.md).
- **Evidence:** `/tmp/w2-commit-final` smoke PASS: 6400 exact RAM/clock/picture hashes per off/shadow/supported mode,
  identical PNGs, multi-fragment audits, toggles and unchanged quicksave (`e91f8234…`). Latest `/tmp/w2-final-native` is also
  exact against its off baseline for all 6400 hashes and PNG, with real `palettes=21 visible=1` independent submission;
  27 atlas samples / 162944 pixels, zero differences. Default-off/D24 matches the pre-independent/D16 pilot for 6400 hashes.
- **Evidence (world/FX composition):** `/tmp/w2-release-wide` runs 14601 frames at 21:9 through B2F/B3F and corridor combat;
  all paired PNGs vs `/tmp/w2-wide-original` are RGB-exact, including `floor.png` 8000 / `attack.png` 11550. Native atlas:
  75 samples / 198272 pixels, zero differences; no interpreter calls. `/tmp/w2-commit-town`: checkpoint 7897 memory/clock
  MATCH, Kecleon through 10301, independent rendering and palette-policy proof, 137 samples / 702592 pixels, zero differences.
  Reviewed floor/combat/town/shop and final native/original/diff PNGs. Original report/save remain untouched.
- **Tests:** full offscreen ctest 26/26 passed in 125.76 s; final expanded model/GL 2/2 also pass. Synthetic GPU/model checks
  render 150 actors / 151 fragments with no OAM and 150 distinct owned palettes sharing one DS bank; test both beyond-packed
  edges, atomic multi-fragment fallback, dense priority/depth order, flip/affine/double-size/blend metadata, source/commit
  rejection, resource reset and poisoned GL state. Copyright guard is run before committing.
- **Broken / open:** supported EU/OpenGL slice, not an unconditional renderer replacement. Eight-bit/FX cases can use the
  committed-group path; unsupported modes, palette policies, unwitnessed affine matrices, split segments, legacy HUD
  transforms and non-GL backends keep the original. Earlier caller visibility and current aspect/world caps stay. Other
  regions/OS/devices and broader weather/darkness coverage belong to rollout; no performance speedup claim.
- **Next:** finish N3's remaining coverage, then W3 per `docs/NATIVE_PRESENTATION_PLAN.md` (effects, broader viewport and
  integration/rollout). Re-run `bash tests/eos_native_sprites_smoke.sh /tmp/w2-check` after changing sprite ownership.

## 2026-11-02: N3 - talk box glitch when advancing to another speaker: fixed

- **User report:** text boxes sometimes glitch for a few frames at the end when advancing the dialogue.
- **Found:** with rapid A presses through the beach scene (`/tmp/fastA.txt`, per-frame shots `/tmp/gl6`): when the next line belongs
  to another speaker in the same box, the name tag switched (Piplup -> Koffing) one frame before the portrait. The portrait window's
  loading frame (state 2) was held with the previous picture; in that frame the shown params (+0x8) are still the old speaker and
  the pending ones (+0x18, flags +0x24..+0x27) the new one. Now the model reads the pending set in state 2 and the port shows the
  new picture at once (it decodes kaomado itself); the hold remains for closing (4) or an unresolvable picture.
- **Checked clean (no change needed):** box close (states 3/4/0), page change, box reopen, paced (not --unpaced) close: per-frame shots
  `/tmp/gl1`, `/tmp/gl4`; per-frame UI state log over 45463-52000 shows no short-lived box/portrait states; no unclaimed dialogue
  draws after the checkpoint.
- **Evidence:** `/tmp/gl7/c.png` (Koffing, Zubat, Piplup, Zubat speaker changes: name tag and face change in the same frame); story
  45463-52000 MATCH, 0 vanishes; bank/Kecleon MATCH, 0 vanishes; ctest 26/26. (A fresh rebuild currently fails in the other session's uncommitted native_sprites_pass.cpp; these ran on the build with this fix.)
- **Open:** if the user's glitch is something else (other scene/layout), it needs a bug dump (F1 > Bug dump) at the moment.
- **Next:** user check; N3 day care/job boards.

## 2026-11-02: W2 - verified native sprite committed-group pilot (full W2 remains open)

- **Done:** passive selected WAN/animation/anchor/camera descriptors before culling/coordinate packing; independent
  attribute reconstruction; whole-group provenance through priority sorting and hardware commits. Native four/eight-bit
  pixels and signed coordinates enter the existing sprite compositor via a runtime/GPU-local provider. Original/unowned
  sprites, priority, transforms, blending, shadows, status icons and effects remain composed there. No extra guest helpers,
  simulation changes, new dependencies/assets or generated-file edits. `graphics.native_world=off|shadow|supported`.
- **Done:** immutable committed OBJ tile/palette snapshots, separated from pending uploads. Live OBJ RAM was newer than
  the original atlas during one engine-B transition; taking the snapshot at `PrerenderSprites` resolves that mismatch.
  Draw parameters on DTCM are accepted. Private-atlas uploads preserve original/unowned pixels and poisoned GL state.
- **Evidence:** `bash tests/eos_native_sprites_smoke.sh /tmp/w2-final` PASS: 6400 identical RAM/clock/composited-picture
  hashes and identical PNGs in off/shadow/supported, including off/on toggles; quicksave SHA-256 unchanged (`e91f8234…`).
  Shadow and supported each compare 163456 pixels across 26 samples, up to 21 fragments, with zero differences.
  `/tmp/w2-wide` and `/tmp/w2-wide-original`: 14601 frames at 21:9 through B2F/B3F and corridor combat; every paired PNG
  (including `floor.png` at 8000 and `attack.png` at 11550) is RGB-exact. Native atlas: 74 samples / 198784 pixels, zero
  mismatches; zero interpreter calls. Reviewed those PNGs and native/original/diff fragment images.
- **Evidence (current build):** `/tmp/w2-town` uses `/tmp/w1-town-fixture` (disposable scale-1 copy; original report untouched),
  Kecleon post-script through 10301; checkpoint 7897 `memory/clock MATCH`, native groups substituted, 137 samples /
  702592 pixels, zero differences/descriptor mismatches. Reviewed `town.png` / `shop.png`; recorded right-edge x=281
  and selected frame/direction/anchor/camera provenance. Synthetic positions cover x=-350/+400, complete-group/duplicate/
  stale/missing witnesses, palettes, blend/affine metadata and GPU source validation. Native model/GL/settings/world 6/6 pass.
- **Checks:** full non-audio ctest 25/25 passed; background_audio passed alone in 28.71 s (26/26 across those runs).
  Copyright guard clean; no changes in pmd-sky. Independent N3 changes remain outside this commit.
- **Broken / open:** this is the committed-group pilot, **not full W2 completion**. Entirely culled/partially emitted actors
  and OAM overflow still fall back. No independent native submission list or owned WAN assets for uncommitted fragments
  yet; existing width/simulation caps remain. Bitmap/OBJ-window/mosaic/extended-palette/split-segment groups and non-GL
  backends retain the original. Beyond-packing edge and unusual real affine/blend fixtures remain open; no speedup claim.
- **Next:** extend `native_sprites.*` / `native_sprites_bridge.cpp` and `ntr/sprite_layer.hpp` with independently owned WAN
  assemblies and native submission/order for uncommitted groups; then run the full edge/effect gate before W3. Contract,
  commands and precise boundaries: [NATIVE_WORLD_SPRITES.md](NATIVE_WORLD_SPRITES.md). Keep complete-group fallback.

## 2026-11-02: N3 - open look items closed: guest arrows, bold pixel font, narration/top placement, screen fades

- **Guest wait arrows:** already skipped. Correction of the previous entry: the dialogue's arrows (cursor kind 4 = down arrow at DS
  128,180 / 128,124; kind 3 = right arrow after the text) are drawn through the dialogue's own cursor context (index = its slot), so
  `suppress_cursor` skips them while the box is claimed (traced: `claimed=1 fn=0202f77c`). Unclaimed boxes keep theirs.
- **Bold:** `game/ui/res/fonts/Jersey10-Bold.ttf`, generated by `tools/make_bold_font.py` (fontTools, dev only): every outline doubled
  one font pixel (75/1400 units) to the right, advances +75, weight 700. Registered as "Jersey 10" Bold (host.cpp), embedded
  (game/CMakeLists.txt), LICENSING row (OFL, no reserved font name). Settings labels, name tags and toast titles are bold again.
- **Talk box placement:** the only higher boxes in the opening + Beach Cave clear are narration on black (window y 10, box type
  header +0x9 = 0xFA; normal talk 0xFD; pmdsky-debug: 0xFE normal, 0xFB invisible). `Window::frameless` (0xFA/0xFB) -> plain
  shadowed text at the game's own rectangle, no plate/box/name tag, wait arrow centred (`#native-dlg.plain`). Framed boxes whose
  centre is in the upper half hang from the top (portrait cut-in hanging down); no such scene found yet, previewed with the testing
  switch `EOS_UI_TALK_TOP=1` (`/tmp/tt/c.png`).
- **Screen fades:** `Snapshot::fade` from engine A master brightness (0x0400006C, mode 1/2, factor/16); the native windows document
  takes opacity 1-fade. Narration now fades in/out with the game (`/tmp/top-supported/c.png`, Beach Cave clear 41700-42100).
- **Evidence:** Beach Cave clear replay to 42410 (0 vanishes); story checkpoint 45460 MATCH, 0 vanishes; bank/Kecleon/Wares/storage
  fixtures and name entry (see commit); F1 settings with bold labels (`/tmp/f1d/ui/settings3.png`). ctest 24/24.
- **Open:** fade to white is shown as fading out (opacity), not whitening. The HUD (separate document) does not follow fades.
- **Next:** user look check; N3 day care/job boards.

## 2026-11-02: N3 - talk box wait arrows, frontend (F1/settings/start screen/toasts) in the green pixel look

- **Done (wait arrows, commit b9dda17):** the guest's key-wait arrows sat under the bigger talk box (invisible). The dialogue's text
  engine phase (contents +0x6C = display state +0x5C) drives our own: 8 = key wait inside the text ([K]; the guest's blinking right
  arrow after the last glyph) -> a blinking pixel arrow inline after the text; 0xB / 0xC = wait at the end of the text / page (the
  guest's down arrow) -> a bobbing pixel arrow in the talk box's bottom-right corner (`Window::wait`, `wait_arrow` in game_ui.cpp).
  Other phases seen: 5 printing, 7/1 finishing, 3/4 page change, 0x10 closing. Rows the game centred (signs, e.g. "Crossroads ->")
  stay centred. **Fix:** `Model::scene` (overlay set changed) wiped every journal; a shop overlay loading in the frame Duskull's name
  was printed dropped the speaker tag ("Welcome to Duskull Bank!" without name). Now only windows run by overlay code are revoked.
- **Done (frontend theme):** `theme.rcss` palette = the game windows' greens (surface 13,42,32, mint rim/text 232,246,210, leaf
  47,158,74, lime accent 155,227,106), Jersey 10 for body/headings/display (+3dp sizes; Alegreya Sans stays the glyph fallback),
  radii 0. Hard-coded rounds -> 0 (controls slider, tabbing close, global progress/scrollbar); windows get the dark outline + hard
  drop shadow + scanlines; settings rows a mint left marker on hover/focus; toasts a 2dp rim; prelaunch gold -> green. About credits
  Jersey 10. The HUD is unaffected (its sizes are set in px by code).
- **Evidence:** story checkpoint 45460 + opening input (`/tmp/wa7`: "OK." with inline arrow at 45542, page arrow at 45950, 0 vanishes;
  shadow-mode correlation of phase vs the guest arrow in `/tmp/wa5`, `/tmp/wa6`); bank fixture MATCH, 0 vanishes, name tag back
  (`/tmp/wa8/c.png`); Kecleon, Wares, storage UI fixtures MATCH, 0 vanishes; F1 menu + settings tabs (`/tmp/f1b/ui/*.png`), toast
  (`/tmp/f1c/ui/toast.png`), prelaunch with welcome dialog (`/tmp/pl/shots/`), dungeon HUD (`/tmp/hud/frame_005500.png`). ctest 24/24.
- **Open:** (closed in the entry above: the guest's arrows were already skipped; bold face; narration/top placement.)
- **Next:** look check by the user; then N3 open items (day care/job boards, portrait ring).

## 2026-11-02: W1 - guarded native dungeon floor/grid and ground layers

- **Done:** `graphics.native_world=off|shadow|supported` (default off), F1 > Interface > Native world. Runtime/GPU-owned
  current-segment source provider validates serial/identity/dimensions/encoding before the original compositor. Separate
  native targets per engine/layer, current assets, content generations/cache and GL isolation; no production readback.
- **Done:** passive full 56x32 dungeon floor + default-tile descriptors, verified against the game's existing resolver calls;
  world-coordinate grid sets from existing visibility decisions; complete loaded ground chunk descriptors, per-engine cameras,
  wrapping/mirrored edges and picture exclusions. Current committed sampled entries must agree or the original remains.
  No extra guest helpers, state writes, visibility/AI changes, global width-cap removal, dependencies or game data.
- **Evidence:** final `/tmp/w1-final`: 6400 identical RAM/clock and composited-picture hashes plus identical PNG, including
  off/supported toggles. Gate: `tests/eos_world_supported_smoke.sh`; checker reports PASS. Quicksave SHA-256 remains
  `e91f8234…`. `/tmp/w1-grid-{original,native}/{grid,moved}.png` at 5900/6600: RGB-exact 21:9, floor + grid substitution
  confirmed in logs. `/tmp/w1-floor-change`: 10601 frames, B1F→B2F fade/title/new floor (9000/9400 PNGs), no resolver
  mismatch/fatal/interpreter calls. `/tmp/w1-town-final`: through 10301 frames, checkpoint 7897 RAM/clock MATCH,
  native ground layers with clouds/actors and Kecleon goods menu; reviewed `town.png` / `frame_009900.png`.
- **Checks:** build and current targeted model/GL/scene/settings 4/4 pass. Full ctest 23/24 under concurrent replays;
  only background_audio missed wall-clock pacing (300 frames/8448 ms vs 4997 expected), then passed alone in 27.98 s.
  Thus all 24 tests pass across those runs. Synthetic tests cover selector branches/bounds, scene/commit/coverage rejection,
  ground identity/mirroring, stale provider generation/encoding and actual native pixels/GL-state preservation. Copyright guard clean.
- **Broken / open:** supported EU/Linux text-layer pilot only. Unevaluated grid cells, incomplete commits, affine/bitmap/mosaic,
  split/scanline effects, non-512x256 sources and engine-B extended palettes fall back; software/compute keep the original.
  Weather/darkness/sprites/windows retain original composition. Wider aspect caps and non-Linux/other-region coverage remain.
  No performance speedup claim. Independent native-UI edits are excluded from the W1 commit.
- **Next:** W2 sprite descriptor/culling shadow work at `AddWanFragmentToOam` (NATIVE_PRESENTATION_PLAN.md); W1 contract,
  known boundaries and reproducible commands are in `docs/NATIVE_WORLD_FLOORS.md`.


## 2026-11-02: W0 - native world shadow renderer foundation complete

- **Done:** `graphics.native_world=off|shadow` (default off), independent of UI/HUD. Passive generic pre-compositor GL-layer
  evidence; independent owned floor tile/map/palette decoding and generations; private atlas/viewport FBOs; original-layer
  and CPU oracles, GL-state restoration, artifacts and separate capture/upload/draw/readback/memory measurements.
  API, precise W1 substitution contract and fallback matrix: `docs/NATIVE_WORLD_FOUNDATION.md`.
- **Evidence:** `bash tests/eos_world_shadow_smoke.sh /tmp/w0-hardware --desktop` passed on Wayland/Radeon 740M: 24 exact
  layer/viewport samples over seven scroll positions, cache hits and epochs 2/4 across off/shadow; 6400 identical RAM/clock
  and visible-picture hashes, PNG identical, quicksave SHA-256 unchanged (`e91f8234…`). Actual floor raw RGBA8 bytes also
  match. Reviewed native/original/viewport/diff PNGs under `/tmp/w0-hardware/shadow/layers`; earlier llvmpipe replay passed too.
  Full ctest 23/23; final targeted model/settings/GL tests passed on AMD and llvmpipe. Software fallback run 5101 frames:
  explicit SKIP, normal exit, original remains. Unsupported formats/scroll effects have synthetic fallback coverage.
- **Measurement:** warm hardware medians: capture/decode 0.177 ms CPU, upload 0.122 ms CPU / 0.002 ms GPU timestamp interval,
  two draws 0.005 ms CPU / 0.068 ms GPU; diagnostic readback 1.986 ms and verification 6.133 ms CPU. Snapshot 79,512 bytes,
  GPU texture payload 798,720 bytes, audit buffers 1,966,080 bytes; driver/encoder/fixed probe overhead excluded. No speedup claim.
- **Open:** visible substitution is not implemented (W1); current source is the committed ring buffer, not the complete map.
  Pilot excludes affine/bitmap/mosaic, split-frame/scanline effects and wide output. GL's unused low RGB bits differ on some
  synthetic AMD colours: compare the compositor's exact six-bit RGB payload/full alpha and report raw byte differences too;
  consumed-bit corruption still fails. Original replay/state/picture checks remain byte-exact.
- **Next:** W1: observe authoritative floor tile descriptors in `draw_floor`/the guest tile resolver callback, then add the
  generation-checked BG-layer provider before the existing compositor. Keep N3 independent. No game assets/dependencies added.

## 2026-11-02: N3 - name entry (keyboard + field) in the new look

- **Done:** the nickname keyboard and its entry field are claimed and drawn natively like other TextBoxes (green panels, Jersey 10, the
  game's colours for ABC/OVR/INS). The guest's OBJ cursors are skipped for them (`suppress_cursor`, as for every claimed window); the port
  draws its own: the selected key gets the menus' slanted green bar (pulsing; also on the left column ABC..END), the entry caret is a
  blinking mint bar inline in the name at the game's insertion point (the host font is narrower, so a caret at the DS x would float).
  Source: `Window::input_cursor` from the input cursor contexts (0x022A845C + i*0x30: +4 kind 3 arrow / 5 caret, +0xC/+0x10 screen px);
  the context is not the window it points into (field <-> keyboard swapped), so each cursor is drawn in the box containing it.
  Text rows the game centred (equal margins, one run) stay centred in TextBoxes (`rich_html` `centre`).
- **Evidence:** local dump at 19690 (opening, supported mode from frame 1) + `tests/eos_name_entry_post.txt`: move, type, delete,
  accent page, END, confirm (`/tmp/kb2`), plus emptied name / OVR->INS (`/tmp/kb4`), per-frame open/close 19699-19706 / 20071-20078
  (`/tmp/kb5`: no stray frame); hero naming on the beach 44930-45080 (`/tmp/hero`). 0 vanishes everywhere. Kecleon fixture MATCH,
  0 vanishes. ctest 23/23. New user checkpoint `bug-20261102-162113-45460` (MATCH; 153511 deleted: the new claims during naming make
  it MISMATCH).
- **Open:** the guest's cursor blink is not followed (own CSS animation). OVR caret placement (before the glyph at x-1) checked only at
  the end of the name.
- **Next:** none required for naming; remaining N3 look items as below (wait arrow for the bottom talk box, F1/toasts theme).

## 2026-11-02: next milestone after H1 - W0

- **Done:** reviewed the dependency graph after H1 acceptance: W0 (native world shadow renderer/compositor contract) is next and can proceed independently of the other agent's N3 work.
- **Open:** W0 is not implemented; visible native world substitution comes later in W1/W2.
- **Next:** start from `docs/NATIVE_PRESENTATION_PLAN.md` W0: capture one static 4:3 dungeon floor to an offscreen native target, compare its tiles/colours/scroll, verify original visible output is unchanged, and measure extraction/upload/draw costs.

## 2026-11-02: H1 acceptance checks - high DPI/fullscreen, warnings and portrait overlap

- **Done:** actual Wayland/AMD desktop check at 1.25x: 1280x720 logical / 1600x900 pixels -> fullscreen 1536x960 /
  1920x1200 -> windowed return, four cards and 200% size requests. Reviewed `/tmp/h1-check-wayland/ui/{windowed,fullscreen,
  settings-dpi,windowed-return}.png`; `EOS_HUD_TRACE=1` records dimensions/scale/fullscreen. Desktop framebuffer growth works.
- **Fixed by the checks:** dungeon cards/map covered F1 settings; the HUD now hides while frontend documents are visible.
  Native rims also lacked the game's empty-belly/low-HP warning: they now use the guest warning/blink phase (red low HP,
  orange starvation, low HP priority), restoring theme borders on recovery. No extra guest calls or wall-clock animation.
- **Evidence:** warning regression `python3 tests/eos_hud_warnings.py /tmp/h1-check-baseline/ram.bin /tmp/h1-warnings-after`
  passed: low HP, starvation, both, recovery; active warning phases have 3492 red/orange HUD-border pixels, alternate phases
  zero. RAM-derived test writes affect only the disposable run; quicksave hash remains `e91f8234…`. Reviewed captures.
  Ctest 21/21 passed (offscreen/dummy audio). Dungeon partner conversation, 7001 frames, four cards/200%: portrait/talk box
  clear of the cards, obstructed map hidden (`/tmp/h1-partner-talk-fixed/frame_005500.png`), 0 vanishes.
  Fresh opening replay 52001 frames on Wayland: Piplup expressions, Zubat, Koffing, portrait removal/reappearance and Yes/No
  reviewed in `/tmp/h1-story-speakers/contact.png` (full captures alongside), 0 vanishes, 0 interpreter calls.
- **Open:** acceptance covers this EU/Linux build and the physical 1.25x display, plus the existing geometry matrix;
  Windows/macOS and other physical DPI scales are not established here. Offscreen live growth still clips its GL framebuffer;
  physical Wayland growth passes. Optional drag editing remains deferred. N3's independent model edits remain separate.
- **Next:** H1's requested acceptance checks are complete; continue the native-presentation roadmap independently of N3 coverage.

## 2026-11-02: H1 - persistent native HUD and minimap sizing

- **Done:** F1 > Settings > Interface: native dungeon HUD switch, independent cards/text and minimap sizes (50–200%, default 100).
  Settings keys `display.team_size` / `display.minimap_size`; width/height fitting preserves the left-20% column, clear middle,
  portrait proportions and map transform. HUD overlap also checks current native placements, including the talk box/cut-in.
  Leader blink uses the verified guest counter, not wall-clock time. Contract/commands: `docs/NATIVE_UI_HUD.md`.
- **Evidence:** build passed; ctest 21/21 with offscreen video/dummy audio; expanded layout/settings tests pass after final padding fix.
  Real settings input fixture `tests/eos_hud_settings_ui.txt` saved sizes 150/75 and HUD enabled (`/tmp/h1-settings/settings.ini`);
  reviewed enabled/disabled screenshots. Four-card Beach Cave 12001 frames (`/tmp/h1-scales-s1`, 0 interpreter calls), 100/50% captures
  `/tmp/h1-default.png`, `/tmp/h1-small.png`; Drenched Bluff menus/moves/bag 11001 frames (`/tmp/h1-menus-s1`), no vanish reports.
  Final geometry run 6501 frames (`/tmp/h1-resize-final`): 1280x720 -> 640x360 with 50% sizes, reviewed `small.png`.
  Fresh ultrawide 3440x1440/200%, four cards, 5201 frames (`/tmp/h1-wide-final/large.png`) reviewed and passed.
  HUD off/on 6201 frames (`/tmp/h1-toggle-checked/{native,original,restored}.png`): original HUD restored, then native cards/map
  return; 0 interpreter calls, quicksave SHA-256 unchanged (`e91f8234…`).
- **Open:** offscreen live growth to 3440x1440 clipped the GL framebuffer (large capture is invalid); physical high-DPI/fullscreen,
  low-HP/starvation and multi-speaker portrait overlap acceptance remain. N3 is owned by the other agent; its bridge/styles/game_ui edits
  are excluded from this change. Optional drag editing remains deferred.
- **Next:** remaining H1 device/warning-state/portrait acceptance fixtures; preserve N3's independent work.

## 2026-11-02: milestone sequencing review

- **Done:** checked the native presentation dependency graph: H1 (HUD/map scaling) and W0 (world shadow renderer) can proceed while N3 coverage remains open; W1/W2 depend on W0 and N2, not N3.
- **Open:** the checked-in plan defines N0–N3, H1 and W0–W3; it has no N4 milestone. N3's later-story fixtures and final integration gates remain open.
- **Next:** clarify which work is meant by N4; world rendering starts with W0, while combined rollout W3 waits for N3/H1/W1/W2.

## 2026-11-02: Vulkan feasibility review (no renderer changes)

- **Done:** inspected runtime renderer selection, widescreen patches, presenter and RmlUi host: all use OpenGL; Vulkan would require a backend migration across these layers, or GL/Vulkan interoperability. No benchmark was run and no speedup is established.
- **Open:** rendering/driver overhead has not been measured for this decision. Existing native UI work remains the active milestone.
- **Next:** profile representative town and dungeon scenes before considering a Vulkan backend; prefer native presentation work unless measured rendering cost justifies migration.

## 2026-11-02: N3 - name entry (keyboard + field) blacked out in supported mode: fixed

- **User report:** the text input field in name selection is blacked out.
- **Causes:** (1) the keyboard TextBox (slot 3, 30x10) and the entry field (slot 1) were claimed and drawn natively; the model's page-turn rule
  ("glyph above the previous one = new page, clear the journal") wiped every column of the column-major keyboard, leaving only the last one.
  (2) Even drawn correctly, the native boxes had no cursor (yellow letter arrow) or entry caret: the port draws none for TextBoxes.
- **Fix:** (1) page turn only when the new glyph is also at or left of the previous one (`Model::record_glyph`). (2) The keyboard and its field
  stay original: `text_box` callback (contents +4, set at creation) inside the keyboard code EU 0x02036AA8..0x0203975C (`sub_02037CD8`,
  `sub_02037F58`) -> not claimed (`claimed_window_impl`) and `Window::interactive` -> not in `textboxes()`. The input context (0x022A845C +4)
  marks them too but is set only after the first two map writes (19702/19703), too late (boxes stayed blank).
- **Evidence:** opening replay supported mode (`/tmp/nm7`): partner keyboard with letters, cursor and caret (19750), hero name typed (44950);
  0 vanishes. Kecleon fixture MATCH (shop boxes still native). ctest 21/21. New user checkpoint `bug-20261102-153511-45460` (150232 deleted:
  the changed claims before the checkpoint make older supported-mode dumps of the opening MISMATCH).
- **Open:** the naming screen keeps the original DS look (blue frames); a native keyboard needs its own cursor/caret drawing.
- **Next:** native keyboard (cursor position from the keyboard state) if wanted; otherwise as below.

## 2026-11-02: N3 - no one-frame flash/jump when a talk box closes or the portrait changes expression

- **User report:** closing a text box jittered for one frame and showed the original portrait frame for one frame.
- **Cause:** the portrait window has one-frame states between its stable state 3: 2 (loading, e.g. expression change) and 4 (closing, +0x29 set).
  They were not claimed (original + frame drawn) and not drawn natively (talk box re-centred without the cut-in for that frame).
- **Fix:** claimed in states 2 and 4 as well (`claimed_window_impl`); `Snapshot::portrait_changing()` + `last_portrait_` in `place_native_ui` keep
  the previous portrait (same window key) for that frame while the dialogue is shown.
- **Evidence:** per-frame shots from the post-creation checkpoint (`EOS_POST_SCRIPT=tests/eos_opening_smoke.txt`, `/tmp/pc1`): close at 45802-45805
  shows neither box nor original frame; expression change 45981 keeps portrait and box in place. Kecleon fixture MATCH, 0 vanishes; ctest 21/21.
- **Replay note:** dumps recorded before this build with portraits before their checkpoint MISMATCH. New user checkpoint (after hero naming):
  reports `bug-20261102-150232-45460` (the 144848 one was deleted).

## 2026-11-02: N3 - Explorers of Sky green palette; mirrored portraits claimed; post-creation checkpoint

- **Done:** user asked to stay with the Explorers of Sky green instead of red/black: panels deep forest green (#0d2a20), mint rim (#e8f6d2),
  leaf-green accent (#2f9e4a, plates/selection bars/floor tag), lime HP label (`native_ui.rcss`, `overlay.rcss`). Talk-box text now starts
  clear of the portrait cut-in (`game_ui.cpp`: left inset 0.34 h + 14 px with a cut-in).
- **Fixed:** a speaker portrait on the right (mirrored) was never claimed: `claimed_window_impl` rejected every window with byte +0x11 set
  (taken as "vertical"); for the portrait window 0x0202FA00 it is the mirror flag (its map cells carry the h-flip bit, same rectangle). The
  original portrait + ring stayed under the native one; visible once the portrait moved to the cut-in. Now the portrait is claimed with +0x11,
  and also in its one-frame loading state 2 (the first map fill happens there; `TMPDBG`-style trace in `suppress_text_map` showed st=2, then 3).
  **Replay note:** supported-mode dumps that show a mirrored portrait before their checkpoint now MISMATCH (guest map differs); the town dump 7893 still MATCHes.
- **Checkpoint for the user:** `~/.local/share/SkyPC/ExplorersOfSky/reports/bug-20261102-144848-45460` (opening replay `tests/eos_opening_smoke.txt` with
  `--report-at-frame 45460`, user's settings): right after hero naming, Chapter 1 beach with Piplup. Load: `build/game/skypc ROM --load-bug-state <dir>/state.sky`
  (MATCH with this build; ~1.5 min reconstruction, then Resume). Evidence `/tmp/sty13/frame_045700.png` (one portrait, text clear, 0 vanishes);
  bank fixture MATCH; ctest 20/20 without `background_audio` (the live game was playing audio).
- **Next:** user feedback on the green look in the story; then the open items of the style pass below (wait arrow, top-placed boxes).

## 2026-11-02: N3 - style pass: pixel-art look for all native windows + Persona-5-style talk box

- **Done:** every native game window (menus, bag list, moves/collection panels, battle log, TextBoxes, portrait) and the dungeon HUD
  (team cards, floor tag, map) plus the controls panel share one look: ink panels, paper rim + dark outline, hard drop shadow, square corners,
  faint scanlines, slanted red selection bar (menus/lists; translucent with a red marker on the game-coloured rich panels), pixel font
  **Jersey 10** (OFL, `game/ui/res/fonts`, LICENSING row; Pixelify Sans was tried and rejected: `5`/`S`, `B`/`G` unreadable). Styles moved
  out of `game_ui.cpp` into `game/ui/res/rml/native_ui.rcss`. Portraits/icons/ROM glyph images use nearest sampling (`pixel_art` in host.cpp).
  **Talk box:** anchored to the bottom of its screen's picture (clamped to the window), 1.12x the DS box, centred; tilted red plate + skewed
  black box behind upright text; the speaker (first run + colon icon 0x3C) is moved into a tilted name tag; with a portrait, the portrait
  is a large tilted cut-in at the box's left end (`place_native_ui`, `PortraitView::cutin`). Menu/list rows lost the `> ` text marker (the bar shows it).
- **Evidence:** Kecleon (`/tmp/sty2/frame_009400.png`), bank with name tag (`/tmp/sty4/frame_009900.png`), storage clicks
  (`tests/eos_native_ui_collection_ui.txt`, `/tmp/sty6/ui/p1..p4`: page 1/2->2/2->1/2, row 3 -> Store/Info/Exit): all MATCH, 0 vanishes.
  Beach Cave resume 1280x720 (`/tmp/sty5`): title talk box, quicksave Yes/No, HUD. ctest 21/21 (offscreen).
- **Open:** the talk box always sits at the bottom, even where the game put its box at the top; table dialogues (column layout) keep the
  game's positions inside the larger box; F1/settings windows and toasts keep the old theme (not game UI); the game's own wait/next arrow
  (OBJ) is still drawn at its DS place, not on the new box.
- **Next:** (1) user look check in a story scene (several speakers, portrait expressions); (2) move or replace the wait arrow for the
  bottom talk box; (3) native portrait ring / off-mode hash gate / later-story places as before.

## 2026-11-02: N3 - Kecleon Wares covered; close icon clickable; the other town places are story-locked in this dump

- **Done:** fixture `tests/eos_town_wares_post.txt` (Left 788 + Up = right Kecleon): goods list (orbs with item icons, prices), Buy -> Yes,
  "Thank you! Well chosen!"; MATCH, 0 vanishes (`/tmp/wa1`). Clicking the close icon (0xB) on a collection menu or the moves list is one B press
  (router action `kClose`): goods list closes, Kecleon asks "May I help you with anything else?" (`tests/eos_town_kecleon_open_post.txt` +
  `tests/eos_native_ui_collection_close_ui.txt`, `/tmp/kc5/ui/k2.png`); moves list back to the dungeon menu (`tests/eos_native_ui_moves_close_ui.txt`
  with the moves-arrows run, `/tmp/mvc/ui/c2.png`). ctest 21/21 (offscreen, serial).
- **Town map (dump `bug-20261031-025241-7893`):** Kangaskhan Storage is the westernmost shop (beyond: cliff path). Between the square and the bridge:
  Marowak Dojo (bone roof, south), Electivire Link Shop (yellow, striped counter; reached with `8360 Left 400` + Up), Chansey Day Care (pink roof, south).
  At this story point Electivire is not at the counter (A does nothing). Guild: `7920 Right 520`, `8450 Up 700` (stairs, guild, ladder floor at ~9150);
  boards: `9170 Down 35`, `9215 Left/Right 120`, Up 30, A. Job Bulletin Board: Piplup says no board jobs today; Outlaw Notice Board: scripted scene
  (Bidoof picks the outlaw), no list. Guild walk 0 vanishes.
- **Not reachable in this dump:** Link Shop, Day Care, Dojo, job board lists (need a later save; the board list is probably a collection menu with
  two glyph lines per row: then rows stay display-only via the `on_page == visible` check).
- **Next:** (1) native portrait ring; (2) off-mode hash gate vs `df49752`; (3) a later-story save for Link Shop / Day Care / boards (ask the user);
  (4) the collection list's `-` icon (0x9) and storage menu icon: find what they do (touch on DS) before making them clickable.

## 2026-11-02: N3 - native collection menu (Kecleon goods list, storage bag/storage lists)

- **Done:** the collection menu (EU UpdateCollectionMenu 0x0202CAFC, `struct collection_menu`) is claimed and drawn natively in supported mode:
  game layout from the glyph journal (`rich_html` columns: title, `(1/2)`, item colours incl. red = unaffordable, cyan `(5)`, green prices, the
  storage `1` marker, separator rules, bottom icons), a selection bar on the selected row, row click areas (`#native-coll-row-N`) while the
  list waits for input (state 3), and page buttons over the game's own arrow icons. Input stays with the guest: the router presses Up/Down + A
  for a row, Left/Right for a page. The moves-panel drawing is now shared (`Diagnostic::rich_panel`).
- **Fixed on the way:** (1) glyph 0x7F (blank digit-width padding before right-aligned prices) showed as tofu boxes; now skipped in the
  layout (the number keeps the game's x) and a space in plain text. (2) `--mix-real-input` was dropped for the whole of a `--load-bug-state`
  replay, so UI-script clicks never reached the game after the checkpoint; it now applies from the checkpoint on (replay up to it unchanged).
- **Evidence:** Kecleon run (`tests/eos_town_kecleon_post.txt`, `/tmp/cm5`): MATCH, 0 vanishes, same flow as before (money 363 -> 238, bag 9 -> 10),
  goods list like the original (`/tmp/cm1/frame_009700.png` original list vs native). Row click on Max Elixir: selection moves, description "Restores PP.",
  Buy/Info/Exit opens (`/tmp/cm4/ui/c2.png`). Storage (`tests/eos_town_storage_open_post.txt` + `tests/eos_native_ui_collection_ui.txt`, `/tmp/st4/ui`):
  page 1/2 -> 2/2 (Iron) -> 1/2 by clicking, row 3 (Sleep Seed) -> Store/Info/Exit; MATCH, 0 vanishes; layout like the original (`/tmp/stoff/frame_009900.png`).
  Moves arrows UI test still 1/2 -> 2/2 (`/tmp/mv_r/ui`). ctest 21/21 offscreen (`background_audio` only fails under `-j2`, passes alone).
- **Open:** the close (0xB) and `-` (0x9) icons and the storage menu icon in the list's bottom bar are not clickable (keyboard/pad B works);
  the game's own OBJ cursor arrow is still drawn beside the native selection bar; native boxes keep the native style (no DS glow frame).
- **Next:** (1) Kecleon Wares, Chansey day care, job boards (bulletin board / outlaw notice board are collection menus too: check rows
  with two glyph lines; then `on_page != visible` keeps them display-only); (2) clickable close icon (B) on collection/moves panels;
  (3) native portrait ring; (4) off-mode hash gate vs `df49752`.

## 2026-11-01: N3 - Kangaskhan Storage covered; N1 diagnostic panel only in shadow mode

- **Done:** fixture `tests/eos_town_storage_post.txt` (Left 960 from the square route, Up, A): Store -> Treasure Bag -> Zinc Band -> Store -> Yes,
  then leave. Native run vs original (`--set-at-frame 7900 interface.native_ui=off`): same flow, bag 9 -> 8, storage 0 -> 1; menus, Yes/No,
  dialogue, portrait, description and both count boxes (bag/storage icons) native; MATCH, 0 vanishes (`/tmp/st`, `/tmp/stoff`).
- **Fixed:** the "N1 observer" panel (window list, top right; seen as a stray "Cancel" strip in dump captures) was shown in supported mode too.
  Now only in shadow mode (`game_ui::set_diagnostic`); its click capture is off with it. Shadow-mode pilot test unchanged.
- **Seen, not changed:** native dialogue text is clearly smaller than the game's own (font = 6.8 DS px vs the DS font's ~11 px line); for the user's style pass.
  The Treasure Bag list in storage is the same paged menu as the shop goods list (0x0202CAFC), still original.
- **Next:** (1) ~~native paged menu 0x0202CAFC~~ (done 2026-11-02); (2) Kecleon Wares,
  Chansey day care, job boards; (3) native portrait ring; (4) off-mode hash gate vs `df49752`.

## 2026-11-01: N3 - Kecleon Shop covered natively; TextBoxes/help boxes in the game layout; inactive dialogue hidden

- **Town map (dump `bug-20261031-025241-7893`, checkpoint 7897):** east of the square = Duskull Bank (east exit to the crossroads); walking west
  (`8300 Down 40`, `8360 Left N`): plaza, yellow shop, river bridge (~frame 8950, map change), Kecleon Shop (Left 812 + Up = left Kecleon, items;
  Left 788 + Up = right Kecleon, Wares: orbs/TMs), then Kangaskhan storage (~frame 9300 of the walk). New fixture `tests/eos_town_kecleon_post.txt`:
  Buy -> Geo Pebble -> Yes -> again -> leave (money 363 -> 238, bag 9 -> 10). Native and original runs follow the same flow.
- **Fixed:** (1) the dialogue box stayed drawn natively while the game had it inactive (`dialogue_box_state` 0, shop goods list open): `dialogue()`
  and its claim now require state != 0. (2) TextBoxes (`.native-txt`) use `rich_html(columns)`: game colours, icons, positions (shop "Money" box
  with the cyan amount below, bank Money/Savings) instead of joined lines in a box-sized font; TextBoxes with drawable icons are now claimed
  (bag-count box "9/ 16" with the bag icon). (3) Dialogue windows used as tables (dungeon help box "Shift moves: R+pad / Switch set moves:
  SELECT": a row with a > 6 px gap) keep the game layout instead of being reflowed into one line; dialogue font now from the DS scale
  (same size for the 5-row story box, larger in shorter boxes). (4) Old item 7: dialogue/moves claims now also refuse after an unmapped
  glyph or icon (`bad_glyph`/`bad_icon`), so such a box stays original instead of vanishing. `not_drawable` removed.
- **Tooling:** `EOS_UI_WIN_TRACE=1` prints every window per capture (kind, state, rect, header bytes, text-map serial, contents+4/+8).
  The vanish trace now follows the latest claim decision and ignores inactive dialogues.
- **Evidence:** Kecleon run `/tmp/kb/frame_009800..011600` vs original `/tmp/kboff` (`--set-at-frame 7900 interface.native_ui=off`): same windows,
  same layout, MATCH; bank run MATCH, 0 vanishes; Beach Cave clear 45001 frames supported mode: 0 vanishes, story dialogue and battle log
  unchanged (`/tmp/bcn2`); Drenched Bluff moves/help box like the original (`/tmp/mvn/frame_006400.png`). ctest 21/21 with
  `SDL_VIDEO_DRIVER=offscreen`; on the live desktop `ui_smoke` times out after its settings shot even on the previous commit (environment).
- **Not native yet:** the shop goods list (0x0202CAFC, paged menu with item colours, `(5)` counts, `-`/close icons); it is drawn by the game and fits
  visually with the native boxes only partly (dark DS frame). Kecleon Wares, Kangaskhan storage, Chansey day care, job boards not run yet.
- **Next:** (1) Kangaskhan storage + Kecleon Wares post-scripts; (2) native goods list (0x0202CAFC) with page/row input like the bag list;
  (3) native portrait ring; (4) off-mode hash gate vs `df49752`.

## 2026-11-01: N3 - advanced text boxes (bank amount box, moves list) drawn with game colours, icons, rules and columns

- **Report (open item 3):** the Duskull Bank deposit/withdraw amount box showed "**363" natively. **Finding:** the game itself draws `* * 3 6 3` (0x2A
  placeholders for unused digits, one digit per 12 px column) plus per-digit underlines, a separator and the check/cross button icons (native off, dump
  `bug-20261031-025241-7893` + `tests/eos_town_bank_post.txt`, frame 10050). The box is an advanced text box (0x02030DDC, same as the moves list; state 0,
  count 0); the native moves panel squeezed the digits into one run, dropped icons/rules and drew a selection bar on it.
- **Done:** the moves panel (all 0x02030DDC boxes) now uses `rich_html(..., columns=true)` (ui/game_ui.cpp): game palette colours (replaces the 3-entry table,
  open item 4), icons, separator rules, and every item the game placed apart (gap > 2 DS px) at its own x; colour changes without a gap stay on one line.
  The selection bar only for boxes with rows (`count > 0`). The page buttons are now transparent click areas over the game's own page icons (0xE/0xF) when
  drawn, else the old `<`/`>`. Moves list now also shows the set-move check icons (0x22) and the close icon (0xB).
  Dialogue: a whitespace-only run (the space after the speaker's colon icon 0x3C before a coloured number) was dropped by RmlUi ("Duskull:363");
  now emitted as U+00A0.
- **Tooling:** `EOS_UI_GLYPH_ALL=1` prints every journal glyph/icon (`GLYPH f= slot= fn= code= x= y= adv= col=`, `ICON ... index=`) to stderr.
  `--set-at-frame` entries after a bug checkpoint are now kept in `--load-bug-state` replays (e.g. `--set-at-frame 7900 interface.native_ui=off` for the
  original look of a scene; before, all were dropped).
- **Evidence:** bank run to 10900 (MATCH, vanish trace clean): `/tmp/bk_n3/frame_010100.png` (amount box like the original), 10300 dialogue with space
  (`/tmp/bk_n4`); moves arrows UI test `tests/eos_native_ui_moves_arrows_ui.txt` 1/2 -> 2/2 -> 1/2 by clicking the game's arrow icons (`/tmp/mv_a/ui/m1..m3.png`).
  ctest 21/21 (`background_audio` fails under `-j2` load, passes alone).
- **Not checked:** the digit cursor while editing the amount (Up/Down on a digit; the game's cursor is OBJ, unchanged); other advanced text boxes
  (team/status summaries, job lists) now drawn with columns - look when they come up; the user's look.
- **Next:** (1) more town places via post-scripts (Kecleon, storage, day care, job boards) with `EOS_UI_VANISH_TRACE=1`; (2) native portrait ring;
  (3) off-mode hash gate vs `df49752`; (4) click-to-select rows on the moves panel; (5) item 7 of the handover list (dialogue claim vs failed icon lookup).

## 2026-11-01: NPCs vanished 32 px into the wide picture's left side - fixed (melonDS sprite cull)

- **Report (user):** NPC Pokemon are culled too early at the screen edges in widescreen.
- **Cause (verified):** melonDS's GL sprite setup (`GPU2D_OpenGL.cpp`, sprite list) drops a sprite at `xpos <= -width` (off the DS screen). In a wide picture the
  left side starts at `-ffcc_wide_obj`, so a 32-px NPC vanished once its OAM x passed -32 although the game still put it in OAM (the game-side culls, `eos_ground_sprite_cull`
  / `eos_obj_offscreen`, were already widened). Found with `EOS_OAM_ALL`: Treasure Town crab = OAM 0 (32x32) at x -31 drawn, -33 gone, entry present every frame.
  The right side had no such cull (x 256..256+e is mapped positive by the existing patch).
- **Fix:** `third_party/CMakeLists.txt`: the cull is `xpos <= -width - ffcc_wide_obj` when wide sprites are on (engine A, or engine B with ground layers). Ground and
  dungeon both use it. Render-only: dump replays still MATCH.
- **Evidence:** dump `bug-20261031-025241-7893` + `/tmp/npc_walk.txt` (`7920 press Right 240`, `8200 press Left 400`), `EOS_FORCE_EXTRA=42`, `tools/eos_dump_run.sh ... 8620 6`:
  before = crab gone at frame 8060 (x -33, 9 px inside the side), after = drawn until cut by the picture edge (8084); birds/crab enter and leave at both edges
  cut, no pop. ctest 21/21 (`background_audio` fails only under `-j4`, passes serially).
- **Not checked:** the user's look in play; a dungeon fight with monsters in the left side (same code path); the software renderer (no wide support at all).
- **Next:** the N3 list below.

## 2026-11-01: ground characters/statues "teleporting" at the picture edges - fixed (dungeon HUD rule ran in ground mode)

- **Report:** dump `bug-20261101-135043-16739` ("pokemon teleporting, mostly on screen edges"): Wurmple at the left edge jumps while standing still; walking right makes
  the right-side Pokemon jump; the totem statues at Treasure Town's right entrance shift while walking past.
- **Cause (verified):** the melonDS OpenGL 2D patch for the dungeon HUD (`third_party/CMakeLists.txt`, "the HUD of engine A") moves every sprite cluster that touches the
  4:3 edge (x <= 4 or >= 252, not both) out by the picture's extra width (`FfccHudEdges`) and scales it (`FfccHudScale`). It was on in ground mode too, so a character or
  statue crossing DS x 0/256 jumped 32 px outward and back. OAM itself was smooth (`EOS_OAM_ALL`: totem pieces 286 -> 250 at 1 px/frame), but in the screenshots the
  totem stood still against the background, then jumped.
- **Fix:** `wanted_video()` (main.cpp) passes `hud_edges`/`hud_scale` only in a dungeon (scale 100 elsewhere). Render-only; guest memory unchanged.
- **Evidence:** replay of the dump to frames 9184-9214 (step 2, right entrance): before = totem frozen then jumping against the rocks/bushes (`/tmp/tr_z.png`), after = totems
  move with the background into the right margin (`/tmp/tf_z.png`). ctest 21/21 (ui_smoke failed once under -j4 load, passed alone).
- **Replay tooling (new):** a dump now stores `behaviours.txt` (frame after which mirrored edges + ground sprite margin were on: 0 normally, the checkpoint frame in a
  restored session), so a dump made inside a `--load-bug-state` session replays with the right behaviours. `EOS_REPLAY_NEW=N` = on after frame N (1 = from boot);
  `tools/eos_dump_run.sh` sets 1 only for dumps without `behaviours.txt`. `EOS_RESTORE_CONTINUE=1` goes on past a MISMATCH (testing). `EOS_OAM_ALL=N` prints every
  engine A OAM entry each frame from frame N (1 = after the checkpoint).
- **Open:** this dump still MISMATCHes at 16743 even with `EOS_REPLAY_NEW=7897` (it was recorded in a session restored from dump `...025241-7893`); cause not found
  (suspects: width-change timing vs the 6-frame layout check, native-UI `lifecycle_reset` at the first checkpoint). The scene is visually the same, enough for render bugs.
  Not checked: the user's look in play; Wurmple specifically (not in view in the replay); dungeon HUD unchanged by design (still on there).
- **Closed:** user verified in play (2026-11-01, Treasure Town from dump `...025241-7893`): "verified works".
- **Replay note:** dump `...025241-7893` now MATCHes only with `EOS_REPLAY_NEW=1` (MISMATCH with the default = behaviours after the checkpoint), although the user's
  own load of it with build 8d9e036 matched by default. Dump `...135043-16739` MISMATCHes with both `EOS_REPLAY_NEW=7897` and `=1`. Open, low priority (render bugs
  still reproduce with `EOS_RESTORE_CONTINUE=1`); start by bisecting the first differing frame of the 7893 dump between the two settings.
- **Next:** the N3 list below.

## 2026-11-01: Treasure Town clouds in a wide picture - root cause fixed (melonDS squeeze overflow)

- **Closed:** user checked in play (2026-11-01): "clouds are fixed". The cloud thread is done.

- **Cause (verified):** the patched melonDS squeezes every 3D vertex into the 4:3 clip box for a wide picture (`SubmitVertex`, `third_party/CMakeLists.txt`):
  `Position[0] * 256 / (256 + 2e)` in **32 bits**. EoS's 2D-in-3D projection has w = 0x400000, so any vertex beyond x = 2w (about 128 DS px past the 4:3 edge)
  overflowed and wrapped to the other side (right of DS x 384 or left of -128). A cloud tile is 256 wide: once its left edge passed x = 128 its right edge (x + 256 > 384 = 2w) overflowed and the
  tile was drawn mirrored over [x-256, x] - a cloud suddenly appearing next to the others in the middle of the picture (the user's "clouds appear near existing
  clouds"; also the earlier "3D layer clipped at the right" note). Found with a polygon trace: tile x=200 had pre-clip x = -0.958w instead of +1.708w.
- **Fix:** the squeeze is computed in 64 bits (both branches). Placement (`eos_ground_clouds`) unchanged; it was already continuous.
- **Evidence:** single tile at x=200 (`EOS_CLOUD_TEST_X=200 EOS_FORCE_EXTRA=64`, dump `bug-20261031-025241-7893`, frame 7920): before = mirrored cloud mid-picture,
  after = tile at picture px 264-384 cut at the right edge (trace + screenshot). x=100 and x=-100 were already right. Walk replay (Right 240, Left 240, Up 60,
  `/tmp/cloud_walk.txt`, frames 7897-8600, e=64): 0 tiles appearing/vanishing/jumping inside the picture (CF trace), shadows stay at their places in the shots.
  ctest 21/21 (ui_smoke once flaky under load, passed alone and in the rerun). Guest memory unchanged (render-only fix), so dump replays still MATCH.
- **Tooling:** `EOS_CLOUD_FRAMES=1` prints the drawn tiles (`CF n vx vy cam e: i:x,y ...`) per call after the checkpoint; `EOS_CLOUD_TEST_X` now uses element 4
  (element 0 is in a parked column, so the old test drew nothing).
- **Not checked:** the user's own look in fullscreen; e=32/42 not replayed (same math); other 3D in wide pictures with far-off vertices may also have been
  mirrored before and is now right.
- **Next:** continue the N3 list (section below).

## 2026-11-01: HANDOVER - N3 after the battle log

- **State:** everything below is committed (`103ca02` + this handover). The desktop launcher runs the current `build/game/skypc`; the user plays with
  `interface.native_ui=supported`. Native in supported mode: menus, dialogue (colours + icons), bag, TextBoxes, portrait, moves list, battle log. Clouds (two sections down) are a separate open thread.
- **Fixtures for the new pieces (all read-only, ~1-6 min each):**
  - Alert box in 2 min: `EOS_UI_VANISH_TRACE=1 EOS_SAVE=scenarios/eos-drenched-bluff/start/game.sav bash tools/eos_smoke.sh tests/eos_ui_dungeon_coin.txt 6001 /tmp/c 4000 --scale 1 --no-settings --set-at-frame 1 interface.native_ui=supported --screenshot-at-frame 5700 /tmp/c/a.png`
  - Combat/scrolling: `tests/eos_beach_cave_smoke.txt` on the beach-cave save; busy battle-log frames 12450, 13500, 20500-26000 (e.g. 25780-25820 mid-scroll); dialogue with portraits 21300-22300.
  - Town: `tools/eos_dump_run.sh <dump> tests/eos_town_bank_post.txt /tmp/b 10100 100` (dump `bug-20261031-025241-7893`, user's local reports folder; ~5 min, check `memory/clock MATCH`).
- **Town walking from that dump's checkpoint (frame 7897, town square):** `Right 240` then `Up 60` = crossroads signpost (right edge); then `Left 75`, `Up 30` = Duskull Bank counter
  (A opens it). Other shops are not mapped yet: extend from these positions with screenshots every 100 frames. Hold-frames are walking distance (~1 tile per 16-20 frames).
- **Local only (git-ignored / outside the repo):** `scenarios/eos-town-user/start/game.sav` = that dump's `initial.sav` (loads in the Crew Room after Drenched Bluff, play time 1:05; usable as a
  later-story Crew Room save). Screenshots under `/tmp` are gone after a reboot; rerun the fixtures above.
- **Open, in order:** (1) user feedback on battle log/dialogue colours; (2) more town places via post-scripts (Kecleon, Kangaskhan storage, Chansey day care, guild job boards) with
  `EOS_UI_VANISH_TRACE=1`; (3) deposit number box shows "**363" natively: compare with `EOS_UI_NO_SUPPRESS=1`; (4) moves panel on `rich_html` (game palette instead of its 3-entry table);
  (5) native portrait ring; (6) off-mode guest-state hash vs pre-N3 `df49752` before a release build; (7) a claimed dialogue whose icon lookup fails still vanishes (record_icon sets
  `unsupported`, but the dialogue claim does not check it) - older behaviour, not seen in play.

## 2026-11-01: N3 - native battle log (alert box), icons and game colours in native text, Treasure Town coverage

- **Done (supported mode):**
  - **Battle log** = alert box (EU `UpdateAlertBox` 0x02030568, `Kind::Alert`, `Snapshot::alert()`, shown in states 1-3 of contents+4). Claimed like the other windows
    (`claimed_window_impl`: state 1-3, no unmapped glyph, no unusable icon `bad_icon[]`) and drawn as `#native-alert` from its journal. The game scrolls the window's
    pixels up 1/2 rows per frame (ITCM `01ff9128`/`01ff929c`, US `sub_01FF9128`/`sub_01FF929C`) and redraws the incoming message each frame; new after-hooks
    `eos_ui_scroll1/2_completed` shift the journal (`Model::scroll`, atoms leaving the top are dropped), `eos_ui_rule_completed` (EU 02026034, US `sub_02025D50`)
    records the group separator line (`RuleAtom`), and a glyph/icon/rule drawn at exactly an existing position replaces it (overdraw; fixes "aaaaaaaa" repeats).
  - **Game colours:** `Snapshot::palette` = the window palette: engine A BG1 is 8bpp; with ext palettes (DISPCNT bit 30, dungeon) slot 1 (3 if BG1CNT bit 13) bank 0,
    else the standard BG palette. Glyph colour bytes and icon pixels index it (dungeon: 23 white, 0x13 shadow black, 41 cyan). Verified in dungeon and Treasure Town.
  - **Icons natively:** `ui::set_ui_image` + `uiimg:` texture source (host.cpp); icons (Poké coin, button glyphs) are drawn from `IconAsset` pixels in the palette
    (index 0 transparent). Dialogue now uses the same row builder (`rich_rows` in `ui/game_ui.cpp`): coloured speaker names/items, inline icons, re-wrapped.
  - **Charset:** `glyph_utf8` (native_ui_model.cpp): one-byte codes are Windows-1252 (checked against the ROM font bitmaps), except BC = left arrow, BD = male,
    BE = female; Shift-JIS 81A8-81AB arrows. Male/female (no host-font glyph) and unknown codes are drawn from the ROM font bitmap. Text lines get a space at
    column gaps > 6 px ("Money: 363 Savings: 0"). Panels with absolute children need `clip: always` (RmlUi only clips scrollable overflow).
  - **Treasure Town coverage without a new checkpoint:** `tools/eos_dump_run.sh` drives a bug dump headless after its checkpoint (TESTING.md). The user's dump
    `bug-20261031-025241-7893` + `tests/eos_town_bank_post.txt`: Duskull Bank welcome, Store/Take/Info/Cancel menu, Money/Savings TextBox, deposit number box,
    store + take 363 - all native, coloured, coin icons, zero vanishes (`tools/eos_dump_run.sh` run: `/tmp/skypc-bank/frame_009100..010000.png`). The auto-resume replay no longer shows
    the "checkpoint loaded" modal (it blocked script input).
- **Evidence:** Drenched Bluff coin pickup (`tests/eos_ui_dungeon_coin.txt`, frame 5700: "Picked up the 43 (coin)."); Beach Cave clear `tests/eos_beach_cave_smoke.txt`
  45001 frames supported mode, vanish trace: 0 vanishes; rerun to 25821 with screenshots 25780-25820: scrolling rows clipped at the box edges, Kabuto/Koffing with the
  male sign, separators, coloured runs (`/tmp/bcf/check.png`). Unit tests `native_ui` (scroll/overdraw/rules/alert state/charset) pass; ctest 21/21 (one earlier
  run had a `ui_smoke` failure that passed alone and in the next full run: wall-clock UI-script timing under load).
- **Not checked:** off-mode guest-state hash vs the pre-N3 build (the new hooks only read guest memory and return early with native UI off, but the gate was not
  re-run); the item-pickup TextBox of another Pokemon (likely the same alert box - not seen in a fixture); alert box on a long multi-line message; the user's look.
- **Next:** (1) user plays supported mode in a dungeon fight and town shops; (2) `tools/eos_dump_run.sh` with new post scripts for Kecleon shop, Kangaskhan storage,
  Chansey day care, guild job boards (walk from the town square; check `EOS_UI_VANISH_TRACE`); (3) switch the moves panel to `rich_html` (palette colours instead of its
  3-entry table); (4) native portrait ring; (5) off-mode hash gate vs `df49752` before the next release build.

## 2026-10-31: HANDOVER - town clouds: remaining bug "clouds appear near existing clouds"

- **State (user, after the parked-tiles fix):** "better, no more cloud pooling in the center, but clouds still appear near existing clouds". Newest dump: `~/.local/share/SkyPC/ExplorersOfSky/reports/bug-20261031-025241-7893` (frame 7897, widths: wide 32 from 5887, narrow 0 from 6960, note "clouds3"; made with the build of commit "Clouds: do not draw parked tiles in wide mode"). Replay it with `EOS_REPLAY_NEW=1 EOS_RESTORE_AUTORESUME=1 SDL_VIDEO_DRIVER=offscreen build/game/skypc ROM --load-bug-state DIR/state.sky --ignore-bug-state-version --unpaced --mix-real-input` (+ `--screenshot-at-frame N file.png`); check for `memory/clock MATCH` first. Older dumps need `EOS_REPLAY_OLDCLOUD=1`.
- **How the clouds work (all verified in this session):** town = cloud set 1 of `ov11_022F2B28` (EU 022f34cc; hook `ov011 022f34cc instead eos_ground_clouds`, cfie_hooks.cpp). 35 elements = 7 columns x 5 rows lattice; x0 = -1152,-862,-573,-284,0,289,578 (step ~289), y0 = 0,297,594,887,1180; `param` alternates 0/0x4000 with element index parity (flip/rotation: the tile looks different per i). Position: x = x0 - vx % 1152, y = y0 - vy % 1180 (C remainders); the scroll (vx, vy) = camera x,y 1:1 + drift (vx -0.5, vy +0.25 per frame); hidden unless -256 <= x,y <= 256. The game cuts each tile at x0+1151 (its own wrap).
- **What my version does now (wide picture only, `ffcc_wide_obj > 0`; else the game's code runs):** one wrap window x in [-512-e, 640-e) for all tiles (same positions modulo 1152), columns 0-2 parked (they equal columns 4-6 + 1152), tiles not in view are not drawn (`hidden[]`), y exactly as the game. In the 4:3 region the visible set equals the game's (`EOS_CLOUD_EQUIV=1`: 0 diffs/missing/extra).
- **Likely cause of the remaining report (hypotheses, not verified):** (1) the wrap window: tiles wrap at x=-512-e..; a tile is 256 wide, so near the picture's left edge a tile can pop in at x in [-256-e, -e] while another tile is at the lattice position next to it. Check with `EOS_CLOUD_TRACE=1` (CLOUDJUMP prints a cloud jumping > 24 px while any part is in -e-260..256+e): earlier runs showed none, but the dumps with 0 <-> 32 switches were never replayed bit-exactly. (2) Lattice irregularities: col steps 290,289,289,284,289,289 and rows 297,297,293,293: a 1152 wrap against the 1156 lattice makes a 4-px seam, and the y lattice period is 1180 vs rows summing to 1180 (ok) - tiles may overlap/abut at the wrap (two tiles drawn near each other = "clouds appear near existing clouds"). (3) The game itself draws two tiles overlapping in places (alpha blended, darker). Compare with the game's own pattern in a DS-sized window at the same frame (`EOS_FORCE_EXTRA=0` vs `32`, after the checkpoint) to see if the extra clouds are real extras.
- **First steps tomorrow:** (a) replay the dump above to the checkpoint, screenshot at frames 7890-7897 and a few frames before 5887 (narrow) and after (wide) to see what appears "near existing clouds"; (b) measure with `EOS_CLOUD_LIST=1` (CLOUDAT lines: x,y of visible tiles at call 60) whether two tiles overlap; (c) if tiles overlap, make the wrap seam consistent: derive x only from `(x0[i] - vx) mod 1152` plus a per-column fixed offset so tile spacing stays ~289 across the wrap (e.g. use the unwrapped lattice position x0c + 289*k for column c, k = floor((... )/ (4*289))); (d) consider rewriting the field as ONE lattice (tile (cx, cy) at x = 289*cx - vx, y = ...) independent of the game's table, with tile texture parity chosen from the game's `param` pattern; (e) when fixed run `ctest --test-dir build`, update this file and commit.
- **Tooling available:** `EOS_CLOUD_TRACE` (CLOUDCALL/CLOUD vx vy cam e, CLOUDJUMP), `EOS_CLOUD_EQUIV`, `EOS_CLOUD_TABLE`, `EOS_CLOUD_LIST`, `EOS_CLOUD_OFF`, `EOS_CLOUD_TEST_X`, `EOS_FORCE_EXTRA=<px>` (after the checkpoint), `EOS_REPLAY_NEW`, `EOS_REPLAY_OLDCLOUD`, `EOS_POST_SCRIPT`/`EOS_RESTORE_AUTORESUME` (headless input after a dump), `EOS_OAM_TRACE`, `EOS_BG_TRACE`. A dump replay of ~15k frames takes ~5 min: run it in the background (nohup) and poll.
- **Other open items (unchanged):** pan-start slide (probably fixed by the unclamped camera, unverified), native battle log and item-pickup TextBox, talk-portrait border, left-side pop-in = characters outside the picture (not a bug), F1 not opening in a restored (--load-bug-state) session.

## 2026-10-31: parked clouds were still drawn in wide mode (fullscreen "clouds in the middle")

- **Report:** small window fine, fullscreen shows clouds in the middle that are not there in the small window (dump `bug-20261031-013426-14666`: widths switch 0 <-> 32 many times; its replay MISMATCHes with the current build, so I could not use it bit-exactly).
- **Finding (town dump 59577 forced to extra 32 after the checkpoint):** `EOS_CLOUD_OFF` (parking every cloud at x=0x400) still left a cloud-shaped patch at the left of the wide picture; skipping `Render3dElement64` for them removed it. The wide 3D layer draws a tile parked beside the picture (in a DS-sized picture the game's parked tiles at x=300 are off-screen and harmless). The set of visible cloud positions in -256..256 equals the game's (`EOS_CLOUD_EQUIV`: 0 diffs/missing/extra after the dedup).
- **Fix:** `eos_ground_clouds` does not render parked/hidden tiles (duplicates, y out of range, x beyond the picture) any more. Replaying dumps recorded before this needs `EOS_REPLAY_OLDCLOUD=1` (also for the dedup). Town dump 59577 forced to extra 32: MATCH, frame saved (`/tmp/P_32.png`). ctest 21/21.
- **Unverified in play:** user check in fullscreen vs small window.

## 2026-10-31: clouds were doubled (wrap-around lattice) - fixed

- **Finding (from the user's fullscreen dump `bug-20261031-010322-4348`, frame 4353, e=32):** the 35 cloud elements are a 7 x 5 lattice of identical tiles (x0 = -1152,-862,-573,-284,0,289,578; y0 = 0,297,594,887,1180). Columns 0-2 equal columns 4-6 modulo the 1152 period, so in my wrap-around window every tile was drawn twice (about 2x the clouds, darker overlaps = "way more clouds"). The game never shows both because it cuts each column at x0+1151. `EOS_CLOUD_EQUIV=1` confirmed my x equals the game's wherever the game shows a cloud (0 diffs), plus the duplicates (`CLOUDEXTRA`).
- **Fix:** `eos_ground_clouds` parks columns 0-2 (`i % 7 < 3`). The lattice is then the game's, without its cut-offs. `EOS_REPLAY_OLDCLOUD=1` replays dumps recorded before this (`...010322-4348` needs it with `EOS_REPLAY_NEW=1`; MATCH verified). ctest 21/21.
- **Unverified:** the look in fullscreen; the user's DS-sized window runs the game's own code (extra == 0), which pops clouds at its lattice cuts.
- **Next:** user checks; if the cloud layer still looks off, compare density/gaps with vanilla at extra == 0.

## 2026-10-31: bug dump "FAILED" (empty screenshot) fixed

- **Cause:** in display-rate presenting (`present_display_rate`) an emulated frame can show no frame at all or name the shot `...-1.png`, so the dump's `screenshot.png` stayed 0 bytes and `finish_report` marked it FAILED (`ok` needs a non-empty screenshot). Reports `bug-20261031-005915-263247` and `bug-20261031-010057-3534` have everything except the screenshot.
- **Fix:** the report waits (up to 120 tries) for a non-empty `screenshot.png`, renaming a `-1` variant if that is what was written (main.cpp, `report_shot_tries_`).

## 2026-10-31: replaying dumps made with the new ground behaviour

- Bug dumps made by a build with the mirrored map edges / ground sprite margin / clouds replay from boot WITH those behaviours (they changed guest memory during the recording). `EOS_REPLAY_NEW=1` keeps them on during the replay (`mirror_edges`, `ffcc_wide_obj` in main.cpp); without it (default) they start after the checkpoint so older dumps (town 59577) still match. Use `EOS_REPLAY_NEW=1 ... --load-bug-state DIR/state.sky --ignore-bug-state-version` for dumps made after 2026-10-30 evening; if it says MISMATCH try without.

## 2026-10-31: clouds in fullscreen (e large): not solved, tooling added

- **User report:** with a DS-sized window the clouds are perfect; fullscreen: clouds spawn in the middle and there are far more. 
- **Verified numerically:** `eos_ground_clouds` (set 1) gives continuous motion with no jump for any visible cloud at e=40 and e=96 (`EOS_CLOUD_TRACE=1`: 1314 frames at e=96, `CLOUDJUMP` none). Cloud elements are 256x256 `render_3d_texture`s translated by x,y (translation is a matrix term, not 16-bit vertices: no overflow). More clouds in fullscreen is just the bigger picture showing more of the 1152-px period.
- **Open (suspected, not proven):** the 3D layer shows nothing right of about the old 4:3 edge: A/B diff of a frame with clouds on/off at e=96 (`EOS_FORCE_EXTRA=96`, cloud mask from `/tmp/C_on.png` vs `C_off.png`) covered screen x 37..958 of 1280 and nothing right of it, although cloud elements sat at x=196 and 197 (should reach the right edge). One cloud placed with `EOS_CLOUD_TEST_X=<x>` (all others parked) is drawn at -90/100/250 but 330 was not obviously visible. So the right margin of the 3D layer looks clipped (compositor / `ffcc_wide_3d_sides`), which would make clouds appear to spawn in the middle of a wide picture.
- **Tooling:** `EOS_FORCE_EXTRA=<px>` now applies only after a bug-dump checkpoint (so the replay still matches); `EOS_CLOUD_LIST=1` (cloud x/y at call 60, element dump), `EOS_CLOUD_OFF=1` (park all), `EOS_CLOUD_TEST_X=<x>`, `EOS_CLOUD_TRACE=1`.
- **Next:** the user makes an F1 bug dump in fullscreen at a cloud pop (the dump stores the real width, so the replay reproduces their e); then compare the 3D layer's right margin with `EOS_CLOUD_OFF` and look at the 3D wide path (GPU3D squeeze / `ffcc_edge`, GPU3D_OpenGL width).

## 2026-10-30: cloud hook was never active (pointer range), now fixed

- **Bug found:** `eos_ground_clouds` rejected the scroll pointer r1=0x027e3670 (main-RAM mirror above 0x02400000: valid range is 0x02000000..0x02800000), so the game's own cloud code ran: the user's "still spawning in the viewport" was the old code. Check relaxed; with it the replacement runs (`EOS_CLOUD_TRACE=1` prints `CLOUDCALL/CLOUD vx vy cam e` and `CLOUDJUMP #i a -> b` for a visible cloud that jumps >24 px between frames: none in 360 frames after the checkpoint; town dump MATCH).
- **Scroll relation (measured):** the cloud scroll (vx, vy) = camera (x, y) 1:1 + drift (vx -0.5, vy +0.25 per frame). So clouds are fixed to the ground and drift on top of it, as vanilla. The user's "they move with the player" is not confirmed by data; if it persists, decide whether clouds should instead be independent of the camera (parallax) by changing the `vx`/`vy` used in `eos_ground_clouds` to the drift part only (needs the drift counter: vx - camera x).
- **Next:** user checks the town clouds again (spawn at the picture edge? movement?).

## 2026-10-30: Treasure Town clouds: own placement over the whole wide picture

- **Finding (supersedes the earlier "move with the camera" note):** `EOS_CLOUD_TRACE`-style trace of `ov11_022F2B28` in the town: mode (set) 1, scroll vx falls 0.5/frame, vy rises 0.25/frame, so clouds drift right/up by themselves. Cloud i is at x = T1[i] - vx % 1152, y = T1[i+35] - vy % 1180 (C remainders) and parked at 300 unless -256..256; each cloud wraps at its own x (off the 4:3 screen but inside a wide picture, hence the spawning in the middle). Literal pool at EU 022f34cc+0x3DC verified at runtime: S=02325810, 0x49C, array 02389de0, T1=02321c04.
- **Change:** `ov011 022f34cc instead eos_ground_clouds` (cfie_hooks.cpp) replaces set 1 when `ffcc_wide_obj > 0`: same positions modulo 1152, wrapped at x = -512-e / 640-e (far off both sides of the wide picture), parked beyond 256+e; y as the game; then the game's `sub_0201E7D8` per cloud (EU 0201e874) and `Render3dElement64` (0201f270) as in the original. Other sets and `ffcc_wide_obj == 0` (incl. replaying old dumps) run the game's code. The three `eos_ground_cloud_x` point hooks stay for sets 2/3. Town dump replay: MATCH at 59581; clouds cover the full width in 6 shots (`/tmp/msheet.png`); ctest 21/21.
- **Unverified:** whether it looks right while walking / no pop at the sides; sets 2 and 3 not widened beyond the +-256 limit by e.
- **Next:** user checks; then the pan-start slide and native battle log / item-pickup TextBox.

## 2026-10-30: clouds are 3D elements: range widened (unverified)

- **Finding:** town clouds are not tiles or sprites. Engine A's BG0 is the 3D layer (DISPCNT bit 3; `EOS_BG_TRACE=1` prints both engines' DISPCNT/BLDCNT: BLDCNT 3e41, alpha 12/3, BG0 blended over everything). `ov11_022F2B28` (EU 022f34cc) keeps 3 cloud sets (35/25/25 `Render3dElement64` at ov11_023892A0, 0x48 bytes each): x = table[i] - camera % period; a cloud is placed only for -256 <= x <= 256 (y likewise), else parked at x=300. The port keeps the ground 3D layer in its 4:3 place, which fits "clouds pop in/out in the middle".
- **Change:** `ov011 022f355c/022f3684/022f37d8 point eos_ground_cloud_x` (before the three `cmp r0, #0x100`): for x within `ffcc_wide_obj` beyond +-256 r0 is moved to the edge value so the test passes; the real x is stored. EU addresses derived from the US asm with the function's own offset (+0x9A4), not disassembled from EU. ctest 21/21.
- **Unverified:** stills of the town dump (`/tmp/k1.png`) cannot show popping; the user has to look. Clouds that are wider than 256 can still vanish at the +-256 limit (left cut): if so extend the lower bound by more.
- **Not done (asked):** clouds drifting in from outside the picture over the whole field. They only move with the camera (x = table - camera), no own drift; adding one means an extra per-cloud offset that grows with the frame counter.
- **Debug:** `EOS_BG_TRACE=1`, `EOS_OAM_TRACE=1`, `EOS_CULL_TRACE=1`. Also the town save from the dump loads into the bedroom (the game saves only there): not usable to reach town; use the dump replay.
- **Next:** user checks the clouds; then drifting clouds, pan-start slide, native battle log / pickup TextBox.

## 2026-10-30: saving from a bug-dump session

- **Done:** `EOS_RESTORE_SAVE_OUT=<file>` redirects in-game saves of a `--load-bug-state` session (normally read-only, memory only) to that file once the checkpoint is reached; log line `bug state: saves go to <file>`. Town dump 59577 loaded with it pointing at `scenarios/eos-town/start/game.sav` (git-ignored). Use that save later with `EOS_SAVE=scenarios/eos-town/start/game.sav bash tools/eos_smoke.sh ...` or `--save-file`.
- **Open:** F1 reportedly does not open in a restored session (cause unknown); the user has not saved yet. Clouds and the left-side pop-in are still to be investigated from a normal-session save/dump.
- **Next:** after the user saves in the town session, load that save headless (`--save-file`), screenshot the cloud spot, find the cloud layer (town map: mode 1, 2 backgrounds, ov11_022EED98).

## 2026-10-30: OAM check of the left-side character; F1 in a restored session

- **Done:** `EOS_OAM_TRACE=1` (every 30 frames after a restore checkpoint) prints OAM entries with x<0 (`OAM f= eng= #i x= y= a0 a1 a2`). Town dump after the checkpoint: a 32x32 sprite sits at OAM x=-98..-95, y=125 (engine 0) while the 16:9 picture only reaches x=-40 (`picture is 40 px wider`): the left-side character is outside the picture until the camera moves, it is not culled. Entry sprites at x=-63/-87/-55 y=-112 are off the top.
- **Likely side effect fixed by the mirrored map edge (unverified):** the old `eos_ground_camera` clamp moved the background's camera but not the sprites' (the game's own camera), so near map edges sprites and map would slide against each other when a pan starts (user note: "pokemon slide the opposite way at pan start"). The clamp no longer applies after a restore checkpoint / in normal play.
- **Open:** user says F1 does not open in a `--load-bug-state` window and clouds "pop all the time"; a bug dump cannot be triggered from outside the process (no signal/file trigger). In a restored session the checkpoint recorder may not exist; ask the user to make dumps in a normal session (launcher / Crew Room save).
- **Next:** user plays a normal session to the cloud/bird spots and makes F1 > bug dump there; replay it with `EOS_RESTORE_AUTORESUME=1 EOS_POST_SCRIPT=...`; locate the cloud layer (town map = mode 1, 2 backgrounds).

## 2026-10-30: pop-in analysis, clouds, headless replay after a bug dump

- **Done (tooling):** `EOS_RESTORE_AUTORESUME=1` (no "Resume" dialog) and `EOS_POST_SCRIPT=<input script>` (absolute frame numbers, loaded when `--load-bug-state` reaches its checkpoint) let a bug dump be driven headless: e.g. `EOS_RESTORE_AUTORESUME=1 EOS_POST_SCRIPT=/tmp/post.txt SDL_VIDEO_DRIVER=offscreen build/game/skypc ROM --load-bug-state DIR/state.sky --ignore-bug-state-version --set-at-frame 1 interface.native_ui=supported --window-size 2560x1080 --unpaced --mix-real-input` with lines like `59620 press Left 10`, `59640 shot /tmp/s1.png`, `59800 quit`. The dialog stays drawn in shots (harmless).
- **Pop-in finding:** in the town dump the two characters on the left (entities 0211356c / 021137bc, y=148) are scripted walk-ins starting at screen x=-46 / -78, i.e. just beyond the DS screen. With the wide picture they start inside it (picture 40 px wider here) and appear out of nowhere. The game's cull, the OAM margin and the map edge are not the cause (all fixed/checked; the 4 fixes stay). Not reproduced as a screenshot: in my headless runs the bird never shows within 200 frames after the checkpoint.
- **Clouds:** not sprites (the ov11_022F5460 entity list has only small characters/effects). The town map is mode 1 with 2 backgrounds (`ov11_022EED98`, 28x21 chunks, max 416x312): the cloud shadows are most likely the second background layer or tile animation. Not located yet.
- **Next:** ask the user for a bug dump taken at a cloud pop and one at the bird pop (dump has screenshot.png + inputs); to stop scripted walk-ins appearing mid-picture, either offset the spawn x in the script/actor placement by the picture's extra, or fade actors in at the picture edge.

## 2026-10-30: ground picture goes past the map edge (mirrored)

- **Done:** `eos_ground_camera` no longer clamps the camera inside the map and `map_extra_limit` no longer follows the map size (up to `kMaxWideExtra` 96 px per side). `draw_map_window` draws chunk columns outside [0, width_chunks) as the map's edge chunks mirrored (column order reversed, tile h-flip bit 0x400 toggled), so characters standing at the map edge are inside the picture. `cfie::mirror_edges` is false while a bug dump is replayed (`frames_ <= restore_frame`) so old dumps still match: town dump 59577 loads (MATCH at 59581). ctest 21/21.
- **Unverified:** the user has not yet looked at it (town, left end); mirrored scenery may look odd at cliffs/buildings; only horizontal edges (the game does not need vertical widening).
- **Next:** user feedback on the town left edge and the guild; then pan-start slide, cloud shadows, native battle log / item-pickup TextBox.

## 2026-10-30: town "pop-in on the left": most likely the picture's width cap, not a cull (hypothesis)

- **Evidence:** live town window after the user's step (`/tmp/skypc-play/town5.log`, `ENT` lines): the two characters on the left (entities 02113 56c / 021137bc, y=148) walk in from screen x=-46 / -78 while the picture is only **32 px** wider per side (`layout: picture is 32 px wider on each side`, capped by what the ground map has room for, see HANDOFF/EOS_STATUS 2026-10-27). Anything left of x=-32 is outside the picture, so a character appears when the camera/step brings it past x=-32. The game's cull (-64..320) passes them and the hook fires (`e=32`), the renderer draws sprites left of 0 (user screenshot 2 shows the bird at x ~ -17).
- **Not done / not proven:** I could not screenshot the frame before the step (headless `--load-bug-state` stops at the checkpoint, no frames run after MATCH). If this is the cause the fix is a larger picture margin at the map edge (the map layer has no tiles beyond its edge) or hiding/holding entities, not the cull hooks (`eos_ground_sprite_cull` is harmless: the function it hooks draws other objects).
- **Next:** ask the user whether a screenshot before/after the step shows the bird fully outside the left picture edge; if so decide how to treat the map edge (fill/mirror the map beyond its edge, or accept).

## 2026-10-30: ground sprite pop-in: hook fires, the culprit is elsewhere

- **Done:** user's live town window with `EOS_CULL_TRACE=1` showed `eos_ground_sprite_cull` firing with `e=32` after the checkpoint (16731 calls), so the point hook and `ffcc_wide_obj` work. Sprites at x=-45 / -13 pass the game's -64..320 test anyway: the missing Pokemon on the left is NOT culled by that test. Renderer sprite loop (GPU2D_OpenGL.cpp 1337-1353) only skips `xpos <= -boundwidth`, also fine.
- **Trace now:** `ENT <entity> x= y= flags= e=` lines, printed when an entity's x/y/flags change (hooks `ov11_022F5460` cull block), to identify which entity is the missing one.
- **Next:** read `/tmp/skypc-play/town5.log` after the user steps left: find the entity that appears at the step (x just inside the margin?); if no entity exists before the step, the game's ground-entity activation range (not draw) is the cull.

## 2026-10-30: ground sprite cull still reported after the ov11 hook (debugging)

- **Done:** `EOS_CULL_TRACE=1` logs `CULL x=<screen x> e=<ffcc_wide_obj>` from `eos_ground_sprite_cull` for every sprite tested with x<0 or >=256. Headless replay of the town dump never gets past the checkpoint (the game pauses there), so it cannot show post-checkpoint behaviour; the user's live window can.
- **Observed:** user: "still same result" (a Pokemon on the left side missing until one step is taken). In the earlier screenshots it sits at DS x of roughly -30..10, inside -64..320, so the x test I hooked may not be the culprit; the picture was only 32 px wider there (map room).
- **Next:** read `/tmp/skypc-play/town4.log` after the user's step (fires? e>0? which x?); if the hook never sees that sprite, the sprite is not created or updated by the game (ground entity activation range in ov11), look at the code that decides which entities run per frame.

## 2026-10-30: ground sprite cull inside ov11_022F5460 (game-side)

- **Done:** user screenshots (town, one step left) showed a Pokemon in the wide left side missing before the step: the game itself skips ground sprites whose screen x is outside -64..320 (US asm `overlay_11_022EE5E4.s`, ov11_022F5460, EU 022f5e00; compare block at EU 022f6058). New `point` hook `eos_ground_sprite_cull` (`ov011 022f605c`, hooks.txt) moves r1 (the x tested) to a passing value when it lies within `ffcc_wide_obj` of the range; the draw still uses the real x from the stack. Builds; town dump loads (MATCH at 59581 with `--ignore-bug-state-version`).
- **Unverified:** the user has not yet confirmed the step-left case; the EU address was derived from the US asm (+0x9A0 function offset), not disassembled from EU. y (-16..240) not widened (not needed for widescreen).
- **Next:** user confirms; if the sprite still pops, log r1 at the hook for that sprite. Then pan-start slide, clouds, native battle log / pickup TextBox.

## 2026-10-30: ground sprite margin starts after the dump checkpoint

- **Done:** the ground-mode `ffcc_wide_obj` margin now applies only for `frames_ > restore_frame`, so `--load-bug-state` dumps recorded before the culling change replay to MATCH and the fix is live afterwards. Town dump `bug-20261030-181446-59577` loads with `--ignore-bug-state-version` (build hash differs): "frame 59581, memory/clock MATCH". `EOS_NO_GROUND_OBJ=1` still disables the margin entirely.
- **Open:** the user has not yet confirmed that sprites stop popping at the edges on a pan; pan-start slide and cloud shadows are untouched.
- **Next:** user feedback; if it still pops, log OAM x of a sprite crossing the edge to find a game-side ov11 cull.

## 2026-10-30: sprite margin also for the ground engine (engine B)

- **Done:** user reported sprites still popping at the edges. The melonDS OAM patch (third_party/CMakeLists.txt, `ffcc_wide_obj`) applied to engine A only; ground maps may be drawn by either engine (`ffcc_ground_layers[engine]`). Condition is now `GPU2D.Num == 0 || ffcc_ground_layers[GPU2D.Num]`. Builds, ctest 21/21.
- **Unverified:** no pan reproduced headless; the user is testing a fresh Crew Room window (`/tmp/skypc-play/game2.sav`). If it still pops, the cull is a game-side test in ov11 (unnamed ground-entity visibility), find it by logging OAM x of a sprite crossing the edge.
- **Next:** user feedback, then pan-start slide, clouds.

## 2026-10-30: replaying old dumps vs the ground culling change

- **Done:** `EOS_NO_GROUND_OBJ=1` disables the ground-mode sprite cull margin (`ffcc_wide_obj`, main.cpp). Dumps recorded before that change (e.g. town `bug-20261030-181446-59577`) report `memory/clock MISMATCH` without it, because the margin changes which sprites reach OAM; with it they load and print MATCH (verified, frame 59581).
- **Broken / open:** the culling fix itself is still unconfirmed on a real pan (guild food scene / town); pan-start slide and cloud-shadow popping not investigated.
- **Next:** user tests a pan on the new build without the env var; if sprites still vanish look at ov11 ground-entity visibility tests. Then native battle log / pickup TextBox.

## 2026-10-30: ground sprite culling margin (unverified in a pan)

- **Change:** `ffcc_wide_obj` was forced to 0 outside dungeons (main.cpp, every 6 frames), so in guild/town both melonDS's OAM test and `eos_obj_offscreen` (sub_0201B9B0) culled sprite pieces at the DS edge while the picture was wider: matches the user's "pokemon culled before leaving the camera during pans". It is now `clamp(wide_extra, 0, 96)` in ground mode.
- **Evidence:** town dump `bug-20261030-181446-59577` renders normally (`/tmp/town.png`), ctest 21/21. NOT confirmed on a real pan: needs the guild food scene or a town camera pan, wide window; if sprites still vanish, the cut is in an ov11 ground-entity visibility test, not OAM.
- **Still open:** pan-start slide (sprites move opposite for a few frames), cloud shadows popping at DS range.

## 2026-10-30: dialogue page-turn garble fixed; user playtest notes (supported mode)

- **Fixed:** two dialogue pages drawn on top of each other (bug dump `bug-20261030-180127-11940`, replay: `--load-bug-state .../state.sky --set-at-frame 1 interface.native_ui=supported --unpaced --screenshot-at-frame 11940`).
  Cause: at a page turn the guest wipes the window without ClearWindow/02027e10, so the glyph journal kept the old page. `Model::record_glyph` now restarts the journal for Dialogue/TextBox when a glyph lands above the previous one. Screenshot checked, ctest 21/21.
  `EOS_UI_GLYPH_TRACE` is now line-buffered (it was lost on exit).
- **Open, from the user's playtest (not investigated yet):**
  - TextBox for another Pokemon picking up an item and the dungeon battle log are not native.
  - Talk portraits sometimes keep the original border.
  - Widescreen camera: during cutscene camera pans (guild food scene, other guild scenes, town) sprites are culled before leaving the camera; at the pan start sprites slide a few frames the opposite way.
  - Clouds (ground shadows) pop in and out at the old DS view range.
  - The user made a second bug dump in town (newest dir under `~/.local/share/SkyPC/ExplorersOfSky/reports/`).
- **Next:** replay the town dump for the culling/slide/cloud problems (widescreen hooks), then native battle log and item-pickup TextBox.

## 2026-10-30: menu states 0-3 / open-close transitions checked

- **Done:** `EOS_UI_VANISH_MIN=N` (default 20) sets the vanish-trace threshold. Crew Room ground run (`tests/eos_ui_ground_inventory.txt`, 9001 frames, supported, `EOS_UI_VANISH_MIN=2`):
  the only 2-capture gaps are ParentMenu slot 1 at f6202 and f7601, when the menu closes (state 4->5->9->8, `valid` 2->3). The original window is gone then too, so nothing is lost. Menus are drawn in states 0-9 (`state<=9`); only input needs state 4.
- **Open:** later-story coverage (needs a user checkpoint), moves-panel row clicks, native portrait ring, real theme, two simultaneous menus.
- **Next:** ask the user for a Treasure Town checkpoint, then run the vanish trace there.

## 2026-10-30: handover (N3 state)

- **State:** see the first bullet of HANDOFF.md: N3 supported mode draws menus, dialogue, bag list, TextBoxes, portrait and the moves list natively, with page arrows, hover and disabled styling;
  gates (ctest 21/21, off-mode state hash vs pre-N3, vanish scans of three scenarios) pass. Everything is committed in `port/`.
- **Open:** menu states 0-3, later-story coverage (needs a checkpoint from the user), moves-panel row clicks, native portrait ring, a real theme.
- **Next:** read the HANDOFF N3 bullet, then run `EOS_UI_VANISH_TRACE=1` on any new scenario before adding a window class.

## 2026-10-30: native page arrows on the moves panel

- **Done:** the moves window (0x02030DDC) is `actionable` while its state is 23 and pages 1..16 (`EOS_UI_MOVES_TRACE=1` prints state/page/pages: state stays 23 even while the
  action submenu has focus), so `Snapshot::target()` returns it only when no other interactive window exists; with the action submenu open there are two, target() is null and
  page actions are refused (no press can reach the submenu). `<` / `>` buttons at the panel's bottom right queue the existing `kPagePrev/kPageNext` D-pad Left/Right action.
  Evidence: `tests/eos_native_ui_moves_arrows_ui.txt` with `tests/eos_ui_dungeon_inventory.txt` (Drenched Bluff, `--mix-real-input --ui-script ... --ui-shots`): 1/2 -> 2/2 (Piplup's moves)
  -> 1/2 (`/tmp/skypc-ma/ui/m1..m3.png`). ctest 21/21.
- **Open:** row selection by click on the moves panel (rows are empty; guest selection moves with D-pad only); the P button / close box icons are not drawn natively (B cancels).
- **Next:** menu states 0-3, later-story saves (ask the user for a checkpoint), reuse `runs()` for status/summary windows.

## 2026-10-30: nested windows and disabled row verified on the Crew Room ground menu

- **Done:** `tests/eos_ui_ground_inventory.txt` on the guild save (9000 frames, supported, vanish trace): zero persistent vanishes. Screens: root menu with the greyed "Job List" row
  (disabled style seen for the first time, `/tmp/skypc-gn/frame_005700.png`); native bag list + native item-action menu (Give/Trash/Info/Exit) together
  (`frame_006900.png`): two simultaneous native windows work because the list and the menu come from different accessors (`list()` and `menu()`).
- **Trace change:** `EOS_UI_VANISH_TRACE` ignores claimed windows with no glyphs and no icons (empty TextBox/Dialogue; the original draws nothing for them either), which had caused
  two false positives (slot 4 TextBox f5602, f7405).
- **Open:** two *menus* at once (`menu()` returns null when two Simple/ParentMenus are drawable) not seen yet; moves-panel arrows/clicks; menu states 0-3; later-story saves.
- **Next:** later-story coverage (Treasure Town, shops, Kecleon) needs new saves: ask the user for a checkpoint or script one; then moves-panel arrows and menu states 0-3.

## 2026-10-30: N3 gate items: ParentMenu cancel verified, disabled-row style

- **Done:** `tests/eos_native_ui_title_cancel.txt` (title input + Down/A on "Other" at f3605/3612, B at f3800, supported mode, `EOS_UI_RESULT_TRACE=1`, 4000 frames):
  Other chosen f3612 state 5 -> 9, submenu open f3624, B at f3800: `has=1 cancelled=1 cancel_value=1` (terminator row), state 8, back to the title menu at f3812 with "Other"
  still selected; native title menu redrawn (`/tmp/skypc-tc/frame_003900.png`). Native menu rows get a `disabled` class (grey, no hover, click already refused). ctest 21/21.
- **Not verified:** a disabled row on screen (no fixture reaches one yet: look for a greyed entry in the ground root menu or shops); gamepad focus uses the guest selection (yellow `>`),
  which is the same as keyboard/pad navigation, so no separate focus style is needed.
- **Open vs the N3 gate:** nested menus on one screen (menu() draws only one drawable menu: with two it returns null and both stay claimed -> check with the vanish trace), mouse click on
  moves-panel arrows, menu states 0-3.
- **Next:** nested-menu case (two simultaneous drawable menus), moves panel arrows/clicks, menu states 0-3, later-story saves.

## 2026-10-30: native moves list (coloured text panel from the glyph journal)

- **Approach changed:** no RAM move table needed. The journal already has header and rows with a colour byte per glyph and exact positions, so a generic coloured-run renderer
  draws the 0x02030DDC window: `Window::fn`, `Snapshot::moves()` (screen 0, glyphs, no unmapped glyph) and `Snapshot::runs()` (contiguous same-colour stretches), selection from
  contents +0xC0 (line 0 = header, then one line per move), `#native-moves` in `ui/game_ui.cpp`, claim `fn==0x02030DDC && !bad_glyph[slot]` (icons alone no longer block this window).
- **Colours:** the glyph trace prints the colour byte in DECIMAL: 23 normal, 28 hero name (blue), 32 move names/PP (green). Only these three are mapped; others fall back to white.
- **Evidence:** `/tmp/skypc-vb/n1.png` (moves 1/2) and `n2.png` (with the native Use/Set/Shift/Info/Exit menu beside it), Drenched Bluff, `tests/eos_ui_dungeon_inventory.txt`; vanish trace clean; ctest full suite passes.
- **Open:** the window's icons (page arrows, P button, close box, bullets) are dropped, so there are no native page arrows or click targets on this panel (paging stays guest D-pad);
  the action menu result flow is unchanged; other palette indices need mapping when seen.
- **Next:** native arrows/click for the moves panel (needs it to count as an actionable target), menu states 0-3, later-story saves for coverage, and reuse `runs()` for other coloured windows (status, ground info).

## 2026-10-30: native menu growth stops at sibling windows

- **Done:** in supported mode the menu's 1.6x growth (bottom-right anchored) now steps down by 0.1 to 1.0 until its rectangle no longer intersects any other window of the same guest
  screen in the snapshot (`place_native_ui`, main.cpp). Move-actions menu: ~1.2x, no longer covering the moves box or help box (`/tmp/skypc-vb/m4.png`). ctest full suite passes.
- **Open:** the check uses DS rectangles of all windows, including empty or invisible ones, so a menu can stay smaller than necessary; the title menu (no neighbours) still grows 1.6x.
- **Next:** structured move list from RAM, menu states 0-3, later-story saves for coverage.

## 2026-10-30: native menu labels decode Shift-JIS arrows

- **Finding:** `EOS_UI_LABEL_TRACE=1` (new) prints raw menu labels. The move-actions menu labels are plain ASCII plus Shift-JIS arrow pairs (`81 AA` = up, `81 AB` = down;
  `81 A8` right, `81 A9` left), not `[..]` colour tokens as I guessed.
- **Done:** model decodes those four pairs to UTF-8 arrows; `claimed_window_impl` accepts the same bytes (the two must stay identical). The Use/Set/Shift/Info/Exit menu now draws
  natively (`/tmp/skypc-vb/m3.png`); vanish trace clean on `tests/eos_ui_dungeon_inventory.txt` frames 6800-6900; ctest full suite passes.
- **Open:** the native menu (1.6x grow, bottom-right anchored) covers part of the original moves box beside it; other `81xx`/multi-byte labels still keep the menu original.
- **Next:** structured move list from RAM, menu states 0-3, later-story saves for coverage, a placement that does not overlap sibling boxes.

## 2026-10-30: Drenched Bluff scan: move-actions menu vanished; claim now mirrors the model's row safety

- **Found:** vanish trace on `tests/eos_ui_dungeon_inventory.txt` (Drenched Bluff save, 11000 frames): one persistent vanish, ParentMenu 0x0202AEF0 slot 3 from f6802 (the Use/Set/Shift/Info/Exit
  menu opened from the moves list). It passed the claim (flags, count) but the model rejected it (`drawable` false: a label has a byte outside 32..126 or a `[` token, the coloured shift arrows), so
  the original was suppressed and nothing was drawn. Screenshot before the fix: `/tmp/skypc-vb/m.png`.
- **Fix:** `claimed_window_impl` now applies the model's row checks (items pointer range, state <= 9, selected < count, every label plain printable ASCII without `[`). After: `/tmp/skypc-vb/m2.png`
  shows the original menu, zero VANISH lines. ctest full suite run (see commit).
- **Trap:** claim rules and `drawable` must stay identical for menus; any new `safe` condition in `native_ui_model.cpp` needs the same test in `claimed_window_impl`.
- **Next:** structured move list + a native action menu with `[..]` token handling (strip colour tokens, map arrow glyphs); menu states 0-3; later-story saves for coverage.

## 2026-10-30: coverage scan of the full new-game replay: no real vanishes left

- **Done:** `EOS_UI_VANISH_TRACE=1` over `tests/eos_opening_smoke.txt` (64500 frames, supported mode, `/tmp/skypc-vn/run.log`): only two persistent claimed-but-undrawn windows,
  both slot 0 Dialogue (0x0202F77C) at f6381 and f8183 with zero glyphs. With `EOS_UI_NO_SUPPRESS=1` the original draws nothing there either (f6410, red backdrop only), so they are empty
  boxes between texts, not vanishes. The earlier keyboard TextBox bug is the only real one the scan has found; it is fixed.
- **Open:** the scan covers the opening story, quiz, naming, the first Beach Cave floors and the guild only. Not covered: Treasure Town / later story maps, shops, Kecleon, the
  Wonder Mail/mission boards, dungeon item menus beyond the bag.
- **Next:** (1) extend coverage with a longer save (Drenched Bluff / later) and run the vanish trace on it; (2) structured move list from RAM (needs the team move table address);
  (3) menu states 0-3 (menus while opening/closing).

## 2026-10-30: vanish trace now filters one-frame gaps

- **Done:** first full new-game run gave 70 `VANISH` lines (dialogue 0x0202F77C x17, portrait 0x0202FA00 x31, SimpleMenu 0x0202B8BC x13, TextBox 0x0202FD50 x8...), but each
  was logged when a gap began, so one-frame gaps at window creation (claim precedes the first journal commit) were mixed in with real vanishes. `EOS_UI_VANISH_TRACE` now logs
  only a claimed window that stays undrawn for 20 captures in a row (`VANISH f=<start> slot fn (undrawn for 20 captures)`).
- **Open:** re-run in progress (`/tmp/skypc-vn/run.log`, PID in `/tmp/vn.pid`); the persistent lines are the real vanish bugs to fix.
- **Next:** read the filtered lines, fix each, then the structured move list and menu states 0-3.

## 2026-10-30: vanish trace added; move list is not glyph-drawable; coverage run pending

- **Done:** `EOS_UI_VANISH_TRACE=1` logs `VANISH f=<frame> slot=<n> fn=<addr>` whenever a window the port suppressed (`claimed_fn[slot]`, set in `claimed_window`,
  cleared with the slot) has no native counterpart in the snapshot (menu/list/dialogue/portrait/textboxes). Built; first use is the full new-game replay
  (`tests/eos_opening_smoke.txt`, 64500 frames, `/tmp/skypc-vn/run.log`, PID file `/tmp/vn.pid`): result not read yet.
- **Finding:** the paginated move list (AdvancedMenu 0x02030DDC, Drenched Bluff `tests/eos_ui_dungeon_inventory.txt`, frames 6400-8000) stays original and correct: it has coloured
  names, PP counters, a pointer icon, arrows and button icons, which the glyph journal cannot represent. A native version needs structured move data from RAM (names, PP, flags).
- **Next (user chose "all"):** 1) read the VANISH lines from `/tmp/skypc-vn/run.log` and fix each claimed-but-undrawn window; 2) structured move list from RAM;
  3) menu states 0-3 (menus while opening/closing).
- **Trap:** wait for a background run with `while kill -0 $PID`, never `pgrep -f` on a pattern in your own command.

## 2026-10-30: native page arrows on multi-page lists

- **Done:** `<` / `>` buttons in the native list title (shown when pages > 1, hover-styled). A click queues `Action{row=kPagePrev/kPageNext}`; the router sends one ordinary
  D-pad Left (32) / Right (16) press (the bag pages with the D-pad, not the shoulder buttons: first try with L/R bits 512/256 did nothing) and the guest turns the page.
  Evidence: `tests/eos_native_ui_bag_arrows.sh` (+ `_ui.txt`): Next 2/3 -> 3/3; Prev 2/3 -> 1/3 -> 3/3 (wraps, like the guest). ctest native_ui/ui_smoke pass.
- **Trap:** the bag fixture's own input script presses Right at 6400/6800, so a UI script that runs past 6800 sees an extra page turn.
- **Open:** arrows only for the ov10 inventory list; other paged menus (AdvancedMenu 0x0202C058 etc.) are not drawn natively yet.
- **Next:** menu states 0-3 panel, native AdvancedMenu/paged move list (0x02030DDC), ground/story coverage with the new-game trace.

## 2026-10-30: native hover styling, portrait frame

- **Done:** `:hover` highlight (`#3a52b8`, pointer cursor) on native menu and list rows; portrait frame now 3dp light blue with rounded corners. Evidence: title menu with
  `hover:[id=native-yn-1]` (`/tmp/skypc-hv/shots/hover.png`, "Other" highlighted, "New Game" keeps the selection colour). ctest native_ui/ui_smoke/bug_report pass.
- **Trap:** `--ui-script` screenshots go to `--ui-shots DIR`, not `--shots`.
- **Open:** no native page arrows (L/R only via guest input), no gamepad-focus style distinct from selection, original portrait frame ring still drawn, theme is placeholder blue.
- **Next:** menu states 0-3 panel, page arrows via injected L/R, ground/story coverage with the new-game trace.

## 2026-10-30: off-mode regression gate vs pre-N3 build passes

- **Done:** built df49752 (pre-N3) in a throwaway worktree (`git worktree add /tmp/skypc-pre df49752`, melonDS symlinked, ~10 min build), ran `tests/eos_resume_smoke.txt`
  9001 frames with `--frame-hash` on it and on the current build (native_ui off, `--no-settings`, 1280x720, beach-cave save): guest `state_hash` identical on all 9001 frames.
- **Picture hash is not a gate:** it differs on ~2300 frames even between two runs of the same current build (2314 vs 2290 against pre-N3): the host overlay (team cards, HUD)
  animates by wall-clock. Compare `state_hash` only.
- **Trap:** do not wait with `until ! pgrep -f "<pattern>"` inside a Bash call: the pattern matches the waiting shell's own command line and the loop never ends. Wait on a PID or an output file.
- **Next:** styling pass (hover/focus/page arrows, portrait ring), ground/story coverage with the new-game trace (`/tmp/ng.trace` style runs), menu states 0-3.

## 2026-10-30: portrait state machine (corrects the previous entry)

- **Finding:** `EOS_UI_PORTRAIT_TRACE=1` (new) prints the Portrait window state per frame. Contents+4: 3 = shown (stable), 2 = one-frame reload on an expression change
  (+0x28=1), 4 = hiding (+0x29=1), 0 = closed. At 38374-38603 the state stays 3, so the claim holds; the "original portrait returns at 38440" in the last entry was
  wrong: the native image stays, and the original's animated blue frame ring (a separate producer, not suppressed) is drawn around it from ~38385 on
  (`/tmp/skypc-pt3/b.png` zoom). Native image sits inside the ring.
- **Open:** (1) the ring is original graphics; suppress its producer for a fully native portrait, or draw a native ring. (2) state 2 lasts one frame per expression
  change: the claim/model drop it, so the original portrait may flash one frame; treat state 2 as visible if seen. (3) native border is a thin white CSS frame.
- **Next:** styling pass (hover/focus/page arrows, portrait ring), off-mode hash vs pre-N3 build (build df49752 in /tmp), then ground/story coverage with the new-game trace.

## 2026-10-30: native portrait drawn in supported mode

- **Visibility finding:** at 38374 the portrait window is only just created (map write flag=1 then 0); the image appears ~11 frames later (38385, 38440
  screenshots), so "nothing shows" at 38374 was the creation frame. The map-write `flag` does not separate cases.
- **Done:** `Snapshot::portrait()` (screen 0, Kind::Portrait, state 3 and +0x29 clear, only while a Dialogue is shown), claim rule for 0x0202FA00 with the same
  state test, `PortraitView` + `#native-portrait` (kaomado key from `PortraitTable::resolve`, mirror/expression included). Evidence `/tmp/skypc-pt3/{a,b,c}.png`:
  Piplup at 38374 (native), Shinx mirrored at 43250 (native).
- **Open:** at 38440 the original portrait (animated blue frame) shows again: the claim/model test (state 3, +0x29) is false there, so the original is not suppressed
  (consistent, no vanish). Border is a plain CSS frame, not the DS animation. Only screen-0 portraits; a Portrait outside a Dialogue stays original.
- **Next:** find why state/+0x29 leaves the stable window state around 38440 (portrait animation phase?) and keep the native one through it; styling pass; off-mode hash vs pre-N3 build.

## 2026-10-30: portrait visibility investigation started (no result yet)

- **Done:** dialogue icons checked: the icons in screen-0 dialogue are page-wait markers (13x13, 3x3), so the native box loses no text; left as is.
  `EOS_UI_MAP_TRACE` lines now carry the frame (`MAP f=<frame> slot=...`) so text-map writes of the portrait window (fn 0x0202FA00, 5x5 cells at rect 2,9 / 25,9)
  can be matched to screenshots. First trace: the write's `flag` (entry[1]) alternates 0/1 per window, meaning not yet established.
- **Open:** whether `flag`/the map writes give a visibility signal that separates frame 38374 (asset retained, nothing shown) from frame 43250 (portrait shown).
  Re-run: `EOS_UI_MAP_TRACE=1 ... tools/eos_smoke.sh tests/eos_opening_smoke.txt 38500 /tmp/skypc-pt 250 --no-settings --scale 1 --set-at-frame 1 interface.native_ui=supported`,
  then `grep "^MAP" /tmp/skypc-pt/run.log | grep fa00` (a 43250 run needs 43300 frames).
- **Next:** decide the signal, add portrait to the snapshot + native draw (portrait_table key), claim rule for 0x0202FA00; then styling, off-mode hash vs pre-N3 build.

## 2026-10-30: TextBox vanish bug found (nickname keyboard) and fixed

- **Found:** full new-game replay (`tests/eos_opening_smoke.txt`, 64500 frames, supported mode, `EOS_UI_GLYPH_TRACE`): at frame 19750 the name-entry keyboard
  (screen-0 TextBox, slot 3, 90 glyphs + 1 icon) was claimed (original suppressed) but `textboxes()` rejects icon boxes, so it vanished
  (`/tmp/skypc-ng/frame_019750.png`). Beach Cave B2F transition (`/tmp/skypc-bc`) has no area-name window; the dungeon floor banner is not a TextBox.
- **Fix:** `not_drawable[slot]` in `native_ui_bridge.cpp`: set on any icon or unmapped glyph, cleared on slot create/clear; `claimed_window` never claims a TextBox
  with it set. Verified `/tmp/skypc-ng2/frame_019750.png` (keyboard visible, original). ctest native_ui/resume/bag pass.
- **Trap:** a box first written before its icon is drawn is claimed once (cells zeroed), then unclaimed on the rewrite; watch for a one-frame flicker.
- **Next:** portrait visibility, styling, off-mode hash vs pre-N3 build; scan the rest of the new-game trace (`/tmp/ng.trace`) for other vanishing boxes (Dialogue with icons: `dialogue()` does not reject icons).

## 2026-10-30: all screen-0 TextBoxes drawn (up to 4), line breaks kept

- **Done:** `Snapshot::textboxes()`; `#native-txt0..3` with `white-space: pre-wrap`, one guest glyph row per line. Load confirmation (frame 3900,
  `/tmp/skypc-n3U/frame_003900.png`): Adventure Record box lines + the "OK to resume the saved adventure?" prompt (previously vanished as only the first box drew).
  ctest native_ui passes.
- **Open:** icon boxes still vanish (claim unconditional); area-name box not checked; no colours.
- **Next:** area-name/icon box check, portrait visibility, styling, off-mode hash vs pre-N3 build.

## 2026-10-30: native TextBox (description box) drawn in supported mode

- **Done:** `Snapshot::textbox()` (screen 0, Kind::Text 0x0202FD50, plain glyph journal, no icons), claim rule in `claimed_window` (every 0x0202FD50 window),
  placement in `place_native_ui`, element `#native-txt` in `ui/game_ui.cpp`. Evidence: `tests/eos_native_ui_bag_pages.sh /tmp/skypc-n3T`, `frame_006500.png`
  shows the bag with native "Fills the Belly somewhat." box. ctest 21/21 (trace-OFF build).
- **Open / trap:** the claim is unconditional by function pointer (made at text-map time, before icons/colours are known), but `textbox()` rejects boxes
  with icons or an unsupported raster: such a box would vanish. Not seen yet; check area-name and load-confirmation boxes (frames 3804-4202) and tighten the claim.
  Only the first TextBox is drawn. Colours are not styled.
- **Next:** check other TextBox sites for vanishing, portrait visibility, hover/focus/page-arrow styling, menu states 0-3, off-mode hash vs pre-N3 build.

## 2026-10-30: bug_report test fixed (UI-script timing, not code)

- **Cause:** on this fast machine `--unpaced` runs frames much faster than the F1 menu's wall-clock open animation, so `wait:30` (frames)
  clicked `bug-dump` / `take-screenshot` before the menu was ready ("timed out waiting for sel=[id=bug-description]", then "standalone
  screenshot ... not created"). Not N3, not FFCC_TRACE_ENTRY (the earlier note blaming the flag was wrong); it failed at 9363f14 and df49752 too.
- **Fix:** `tests/eos_bug_report_ui.txt` adds `sleep:800` after each `key:F1` (wall-clock) and `sleep:500` after the screenshot click.
  `ctest -R bug_report` passes (17 s) in the trace-OFF build `/tmp/skypc-build-notrace`; full ctest in that build: 21/21 pass.
- **Trap:** any `--ui-script` that opens F1 needs `sleep:` (not just `wait:`) before clicking menu items on a fast GPU.

## 2026-10-30: bug_report failure is not N3 and not the trace flag

- **Done:** trace-OFF build in `/tmp/skypc-build-notrace` (`cmake -S . -B ... -G Ninja -DSDL_X11_XSCRNSAVER=OFF -DFFCC_TRACE_ENTRY=OFF -DFFCC_BUILD_TESTS=ON -DFFCC_ROM=...`).
  `ctest -R bug_report` still fails there ("ui-script: timed out waiting for sel=[id=bug-description]", 92 s; menu.png shows only the F1 menu bar over a
  black game at frame 1000), with offscreen and with the real display, and **also at the pre-N3 commit df49752**. So the earlier "passes in a
  trace-OFF build / fails only with FFCC_TRACE_ENTRY" note (entry for 9363f14) no longer holds on this machine today; cause unknown (the
  F1 menu-bar `bug-dump` click does not open the description modal). N3 changes are ruled out as the cause.
- **Open:** find why `click:[id=bug-dump]` no longer reaches the modal (try `--shots` at each step, check recent F1/menu_bar changes, e.g. the
  F1 display-menu commit before N2); 20/21 other ctests pass.
- **Next:** debug bug_report on its own (bisect df49752 backwards with the /tmp build dir: incremental rebuilds are fast), then native TextBox, portrait, styling.

## 2026-10-30: N3 regression gates

- **Done:** full `ctest` (21 tests, offscreen): 20 pass; `bug_report` fails with the known `FFCC_TRACE_ENTRY=ON` trap ("ui-script: timed out
  waiting for sel=[id=bug-description]", build/ has the flag ON) - not re-verified in a trace-OFF build dir.
- **Done:** off vs shadow, 9001 frames of `tests/eos_resume_smoke.txt` (beach-cave save, 1280x720, `--frame-hash`): guest `state_hash` identical
  on all 9001 frames (shadow never alters guest state); picture hashes differ on 8101 frames (host diagnostic overlay is in the hashed picture).
  Not run: off-mode vs the pre-N3 build (needs a baseline build), supported mode is expected to differ (it zeroes suppressed text-map cells).
- **Next:** trace-OFF build dir for bug_report; pre-N3 baseline hash comparison for off mode; then native TextBox, portrait, styling.

## 2026-10-30: multi-page bag (20 items, 3 pages) drawn and clickable

- **Done:** `tests/eos_native_ui_bag_pages.sh OUTDIR` pokes 18 Apples (id 109) into the EU bag at frame 6100 (`--poke-at-frame`; BAG_ITEMS
  0x022A4164, 6-byte items: flags, held_by, quantity u16, id u16) -> count 20, visible 8, pages 3. Findings: inventory context +0xCC page,
  +0xD0 pages, +0xC4 visible (4 on the last page), +0xD4 total count; the journal title carries the page ("Treasure Bag(2/3)"); journal rows
  = rows on the current page. Rows/actionable now follow the current page (any pages 1..64, rows <= visible, state 3), so clicks work on
  every page; the native "Page n/m" footer is gone (title has it); row height is constant (>= 8 rows).
- **Evidence:** `EOS_UI_INV_TRACE=1 tests/eos_native_ui_bag_pages.sh /tmp/skypc-n3D` (Right at 6400 and 6800, Left at 7200): page 1/3->2/3
  (`/tmp/skypc-n3D/frame_006500.png`, 8 Apples) -> 3/3 (`frame_006900.png`, 4 Apples, visible=4) -> 2/3. Click fixture
  `tests/eos_native_ui_bag_pages_ui.txt` (+ `eos_native_ui_bag_pages.txt` input, same poke args): click native row 3 on page 2 at f6450 ->
  sel 1,2,3 (f6459-6467) -> state 5 at f6471. ctest 6/6.
- **Open:** no native page arrows (L/R paging only via guest input); item icons/quantities not drawn; Sort (Select), Info (Start) untested;
  stacked/held-by markers not drawn; description box still original.
- **Next:** native TextBox boxes (description/area name) with a creation-time claim, portrait visibility, hover/focus styling and a real
  styling pass, then N0 hash gate / bug_report ctest / off-mode hash regression (not re-run since N3 started).

## 2026-10-30: native inventory rows are clickable; dungeon bag checked

- **Done:** ov10 inventory windows in the idle state (**state 3**, not 4: cf. `IsInventoryMenuState3`; 5 = item chosen, 8 = closing) with a single
  page, `visible == count <= 16` and a journal of exactly count+1 lines get synthesized `rows` (label = journal line) and become actionable, so
  `target()`, the router (D-pad to the row, then A) and click listeners on `#native-list-N` work. Fixture `tests/eos_native_ui_bag_ui.txt`.
- **Evidence:** ground bag, `--input-script tests/eos_ui_ground_inventory.txt --ui-script tests/eos_native_ui_bag_ui.txt` (supported, 960x720
  --scale 1, 6560 frames): click on native row 1 at f6400 -> `sel=1` f6409, state 5 f6413 (item chosen), native Give/Trash/Info/Exit opens,
  original description box shows the bow text (`/tmp/skypc-n3B/shots/after.png`). Dungeon bag (`tests/eos_ui_dungeon_items.txt`,
  Drenched Bluff save) draws the same native list over the dungeon scene (`/tmp/skypc-n3A/frame_006600.png`). ctest 6/6.
- **Open:** only 2-item bags exist in the fixtures: multi-page bags (pages>1, Left/Right paging) are not clickable and not paged natively;
  `EOS_UI_INV_TRACE` dumps parse; diagnostic panel shows only the first 8 rows. Description TextBox, area name, portrait still original.
- **Next:** multi-page bag fixture (needs a save with >N items), native TextBox boxes (needs creation-time claim data, see note below), portrait,
  hover/focus styling, real styling pass.
- **Note (TextBox):** claiming 0x0202FD50 boxes by update fn alone would also take icon/colour boxes (rank card, coin); the claim hook cannot see
  the glyph journal, so a safe rule needs per-window data from the creation path (text map write happens after glyphs are drawn: check the
  guest tile buffer or journal there).

## 2026-10-30: native ov10 inventory list (Treasure Bag)

- **Done:** EU 0x022BD7B4 (ov10 UpdateInventoryMenu) windows are claimed (only while overlay 10 is loaded: bridge keeps the captured overlay mask)
  and drawn natively from the glyph journal: line 0 = title, following lines = rows of the current page, selection = context +0xC0 (same
  input-context layout as the menus: +0xC4 visible, +0xCC page, +0xD0 pages, +0xD4 count, +0x19C state). `Snapshot::list()`, third Placement,
  `#native-list` in game_ui.cpp. Entries come from a guest callback (`get_entry`), so the journal is the only safe text source.
  `EOS_UI_INV_TRACE=1` dumps the parse/lines.
- **Evidence:** `EOS_SAVE=scenarios/eos-guild/start/game.sav tools/eos_smoke.sh tests/eos_ui_ground_inventory.txt 7700 /tmp/skypc-n3z 200
  --no-settings --scale 1 --set-at-frame 1 interface.native_ui=supported`: f6600 native Treasure Bag (Zinc Band selected, Silver Bow), original
  hidden; f6800 native item-action menu over it. ctest settings/native_ui/layout 6/6.
- **Open:** item icons/quantities/page-arrow icons live in raster icons (not drawn; "Page n/m" text instead), only the ground bag (2 items)
  seen: scrolling/paged bag, dungeon bag (tests/eos_ui_dungeon_items.txt), sorting and no-input-click support (inventory rows are not clickable,
  `target()` ignores Inventory rows) untested. Description TextBox (0x0202FD50) still original. Panel alpha looks lower than the CSS (#..f2).
- **Next:** dungeon items fixture + paged bag check, row clicks for Inventory, native TextBox boxes (description/area name), portrait.

## 2026-10-30: ground team-info window classified; native ground menu clickable

- **Done:** EU 0x022FF944 (ov11 ground team-info box, the `Unknown` 0:3 that blocked `target()`) is `Passive` while overlay 11 is loaded.
  `target()` is now non-null in the Crew Room, so native rows take clicks there. New ui fixture `tests/eos_native_ui_ground_ui.txt`.
- **Evidence:** `tests/eos_ui_ground_inventory.txt` input + that ui script (Crew Room save, supported, 960x720 --scale 1, 6300 frames):
  click on native row 1 (Team) at f5809 -> `result f5813 state=5 has=1 chosen=3`; chosen values: Items 2, Team 3. `/tmp/skypc-n3x/shots/`.
- **Open:** 0:4 `TextBox` 0x0202FD50 (static text boxes incl. area name/help) are Kind::Text, not interactive, still original. Inventory list
  (ov10), description box, menu states 0-3 (rows drawn from state<=9 already), portrait, styling remain.
- **Next:** Inventory (ov10 0x022BD7B4) adapter, native TextBox (Kind::Text) boxes, portrait visibility, styling/hover.

## 2026-10-30: native ground root menu + item-action ParentMenu; claim/draw mismatch fixed

- **Bug found/fixed:** in the Crew Room the claimed ground root ParentMenu was hidden with NO native menu drawn, because `Snapshot::target()`
  is null whenever any interactive window (here an `Unknown` 0:3) is not actionable, and rows were only parsed in state 4 (the nested item
  menu vanished in state 5). New `Window::drawable` (rows parse safely, valid==2, state<=9) and `Snapshot::menu()` (the one drawable
  Simple/ParentMenu) now drive drawing and placement; `actionable`/`target()` (state 4, no unknown interactive windows) still gate input only.
- **Evidence:** `EOS_SAVE=scenarios/eos-guild/start/game.sav tools/eos_smoke.sh tests/eos_ui_ground_inventory.txt 7700 /tmp/skypc-n3v 200
  --no-settings --scale 1 --set-at-frame 1 interface.native_ui=supported`: frame 5800 and 7600 native root (Items/Team/Job List/Others/Exit),
  frame 6800 native item actions (Give/Trash/Info/Exit) over the still-original Treasure Bag. ctest settings/native_ui/layout 6/6.
- **Open:** native rows are only clickable when `target()` is non-null (not in these scenes, which contain an Unknown interactive window);
  keyboard/pad input is unaffected (guest). Inventory list (ov10) and the description box are original. If two drawable menus coexist
  `menu()` returns null and a claimed one would vanish (not seen yet). Unknown windows 0:3/0:4 (area name?) not classified.
- **Next:** classify those Unknown windows so `target()` works in the ground scene; Inventory adapter; menu states 0-3; portrait; styling.

## 2026-10-30: native menu rows are clickable; title ParentMenu result traced

- **Done:** native rows (`#native-yn-N`) now take clicks (pointer-events auto + Click listener -> same queued action/router as the
  diagnostic rows). `EOS_UI_RESULT_TRACE` also covers ParentMenu. Title menu result protocol equals SimpleMenu: state 4 -> choice sets
  +0x1A0 (state 5 -> 9), chosen value = stored row value (New Game 3, Other 25), cancel value = terminator row (1). The menu stays open
  (flag 0x400000) and the next ParentMenu (Send Demo Dungeon / Nintendo WFC / Exit, f3625) is claimed and drawn natively.
- **Evidence:** fixtures `tests/eos_native_ui_title.txt` + `_ui.txt` (`--ui-script`, `--mix-real-input`, supported, 960x720 --scale 1,
  `--exit-after-frames 4000`): click on native row 1 at f3609 -> Down+A -> `result f3613 state=5 has=1 chosen=25`;
  `/tmp/skypc-n3t/shots/after.png` shows the native submenu and help text.
- **Open:** B/cancel on a ParentMenu not run; hover/pointer selection and gamepad focus styling absent; ground root menu, nested item
  menus and paged menus untested; portrait still needs a visibility signal.
- **Next:** ground root ParentMenu (tests/eos_ui_ground_inventory.txt), menu states 0-3 panel, paged menus, styling, portrait.

## 2026-10-30: native title menu (ParentMenu) + engine-aware placement

- **Done:** single-page ParentMenus (update fn EU 0x0202AEF0, e.g. title "New Game / Other") use the SimpleMenu row parser and are claimed
  (suppressed) the same way: same input-context layout (items +0x198, state +0x19C, count +0xD4). ParentMenu differences: +0xD0 is not a
  page count (garbage) and flag 0x400000 only keeps the menu open, so both are ignored for it. `claimed_window` now also checks the input flags
  like the model. Debug env `EOS_UI_MENU_TRACE` prints the parse inputs per frame.
- **Fixed:** native panels/dialogue were always placed on the physical top view. Guest screen 0 = engine A, which is on top only while POWCNT1
  bit 15 is set (title and quiz scenes swap it), so they appeared on the wrong screen. New `Runtime::engine_a_on_top()`,
  `Presenter::rect_of_screen()`; `place_native_ui` uses the window's own screen and clamps the grown panel to it.
- **Evidence:** `tests/eos_native_ui_pilot.txt`, supported, 960x720 --scale 1, `/tmp/skypc-n3r/frame_003600.png` (title: original menu gone,
  native New Game/Other on the right screen, native help dialogue) and `frame_006500.png` (questionnaire on the correct screen). ctest 6/6.
- **Open:** result semantics of the title ParentMenu (stored row value, cancel) untraced; click on the native title menu untested; the
  "Controls" info window (screen 1) and other ParentMenus (multi-row root menus, nested) are original/unverified; the 1.6x grow is still a test.
- **Next:** trace ParentMenu result/cancel + test click; ground root menu; native portrait (needs visibility signal); menu states 0-3.

## 2026-10-30: native dialogue text re-wrapped

- **Done:** glyph-journal lines are joined and wrapped by the native box (`white-space: normal`), so text uses the full box width.
  Evidence: `/tmp/skypc-n3o/frame_006500.png` (single line instead of the DS two-line wrap). Hard `[CR]` breaks are not preserved.
- **Open/Next:** native portrait is gated on a real visibility signal (frame 38374 keeps an asset while nothing shows; NATIVE_UI_ASSETS.md);
  then panel in menu states 0-3, paged menus, styling. Other status from the previous entry unchanged.

## 2026-10-30: native dialogue box (supported mode)

- **Done:** `claimed_window` also claims screen-0 Dialogue windows (update fn EU 0x0202F77C), so the existing three suppression hooks
  (text map, backdrop/border pass, cursor) hide the original dialogue box. `Snapshot::dialogue()` / `dialogue_lines()` turn the window's
  glyph journal (what the guest has drawn so far, so reveal/page clears follow the guest) into UTF-8 lines; `game_ui.cpp` draws them in
  `#native-dlg` at the original rectangle (`place_native_ui`, second Placement). Guest keeps input/timing.
- **Evidence:** `tests/eos_native_ui_pilot.txt`, supported, 960x720 --scale 1, `/tmp/skypc-n3n/frame_006500.png` and `frame_006700.png`:
  original dialogue gone, native text box + native Yes/No shown, questionnaire advances. ctest settings/native_ui/layout 6/6.
- **Broken / open:** Portrait window beside the dialogue is still original (kind Portrait not claimed). Dialogue [W]/[P] marker icons and
  non-ASCII/icon glyphs are not drawn (codes >=0x100 -> '?'). Text is not re-wrapped (original line breaks, ~2/3 box width). Any
  unclaimed-but-suppressed case (glyphs unsupported) would show nothing: unverified beyond the opening. Box is a placeholder style.
  Not re-run: N0 9000-frame hash gate, bug_report ctest, off-mode hash comparison.
- **Next:** (1) native portrait (expression/flip assets from NATIVE_UI_ASSETS.md) + claim Portrait windows; (2) re-wrap text to box width;
  (3) panel during menu states 0-3; (4) paged menus; (5) real styling.

## 2026-10-30: suppression/native panel generalised to 1-8 row SimpleMenus

- **Done:** `claimed_window` (suppression) and the snapshot target now accept single-page SimpleMenus with `1..kMaxRows(8)` rows where
  visible == count (was exactly 2). Native panel and diagnostic panel render N rows; row height = window height / rows. Unit test: 3 rows
  targeted, visible != count and >8 rows rejected.
- **Evidence:** fresh-story run (`tests/eos_native_ui_pilot.txt`, supported, 960x720 --scale 1, `/tmp/skypc-n3m/shots/`): frame 6540 (2-row
  "Did you play..." questionnaire) and frame 7420 (3-row "Being busy / Free time! / In between.") show no original menu, native panel in its
  place, dialogue box untouched; frame 6980 shows the story continuing after the answers. ctest settings/native_ui/layout pass.
- **Broken / open:** Dialogue box, paginated/scrolling menus, ParentMenu/AdvancedMenu, screens 1/2 and dungeon menus are still original.
  Native panel only grows 1.6x from the original's bottom-right (can touch the top edge with many rows; clamped at y=0). The diagnostic panel
  clips the 3rd row (cosmetic, debug-only). Not re-run: N0 9000-frame hash gate, bug_report ctest, full off-mode hash comparison after this change.
- **Next:** (1) native dialogue box (text from `TextPage` journals, portrait) with the same suppression recipe; (2) panel during menu states
  0-3; (3) paged menus; (4) real styling.

## 2026-10-30: first flexible-layout test (Yes/No relayout)

- **Done:** In `supported` mode the native Yes/No is 1.6x the DS window size (bottom-right corner kept) with text sized from the row height
  (`place_native_ui` kGrow, `ui/game_ui.cpp`). With the original suppressed nothing of it shows: `/tmp/skypc-n3l/shots/frame_019600.png`
  (960x720, --scale 1, frame 19600). Proves suppression gives free layout; behaviour/hooks unchanged from the previous entry.
- **Open/Next:** same as the previous entry (other menu sizes, dialogue box, panel during states 0-3, mode toggle redraw). The look is a
  placeholder (flat blue box, system font); real styling/fonts and per-aspect layout rules are not designed yet.

## 2026-10-30: true suppression of the partner Yes/No (supported mode)

- **Done:** `supported` now suppresses the original window instead of covering it. Three `instead` hooks, all gated on
  `claimed_window` (supported mode, screen 0, SimpleMenu update fn 0x0202B8BC, 2 rows/1 page, plain orientation; native_ui_bridge.cpp):
  (1) EU **02028758** (text-map writer): the window's cells in the screen-0 map buffer (`022AA39C + (idx^1)*0x904 + 0x100`, idx = u16 at
  020B06B8) are zeroed instead of filled; (2) **0201F270** Render3dElement64: skips the owned backdrop/border pair at the queue consumer
  returns 02029154/0202915C; (3) **02029E00** cursor: skipped for the claimed window's context. Guest menu state/input/results untouched.
- **Evidence:** `/tmp/skypc-n3k/shots/frame_019600.png` (960x720, --scale 1): original frame, text and cursor gone, scene visible behind
  the native panel placed at the original's position. Behaviour: result trace unchanged (Down, A: chosen=2 at f19620); frames 20000/20200/20400
  differ from mode off only inside the host diagnostic panel (pixel diff bbox 332,8-632,112). Off mode: state+picture hashes identical to
  the previous build over 19700 frames. Unit/ctest (settings, native_ui, layout) pass.
- **Broken / open:** Only two-row SimpleMenus on screen 0. The panel appears only once the snapshot target is actionable (state 4), so the
  first frames of a menu show nothing. Toggling the mode while a menu is open does not redraw until the guest next marks its map dirty
  (flag 020B0670 bit 0). Rotated/vertical windows, screens 1/2 (map via sub_0200B3FC), other menu classes, dialogue box: not done.
  Not run: 9000-frame N0 hash gate and bug_report ctest.
- **Next:** (1) generalise `claimed_window` and the native panel to other SimpleMenu sizes/pages and the dialogue box; (2) use the freed
  scene to relayout the Yes/No (e.g. larger text, different position) as the first flexible-layout test; (3) show the native panel during states 0-3.
- **Debug env:** `EOS_UI_NO_SUPPRESS=1` (supported without suppression), `EOS_UI_MAP_TRACE=1`, `EOS_UI_RESULT_TRACE=1`.

## 2026-10-30: N2 text-map ownership bound (evidence); supported cover gated on it

- **Done:** `after` hook on EU **02028758** (US sub_02028464; the screen walker 02028AD4 calls it, so every rewrite is seen). Per slot it
  records `TextMap` {rect tiles, screen, tile base +0x30, vertical +0x11, show arg}. `Window::text_map_current` is true only while the
  window header still equals that record and the allocation is unchanged. Unit test added (bind, rect change, invalidate, contents change).
- **Done:** `supported` covers the Yes/No only when `text_map_current`; otherwise the original is left alone. Live: pilot slot 1 reports
  map=1/1 at frames 19548-19620 (`/tmp/skypc-n3f`), cover verified in `/tmp/skypc-n3f/shots/frame_019600.png` (frame fully hidden now).
- **Evidence:** off vs shadow pilot runs, 19700 frames each: all guest state hashes identical (column 2); picture hashes differ from
  frame 901 (host diagnostic overlay is composited into the hashed picture; not compared further).
- **Finding (EU/US asm):** for screen 0 the map is NOT written to VRAM directly: 02029xxx (US sub_020291FC, EU ~020294F0) fills a RAM
  32x32 u16 map (double-buffered, `_022A9A5C`-based + 0x100) with consecutive tile ids and queues a rect record; the VRAM copy is later.
  Screens 1/2 write via sub_0200B3FC. True suppression would be an `instead` hook there, but the map is written at creation/update,
  before the menu is classified, and border/backdrop 3D passes plus the OBJ cursor need separate suppression.
- **Open:** true suppression (above), OBJ pixel/palette ownership, brightness composition; panel is two-row only.
- **Next:** (1) generalise the panel to other SimpleMenu sizes + dialogue box using `text_map`; (2) decide whether true suppression is worth it
  vs keeping the opaque cover (cover is correct visually; only DS-picture screenshots/hashes still contain the original).

## 2026-10-30: N3 start: native mode setting, shadow/supported Yes/No panel, result/cancel trace

- **Done:** `interface.native_ui = off|shadow|supported` replaces `native_ui_debug` (settings, report, tests, docs updated).
- **Done:** Native Yes/No panel drawn from the snapshot only (`ui/game_ui.cpp`, placement `place_native_ui` in main.cpp). `shadow`:
  beside the original, which stays visible (`/tmp/skypc-n3a/shots/frame_019600.png`, 960x720 --scale 1, frame 19600).
  `supported`: opaque cover over window + 8 px frame (`/tmp/skypc-n3c/shots/frame_019600.png`); native cursor follows guest selection.
- **Done:** Result/cancel traced (frames 19548-19620): Yes=1, No=2, B cancel sets +0x1A1 and returns the terminator row value (2).
  Snapshot gained `has_result/cancelled/chosen_result/cancel_result`; unit test added. Details in NATIVE_UI_FOUNDATION.md.
- **Broken / open:** `supported` only covers; original pixels and OBJ cursor still render underneath (BG text-map 02028758/02028AD4,
  OBJ ownership, brightness composition still unbound, so no true suppression and screenshots/hashes of the DS picture are unchanged).
  (The ui-script click works: re-run without the immediate F1 selected No and confirmed, chosen=2 at f19563; the shipped
  pilot script presses F1 right after the click on purpose, which cancels it.) Not run: full N0 9000-frame hash gate and ctest bug_report (guest untouched; only host overlay).
  Panel is hard-coded for two rows, F1 Interface tab has the mode selector (built, not screenshotted).
- **Next:** (1) bind text-map ownership (EU 02028758/02028AD4) then truly hide the original for Yes/No; (2) extend panel to other SimpleMenu sizes and the dialogue box.

## 2026-10-30: N2 draw work committed; N0/N1 audit; N3 prerequisites

- **Done:** Committed the previously uncommitted N2 copied-draw/cursor-OAM work as `9363f14` after re-validating it:
  clean build with the diff applied passes `ctest -R bug_report` (1/1, 55 s). No game data (`tools/check_no_game_data.py` ok).
- **Trap found:** `build/` has `FFCC_TRACE_ENTRY=ON`; with it `bug_report` fails ("ui-script: timed out waiting for
  sel=[id=bug-description]", 90 s script timeout) on the same code that passes in a trace-entry-OFF build. Not a regression.
  Use a separate trace-OFF build dir for ctest, or expect that one failure.
- **N0 audit (plan section 4):** all listed scenarios have runtime evidence (title, Yes/No, dialogue+portrait+page wait+names,
  dungeon root/item/paginated list, ground dialogue/menu), costs profiled, observer hash gate passes, inventory doc exists.
  Skipped/unknown, carried forward: result/cancel sentinels per menu class (plan unknown #4) were never traced; later towns,
  shops, scroll boxes, custom script windows, non-English text untested; unknowns #5-#7 (compositor layer API, sprite
  descriptors, weather/dark fixtures) are world work, not N0 scope.
- **N1 audit:** all listed test cases exist in `tests/test_native_ui.cpp` (reuse, nested, both engines, stale click, disabled
  row, F1, held release, replay exclusion) and the F1/No-row pilot gate passed. Gap vs plan: only a boolean
  `interface.native_ui` exists; the planned off/shadow/supported mode setting does not. Also untested: screenshot/report
  capture retaining native game UI (nothing native is drawn yet).
- **N3 not started:** it is gated on N2's remaining items: BG text-map ownership (EU 02028758/02028AD4), OBJ tile/palette
  pixels, palette/brightness composition, then selective suppression. Without suppression the native menu can only be shown
  beside the original.
- **Next (ordered):** (1) add the off/shadow/supported setting (settings.cpp, report timeline); (2) shadow-mode native Yes/No
  panel (`ui/game_ui.cpp`) drawn from the snapshot with original still visible, compare against the DS picture;
  (3) trace result/cancel sentinels for SimpleMenu/ParentMenu; (4) BG text-map ownership, then suppression for the pilot only.

## 2026-10-30: N2 copied window draws and cursor OAM provenance

- **Done:** Exact copied descriptors now retain live window keys through compact queue **022A881C** and submissions at
  **02029154/0202915C**. Queue index differs from window slot (pilot slot 1 → pair 2, portrait slot 2 → pair 1).
  Snapshot payloads own descriptor bytes; duplicate/stale/mismatched identities fail closed. API: docs/NATIVE_UI_DRAW.md.
- **Done:** Fiber/CPU-mode-isolated cursor/animation scopes follow successful OAM appends **0200B75C**, priority grouping
  **0200B608**, final hardware copy return **0200B670** and current hardware attributes at frame capture. Unknown objects
  overwrite tags. The alternative 3D texture queue has separate enqueue/render checks; it was not used by observed cursors.
- **Done:** Recompiler `point` hooks instrument existing decoded instructions without seeding/splitting functions or changing
  clocks. Synthetic emitted-C regression executes conditional and nested sites; invalid/duplicate sites are rejected.
  Bounded trackers/scopes retain immutable evidence only; original guest bodies/input remain active.
- **Finding:** Two 64-byte window descriptors draw **backdrop + border**, not BG text. Text-map producer EU **02028758**
  and screen walker **02028AD4** remain a separate ownership gate. WAN return 0 can mean a full/no-append path; only the
  successful append/group/hardware chain proves a submitted slot. OBJ tile/palette pixels/affine transforms remain open.
- **Evidence:** Independent `/tmp/skypc-n2-draw/ram-audit.json` matches all **6 descriptors** against both queue and original
  window RAM, plus **3 cursor contexts**, at pilot frame **19560**. Early live hardware audit: frame **3504**, slot 1's
  cursor → engine A OAM 0, position **(16,18)**, tile 1016/palette 15; current bytes match. PNGs inspected.
- **Evidence:** Final `/tmp/skypc-n2-draw/gate-scale1/`, **9001 frames**, exit 0: all **9000 RAM/clock and picture hash
  rows** match N0 exactly; inspected frame 9000. Trace reports 3,618 root passes, 365 hardware cursor slots, zero unsupported
  flags and 796 passes whose queue index differs from window slot. Earlier fresh story **19801** and dungeon **11201**
  runs also exit 0. N0 image matching requires the original **--scale 1**; 2x retains identical state with different pixels.
- **Evidence:** Final software dungeon **7801 frames**, exit 0 (`dungeon-final/`); inspected pages at 6600/7800.
  Slot 2 cursor reaches engine A hardware slot **4**, position **(16,36)**, tile 1016/palette 15; 2,087 hardware records,
  zero unsupported flags. At 7800 the list remains visible with zero accepted root passes: empty evidence is not invisibility.
- **Checks:** Full ctest **20/20** excluding audio plus separate audio pass; final affected **5/5** pass: all **21 cases**
  have passed. Two existing glyph-audit and two new draw-trace Python tests pass. Build and diff checks pass.
  No dependencies, copied code, game data or pmd-sky changes.
- **Broken / open:** No complete native visual adapter or selective suppression. BG map placement/visibility, OBJ tile/
  palette content, brightness/transparency and native shadow composition remain unowned. Both-engine OAM indexing has
  synthetic coverage; live cursor evidence currently covers engine A. N2 remains in progress.
- **Next:** Start at docs/NATIVE_UI_DRAW.md and EU **02028758/02028AD4**. Bind the pilot's BG text-map placement/order,
  current palette/OBJ assets and composition, then validate full shadow drawing before complete-window filtering.

## 2026-10-30: N2 actual VRAM commits, indexed bitmaps and DTCM colour arguments

- **Done:** Owned `RasterCommit` snapshots at the actual EU window copy (Memcpy32 return **0x02028F8C**), independent of
  newer CPU glyph journals. Exact full-allocation metadata/RAM/VRAM checks, bounded tile copies and frame-boundary current
  VRAM checks. CPU-only clears retain the previous commit; partial/ambiguous/bad copies revoke it. Delete/reuse/scene/
  session changes discard commits. All original bodies/input remain active. API/commands: docs/NATIVE_UI_TRANSFER.md.
- **Done:** Content-keyed ROM-loaded indexed bitmap assets from EU **0x02026E00**, including actual guest-remapped font
  indices. Mixed glyph/bitmap ordinals and zero-index writes preserved; mode 2/3 delegated drawing is not double-recorded.
  Clipped/malformed/unknown paths remain unsupported. Colours/transparency still require palette/composition ownership.
- **Finding/fix:** Dungeon DrawChar colour arguments can reside on cooperative **DTCM stacks**. Main-RAM-only reads
  dropped normal glyphs and marked move windows unsupported. Bounded aligned **027E0000–027E3FFF** reads fix this;
  the final tooltip/list capture 30/59 glyphs with 3/6 bitmaps and no unsupported flag. Normal font reads stay RAM-bounded.
- **Evidence:** `/tmp/skypc-n2-transfer/audit.json`: **7,122** direct glyph/bitmap write checks, zero mismatches; full
  transferred tile hashes match across **98,816 bytes** in eight snapshots. Includes early dialogue, page wait, coloured
  prompt/Yes-No, B-engine controls, dungeon moves/help and page 2. Current-VRAM byte checks are true throughout these audits.
- **Evidence:** B-engine controls: **112 glyphs + 8 distinct bitmaps**, **35,840 tile bytes**, **2,291** observed writes match.
  Independent RAM dumps now include `.subbgvram` (B, 128 KiB) alongside legacy `.bgvram` (A, first 64 KiB). Inspected
  both-screen controls PNG, original dungeon menu and mask previews. Main/B dumps and masks remain under /tmp.
- **Evidence:** Fresh story **19801**, final dungeon fixture **11201**, both-engine probe **5201** frames, all exit 0.
  Final `/tmp/skypc-n2-transfer/gate-final/` exits 0 at **9001**: all **9000 RAM/clock and picture hash rows** identical to N0.
  Baseline Beach Cave/Crew Room save hashes unchanged; no dependencies, game data or pmd-sky changes.
- **Checks:** Full ctest **19/19** excluding audio (`tests.log`); final affected C++ **3/3**, final model/alias rerun passes;
  separate audio passes (`background-audio.log`): all **20 cases have passed**. Two Python synthetic tests pass, covering
  pending/committed separation, mixed zero writes/order, tile boundaries, hash mutation, deletion and malformed/legacy traces.
- **Broken / open:** Verified VRAM content still does not prove window visibility or render ownership. Palette/brightness/
  transparency and full native shadow composition remain unconverted. Compact descriptor queue, cursors and unknown custom
  producers need complete per-window provenance before selective filtering; no native visual adapter/suppression yet.
- **Next:** Start in `game/src/native_ui_bridge.cpp` and docs/NATIVE_UI_INVENTORY.md. Propagate window keys at EU
  **0x02028D58**'s compact copy into **0x022A881C**, associate submissions from **0x02029134** and cursor producer contexts
  (**0x02029D5C/0x02029E00**). Verify pilot visibility/palette/composition; only then enable complete-window filtering.

## 2026-10-30: N2 completed glyph journals and ROM-loaded font masks

- **Done:** Recompiler `after` hooks preserve entry registers on the host stack and observe actual return state after
  conditional/nested/tail calls. Executed emitted-C regression covers these paths. EU DrawChar completion now feeds
  bounded owned per-window glyph journals: raw code, position, palette index, returned advance and immutable font mask.
- **Done:** Normal/small ROM-loaded font lookup preserves record metrics, mode, height, shadow metadata, private-code
  indexing and fallback glyphs; bad reads/modes/records/metrics fail closed. Assets use content keys and survive snapshot
  lifetime independently of guest memory. Constructor completion and both clear paths reset journals; lifecycle/scene/
  session changes discard them. Docs/API/commands: docs/NATIVE_UI_TEXT.md.
- **Finding/fix:** Dialogue clears through EU **0x02027E10**, distinct from ClearWindow 0x02027E4C. Omitting this retained
  the preceding Welcome atoms over the next message (55 pixel mismatches). Both completion/reset paths now bind the
  actual window header; NewWindow completion supplies its real returned ID. All original guest bodies still execute.
- **Evidence:** Final `/tmp/skypc-n2-text/final-story/`, **19801 frames**, exit 0. Independent tiled-RAM audit: early text
  **701**, page wait **314**, coloured name prompt **239**, Yes/No rows **72** foreground pixels, all **1326 match**.
  Inspected originals and mask previews; accented E9 and name colour are covered. `audit.json` records the checks.
- **Evidence:** Journals unchanged for all **45/60/90** timed-wait frames; resume at 12865/12949/13060. Page-wait atoms
  remain unchanged from 17736 through 17920, resume at 17921 after A at 17900. Host never parses/executes control codes.
- **Evidence:** Final `/tmp/skypc-n2-text/final-gate/` exits 0 at **9001** with all **9000 RAM/clock and picture rows**
  identical to N0 (`/tmp/skypc-n0/gate/off/hashes.txt`); inspected frame 9000. Original guest HUD/map stay enabled.
- **Evidence:** N1 interaction rerun `/tmp/skypc-n2-text/input/`, **19801 frames**, exit 0: F1 cancels the first No click;
  returned PNG still selects Yes. Second No click records Down at **19598**, A at **19602**, returns to partner selection.
  Inspected returned/after-click PNGs. Beach Cave/Crew Room baseline save hashes remain unchanged.
- **Checks:** Final build passes; ctest **19/19** excluding background_audio (`/tmp/skypc-n2-text/tests.log`), audio passes
  separately (`background-audio.log`): **20/20 cases passed**. Python pixel-audit synthetic tile-boundary/mismatch checks
  pass. No dependencies, copied code, shipped game assets or pmd-sky changes.
- **Broken / open:** This is completed CPU drawing evidence, not full semantic text, Unicode mapping, VRAM/display commit
  or proof of visibility. Font modes 2/3, icons/custom drawing, full shadow/composition reproduction, transfer/visible-page
  boundaries and copied queue/cursor/portrait ownership remain open. Original windows still own every graphic.
- **Next:** Start from docs/NATIVE_UI_TEXT.md and `game/src/native_ui_bridge.cpp`: establish transfer/visible-page
  commitment at UpdateWindow **0x02027DE4** and its transfer consumer, capture icon producer **0x02026F4C**
  (`sub_02026C68`) and other content producers, then propagate window identity through the EU
  **0x022A881C** compact descriptor queue and cursor draws. Keep unknown drawing as a complete-window fallback.

## 2026-10-30: N2 portrait assets and resolved texture identities

- **Done:** PortraitTable now resolves interleaved normal/flipped expression pairs, signed asset boundaries,
  species-600 inheritance before optional default-expression fallback, and hardware mirroring. Bounded AT4PX decoding
  rejects malformed lengths/assets. Texture keys include resolved species/expression and both flip choices throughout
  the UI store/loader/team cards. Runtime reload clears successful/failed decode caches. No dependencies/assets added.
- **Done:** Owned snapshots distinguish rendered try/has/hardware flip, allow-default and stable asset-candidate state from
  pending portrait requests. Original windows retain graphics ownership. API/format facts and repeatable guest-buffer
  audit commands: docs/NATIVE_UI_ASSETS.md.
- **Evidence:** Local EU ROM test: **3,878** distinct resolved variants (**1,828** mirrored, **111** dedicated flipped),
  zero failures; normal-expression lookup returns 1,153 species including inheritance. Inspected expression/flip contact
  sheet `/tmp/skypc-n2/portraits/variants.png`. Synthetic tests cover ordering, mirrored pixels, signed/truncated/oversized
  bounds, invalid IDs, texture identities and reload invalidation; native_ui covers render/request/candidate state.
- **Evidence:** 9001-frame original-graphics gate exits 0: all **9000 RAM/clock and picture hash rows** exactly match N0
  (`/tmp/skypc-n0/gate/off/hashes.txt` vs `/tmp/skypc-n2/gate/hashes.txt`); inspected frame-9000 PNG. Final team-card
  build exits 0 at 6001; inspected `/tmp/skypc-n2/team/shots/frame_006000.png`, both native portraits correct.
- **Evidence:** Story run exits 0 at **45301**. Guest-buffer audit checks every RGB pixel: frame 19560 species 428 /
  expression 1, 38374 expression 0 mirrored, 45280 expression 4 mirrored all match. Inspected all three PNGs under
  `/tmp/skypc-n2/story/`; audit output `/tmp/skypc-n2/portrait-audit.log`. Frame 38374 retains a valid loaded asset while
  its window is absent from the picture: asset-candidate metadata explicitly makes no visibility/ownership promise.
- **Checks:** Final build passes; 17 ctest cases passed (`/tmp/skypc-n2/tests.log`), final affected tests 3/3
  (`final-affected-tests.log`); background_audio also passes separately (`background-audio.log`): all **18/18** cases
  have passed. Baseline
  Beach Cave/Crew Room SHA-256 values unchanged. No dependencies, pmd-sky changes or game data staged.
- **Broken / open:** N2 is partial: committed text/glyphs, ROM font/icon metrics, complete queue/cursor/content/portrait
  provenance and selective suppression remain. No native dialogue/menu replacement yet; candidate/state metadata alone
  cannot establish successful loading/complete draw ownership. Dedicated flip assets have synthetic and ROM decode
  coverage; their live scene coverage is still open. Full texture-context/ROM-switch lifecycle is subsequent adapter work.
- **Next:** Start with `game/src/native_ui_observer.cpp` and the DrawChar/AnalyzeText hooks: observe bounded committed
  glyphs (including stack color/font metrics), semantic reset/page boundaries, accents/names/icons/waits; derive ROM
  glyph/icon assets. Then propagate window identity through EU 0x022A881C's copied descriptor queue and cursor producers
  before any selective suppression. Keep the original renderer and N1 input/replay contracts.

## 2026-10-30: N1 owned UI snapshots and replay-safe input foundation complete

- **Done:** `native_ui_model.*` / `native_ui_bridge.*`: owned const frame snapshots of both engines, session/scene/
  allocation generations, bounded menu rows and portrait/reveal metadata. Lifecycle invalidation covers constructor,
  both delete paths, clear, global reset, menu resumption, overlays, runtime detach/restart and checkpoint resume.
- **Done:** Opt-in `interface.native_ui` passive diagnostic panel and ordinary-input router. Default is off;
  original graphics own all windows. Only unambiguous two-row/single-page SimpleMenus accept diagnostic row actions.
  Stale/disabled/unknown targets fail closed; F1 cancels actions, held inputs release, manual controls win. Final Up/Down/A
  pulses enter both existing recorders before Runtime::set_buttons. See docs/NATIVE_UI_FOUNDATION.md for API/commands.
- **Evidence:** `/tmp/skypc-n1/pilot-checked/`: 19801-frame fresh quiz/pilot run, exit 0, no UI warnings. Inspected pilot,
  F1, returned and after-click PNGs. A No click queued before F1 produces no guest input; after closing F1, Yes stays
  selected. A second No click records Down at 19598, A at 19602; SimpleMenu closes at 19603 and partner list returns.
- **Evidence:** Fresh process `/tmp/skypc-n1/replay/`, 512x384 instead of 640x480, no diagnostic view or UI script:
  exit 0 and all **19800 RAM/clock rows match**, final hash `038a825ac9b54b36`. Inspected final partner-list PNG.
  Picture hashes intentionally differ with UI/viewport. Default-off N1 also matches all 9000 N0 RAM/clock/picture rows.
- **Checks:** Final build passes; full ctest **17/17**, `/tmp/skypc-n1/final-tests.log` (including real bug-report replay,
  audio and synthetic lifecycle/input tests). Settings default/round-trip, immutable copies, same-address reuse, both
  screens, nested/disabled/paged targets, bad reads/pointers/tokens, stale/F1/manual/exclusive replay cases covered.
  Beach Cave/Crew Room save hashes unchanged; no dependencies, assets or pmd-sky changes.
- **Broken / open:** No native graphics replacement/suppression yet. Text atoms/committed glyphs, complete locale/control
  decoding, portrait asset variants and copied draw-queue/cursor ownership are N2. Physical devices, secondary-window
  input and live high-DPI/resize interaction remain manual coverage; automated UI clicks use the RmlUi event path.
- **Next:** N2 using docs/NATIVE_UI_FOUNDATION.md and docs/NATIVE_UI_INVENTORY.md: text/reveal + ROM font/icon atlas,
  expression-aware portraits and complete render ownership, retaining original output until verified. N3 visual adapter follows.

## 2026-10-29: N0 native UI inventory and passive observer complete

- **Done:** Opt-in `EOS_UI_TRACE` before-hook events and bounded frame snapshots for both engines, text/portrait/menu
  state and render callers; `tools/native_ui_trace.py`, three reproducible menu fixtures, docs/NATIVE_UI_INVENTORY.md.
  Original guest input/rendering preserved. Title/root = ParentMenu; partner Yes/No = SimpleMenu (19548–19701), the N1 pilot.
- **Findings:** Frame/backdrop descriptors are copied into EU 0x022A881C before rendering; queue index is not window ID.
  Verified reveal cursor/reset and 45/60/90-frame waits, paginated move list +0xCC, name expansion and distinct portrait
  request/render flip state. Uninitialized first-frame text and intermediate wait flags must not become visible native text.
- **Evidence:** Build passed. Completed traces: fresh opening 64001 frames (software), Beach Cave menus 11201, Crew Room
  10001, Drenched Bluff item actions 8001 (OpenGL); exit 0, zero dropped events. Inspected title, moves/page 2/actions,
  item actions, ground portrait dialogue and the targeted 19560 Yes/No PNG under `/tmp/skypc-n0/`. Costs/commands/coverage are in the inventory.
- **Evidence:** Final off/on gate exits 0 at 9001 with all **9000 RAM/clock and picture hash rows identical**; PNGs at 5400
  and 9000 byte-identical. Both runs disable native team overlays to exclude their host-clock leader blink; original guest
  HUD/map remain. Pre-change comparison also matches all 8253 available RAM/clock rows. Fixture save hashes unchanged.
- **Checks:** 15 ctest cases passed on the full run; background_audio initially measured 11268 ms vs expected 4997 under
  concurrent offscreen loads. Retest with bounded llvmpipe workers passed (`/tmp/skypc-n0/background-final.log`): all 16
  cases have passed. Trace-summary synthetic/live-tail check passed. No dependencies or pmd-sky changes.
- **Broken / open:** No native game UI replacement yet. Complete control-code/locale/icon/color semantics, selective
  cursor/content/portrait ownership, exact result/cancel rules, generation resets and later-area coverage remain N1/N2 gates.
  Offscreen timings use llvmpipe, not hardware GPU performance evidence.
- **Next:** N1 using docs/NATIVE_UI_INVENTORY.md: immutable owned snapshots/generations + passive diagnostics and replay-safe
  input routing. Keep application UI priority and unknown classes in the original renderer. N2/N3 follow the plan.

## 2026-10-29: native menus, adjustable HUD and selective world-rendering plan

- **Done:** Added docs/NATIVE_PRESENTATION_PLAN.md: current source findings/EU hook candidates; snapshot/lifecycle,
  input/replay and render ownership contracts; dependency graph; N0–N3 UI, H1 HUD and W0–W3 renderer work packets;
  acceptance/fallback gates, test commands and a copyable first-agent brief. No implementation started.
- **Evidence:** Audited actual window/text/menu types/functions, hook emission, input recording/F1 blocking, portrait cache,
  HUD geometry and ground/dungeon/OAM/compositor paths. Checked every listed function address against functions.txt and
  verified 14 existing source/test entry points. Documentation only; no new runtime behavior or runtime tests.
- **Broken / open:** Guest reveal/control codes, window/cursor draw ownership, title/menu classes and compositor layer API
  still need N0 runtime verification. These are explicit discovery gates, not assumed working interfaces.
- **Next:** Another agent starts N0 using section 8's brief; write docs/NATIVE_UI_INVENTORY.md before freezing N1 contracts.

## 2026-10-29: native replacement tradeoffs discussed

- **Done:** Assessed selective native replacements against the existing rendering boundary. Best immediate product gains:
  native game menus/dialogue and overlay layout; a game-aware 2D renderer could later remove DS tile/OAM limits. Performance
  gains require profiling: melonDS and its OpenGL backend already run as native host code.
- **Evidence:** Existing team/map/F1 overlays demonstrate the hybrid approach; architecture audit in the preceding entry.
  Discussion/documentation only; no implementation requested and no new runtime checks needed.
- **Broken / open:** Direct 2D rendering must reproduce priority, blending, masks, scrolling and effects; native text needs
  ROM-derived strings/fonts/control codes. Original low-resolution artwork remains low-resolution without new assets.
- **Next:** If requested, scope one native menu/dialogue replacement while retaining melonDS as the compatibility baseline.

## 2026-10-29: rendering/runtime architecture clarified

- **Done:** Added the current rendering boundary to HANDOFF: native recompiled ARM9 -> DS graphics state/commands ->
  patched melonDS OpenGL renderer/compositor -> our presenter and RmlUi overlays. ARM7 and most DS hardware remain emulated.
- **Evidence:** Source audit of `runtime/src/runtime.cpp` (`advance`, `end_frame`, `apply_video`), `game/src/video.cpp`,
  `game/src/cfie_hooks.cpp` and `third_party/CMakeLists.txt`. Documentation only; no new runtime tests needed.
- **Broken / open:** Inherited ARCHITECTURE text includes FFCC targets/plans that are not current SkyPC behavior.
- **Next:** Use HANDOFF's rendering boundary and current source when planning additional native UI/renderer replacements.

## 2026-10-29: aspect-ratio control verified; title menu intentionally stays 4:3

- **Done:** Investigated reported aspect-ratio failure. User clarified they were checking the title/main menu, which is
  intentionally kept 4:3 (fixed artwork/layout). Widening applies to dungeon floors and supported ground/story maps;
  picture-strip scenes remain 4:3 and narrow ground maps cap the extra width. No renderer change needed.
- **Evidence:** Real F1 menu clicks in Beach Cave after frame 5500 switch 4:3 -> 16:9 -> ultrawide, with renderer/presenter
  extra widths 0 -> 43 -> 100 pixels per side. Desktop run exited 0 after frame 6240; inspected `original.png` and `wide.png`
  in `/tmp/skypc-aspect-desktop-before/shots/`; offscreen run independently confirmed the same transitions.
- **Broken / open:** No aspect-control defect reproduced. Making the title/menu itself widescreen is separate layout work.
- **Next:** Continue the custom menu/layout roadmap; existing aspect control works in supported gameplay scenes.

## 2026-10-29: single-screen F1 display menu and window resolution

- **Done:** F1 > Settings > Video removes DS layout, main-screen, other-screen/inset size and side-position rows.
  Display now offers fullscreen, resolution presets (640x360 through 4K / 5120x1440), custom width/height and aspect ratio.
  Internal resolution stays under Graphics, with pixel dimensions and help distinguishing rendering detail.
- **Done:** `display.window_width` / `display.window_height` persist window size (1280x720 default). Presets, typed sizes
  and dragged resizes apply live; fullscreen uses desktop resolution and disables size rows. Startup/resize queries report
  actual size, including CLI overrides and window-manager constraints. Legacy layout settings/CLI remain for developer use.
- **Evidence:** Build passed. All 16 ctest cases passed across the full run and corrected settings-test rerun; final affected
  checks (`settings|ui_smoke|layout|overlay_layout`) 4/4, `/tmp/skypc-display-final-tests.log`. Bounds tests follow the existing
  parser's clamping behavior; saved 3440x1440 round trip covered.
- **Evidence:** Offscreen UI click selected 1600x900; custom 1000x700, drag 1100x650, fullscreen 1024x768 and return 1100x650
  verified from PNG headers (`/tmp/skypc-display-final/shots/`). Fresh-process restart retained 1100x650; inspected
  `/tmp/skypc-display-restart/restored-size.png`. Beach Cave read-only resume reached dungeon frame 4242 and F1 at 5600;
  inspected its menu captures (`/tmp/skypc-display-check/shots/`).
- **Evidence:** Final desktop/GPU run exited 0; inspected preset/restored captures (`/tmp/skypc-display-desktop/shots/`).
  Tiling kept the window at 752x906 (reported as Custom); fullscreen used 1536x960 and returned correctly. Isolated settings,
  read-only saves, no new dependencies or game data.
- **Broken / open:** No new functional blocker. Tiling compositors can override requested sizes. SDL offscreen clips its
  original framebuffer after live resize; use desktop captures for live-resize visual verification.
- **Next:** Restart the desktop build and use F1 > Settings > Video. Remaining port roadmap unchanged.

## 2026-10-29: session handover recorded

- **Done:** Consolidated current commits, tested behavior, replay fixture, code locations and next steps in
  `docs/HANDOFF.md`'s **Current handover** section. Latest code commit and desktop binary: `d6ee3ae`; this update is docs only.
- **Evidence:** Existing full ctest 16/16 (`/tmp/skypc-quiz-fixed-tests.log`), expanded report integrity check passed
  (`/tmp/skypc-quiz-report-tests.log`), original dump RAM/clock match at 6600 and clean foreground captures confirmed.
  No new runtime tests were needed for this documentation update; detailed measurements follow below.
- **Broken / open:** Actual-device background audio listening, broader weather/story-map coverage and packaging remain open.
- **Next:** Restart the desktop build and check questionnaire/background audio, then continue the roadmap in HANDOFF.md.

## 2026-10-29: user bug dump — questionnaire background flickers at the wide sides

- **Reported:** `bug-20261029-141255-6596`, description “flicker in the questionaire”, checkpoint frame **6600**,
  build `f19e7b8`. Replayed the actual report with its boot save/profile/settings/inputs; RAM/clock **MATCH**.
  Local git-ignored copy: `scenarios/eos-questionnaire-flicker/report/` (original report left intact).
- **Cause:** The wide compositor identified map BGs by comparing each scanline's horizontal scroll against the latest
  camera scroll. During animated scrolling the two engines can draw different camera samples. At frame 6560 the latest
  offsets were 62/66, engine A registers 67/61, engine B 66/62. One phase failed the comparison and cleared the wide sides:
  **20 of 41** captured frames had black bands on both sides. Menus and the central DS picture stayed in place.
- **Done:** `eos_ground_camera` identifies BGs from persistent tilemap buffers (`map_render + 0x2C` matched to
  `bg_screen.data`, EU bg_screen context pointer `0x023257FC`; each state's scroll register gives engine/BG identity).
  Per-engine `ffcc_ground_layers` masks replace scroll-value matching in `third_party/CMakeLists.txt`'s compositor patch;
  existing dungeon floor/grid masks are combined with them. Masks clear outside ground mode; picture-strip exclusions kept.
- **Done:** Developer option `--ignore-bug-state-version` permits checking an old report with a modified build. It logs
  the version difference and retains mandatory ROM and RAM/clock verification. Normal loading still requires the same build.
- **Evidence:** `/tmp/skypc-questionnaire-small/shots/` before vs `/tmp/skypc-quiz-fixed/shots/` after, frames 6560–6600:
  **20/41 -> 0/41** black-band frames on each side; central gameplay crop pixel-identical across all 41 frames. Inspected
  adjacent 6580/6581 PNGs. Fixed replay again reports frame 6600 RAM/clock **MATCH** (`/tmp/skypc-quiz-fixed.log`).
- **Evidence:** Foreground/display-rate replay after Resume: `/tmp/skypc-quiz-foreground/`, **74 images** including
  **43 intermediate frames**, zero black-band images; inspected frame 6650 and its intermediate frame. Crew Room resume
  **9001 frames**, exit 0; inspected `/tmp/skypc-ground-mask-guild/shots/frame_009000.png`.
- **Evidence:** Full ctest **16/16** (`/tmp/skypc-quiz-fixed-tests.log`). Expanded `bug_report` regression also passes
  (`/tmp/skypc-quiz-report-tests.log`): different-build report rejected by default, accepted with explicit developer option
  only when memory/clock matches; a corrupted expected hash still exits 2 with `memory/clock MISMATCH`.
- **Broken / open:** Reproduced flicker fixed in both normal and interpolated presentation. Wider story-map/weather
  coverage remains on the roadmap. Old reports may genuinely diverge after gameplay changes; the developer flag does not
  bypass that check. Temporary polygon/register tracing and the diagnostic fast-seek branch were removed.
- **Next:** Restart the desktop build and retry the questionnaire. Reproduction command for this local fixture is in
  `docs/TESTING.md`. Then continue the layout/weather/Treasure Town roadmap.

## 2026-10-29: report notification clipping and background audio pacing

- **Reported (user):** Bug dump saved notification and its text clipped at both sides; audio glitches while the window is unfocused.
- **Done:** Toast width capped at 440dp / 94% of the viewport, with 3% side margins, shrinkable/wrapping title and message,
  preserved line breaks and smaller padding/text at short heights. Screenshot/report success messages show the relative
  filename under the data folder instead of an unbroken absolute path. Removed the toast shadow: at 200% UI scale its
  painted background/border extended beyond the constrained DOM box; the direct border fits correctly.
- **Done:** Focus loss/minimize switches presentation to one unsynchronised picture per DS frame and a steady frame timer,
  so audio/emulation keep running without waiting for compositor refresh callbacks. A visible background window still
  animates. Focus gain restores normal display/interpolation pacing and resets stale deadlines. Both windows are tracked.
- **Evidence:** Build passed; full offscreen ctest **16/16** (`/tmp/skypc-focus-all-tests.log`). New `background_audio`
  regression injects focus loss/gain, checks 300 background emulated frames / 300 presentations at **59.706 fps**, five
  nonzero audio-stat intervals and resumed foreground redraw (`build/tests/background_audio/{run.log,frames.csv}`).
  No shared player settings/save writes. Existing extracted-ZIP checkpoint round trip still passes.
- **Evidence:** Inspected `/tmp/skypc-toast-large-ui/toast.png` (640x360, normal scale) and
  `/tmp/skypc-toast-final-scale200/shots/toast.png` (640x360, 200% UI): title, filename, text and both rounded borders visible.
  The latter smoke exports a real report at frame 60 and exits normally after the notification screenshot.
- **Broken / open:** Automated focus events and dummy audio verify pacing and continued sample production, not audible
  output through the user's audio device/compositor. Actual listening while switching windows remains a user check.
- **Next:** Restart the desktop build, create a report, then switch away/back while music plays. If audio still glitches,
  capture a focused/unfocused `--audio-stats --perf-log /tmp/audio-focus.csv` run to investigate device buffering separately.

## 2026-10-29: local screenshot and bug-report creation, verified checkpoint reload

- **Done:** Existing Dusklight-style F1 menu now has **Screenshot** and **Bug dump**. The latter opens a multiline
  description form and writes a local report folder + ZIP under `reports/`; includes `description.txt`, clean game PNG,
  system/log information, boot save/profile and `state.sky` with input/settings/viewport history. No upload/browser action.
  Standalone screenshots go under `screenshots/`; both actions report success/failure in the UI.
- **Done:** `--load-bug-state /path/to/state.sky` reconstructs native fiber stacks by replay from boot, unpaced/muted,
  then pauses over the captured game picture. Same build/ROM required; main/shared/ARM7 RAM and clock must match before
  Resume. Report reload keeps saves, profiles and player settings read-only. `--verify-bug-state` exits 0 on a match.
  Session recordings are removed on clean exit. A raw melonDS savestate still cannot restore native stacks.
- **Evidence:** Build passed; full offscreen ctest **15/15** (`/tmp/skypc-bug-all-tests.log`). Strengthened `bug_report`
  regression also passes with a synthetic boot console profile and CPU setting changed from 4 to 2 during the session
  (`/tmp/skypc-bug-regression-final.log`): multiline/special characters preserved, standalone PNG, ZIP extraction, exact
  fresh-process restore, no save/settings writes, incompatible build rejected. Recorder tests snapshot open held-key,
  touch and analog runs repeatedly, then continue recording.
- **Evidence:** Clean Beach Cave capture/reload/resume `/tmp/skypc-bug-final-dungeon/`: capture exits 0 at frame 5610,
  replay reports `frame 5603, memory/clock MATCH`, Resume runs another 250 frames and exits 0. Inspected
  `shots/restored.png` (checkpoint loaded dialog over B1F) and `shots/continued.png` (gameplay resumed).
  Form inspected at `build/tests/bug_report/shots/description.png`.
- **Trap fixed:** Include `initial.wfc` even when empty. Omitting a source save's console profile changes ARM7 RAM;
  an early dungeon replay correctly failed verification until the boot profile was included.
- **Broken / open:** Checkpoints are replay based: long sessions take time to reload. External/network activity and
  developer-only pokes/environment overrides are not captured and can cause verification to fail. Desktop mouse/gamepad
  interactions remain for manual testing (automated real UI click/text flow passes). Packaging has not been rebuilt.
- **Next:** Try F1 > Screenshot / Bug dump in the desktop build. Load the extracted `state.sky` with the command in
  `docs/TESTING.md`; keep all report files together. Then return to the layout/weather/Treasure Town roadmap below.

## 2026-10-29: native map cropped 8 px too low (B4F room cut at the top)

- **Reported (user):** on B4F the map went out of the minimap box at the top.
- **Cause:** floor tile (x, y) is at map image pixel (4x, 4y - 8), not (4x, 4y): the game's map is drawn 8 px higher than its columns. The crop
  (`read_floor_extent` -> `map_crop`) assumed 4y, so rooms in the floor's top rows fell above the crop. Measured with a temporary log on every
  Beach Cave floor (drawn top vs extent top: B2F 40/44, B4F 0/4, boss 12/16; x always inside).
- **Done:** `eos::kMinimapTileY = -8` (`team_overlay.hpp`) used by the crop and the leader icon (`main.cpp` `team_update`).
- **Evidence:** `/tmp/mb2/before_after.png` (B4F: top wall above the frame before, inside after). Beach Cave clear 45001 frames, exit 0, interpreter 0 calls. ctest 14/14.
- **Next:** unchanged; see below.

## 2026-10-29: the map's blinking leader icon moved into the native map

- **Reported (user):** with the map at the bottom left, the blinking leader dot still showed in the middle of the game picture.
- **Cause:** the icon is not a map tile but a sprite: `FlashLeaderIcon(only_top_screen)` (ov29 EU `0x0233A5F4`) calls `AddSimpleObjToOam` every frame,
  visible 8 of every 16 (counter EU `0x0237DBB9`), at the leader's map cell (`ov29_0235376C` = EU `0x02354384`, s16 x at +2, y at +4; x >= 100: none).
  Second sprite (dungeon screen) only when r0 = 0. `eos_minimap_entry` only blanks BG1, so the sprite stayed.
- **Done:** `instead` hook `eos_leader_icon` (`cfie_hooks.cpp`): while `native_minimap`, reports the cell (`cfie::leader_icon_x/y/calls`) and sets r0 = 1, so the
  game keeps its blink counter and the top-screen icon but draws nothing over the dungeon. `team_update` passes it as `TeamPanelView::leader_x/y`
  (map image px: 4x, 4y - 8; measured against the game's own sprite at DS 84,88 for cell 19,22); `Overlay` draws `.map-leader` (blue ring #0060b0 round
  cream #f8e098, 4 x 4 map px) over the map, blinking 8/16 at 60 Hz wall clock. Team overlay off = the game's own icon, unchanged.
- **Evidence:** `/tmp/dot2` (hook only): no icon pixels in 6 consecutive shots, before 4 of 6 had it. `/tmp/dot3/maps.png`: icon in our map above the yellow
  team dot, same offset as the game's (`/tmp/dot4/zoom.png`, overlay off). Beach Cave clear 45001 frames, exit 0, interpreter 0 calls; icon colour only inside the map.
- **Open:** blink is wall-clock, not the game's counter (not in phase with it; fine at 60 fps). Upward dungeons and the top-screen map option untested.
- **Next:** unchanged; see below.

## 2026-10-29: controls overlay (key legend + live input)

- **Asked (user):** a control overlay to make testing easier (chosen: key legend with live input, not a debug panel).
- **Done:** `settings.controls_overlay` (`display.controls_overlay`, off by default; Settings > Interface > "Controls overlay") and a new bindable action
  `Show controls overlay` (`controls.show_controls`, default key Grave = the key left of 1, `^` on German keyboards). Panel at the top right of the window
  (`Overlay::update_controls`, `ui/overlay.cpp`; styles `.controls-panel`/`.ctl-*` in `overlay.rcss`): L/R, D-pad, Select/Start, XYAB diamond, each with its key
  (and pad input while a gamepad is connected), lit while the game gets the button (`main.cpp` `controls_update`, from the final `b | presses_`, so script
  input shows too; lit >= 6 frames so taps show), then touch position, analog stick, frame number, "Replay" during `--input-script`. `ui::ControlsView` is mutex-guarded (set on the emulation thread).
- **Evidence:** Beach Cave resume replay + `press Right+Y` / `touch 100,80`: `/tmp/ctl3/sheet.png` (Right and Y lit, "Touch 100, 80"). ctest 14/14.
- **Open:** footer spacing looks tight at small sizes (font); the panel does not step aside for game windows at the top right (none seen in dungeons; ground mode untested).
- **Next:** unchanged; see the next section.

## 2026-10-29: desktop launcher

- **Done:** `~/Desktop/skypc.desktop` (and the same file in `~/.local/share/applications`) starts the dev build `build/game/skypc` with the EU ROM, icon from
  `game/res/skypc.ico`. Evidence: its Exec line run with `--exit-after-frames 300 --read-only-save` boots the cart and exits 0.
- **Open:** the launcher runs the dev build, not the AppImage (`dist/` is 0.4.0-alpha from 10-27). The packaged AppImage still has its own `skypc.desktop`.
- **Next:** unchanged; see the next section.

## 2026-10-29: dungeon overlays work at any window size, aspect and live resize

- **Asked (user):** the overlay column must work in every supported resolution; fully dynamic resolution.
- **Done:**
  1. **Pure layout** `overlay::layout` (`game/src/overlay_layout.{hpp,cpp}`, no UI): input = window rect + main picture rect + cards/floor/map, output = boxes. Column 20% of the
     **window** width (or the room left of the game's 4:3 part + 7 DS px when that is >= 12%), font 2.1% of the picture height capped by the column (width/11.5) and card width <= 15 em;
     map <= 30% of the height; cards at the window top, map at the window bottom, so letterbox bars (32:9, portrait, square windows) get the overlays and the game stays clear; if the window is
     too short for cards + 15% clear middle + map, everything shrinks. `ui::team_layout` wraps it; `TeamPanelView` now carries the window (`sw/sh` from `Presenter::layout_width/height`).
  2. Borders of cards, portrait, bars, map and floor tab are in `em` (scale with the overlay), not `dp`.
  3. **Test** `test_overlay_layout` (ctest `overlay_layout`): real picture rects from `Presenter::layout` with the dungeon extra the game would use, for 27 named sizes (640x360 to 7680x4320,
     portrait 1080x1920/2160x3840, 1200x300) and a sweep 400-8000 x 300-4400, all 6 aspect settings, 1-4 cards, 3 map shapes: inside the window, <= 20% width, clear middle >= 14%,
     cards not stretched, map shape kept, font >= 9 px for windows >= 540 px, clear of the game's windows when there is room. `--table` prints the numbers.
  4. **Test aids:** `--window-size WxH` (start size; with `SDL_VIDEO_DRIVER=offscreen` exactly that, no compositor), `--resize-at-frame N WxH` (live resize).
- **Evidence:** offscreen shots at 1280x720, 1920x1080, 1920x1200, 2560x1080, 3840x2160, 5120x1440, 1080x1920, 1024x768, 640x360 with `EOS_FAKE_TEAM=4` (`/tmp/res_sheet.png`,
  `/tmp/res_portrait.png`); live resize on Wayland 1280x720 -> 1700x600 -> 900x900 relays out (`/tmp/resize2/sheet.png`). ctest 14/14.
- **Open:** The offscreen driver cannot test resizes (its EGL surface keeps the first size: only the old area is drawn). Offscreen runs show the gamepad stylus cursor (a connected pad's
  right stick). At 16:10 and 4:3 the column covers the game's left 8-30 DS px, so cards/map hide under game windows there. The picture-in-picture inset (`dungeon_inset`, off by default) is not avoided.
- **Next:** (1) user look at their own window size; maybe a size setting (scale factor into `overlay::Input`); (2) test `team_overlay` off; (3) fog/dark floors at 21:9; (4) Treasure Town save.

## 2026-10-29: dungeon overlays in a left column: compact team cards top left, the game's map bottom left

- **Asked (user):** smaller team panel (4 members filled the screen), the map at the bottom left, overlays only in the left 20% of the screen, the left middle clear.
- **Done:**
  1. **Map out of the DS picture:** the dungeon map is engine A **BG1** (8bpp, ext palette slot 1, palette 1; tilemap columns 1-28, rows 1-16, entries 0x1140 + n; BG1 also has window text,
     chars < 0x140). Every map entry goes through `ov29_02339F2C(x, y, entry, screen)` (EU `0x0233AAFC`): `instead` hook `eos_minimap_entry` keeps screen-0 entries in `cfie::minimap_cells`
     and, while `cfie::native_minimap` (= `settings.team_overlay`), writes the game's blank 0x1000 instead.
  2. **Native map:** `eos::read_minimap` (`team_overlay.cpp`) builds 224 x 128 RGBA from those entries, the BG1 chars in VRAM and the BG ext palette (new `Runtime::peek_bg_ext_palette`, VRAM E/F/G
     as melonDS maps them); every 6 frames (team_update cadence). The UI gets it through `ui::set_minimap_image`; `host.cpp` `Renderer` keeps one texture (`minimap:0`) and replaces its
     pixels before each UI frame. Zoom: the map shows only the floor's normal-floor extent + 1 tile (`eos::read_floor_extent`, dungeon + 0x40E0, 56 x 32 tiles of 20 bytes; min 24 x 16 tiles),
     re-read on a new floor; the map element is moved/clipped inside its box (`.map-view` overflow hidden).
  3. **Layout** (`ui::team_layout`, `overlay.cpp`): a left column of 20% of the picture width, or the left side + 7 DS px when that is >= 12% (16:9: 14.5%; 21:9: 20%; 4:3 and 16:10: 20%
     over the picture). Cards at the top (font min(2.1% h, width/11.5), card 3.55 em), map at the bottom (column width, <= 30% h, shape of the floor), floor tab ("B1F") on top of the map.
     4 members: cards end at 33% of the height, map starts at ~66% (`EOS_FAKE_TEAM=4` repeats members for layout tests). Cards and map each hide while a game window (WINDOW_LIST rect +8 px frame) overlaps them.
- **Evidence:** `/tmp/lay4/frame_005600.png` (16:9, 4 cards, map), `/tmp/lay_4x3/frame_005600.png`, `/tmp/lay_sheet.png` (4:3/16:9/21:9, menu open), `/tmp/logwin.png` (battle log: map beside it at
  16:9, hidden under it at 4:3), `/tmp/map-clear/crops.png` (B3F map growing, boss room map with red enemies). Beach Cave clear at 16:9: 45001 frames, exit 0, 0 interpreter calls. ctest 13/13.
- **Open:** Turning the team overlay off mid-dungeon leaves the game's map blank until the game redraws it (next menu close / floor). The game closes its own map while hint dialogues/menus are open,
  so ours goes too (as on the DS). Map lines are thin (1 DS px, linear filtering). Not resizable yet. Map colours/backdrop not tuned; team panel off = game map back (not tested).
- **Next:** (1) test `team_overlay` off (game HUD + map back); (2) user look at the column at their window size; maybe a size setting; (3) fog/sandstorm and dark floors at 21:9;
  (4) Treasure Town save.

## 2026-10-29: tile grid (Y) as wide as the floor; low-HP blink verified; team panel steps aside for game windows

- **Done:**
  1. **Tile grid:** `DrawTileGrid` (ov29 EU `0x02337FF8`) and `HideTileGrid` (`0x0233836C`) replaced (`eos_tile_grid_draw`/`eos_tile_grid_hide`, `cfie_hooks.cpp`). The grid is engine A
     **BG2** (64 x 32 ring buffer, same scroll as the floor BG3, `sub_02051D8C` layer 0); it is now drawn 33 + 2*ceil(extra/8) columns from the camera column minus the extra, with the
     game's rules (3 x 3 entry sets at dungeon + `0x1212C` blank / `0x1213E` grid / `0x12150` highlighted; blank where CannotStandOnTileNoMonsterCheck or !CanSeePosition; 6 tiles
     along the facing direction highlighted; grid only with GetGridsOption). Hide clears all 64 columns (the game's clears 32). `ffcc_map_layers` now continues BG2 as well as BG3.
  2. **Low-HP blink tested:** leader HP poked to 5 (`--poke-at-frame 5500 0x021BAE78 5`): card bar red "5/33"; with the main menu open the game's window frames alternate pink/blue every
     16 frames, as with the original HUD.
  3. **Panel vs. game windows:** the main menu opens at the top left under the team panel (Moves/Items/Team were covered). `eos::read_main_windows` (`team_overlay.cpp`, WINDOW_LIST
     EU `0x022A921C`, 20 x 0xE0, x/y/w/h at +4 in 8-px units, screen at +8, valid at +0xB6) + `ui::team_panel_box` (same metrics as the panel): `main.cpp` `panel_under_window()` hides
     the panel while a SCREEN_MAIN window overlaps it.
- **Evidence:** `tests/eos_tile_grid_smoke.txt` (header has the command; `EOS_WARP_OFFSET=-3,0`, 21:9): grid reaches the room's right wall in the side, old build stops at the 4:3 edge
  (`/tmp/gw_5800.png`, old top / new bottom). Corridor tiles in the dark stay blank, as in the original (CanSeePosition). Beach Cave clear at 16:9 with the grid hooks: 45001 frames,
  exit 0, 0 interpreter calls (`/tmp/grid-clear/sheet.png`). `tests/eos_low_hp_menu.txt`: `/tmp/hp4/sheet.png` (panel hidden under the menu, blink), panel back after B (`/tmp/hp5/close.png`). ctest 13/13.
- **Open:** With 4 team members the panel (~140 DS px tall) reaches the bottom message box (y 128+), so it will hide during battle messages; 1-2 members do not. Window anchoring flags
  (`x_offset_end`/`y_offset_end` in the trailer) are ignored: a right/bottom-anchored window could be placed wrong in the test. Empty-belly blink still untested (poke belly at info + 0x146).
- **Next:** (1) better panel placement than hiding: move it into the left side when the side is wide enough (>= panel width), and/or shrink it for 3-4 members; (2) fog/sandstorm and
  dark floors at 21:9 (`RenderWeather3D`); (3) minimap at the picture's edges (P1); (4) Treasure Town save (script the Drenched Bluff ending).

## 2026-10-29: dungeon HUD: the game's top line is gone, its data is in the port's team panel (top left)

- **Asked (user):** remove the game's own dungeon HUD, put its data in the custom team panel, move the panel to the top left.
- **Found:** the HUD line ("B1F Lv. 5 HP 33/33" + HP bar) is `DisplayUi` (ov29 EU `0x0233645C`), drawn as 3D elements through `DisplayCharTextureUi`/`DisplayNumberTextureUi`/
  `sub_0201F2A0` (found with a temporary `before` hook on Render3dElement64 logging `lr`; BG1/BG2/OAM hold nothing there). It also makes the window frames blink when the leader's HP
  is low (palettes 0/1) or the belly is empty (palette 3).
- **Done:** `ov029 0233645c instead eos_dungeon_hud` (`cfie_hooks.cpp`): while `cfie::native_dungeon_hud` is set (frontend: `settings.team_overlay`), it keeps the blinking (HasLowHealth,
  CeilFixedPoint of the belly, SetScreenWindowsColor / SetBothScreensWindowColorToDefault as in the original), skips all drawing, and publishes the floor (`dungeon+0x749` + s16 `+0x1E`,
  `DungeonGoesUp(dungeon+0x748)` for "3F" vs "B3F", 0 in a boss fight) and a call counter (`cfie::hud_floor`, `hud_floor_up`, `hud_calls`). With the panel off the game's HUD runs as before.
  The panel (`ui/overlay.cpp`) now sits at the top left of the main picture (margin 2% of its height) and has a floor box ("B1F", HUD orange) under the cards; the box shows only while the game
  calls DisplayUi (it stops while its HUD is hidden). Level and HP were already on the cards.
- **Evidence:** Beach Cave B1F resume at 16:9 (`/tmp/hud3/frame_005400.png`): no game HUD line, panel top left, "B1F" under it. Panel off via `--set-at-frame 5000 display.team_overlay=false`
  (`/tmp/hud4/frame_005400.png`): the game's HUD is back. Beach Cave clear at 16:9, 45001 frames, 0 interpreter calls (`/tmp/hud-clear/sheet.png`, `floors.png`: B1F, B2F, B3F, B4F; no
  floor box in the boss fight). ctest 13/13.
- **Open:** low-HP / empty-belly blinking not seen in a test (code follows the asm; no scripted low-HP state). Belly, status ailments, held item and dungeon name are not on the panel
  (the game's HUD line never had them). The panel still covers up to ~65% of the picture's height with four members. Not checked in a dungeon that goes up (no save).
- **Next:** (1) test the low-HP blink (fight in Drenched Bluff, or poke the leader's HP); (2) maybe dungeon name/belly in the floor box; (3) earlier next steps: DrawTileGrid in the sides,
  fog/dark floors at 21:9, minimap at the edges, Treasure Town save.

## 2026-10-29: title card after Beach Cave fixed in the wide picture (fades cover the sides)

- **Reported (user):** the cutscene after Beach Cave (narration on black, then the game's title card) was broken in the single wide layout.
- **Cause 1:** the title card's ground background (bg_list id **286**, `S07P02A`, a 528 x 192 map) is a strip of two separate 256-px pictures (plain stone at
  camera x 3, stone + logo at x 267). The game cuts between them by moving the camera; `eos_ground_camera` clamped it to [extra, max-extra] (3 -> 40, 267 -> 232),
  so each picture slid off centre and the neighbour showed in the sides (plus a black seam). **Fix:** `is_still_picture()` in `cfie_hooks.cpp` (ground_bg + 0x1BE = bg id;
  map_render is ground_bg + 0x210 / + 0x264): no clamp, no `ffcc_map_scroll`, and `cfie::still_picture` makes `wanted_extra()` 0, so the card is 4:3 with the blurred bars.
- **Cause 2:** the narration's black (and the fade before it) is one untextured 3D quad (0,0)-(256,192), triangle strip, alpha 31. Outside dungeons the 3D viewport was the
  4:3 middle, so the beach stayed bright in the sides. **Fix:** wide ground maps now use `ffcc_wide_3d_sides` like dungeons (wide viewport, vertices squeezed to their 4:3 place,
  `main.cpp`), and the melonDS vertex patch leaves an untextured vertex of a flat projection (`ProjMatrix[11] == 0`) that sits on the left/right screen edge unsqueezed, so
  full-screen fades/tints reach the picture's edges. Trap: EoS's flat projection has `ProjMatrix[15] = 0x400000`, not 0x1000, so it counts as "perspective" in the patch.
- **Evidence:** Beach Cave clear, single layout 16:9 (1280x720, extra 40), 45001 frames, 0 interpreter calls: fade at 41600 and narration 41700-42800 fully black across the
  width, title card 42900-43800 centred 4:3 (`/tmp/bc-fix3`, `/tmp/bc-fix-sheet.png`); Crew Room resume pixel-identical to the previous build at frame 6000; Beach Cave B1F
  resume unchanged; ctest 13/13.
- **Debug aid:** `EOS_LOG_CAM=1` logs each ground camera change: render struct, bg id, game x -> used x, extra, chunk column, scroll, max.
- **Open:** only bg 286 is listed. Other backgrounds one screen tall and wider than the screen (e.g. 289-291 `S11P02A-C`, 296/297 `S13P04A/B`, 313 `S21P01A`: 528 x 192)
  may be picture strips too; add their ids when a scene shows a neighbour in the sides (`EOS_LOG_CAM=1` gives the id). The Crew Room at 16:9 shows the room left of centre
  with the map's navy fill on the right (unchanged by this fix).
- **Next:** (1) watch for other picture-strip scenes in later chapters; (2) earlier next steps still stand: `DrawTileGrid` in the sides, fog/dark floors at 21:9, HUD/minimap
  at the edges, Treasure Town save.

## 2026-10-29: dungeons are wide (16:9 and wider): more floor, darkness, monsters in the sides

- **Policy (user):** game functions the port must fundamentally change may be decompiled and rewritten as `replace` hooks (skill, HANDOFF, memory updated).
- **Done:** Dungeon floors now fill a wide picture (dungeon cap `kMaxDungeonExtra` 112 px per side; sprites `kMaxWideObj` 96). All in `game/src/cfie_hooks.cpp`, hooks in `game/config/eosEU/hooks.txt`:
  1. **Floor tiles** (engine A BG3, a 64 x 32 ring buffer scrolled to the camera, shadow at `0x021B7820`): `UpdateTrapsVisibility` (ov29 `0x02337B1C`, full redraw), `ov29_0233711C`
     (edge column) and `ov29_023372A4` (edge row) are replaced: 33 + 2*ceil(extra/8) columns, edge columns moved out by the extra. Tile data still from the game
     (`ov29_02336DB0`, `sub_02051D8C`, `sub_02051E60`). A width change redraws from the task yield hook.
  2. **Darkness** (3D tiling rectangles at half alpha, not windows): `ov29_022ED184` ported to C++ with the 0/256 edges at -extra/256+extra (corridor frame + light circle, room bands + corners).
  3. **Sprites:** `sub_0201B9B0` (AddWanFragmentToOam's off-screen test, x < -64 or >= 256) widened; `IsPositionVisibleAndOnScreen` (ov29 `0x022E3624`, +-6 tiles across) widened to 6 + ceil(extra/24)
     so ShouldDisplayEntity draws monsters in the sides (also lets their messages show; intended).
  4. melonDS patch (`third_party/CMakeLists.txt`): `ffcc_map_layers` (engine A layer bitmask continued into the sides: BG3 in dungeons), `ffcc_wide_3d_sides` (3D viewport wide + every vertex squeezed
     to its 4:3 place, so only geometry past the 4:3 edges reaches the sides), `ffcc_wide_obj` (engine A OAM x 0..256+n-1 is right of the screen). All three are 0 outside dungeons.
  5. Gate (`main.cpp` `wanted_extra`/`dungeon_wide()`): dungeons widen like ground maps; `EOS_NO_DUNGEON_WIDE=1` keeps them 4:3.
- **Evidence:** Beach Cave clear at 16:9, 45001 frames, all floors + boss + guild, 0 interpreter calls (`/tmp/dun-clear`); corridor/room darkness to the edges at 16:9 and 21:9
  (`/tmp/dun-walk2/sheet.png`, `/tmp/dun-cmp.png`: stairs visible at the far left at 21:9); partner warped 7 tiles right is drawn in the right side at 21:9, off screen at 4:3
  (`EOS_WARP_WHO=1 EOS_WARP_OFFSET=7,0`, `/tmp/dun-pcmp.png`); 4:3 side layout unchanged; Crew Room ground wide unchanged; ctest 13/13.
- **New debug aids:** `NTR_WATCH=<hex lo>-<hex hi>` logs the recompiled function (+lr) writing guest memory or I/O there (found the floor and GX writers); `--dump-at-frame` also prints
  both 2D engines' BG/window/blend registers; `--dump-ram-at-frame N f` also writes `f.bgvram` (engine A BG VRAM 64 KB); input-script `warp` takes `EOS_WARP_OFFSET=dx,dy` (relative to the
  leader) and `EOS_WARP_WHO=<team slot>`.
- **Broken / open:** Not checked: DrawTileGrid (the Y-held grid overlay, ov29 `0x02337FF8`, still 33 columns: grid missing in the sides), weather/fog 3D (`RenderWeather3D`), the
  minimap/HUD stay in the 4:3 middle (P1 HUD placement), screen shake (BG scroll moves, sides follow), 32:9 (sprites stop 16 px short at extra 112), dungeon menus with a ground backdrop.
  Monsters past 6+n tiles vertically are unchanged (the picture is not taller). Engine B (top screen) is still wide too in dungeons (`wide_2d`), not visible in the single layout.
- **Next:** (1) `DrawTileGrid`/`HideTileGrid` the same way (grid in the sides); (2) look at a fog/sandstorm floor and a dark (non-luminous) floor at 21:9; (3) dungeon HUD/minimap at the
  picture's edges; (4) Treasure Town save.

## 2026-10-28: team panel has the real portraits and the game's look; PX decoder bug fixed

- **Done:** Each team card now shows the monster's **portrait**, decoded natively from the player's ROM (`FONT/kaomado.kao`: 40 pointers per monster id, slot 0 = normal
  expression; 48-byte palette + an AT4PX block of 5x5 4-bit tiles): `game/src/portrait_table.{hpp,cpp}`, shared decoder core in `level_table.cpp` (`at4px_decompress`).
  The pictures go to the UI as 40x40 RGBA (`ui::set_portrait_image`, source name `portrait:<id>` handled in `ui/host.cpp` `Renderer::LoadTexture`, drawn by an RmlUi
  `image()` decorator). The cards were restyled after the game's windows (`overlay.rcss`): dark panel in a blue frame, portrait in a white frame, hero name blue and partner name yellow as
  in the game's messages, orange "HP" label, white-outlined HP bar (green/amber/red) with "33/33", thin exp bar, "Lv." in light yellow. Verified in B1F with Shinx and Piplup. New
  test `test_portrait_table` (ROM needed): 652 portraits decode with several colours.
- **Bug fixed on the way:** the PX decoder's flag patterns for control flags 2-4 were wrong (`level_table.cpp`, written earlier "against the game's output"): decoding the game's
  own `DecompressAtNormal` (arm9 0x0201F5CC, in `pmd-sky/asm/main_0201E3AC.s`) gives `{0,-1,0,0} {0,0,-1,0} {0,0,0,-1}`, and portraits decoded with the old table show noise (645 of 652
  differ). 60 of the 571 level-up tables decoded differently too (all still rising, so the test could not tell); the corrected table is now used for both. ctest all pass, 571 tables, 0 bad.
- **Open:** Only the normal expression; the card does not show status ailments, belly or the held item. Portrait scaling is smooth (linear), not pixelated. Female/alternate forms (ids >= 600)
  use their own kaomado slot if present, else no portrait. Treasure Town still untested.
- **Next:** (user) look at the ending; then script it to the Crew Room and save at Treasure Town; maybe status icons on the cards.

## 2026-10-27: native dungeon team panel (no DS screen involved); Drenched Bluff clear script re-tuned

- **Done:** The dungeon team list is now the UI's own panel, not crops of the game's "Team stats" top screen. `eos::read_team` (`team_overlay.cpp`) reads each
  member's nickname (team table: `TEAM_MEMBER_TABLE_PTR` 0x020B138C -> `active_team_rosters` +0x936C, 104 bytes per member, `name[10]` at +0x5E), level, HP, max HP
  and exp from guest memory; `main.cpp` `team_update()` fills `ui::TeamPanelView` (`ui.hpp`), and `Overlay::update_team_panel()` (RmlUi, styled in `overlay.rcss`) draws a card
  per member (name, Lv, HP numbers, HP bar green/amber/red, exp bar) over the left of the main picture, sized by the picture's height; hidden outside dungeons (the empty
  boxes in guild scenes are gone). The poke of the "Top screen" option (and `kTopScreenOption`, `team_items`, the `Region` crops) is no longer used for this: neither DS screen is read.
  Verified in B1F/B5F/B6F shots (names, levels, HP change in fights), ctest 12/12.
- **Also:** Dropping the option poke changed timing slightly, so `tests/eos_drenched_bluff_clear.txt` was re-tuned (B+A before the warp, warp sent twice, 7 blocks of 5600 frames, no A presses
  after the last Proceed). It ends on the first scene of the ending ("Piplup: Oh! Look at that!") at about frame 43000 in both layouts, 0 interpreter calls. Run it with
  43300 frames. The script is still blind-timed (fights can shift a block), so if a floor is ever missed add another block.
- **Open:** The panel has no portraits/sprites (the sprites came from the other screen): names only; species icons would need the game's sprite/portrait data drawn natively.
  Ending after "Oh! Look at that!" is unscripted (user will look). `video.cpp` still has the unused `OverlayItem` Bar/Region drawing. Treasure Town still untested.
- **Next:** script the ending to the Crew Room and save at Treasure Town (`scenarios/eos-town/start/game.sav`); decide about portraits (read the game's portrait/sprite data and draw it natively).

## 2026-10-27: Drenched Bluff cleared by script (stairs via the Ground menu); ending left for the user

- **Done:** `tests/eos_drenched_bluff_clear.txt` clears Drenched Bluff from its B1F quicksave in 6 blocks and stops at the start of the ending (Spoink's
  "Th-thank you!" in the guild, frame ~35000): `EOS_SAVE=scenarios/eos-drenched-bluff/start/game.sav bash tools/eos_smoke.sh tests/eos_drenched_bluff_clear.txt 36200 /tmp/db-clear 3200 --scale 1`
  (0 interpreter calls). Each block: `warp` (the game's TryWarp, now **exact onto the stairs** by default; `EOS_WARP_NEAR=1` for within 2 tiles), 3 x A to dismiss "warped!", X for the
  main menu, **Ground** (the user's tip: the menu entry that interacts with the tile under you) -> Stairs menu -> Proceed, then A presses for the floor's dialogue.
  Trap: the main menu **remembers its cursor**, so only the first block presses Down (4x) to reach Ground; Down again lands on Rest (Quicksave/Give Up). The older `go`
  step still exists but is not needed.
- **Broken / open:** The ending (guild scenes after the job, then Treasure Town) is not scripted: the user asked to look at it first. Seen in the shots: in guild
  dialogue scenes the dungeon **team overlay is drawn as two empty boxes** at the window's left edge (should be hidden outside dungeons). Treasure Town still untested.
- **Next:** script the ending after the user has looked at it (A presses, then the Crew Room), save a normal save at Treasure Town (`scenarios/eos-town/start/game.sav`),
  then test the wide picture there; hide the team overlay outside dungeons.

## 2026-10-27: dungeon test aids `warp` / `go` (Treasure Town still not reached)

- **Done:** Two input-script steps for dungeon tests (no cheating of saves; they only move the leader): `<frame> warp` makes the game's own `TryWarp`
  (ov29 `0x02321770`, called from `debug_warp()` at the top of `eos_dungeon_task_yield` in `cfie_hooks.cpp`) put the leader within 2 tiles of the stairs
  (`WARP_STAIRS_2`; `EOS_WARP_EXACT=1` uses `WARP_POSITION_EXACT` with the position from `GetStairsSpawnPosition`, verified to land on the stairs tile).
  Traps found: `TryWarp`'s 4th arg is a **pointer to a `struct position`** (not packed), and the scratch slot must be below a lowered `sp`; `GetLeader`/`GetLeaderAction`
  are hardly called while the game waits for input, so the task yield is the per-frame place for a hook. `<frame> go [frames]` steers the D-pad toward the stairs from the game's
  own leader/stairs positions (`cfie::leader_*`, `stairs_*`). Verified: a warp + A presses + step off/on + A takes B1F -> B2F -> ... -> B6F (Drenched Bluff) in one
  replay (`/tmp/db8`, `/tmp/dbs/*.txt` generators, not committed). ctest 12/12.
- **Broken / open:** Not reliable end to end: after B6F (Piplup's dialogue, fights) the scripted chain stalls - a stray direction press lands in the Stairs menu (cursor on Info),
  and the `go` + A variant never opened the prompt on B1F. The warp message ("warped!") needs an A press before the leader can move. Boss/story end of the job
  is not scripted, so **Treasure Town is still untested**.
- **Next:** make the descent prompt-aware (read the menu state, or call the game's stairs handler), then script B6F onwards and the job's end; or supply a save
  at `scenarios/eos-town/start/game.sav`.

## 2026-10-27: widescreen edge defects fixed (cap, per-map width, gate for fixed aspects)

- **Done:** (1) `kMaxWideExtra = 96` (`cfie_game.hpp`): the picture is never wider than the 512-px ground tilemap holds, so 32:9 no longer wraps a sliver of
  map in at the far edge. (2) `cfie::map_extra_limit` (set by `eos_ground_camera` from the map's camera room, `max_x / 2` rounded to 8): `wanted_extra()` returns
  `min(aspect/window extra, 96, limit)`, so a narrow room gets a narrower (e.g. 64 px: Crew Room) picture instead of black/blank sides; the renderer is remade
  when the map changes. (3) A fixed `--aspect`/Settings aspect now goes through the same ground-only gate as Auto, so dungeons, title and intro are 4:3 with the
  blurred bar fill instead of a black-barred wide picture. Verified: Crew Room at 16:9/21:9/32:9 (`/tmp/wide2-sheet.png`: no black strips, no wrap), Drenched Bluff at 21:9
  (4:3 with blurred sides, team overlay inside the picture), ctest 12/12, 64001-frame opening at 21:9 with 0 interpreter calls (widths used: 0, 16, 24, 96 px).
- **Broken / open:** Treasure Town still untested (no save). 21:9 and 32:9 windows now show at most a 96 px (or the map's) extra, so very wide windows get blurred bars
  beside a ~21:9 picture - that is the intended limit until the 2D tilemap path is widened. Maps wider than the picture but with art that ends early still show the
  game's own backdrop colour. `EOS_FORCE_EXTRA` now only applies with Auto aspect.
- **Next:** Treasure Town with a save (streaming, many NPCs), dungeon wide view (separate renderer), then widening the tilemap beyond 96 px if 32:9 matters.

## 2026-10-27: widescreen test pass (Crew Room at 4:3/16:9/21:9/32:9, dungeon at 21:9); rebuilt AppImage smoke OK

- **Done:** Rebuilt `dist/SkyPC-0.4.0-alpha-x86_64.AppImage` with the 0.4.0 / no-update-check changes: `--smoke` prints `SMOKE OK`.
  Widescreen runs (`EOS_LAYOUT=default EOS_SAVE=scenarios/eos-guild/start/game.sav tools/eos_smoke.sh tests/eos_resume_smoke.txt 4501 /tmp/wide-<a> 500 --scale 1 --aspect <a>`,
  1280x720 window, single-screen layout): all four aspects run 4501 frames with 0 interpreter calls; extra width per side 0 / 43 / 100 / 214 px. Contact sheet `/tmp/wide-sheet.png`.
  Drenched Bluff save at 21:9 (`/tmp/wide-dun.png`): the quicksave prompt and the dungeon floor stay 4:3 (as designed); team overlay sits at the window's left edge, over the bars.
- **Broken / open (seen in the shots):** (1) Crew Room is a small map: at 16:9 the right side shows flat backdrop colour past the map edge; at 21:9 a ~100 px
  black strip appears at the left and backdrop at the right; at 32:9 (214 px) black strips both sides and a sliver of the map wraps in at the far right edge
  (the tilemap cap, ~+96 px, is exceeded). So **map-edge fill is now the most visible wide-picture defect**, 32:9 needs a clamp of `extra` to the supported
  width. (2) Treasure Town still untested: no save past Drenched Bluff exists (`scenarios/eos-town/start/game.sav`). (3) Dungeons are 4:3 with the team overlay outside the picture.
- **Next:** (a) clamp `extra` to what the tilemap path supports (~96 px) or repeat/mirror the map edge instead of black; fill past-edge with the map's edge colour or a blur
  of the picture like the bars; (b) get a Treasure Town save or script a Drenched Bluff clear; (c) dungeon wide view.

## 2026-10-27: version 0.4.0, update check off, stale FFCC AppImage removed

- **Done:** CMake `project(SkyPC VERSION 0.4.0)`. `report::kRepositoryUrl` and the update check's `kReleasesUrl` are now empty (SkyPC has no repo yet):
  no update check runs, `open_url("")` and `issue_url` do nothing, the "Check for updates" row and "Open the project page" button are gone. Leftover
  "Echoes of Time" strings in setup messages, crash dialog and settings header changed. Old root-owned FFCC AppImage deleted via `docker run alpine rm`.
  Full build + ctest 12/12 pass.
- **Unverified:** the AppImage was being rebuilt with these changes (log `/tmp/appimage-build.log`, smoke log `/tmp/smoke.log`) when this was written;
  the existing `dist/SkyPC-0.4.0-alpha-x86_64.AppImage` may still be the previous build until that finishes. Re-run
  `python3 tools/package.py linux --version 0.4.0-alpha` then `--smoke "<EU ROM>"` if unsure.
- **Open:** Crash/setup "report an issue" buttons now open nothing (no repo). `--update-check-as` flag still in `--help`. When a repo exists set
  `kRepositoryUrl` (`game/src/report.hpp`) and `kReleasesUrl` (`game/src/update_check.cpp`) and restore the settings row.
- **Next:** Treasure Town (needs a save), dungeon wide view, Windows zip test, US/JP.

## 2026-10-27: SkyPC AppImage built and verified; start screen has real art and icon

- **Done:** `python3 tools/package.py linux --version 0.4.0-alpha` -> `dist/SkyPC-0.4.0-alpha-x86_64.AppImage` (213 MB).
  `... --smoke "<EU ROM>"` -> setup builds the game with the bundled clang, "ROM ready", boots, `SMOKE OK`; `dist/smoke-linux.png` shows the
  Explorers of Sky start screen over the running game (Play/Settings/Quit, Welcome presets). Note `package.py ... linux` builds, `--smoke` only tests an existing AppImage.
  New generated art (no game assets): `tools/gen_start_art.py` -> `game/ui/res/prelaunch-bg.png` (sunrise sky, stars, floating islands, dark menu side);
  `tools/gen_app_icon.py` now draws a gold sky star -> `game/res/skypc.ico`. Screenshots via `python3 tools/ui_shots.py --exe build/game/skypc --only prelaunch`.
- **Broken / open:** Version string still `0.3.1-alpha` (CMake `project(... VERSION 0.3.1)`; `--version` only names the file). Update check/Report URLs still the FFCC
  upstream repo. The island art is plain (swap in better art anytime). Old root-owned `dist/FFCCEOT-Recomp-0.4.0-alpha-x86_64.AppImage` (213 MB) is stale: delete with
  `sudo rm` or a docker run. Not tested: Windows zip, other regions.
- **Next:** repo URL decision for update check, version bump in CMake, then Treasure Town (needs a save) and dungeon wide view.

## 2026-10-27: executable renamed ffcc -> skypc

- **Done:** CMake target/binary `skypc` (`game/CMakeLists.txt`, `tests/CMakeLists.txt`), `game/skypc.rc`, `game/res/skypc.ico`, log `logs/skypc.log`,
  `tools/*` and docs/skill paths (`build/game/skypc`). Data dir is now `SkyPC/ExplorersOfSky` (SDL pref path; `~/.local/share/SkyPC/ExplorersOfSky`)
  - **the old `FFCCEOT-Recomp/EchoesOfTime` data dir is orphaned**, so the game is set up again on first run. AppImage/zip are `SkyPC-<version>-*`,
  README_TXT and desktop entry say Explorers of Sky (EU hash only). Verified: full build, ctest 12/12, `tests/eos_opening_smoke.txt` 64001
  frames with 0 interpreter calls (`/tmp/skypc-opening`). The AppImage itself was NOT rebuilt (old `dist/FFCCEOT-Recomp-*` file is stale).
- **Left on purpose:** `ffcc_*` C symbols and `FfccWide*` melonDS patches in `third_party/`, `FFCC_*` CMake vars/env vars, `cfie` namespace
  (internal). Still FFCC: `kRepositoryUrl` and the update-check URL (`game/src/report.hpp`, `update_check.cpp`) point at the upstream FFCCEOT-Recomp
  repo, so "Check for updates" would offer FFCC releases - needs a SkyPC repo URL or `check_updates` off; icon art; start-screen background;
  CMake `project(FFCCEOTRecomp)`; `LICENSE`/`NOTICE` keep upstream credit on purpose.
- **Next:** decide the repo URL (then fix update check + Report issue), rebuild the AppImage (`python3 tools/package.py linux --version 0.4.0-alpha --smoke "<EU ROM>"`),
  new icon + start-screen art, leftover settings fields.

## 2026-10-27: spell radial and online/WFC code removed; .recomp.json and window title are Explorers of Sky

- **Done:** Removed the spell radial everywhere (`spell_ring.*`, overlay drawing + rcss + `ring-*.png`, sounds, `controls.spell_ring*`
  settings, `spell` input-script step/recorder, `cfie::request_spell/spell_*` stubs, `test_spell_ring`). Removed the online/WFC settings
  (`online.*`, console name, `--online-server`, `--console-name`, `cfie::online_buffer`, `online_dns`); the game's nickname is fixed "SkyPC".
  `.recomp.json` now describes SkyPC/EoS EU; window title `kTitle` and usage text updated. Full build links, ctest 12/12, boot smoke 1500
  frames (0 interpreter calls). The replay scripts (`tests/eos_*_smoke.txt`) were not re-run.
- **Left:** `rstick` script step and `analog_movement`/`hud_*`/`stable_textures` settings fields still exist (UI rows already gone). Binary is still
  `ffcc` (CMake target, `package.py`, workflows, desktop entry, docs, `tools/eos_smoke.sh`), AppImage file name `FFCCEOT-Recomp-*`, icon, `FFCC_*`
  env vars, `cfie` namespace. `runtime` keeps the generic `online_dns`/`console_name` options (melonDS glue).
- **Next:** rename `ffcc` -> `skypc` in one sweep (grep CMake, package.py, `.github`, docs, skill files), new icon/start-screen art, then the
  leftover settings fields; re-run `tests/eos_opening_smoke.txt` after.

## 2026-10-27: disk full -> CodeGraph index rebuilt for port/ only

- **Done:** Root disk hit 100% (the old `SkyPC/.codegraph` was 61 GB: 21 GB db + 40 GB WAL from a hung `codegraph sync`). User freed ~120 GB
  (index, Docker prune, Trash, /tmp scratch). Re-indexed with `codegraph init -i` inside `port/` (22k nodes, 52 MB, 6 s); `/.codegraph/` is now git-ignored.
- **Broken / open:** Two old `codegraph serve --mcp` processes predate the delete; restart Claude Code. pmd-sky is no longer indexed
  (index it separately in `pmd-sky/` if wanted, not at the SkyPC top level). Never run `codegraph sync` in a wait loop with `pgrep -f` (matches itself).
- **Next:** unchanged from the cleanup section below (spell radial + online code removal, `.recomp.json`, renames).

## 2026-10-27: cleanup - Wii cutscenes, AES/Wii disc reader, FFCC website removed

- **Done:** Deleted `site/` (FFCC web page), `tools/publish_site.py`, `tools/wii_disc.py`, `docs/WII_ASSETS.md`, `game/src/{wii_cutscenes,thp}.*`,
  `game/src/ui/wii_setup.*`, `common` AES + Wii disc reader and `tests/test_wii_disc.cpp`, the `wii_cutscenes` setting, stb include;
  removed stale `build-rc/`. Full `ninja` in `build/` links and `ctest` passes 13/13.
- **Left (deliberately, each touches input scripts/hooks):** spell radial (`spell_ring.*`, `main.cpp` `spell_ring()`, overlay, sounds,
  `cfie::request_spell`, `spell` script steps), online/WFC settings and `--online-server`, HUD/stable-texture settings fields, `.recomp.json`
  still names FFCC, `dist/` holds the old FFCC-named AppImage (213 MB, git-ignored). `tools/` was not regrouped: every script finds the
  repo via `parent.parent` and is named in CI, docs and the skypc-port skill.
- **Next:** remove the spell radial + online code in one pass (run `tests/eos_*_smoke.txt` after), fix `.recomp.json`, then the renames.

## 2026-10-27: start screen and settings rebranded to Explorers of Sky (build ok, not looked at)

- **Done:** Start screen title is now "Pokémon Mystery Dungeon / Explorers of Sky" (`game/src/ui/prelaunch.cpp`); theme colours
  moved to night-sky blue + sunrise gold (`game/ui/res/rml/theme.rcss`, `prelaunch.rcss`). Settings window (`settings_window.cpp`):
  FFCC text replaced (About, licence, ROM help); removed Wii cutscene setup + toggle, HUD position/size, Stable textures, the spell
  radial group, Analog movement, Fast loading, the whole Network tab and the WFC credit. UI only: the `Settings` fields and the
  code reading them (`main.cpp`, `cfie_hooks.cpp`, `spell_ring.*`, `wii_*`) are still there. `ninja ffcc` links.
- **Broken / open:** Not run or screenshotted. `prelaunch-bg.png` is an 82-byte placeholder (no art). Start-screen black side gradient
  still black (edit did not apply). Still FFCC: window title `kTitle` in `main.cpp`, `ffcc` binary/AppImage names, `package.py`
  strings, icon. Better polygons / Texture smoothing kept (3D only) - ask the user.
- **Next:** Run the build and read a start-screen screenshot (`tools/ui_shots.py`); add background art; rename title/binary/package
  strings; delete the dead settings fields and code behind the removed rows.

## 2026-10-27: AppImage build prepared (build running, not yet verified)

- **Update (user report "ROM lacks its own functions"):** `setup.cpp` `config_dir()` looked up embedded `../config/c2sp/*` but the build
  embeds `../config/eosEU/*` -> "This program lacks its own file functions.txt". Fixed (maps to eosEU; manifest default code now C2SP).
  Verified: AppImage rebuilt, `tools/package.py linux --smoke <EU ROM>` -> setup builds the game with the bundled clang, "ROM ready",
  boots, `SMOKE OK`, `dist/smoke-linux.png`. The start screen still shows the FFCC title/art/"Version 0.3.1-alpha": rebranding is the next job.
- **Done:** `python3 tools/package.py linux --version 0.4.0-alpha` (Docker, Ubuntu 22.04) compiles the whole program and runs ctest.
  First run failed only at ctest `common`: `tests/test_common.cpp` still expected the FFCC USA/EU hashes; rewritten for the EoS EU
  ROM (`c838a5ad...`, code C2SP, CRC `5d2537e9`). Second run started in the background, log `/tmp/appimage-build.log`;
  output goes to `dist/FFCCEOT-Recomp-0.4.0-alpha-x86_64.AppImage`. Result not checked when this was written.
- **Broken / open:** `tools/package.py` is still FFCC-flavoured: `README_TXT` lists the FFCC ROMs/hashes, the file name is
  `FFCCEOT-Recomp-*`, desktop entry/icon are `ffcc`. AppImage never booted with the EoS ROM (`--smoke` not run).
  Other regions still absent (US/JP).
- **Next:** check `tail /tmp/appimage-build.log`; then `python3 tools/package.py linux --version 0.4.0-alpha --smoke "<EU ROM path>"`
  and read `dist/smoke-linux.png`; then rename package/README/desktop strings to SkyPC / Explorers of Sky.

## 2026-10-27: gate fix, Crew Room scrolling check, Treasure Town blocked on a save
- **Done:** The overlay-13 gate was wrong (a resumed Crew Room has no overlay 13, so ordinary ground play stayed 4:3). The picture
  is now wide once the title menu has been up (`title_seen_`: overlays 0 and 1 loaded) and overlay 11 (ground mode) is loaded and
  no dungeon: the intro movie and title demo stay 4:3; the quiz, story, Crew Room and guild are wide. Evidence: opening replay
  `/tmp/g1` (64001 frames, 0 interpreter calls), `/tmp/sheet_g.png`; resumed Crew Room `/tmp/t3`.
- **Done:** Scrolling check in the Crew Room (map 384 px wide, camera range 0-128): walking right/left/down across chunk boundaries
  (`/tmp/tt4.txt`, `/tmp/sheet_t5.png`) keeps the extended map consistent, no black gaps, no stale columns, the tilemap window
  redraw (`eos_map_render_*`) works while the camera moves. Added `map_layer_calls` counter (mode-1 map layer updates).
- **Blocked:** Treasure Town. After the guild's morning cheer the story forces the first job (Drenched Bluff, scripted B1F
  tutorial), so Treasure Town only opens after that dungeon is cleared. No save here is past it. **Needs:** either a save from the real
  game in Treasure Town (put it at `scenarios/eos-town/start/game.sav`, run `EOS_SAVE=scenarios/eos-town/start/game.sav bash
  tools/eos_smoke.sh tests/eos_resume_smoke.txt 9001 /tmp/town 600 --scale 1`) or a scripted Drenched Bluff clear
  (`tests/eos_beach_cave_smoke.txt` is the pattern; floors need walking routes).
- **Next:** Treasure Town with a save (streaming over a map much larger than 512 px, many NPC sprites, shop menus), map-edge fill.

## 2026-10-27: the wide picture no longer breaks the intro (user report); 3D-drawn UI follows the width
- **Reported:** "the widening breaks the intro cutscene". Cause 1: the intro movie slides bitmap/rotation backgrounds in from beyond
  the 256-pixel edges (designed for 4:3); a wide picture shows them early and wraps others. Cause 2 (found while fixing):
  the dialogue boxes, portrait frames and totems are **3D polygons** (engine A's BG0 is the 3D layer), and the viewport
  shift into the middle of the wide picture was applied when the game sent the VIEWPORT command, so a width that changed after
  boot (the game sends it once) left them 40 px off. Now `ffcc_viewport_x()` applies it where a vertex is placed
  (`third_party/CMakeLists.txt`, GPU3D patches), so it follows the width in use, window resizes included.
- **Done:** (1) Widening is on only while overlays 11 and 13 are both loaded (`ground_` in `main.cpp`; the intro movie, title and
  the first quiz screens have 10/11/12 only, the game proper has 13): intro/title/quiz stay 4:3 with the blurred bar fill.
  Dungeons stay 4:3 too. (2) Only the ground map's own background layers continue past the DS edges: the hook publishes their
  scroll (`ffcc_map_scroll`), the compositor blanks every other layer outside 0-255 (`uMapScroll`), so windows, text boxes and
  bitmaps neither wrap nor overflow. (3) The frame loop re-syncs the video when the wanted width differs from the one in use.
- **Evidence:** 64001-frame opening replay `/tmp/f1/*` (0 interpreter calls), guild walk `/tmp/f2/*`, intro movie `/tmp/f3/*`;
  contact sheet `/tmp/sheet_final.png`; `/tmp/in21/frame_031800.png` (Guild entrance: portrait, dialogue box, totems aligned).
- **Debug aids added:** `EOS_FORCE_EXTRA=<px>` (fixed width in any layout, from frame `EOS_GROUND_AT`), `EOS_WIDE_DIP=<a>:<b>`,
  `EOS_NO_GROUND_GATE=1`, `EOS_LOG_MAP=1`, `--log-touch` also logs loaded overlays every 300 frames.
- **Broken / open:** Treasure Town not yet looked at. Quiz/title/intro could be widened later with per-scene work.
  Sprites/NPCs outside the DS 256 px are only drawn if the game places them. Map edges narrower than the picture show backdrop
  colour. US/JP addresses. 32:9 is capped at about +96 px (512-px tilemap).
- **Next:** Treasure Town (walk out of the guild; check streaming and sprite culling), map-edge fill, dungeon wide view.

## 2026-10-27: ground maps and story scenes in a wide picture (16:9+ from the window)
- **Done:** The 2D picture is now really wider, not just the texture. Pieces (all configure-time patches in
  `third_party/CMakeLists.txt`, plus game hooks):
  1. `FfccWideBG` / `VideoSettings::wide_2d` (always on in `wanted_video`): both 2D engines are `(256 + 2*extra)` wide (engine B
     draws the bottom/gameplay screen in EoS), the compositor no longer blanks backgrounds outside 0-255 (`uWideBG`), the final
     pass doesn't centre engine B, text backgrounds with a 256-px tilemap (windows, text boxes) show nothing past the screen
     (they repeated at the sides). `Frame::wide_2d` tells the presenter both screens span the wide picture; `screen_at`,
     the stylus cursor and the overlay crops map DS x into its middle.
  2. Game hooks (`game/src/cfie_hooks.cpp`, `game/config/eosEU/hooks.txt`, ov11): `eos_ground_camera` replaces
     `ov11_022EE9B0(map_render*, camera*)`: clamps the camera to `[extra, max-extra]` so the wide view stays inside the map and
     starts the tilemap window `extra` px earlier with the scroll moved to match (the game leaves only 16-40 px left of the
     screen). `eos_map_render_1/1w/2/2w` replace the four tilemap window renderers (`022ef3ec/538/6d8/900`: one or two
     backgrounds, wrapping or not) with a C version that draws as many 3x3-tile chunks per row as the picture needs
     (12 = the game's own when not wide, up to 20 = 64 tile columns, so extra <= ~96 px).
  3. Dungeons stay 4:3 (they're not drawn by the ground map code): `wanted_extra()` is 0 while overlay 29 is loaded; the renderer
     is remade at the transition (log `layout: picture is N px wider`).
- **Evidence (1280x720 window, 40 px per side):** `/tmp/w3/frame_006000.png` Crew Room, `/tmp/w4/frame_007400.png` Guild cheer
  scene (full-width room, dialogue box at its 4:3 place, no repeated text), `/tmp/sheet_w7.png` the whole opening (title demo,
  quiz, story, Guild entrance, beach, name entry) in wide; 0 interpreter calls over 64001 frames; tests pass.
- **Broken / open:** (a) Treasure Town and other big scrolling maps are not yet looked at (no save near it; expect the same
  renderers). (b) Sprites/NPCs outside the DS 256 px are only drawn if the game places them (culling not hooked yet).
  (c) Where the map is narrower than the picture the sides are the backdrop colour (black/brown), not a fill. (d) Some scenes
  (chapter title card) show dark bands at the sides; unchecked. (e) US/JP addresses.
- **Next:** (1) Get to Treasure Town (walk out of the guild with a script or make a checkpoint) and check streaming while walking.
  (2) OAM culling hook if NPCs pop at the 4:3 edge. (3) Dungeon wide view (separate renderer). (4) Map-edge fill.

## 2026-10-27: dynamic picture width (Aspect::Auto)
- **Done:** `display.aspect = auto` (new default, "Match the window" in the settings window): the picture's extra width per
  side is `window_extra(w, h)` = (192*w/h - 256)/2 floored to a multiple of 8 (whole tiles, so a drag-resize does not
  rebuild the renderer every pixel), capped at 32:9, recomputed on `SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED` through the
  existing `sync_video`. 1280x720 window: 40 px per side (`layout: picture is 40 px wider on each side` in the log).
  Fixed presets (16:9, 21:9, ...) still work. Your persisted `settings.ini` had `4:3`; set to `auto`.
- **Broken / open:** Only the frame texture is wider; EoS draws 2D, so the picture is unchanged until the 2D renderer and
  compositor produce wide scanlines (next step below).
- **Next:** unchanged from the previous entry (wide `GPU2D_Soft`, then map streaming / OAM hooks).

## 2026-10-27: ground map / Treasure Town viewport extension - findings and plan (no code yet)
- **How widescreen works today:** only 3D. `third_party/CMakeLists.txt` patches melonDS at configure time (string
  replacements: `FfccWideExtra`, viewport/projection tweaks); `runtime.cpp` sets it from `VideoSettings::wide_extra`; the GL
  frame texture is `(256 + 2*extra)` wide with the bottom screen centred. EoS ground mode is 2D (BG tilemaps + OBJ sprites), so
  none of this applies.
- **What a 2D extension needs:**
  1. A wider 2D scanline renderer: `GPU2D_Soft.cpp` (1547 lines, ~31 hard-coded 256-pixel loops/masks, `BGOBJLine[256*3]`,
     window masks, sprite x clipping, display capture) rendered at `256 + 2*extra`, output texture already supports a wide
     width. Apply as configure-time patches like the 3D ones (or fork the file).
  2. Valid content beyond x=0..255: text BGs are 512x256 tilemaps that wrap, so columns left/right of the view hold whatever
     the game streamed there. Small rooms (guild, houses) probably have the whole map resident -> may work as soon as (1)
     exists; scrolling maps (Treasure Town) need a **game hook** on the map/column streaming code (overlay 11, ground mode)
     to keep +-extra pixels valid, and a hook on the OBJ culling/camera so NPCs and the player's partner outside 0..255 are
     placed. Map edges narrower than the window need a fill (the blurred bar fill already exists).
  3. Per-scene decision: only widen when both screens are one scene or the map is the bottom screen; menus/dialogues stay 4:3.
- **Next (ordered):** (1) Find which 2D engine draws the bottom screen in ground mode and dump its DISPCNT/BGxCNT/OFS and VRAM
  at the Crew Room frame (`--dump-ram-at-frame`, add a VRAM/IO dump) to see how much of the BG map is resident beyond the
  view. (2) Make `GPU2D_Soft` width a runtime value (patch in `third_party/CMakeLists.txt`), render the Crew Room wide, look.
  (3) Hook the Treasure Town scroll streaming. Start from the overlay 11 symbols in `ref/pmdsky-debug/symbols/overlay11.yml`.
- **Open for the user:** how wide? (16:9 = +43 px/side in 3D units today; for 2D tiles +48 px = 6 tiles/side fits 21:9 partly).

## 2026-10-27: dungeon team overlay (left-centred list with sprite, HP bar, XP bar)
- **Done:** In dungeons the port draws the team list over the single screen (`display.team_overlay`, default on; code in
  `game/src/team_overlay.cpp`, `level_table.cpp`, `Presenter::set_items/draw_items` in `video.cpp`). Each row: the member's
  sprite, name/gender and "Lv / HP" text cut out of the game's own Team stats top screen (so the game's font and sprite
  animation are kept), plus the port's own HP bar (green/yellow/red) and XP bar (blue). Shots: `/tmp/to/frame_006000.png`
  (Beach Cave B1F, 2 members; Piplup Lv 5 exp 118 in 89..196 = 27%).
- **How:** the top screen is never shown, but it must render the team stats, so while `overlay 29` is loaded the port pokes the
  "Top screen" option (guest byte `0x022AB9E2` = 1) and restores it after (checked: 0 in ground, 1 in dungeon, 0 after
  returning, RAM dumps `/tmp/d_in.bin`, `/tmp/d_out.bin`). Team data is read from guest memory: `DUNGEON_PTR` 0x02354138 ->
  entity table +0x12B28 -> entity +0xB4 info (level 0xA, hp 0x10, max hp 0x12+0x16, exp 0x20, species 0x2).
- **Done:** XP table: `BALANCE/m_level.bin` is read from the player's ROM at start (`eos::LevelTable`); each species has its own
  PKDPX-compressed table (they differ per species). The PKDPX nibble-pattern rule was worked out against the game's own
  decompressed buffers (byte-exact for species 428/462/41; all 571 files decode to strictly rising tables). New ctest
  `level_table` (needs the ROM). New debugging: `--poke-at-frame <n> <hexaddr> <value>`, `--audio-stats`, `--log-touch`;
  `Runtime::peek8/16/32`, `poke8`, `overlay_loaded`.
- **Broken / open:** The list overlaps the in-game minimap rectangle (left side); no setting for position/size yet. A
  quicksave made inside a dungeon stores "Top screen = Team stats" (option is only restored on leaving). Exp bar uses the
  species table of the member's current form; EU addresses only. Enemy HP/ally NPCs are not listed (team slots 0-3 only).
- **Next:** (1) Ground maps / Treasure Town widescreen (2D BG widening, `GPU2D_Soft.cpp`), as agreed. (2) Overlay options
  (scale, position) and a status icon row if wanted. (3) US/JP addresses for the overlay.

## 2026-10-27: product change - one screen at all times
- **User decision (now in `../GOALS.md`):** one screen only, always, no inset/second window. When both DS screens show one
  continuous scene, extend the viewport sideways to 16:9 or wider (more world, not bars). In dungeons the team stats (the
  top screen's info) become a custom overlay drawn by the port.
- **Done:** `second_screen` now defaults to off (`default_layout()`); the auto main-screen switch still follows content so a
  top-only scene (quiz text, story art) shows full window. Persisted user settings.ini updated. Tests: `layout`
  (`test_default_is_one_screen`), `settings` pass. The inset code stays as an opt-in (`display.second_screen`).
- **Finding (feasibility):** the vendored melonDS only widens **3D** (`wide_extra`); `GPU2D_Soft.cpp`/`GPU2D_OpenGL.cpp`
  render fixed 256-px scanlines. EoS is almost all 2D, so a wide viewport needs (a) a wider 2D BG renderer (BG x is plain
  arithmetic on scroll + tile maps, so extra columns left/right are cheap for backdrops/maps), and (b) sprites/NPCs, which the
  game culls to 0-255 and would need a game-side camera/cull hook. Where top+bottom stack as one tall scene (sunset above the
  beach), "extend" has to mean a wider crop of that scene, not showing both halves.
- **Open questions for the user:** which scenes matter first (ground maps, Treasure Town, story art)? Is "team stats" the
  top-screen team status in dungeons (HP bars per member)? Where on screen should that overlay go?
- **Next:** (1) Read the dungeon team stats from guest memory (ov29 structs; `ref/pmdsky-debug`) and draw them with RmlUi
  over the bottom screen; then the Controls help can stay hidden. (2) Prototype 2D widening in `GPU2D_Soft.cpp` for BG-only
  scenes (backdrop sunset) as the proof. (3) Decide the camera/cull hook for sprites.

## 2026-10-27: audio level check
- **Done:** `--audio-stats` logs the emulated audio's RMS and peak once a second. Opening replay, 30001 frames
  (`/tmp/sl-au/run.log`, 500 lines): silence in the first frames and some menu/transition stretches, music at RMS 2500-4600,
  peaks 12000-24000 (no clipping, nothing near 32767). So the SPU path produces sound; only listening on the real device
  (PipeWire output, latency, drops past the 100 ms queue cap in `on_audio`) is unchecked.
- **Next:** (1) Listen test by the user; if crackling, look at the 100 ms drop in `SdlHost::on_audio`. (2) Keyboard stylus,
  Stacked/MainSide presets at 16:9. (3) Strip the FFCC-only settings (spell ring, Wii cutscenes, online) from the UI.
  (4) Real mouse test with another injector.

## 2026-10-27: gamepad stylus, fill cost
- **Done:** Bar fill costs ~0.08 ms GPU per frame (median 0.425 vs 0.347 ms, `--perf-log`, 3000 frames, Beach Cave).
- **Done:** Gamepad-only stylus (GOALS P1): the right stick moves a cursor over the bottom screen (1-5 DS px/frame, squared
  response), the right trigger touches (cursor turns red). Drawn by `Presenter::draw_stylus` on whichever view shows the
  bottom screen; hides after 5 idle seconds or when the mouse is used. Setting `controls.pad_stylus` (default on); a replay's
  `rstick x,y frames` drives it (`/tmp/stylus.txt`, shot `/tmp/sl-s/frame_004000.png`: cursor at the bottom-right edge).
- **Broken / open:** Not tried with a physical gamepad (trigger threshold 16000 of 32767, stick deadzone from the
  controls setting). Right stick click is still bound to "Show other screen". The spell ring (FFCC) still exists but is
  inert in EoS. Keyboard has no stylus emulation yet.
- **Trap fixed:** a `--set-at-frame display.fill_bars=false` perf run had persisted into the shared settings.ini and made later
  shots black-barred; restored (HANDOFF trap added).
- **Next:** (1) Keyboard stylus (e.g. IJKL + Space) and a stylus hint toast. (2) Stacked/MainSide presets at 16:9.
  (3) Remove the spell ring and other FFCC-only settings from the UI. (4) Real mouse test with another injector.

## 2026-10-27: pillar fill orientation fix, window rule size, mouse test attempt
- **Done:** The blurred pillar/bar fill was drawn upside down (the offscreen texture's rows run bottom to top). Fixed by
  swapping the dest rect's y edges in `Presenter::draw_views`. Checked numerically with `/tmp/fliptest.py` (row-brightness
  correlation of the pillar vs the main view's edge): before upright -0.92 / flipped 0.94 (title demo); after 0.82 / -0.83
  and 0.97 (Beach Cave). Shots `/tmp/sl-w/frame_00{3,6}000.png`.
- **Done:** The Umbriel rule's window was 1600x900 on a 1536x960 logical output (half off-screen, floating). Now 1280x720
  (floating, centred, fully visible). Update the rule if the output changes; `umbriel windows` shows geometry.
- **Done:** `--log-touch` prints the stylus position the game gets and the mouse state (every 10 frames while the left
  button is down, every 300 otherwise).
- **Broken / open:** Real mouse-as-touch is still unverified. `ydotool` (0.1.x) clicks after `umbriel msg window-focus-warp:<id>`
  never showed up as a pressed left button in the game (`/tmp/touch_test.sh`, log `/tmp/touch.log`); the pointer sits at the
  window centre 640,360. Earlier lines with odd positions were most likely the user's own mouse. Needs another injector
  (a virtual pointer client, e.g. `wlrctl` / `libei`) or a manual check with `--log-touch`.
- **Next:** (1) Manual or alternative-injector mouse check, expect touch ~128,96 at the window centre in bottom-main layout.
  (2) Time the fill pass with `--perf`. (3) Stacked/MainSide presets. (4) Keyboard/gamepad rebinding (GOALS P1).

## 2026-10-27: blurred fill for the bars
- **Done:** In the Single layout the free bars/pillars beside the main screen show a dim (40%) blurred copy of it instead of
  black (`display.fill_bars`, default on): the main screen is drawn into a 64x48 texture each frame and stretched over the
  window (`Presenter::draw_views` pre-pass, `video.cpp`). 1600x900 shots `/tmp/sl-w/frame_003000.png` (title demo) and
  `frame_006000.png` (Beach Cave B1F): pillars carry the scene, inset in the right pillar. `decode`, `stack_context`,
  `settings`, `layout` tests pass; resume replay has 0 interpreter calls.
- **Broken / open:** The 64x48 downsample shimmers slightly on moving scenes (bilinear aliasing; a 2-pass blur would
  fix it). One extra tiny draw per frame (not timed). No real mouse test yet. Stacked/MainSide presets untouched.
- **Next:** (1) Real mouse-as-touch test (needs input injection on Wayland, e.g. `ydotool`/umbriel msg). (2) Time the
  fill pass with `--perf`. (3) Stacked/MainSide presets at 16:9. (4) Keyboard/gamepad rebinding (GOALS P1).

## 2026-10-27: fixed-size smoke window (Umbriel rule)
- **Done:** `tools/eos_smoke.sh` exports `SDL_APP_ID=skypc-smoke`; a window rule in the user's Umbriel config
  (`~/dev/personal/umbriel/config.toml`, `match.app_id = "^skypc-smoke$"`, floating, 1600x900) gives the run a 16:9 window.
  `/tmp/sl-w/frame_004000.png` is 1600x900: bottom screen main, inset in the right pillar, nothing covered. This replaces the
  "Wayland ignores resize" limitation; wide-layout screenshots are now reproducible on this machine.
- **Broken / open:** The rule lives outside this repo (other machines: size the window by hand or ignore). The pillar inset
  is small (200 px wide at 1600x900); pillars are otherwise black.
- **Next:** (1) Fill the pillars (blurred/extended main-screen background) instead of black. (2) Real mouse-as-touch test.
  (3) Stacked/MainSide presets. (4) Keyboard/gamepad rebinding (GOALS P1).

## 2026-10-27: inset placement, layout tests
- **Done:** The picture-in-picture no longer covers gameplay when the window has free space: in the Single layout it goes
  into the larger of the side pillars or top/bottom bars if it fits at >= 14% of window height (`display.inset_in_margin`,
  default on), else the top-left corner (dialogue boxes sit low/right). Tall window `/tmp/sl-i/frame_004000.png`: inset in
  the top bar, Adventure Record text fully visible.
- **Done:** New `tests/test_layout.cpp` (ctest `layout`): bottom screen main, pillar placement at 1920x1080, bar placement at
  752x906, corner fallback, dungeon hides inset, touch hit test follows the views. With `decode`, `stack_context`, `settings`: all pass.
- **Broken / open:** The Wayland compositor ignores `--resize-at-frame`, so wide windows are only covered by the unit test,
  not a screenshot. Real mouse test still not done (needs a visible window plus `ydotool`/compositor input; no `xdotool`
  on Wayland). ov29 id is EU-only knowledge.
- **Next:** (1) Real mouse-as-touch test. (2) Widescreen: fill the pillars of the 4:3 main view with a blurred/extended
  background instead of black. (3) Stacked/MainSide presets. (4) Keyboard/gamepad rebinding sanity (GOALS P1).

## 2026-10-27: no inset in dungeons
- **Done:** "Static top screen" by pixel diff was rejected (a dialogue waiting for a button is static too and would be
  hidden). Instead `Runtime::overlay_loaded(id)` (new, `runtime/`) tells the frontend whether overlay 29 (the dungeon) is
  resident; `show_frame` checks every 6th frame and calls `Presenter::set_dungeon()`; the inset is hidden in dungeons unless
  `display.dungeon_inset = true`. Replays: opening (`/tmp/sl-f`, enters dungeon once) and Beach Cave clear
  (`/tmp/sl-g`, dungeon/ground toggles, 0 interpreter calls); `/tmp/sl-f/frame_063000.png` is full-window dungeon.
- **Broken / open:** Ground mode: the inset (bottom-right, 30% height) covers the lower right of the main screen, e.g. the
  bottom-screen dialogue box (`/tmp/sl-f/frame_048000.png`). ov29 is hard-coded in `main.cpp` (EU id; check US/JP).
  Real mouse test still not done.
- **Next:** (1) Ground-mode inset placement: move it to the top/centre or shrink while a dialogue box is up, or use
  MainSide with the top screen on the right for 16:9. (2) Real mouse test with `xdotool`. (3) Stacked/MainSide presets.

## 2026-10-27: probe cost, top-screen audit
- **Done:** Timed `Presenter::track()`: 0.75 ms per probe (2500 probes, Beach Cave resume, Radeon 740M). Now every 6th
  present with 3-probe debounce (same ~18 frame reaction), ~0.12 ms/frame; no PBO needed. `test_settings` covers the EoS
  defaults (`swap`, `auto_main`) and the `auto_main` round trip; ctest `settings` passes.
- **Done:** Audited what the top screen carries in a dungeon (`/tmp/probe_top.txt`, shots `/tmp/sl-e`): only the static
  "Controls" help (a game option); the message log (L+B) and HP/floor HUD render on the **bottom** screen. So no HUD strips
  are needed for the dungeon; the inset there is optional clutter. Ground mode top screen = story art/portraits/dialogue.
- **Broken / open:** Mouse-as-touch in the auto layout is reasoned (it hits `screen_at()` on the live views) but not
  exercised: scripted `touch` bypasses it. Inset still shows static Controls help in dungeons.
- **Next:** (1) Hide the inset when the top screen is static help (e.g. frame-diff: unchanged for N probes) or add a
  per-mode default. (2) Check ground-mode dialogue: does bottom-main hide story text? (3) Real mouse test with
  `xdotool` against a visible window. (4) Stacked/MainSide presets at 16:9.

## 2026-10-27: auto main screen + side-by-side test default
- **Done:** `tools/eos_smoke.sh` now captures screens side by side (top left, bottom right) by default; `EOS_LAYOUT=default`
  uses the player's layout. New `--no-swap-screens` flag. Contact sheets of the 64001-frame opening replay were reviewed in
  both modes (`/tmp/sl-a` side by side, `/tmp/sl-c` default).
- **Done:** `Presenter::track()` (`game/src/video.cpp`, called from `present()`) probes both screens every 3rd present
  (2 x 128x96 offscreen draw + readback, <8 lit pixels = blank, 6 probes of debounce) and re-lays out. `LayoutSettings::auto_main`
  (default on, `display.auto_main_screen`): in the Single layout a blank preferred screen hands "main" to the other one, and
  the inset shows only while both screens have content. Logs `layout: <screen> screen is blank|in use` on stderr.
  Replay `/tmp/sl-c`: bottom main during story/dungeon, quiz/aura text full-window without a black inset, 0 interpreter calls.
- **Broken / open:** Dialogue boxes on the top screen over a bottom-screen scene (and the dungeon help text) still use the
  inset; no merging of top-screen content into the main view. Probe uses a sync readback every 3 presents (untimed; check
  `--perf` on slower GPUs). Touch hit-testing follows the views but was not exercised with a swapped/auto layout.
- **Next:** (1) Time the probe, move to a PBO if it shows. (2) Dungeon: place the top-screen info (floor/HP/log) as HUD
  strips around the bottom view instead of the inset. (3) Mouse-as-touch test in Single/auto layout. (4) Stacked/MainSide presets at 16:9.

## 2026-10-27: bottom-screen-main default layout
- **Done:** EoS draws the playable view (ground map, dungeon) on the bottom screen and info/help on the top one, but the
  FFCC default made the top screen main (gameplay in a 30% inset). `Settings::layout` now defaults to `swap = true`
  (`default_layout()` in `game/src/settings.hpp`). Resume replays (Crew Room + Beach Cave saves, 6001 frames, zero interpreter
  calls) show the dungeon/map full-window with the top screen as inset: `/tmp/sl-bc/frame_006000.png`, `/tmp/sl-guild/frame_006000.png`.
- **Broken / open:** Still two screens in one window (inset). Info on the top screen (dialogue/help/status) is not yet merged
  into a true single-screen layout; a saved `settings.ini` with `display.swap_screens` overrides the default. Widescreen
  `aspect` only widens 3D, EoS is 2D, so it needs a 2D background extension or pillar/letterbox policy.
- **Next:** (1) Decide per-state which screen is "main" (top-screen dialogue vs bottom gameplay) and auto-swap or hide the
  inset when the top is blank; start in `game/src/video.cpp` (`Presenter::layout`). (2) Stacked/MainSide presets for
  16:9. (3) Input mapping (keyboard/gamepad/mouse-as-touch) check.

## 2026-10-27: handover audit
- **Done:** Functional changes committed as `996a8a8`; working tree was clean. Verified all three local baseline saves
  exist and their SHA-256 values match the recorded values. Build/test commands, replay scripts and regeneration recipes are documented.
- **Broken / open:** No handover blocker in this workspace. ROMs, checkpoints and screenshots are intentionally untracked;
  a fresh clone will not contain them. Functional limits are listed in the completion entry below.
- **Next:** Continue the EoS single-screen layout in `game/src/video.cpp` / `video.hpp`, `settings.hpp` and `main.cpp`;
  use the Crew Room normal save and Beach Cave quicksave commands in HANDOFF.md for fast verification.

## 2026-10-27: Beach Cave cleared; normal save/reload verified
- **Done:** `tests/eos_beach_cave_smoke.txt` traverses B1F-B4F, defeats Koffing/Zubat and returns to ground mode.
  Inspected `/tmp/skypc-bc-boss-fixed/frame_025800.png` (combat), `frame_029400.png` (victory dialogue),
  `/tmp/skypc-bc-completion1/frame_039000.png` (beach) and `frame_045000.png` (guild introduction).
- **Done:** Fixed boss-transition fatal at frame 23734: `overwriting suspended task stack 027e2004
  (owner ee000034, current ee000038, lr 0234c8b0)`. Reloading ov29 clears task descriptors before cleanup;
  init/reset hooks now invalidate host continuations by guest stack allocation range. Extended `stack_context`
  regression covers erased descriptors, recreation and range isolation (121 task visits, three generations).
  Full build and CTest `decode`/`stack_context` pass. Corrected replays have zero ARM9 interpreter calls.
- **Done:** Guild registration and entry to the first guild job run through 100001 frames without crashes/fallbacks
  (`/tmp/skypc-drenched-checkpoint.log`). Local Drenched Bluff B1F checkpoint and creation tail retained; job not cleared.
- **Done:** A disposable copy intentionally retreats to the guild bed. `tests/eos_ground_save_smoke.txt` completes
  Save and Return to Top Menu in 24001 frames: `/tmp/skypc-ground-save/frame_017400.png` says Save completed;
  `frame_024000.png` lists Crew Room. Normal save retained at `scenarios/eos-guild/start/game.sav` (git-ignored).
  Fresh-process 9001-frame reload passes with zero fallbacks; inspected `/tmp/skypc-guild-reload/frame_006000.png`.
  Its SHA-256 stays `c39d9e9b342b99a8c18f891bf9c1cd7af6114f027a414be44a0a680e59d1c79c` under read-only testing.
- **Broken / open:** No crash in these paths. Original hardware/other-emulator save compatibility, later missions,
  physical controls and sound remain unverified. Current layout still puts gameplay in a small inset.
- **Next:** EoS single-screen layout: use the normal Crew Room save command in HANDOFF.md for fast ground tests,
  plus the Beach Cave checkpoint for dungeon tests; promote gameplay and keep useful upper-screen content accessible.

## 2026-10-27: next milestone reviewed
- **Done:** Reviewed handoff, status and product goals; the reusable B1F checkpoint is the starting point.
- **Broken / open:** Only the first dungeon floor has been exercised; later transitions and normal saves remain unverified.
- **Next:** Complete Beach Cave from the checkpoint, testing stairs, the final encounter and return to ground mode.
  Then verify a normal save/reload, followed by the EoS single-screen layout.

## 2026-10-27: reusable dungeon checkpoint
- **Done:** Created local, git-ignored `scenarios/eos-beach-cave/start/game.sav` through Rest → Quicksave → Yes.
  Creation replay finished at frame 76001; inspected `/tmp/skypc-quicksave-create/frame_069400.png` (save completed).
  It is a 131072-byte cartridge save, SHA-256 `e91f82347e06acb0bde6d736611d61030d2657687cf9edcc513b8e6bcf6d1d5a`.
- **Done:** `tools/eos_smoke.sh` accepts `EOS_SAVE`; `tests/eos_resume_smoke.txt` resumes the checkpoint in a fresh
  process. Inspected `/tmp/skypc-resume-probe/frame_004800.png`: Beach Cave B1F loaded. 9001-frame run exits cleanly,
  zero ARM9 interpreter calls, checkpoint SHA-256 unchanged under `--read-only-save`. Creation tail and full recipe
  are in `tests/eos_quicksave_tail.txt` / `docs/TESTING.md`. No runtime change required.
- **Broken / open:** Portable emulator savestates remain unsupported because native host fiber stacks are not in
  melonDS state files. Regular saves and compatibility with another emulator/original hardware remain unverified.
- **Next:** Use the checkpoint command in HANDOFF.md for further dungeon tests; extend the resume script for stairs
  and dungeon exit instead of replaying the quiz/story. Keep the checkpoint read-only; copy it for save-writing tests.

## 2026-10-27: quiz completed, Beach Cave playable in scripted smoke
- **Done:** Added `tests/eos_opening_smoke.txt` and `tools/eos_smoke.sh`: fresh read-only save, quiz answers,
  aura stylus hold/release, partner/hero name confirmations, Chapter 1 beach story, then Beach Cave B1F.
- **Done:** Fixed dungeon-entry crash at frame 52201: `interpreter left guest code at 0207a0c8 (cpsr 800000d3),
  started at 0234cdfc`. Overlay 29's cooperative scheduler switches guest stacks, so a plain C return reached the
  wrong host call frame. Hooks at 022de770/022de838 now save/restore host fibers alongside guest r0-r12/lr frames;
  hooks before 022de540/022de5e4 discard suspended frames on scheduler/task reinitialisation. No generated edits.
- **Done:** Full build passes. CTest `decode` and `stack_context` pass; the latter uses synthetic tasks with the local
  ROM and checks registers, C stack locals, self-restore and task recreation across 120 task visits / three generations.
  `/tmp/skypc-dungeon-fixed/run.log`: 72001 frames, no ARM9 interpreter calls. Final replay
  `/tmp/skypc-dungeon-input/run.log`: 64001 frames, no ARM9 interpreter calls. Inspected screenshots in that directory:
  `frame_054000.png` (combat, experience gain), `frame_057000.png` (before walking); `/tmp/skypc-walk-after.png`
  (movement), `/tmp/skypc-dungeon-menu.png` (menu), `/tmp/skypc-dungeon-menu-closed.png` (dismissed menu).
- **Broken / open:** No crash in the tested opening/B1F path. Physical keyboard/gamepad/mouse input, sound,
  save/reload compatibility, stairs/later floors and returning to ground mode remain unverified. Timed scripts require
  the documented CPU/cart settings and screenshot inspection. Existing picture-in-picture layout makes gameplay tiny.
- **Next:** (1) Extend the opening script beyond frame 63920 to test stairs/floor transitions and dungeon exit, including
  reinitialising the task scheduler in actual gameplay. (2) Verify save/reload with a separate disposable save.
  (3) EoS single-screen layout: promote the gameplay/bottom screen and integrate useful upper-screen content.

## 2026-10-27: native switch cases and New Game smoke
- **Done:** `recompiler/src/decode.cpp` recognizes biased ARM switch indices (`subs rY,rX,#lo; addpl pc,pc,rY,lsl #2`
  after an upper-bound check). This fixes the ov11 jump at 0x022e3aa4 to 0x022e3ac0 without importer/generated-code edits.
  Baseline `/tmp/skypc-baseline.log`: one ARM9 interpreter call, 501 instructions. Rebuilt 3001-frame run
  `/tmp/skypc-native.log`: zero fallback calls; frame-3000 PNG SHA-256 matches the baseline exactly.
- **Done:** Added synthetic decoder/reachability regression coverage; `ctest --test-dir build -R '^decode$' --output-on-failure`
  passes. Full game rebuild passes. `tests/eos_new_game_smoke.txt` with a fresh, read-only save completes 5201 frames,
  zero ARM9 fallback calls (`/tmp/skypc-new-game.log`). Inspected `/tmp/skypc-new-game/frame_003600.png` (New Game menu),
  `frame_004000.png` (Welcome!) and `frame_005200.png` (opening dialogue). Reproduction command is in HANDOFF.md.
- **Broken / open:** No crash on the tested path. Directional menu selection, physical keyboard/gamepad/touch,
  personality quiz, ground mode, dungeon play, sound and save round trips remain unverified. FFCC picture-in-picture
  layout still makes the bottom-screen dialogue small. Zero ARM9 fallbacks on this path is not full-game coverage.
- **Next:** (1) Extend `tests/eos_new_game_smoke.txt` past frame 4700 with A presses and directional choices to complete
  the personality quiz; inspect shots and fallback logs. (2) Reach ground mode and a dungeon, fix any newly reached
  decoder/runtime failures. (3) Verify physical input and original-format saves, then EoS single-screen layout.

## 2026-10-27 (late): handoff set up
- **Done:** `docs/HANDOFF.md` (build/run, debugging recipe, traps, roadmap); skill `skypc-port` shared by Claude
  (`.claude/skills/`) and Codex (`.agents/skills/` symlink); root `AGENTS.md`/`CLAUDE.md` point to it; Claude Stop hook
  `.claude/hooks/skypc-handoff-check.sh` blocks finishing with uncommitted `port/` changes and no status update.
- **Open:** Codex has no hook equivalent, so it relies on AGENTS.md + the skill text.
- **Next:** see HANDOFF.md roadmap; start with the last interpreter fallback (entry 022e3ac0) and input/menu smoke tests.

Build: `cmake -S . -B build -DSDL_X11_XSCRNSAVER=OFF -DFFCC_ROM=<eu rom>`; `cmake --build build -j`; run
`build/game/ffcc <rom> --exit-after-frames 600 [--trace-calls] [--perf]` (binary still named ffcc, to be renamed).
`-DFFCC_TRACE_ENTRY=ON` adds a "last function entries" dump to fatal errors.

## Done
- ROM registered (C2SP, EU). Recompiler handles ARM9 + ITCM + 36 overlays: 12,250 functions, 553k instructions, 1 s.
- `tools/import_pmdsky.py` builds `game/config/eosEU/functions.txt` from the pmd-sky ELF (addresses/sizes/mode/names).
- Hooks: OS_SaveContext/LoadContext/InitContext (fibers), HardwareInterrupt -> ReturnFromInterrupt (IRQ).
- Boots on melonDS runtime, runs ~213 frames (4x CPU, GL renderer).

## Milestone 2026-10-27: intro + title screen run natively
Frames 0-3000 run (opening cutscene, "Pokemon Mystery Dungeon" title, demo dungeon on the PiP second screen) with the
recompiled ARM9/overlays. Fix that got there: pmd-sky labels some switch bodies in the middle of a function as
functions (e.g. `ov11_022E2A78`, which falls through from `ov11_022E2480`); seeding them gave them their own frame.
`tools/import_pmdsky.py` now drops such fragments (falls through from the previous function, or is only reached by `b`,
no `bl` target, no `push {..., lr}` prologue).

## Open
- Recorded fallback at 022e3ac0 fixed above; later gameplay may exercise other missing paths.
- Scripted confirm/start and New Game menu tested above; physical input, sound, saves and later menus still untested.
  No custom EoS layout/widescreen yet (FFCC code is inert).
- Rename binary/module/config keys from ffcc/cfie; strip Wii-disc, spell-ring, movie, WFC code; own UI art.
- US and JP configs (importer works per region ELF; ROM entries needed).

## Notes
- Addresses in pmd-sky `asm/*.s` comments are US addresses; the EU ELF/ROM differ per overlay (ov11 EU = US + 0x940).
- ov0 = DWC/Wi-Fi, shares 0x022bd3c0 with ov10/ov35; ov11/ov29/ov34 share 0x022dcb80.
