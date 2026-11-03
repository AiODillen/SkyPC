# Native presentation implementation plan

Date: 2026-10-29. Source baseline: d74357b.
Status (2026-11-03): N0/N1 foundations implemented; N2 assets/journals/ownership support N3's common native windows.
H1 adjustable HUD and W0/W1/W2 supported native world slices are implemented. N3 coverage continues with later-story
cases deferred by the user. W3 integration is in progress; [replay gates, effect matrix and rollout restrictions](NATIVE_PRESENTATION_ROLLOUT.md).
Native menus/world remain opt-in. See EOS_STATUS for current evidence and remaining coverage.
Scope: (1) native game menus/dialogue, (2) adjustable HUD/map, (3) selective native background/sprite rendering.
This is the implementation handoff for subsequent agents. Execute one work packet at a time.

## 1. Direction

Keep the recompiled game authoritative for gameplay, menu results, dialogue progression and simulation time.
Replace presentation incrementally, retaining melonDS for ARM7, audio, hardware and unconverted graphics.
Use existing SDL3/OpenGL/RmlUi/FreeType. No new dependency is needed for the first milestones.
melonDS already runs as native host code; removing DS limits and improving presentation are the immediate benefits.
Performance gains must be measured.

First playable deliverable: one native Yes/No menu and one dialogue/portrait sequence with the original state machines
still running. Then cover common menus, finish adjustable dungeon overlays, and introduce native world passes behind flags.
Do not begin with a wholesale GPU or script-engine rewrite.

Product constraints from ../GOALS.md:
- One screen, with required secondary-screen information rebuilt as native UI.
- Preserve saves/gameplay, art proportions and unstretched/uncropped gameplay.
- Default dungeon overlays stay within the left 20%: cards top, map/floor bottom, middle clear.
- Use ROM-derived assets/text/fonts at runtime or existing redistributable resources. No game data in git.

This plan does not mark any proposed feature implemented. It defines rollout gates and original-renderer fallbacks.

## 2. Current source findings

| Area | Evidence | Consequence |
|---|---|---|
| Execution/render boundary | runtime/src/runtime.cpp: advance, end_frame, apply_video; game/src/video.cpp | ARM9 is recompiled; melonDS still supplies DS rendering and the final screen texture. |
| Hooks | game/config/eosEU/hooks.txt; cfie_hooks.cpp: find_hook; recompiler/src/program.cpp and emit.cpp | Only before/replace/instead exist. Every new hook needs config and find_hook registration. No after hook or exposed original-body trampoline. |
| Windows | game/src/team_overlay.cpp: read_main_windows; ../pmd-sky/include/window.h; ../ref/pmdsky-debug/headers/types/common/window.h | WINDOW_LIST EU 0x022A921C has 20 slots of 0xE0 bytes. Existing extraction supplies rectangles, not semantic UI. |
| Window contents | pmdsky-debug window_params | Header +0xC holds a guest contents pointer. Specialized contents have their own update function/state; use bounded guest reads, not host struct casts. |
| Window graphics | window backdrop +0x34, frame +0x74; Render3dElement64 | Windows include 3D drawing. Disabling one 2D background cannot reliably suppress them. Content/cursor ownership remains to trace. |
| Dialogue/text | pmdsky-debug dialogue_box/display; ../pmd-sky/src/main_02026268.c; PreprocessString/AnalyzeText/DrawChar | Expansion, reveal cursor and pages live in guest state. Hooking only DrawTextInWindow misses paths. Timing/control codes need runtime verification. |
| Portraits | game/src/portrait_table.*; ui/host.cpp | Runtime kaomado.kao decoding exists; API/cache currently exposes normal expression slot 0 by species only. |
| HUD layout | game/src/overlay_layout.*; tests/test_overlay_layout.cpp | Pure geometry with a broad resolution/aspect sweep exists; extend it. |
| HUD settings | Settings::hud_scale/hud_edges; main.cpp: team_update | Inherited controls feed the GPU HUD path, not native team/map geometry. Native sizing must explicitly reach overlay::Input. |
| Input | main.cpp: pump_events, after_events, update_input; ui/ui.cpp; ui/input.cpp | F1's any_document_visible/input_hold blocks guest input. Native game menus need a separate routing policy. |
| Replay | main.cpp report/input timelines; input_script.*; tests/bug_report.cmake | Final DS input is recorded. Unrecorded host menu actions would disappear on restore. |
| Ground | cfie_hooks.cpp: eos_ground_camera, draw_map_window; ../pmd-sky/include/ground_bg.h, src/ground_bg*.c | Loaded chunks/tiles/animation data are potential direct sources; current output still uses DS tilemaps. |
| Dungeon | cfie_hooks.cpp: draw_floor, grid/darkness replacements | Floor entries come from a guest tile resolver and go into a 64x32 ring buffer. Copying that buffer into a bigger texture alone cannot remove its coverage limit. |
| Sprites | AddWanFragmentToOam; current visibility hooks | Need descriptors before screen culling and OAM coordinate packing to remove DS sprite limits. |
| Composition | third_party/CMakeLists.txt: GPU2D_OpenGL/GPU3D/compositor patches | Priority, transparency, masks, scanline state, 3D effects and captures are intertwined; final output has flattened them. |

