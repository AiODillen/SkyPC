# Soft online: design (2026-12-02)

Status: **approved by the owner 2026-12-02. Built: 1a (spike, results beside this file), 1b, 1c, 1d (branch `online`, not yet reviewed or deployed).** Plan for 1a and 1b: `../plans/2026-12-02-item-ledger-and-invader-spike.md`. Related: `docs/COOP.md` (live co-op), `docs/LEGAL.md`,
`docs/LICENSING.md`. Lines marked **(call)** were decided by the writer of this document, not by the owner.

## Intent

Other players show up in each player's own game in small ways: a party finder, computer-controlled copies of other
players' teams invading a dungeon floor, missions to beat a particular team, and an auction house. There are **no shared
towns or open world**. Most features work with few players online, because the server stores snapshots and listings and
runs no game.

## Goals, non-goals, anti-goals

Goals
- Party finder and co-op dungeons with up to the dungeon team's 4 slots.
- Asynchronous encounters with other players' teams; nobody else has to be online.
- Matching by a team strength score.
- Every item carries an ID and a history from the first release of online, so the auction house and later soft checks
  have records to look at.

Non-goals (now)
- Cheat prevention. Replay audits and server-side verification were considered and rejected. Soft checks come later.
- Shared towns, an overworld, chat.
- US and JP ROMs (EU first, as the rest of the port). **(call)**

Anti-goals: it is a failure if
- the original save format changes, or a save stops working in the original game;
- online being off, unreachable or broken changes or blocks ordinary play;
- another player's appearance takes anything from your save without a win or a choice to spend;
- game code or game data reaches the server, the repository or a release.

## Constraints

- Each player brings their own ROM; the port runs recompiled game code and may replace game functions with hooks.
- Saves and the ledger live on the player's PC. The client is GPL and can be modified: **anything it reports can be
  forged**. Item histories are clues, not proof.
- The server runs on the owner's own machine (the one planned for the co-op relay). Unlike that relay, this service
  stores player data, so it is internet-facing with something to lose: TLS, rate limits, size limits and backups are
  required.
- A public persistent service is more visible than a bring-your-own-ROM port and so a likelier takedown target.
- Everything that changes the game must be on the input/settings timeline, so recordings and bug dumps still replay.
- Every feature gets a scenario test; native UI by default.

## Approaches

Trust:

| | Idea | Result |
|---|---|---|
| A. Ledger and checks | Server holds listings, escrow and item histories | **Chosen**, with checks deferred |
| B. Server replays runs | Stops edited saves | Rejected: needs the game on the server; a dungeon replay measured about 2.1x real time on one fast core (drawing on) |
| C. No item trading | Least to cheat at | Rejected: the auction house is wanted |
| Players audit each other's runs | No ROM on the server | Rejected by the owner |

Item identity:

| | Idea | Result |
|---|---|---|
| 1. Follow the slots | IDs in a ledger beside the save, moved by hooks wherever the game moves an item | **Chosen** |
| 2. ID inside the item record | Exact, but changes the save format and every user of the 6-byte item record | Rejected |
| 3. Oldest first per kind | Small, not exact | Rejected (kept only as the mismatch fallback) |

Invader placement **(call)**: (i) spawn extra enemies with the game's own spawn path and set their level, stats, moves,
IQ and held item from the snapshot; (ii) express the team as a challenge-letter style mission, which already loads a
named leader with up to two others; (iii) invent a separate actor system. Take (i); fall back to (ii) if the spike shows
(i) cannot hold; (iii) rebuilds what the game already does.

Server **(call)**: a small service of our own (HTTP+JSON, SQLite, one container) rather than a general game backend:
the needs are a handful of endpoints, and fewer parts are easier to run and secure.

## Overall plan

Each step gets its own design before it is built; only step 1 is detailed here.

1. **Online base, item ledger, invaders** (below).
2. **Bounties:** missions to find and beat a chosen player's team, offered by strength score, better rewards for harder
   ones. Builds on step 1's snapshots and invader placement.
3. **Party finder:** find players and run a dungeon together, up to 4. Needs co-op networking (`COOP.md` build steps
   3-6) and co-op generalised from 2 to 4 players (input routing, camera/own views, waiting rules).
4. **Auction house:** server-side listings holding the item in escrow, a server currency or Poké (open for that design);
   a sold ID cannot be listed again.
5. **Soft checks:** flag odd histories (many rare items in a short time, impossible sources, many unknown origins).

## Step 1

Order inside the step: invader spike, item ledger (offline), server and account, snapshots and invasions.

### 1a. Spike first: can another team be placed on a floor?

Question: can up to 4 enemies with given species, level, stats, moves, IQ and held item be spawned on an ordinary floor?
Unknowns to answer: sprite memory when the floor did not load those species (start at `LoadMonsterSprite`,
`LoadMissionMonsterSprites`, `SpawnMonster`), how many of the 16 enemy slots are safely free, AI with arbitrary moves,
and what a quicksave holding invaders does in the port and in the original game. Throwaway code. If it fails, or the
number that fits is below 4, come back to the owner before building 1d.

