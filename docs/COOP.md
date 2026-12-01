# Co-op mode: design study (2026-12-01)

Status: **proposal, nothing built.** User asked (2026-12-01): "look into how we could implement a coop mode (splitscreen and
online) into our recompilation. since the players need to provide their own game, this is fully legitimate".

## What co-op means in Explorers of Sky

EoS is single-player and turn-based. The useful co-op is **in dungeons: player 2 plays the partner** (or any team member);
the leader, menus that act for the team (stairs, shops, dialogue) and ground mode stay with player 1. Player 2 watches in
ground mode (a later step could let them walk the partner in free-walk maps; cosmetic only).

The port already has most of this:
- **Complete Team Control** (`speed_hooks.cpp` `eos_tc_*`, setting `game.team_control`): in manual mode every team member's
  turn waits for input, and the acting member is made "the leader" for its turn (`change_leader`, `eos_tc_partners`). Co-op is
  this with *which pad* chosen by *which member is acting*, and members nobody owns left to the AI.
- **Deterministic lockstep with a second process** (`ds_compare.{hpp,cpp}`, `follow_frame` in main.cpp): the leader writes a
  checkpoint, the follower replays it unseen and then takes each frame's final input (buttons, presses, touch, stick, analog
  mode, cheat steps) over a pipe. Replays are verified by state hash (`state_hash()`), so desyncs are detectable.
- **Input recording with a settings timeline** (`checkpoint_recorder_`, `checkpoint_settings_`, the width timeline).

## Part 1: local co-op (shared screen), first

1. **Ownership per team member**, not one global manual flag: `game.coop` (Off / 2 players). Slot 0 = P1, slot 1 = P2,
   slots 2-3 = AI (later: a per-slot choice in the team menu). Change `eos_tc_partners` to stop only on owned members and
   let AI members keep their own turns (today manual mode skips all partner AI turns: `tc_skip_partners`).
2. **Input router** (host side, before `runtime_->set_buttons`): one guest pad, two host pads. Each frame the router reads
   the acting member (leader pointer `0x0235415C` vs `first_member`, the same reads as `eos_tc_*`) and feeds that player's
   pad; the other player's pad is ignored except for a small set (P2 Start = "pass my turn to the AI", P1 F1/menus).
   Outside dungeons and in menus P1 always owns the pad. Add `Bindings` for pad 2 (input.hpp has one pad per `Bindings`;
   a second `Bindings` + SDL gamepad instance id per player).
3. **Camera**: check whether the dungeon camera already follows the swapped leader pointer during P2's turn (likely, since
   the HUD does: `work/qol/tc.txt`). If not, a hook in the camera's target read. A turn banner ("Player 2") in the HUD.
4. **Replays/dumps**: the router runs before the recorder, so the recorded input is already the guest's single pad: bug
   dumps and replays need no change. Scenario tests need a `p2` input step (tools/scenario_test.py) only to test the router.
5. **Pace**: every owned turn waits; optional later "P2 may pick their action while P1's turn plays" (buffered command).

Size: small/medium (hooks exist). Risk: Cipnit's patch was written for one player; menus opened on P2's turn act on the
swapped leader (team menu/rest hooks `eos_tc_team_menu`, `eos_tc_rest_menu` already handle that), check bag/move/IQ menus.

## Part 2: online co-op (lockstep netplay)