EU main-module candidates below exist by name in game/config/eosEU/functions.txt.
Reference descriptions/fields are discovery aids; uncertain semantics still require runtime validation.

| Candidate | EU address | Initial use |
|---|---|---|
| PreprocessString | 0x020225EC | Trace expansion; preserve original engine |
| DrawTextInWindow / DrawChar | 0x020264F8 / 0x02026A50 | Observe text/glyphs, preserving metrics/side effects |
| NewWindow / DeleteWindow | 0x020279B4 / 0x02028488 | Trace lifecycle and invalidate reused IDs |
| UpdateWindow / ClearWindow | 0x02027DE4 / 0x02027E4C | Candidate commit/reset boundaries |
| GetWindowContents | 0x02028630 | Contents ownership reference |
| CreateSimpleMenuInternal / UpdateSimpleMenu | 0x0202B578 / 0x0202B8BC | First menu adapter |
| CreateDialogueBox / UpdateDialogueBox | 0x0202F3A4 / 0x0202F77C | First dialogue adapter |
| ShowStringIdInDialogueBox / ShowStringInDialogueBox | 0x0202F4A8 / 0x0202F530 | Trace message setup |
| ShowPortraitInPortraitBox | 0x0202F984 | Portrait parameters |
| Render3dElement64 | 0x0201F270 | Trace window/content/effect draws |
| AddWanFragmentToOam | 0x0201B770 | Investigate pre-packed sprite descriptors |

Use EU addresses, not US comments in assembly. Overlay hooks additionally require module identity.

## 3. Shared architecture contracts

### Model and lifecycle

Proposed new modules: game/src/native_ui_model.*, native_ui_bridge.*.
Publish an owned immutable snapshot once per emulated frame at a documented boundary after guest updates.
All guest memory reads/calls stay on the game thread; no guest calls from RmlUi callbacks or background asset loaders.

Window keys contain session/scene epoch, screen, slot and allocation generation.
Contents/update pointers help classification but cannot replace generations: allocations can reuse addresses.
Invalidate on deletion, slot reuse, clear/rebuild, overlay unload, runtime detach and replay restart.
Observe both screens regardless of which DS screen the presenter currently displays.

Snapshots contain frame/key/kind, bounds/z-order, supported/fallback reason, copied text atoms and visible-page/reveal state,
menu row/result identities and enabled/page/selection state, portrait species/expression/flip, and render-ownership tokens.
Never publish borrowed guest strings, live guest pointers or Rml elements. Bound all reads; escape ROM text before RML.
The current team-name ASCII path is not a suitable localization decoder.
Start by observing verified fields, not copying guessed reference structs wholesale.

### Input and replay

Proposed modules: game/src/native_ui_input.*, ui/game_ui.*.
Use passive game visuals plus a dedicated input router, or explicitly add an appropriate document scope.
A native game menu must not become an F1-style modal that stops its own guest state machine receiving input.

Priority: application UI (F1/prelaunch/modal) -> active native game UI -> gameplay.
F1 suspends pending game-UI actions; closing it must not confirm a game menu.
Native clicks must not also become DS stylus touches on the world underneath.
Keyboard/gamepad retain normal game controls; arbitrate to avoid double navigation/confirmation.

