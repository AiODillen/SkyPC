# Co-op mode: design (2026-12-01)

## Owner's decisions, 2026-12-09 (newer than the text below where they differ)

- Up to **4 players**; each has their **own inventory** and their own actions in a dungeon: the team is split into several
  single-player games sharing one floor clock.
- **Everything outside dungeons is seamless**: town and other ground-mode movement are split per player, no ready check.
- **Dungeons start after a ready check** for all players (nobody is pulled in).
- Research (read-only, 2026-12-09, in the session transcript only): the game's bag functions all use one pointer plus an
  active-inventory index (`BAG_ITEMS` 0x022A4164 +0x384 / +0x388), so a per-player bag is a swap in `coop::switch_to`; the
  save has 3 bags (a 4th needs a sidecar keyed by save hash); the ledger assumes one player per run; ownership in
  `coop_hooks.cpp` is hard-coded to slots 0 and 1; lockstep (every peer runs the game, only inputs travel) fits the existing
  `ds_compare` stream; open spikes: lockstep loopback with hash check, bag swap, far-apart members (fog, enemy activation),
  how the ground hero reads the pad and how the camera binds to it.

## Owner's decisions, 2026-12-10 (newer than everything else here)

- Each player plays **their own main character**. The story is the host's; patching cutscenes for more players is the
  hard part and is not planned yet **(open)**.
- **Fairness:** each player has a bag of **one page** (8 items).
- A guest **keeps the XP** earned. After leaving, the partner in the guest's own game is levelled to match.
- **Fights scale with the number of players** (proposed and accepted: more enemy HP and more enemies, not more damage;
  adjustable for tuning).

Status: **agreed design, nothing built.** User, 2026-12-01: "look into how we could implement a coop mode (splitscreen and
online) ... since the players need to provide their own game, this is fully legitimate"; then: "i want the players both to
feel like they are the party leader", "track the timestamp of a players action and recreate the game inputs on the host";
"yes okay write that".

## Goal

Two players in one dungeon, **both feel like the leader**: each has their own camera, HUD and menus, and walks freely. The
same design serves online play (each player on their own PC) and local split screen (two views in one window).

## The fixed constraint: one dungeon clock

A floor's enemies, items and traps exist once, and every action costs a turn on one shared clock. Two timelines in one
dungeon cannot exist (if P1 walks 10 steps, the enemies near P2 either move 10 times or freeze). Everything below decouples
what each player *sees and does*; the clock stays shared.

## Authority: the host's game, no separate server

- The **host's recompiled game is the authority** over the dungeon state. Rule changes (free roam, simultaneous turns, the
  per-round clock) are hooks inside the guest, so the game stays the one place where rules live.
- A separate server holding dungeon state was rejected: it would reimplement the dungeon engine (AI, damage, moves, items,
  traps, belly: most of the game; the decomp is far from finished), or it would run our recompiled game and so need the game
  itself, which breaks "each player brings their own ROM".
- **Lockstep instead of state transfer:** every peer runs the same build from its own ROM and gets the same ordered input
  stream, so all reach the same state. State is only compared (hash) and, if a peer drifted, resent.

## How actions become turns

The host takes each player's commands as they arrive (**the host's arrival order**; client timestamps are not used: clocks
differ and timestamps can be forged), turns them into guest input for that player's Pokémon and broadcasts the ordered
stream to every peer.

Two modes, switched by the game state (enemy in view of either player = combat):
1. **Free roam (no enemy in view):** each player walks independently; every step is one turn on the shared clock, placed
   in arrival order. While P1 steps, P2's Pokémon counts as standing still, and the other way round.
   - Turns pass about twice as fast with two walkers: a hook makes clock-driven effects (belly, HP regeneration, the
     spawn counter, weather/status timers) count once per *round* (both players had a turn), not per step.
2. **Combat (an enemy in view):** **simultaneous turns.** Both choose an action; the turn resolves when both have chosen
   (P1's action, then P2's, then partners/enemies as the game orders them). A player who stops to think holds the other for a
   short timeout; a "follow me" toggle lets the AI act for an idle player.
   - Free roam would break here: P2's attack was aimed at where the enemy stood on P2's screen; replayed later on the host
     the enemy may have moved.

No client-side prediction: showing your own step before the host confirms it would need rollback, and real snapshots are
not done (HANDOFF roadmap "Real snapshots step 2"). In a turn-based game 50-100 ms of input delay is acceptable.

## Each player's own view

- **Camera and HUD:** each peer's view centres on its own Pokémon (its HP, moves, messages about it highlighted).
  - Online: each peer already has its own process and window; its camera follows its own member.
  - Local: split screen = two processes in lockstep (the DS-window machinery), each drawing half the window.
  - **First check:** whether the camera feeds game logic. If it does, two peers with different cameras drift apart; then
    each player's view comes from a render-only follower process instead (more cost, same design). The native world renderer
    cannot draw a second camera today: it works from the DS BG layers around the one camera (`native_world_model.hpp`).
- **Menus:** the game's menus are modal for the whole game (P2 opening the bag would freeze P1). Each player's bag, moves,
  items and IQ menus become **port-drawn menus** that only send the chosen action into the game, like the move keys
  (`cfie::request_move`, `eos_move_key`) already do. A player in a menu has simply not chosen yet.
