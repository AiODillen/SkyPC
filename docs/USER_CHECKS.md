# User checks and bug list

**Rule (user, 2026-11-06):** finish the native implementation (native UI) and the native renderer (world: floors, sprites,
effects) first. Bugs are only collected here, not investigated, unless they block that work. Agents: add every look/feel check
you cannot do headless to **Verify**, and every bug you notice (or the user reports) to **Bugs**, one line each, then keep going
with the native work. Tick/remove items when the user confirms them.

## Verify (the user does these in the real game)

- Seamless (back up both saves first): two PCs, Co-op > Mode Seamless > Host / Join. In the dungeon try recruiting (and naming it), learning a move, buying and selling at a Kecleon shop, and changing tactics: one player should be asked, the other should wait and then match. See each other in town, one goes to a
  dungeon, the other presses Join. Check: both pictures agree, no "no longer the same" warning, XP and story after, saving.
- Co-op town: walk around Treasure Town and the beach with a guest (back up saves): anything stuck, odd sprites or
  "the two games are no longer the same"?
- Level-up cheat with a team under 4 also levels the first enemies (reads the monster list, not the team).
- Co-op: a guest's "forget which move?" menu is answered by the host's controls, not the guest's (to check).
- Co-op (back up both saves first): after a friend's dungeon, open your own game: hero and partner have the new level?
  Save, restart, still there?
- Co-op: join with your own character (play your save once first), enter a dungeon from town, finish it: right Pokemon,
  and the host's team and partner unchanged afterwards? Back up saves first.
- Co-op with 3-4 players: do the tougher floors (+35% enemy HP and enemies per player beyond two) feel fair?
- Co-op test run: the dungeon menu opened by itself about 2000 frames after the leader was warped away by the test cheat
  (`EOS_WARP_WHO=0 EOS_WARP_MONSTER=5,2`, B1F Drenched Bluff; one PC too). Not seen in normal play yet.
- Co-op online, own cameras: walk far apart; throw items and use ranged moves across rooms; any wrong view with
  Luminous Orb, blinded or cross-eyed? Any "no longer the same" warning?
- Wanted teams (branch `online`; needs your server and a second account with *Share my team*): switch on Online >
  *Bounties*, enter a dungeon once, go back to town. A plain arrest job in a cleared dungeon should name the other team's
  leader. Take it (off "Suspended"), play it: tracker and messages name the leader; the others appear on the floor; the
  job completes only when all are down; the reward is paid. Lose one on purpose: the job is gone afterwards, also after
  saving and restarting.