Initially translate row clicks into bounded ordinary guest navigation/confirm inputs, checking target key, row identity,
enabled state, page and current guest selection each frame. Cancel stale actions rather than writing menu results directly.
Mouse hover can remain a local hint; committed selection follows the guest.
Resolve injected input before recorder.add/checkpoint_recorder_.add and runtime_->set_buttons, so the recorded final stream
replays without a DOM, mouse coordinates or the original viewport. Cancel pending host actions at checkpoint resume.
Any later direct semantic actions (e.g. text entry) require a versioned action log/report protocol and restore tests first.
Do not call arbitrary game routines or poke guest menu state from event callbacks.

### Render ownership, suppression and fallback

Register ownership per native window/pass. Suppress originals only when model, assets and native output are ready.
Do not erase screen rectangles from the final game texture or disable a whole BG/OAM/3D layer to hide one window.
Trace and associate backdrop, frame, text/content, portrait and cursor draws with each owned window.
Prefer render-only filtering downstream of guest updates, preserving callbacks, allocations, reveal logic and sounds.

A before hook cannot inspect a constructor's returned ID. Initially correlate completed windows at snapshot boundaries.
If an after hook is needed, add/test it in the recompiler. Calling ntr_call on the same hooked function from its replacement
re-enters that hook; it is not an original-body trampoline.

Use independent UI/HUD/world settings. Proposed modes: off (original), shadow (compare native while original remains visible),
supported (replace only verified objects). Serialize settings in report timelines.
Invalid state/assets, custom drawing, unknown controls/effects and unsupported renderer/context paths retain original output.
Transfer ownership at a frame boundary; fallback must not leave duplicate or missing graphics/input.
Screenshot/report capture must retain native game UI in the game picture; closing application documents must not destroy it.

### World composition

Proposed modules: game/src/native_world_model.*, native_world_bridge.*, native_world_renderer.*.
Descriptors need explicit world/camera/output coordinate spaces, signed positions, palette/asset generations and stable order.
Keep gameplay visibility separate from rendering visibility; do not widen AI/interaction distance to obtain drawing data.

Painting a native floor over the final melonDS screen would cover actors, shadows and effects.
Establish a replacement-layer input before DS priority/blend resolution, or export and recompose a complete supported set
of layers/metadata. Prefer the smaller replacement-layer interface first. Unsupported scenes retain the original compositor.
Preserve palette animation, priority/blend/masks, scanline changes, affine transforms, brightness/fades, display capture,
3D darkness/weather and interpolation. Native offscreen comparison precedes visible replacement.
Keep EoS-specific addresses/asset logic in game/src; expose only necessary generic GPU interfaces in runtime/melonDS patches.

## 4. Work packets

Each packet ends with a port-only commit, tests/evidence, EOS_STATUS/HANDOFF updates and a concise handoff stating supported
and fallback cases, reproducible commands and unresolved fields. Proposed filenames are not already-implemented APIs.

### N0 — Inventory and baseline traces: first, foundation owner

Trace window lifecycle/type/callers and draw ownership without suppression/custom input:
- title selection and one Yes/No prompt;
- dialogue with portrait, page wait and hero/partner-name substitution;
- dungeon root menu, item submenu and paginated list;
- ground dialogue and a supported ground menu.

Start with before hooks and bounded frame snapshots. Use fresh-game, Beach Cave and Crew Room fixtures.
Record actual classes, fields, encoding/control codes, reset/reveal boundaries and content/cursor draw producers.
Profile extraction, emulation, presentation and GPU costs separately.
Deliver docs/NATIVE_UI_INVENTORY.md with commands and a verified/unknown coverage matrix.
Gate: observer mode preserves visible output and repeatable RAM/clock hashes when it adds no guest-visible operations.
Do not assume the title uses the simple-menu class; choose the pilot from observed coverage.

### N1 — Snapshot, ownership and input foundation: after N0

Implement the contracts above. Freeze model/action interfaces before parallel frontend/HUD work.
Deliver a passive diagnostic view plus tests for reused IDs, nested/multiple windows, both-screen mapping,
stale clicks, disabled rows, F1 interception, held-input release and replay exclusion of real input.
Gate: game UI progresses and receives intended input; closing F1 does not select a row.
Keep integrations in main.cpp small and explicit.

### N2 — Text, portraits and selective suppression: after N1