- **Shared moments stay shared:** cutscenes, dialogue, shops, ground mode and story choices belong to the host (P1). The
  stairs prompt needs both players to confirm. P2 in ground mode watches (later: walks the partner in free-walk maps).

## Camera check result (build step 1, done 2026-12-01)

- **The camera's position can follow any team member without changing the game**, if the camera *target* stays the
  leader. Hooks: `coop_hooks.cpp` (four `point` hooks on UpdateCamera's position stores, EU 0x022E38FC/04/14/24), test
  switch `EOS_COOP_CAMERA_SLOT=N`. ctest `coop_camera` (`tools/coop_camera_test.py`): Drenched Bluff walk + a move, RAM at
  5 frames; the dungeon struct matches except display_data, entity animation control (+0x2C..+0xA8) and
  monster::pixel_pos (+0x182); the camera is on the partner.
- **Moving the target does change the game**: with display_data::camera_target set to the partner every frame the team
  stopped walking at frame 9024 (the game points the camera back at the leader with a pause) and runs never re-met.
  Never move the target; many checks (minimap, visibility flags, HUD "leader pointed") read it.
- So every peer may show its own player (online) and split screen may run two views of one game in lockstep. Not yet
  checked: dark floors (the light circle), camera pans to enemies, a floor change with the camera elsewhere.

## Step 2a: two players on one PC, turn by turn (done 2026-12-01, branch `coop`)

- Setting `game.coop` (Settings > Game > Gameplay options > Two players (co-op); an emulation setting, `# require coop=`).
  Turns as team control's manual mode (`tc_on()`/`tc_manual_on()` in speed_hooks.cpp include co-op; Start no longer
  toggles). `eos_tc_partners` stops only on player-owned members (`coop::owner`: slots 0-1); at the end the partners' AI
  loop runs and skips owned members (`eos_coop_ai_skip_r4/_r7`, RunFractionalTurn 0x022EC75C / 0x022EC8FC).
- Input router (main.cpp `coop_route`, before the recorder): on slot 1's turn the game gets player 2's controller (the
  second gamepad, `gamepad2_`, same pad bindings; script `p2 press|tap|stick`). No player 2 = player 1 plays both.
- Whose turn: `coop::note_leader_frame` in SetLeaderAction's frame loop (via `eos_move_combo`) publishes
  `cfie::coop_acting_slot`. **Trap:** the game reads a turn's input in the frame the turn starts, before the host knows
  whose turn it is; so the first loop frame of another slot's turn clears DUNGEON_BUTTON_INPUT (0x0237D294) and the turn
  takes its player's input from the next frame (costs one frame per turn). Without it each input went to the other member.
- Replays: a recording holds the routed input; replaying it without `p2` steps gives the same trace (checked, `c1`/`c2`).
- Tests: `scenario_coop_two_players` (P1 Right, P2 Up: leader 7->10 x, partner 26->23 y; picture), `scenario_coop_one_player`,
  `input_script` (p2 parsing). `EOS_COOP_TRACE=1` logs "coop: slot N acts (frame F), slot 0 at x,y, slot 1 at x,y".
- Open: slots 2-3 AI not seen (the test save has a team of two); menus opened on player 2's turn (bag, moves) not tested;
  turns are sequential (2b); the "Turn indicator" below says whose it is.

## Step 2b: both players' moves shown together (done 2026-12-01, branch `coop`)

- A round took 82 frames (P1 step 24 + camera pause ~16, then the same for P2). Where the time went (a caller trace):
  team control's own DisplayActions call in `eos_tc_partners`, RunLeaderTurn's `bl DisplayActions` (EU 0x022ECD48) and
  SetLeaderAction's `bl TryPointCameraToMonster` (0x022F18E0, with its pause) before each member's turn.
- In co-op all three are skipped on player 2's turn (`eos_coop_skip_display`, `eos_coop_skip_camera`, and no flush in
  `eos_tc_partners`): player 1's move stays pending, player 2 chooses on the same picture, and both moves (with the AI's
  and enemies') are shown together by RunLeaderTurn's DisplayActions on player 1's next turn, as the game shows a team
  walking. A round now takes ~25 frames (one step alone: 24). Pictures: `../work/coop/b2/grid.png` (both mid-step).
- **Trap:** with no frames between the two turns, player 2's turn read its input in the frame player 1's ended. So the
  switch (`coop::switch_to`: publish the acting slot, clear DUNGEON_BUTTON_INPUT) now happens in `eos_tc_partners` at the
  moment the leader changes, not only at the next input loop frame.