- Team challenges (branch `online`; needs your server, a second account with *Share my team* and a save with Spinda's Cafe
  open): with *Bounties* on, enter a dungeon, then visit the cafe. A challenge letter on offer should name the other team's
  leader and read like a challenge (in the original game such a letter shows an unrelated title and text for a changed
  team; here the original letter's wording is kept). Take it and play it: three challengers are the team's first
  members and a fourth is added; the job finishes only when all are beaten. Lose on purpose: the job is gone afterwards (a loss is final). Only a three- or four-member team is used. The cafe's own offer was never reached headless, so none of this is
  seen in a scripted run; `EOS_TEST_BOUNTY_TAKE=1` stands in for accepting it. A Deoxys Speed form (or another form the
  job check refuses) in the team appears as its base form.
- Invasions (branch `online`): with a server of yours deployed and a second account sharing a team, play a real session
  with *Share my team* and *Let other teams invade* on. Check: an invader that defeats a team member does not evolve;
  none appears on a boss or fixed floor, a mission-target floor or with a guest in the team; one in a Monster House, on a
  dark floor and beside a full team of four (not tried in the spike); the reward and the news lines read well.
- Invasions: open a save made with invaders on the floor (quicksave) in melonDS or on hardware (not tried).

- Online, once a server of yours is running (`server/README.md`): Settings → Online, enter its https address, switch on,
  play to a save; the status line should read "Up to date". Then "Delete my online data". Windows: the network code is
  only cross-compiled, never run.
- 2026-12-02 Item ledger (branch `online`): play a normal session (dungeon, town shops, storage, a quicksave), then look at
  the last lines with `EOS_LEDGER_TRACE=1 ./dev game`: each save logs `ledger: commit ... lost_track N`; N should stay 0.
  Report what you did before it rose. Expected for now to raise it: using items in
  town (Gummis, TMs, evolution items), giving up a quicksaved adventure, a defeat caused by a partner or escort fainting.
  Known gaps, which read "unknown" or "lost_track": enemy drops (read as floor
  pickups), mission rewards, gifts, Wonder Mail, Recycle Shop prizes, Sell All, selling from storage, the dungeon shop.
- 2026-12-06 Issues #2 and #3 (0.6.9-2): with a gamepad, open the menu with R + Start while walking in town: no partner talk
  starts and the screen does not change (R alone still talks to the partner; the pad wiring cannot be tested headless).
  Keyboard: R in town opens the partner's talk box over the world, never the game's Controls chart. In a special episode
  (Bidoof's Wish, Star Cave) the team cards on the left read Bidoof and Snover, not your names.
- 2026-12-04 Job Summary (released as 0.6.9-1-alpha; the Windows zip has not been run on Windows): on the Job Bulletin Board, the Outlaw Notice Board, the board's Job List
  and X > Job List (single-screen layout) the summary stands right of the list and follows the highlighted job. Is the size
  comfortable on your screen (the pair is centred; at 16:9 the list is a little smaller than before, at 4:3 clearly smaller)?
  Can you read and copy the Wonder Mail S code? If you swap to the bottom screen by hand it stays as before.
- 2026-12-01 Save prompt after the first night (after Wigglytuff registers the team and you sleep): "Would you like to save
  your adventure?" and the Quick Tip lines now show on the main screen with either screen first (Settings > Display swap).
- 2026-12-01 0.6.5-alpha (published): run the Windows zip on a real PC (this version has not been run on Windows or Proton); after loading an older save, is it a problem that its achievement pop-up (5-6 s) holds back other notes, e.g. "Team control: Manual"?
- 2026-11-30 Achievements: do you know Explorers of Sky glitches (with a lasting result in the save) for more Glitched ones?
  And the exact number of Pokemon kinds that can join, for a full-Pokedex achievement?
- 2026-11-30 Achievements: load your save, a pop-up lists what it has already done; F1 > Achievements shows the tabs; later
  unlocks pop up as you play. From RecompLauncher (with achievements on for your account) the launcher shows them instead;
  check our recomp id there is `skypc` (PUBLISHING.md "Achievements").
- 2026-11-29 0.6.0-alpha (dist/, not published): long session with the wide view (no VRAM growth), dungeon X menu + tracker, moves panel / L wheel, first-start greeting, Windows zip.
- 2026-11-29 Moves: hold L in a dungeon (moves around the leader; with Settings > Game L+A/B/X/Y on, all four); X > Moves shows a details panel beside the list (power, accuracy, PP, range, description); choosing Info and closing it shows no jump; partner moves have a round green check.
- 2026-11-29 Dungeon X menu: opens in the middle (area name over it, team info at the bottom), team cards and map stay at the left, the mission tracker at the right lists the story goal and your accepted jobs for this dungeon with their floors (take a job on the board, enter its dungeon, press X); the map also stays under the bag and moves lists.
- 2026-11-29 First-start greeting: on the next start (any install) "Thanks for playing!" shows once with the bug-dump how-to; check the wording, "Open GitHub issues" opens the browser (also from `./dev game`, through the host relay; Settings > Game files > Open data folder too), "Let's play!" closes it (on a fresh install the presets follow); it does not come back.
- 2026-11-29 Moves list (X > Moves): the selected move has the green bar (and the rim arrow); it follows Up/Down and stays right after Left/Right to the partner's page; the member summary (Stats/Features/Info) still has no bar. The bar never covers the white lines; in a narrow (4:3) window the list opens beside the team cards, which stay visible. The X menu also leaves the team cards visible (at 4:3 the cards move beside the menu while it is open).
- 2026-11-28 Hotkeys (0.5.5): H opens the hotkeys list in the game; Shift+F10 still cycles the layout; in Configure Inputs bind Layout to another key (try Shift+L) and use it; an older settings.ini keeps your own keys.
- 2026-11-28 show=both seam (haze): guild front at sunset no longer shows the guild twice; the beach at sunset rocks fade only a little into the sea.
- 2026-11-28 RecompLauncher (0.5.3 is out): update SkyPC, Play builds again, your save is there (copied into `recompdata`); the game's
  Saves tab shows the save, a backup appears after a session; signed in, turn on cloud saves and pick it up on a second PC.
- 2026-11-28: Settings > Interface > Menu style: try all five on menus, answer boxes, bag and dungeon menus (default Double rim); talk box has no stripes; show=both seam is a plain fade.
- 2026-11-27 Centred text (opening narration, "a stately silver!", signs): each row starts where it ends up, centred, no sideways
  jump while it prints or when it finishes.
- 2026-11-27 Two-screen scenic scenes (`show=both`): chapter 1 beach wake-up, beach at sunset after Beach Cave, guild front at
  sunset: sea/sky picture stacked above the beach, the change from one screen glides (no jump); pick more scenes for both.
- 2026-11-27 show=both at 16:9 and 21:9: the pair is as wide as the art allows (no repeated or black sides), the seam between the
  screens is soft. Questionnaire: the answer box stays at the talk box's right edge for every question (also the long 4-answer one).
- 2026-11-27 Talk boxes: a word that does not fit the row starts on the next row from its first letter (no jump); coloured names
  and words after them keep their spaces; French/German text with accents.
- 2026-11-27 Debug > Save spots: Beach Cave / Drenched Bluff load and the leader stands still (no attacks).
- 2026-11-27 Dungeon HUD (bug dump 20261127-122731): no "B1F Lv HP" line at the top; floor tab above the map; cards larger with
  readable HP numbers; Settings > Interface > Dungeon HUD size 50-200%. Defeating an enemy that drops money: the log stays native.
- 2026-11-27 Release v0.5.0-alpha: the Windows zip on a real Windows PC (setup from the ROM, play a bit); the AppImage on your desktop.
- 2026-11-27 Map changes while walking (single layout, any aspect): no Controls chart while the next map loads; at 21:9 walk west
  out of Treasure Town to Sharpedo Bluff: hero and partner both visible on arrival. A cutscene entrance (chapter 1 beach,
  Koffing/Zubat walking in from past the edge) still looks right.
- 2026-11-27 Bug dump fix: Treasure Town at 21:9, run left and right (B + direction) and walk: no more frames where the ground jumps
  sideways under the Pokémon. Also a dungeon and other towns.
- 2026-11-27 Settings > Game > Gameplay options > L + A/B/X/Y use moves, on a gamepad in a dungeon: each button its move, a move
  without PP / sealed / linked, an empty slot; L + R still throws. Xatu's menu with Appraise all: text as large as without it.
- 2026-11-27 IQ skill details: the IQ list in a dungeon (Team > member > IQ), a member with many skills (pages).
- 2026-11-27 Item details panel: the dungeon bag, Kecleon's shop and the storage lists (does the panel follow the cursor there?), a
  long description, French/German/Spanish, 21:9; it must not cover another window.
- 2026-11-27 Settings > Game > Exact move power and accuracy: a sure-hit move (e.g. Swift) and a move list in town (Moves in the
  ground menu) show the numbers; other languages.
- 2026-11-26 Auto-explore (E in a dungeon): stops when an enemy comes into view, at low HP, at the stairs; any button but B stops
  it; a Kecleon shop, a Monster House, water-walking leaders.
- 2026-11-26 Settings > Game > Skip cutscenes already seen: watch a story scene to its end, load the save from before it (or replay it)
  and see it skipped; Start during the skip plays it as usual; a scene with a question or the name entry stops for you.
- 2026-11-26 Settings > Game > Appraise all boxes, at Xatu with several boxes: with too little money for all of them ("You are short on money"), and with a box held by a team member.
- 2026-11-26 Settings > Game > Starter (new game, answer girl): the female form; a gender-only starter (e.g. Skitty as a boy). Partner may share your type: pick a same-type partner and play the first dungeon.
- 2026-11-26 Settings > Game > Partners set off hidden traps / Pitfalls drop you a floor (an upward dungeon, e.g. a mountain) / No one-room Monster Houses: each when it comes up in play.
- 2026-11-26 Settings > Game > Push allies: walk into a partner (pushed, "pushed" message), B + direction (swap as before), in a corridor with 3-4 members (chain push), with the way blocked (nothing happens, still your turn).
- 2026-11-26 Settings > Game > Exp. Share 100%: with a recruit waiting at the Assembly, beat a few enemies; the recruit's summary shows more Exp. (0 to the next level once enough); take it into a dungeon: it levels up at the start, without a "gained 0 Exp." message.
- 2026-11-26 Settings > Game > Complete team control: Start on the leader's turn -> manual; play a few floors with 2-4 members: fights, a member fainting (the leader vs a partner), giving items, orbs, swapping places, stairs, quicksave (blocked while a partner is controlled), Start again -> automatic.
- 2026-11-26 Move keys: in a dungeon, 1-4 use the leader's moves (F1 > Controls to rebind); check a move without PP, a sealed move and linked moves.
- 2026-11-26 Settings > Game > Fewer pauses (all off by default): Weather does not stop running (run through hail/sandstorm), Fast Chimecho Assembly (add/remove/leader), Short camera pauses (far-off pals). No replay fixture reaches these places, so they are untested in game (No dungeon tips: verified in the opening replay).
- 2026-11-26 Settings > Game > Dungeon speed (or key D in a dungeon): 2x-4x walking, battle log, fights, thrown items; anything that looks wrong (a stuck animation, a message too short to read). Text speed 2x-4x/Instant in talks and the battle log.

- [ ] Windows: run the cross-built `SkyPC-<ver>-Windows-x64.zip` (`tools/package.py windows`, built on Linux, never run on Windows): starts, sets up from the EU ROM, reaches the title screen.

- **Dev container (2026-11-19): done** - user confirmed `./dev game` (Podman) shows the window and plays sound.
Settings for the wide checks: F1 > Debug > Rendering: Native game windows = Supported, Native world = Supported; window
2560x720 or fullscreen 32:9/21:9 (F10 cycles DS / 16:9 / 21:9).

- [ ] Treasure Town at 32:9: NPCs, totems, Kecleon drawn to both picture edges, each with its shadow; no stray shadows inside the edge blur.
- [ ] Ground map ends (2026-11-07, user design): past a map's end the picture is black, no blur/steps. At a side with an exit
      the camera stops at the map's edge, so you walk off the picture's edge (Crew Room left, Treasure Town west/east, beach).
      A room narrower than the picture (Crew Room at 32:9) shows black on both sides.
- [ ] Cutscene entrances at 32:9: Koffing/Zubat (beach, chapter 1) walk in from past the right edge, shadows under them all the way.
- [ ] Dungeon at 32:9: floor/darkness to both edges; team members and monsters in the sides keep their shadow / yellow circle; items
      on the floor in a lit room are visible in the sides; stat-drop arrows over a monster in the sides.
- [ ] Dungeon at 21:9 / 32:9 with fog or sandstorm (a weather move, or a floor with it): the haze/streaks reach both picture
      edges, no seam or darker/lighter band where they continue.
- [ ] Dungeon at 32:9: throw an item sideways (bag > item > Throw): item and its shadow fly all the way to the picture's edge.
- [ ] Cheats in a dungeon: Page Down (onto the stairs, prompt), Page Up (team +5 levels, incl. a "forget a move?" prompt with 4
      moves), End (last floor; again on the last floor: dungeon done; refused in a boss fight). Try an upward dungeon ("3F").
- [ ] Keys on a physical keyboard: F4 (show original), F10 (DS/16:9/21:9), Shift+F10 (layout), Shift+F4 (side-screen position), Tab
      (speed-up; sound pitch rises with speed), Grave (controls overlay).
- [ ] F1 > Debug: each native part switched off/on live looks like the original / the native version.
- [ ] DS comparison window (2026-11-19): F1 > Debug > Rendering > "DS comparison window" opens a second window (1024x384,
      title "DS view: the original game...") that catches up (a few seconds per minute played) and then plays along: walk,
      open menus, fight; both windows show the same thing, the second one as on the DS (two screens, original HUD, no sound).
      Closing either window closes the DS one; the button again closes it. Note where they drift apart (scene/frame).
- [ ] Dungeon HUD at your own window size and aspect: cards top left, map bottom left, both inside the picture (not in the bars).
- [ ] Dungeon team-info box (the box under the menu when X opens it): names/HP and the right column (Belly, Money, Weather, Play time); root menu above it.
- [ ] Dungeon menus (native game windows Supported): X > Team: names in colour with the hearts and the close button; member > Check IQ
      and Tactics meeting lists; their Info boxes (title, line, text, close button) look like the game's; closing them works.
- [ ] Beach scene, chapter 1: Piplup's "Yes / No / Wh-what should I do?" menu appears native at once (no green bar until it can be picked).
- [ ] Scene layouts (single layout, native windows Supported), opening: the aura reading shows the bow with its instruction talk
      box over it; the aura result shows the coloured bow with "a stately ..." over it; after the storm, "Where... where am I?" is
      over the sea picture. F1 > Debug > Game windows > Scene layouts off: those texts are gone again. Rows to change or add:
      `game/src/scene_layouts.txt` (or a `scene_layouts.txt` next to settings.ini); scenes: docs/SCREEN_SURVEY_RESULTS.md.
- [ ] Menu columns (16:9 or wider): Crew Room X menu (menu left, area name + rank right), bag (list, description right), item
      submenu; dungeon X menu (team info right), bag, Team + member submenu; Kecleon shop (goods, money/description right). Picture
      dimmed behind; nothing jumps while menus open/close; mouse clicks on rows still work. F1 > Debug > Game windows > Menu columns off: the
      game's places again.
- [ ] Settings > Interface > Game text = Smooth: talk boxes, menus, lists, shop goods and team cards in the smooth font, nothing
      overlapping; Talk box size 150%: talk box larger, text re-wrapped, Yes/No and answer menus above it.
- [ ] Arrange dungeon HUD (Settings > Interface): drag the cards and the map anywhere (also to the right side), resize by the
      corner and the wheel, keyboard/gamepad moves; Esc saves; in the dungeon the panels stay where put at 16:9, 21:9 and after
      F10; R puts them back in the left column. Outside a dungeon placeholder outlines show.
- [ ] Gamepad only, new game: at the aura reading a "Hold A to press the bow" hint shows; holding A (no stick/mouse) completes the reading.
- [ ] Fresh profile (no settings.ini): native windows, native world and native HUD are on from the start; Settings > Interface
      has no native/vanilla switches any more; F1 > Debug > Rendering switches each back to the original (F4: everything).
- [ ] 2026-11-07 fixes: intro/aura/Explorer-kit/save-prompt text no longer jumps (centred lines start where they end); no flash
      between questionnaire questions; "Your aura has now been identified" shows after the reading; partner list's last page native;
      blurred sides of 4:3 pictures smooth; Krabby close-ups 4:3; no glitch frame back to the bubble beach; cursor on "forget a move".
- [ ] 2026-11-07 night 8 fixes: after A the talk box text slides up out of the box (no other text flashes); guild front, guild
      hall and the bed scene (and after it) wide again; beach after the Krabby close-ups: Piplup walks in from past the right
      edge, bubbles come in past the right edge and leave past the left edge (21:9 / 32:9).
- [ ] Later chapters (2026-11-19 rows): sentry duty (the grate seen from below, Loudred's talk over it), Chatot's world map
      briefings, Grovyle's wanted poster: the picture with the talk over it; guild front at sunset and the Temporal Tower scenes
      show the action screen. (A save past chapter 4, or `--acting-at-frame 3900 common/EVENT_M05_01_02` on a ground save.)
- [ ] All later chapters (2026-11-19 rows, second batch): world maps with talk over them stay on top; the Dialga scene
      (chapter 19) plays on the bottom and switches to the top only for the Dialga picture; pictures the team looks at (stone
      tablet, glowing lake, wall carving, seal door) show the team below: is the picture missed there?
- [ ] Publishing (PUBLISHING.md §3 C): create the empty GitHub repo AiODillen/SkyPC, `git push -u origin main` from
      `~/dev/personal/SkyPC-public`, tag `v0.4.0-alpha`, upload `dist/SkyPC-0.4.0-alpha-Linux-x64.AppImage` + `SHA256SUMS.txt`
      as a pre-release; watch the first CI run (build.yml, guard.yml).
- [ ] The release AppImage on your desktop: choose the ROM, it builds, Play; RecompLauncher Big Picture starts it fullscreen.
- [ ] Story scene with several speakers: native portraits/expressions, text boxes open/close/advance without a glitch frame.
- [ ] 2026-11-25: opening movie before the title menu (map, Lapras pan, treasures) no longer jumps up/down or left/right.
- [ ] Intro: storm and sunset beach stay 4:3; aura text box styled; questionnaire edges clean; name entry field visible.
- [ ] Sound: listening test (music/effects normal, no crackle); audio keeps running when the window is in the background.
- [ ] Input on real hardware: gamepad (stick as stylus + trigger), mouse as touch, keyboard rebinding.
- [ ] Saves: save in bed, quit, restart, continue (and an original-game save loads).

## Co-op (branch `online`, 2026-12-10)
- Two PCs on one network: start screen > Co-op > Host; on the other, enter `address:47600` and Join. In a dungeon, does
  player 2 walk and attack with the partner? Mouse and pad in the Co-op window; closing either side mid-game.
- Online status friends see ("in town", "dungeon") is read from EU addresses only; check it with an EU ROM, and that a
  dungeon's number is meaningful to show.

- Turn indicator (branch `online`, 2026-12-18; only seen headless, in software pictures): in a real co-op or seamless
  dungeon with two or more players, is the pill at the top centre easy to read at your window size and does it say the
  right thing in each phase: `YOUR TURN` / `Waiting for Player N (NAME)` (guest-brought characters with their own
  nicknames), chips done / choosing / waiting, `Free roam: walk freely`, `Moves resolving...`, a recruiting question
  (`Player N is answering a question`), a player who left (`Player N (AI)`)? Colours: sky blue, orange, green, pink; can you
  tell them apart, and does the number help? Does it flicker at the hand-over between players? It hides while the
  dungeon menu is open (top centre): acceptable, or should it move aside? Settings > Interface > Turn indicator (co-op)
  switches it off. Not covered headless: three or four players, a real remote guest's chips, Windows and macOS.

## Online client (branch `online`, 2026-12-16)

Nothing here has been tried: no real server, no real network, no UI flow by hand, no Windows or macOS build.

- [ ] **Deploy the server of this branch first** (`server-rs/docs/RUNBOOK.md` sections 3-8: `audience` = its public host
  name, TLS proxy with `trusted_client_header`, UDP 7777 open, `store_path` and `resume.key` persistent;
  `curl https://HOST/healthz` says `ok`). A client of this branch rejects answers of an older server build.
- [ ] **Two PCs on different networks**, same SkyPC build of this branch, same EU ROM, saves backed up:
  1. Both: Online > Settings: Online play On, Server `https://HOST`, Relay `HOST:7777`, Signing name empty, Test
     connection. Account: Create account, note both tags.
  2. Wait 30 minutes (new accounts cannot send friend requests before). A: Friends > Add a friend (B's tag); B: Accept.
     Each sees the other's status change (town, dungeon).
  3. Seamless (Co-op window > Mode), both in game: A My game > Open my game; B Find a game > Ask to join; A Accept. B
     appears in town. A sets out into a dungeon, B joins by the vote: **this online dungeon run has never been run**
     (package and turns over the relay). Play two floors, finish, check B's XP and both saves.
  4. Story together (Mode), both on the start screen: A opens, B asks to join and is accepted; the game starts; play into a dungeon.
  5. Invite from Friends; Remove from game; Leave the game; Close my game. Are the toasts and "My game" clear?
  6. Pull B's network for 5 s (should go on), then for a minute (B is out and can join again, not into the dungeon).
  7. During play restart the server (`systemctl restart skypc-server`): does the game go on after a short freeze, or
     end? (The link's resume is tested in `online_interop`; with the game it is not.)
- [ ] **Recovery key:** after *Create account* one dialog offers it (*Show recovery key* / *Later*): is that the right
  place and wording? Save the key and import it into a second data folder (clipboard and file): same tag?
- [ ] **Forget this account** (point a spare data folder at a server with another database, or change *Signing name*): the
  warning names *Settings*, the dialog offers the recovery key, the key is in `online_key.bin.forgotten-*` afterwards.
- [ ] **Pin-change warning:** close A's game, change one hex digit in B's line of `pins.json` in A's data folder, meet B
  again: Friends shows "Key changed!" with Trust new key / Leave; joining B's room is refused until you decide.
- [ ] **Delete account** on a spare account: gone from the friend's list, new account can be made.
- [ ] **Privacy texts** (Account tab, recovery warnings, delete): wording right? They say the server and relay see your
  IP address and do not store it, other players never get it, and reports are kept 30 days (the server's default).
- [ ] **Windows** (the new Winsock and WinHTTP code has never been compiled): build libsodium and the game with MSVC or the
  MinGW cross build (`./dev x python tools/package.py windows --accept-ms-license`), then on a real PC against the server:
  friends and events load (WinHTTP keeps the query string in the request path, else every signed GET with a query is 401);
  a PC clock wrong by some minutes still works and a just-restarted server is waited out (`X-Server-Time` / `Retry-After`
  headers are read); events keep arriving (the 25 s long poll does not time out); POST with an empty body is accepted;
  a join and a game work (relay sockets). `icacls online_key.bin` shows only your user; it also works with a non-ASCII
  user name or data folder.
- [ ] **macOS:** build (libsodium, the client sockets), account creation and play. Key creation uses a hard link with no
  fallback there: with a portable data folder on an exFAT or SMB disk, creating the account may fail.

## Bugs (collected, parked until the native work is done)
- 2026-11-27 Chapter card ("Chapter 2" after Beach Cave): the previous screen's "The Pokemon Company / CHUNSOFT / PRESENTS" shows
  in teal under the title (also with Show original). Is it on a real DS? Text itself is sharp; Graphics > Scaling filter Sharp is crisper.
- [fixed 2026-11-27] ctest native_presentation_report under offscreen: RmlUi box-shadow texture noise; compared with a tolerance now (EOS_STATUS (8)).
- (add here: what, where, how to reproduce; an F1 bug dump name if there is one)
- 2026-12-10 The internal resolution (Graphics > scale: auto) is not recalculated when the screens change size on their
  own (picture width changes, the stacked layout of logos and scenes): it can stay a step low or high until a resize or
  a settings change. Reproduce: `tests/scenarios/layouts_ground.txt` with a `sync_video` trace (scale 3 at 960x720).
  Calculating it again where the width takes effect (`show_frame`) fixes the width case.
- [fixed 2026-12-08] The in-game update check never runs: `kReleasesUrl` is empty (`game/src/update_check.cpp`), although
  the repository exists; Settings > Interface > Check for updates has no effect.
- [fixed 2026-12-08] Interface size 200% (Settings > Interface): a native text panel takes its frame's width out of its own box,
  so small boxes can clip their text at the bottom in small windows (job list screens: fixed with `Placement::outside`).
- [fixed 2026-12-08] A job's actions menu (Take Job / Delete / Exit) has much smaller text than the same menu once the Yes/No is
  open over it (`scenario_native_menus_x_job_delete`, `xactions` / `xconfirm`).
- 2026-12-04 (agent) Stacked layout, job board walk: two runs of the same build give equal state hashes but different picture
  hashes from about frame 750 on, and the job list shots differ by 30-70 pixels (max delta 25) around y=306 at 1280x720.
- [fixed 2026-12-03] Dungeon move menu greyed out every entry (mouse clicks did nothing).
- [fixed 2026-12-03] Jobs could not be deleted from the job list (the Yes/No was invisible). Please check it on your save.
- [fixed 2026-12-02, branch `menus`, unreleased] Friend code entry had no digit pad; Sky Jukebox and Options menus old-style.
- [fixed 2026-12-01] Game Hints list oversized/cut off (panels now stay inside the picture).
- [fixed 2026-12-01] Ghost title behind native submenus (team list under summary pages): the zeroed map rectangle is always copied. The faint
  title left of the Destination list in a 21:9 dump: fixed 2026-12-02.
- [fixed 2026-12-02] Recycle/Croagunk menus drawn by the game; Dojo maze list ghosted behind the native one; bank amount without a
  selected-digit mark; "Adventure Record" box without its title and labels.
- [fixed 2026-12-02] The "Adventure Record" box lacked the rule under its title ([BAR] tag lines).
- 2026-12-01 Player report 171681 (RecompLauncher, RTX 4070, 8x, ARM9 4x; log only): native menu cursor "usually invisible or wrong".
  Job board (bar on the place line, stops at job 2): [fixed 2026-12-01, `job_board_list`]. Destination list without cursor: [fixed
  2026-12-01, the dump of the same day, `destination_cursor`]. "Cannot see the selected move": not reproduced (the moves list cursor
  shows in all 5 menu styles and at ARM9 4x); the native UI checker now compares every menu's cursor with the game's every frame.
  If it is still seen: a bug dump with the moves list open (F1 > Bug dump).
- [fixed 2026-12-01] Native menus drew disabled items (red in the original) almost like enabled ones: now red.
- 2026-11-29 Player report "skypc-report-165794" (Windows, GTX 1050 Ti, NVIDIA 582.78, fullscreen 1920x1080, OpenGL, display-rate
  3D): crash at the start of chapter 3 (last log: ground mode at frame 204678, then a cutscene). Only skypc.log came in: it has
  no "=== CRASH" line, so the cause is unknown. Need crash-*.txt/.dmp from <data>/crashes (or the crash zip in reports/).
  2026-11-29: likely cause found and fixed: GPU memory leak per picture-width change (~10 MB at 6x; EOS_STATUS (31)).
- 2026-11-07 (agent): all user bugs below fixed except (b) of the Krabby bubbles; details EOS_STATUS "2026-11-07 (night 6)"
  and "(night 7)" (map edges). Re-check them (Verify list).
- [fixed 2026-11-07] Talk box text jumping while it prints (intro narration, aura result, Explorer kit, save prompt, exploration tip).
- [fixed 2026-11-07] Questionnaire: question box gone for one frame after an answer.
- [fixed 2026-11-07] Black screen after the aura reading (the "aura identified" line was hidden) + broken right edge on the waves.
- [fixed 2026-11-07] Partner list: last page (one partner) drawn by the game.
- [fixed 2026-11-07] Borders beside 4:3 pictures (storm, title card, Explorer kit, ...) blocky/flickering: now a smooth blur.
- [fixed 2026-11-07] Krabby close-ups: black bar on the right + mirrored Krabby at 21:9 (now 4:3 pictures).
- [fixed 2026-11-07] One glitched frame when a 4:3 picture switches back to the wide beach.
- [fixed 2026-11-07] Move replace screen ("forget a move") without cursor.
- Open: Krabby bubbles at 21:9 "do not start offscreen". Not reproduced: on the beach the bubble field is there from the first
  frame (also at 4:3), and the close-ups where bubbles rise are 4:3 now. If still seen: F1 bug dump at that moment.
- [changed 2026-11-07] Map edges "broken / jagged": edge frame replaced (user): black past the map, camera stops at exit sides.
- [fixed 2026-11-07 night 8] Talk boxes show a different text for a frame or so after advancing them (page scroll-out).
- [fixed 2026-11-07 night 8] Beach scene, wide: Piplup does not walk in from off screen; Krabby bubbles spawn inside the picture at
  the right (spawn moves with the camera) and vanish too early at the left at 21:9.
- [fixed 2026-11-07 night 8] Scenes 4:3 with blurred bars: guild front/hall (sky on the hidden screen); bed scene assumed same cause.

### Found by agents while testing
- Native world supported, wide ground (21:9): the central DS area differs from native world off on 325 frames of the Beach Cave
  replay: 23639-23726 (white fade before the Beach Cave Pit) and 43952-44188 (Chapter 2 card -> guild), plus scene-change frames
  20275, 44215, 44527 (`tests/eos_native_transitions_smoke.py`, `/tmp/w3g/comparison.json`). Not looked at: dump the GL centre
  of both modes at 23705 (`EOS_WORLD_CENTRE_TRACE` gives hashes only) and compare native floors off/on.
- [fixed 2026-11-09] Weather in a dungeon (fog, sandstorm) at 21:9: the tint stopped near x=608 of 640 (`eos_weather_columns`).
- Transition replay frame 43945 (Chapter 2 title card -> guild, a renderer change frame): picture corrupt for a frame in both world
  modes (`tests/eos_native_transitions_smoke.py`, `renderer-change.png`).
- Fullscreen (`display.fullscreen = true`, F11) under Umbriel shows nothing: the window becomes a column tile (1536x960 at y 44)
  and the screen shows only the wallpaper; XWayland (SDL's default here) and `SDL_VIDEO_DRIVER=wayland` alike. Windowed is fine.
  User hit it 2026-11-06 ("just a blank window"); fullscreen switched off in their settings.ini (backup /tmp/settings.ini.bak-fullscreen).
- `ui_smoke` (ctest) times out on the real desktop display; passes with `SDL_VIDEO_DRIVER=offscreen`.
- One-frame picture difference at frame 4386 (dungeon fade-in) between native world off/supported at 21:9; did not reproduce.
- (fixed 2026-11-07 by the scene layout row `map=12 show=bottom`) Single layout with `display.swap_screens=false`: in the Koffing/Zubat
  beach scene the view showed the top screen (sunset) while the action is on the bottom.
- An actor left standing at a DS edge in a still cutscene stays hidden until it or the camera moves.
- "Match the window" (auto aspect): a window taller than 4:3 always has bars.

## Native work left (in order; details in HANDOFF roadmap / NATIVE_PRESENTATION_PLAN.md)

**Open design decision (user, 2026-11-06): how to show scenes that use both DS screens in single-screen play.** Example: after the
stormy sea cutscene the picture is on one screen and the narration text on the other (only the picture is seen). Related: the
Koffing/Zubat beach scene, second-screen windows left original by N3 (top-screen TextBoxes, Controls chart). GOALS P0 already says
useful top-screen content becomes in-game overlays.
**Decided (user, 2026-11-06): hand-made layout per scene** (GOALS.md): a table, one row per scene (shown screen, where the other
screen's text/windows go, drawn natively); unlisted scenes keep the automatic choice. Steps: (a) survey tool listing every moment
both screens carry content, keyed by the game's scene id, with both screens' pictures [x] (`EOS_SCREEN_SURVEY`,
docs/SCREEN_SURVEY.md, 81 keys in docs/SCREEN_SURVEY_RESULTS.md); [x] (b) the table format + loader
(`game/src/scene_layouts.txt`, 2026-11-07); [x] (c) the hidden screen's native windows drawn over the shown one (talk boxes at its
bottom/top, others at their DS place); (d) [x] opening rows (2026-11-07); later chapters from dumps/saves (run the survey on each, add rows).
Not decided yet (user): the opening montage/logos (both screens one tall picture), the dark sky over falling rocks
(M17A0101, M17A0102, M19A0101: one tall picture), the crystal spire (M10A1209/M10A1211: one tall picture), the
sentry-duty footprint quiz (QUIZ01: footprint on top, choices below), the storm-movie tail, the moonlit bubble
pictures (map 412) and the guild cutaway (map 337) keep the automatic choice; footprint-stone / Relic Fragment inserts on the top
screen during beach scripts M01A0104/M01A0702 are not seen while the bottom is shown (no sub-scene id inside one script yet).

1. [x] Native renderer coverage (2026-11-06): all sprite groups in town/Beach Cave native; shadows, floor items, stat arrows,
   thrown-item shadows past OAM's reach. Leader action icon (ov29_022F2B74) is drawn at the leader (centre): nothing to widen.
   Thrown items in flight: user check above.
2. [x] N3 native windows (2026-11-06): survey (`EOS_UI_ORIG_TRACE`) of the opening, town scenes and dungeon menus: every main-screen
   window with text is native (new: hidden-cursor menus, dungeon team list, Info scroll boxes; IQ/tactics lists were already native).
   Off-mode gate vs pre-N3 passes. Second-screen windows left original are only the game's Controls charts (name entry,
   dungeon, walking): never shown (user, 2026-11-07: both screens only for atmospheric/map content). Left: day care / job boards
   and later-story shops (deferred by the user; need later saves).
4. [x] Dungeon HUD drag to place (2026-11-07): Settings > Interface > Arrange dungeon HUD (user check above).
3. W3 rollout: natural weather and dark-floor fixtures, window masks / display capture / split effects, coverage gate, then
   native UI on by default and native world per scene.

- Verify (2026-11-26): Settings > Graphics > Sprite smoothing (Sharp / Pixel-art) with Native world = Supported at 4x+: do Pokémon keep their look (outlines, flat colours), any shimmer while moving, any halo at edges?
- Verify (2026-11-26): guild front (map 198) at 21:9, walk to the left end: no black bar.
- Verify (2026-11-26): Settings > Display > "Keep the view inside maps" (on): walk to both ends of town, the guild front, beach, crossroads at 21:9; no black past a map, the camera stops at the ends; narrow rooms show at their own width with blurred bars.