Observe expanded text/glyph output and guest page/reveal state while leaving original output visible.
Verify DrawChar/AnalyzeText paths, reset/commit boundaries, accented text, names, colors, icons and waits.
First preserve original semantic pages/reveal timing. Never show an entire source string before the guest reveals it.
Native visual reflow must not advance guest pages or execute control codes again.
Enlarged text needs scrolling or another way to expose the entire current guest page before confirmation.
Changing semantic pagination is a separate, later state-machine change.

Implement a ROM-derived glyph/icon atlas for faithful output. Optional readability mode may use an existing licensed
scalable font after verified encoding-to-text mapping. Derive metrics from the verified font path, not ASCII lengths.
Unknown encodings/tokens fall back. Extend PortraitTable and texture keys with expression/flip while keeping team cards working.
Implement ownership-based graphics filtering only for verified pilot draw producers.
Gate: no duplicate text/frames/cursors; reveal, substitution, expression/flip and page waits match.
Unknown custom drawing causes the complete window to fall back.

### N3 — Native menu/dialogue vertical slice, then common classes: after N2

Deliver one observed Yes/No menu and one dialogue/portrait sequence, retaining guest logic/results/sounds.
Use responsive layouts, native focus/scroll/hints and N1's input router.
Then add observed classes in order: parent/root menus -> paginated lists -> advanced/item/options/summary windows.
Verify selected index vs returned result value, cancel sentinels, disabled rows, nested windows, dynamic labels
and partial menus that stay open after selection. Several reference result helpers are unverified: trace them.

Title/main-menu layout gets its own adapter once its class is known. Native controls may use the full window while
fixed background artwork stays proportional at 4:3; this does not invent missing artwork.
Naming, inventory details and custom script windows remain original until their adapter passes.
Gate: mouse and keyboard/gamepad reach the same result/story progression; original-only mode remains playable.
This packet's first deliverable is a playable slice, not every game menu converted.

### H1 — Adjustable native HUD/map: after N1, can overlap N2/N3

Extend overlay::Input/Layout and tests for persisted native card/text and map scales.
Preserve the left-20%/clear-middle rule, map crop/aspect, portrait proportions and icon alignment.
Clamp effective scale to fit narrow/short windows and make the setting's behavior understandable.
Wire native settings explicitly; do not expose inherited GPU HUD sliders as if they already resize native cards.

Use native window geometry for collision/occlusion; under_window currently only knows DS rectangles.
Active menus/dialogue take priority over HUD, while required team information remains available.
Use the verified guest blink phase for the leader icon instead of introducing another wall-clock animation.
Optional drag editing follows settings-based scaling: normalized anchors, reset, persisted bounds, no touch leakage.
Free placement outside the left column needs a product decision and is not this packet.

Gate: existing size/aspect sweep plus scale extremes, 1–4 cards and all map shapes; high DPI, desktop resize/fullscreen.
Native off restores original HUD/map/icon. Include low-HP/starvation states and portrait-window overlap.

### W0 — Native world shadow renderer and compositor contract: after N1

Implemented 2026-11-02 for the EU 4:3 dungeon-floor pilot: [API, compositor contract, comparisons and measurements](NATIVE_WORLD_FOUNDATION.md).

Deliver offscreen targets, asset/palette generation tracking, GL-state restoration and layer comparison tooling.
Capture one static 4:3 dungeon floor while original output remains visible.
Measure extraction/upload/drawing and memory separately; cache by content/generation rather than guest pointer alone.
Choose/document the precise compositor layer-substitution API and effect coverage.
Gate: isolated floor tile/color/scroll comparison passes and original visible output is unchanged in shadow mode.
Full-window diffs alone cannot distinguish target-layer errors from unrelated animation.
Visible substitution also depends on N2's ownership/filtering contract.

### W1 — Native dungeon floor/grid, then ground backgrounds: after W0 and N2

Supported pilot delivered 2026-11-02: [contract, coverage and gates](NATIVE_WORLD_FLOORS.md). Unknown cases retain the original; grid visibility is observed only where the game evaluated it. Full floor/loaded chunk maps are owned independently of the hardware ring.

