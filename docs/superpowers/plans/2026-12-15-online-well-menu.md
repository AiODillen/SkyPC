# In-game well menu at the Crossroads (plan 3) - stub, not yet planned

**Goal:** A player reaches online play from inside the game: interacting with the well at the Crossroads opens a native
menu (open my game, find a game, friends, settings) backed by the same service as the Online window
(design: `docs/superpowers/specs/2026-12-11-online-server-design.md`, "Client work").

**Status:** spike needed first; tasks are written after it has answered the questions below.

## Spike questions

1. Which ground map is the Crossroads with the well (map id), and in which story states is the well there and reachable?
2. How do the game's ground scripts define an interactable (object, trigger or NPC), and where is its action dispatched?
   Which script and code paths would an existing one take?
3. Can we add an interactable, or take over an existing one, through `game/config/eosEU/hooks.txt` and a `*_hooks.cpp`
   only, without changing ROM data or the save? Which function is the hook point?
4. Can the menu be shown with the native UI (the game's window style, or the port's RmlUi window) and take input while the
   ground scene waits? How does control return to the game?
5. What must the menu not do while a session runs (guest of a room, story together, seamless vote, cutscene), and how is
   that known from guest memory?
6. How is it tested headless (a save at the Crossroads, scripted input, a screenshot)?