### 1b. Item ledger

- Recorded locally always; sent to the server only when online is on. **(call)**
- File beside the save (`<save name>.ledger`). Reads the game; never changes it or the save.
- **Event:** ID, type, time, dungeon, floor, run ID, type-specific details.
- **Item:** ID, item kind, origin event, state (held, used, lost, sold, listed, given away). Random 128-bit IDs made by
  the client, so recording works offline; the server refuses duplicates. **(call)**
- **Places followed:** the three bag inventories, the 1000 storage slots, items held by team members, items the player
  put on a dungeon floor. A floor item gets its ID when it first enters the player's possession. **(call)**
- **Sources** (each its own event type): floor pickup, enemy drop, mission reward, treasure/deluxe box opening (the box's
  ID ends and the new item records it), shops, swaps and recycling, gifts and scripted rewards, Wonder Mail, invader
  reward.
- **Ends:** use, throw, sale, loss on defeat, trade-in, evolution and similar consumption.
- **Stacks** (quantity > 1) hold a list of IDs; split and merge move IDs with the quantity.
- **Money** (Poké) is not tracked item by item. **(call)**
- **Save binding:** the ledger keeps a snapshot for each time the game writes its save (including dungeon quicksaves),
  keyed by a hash of the save, and the last several of them **(call)**. Loading a save picks its snapshot.
- **Reconcile:** at save writes, floor changes and when a save is loaded, compare the ledger with the real bag and
  storage. Match leftovers by kind (oldest first); anything unexplained becomes an item of origin "unknown", and
  vanished ones end as "lost track". Each mismatch is logged; tests require none.
- Existing saves start with everything "unknown". Such items stay usable and sellable.

### 1c. Server and account

- Online is a setting, **off by default**. Turning it on says plainly what is uploaded (team snapshot, team and Pokemon
  names, item history) and where.
- Account: a random secret made by the client on first join; no email or password. A display name from the team name.
  **(call)** A "delete my online data" action.
- Server stores accounts, team snapshots, events and items, encounter results. Numbers and player-chosen names only.
- Client networking uses what the port already uses (system curl on Linux/macOS, WinHTTP on Windows), extended to
  send data; no new client dependency expected. Server language and libraries are the builder's choice, with a
  `LICENSING.md` row.
- Network work never blocks the game thread. With no server, play is unchanged and events queue locally.

### 1d. Team snapshots and invasions

- **Snapshot:** up to 4 members: species, nickname, level, HP and other stats, moves with their boosts, IQ and enabled
  skills, held item kind. Taken on entering a dungeon.
- **Strength score:** computed on the server from the snapshot plus the numeric move values the client sends with it, so
  the formula can be tuned without a client release. Candidates are drawn from roughly 0.8 to 1.2 times the player's own
  score **(call)**. No candidate, no invasion.
- **Opt in** separately to sharing your team and to being invaded. **(call)**
- **First clear (owner, 2026-12-03):** no invasions in a dungeon the player has not cleared yet.
- **When:** ordinary random floors only: never story, boss, fixed or special floors, escort-type situations that the
  spike shows to break, or co-op sessions for now. At most one invasion per dungeon run; the chance per floor is set by
  the server, with a player frequency setting. **(call)**
- **Candidates** are fetched when entering the dungeon; the chosen snapshot goes on the timeline and into recordings and
  bug dumps, so replays need no server.
- **On the floor:** announced by name; enemies with the normal enemy AI; cannot be recruited; their held item cannot be
  obtained by any means, the reward being the prize (owner, 2026-12-03); normal experience. **(call)**
- **Stakes:** losing costs nothing beyond the game's normal defeat. Beating the whole team pays a reward item chosen by
  the server's table, recorded as an invader-reward event, into the bag or at the leader's feet when it is full (owner,
  2026-12-03). The absent player loses nothing and is told the result.
  Floors left with invaders alive count as no result. **(call)**
- **Achievements** stay on during invasions: they are part of the online feature, not a cheat. **(call)**
- **Untrusted input:** every field of a received snapshot is range-checked against the player's own ROM data before it
  reaches game memory; names are limited to the game's character set and length. A snapshot that fails is dropped.

## Testing

- Spike results written into this document or a follow-up before 1d is planned.
- Ledger: unit tests for the ledger logic; scenarios covering pickup, use, throw, sort, deposit/withdraw, stack split,
  defeat, box opening, quicksave and resume, each requiring zero mismatches.
- Server: tests against the real service locally; scenarios use a fake server (as the launcher tests do).
- Invasion: a scenario with a fixed snapshot (pictures), a recording that replays with the same trace, and hostile
  snapshots that must be rejected.

## Left to the builder

Server language and layout, wire format, ledger file format, score formula weights, reward table contents, number of
save snapshots kept, UI look of the join screen and invasion announcement (within the native UI rules).