Both players run the game from their **own ROM**; only inputs (and the host's save at session start) cross the network.
No game code or data is ever sent; peers compare ROM CRC32 and build id (`FFCC_GIT_REV` / release version) on connect and
refuse a mismatch (the recompiled code must be identical, not just the ROM).

- **Model: delay-based lockstep, no rollback.** The game is turn-based; 3-6 frames of input delay (50-100 ms) cost little
  more than slightly late walking. Rollback would need per-frame save/restore, and real snapshots are not done (HANDOFF
  roadmap "Real snapshots step 2": melonDS states omit the native fiber stacks). Each peer sends its pad for frame N+d; frame
  N runs when both inputs for N are there (the router from Part 1 then picks whose pad drives the guest).
- **Session start**: host picks a save and the session settings; the client receives the host's save (size-checked, kept as
  a read-only copy like the DS window's) and both boot from frame 0 with the same `initial.wfc` console profile and clock.
  Mid-session join = the DS-window path: host sends its input log + settings timeline, client replays unseen (~2.4x speed),
  then follows. Snapshots step 2 would make joins instant.
- **Everything that changes guest state must be an input event with a frame number**: buttons/touch/stick (already),
  cheat/QoL steps (already in `ds_compare::Input::steps`), *settings changes* (the `# require` emulation settings and every
  `game.*` gameplay option: lock them during a session or send them on the timeline; ds_compare today does not send them),
  and the **guest viewport width** (wide-only guest code differs: camera clamps, tile counts). Both peers must run the host's
  width; the client shows it letterboxed or picks the same aspect. Host-only things (F1 window, toasts, native UI drawing
  choices that do not write the guest) stay local.
- **Desync check**: every 60 frames each peer sends `state_hash()`; on a mismatch, pause and resync by re-sending the log
  (later: a snapshot). A desync log goes to the bug-dump folder of both.
- **Disconnect**: the leaving player's members fall back to the AI; the host continues alone; the host's save is the only
  one written (client save is read-only).
- **Transport**: UDP with a small reliable-ordered layer, or ENet (MIT) / SDL3_net (zlib), both GPL-3 compatible (needs a
  `docs/LICENSING.md` row). Connect: v1 host IP:port (port forward, LAN, Tailscale/ZeroTier); v2 room codes through a small
  rendezvous/relay server (UDP hole punching, relay fallback). Inputs are ~16 bytes/frame/player: bandwidth is negligible.
- **Security**: parse every packet with fixed sizes; only the save file is a larger transfer (bound it to the EoS save size);
  never execute or load anything else from a peer.
- **Achievements**: host plays its own save, so the host unlocks as usual; the client plays someone else's save and should
  report `casual` ("netplay") to RecompLauncher (open question for the user).

Size: medium/large. The deterministic core already exists; the work is the network layer, settings/width lock, the session
UI (Host / Join in F1 or the start screen) and desync tests (two headless processes over loopback in ctest).

## Part 3: split screen (research)

The dungeon picture is drawn by the guest around *one* camera; DS VRAM only holds the map near it, and the native world
renderer works from those BG layers (`native_world_model.hpp` `Snapshot`), not from the floor's tile grid. A second view
centred on P2 therefore needs one of:
- **(a) A second, render-only process** in lockstep (exactly the DS-window machinery) with a hook that makes its camera follow
  member 2, composed into one window (shared texture or the second process drawing into half the window). Cheap to try;
  risk: camera code changing guest state makes that process diverge (it is cosmetic only, never authoritative, so a
  divergence only costs a resync).
- **(b) A native dungeon renderer** from the floor tile grid + tileset (DUNGEON struct) with its own cameras: correct and
  fast, but a large new renderer (sprites, effects, darkness, weather).

Since team members are usually in one room and every turn is sequential, the recommended order is: shared screen with the
camera on the acting player (Part 1), wider view at 21:9/32:9 so both stay visible, then (a) as an experiment, (b) only
if (a) fails.

## Not co-op but related

The game's own local wireless (Friend Rescue, mail exchange) could run over melonDS's Wi-Fi emulation (`Wifi.cpp` is built)
between two PCs; the inherited FFCC plan in ARCHITECTURE.md describes that path. Separate, smaller feature.

## Suggested order

1. Local co-op Part 1 (router + ownership + scenario test with a `p2` step).
2. Netplay over loopback in one machine: two processes, host/join args, settings + width lock, hash check (ctest).
3. Netplay UI (Host/Join, address, status, disconnect), then relay/room codes.
4. Split-screen experiment (a).