Dungeon first: generate viewport-independent tile descriptors from dungeon map data and the verified tile resolver.
Include walls/floor/traps, out-of-bounds tiles, grid, exploration visibility and palette changes.
Invoke required guest helpers only at an existing safe guest rendering callback, never from host presentation.
Distinguish passive observation from extra helper calls that change state/timing.
Do not treat ring-buffer VRAM as the complete map source.

Ground next: snapshot loaded chunk maps/tiles/palette animation through ground hooks.
Preserve per-layer cameras, independent engine/layer identity, wrapping, map edges and picture-strip exclusions.
Keep baseline framing; extend aspect limits only for verified native scenes.
A wider camera must not expose unexplored dungeon information or change gameplay visibility/AI.

Gate: stairs/floor changes, scrolling/edges/grid/darkness and ground fades/animated backgrounds;
sprites/effects remain correctly above the floor; no side gaps or neighboring picture strips.
Old width caps remain for fallback scenes. Do not remove them globally.

### W2 — Native sprites before OAM constraints: shadow after W0; visible after N2

Trace AddWanFragmentToOam/callers to find coordinates before screen culling and 9-bit packing.
Capture fragment assembly, world/camera positions, anchors, priority, flip/affine transform, palette, blend and frame.
Use game-selected animation/asset state; never independently advance gameplay animation on wall-clock time.
Own complete actor groups, not a partial mixture of original and native fragments.
Decode ROM WAN data only as required, at runtime, with bounds/decompression/palette checks.

Gate: walking/turning/attacks, multi-fragment actors, ordering behind walls, shadows/status icons,
transparent/affine sprites, transitions and both wide edges beyond the original coordinate limit.
Unknown modes revert the group or whole scene according to the composition contract.
Do not expand simulation distances just to obtain render descriptors.

### W3 — Effects, replay and rollout: after N3/H1/W1/W2

In progress: [integration gate and coverage matrix](NATIVE_PRESENTATION_ROLLOUT.md). Integration checks can proceed
with the implemented common N3 classes; enabling defaults still requires the coverage gate below.

Verify mixed native/DS weather, darkness, fades, masks, display captures and interpolated presentation.
Missing fixtures remain explicit unsupported cases.
Enable supported-only UI by default after its coverage matrix passes; roll out world rendering independently by scene.
Remove an old workaround only after every protected case has an accepted replacement.

Gate: native-UI input reports capture and restore in a fresh process to their own RAM/clock hash;
repeat at different sizes/refresh rates, with read-only saves/settings. Do not weaken verification.
Document remaining fallback/title/menu/effect restrictions in F1 help and handoff.

## 5. Dependency and agent ownership

~~~mermaid
flowchart TD
    N0[Baseline inventory] --> N1[Snapshots and input contracts]
    N1 --> N2[Text portraits and ownership]
    N2 --> N3[Native menus and dialogue]
    N1 --> H1[Adjustable HUD and map]
    N1 --> W0[World shadow renderer]
    N2 --> W1[Visible floor/background substitution]
    W0 --> W1
    W0 --> W2[Native sprite descriptors]
    N2 --> W2
    N3 --> W3[Integration and rollout]
    H1 --> W3
    W1 --> W3
    W2 --> W3
~~~

One integration owner controls main.cpp, shared settings/models, hooks.txt and find_hook.
Other agents own their new modules and submit narrow integration changes through that owner.
Serialize edits to third_party/CMakeLists.txt with suppression/compositor work.
Do not assign several agents simultaneous edits to main.cpp/cfie_hooks.cpp.
This table splits future tasks; no parallel implementation was launched in this planning session.

## 6. Verification and commands

Follow the skypc-port skill and docs/TESTING.md. Keep companion .wfc profiles with saves.
Use isolated data folders/read-only saves. Traces, extracted assets, screenshots and checkpoints stay git-ignored or /tmp.
Every visual/input implementation needs inspected gameplay screenshots, not just compilation.
Baseline example, from port/ (use a new label for each run):

~~~sh
rom="../Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds"
label=/tmp/skypc-native-ui-baseline
mkdir -p "$label"
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy build/game/skypc "$rom" \
  --no-settings --data-dir "$label/data" \
  --save-file scenarios/eos-beach-cave/start/game.sav --read-only-save \
  --input-script tests/eos_resume_smoke.txt --unpaced --scale 1 \
  --window-size 1280x720 --exit-after-frames 9001 \
  --shots "$label/shots" 4800 9000 600 \
  --perf-log "$label/perf.csv" --frame-hash "$label/hashes.txt"
