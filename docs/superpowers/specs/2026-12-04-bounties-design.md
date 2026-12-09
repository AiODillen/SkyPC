# Bounties: design (2026-12-04)

Status: **approved by the owner 2026-12-04.** Step 2 of `2026-12-02-soft-online-design.md`. Lines marked
**(call)** were decided by the writer, not the owner.

## Intent

Bounties are vanilla jobs whose villain is another player: "like in vanilla, we just replace the villain (villain team)
with a shared leader (team)" (owner, 2026-12-04). Two kinds, both wanted (owner: "do both"):

- **Wanted team:** an outlaw job on the Outlaw Notice Board.
- **Team challenge:** a challenge letter handed over in Spinda's Cafe, fought in the challenge boss room.

## Goals, non-goals, anti-goals

Goals
- The player sees, accepts, plays and is paid for a bounty through the game's own screens and dialogue.
- The poster, job details, job list, tracker and dungeon show the other team's leader and names.
- All up to 4 members take part, with the stats, moves and IQ of their snapshot.

Non-goals
- A separate online screen for bounties. Choosing a particular player to hunt. Cheat prevention. US/JP ROMs.

Anti-goals: it is a failure if
- online off, unreachable or without a matching team changes anything on the boards or in the cafe;
- a save stops working in the original game, or the save format changes;
- an invader's rule is broken (below: items, recruiting), or the absent player loses anything.

## Constraints

Those of the soft online design and the invasion plan: EU only, original save format, network never blocks the game
thread, everything that changes the game is on the input timeline (replays need no server), every received field
range-checked, names limited to the game's character set, targeted tests, branch `online` (no merge, push or deployment
without the owner).

## Approaches

How a bounty looks to the player:

| | Idea | Trade-off | Result |
|---|---|---|---|
| A. Outlaw job | A generated outlaw job gets a shared team | Everyday, early, all 4 fit; fight is on a normal floor | **Chosen, built first** |
| B. Challenge letter | A cafe challenge gets a shared team | Team-against-team boss room; later in the game; 3 native places | **Chosen, built second** |
| C. Own online screen | New board drawn by the port | Not "like in vanilla" | Rejected |

How the job names the other team:

| | Idea | Trade-off | Result |
|---|---|---|---|
| Write the species into the job | The game draws names and portraits itself; the original game shows an ordinary job against that species | Forms the game refuses in jobs show as their ordinary form on the poster | **Chosen (call)** |
| Override the display only | Save stays exactly vanilla; any species | Every screen and line naming the villain needs a hook | Rejected (call) |

## Design

### Which job becomes a bounty
- New setting "Bounties", under Online, off by default **(call)**. Teams offered are those of players with "Share my
  team" on; that setting's text gains bounties **(call)**.
- Wanted team: at most one on the Outlaw Notice Board per day **(call)**; a plain arrest job (no escort, fleeing,
  hideout or Monster House variant) in a dungeon the save has cleared **(call, after the invasion first-clear rule)**.
- Team challenge: when the game itself offers a normal (non-legendary) challenge letter, a team takes its places
  **(call)**. Only teams of three or four: a letter needs three villains, so smaller teams are only ever wanted teams
  (owner, 2026-12-04, after the spike). The port does not make the cafe offer them more often **(call)**.
- A job already accepted is never changed.
- The client asks the server in town and keeps a few teams ready, so a new day's board can be filled at once; a team
  arriving later may still take a job the player has not accepted **(call)**.
- Matching: strength 0.8 to 1.2 of the player's own team, as for invasions.
- The leader's species is written as the job's villain (challenge: leader and two members). The game's job check
  (`CheckMonsterForMissionType`) refuses alternate forms and a few IDs (`IsMonsterIllegalForMissions`: shiny Celebi,
  purple Kecleon, Shaymin Sky, Giratina Origin, Primal Dialga, unused Arceus forms, invalid IDs). For those the job
  stores the ordinary form and the floor shows the real one; a team is skipped only if no ordinary form passes
  **(call)**. Dungeon, floor, client, rank and reward stay the game's.

### Remembering it
- `<save>.bounty` beside the save, one snapshot per written save as for `<save>.invasion`: the job's fields and the
  team string and token. The job is matched on type, dungeon, floor, client, villain and description number; a job that
  is gone is forgotten. Without the file the job is an ordinary one.
- A bounty stays a bounty offline and after the setting is switched off, once on a board **(call)**.
- Attaching a team is a recorded timeline command, so recordings and bug dumps replay it.

### On the floor
- The villain and the other members are placed with the invasion code and their snapshot; the members the job does not
  provide for (all three followers of a wanted team, the fourth of a challenge) are added.
- Normal enemy AI; announced by team name; no recruiting, no evolving, held items cannot be obtained by any means.
- Winning, both kinds: every member of the team must be defeated (owner, 2026-12-04). A wanted team's job is not
  complete while a follower stands.
- Losing is the game's normal defeat. A wanted team and a team challenge each have one attempt: "no retries in dungeons,
  only challenge" (owner, 2026-12-04); on 2026-12-09 the owner made that final for challenges too (the dungeon is random
  each time, a loss is a loss). The job is removed from the job list.
- The attempt counts once the team has appeared on the floor: from then on, leaving the dungeon without beating them
  (defeat, escape, giving up) removes a wanted team's job. A run ending before that floor keeps it **(call)**. A
  quicksave and resume is the same attempt.
- No bounties in co-op sessions; achievements stay on **(call, as for invasions)**.
- A team challenge does not mark any of the game's challenge letters as cleared differently from vanilla.

### Reward
- The game's own job reward and rank points. Rank follows dungeon and floor, so a stronger team cannot raise it.
- **Harder pays more (call):** a team scoring above the player's own also pays one item from the invasion reward table,
  into the bag or at the leader's feet, recorded as `invader_reward`.

### Server
- `POST /v1/bounties` with the asker's team: up to 3 teams with tokens and their score relative to the asker
  **(call)**. Results and news as for invasions, worded for a bounty. A bounty token stays open 30 days **(call)**.
- The result is reported once, on the first win or defeat **(call)**.

## Later (owner, 2026-12-04)
- Team challenges can be made harder once a strength-scaling calculation exists. Not part of this build, which matches
  both kinds at 0.8 to 1.2 with the existing invasion score. Keep the matching range per kind so it can differ later.

## Build order

1. **Spike (throwaway):** can an outlaw floor and a challenge boss room take a swapped-in team plus added members; which
   job check refuses which species; which step creates the cafe's challenge letter; what the arrest and challenge
   dialogue name. If the boss room cannot take a fourth, it takes three and the owner is told.
2. Wanted team (A), including server, settings and storage.
3. Team challenge (B).

## Testing

Unit tests for matching a job to its stored team; scenarios with a fixed team for each kind (board, details, floor,
win, defeat, quicksave, replay, online off leaves the board vanilla), pictures looked at; server tests locally.

## Left to the builder

Wire and file formats, how many teams are kept ready, wording and look of poster additions within the native UI rules.
