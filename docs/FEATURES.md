# SkyPC features

Everything SkyPC adds to the game, by area. Settings are in the menu (**F1** → Settings). Unless noted, a feature that
changes how the game plays is **off by default**, so out of the box the game plays as it does on the DS. On first start
you pick a picture preset: *Original* (the DS's software renderer, 4:3, 30 fps) or *Enhanced* (OpenGL, widescreen,
smooth motion at your display's rate, smoothed textures).

Back to the [README](../README.md) · Controls and hotkeys: [PLAYING.md](PLAYING.md) · Technical notes and caveats:
[QOL_FEATURES.md](QOL_FEATURES.md)

## Getting started

- **Plug and play.** Download, run, choose your ROM. The game is checked and built on your PC in a minute or two, once.
  The compiler comes in the package, nothing else to install. An update that changes how the game is built rebuilds it
  by itself from the copy it kept.
- **Update notice.** The start screen tells you when a newer release is out. It asks GitHub once at start and sends
  nothing but the program's name and version; it never downloads anything by itself (Settings → Interface turns it off).
- **RecompLauncher.** Runs from the Recomp Library, with saves backed up and synced by the launcher.

## Picture and screens

- **One screen.** The DS's two screens become one picture. **F10** cycles the DS view (both screens side by side), 16:9
  and 21:9. **Shift+F10** picks other layouts: main + side, stacked, picture-in-picture or a second window.
- **Widescreen that shows more of the world.** Towns, ground maps and dungeons are drawn past the DS's screen edges
  (16:9, 21:9, up to 32:9): backgrounds, Pokémon, items, shadows and effects, not a stretched picture.
- **Layouts per scene.** Cutscenes that use both DS screens are shown on both; the rest use one screen.
- **Sharp at any size.** Software rendering (exactly as the DS) or OpenGL up to 16x the DS resolution; nearest, linear or
  sharp scaling; fullscreen (F11).
- **Smoother 3D.** The game's 30 fps 3D can be smoothed to 60 fps or to your display's rate.

## Native interface

The port draws the game's windows itself, at full resolution, instead of showing the DS's pictures. **F4** switches
back to the game's own pictures at any time.

- **Menus, dialogue, shops, the bag and move lists** redrawn with a pixel or smooth font, and clickable with the mouse.
  Five menu styles (Settings → Interface → *Menu style*) and a larger talk box (up to 150 %).
- **Dungeon HUD.** Team cards, the floor and a minimap at the left edge instead of the top screen's panels. Sizes are
  adjustable, and *Arrange dungeon HUD* lets you drag and resize them anywhere.
- **Dungeon menu.** The X menu opens in the middle with a **mission tracker** beside it; the map and team cards stay
  visible under menus.
- **Details beside lists.** The bag and shops show the highlighted item's description, category and prices; the IQ
  skill list and the moves list show the highlighted entry's details.
- **Move wheel.** Hold L in a dungeon to see the leader's moves around it.

## Less waiting

- **Speed-up** (Tab): 2x to 8x, or as fast as your PC goes.
- **Dungeon speed 1x-4x** (key D): walking, message pauses, the battle log, animations, floor cards and fades run faster
  with the music at normal speed.
- **Text speed 1x-4x or instant**, everywhere in the game.
- **Skip the logos and the intro** (both on by default).
- **Skip cutscenes already seen:** a scene you have watched before is fast-forwarded silently, stopping for any choice;
  Start lets you watch it.
- **Fewer pauses** (each a toggle): no dungeon tips, weather does not stop running, short camera pauses, fast Chimecho
  Assembly.
- **Appraise all boxes:** Xatu's menu gets an *Appraise all* entry.
- **Fast saving:** the save is written at once instead of over a few seconds.

## Controls

- **Full gamepad play**, with button names for Xbox, PlayStation and Nintendo controllers.
- **Rebind everything:** every DS button and every hotkey, on keyboard or gamepad, Shift combinations included.
- **The mouse as the stylus.**
- **Move shortcuts:** keys 1-4 use the leader's moves; on a gamepad, L + A/B/X/Y (optional).
- **Auto-explore** (key E): the leader explores the floor and picks up items on its own, and stops when an enemy shows up.
- **Controls overlay** (the key left of 1): which keys press which DS buttons.

## Gameplay options

Settings → Game → *Gameplay options*. These re-create community patches for the game as port settings; the ROM and the
save format are not changed.

- **Complete team control:** Start on the leader's turn plays every team member yourself.
- **Two players (co-op, early):** a second gamepad plays your partner in dungeons; turns take turns for now.
- **Turn indicator:** in a co-op or seamless dungeon with 2+ players, a note at the top centre says whose turn it is (`YOUR TURN`, `Waiting for Player 2 (NAME)`, `Free roam: walk freely`, `Moves resolving...`) with a chip per player (colour, number, done / choosing / waiting). Settings > Interface; on by default; picture only.
- **Hide partner while others are in town:** with other players on the same town map (co-op or seamless), your partner is not drawn, so you see only the players' Pokémon. On by default; it shows again when you are alone.
- **Exp. Share:** recruited Pokémon outside the team get 25, 50 or 100 % of the experience.
- **Push allies:** walking into a team member pushes it aside instead of swapping.
- **Choose your starter** and partner, including partners of the same type.
- **Exact move power and accuracy** in move descriptions.
- **Partners set off hidden traps**, **pitfalls drop you a floor** in towers, **no one-room Monster Houses**.
- **Item history.** Where each of your items came from is recorded in a file beside the save, and the save itself is
  unchanged. Nothing is sent anywhere unless you switch online features on.
- **Invasions (early, with online on).** *Let other teams invade*: another player's team may appear as enemies in a
  dungeon you have cleared before, at most once per visit; beat all of them for a reward (their own items cannot be
  taken, and they cannot be recruited). *Share my team* lets others meet yours. Both are off by default; switch sharing off (not
  just online features) to take your team back from the server.
- **No friend rescue.** A defeat never asks to send for a rescue, and the title menu has no "Friend Rescue". (Rescue
  jobs from the job board and Wonder Mail S are as before.)
- **Item history online (early).** Settings → Online, off by default. With a server address entered, your team name and item history
  are sent to that server after the game saves; "Delete my online data" removes them there. There is no public server;
  one can be run from `server/`.

## Playing together online

New and not yet tried over a real network. How to set it up, what is shared and how to delete the account:
[PLAYING.md](PLAYING.md) "Online play". It needs a `skypc-server` that somebody runs; there is no public one.

- **Online window** (start screen → *Settings* → *Online* tab → *Account, friends and games*, or F1 → *Online*): an account with a `Name#1234` tag made by the game (no
  e-mail or password), a recovery key, friends with status and invitations, a list of open games, preset titles and tags
  only (no chat), block and report (reports only mute).
- **Seamless** (default): everyone plays their own save, meets in town and votes to join a dungeon. **Story together**:
  one game from the host's save. Up to four players with the same SkyPC version and ROM.
- **End-to-end encrypted** game data through the server's relay; other players are not given your IP address, the server
  and relay see it.
- **Limits:** nobody joins a dungeon that is already running, and a player gone for more than about 30 seconds does not
  get their place in it back.

## Achievements

- **70 achievements** for the story, exploring, the team, legendary Pokemon and treasures, the post-game, a few funny
  ones and one you can only get through a game bug (F1 → Achievements; Settings → Interface →
  *Achievement pop-ups*). They follow your save: an older save unlocks what it has already done the first time you load it.
- **With RecompLauncher** they are Recomp Achievements: the launcher shows the unlock, keeps your profile, Beaten and
  Mastered, and counts unlocks made live on your own save as Ranked (cheats, story jumps and replays make a session
  Casual). Saves from older versions get what they have already earned when loaded. In a release build a cheat or
  debug jump pauses unlocking until the next start; development builds keep unlocking. Using Wonder Mail S turns
  achievements off for that save for good (in every build). The game always asks first, and you can say no.

## For testing and bug reports

- **Bug dumps:** F1 → *Bug dump* saves a screenshot, your description and a replayable checkpoint, so a problem can be
  looked at exactly as you saw it. The dump stays on your PC until you attach it to an issue.
- **Cheats** in dungeons: onto the stairs, team +5 levels, last floor.
- **Debug tools** (F1 → Debug): compare with the original rendering, switch each native part on or off.