~~~

Use eos_new_game_smoke.txt for early text/menu behavior; eos_opening_smoke.txt for questionnaire/story, including stylus
and naming confirmations; the Crew Room save for ground menus. Add specific scripts/fixtures for uncovered classes.
Offscreen supports exact startup sizes; desktop captures are required for live-resize visuals (offscreen can clip its old buffer).
Fast-GPU UI scripts need wall-clock waits for transitions and sufficient frame limits; --no-skip-logos enables early-boot UI.

Meaningful implementation tests:
- Bounded snapshots, window generations/lifecycle and fallback with synthetic guest-memory fixtures.
- Encoding/tokens/control codes, text metrics and portrait expression/flip caches without ROM text/assets committed.
- Input arbitration, disabled/nested/paged menus, stale clicks, no world touch leakage and final input-stream replay.
- Pure geometry at 640x360, 1280x720, 1920x1080, 1920x1200, 2560x1080, 3840x2160, 5120x1440;
  portrait/square/short windows, high DPI and up to 200% UI scale.
- Isolated layer comparisons, blend/priority/palette/affine cases and cache/context invalidation.
- Real bug reports captured via native menu actions, extracted and restored by tests/bug_report.cmake.

Run relevant tests per packet; full suite before rollout:
~~~sh
cmake --build build -j12
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --test-dir build --output-on-failure
python3 tools/check_no_game_data.py --staged
~~~

Observer/input-only changes should preserve behavior/hashes for identical effective inputs.
Do not demand byte-identical RAM/clock across intentional guest drawing replacements: skipped draws or extra guest helpers
can change buffers and cycle accounting. Document expected differences; compare game/menu outcomes and same-build repeatability.
Every report must still replay to its own captured RAM/clock hash.
Performance comparisons need identical scene, ROM, input, resolution and pacing; report distributions/spikes and memory,
not just average FPS. Fewer emulated graphics operations do not prove an overall speedup.

## 7. Unknowns to resolve before implementation commits advance

1. Actual classes for title, dungeon root, inventory and custom script windows.
2. EU text encoding/control codes, reveal/page state and resets.
3. Content/cursor/portrait draw ownership and a selective suppression point.
4. Result/cancel sentinels, partial-menu behavior and navigation rules.
5. Compositor layer API and masks/3D/capture/scanline coverage.
6. Sprite descriptors before culling/packing and fallback boundaries.
7. Fixtures for later towns, weather/dark floors and unusual sprite effects.

N0 completed: inventory and observer tooling are in NATIVE_UI_INVENTORY.md. Verified pilot: partner-confirmation
SimpleMenu at frames 19548–19701. N1 now supplies snapshots/lifecycle/input; proceed to N2 with the documented fallback gates.
Do not start by hard-coding menu labels/coordinates or writing guest result fields.

## 8. Next-agent brief (N2)

Read repository AGENTS.md, skypc-port, HANDOFF/EOS_STATUS, ../GOALS.md, this plan, NATIVE_UI_INVENTORY.md and
NATIVE_UI_FOUNDATION.md. N0/N1 are complete. N2 now has owned portraits, completed glyph journals, font masks, indexed assets
and actual VRAM commits (NATIVE_UI_ASSETS.md, NATIVE_UI_TEXT.md, NATIVE_UI_TRANSFER.md). Continue N2 with complete selective
draw ownership, visibility and palette/composition: bind window keys through the copied descriptor queue and cursor producers.
Keep pending CPU text separate from the immutable transferred raster; current VRAM bytes alone do not establish visibility.
Use the N1 model and router; do not replace ordinary final-input recording with guest result writes.
Keep original graphics visible until all owned frame/content/cursor/portrait producers and assets are verified.
Frame descriptors are copied to a compact queue, not submitted by original slot pointers. Unknown/custom drawing
must fall back as a complete window. N1 diagnostic mode is not the final native visual adapter (that is N3).
Preserve emulated waits, semantic pagination, scene composition and gameplay. Validate text/asset bounds, fallback,
no duplicate/missing graphics, screenshots and same-build replay. Update status/handoff and commit in port/.
