# Cutscene layout page

A private claude.ai page that shows every two-screen scene with a 16:9 preview of the single-screen window, so the owner can
pick which screen each one shows (`show=`) and what happens to the other screen's windows (`other=`). The picks become rows
of `game/src/scene_layouts.txt`.

- **The page:** https://claude.ai/artifact/QVKJYYodPjcdXH8wKi5SRo (pinned in the owner's claude.ai sidebar; private: it holds
  game screenshots, never share it). Picks live in its database: `choices/<scene>` (`show`, `other`, `note`) and
  `settings/seam` (`style`: the stacked seam, haze by default). They survive republishing.
- **Not in git:** the screenshots and the survey output (game pictures). They are made again from the ROM with the steps below,
  into `$SCENE_PAGE_WORK` (default `../work/survey`).

## Apply the picks (after the owner has changed some)

Ask Claude in a session that has the Artifact tools: read the page's `choices` collection to a folder (ArtifactData `list`,
`collection: choices`, `out_dir`), then

```sh
python3 tools/scene_page/apply_picks.py ../work/survey/page/scenes.json <out_dir>/choices --dry-run   # see what changes
python3 tools/scene_page/apply_picks.py ../work/survey/page/scenes.json <out_dir>/choices
./dev port build    # the table is built in
```

A pick equal to the table is skipped; a scene's own `script=` row is edited in place; a scene under a shared row
(`map=12`, `ovl=1`, ...) or none gets its own row before the shared one (first match wins) or at the end.
Then rebuild the page data (below) and republish, so "Today" on the page shows the new rows.

## Make the page again (new scenes, new table)

```sh
W=../work/survey; mkdir -p $W/bin && cp build/game/skypc build/game/libcfie_game.so $W/bin/   # a frozen binary: builds may run meanwhile
./dev x sh -c 'xargs -P 8 -L 1 tools/scene_page/run_one.sh < tools/scene_page/jobs.txt'          # 28 runs, ~30 min at -P 8
python3 tools/scene_page/build_page_data.py $W/page          # scenes.json + img/NNN.png (the most detailed frame of each scene)
cp tools/scene_page/index.html $W/page/                      # seam/*.png: crops of EOS_SEAM=crossfade|mix|haze renders
```

Publish `$W/page/index.html` to the URL above with its files (`scenes.json`, `img/*.png`, `seam/*.png`) and
`capabilities: {db: {}}`; publishing to the same URL keeps the picks. `jobs.txt` lists the runs: the opening, Beach Cave clear,
Crew Room and the first story routine of M02-M26 (`game/src/story_points.txt`); add routines there to cover more scenes. A scene that changes maps is one entry per map (`<id>_map<N>`, written as
`script=NAME map=N`).
The survey runs with `debug.show_original`, which turns the table off, so `build_page_data.py` matches the rows itself from the
traced chapter/map/enter/ovl/script (keep it in step with `game/src/scene_layout.cpp` if the row fields change).
