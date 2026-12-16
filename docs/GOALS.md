# SkyPC — goals for the finished game

The maintainer's goals for the finished port. Agents read it before planning work; items drive the roadmap in `HANDOFF.md`.
Mark priority as **P0** (must ship), **P1** (should), **P2** (nice), and tick `[x]` when done.

## Product (fixed)
- [ ] P0 One download per OS: Linux AppImage, Windows exe, macOS dmg. User starts it, picks their own EoS ROM, plays.
- [ ] P0 No game code or data in the download or the repo; everything is built/extracted from the user's ROM on their machine.
- [ ] P0 EU ROM first; US and JP after (SHA-1 checked).
- [ ] P0 Single-screen play at ALL times: one screen, no picture-in-picture inset, no second window. Useful top-screen content is rebuilt as in-game overlays.
- [ ] P0 Widescreen (16:9, 16:10, 21:9) with no stretched or cropped gameplay. When both DS screens show one continuous scene (ground mode, story art), the viewport is extended sideways to 16:9 or wider (more of the world, not bars).
- [ ] P0 Dungeon: the team stats (the top screen's info) are a custom overlay drawn by the port on the single screen.
- [ ] P0 Save compatibility with the original game's saves.

## Layout and visibility (define what you want)
- [ ] P1 Custom menu layouts that use the full screen (touch/bottom-screen content merged into the main view).
- [ ] P1 Dungeon: minimap / HUD placed at screen edges, resizable.
- [ ] P1 Dungeon overlays (team cards, map, floor) stay in the left 20% of the screen: cards top left, map bottom left, the left middle kept clear so the player can see (user, 2026-10-29). Done 2026-10-29; not yet resizable.
- [ ] P1 Larger / clearer text and menus option.
- [ ] P2 Per-menu layout presets; user-editable layouts.
- <your layout ideas here>
- [ ] P1 Talk boxes (rules below).
      2026-12-08 (user), talk boxes: **never hide more content than the DS's own text boxes did.** Stacked layouts: the talk box
      is always beside the screens, at most 80 % as wide as they are and at most 45 % of screens + box together. Non-stacked
      views: the new box and its frames (name tag, portrait) cover no more than the vanilla talk box did (bottom bound and
      slimmer is the idea; drafts first).
      2026-12-08 later (user), replaces the 80 % / 45 % widths: **first the game is as tall as it can be**; only then the text
      part gets room, at most 67 % of the game's width. The current box design stays (no drafts).
      2026-12-08 evening (user), final: **no bands above or below the game, stacked or not, ever**. Text goes beside stacked
      screens only where the window has room (the screens stay stacked; only the text falls back to its normal place).
      Game and side text are centred together. Work in pixel values.

## Quality of life
- [x] P1 F1 menu screenshot button and local bug dump with an overlay description form, screenshot and loadable replay checkpoint (2026-10-29).
- [ ] P1 Gamepad-only play (touch actions mapped to buttons/stick); keyboard rebinding; mouse as stylus.
- [ ] P1 Fast-forward, fast loading, fast save.
- [ ] P2 60+ fps interpolation, high-res rendering, texture smoothing.
- [ ] P2 Skip logos/intro.
- <your QoL ideas here>

## Modding
- [ ] P1 SkyTemple-edited ROMs (dungeons, text, sprites, moves) work unchanged.
- [ ] P2 Native hook API for code mods (before/replace/instead).
- <your mod ideas here>

## Gameplay changes (the "modified version")
- <what should be different from vanilla? balance, items, QoL, new content...>

## Online play
- [ ] P1 Reconnecting to a running dungeon, in co-op and seamless (owner, 2026-12-16): a viable reconnect also after a
  crash or restart; the AI holds the character meanwhile and the returning player takes the controls back.

## Non-goals
- Online/Wi-Fi (Nintendo WFC) unless wanted: <yes/no>
- Android/mobile: <yes/no>

## Notes / open questions
-