- Behaviour: a player who has not chosen holds the round (player 1's step is not shown until player 2 moves). With one
  person playing both, the partner's choice is also made on the picture before the leader's step (not changed yet).
- Tests: `scenario_coop_two_players` expects three rounds done at guest frame 1042 (1236 before); replay of a recording
  without p2 steps gives the same trace.

## Step 2c: free roam (done 2026-12-01, branch `coop`)

- With no enemy in view of either player's member, a player who presses nothing passes while the other holds a direction:
  the walker never waits. Each round is then one step + one pass (no animation), ~25 frames, as playing alone; belly and
  other per-turn effects tick as in solo play (one round per step), so the planned "once per round" clock hook is not needed.
- Host (main.cpp `coop_route`): asks for the pass (`cfie::coop_request_pass` = slot + 1) and records it as the script step
  `pass N`, so replays (which have no player 2) repeat it. Guest: `jump` hook `eos_coop_pass` at SetLeaderAction's loop
  (0x022F1AC4) to the game's own pass-turn path 0x022F1D48 (SetLeaderActionFields(1), dungeon::pass_turn); a stale
  request (another slot's turn) is dropped. "Enemy in view": `coop::enemy_in_view` (speed_hooks.cpp; auto-explore's
  CanSeeTarget for slots 0-1 against monsters 4-19, allied NPCs/shopkeepers aside), published each loop frame.
- A script with any `p2` step has player 2 from its first frame (as a connected second gamepad would).
- Tests: `scenario_coop_free_roam` (P1 walks x 7->10 while P2 passes, then P2 walks y 26->22 while P1 passes; picture);
  `input_script` (`pass` parsing); a recording with 8 `pass` steps replays with the same trace (`../work/coop/r2`, `r3`).
- Open: enemy-in-view switch not seen in a test (no enemy near the test start); the camera stays on player 1, so player 2
  walking away leaves the picture (own views, build step 5; for a shared screen: a camera between the players).
- Trap: on player 2's turn every menu and prompt takes player 2's controller only; player 1 cannot close it.

## Fight test (2026-12-01)

- `scenario_coop_fight`: both players pass (script `pass` steps) until a Shellos reaches the team on B1F (enemy in view at
  game frame ~1841), player 1 turns (Y+Up) and attacks, player 2 stays idle while player 1 holds Right (no free-roam pass
  with an enemy in view: player 2's turn waits 2434 -> 2689), then player 2 turns (Y+Up+Right) and attacks. Trace lines
  `coop: slot N action A` (action 50 = the attack), pictures of both hits (Shinx -5, then Piplup -5).
- Fixed: `eos_tc_action_begin` checked `tc_manual`, not `tc_manual_on()`, so in co-op player 2's member stayed "the leader"
  while its action ran (fainting by its own action would have counted as the leader fainting).
- Test helpers fixed on the way: `go [frames]` took its length as the argument and so lasted one frame; the stairs position
  for `go` was read as 32 bits (GetStairsSpawnPosition writes 16-bit coordinates).
- Trap: a `pass N` request stays pending until slot N's next input frame. Script `pass` steps must end well before the
  frames where that slot should act on its own (the free-roam router only asks for the slot whose turn it is).

## Team members

P1 = team slot 0 (the real leader: fainting ends the run as in the game), P2 = slot 1, slots 2-3 = AI. Builds on Complete
Team Control (`speed_hooks.cpp` `eos_tc_*`): `change_leader` already makes the acting member "the leader" for its turn, and
Cipnit's hooks already handle the team/rest menus for a swapped leader. New: per-member ownership instead of one manual
flag (`eos_tc_partners` stops only on player-owned members, AI members keep their own turns), and the two modes above.

## Network (online)

- Connect: peers compare ROM CRC32 and build id (`FFCC_GIT_REV` / release version) and refuse a mismatch (identical
  recompiled code is needed, not just the ROM). No game code or data is ever sent.
- Session start: the host's save is sent (size-bounded to the EoS save size) and kept read-only on the client; both boot from
  frame 0 with the same `initial.wfc` console profile and clock. Mid-session join: the host sends its input log + settings
  timeline and the client replays unseen (the DS-window path, ~2.4x speed); snapshots would make it instant.
- Everything that changes guest state is an event with a frame number: pads/touch/stick (already in `ds_compare::Input`),
  QoL steps (already `steps`), **settings** (the `# require` emulation settings and all `game.*` options: locked during a
  session or sent on the timeline; ds_compare does not send them today) and the **guest viewport width** (wide-only guest
  code differs: camera clamps, tile counts; peers run the host's width, letterboxed if their aspect differs).
- Desync check: `state_hash()` every 60 frames; on a mismatch pause, resend the log, write a desync dump on both sides.
- Disconnect: the leaving player's Pokémon goes to the AI; the host continues; only the host's save is written.
- **Infrastructure (user, 2026-12-01): hosted on the owner's own server** (`online.example.org` stands for it here: the
  repository is public): accounts, the
  list of open games, friends and a UDP relay run there as one small service (`server-rs/`, "Online play" below). It
  forwards packets only (no game state, no game data). LAN, direct IP and VPN connections keep working without it.
- Transport: our own small reliable-ordered layer over UDP (`netplay.cpp`), by address (LAN, port forward,
  Tailscale/ZeroTier) or end-to-end encrypted through the relay. Input is ~16 bytes/frame/player.
- Security: a peer can be a stranger with a changed game, and its data is not harmless. No code of theirs is run, but a
  guest loads the host's save and console profile into its game, a shared dungeon loads the starter's memory (team table,
  game state, script variables) into the joiner's, turns write actions into it, and what a guest earns there goes into its
  own save. Checked before use (`coop_peer.cpp`, `netplay.cpp`; random bytes in ctest `coop_peer`): message sizes and
  counts, characters, items and numbers that go into the own save, the package's shape. **Not checked:** the contents of
  the save, of the console profile and of the dungeon package (they are emulator memory), the actions of a turn (written
  into emulator memory), the money and story step taken over from a shared dungeon, and values that are possible but
  were not earned. What waits to be sent to a slow guest is not bounded. Play with people you trust with that.
- Achievements: the host unlocks as usual; the client plays someone else's save and reports `casual` ("netplay") to
  RecompLauncher (proposal; user to confirm).

## Shared camera (2026-12-01)

- In co-op the camera's position is halfway between the two players (target stays the leader, as the camera check
  requires). `EOS_COOP_CAMERA_SLOT=N|mid` for tests; ctest `coop_camera` checks the game is unchanged with it.

## Build order

1. [x] **Camera check** (above): the camera position may differ per player; the target may not.
2. **Ownership + simultaneous turns**, local, one screen, two pads ([x] 2a ownership + router, [x] 2b moves shown together, [x] 2c free roam): per-member ownership in `eos_tc_*`, an input router
   before `runtime_->set_buttons` (main.cpp `update_input`), the combat/free-roam switch, the per-round clock hook.
   Scenario test with a `p2` input step (tools/scenario_test.py).
3. **Port-drawn per-player menus** (bag, moves, items, IQ) that send actions.
4. [x] **Netplay over loopback** ("Netplay, step 4" below): two processes, host/join args, ordered input stream, settings + width lock, hash check
   (ctest), starting from `ds_compare.cpp` and `follow_frame`.
5. **Own views**: [x] online camera per peer ("Own views online" below); [ ] local split screen with two processes in
   one window.
6. [x] **Netplay UI** ("The Co-op screens" below): Host / Join by address, waiting screen, disconnect.

## Netplay, step 4 (done 2026-12-10, branch `online`)

- `skypc <rom> --coop-host PORT` and `skypc <rom> --coop-join ADDRESS:PORT` (command line only; IPv4). Before its window
  opens the host waits for the guest (10 minutes) and sends it the save and console profile. The guest never writes them.
- Over the internet: "Online play" below (no command line). The first relay (room codes, `--coop-relay`,
  `server/skypc_relay.py`) is gone; it is in the git history.
- The host's input router makes what the game gets in each frame, with its commands (`pass N`, ...), as for the DS
  comparison window; the guest plays that stream. The guest sends only its pad. State hashes are compared every 60 frames
  ("coop: DESYNC at frame N").
- Refused: another build or ROM. The guest takes the host's emulation settings and language for the session; neither
  program writes its settings file during one (changes made in the menu are not kept) **(call)**.
- Locked: co-op on, the single-screen layout, the width of a 16:9 window (unless a picture shape is chosen), one console
  identity (no own wireless MAC for the second program on a PC).
- Code: `game/src/netplay.{hpp,cpp}` (protocol; own small reliable-ordered layer over UDP, so no new dependency: **(call)**
  instead of ENet / SDL3_net), `netplay_session.{hpp,cpp}` (socket). Tests: `netplay` (lossy fake network),
  `netplay_loopback` and `netplay_online` (two processes, the second through a local `skypc-server`: same states, same
  final picture).
- Not done / limits **(call)**: two players (the protocol takes four, the router two); no encryption by address (online is
  end-to-end encrypted); no direct connection through the relay;
  guest has no touch and no app keys (menu, speed-up); no mid-session join or settings changes; invasion and bounty
  files beside a save are not sent, so do not host a save that has them; no direct test over a real network.
  The guest unlocks no achievements (it is the host's save) **(call)**; the host unlocks as usual.

## The Co-op screens (done 2026-12-10)

- Start screen > Co-op: "Join (address:port)" (`coop.join`), Host, Join (same network or an open port). Both start from
  the beginning of the game, so there is no joining from the in-game menu.
- Host and Join start the program again (`--coop-host 47600` / `--coop-join`, `--coop-from-menu`). It shows "Waiting for
  player 2" or "Joining", with Cancel; cancelling or a failure goes back to the start screen. A guest whose session ends is told why and goes back; the host sees "Player 2 left" and plays on.
- Online features (invasions, bounties) are off during a session: they would change one side's game only.

## Online play (2026-12-16)

- Server: `server-rs/` (`skypc-server`: finder, friends, UDP relay; run-book `server-rs/docs/RUNBOOK.md`, wire format
  `docs/superpowers/specs/online-wire.md`). None is deployed, so the address settings are empty by default. Online
  window > Settings: server address, its signing name, relay address. Deploy the server of this branch before clients of
  it (`join_accepted` carries the host's tag).
- Playing: "My game" > Open my game lists the game; "Find a game" asks to join; "Friends" invites. The room's ticket
  makes the game's connection (`online_play.{hpp,cpp}` over `skyonline::RelayLink`, end-to-end encrypted; the netplay
  session runs over it as over UDP). The server and relay see the player's IP address (the server does not store it);
  the other players never get it.
- Leaving: "My game" > Leave the game (a guest) takes effect between two frames. The player list is there with or
  without a listing (a guest and an "Invite to my game" room have none). A shared story ends for the guest (back
  to the start screen) and goes on for the host alone; in seamless play both go on alone. While a guest, nothing else is
  joined or opened, and a request to join waits.
- Seamless (the default mode): open, join or accept at any time, also in the running game. A joiner arrives in town. Into
  a dungeon they come only through the vote when someone sets out: there is no joining a running dungeon.
- Story together: host and guest both open, join or accept **on the start screen** (the guest plays the host's save, so
  their game must not be made yet). The host waits for as many guests as the Co-op window's Players less one (the
  listing has that many places), as by address. Once the story begins the listing is removed, and accepting, inviting and
  opening a game are refused until the game ends. A story started without waiting for anyone comes off the list too.
  A guest cannot open a game of their own.
- Which mode: the host's (Co-op window); a guest follows it.
- Status friends see: online, in town, in a dungeon (with its number), or "Open game" while a game is listed. All but
  "online" is read from EU addresses, so with a US or JP ROM friends see only "online".
- A new request to join and a new invitation show a toast. "My game" lists the players; the host removes, a guest leaves.
- Lost connection: a few seconds are bridged (messages are sent again, the relay connection is resumed). After 30 s of
  silence the netplay session gives the player up (as by address); they join again. A host silent for 30 s loses the room.
  A host whose relay is unreachable for good loses the listing too. After a server restart the listing is published
  again; if players are still in a room the new listing does not have, new askers are declined until they have left.
  A restarted game does not take its old place back yet (the link's `online_relay_*` / `online_e2e_*` files in the data
  folder, swept when their credential expires, are what a later reconnect would use).
- **Required, not built (owner, 2026-12-16):** reconnecting to a *running* dungeon in both modes (co-op and seamless),
  also after a crash or restart. The others keep playing, the AI holds the character, the returning player takes the
  controls back. Needs its own design (how the returning game gets the same floor state: snapshot or replay, to be tested).
- Limits **(call)**: relay names resolve to IPv4 only; the E2E state file is synced to disk on the game thread (at a new
  session and every 1024 messages; a slow disk can show as a hitch).
- Testing: `EOS_ONLINE_TEST=host|join` (and `EOS_ONLINE_TEST_AT=frame`) makes a run register, open and join by itself;
  `tools/online_server.py` starts a local server. ctest `netplay_online`, `seamless_online` (need
  `server-rs/target/release/skypc-server`: `./dev server build --release`). The hooks are in test builds only
  (`EOS_ONLINE_TEST_HOOKS`: `FFCC_BUILD_TESTS` without `FFCC_PACKAGE`); `netplay_online_leave` / `_kick` use
  `EOS_ONLINE_TEST_LEAVE` / `_KICK=frame`.

## Own views online (done 2026-12-10)

- The host's camera follows team slot 0, the guest's slot 1 (`cfie::coop_view`, set when the session starts). One PC
  keeps the camera halfway between the two.
- The camera's **tile** stays the game's own, and visibility questions (`ShouldDisplayEntity` 0x022E2EB4,
  `ShouldMinimapDisplayEntity` 0x022E2DD8, `IsPositionVisibleAndOnScreen`) are answered for the game's camera and both
  players' places, yes if any says so (`coop::any_view`). Whether something is shown decides how many frames a turn
  takes, so both machines need one answer; it also means each player sees the attacks and messages around them, the
  other waits for them, and enemies near either one are on the map. (Without a shared answer the games drifted apart.)
- `DisplayItem` and `DisplayMonster` draw with this player's own tile (`eos_coop_draw_begin/end`).
- The map is the game's own, so it is shared: what one explores both see.
- The sync check no longer hashes all memory: random generators, script variables and every monster and entity without
  screen position and animation (`net_hash` in `main.cpp`).
- Seen (2026-12-10, ctest `netplay_rooms` pictures): enemies, an attack with its message and floor items on the guest's
  screen far from the host; the guest's room and enemies on the host's map.
- Dark floors: the light is around one's own Pokemon (`coop::own_room` in `eos_dungeon_darkness`).
- Checked 2026-12-10 with two processes: weather 1-7, a dark floor with either player far away, stairs to the next floor
  (ctests `netplay_rooms`, `netplay_dark`, `netplay_stairs`; test switches `EOS_TEST_WEATHER=N`, `EOS_TEST_DARK=1`).
- **Open:** not tested: thrown items and moves that travel between rooms, camera pans to far enemies, Luminous Orb /
  blinded / cross-eyed (the game takes these from the camera's target, so the guest may get the host's). A difference
  would show as "coop: DESYNC".

## Up to four players (2026-12-10)

- `game.coop_players` (2-4, an emulation setting; the Co-op window's "Players", or `--coop-players N`). Team slot N is
  player N+1; a player whose slot has no member watches. The host waits until all have joined; no joining later.
- Guests get their slot in join order. The router takes every guest's pad each frame; free roam as with two.
- Tested (`netplay_four`) with `EOS_TEST_PARTY=4`, which copies the partner into the active team (members appear from
  the next floor). Real third and fourth characters come with "bring your own character".
- Not done: choosing who is who, a lobby listing who has joined.

## Fights with more players (2026-12-10)

- Per player beyond two, enemies get `game.coop_scaling` percent more HP and floors that much more of them (default 35;
  four players: 170%). Two players play as the game is made (it expects a partner). Allies, shopkeepers and the team are
  left alone; damage is not changed. Hooks after `SpawnMonster` and before `GenerateFloor`.
- **Not tuned by playing.** Respawn pace, monster house size and experience are unchanged.

## Bags (2026-12-10)

- In a co-op dungeon each player has a bag of one page (8 items). The game's bag functions go through one pointer;
  another player's turn points it at that player's own bag (`use_bag` in `coop_hooks.cpp`, memory of the dungeon).
- The host's bag is the save's: it keeps what it holds (also beyond 8) and takes no more than a page **(call)**.
- A guest's items come home from a cleared dungeon ("Own characters"); they are not in a quicksave. Shown: the guest's empty bag (`netplay_bag`). Not tested: a guest picking up, using or throwing items,
  fainting, and the end of a dungeon.

## Own characters (2026-12-10, first half)

- Playing alone, the game keeps the hero's team entry beside the save (`<save>.coopchar`). Joining sends it; the host
  passes it to every game with the first frame (`char N <hex>`), so all stay the same.
- As a dungeon starts (`RunDungeon`) the guests' characters join after the host's members (the game itself puts hero and
  partner first). With 4 slots, members who no longer fit stay out of that dungeon (owner: B). Seats map players to team
  slots (`coop::seat`). Afterwards the host's team is who it was; members who were in the dungeon keep what it gave
  them (seen: levelled to 10 with a guest along, then defeated; same as without). `EOS_TEST_CHARACTER=<file>` tests alone.
- A session that resumes a quicksave inside a dungeon keeps that team (characters join from the next dungeon).
- **Coming home:** the guest's game keeps `<save>.coopresult` (character now, as brought, items earned), written whenever
  it changes, so leaving or losing the connection keeps the experience so far. Playing alone again: level, experience, IQ
  and stats go to the hero; learned moves if the hero still has the moves it left with; the partner is raised to the
  hero's level; items go into the bag in town, as far as there is room. Values only rise; only for the same hero.
  Once the game writes its save the record is removed (items that found no room stay). Test: `netplay_character`.
- **Calls:** items come home only from a **cleared** dungeon (a defeat loses them, as in the game, and leaving midway
  must not be a way around that). The held item brought along stays as it is at home, whatever happened to the copy.
  Money does not come home. A later dungeon in the same session starts from the progress of the earlier one.
- A guest with no `.coopchar` (never played alone with this version) controls the host's members. Untested: 3-4 players
  with characters, a real in-game save after coming home (the test forces the write).

## Turn indicator (2026-12-18, `coop_turn.{hpp,cpp}`)

- Owner's request: "it's hard to understand what happens move-order wise". A **pill at the top centre of the picture** says who is
  at turn, in every dungeon with co-op or a seamless run and 2+ players (never in town or alone). Setting
  `interface.turn_indicator` (Settings > Interface, default on). Picture only: nothing is sent, no game state changes.
- Shows a headline and one chip per player (colour + number + nickname + state). Colours (Okabe and Ito, colour-blind safe):
  1 sky blue, 2 orange, 3 green, 4 pink; the number and the state word are always there, colour is never the only cue.

| Phase (derived) | Headline | Chips |
|---|---|---|
| a player's choosing, an enemy in view, this game's own seat | `YOUR TURN` (frame in the player's colour) | done / **choosing** / waiting by order |
| the same, another player's seat | `Waiting for Player N (NAME)` | same |
| the same on one PC (`coop_view` -1) | `PLAYER N: NAME` | same |
| no enemy in view | `Free roam: walk freely` | `free` |
| all chosen, moves / partners / enemies shown | `Moves resolving...` | done |
| a question (recruiting, forget a move) | `Player N is answering a question` (`You are answering...` for that player) | answering one `choosing`, others `waiting` |
| the awaited seat has left | `Player N (AI)` | `AI` |
| a Pokemon with no turn in this fraction (slower) | - | `no turn` (skipped in the order) |

- **State.** `coop_turn.cpp` `turn_state()` is a pure function of `TurnInput` (unit tests `turn_state`, no ROM). Inputs come
  from `main.cpp turn_update()` every frame: `cfie::coop_acting_slot`, `coop_enemy_in_view`, and two new records,
  `coop_input_phase` (set on each pass of SetLeaderAction's input loop, cleared in `eos_tc_partners` when the choosing
  is handed on or over) and `coop_acts_mask` (`coop::fraction_acts`: which players' members have a turn in this fraction,
  from the speed table, read as the first player's turn begins; reads the stored `speed_stage`, calls no game function: calling CalcSpeedStageWrapper there, which stores its result, coincided with one `seamless_leave` "strayed" failure). Seamless adds `turns::answering_player()` (set while
  `ask` waits) and `turns::gone()` (seats not in another game any more). Classic host: `net_left_`.
- **Honest limits.** "Done" is certain only by order (slots before the acting one); a remote player's menus, thinking or
  pending intention are not known and never shown. Moves, AI partners and enemies are one "Moves resolving...". A seat that
  left shows as `(AI)` (classic host: player 1 actually steers it; guests do not learn who left, so they show it as waiting).
  Seats are team slots (as the input router has them); names are the roster's nicknames per slot, which is where a guest's own
  character goes, so its nickname shows.
- **Debounce.** A new state shows once it has held for 6 frames (`TurnTracker`): the hand-over between players and each step of
  a free-roam round are a frame or two long. Appearing and vanishing are at once. In a free-roam fight the passes scripted
  every 2 frames never reach the pill.
- **Layout.** `overlay::Layout::turn`: centred on the picture, within 56 % of its width (so clear of the cards' column), text
  0.9 of the card size. Hidden while a game window is over it (the dungeon menu opens at the top centre; then the game's own
  windows say who is acting). Needs neither the cards nor the map: its own fields in `TeamPanelView::turn`.
- **Not built (owner, 2026-12-18):** a turn timeout / "follow me". A thinking player still holds the round; the pill makes that visible.
- Tests: `turn_state` (unit), `overlay_layout` (pill box for 27 window shapes and every aspect), `settings`,
  `scenario_coop_fight` / `coop_free_roam` / `coop_two_players` (trace lines `coop: turn bar: ...` and pictures),
  `seamless_run` and `netplay_loopback` (each side's log).

## Ready check (2026-12-11)

- Online, every dungeon begins with one: on the first floor nothing reaches the game until each player has pressed A.
  Player 1 can start without waiting with Start. A player who has left is not waited for. The count shows as a notice.
- The host holds the input back (`ready_check` in main.cpp) and tells the guests with `ready MASK NEEDED` commands.
- **Call:** it comes when the dungeon has begun (everyone sees it) rather than before leaving town.
- Not on one PC with two pads. Tests: `netplay_ready`; the other netplay tests set `EOS_COOP_NO_READY=1`.

## Town (2026-12-11, `coop_ground.cpp`)

- Each guest who brought a character walks it in the ground maps: an actor placed with the game's own function, given the
  hero's control, so the game's walking and walls apply; the control reads that player's pad (directions and B only).
  The host sends a guest's held buttons as `gpad N MASK` when they change.
- Online, each player's screen follows their own Pokemon (the cameras that follow the hero borrow the own actor for the
  length of the camera update).
- Guests do not block anyone (no actor collision) and cannot use exits, talk or open menus: **the host leads**, and
  everyone is taken to the next map, appearing beside the hero. Menus, talk and scenes take the guests out of the picture;
  they come back where they stood.
- **Partner hidden (2026-12-17):** while another player's Pokemon stands on the map (co-op guests and seamless visitors),
  the host's partner is not drawn (setting `coop.hide_partner`, default on; Settings > Game > Gameplay options). It is the
  actor with role 1 (`coop_ground.cpp hide_ground_actor`, called from the ground sprite cull hook `eos_ground_sprite_cull`,
  which moves its screen x off the screen), so it stays in the game for scripts and following, and it shows again whenever
  the others have stepped out (scenes, talk, menus, or when they leave). In seamless every player's own game hides its own
  partner. Skipping the sprite in the game's draw also holds the partner's animation in emulated memory, so in co-op the
  setting is one of `emulation_settings` (a lockstep guest takes the host's; a game alone does not list it). Test: `seamless_town` (trace lines
  `coop: partner shown` while alone, then `hidden`).
- Tests: `netplay_town` (walk, own cameras, guild scene, into a dungeon with the guest's character).
- **Not done:** guests talking to townspeople or using shops; leaving for another map on their own; story scenes that
  include the guests; seen in the crew room, guild and Treasure Town (not the beach, interiors or
  later-story maps); four players only in the crew room.

## Seamless design (owner, 2026-12-10; replaces host-led town and the in-dungeon ready check)

- One game per player, never a second instance. Town state is each player's own game: shops, exits, talk and overworld
  cutscenes are vanilla and local. Others on the same map show as their Pokemon (only map, position, facing shared); a
  player in a cutscene is busy: not walking for others, and sees none of them.
- Anyone starts a dungeon vote in a custom menu before the dungeon loads: each player Join or Stay.
- Joiners load the starter's dungeon package into their own game, then only inputs are synced; afterwards their own
  state is restored plus XP, moves and items.
- Cutscenes started from a dungeon play for everyone, each with their own party. If every player has seen it, skip;
  otherwise it plays and the next floor waits for all. A joiner's own story does not advance.
- Spike (2026-12-10): another save given the starter's `dungeon_init` (0x1AC), team table (0x9880), game state at
  *(0x020AFF70) (900), script vars (0x022AB9EC, 0x400), PRNG sequence (0x020AF7CC) and the 23-bit floor preseed (r0 of
  `SetDungeonRngPreseed23Bit`, ov29 0x022EB318) built the same floor 1: monsters, positions, stats, RNG state.
  Not proven: later floors, a full run, a joiner that did not start from the same kind of ground state.
- Long run (2026-12-10): same two saves, dungeon-relative inputs 500 frames apart, three floors with fighting (stairs
  forced): monsters, positions, HP and RNG identical at every sample. Lockstep from a package is viable.

### Modes (owner, 2026-12-10)
- **Online co-op:** play the story together, one shared game (the lockstep host/guest model above).
- **Seamless:** equal synced players, no host or guest in anything the player sees. One machine or the relay passes
  messages; that is not a role in the game.

### Seamless pain points and decisions
| Case | Decision |
|---|---|
| Joining or leaving at any time | Allowed. Town presence just appears/disappears; nothing waits for anybody. |
| Vote while a player is in a cutscene, shop or menu | The vote shows when they are free; no answer in 30 s = Stay. |
| Two votes at once | One open vote at a time. Players who stayed can start their own dungeon: groups run side by side. |
| Dungeon not yet unlocked for a joiner | May join. XP and items come home; story only advances if it was their next step. |
| Clearing your next story dungeon with others | Your story advances too (its aftermath plays for you, with your party). |
| Dungeon-started cutscenes | Play for all, each with their own party; skipped only if everyone in the run has seen it. |
| The vote starter disconnects mid-run | Everyone has the same state: the lowest remaining player takes over ordering inputs. |
| Another player disconnects mid-run | Their Pokemon becomes AI-controlled; they keep progress up to the last record. |
| Saving while carrying a borrowed run | Never written: in-game save, quicksave and save states are blocked until own state is back. |
| Crash or power loss mid-run | Own save is untouched; the progress record (`.coopresult`) brings XP home. |
| Defeat | Each player applies the game's own loss rules to what they brought; nobody loses what stayed at home. |
| Bag, money, recruits | Own bag (one page each); items found go to who picked them up; money split evenly; recruits go to the starter. |
| Different ROM region or version | Refused at connect. Settings that change the game follow the starter for the run only. |
| Slow connection | The run goes at the slowest player's pace; town is never affected. |

- Order: (1) peer messaging, (2) own towns with presence, (3) joining a run from a package, (4) vote menu,
  (5) restore, story advance and save blocking, (6) cutscenes with seen flags.

### Seamless: what is built (2026-12-11)
- Start: Co-op window > Mode "Seamless" (or `--seamless` with `--coop-host`/`--coop-join`; online: see "Online play").
  Anyone joins at any time.
- Town: the others on the same map walk as their own Pokemon (`coop_ground.cpp walk_others`).
- Runs (`coop_run.cpp`, `main.cpp run_tick`): the player whose game enters a dungeon asks ('Join the dungeon?'); joiners
  get the package and walk in. Their own hero joins the team. Afterwards own state is restored, XP/moves/items come home,
  they get a share of found money, and they are put back on the map they left. On a defeat a joiner may lose the held item.
- Same story: a story visit that was the joiner's next step plays in the joiner's own game and advances their story;
  otherwise they watch the scenes. A boss behind a scene is entered together.
- Lost connection: whoever is in the dungeon finishes it alone; own saves are not written while holding a borrowed state.
- No cheats in online play.

### Seamless: turn sync (2026-12-11, `coop::turns`; replaces lockstep inside seamless runs)
Every game runs its own dungeon; only decisions travel (the usual method for turn-based games).
- The turn's owner chooses. Where the action runs (`RunLeaderTurn`, before `ExecuteMonsterAction`) their game sends: turn
  number, the four team members' action fields, the dungeon's random state. Every way of choosing passes there (menus too).
- The others wait in the game's own turn loop, write the actions and go on. A step is not written but pressed, so their
  game does the walking (an ally in the way changes places while the D-pad is read).
- Whatever a game draws from the generator while waiting (talk, menus) is dropped: each turn starts from the state the
  wait began with. A difference at the action is logged ("strayed") and the sender's state is taken.
- On another player's turn only A/B reach the game, and only while a message holds it.
- Menu settings (tactics, IQ skills, move switches and order) travel with the turn's message.
- Questions the game asks while turns run come up in every game at the same point; one player answers and the others wait
  and take the answer: which move to forget (that Pokemon's player), yes/no such as the
  Kecleon shop's buy and sell, a recruit asking to join, and the recruit's name (whoever started the run).
  What a question asks in turn ("are you sure?") stays with who answers. `--learn` tests it.
- Tests: `tools/seamless_test.py --run` with `--stairs`, `--leave [--story]`, `--defeat`, `--players 4`, `--lost`.

**Not tried:** the shop, recruiting and naming (hooked, no scripted run reaches them). Other menus the game opens by
itself are not synced; neither is
correcting positions or HP if they ever differ (only the generator is set right).
**Never tried:** two real computers over a network; played by hand.

## Related, separate

The game's own local wireless (Friend Rescue, mail exchange) could run over melonDS's Wi-Fi emulation (`Wifi.cpp` is
built) between two PCs; see the inherited plan in ARCHITECTURE.md.

### Recruiting (2026-12-11)
Only the player whose Pokemon defeated the one that may join is asked (join, nickname, name keyboard). The recruit goes to
that player's roster (Chimecho assembly), never into a team slot, so the floor stays identical in all games; the others see a
"Player N is recruiting a Pokemon" notice and wait. Hooks: `eos_try_recruit` (instead TryRecruit), `eos_recruit_tail` (jump
0230ed98 -> 0230ef98). The dungeon team has no AI members in co-op (only the players' own Pokemon). Test: `--recruit`
(`EOS_TEST_RECRUIT`, `EOS_TEST_ANSWERS=1,1,1`: enemy forced into a recruit on turn 6, scripted answers).
Not yet: custom "sent to assembly" text (the stock "joined" message shows), shop and trap tests.
