# Native UI inventory (N0)

EU ROM, 2026-10-29. Observer only: original presentation and input remain authoritative.
This document separates runtime observations, source facts and open questions. No native UI replacement is enabled.
The implemented N1 model/input foundation is documented in [NATIVE_UI_FOUNDATION.md](NATIVE_UI_FOUNDATION.md).

## Reproducing the probes

Build with `cmake --build build -j12`. `EOS_UI_TRACE=/tmp/label/ui.trace` enables bounded passive probes;
without the variable, the hooks and frame observer return without guest reads or trace writes.
Use an existing output directory. Trace files contain ROM-derived strings/bytes and must stay outside git.

From `port/`:

```sh
label=/tmp/skypc-ui-dungeon
mkdir -p "$label"
EOS_UI_TRACE="$label/ui.trace" SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy LP_NUM_THREADS=2 \
  build/game/skypc "../Pokemon Mystery Dungeon - Explorers of Sky (Europe) (En,Fr,De,Es,It).nds" \
  --no-settings --data-dir "$label/data" \
  --save-file scenarios/eos-beach-cave/start/game.sav --read-only-save \
  --input-script tests/eos_ui_dungeon_inventory.txt --unpaced --scale 1 \
  --window-size 1280x720 --exit-after-frames 11201 \
  --shots "$label/shots" 5400 11000 400 --perf-log "$label/perf.csv"
python3 tools/native_ui_trace.py "$label/ui.trace" > "$label/summary.json"
```

Use `tests/eos_ui_ground_inventory.txt`, `scenarios/eos-guild/start/game.sav`, 10001 frames for Crew Room. For a nonempty dungeon bag, use `tests/eos_ui_dungeon_items.txt` with
`scenarios/eos-drenched-bluff/start/game.sav` (8001 frames). Beach Cave's initial bag is empty.
Use `tests/eos_opening_smoke.txt`, a nonexistent save, 64001 frames for fresh title/quiz/naming/story/dungeon.
The complete opening inventory uses the software renderer at 640x480 (4:3). OpenGL traces and menu fixtures
use 640x360 and `--set-at-frame 1 graphics.display_rate=false` to avoid intermediate presentations.
`LP_NUM_THREADS=2` bounds llvmpipe workers in offscreen tests. These are compatibility traces, not hardware GPU benchmarks. Those settings are isolated by `--no-settings`. Startup size is fixed; no live resize is tested.
For repeatable comparisons use identical ROM/save/profile/settings/input/resolution, and the same display-rate policy.

Trace records:

- `E frame name r0 r1 r2 r3 lr=... cycles=...`: function entry before the original body. Register words are hex;
  cycles are decimal. At most 4096 events per emulated frame; `F` explicitly counts dropped events.
- `W frame slot valid=... update=... contents=... screen=... rect=x,y,w,h`: contents-pointer transition,
  including disappearance. Rectangles are in eight-pixel units. This is not an allocation-generation API.
- `C frame slot +offset value`: changed 32-bit words relative to contents. The observer copies only the first
  word for unknown callbacks; known menu layouts copy at most 436 bytes, inventory (overlay 10 checked) copies 420,
  portrait copies its first 48 bytes, dialogue copies the 436-byte prefix plus bounded text.
- `T frame slot hexbytes`: changed dialogue string buffer, capped at 1024 bytes, stopped at NUL. This is raw guest
  storage, **not** a visible text model: freshly allocated dialogue storage can contain uninitialized bytes before setup.
- `F frame events=N dropped=N extract_write_us=N`: frame-boundary extraction and buffered file-write time.
  Event append overhead belongs to emulation time; disk flushing at close is outside this measurement.

Events cover the guest interval ending at the numbered frame. Snapshots run at `show_frame`, before host input sampling
for the next guest frame, before presentation and the final-frame exit check. Reads use Runtime::peek*, bounded to main
RAM [0x02000000,0x02400000); no guest helper calls, writes, callbacks, asset loads or control-code execution occur.
Both screen IDs are scanned regardless of presenter visibility. Screen ID 0/1 denotes main/sub engines; physical display
placement also depends on the game's screen swap and the port's layout.
The trace is process-scoped; restart the process for each independent fixture. Raw C/T records are discovery evidence,
not a stable snapshot interface. Exact type allocation sizes remain reference-derived facts.

## Runtime classes and coverage

| Case | Runtime evidence | Verified class / remaining scope |
|---|---|---|
| Fresh title selection / resume selection | `story/shots/frame_003600.png`, frame 3503 fresh / 3491 resume | Parent menu, UpdateParentMenu 0x0202AEF0; help uses dialogue 0x0202F77C; sub-engine controls chart 0x02030204. No simple-menu adapter assumption. |
| Partner Yes/No pilot | `pilot/yes-no.png`, `story-software/ui.trace`, frames **19548–19701** | **SimpleMenu 0x0202B8BC**; preceding partner list is AdvancedMenu 0x0202C058. Name confirmation at 45087–45263 also uses SimpleMenu, with TextBox rather than a dialogue prompt. |
| Dungeon item actions | `items/shots/frame_007000.png`, Drenched Bluff | ov10 InventoryMenu 0x022BD7B4 + description TextBox + nested ParentMenu; item action list differs from ground actions. |
| Ground dialogue and substituted names | `story-software/shots/frame_039600.png`, trace frame 45277 | Dialogue + PortraitBox; partner and chosen hero names appear already expanded in copied text, with formatting tokens retained. |
| Two-choice load confirmation | Resume traces, frames 3804–4202 | Parent menu + static TextBox 0x0202FD50; neither the choice result value nor cancel sentinel is inferred from row index. |
| Questionnaire reveal / waits | `story/ui.trace`, frames 3898–20075 | Dialogue 0x0202F77C; portraits 0x0202FA00 appear at 18802. Runtime English glyph path includes byte 0xE9. Other languages are untested. |
| Dungeon root / move actions | `dungeon-final/shots/frame_005800.png`, `frame_007000.png` | Parent menu, with static text/help windows. Disabled rows remain original. |
| Paginated move list | `dungeon-final/shots/frame_006600.png`, `frame_007800.png` | AdvancedTextBox 0x02030DDC + dialogue help. Contents +0xCC changes 0 -> 1 on Right at 7800, then 1 -> 0 on Left at 8200. |
| Empty dungeon Items | `dungeon-final/ui.trace`, frame 9204 | Dialogue, not an inventory list. A native adapter must preserve this branch. |
| Ground root / inventory | `ground-final/shots/frame_006200.png`, `frame_006600.png` | Root ParentMenu, area name 0x02030080, ov11 team info 0x022FF944; inventory is **ov10 UpdateInventoryMenu 0x022BD7B4**, with text description and nested ParentMenu actions. |

Coverage of later towns, shops, scroll boxes, large inventories and unusual/custom script windows remains unknown.
Do not widen supported coverage from matching callback addresses alone: overlays share address space.

## Text and state findings

The already expanded dialogue buffer is at contents +0x128 (1024-byte allocation). Contents +0x94 points to its start,
+0x98 tracks parsing/reveal, and +0x4 is the outer state. Those pointer relationships and resets are runtime observed.
At the first allocation the buffer and cursor words can be stale garbage for a frame; classification alone is insufficient.

Observed token families include `[CS:...]`, `[CR]`, `[K]`, `[P]`, `[W:n]`, `[C]`, `[R]`, `[CN]`, `[STS]`, `[STE]`,
and `[M:...]`. These are observed syntax, not a complete decoder or execution specification. Store them as atoms with
unknown-token fallback. Preprocessing does not remove every presentation command. Preserve guest execution of them.

A concrete timed-wait trace: at frame 12820, contents +0x98 reaches the next byte after `[W:45]` and +0x90 becomes 1;
no cursor advance until frame **12865** (45 emulated frames), when +0x90 becomes 0. Further waits pause at
12889–12949 (60) and 12970–13060 (90). Thus +0x90 is **not proof that the complete message is displayed**:
it also marks intermediate waits. At 13272 a new message resets the cursor into the same string allocation.
A page-wait example: the first `[P]` in the multi-page message begun at 17542 stalls the cursor at frame **17736**.
The script presses A at 17900; parsing resumes at **17921**, after the guest transition. Preserve that transition
rather than immediately redrawing/reflowing the next semantic page on the host.
The full source buffer can contain later pages before they are revealed. A native display must follow the guest's
committed glyphs/page boundaries, not show the entire T record or treat the cursor as a plain Unicode character index.

DrawChar events carry window ID, x/y and glyph code in r0–r3; the observed common caller is EU 0x02026340
(in the AnalyzeText path). Color is a stack argument and is not captured by the four-register probe.
Control tokens, positioning, icons, color and glyph metrics need the N2 observer/atlas work before faithful rendering.

Portraits are classified by the **window header callback**, not the first contents word: the latter is a window ID
for PortraitBox. Render parameters at contents +8 and buffered input parameters at +0x18 are distinct. At frame 38374,
render +0x14 is 0x00010001 while buffer +0x24 is 0x00000001: decoded/hardware flip state need not equal the request.
At 45277 the low word identifies the same game monster while the emotion byte changes from 0 to 4. Keep game IDs,
expression, layout and resolved flip state; do not use a species-only portrait cache. This verifies the fields' activity,
not complete expression/asset decoding. Other expressions and missing/flipped asset cases still need N2 coverage.

Reference-only menu fields: input context begins at contents +4; selection on current page +0xC0, page count +0xD0,
current page +0xCC. The paginated move fixture verifies +0xCC in that class; other classes and all result semantics need
their own checks. Parent menu constructor/source (`main_0202A690.c`, `main_0202AB40.c`) allocates 0x1B4 bytes,
keeps copied 0x104-byte label/value rows at +0x198, state at +0x19C, and retrieves the row's stored result value rather
than returning the index. Cancel may select the terminator row; do not hard-code a universal cancel result.

## Source facts and ownership boundary

All addresses below are EU; US assembly labels are not addresses for this ROM.

- WINDOW_LIST = 0x022A921C, 20 slots x 0xE0. Header callback +0, contents pointer +0xC,
  pixel buffer +0x14, transfer source +0x24, frame/backdrop descriptors +0x34/+0x74,
  active state +0xB6, cursor trailer +0xBC. See `../pmd-sky/include/window.h` and pmdsky-debug's window layout.
- NewWindow 0x020279B4 initializes the first free slot; before hooks cannot see its returned slot.
  DeleteWindow 0x02028488 frees the pixel buffer. An alternate deletion path (`sub_0202822C`) also exists;
  N1 must account for it, whole-list resets and runtime/overlay/session changes.
- UpdateWindow 0x02027DE4 schedules pixel-buffer VRAM transfer; ClearWindow 0x02027E4C only clears the buffer.
  Neither name establishes a semantic text/page commit boundary.
- In EU `sub_02028A64` at 0x02028D58, instructions 0x02028E64–0x02028EB4 copy the two descriptors from
  window +0x34/+0x74 to a compact queue at **0x022A881C**, stride **0x80 per queued pair**. This is draw order,
  not slot order. `sub_02028E40` at 0x02029134 submits each pair through 0x0201F33C; observed Render3dElement64
  return addresses are 0x02029154/0x0202915C. By Render3dElement64, the original window pointer is gone.
  N1/N2 need ownership propagation at the copy, or a render-only replacement of this producer with tested side effects.
- The same window traversal prepares cursor state via EU 0x02029D5C / 0x02029E00 (US names
  sub_02029A68/sub_02029B0C). This is separate from frame/backdrop submission. Portrait/text/cursor coverage must be
  complete before suppression; filtering only Render3dElement64 cannot establish complete window ownership.
- DrawChar 0x02026A50 writes glyph pixels into a window buffer; DrawTextInWindow 0x020264F8 is one entry path.
  EU character translation includes extended characters and font-mode-dependent remapping (US source
  `asm/main_0202676C.s`, sub_02026C68). Observing English byte values does not establish a Unicode decoder.

## Validation and costs

Final observer gate (`/tmp/skypc-n0/gate/{off,on}`): identical read-only Beach Cave resume input, settings and
640x360 OpenGL output, display-rate interpolation disabled, `display.team_overlay=false` in **both** runs.
Both exit 0 at frame 9001. All **9000 logged RAM/clock and picture hashes match byte for byte**; frame 5400 and
9000 PNGs are byte-identical (SHA-256 58569cb38c26586dc94ba8f6473e9992a1c5483edbf9050eaf84b5f1b91af573).
The gate preserves original guest HUD/map drawing. User-default native HUD visual runs are verified separately above.

The pre-change binary vs the first observer also matched all 8253 available RAM/clock rows. Its full-picture hashes
were not always identical: the native minimap leader currently blinks on host wall time (`ui/overlay.cpp`). At frame
5400, image comparison confined the difference to a 6x6 marker at (129,664); the world crop was identical. That is why
the controlled exact-picture gate disables the native HUD for both runs. H1 already calls for using the guest blink phase.

Completed trace runs (all exit 0, **zero dropped events**): OpenGL Beach Cave menu/page fixture 11201 frames,
OpenGL Crew Room 10001, OpenGL Drenched Bluff item actions 8001, software fresh opening 64001. No game data is committed;
local evidence is under `/tmp/skypc-n0/` and the existing ignored cartridge fixtures. The original Beach Cave and Crew Room
save SHA-256 values still match HANDOFF/TESTING. These tests do not certify later areas or US/JP.

Representative costs (milliseconds, frames >=4800, p50 / p95 / p99 / maximum):

| Run / work | Emulation | Presentation | GL elapsed query |
|---|---|---|---|
| Beach Cave menus, OpenGL | 7.952 / 10.882 / 12.286 / 174.281 | 5.056 / 6.810 / 7.717 / 40.860 | 5.452 / 7.241 / 8.089 / 9.778 |
| Fresh opening, software DS renderer | 3.068 / 4.576 / 5.886 / 27.915 | 3.999 / 6.431 / 8.620 / 271.976 | 5.306 / 7.983 / 10.486 / 272.770 |

Frame extraction plus trace writes (microseconds, whole run p50 / p95 / p99 / maximum): Beach Cave 5 / 32 / 48 / 607;
Crew Room 1 / 9 / 36 / 953; Drenched Bluff items 2 / 17 / 38 / 152; software opening 5 / 26 / 40 / 168.
`perf.csv` separates emulation, presentation and GL timings; the GL query measures the presenter even with software
DS rendering. These offscreen runs use **llvmpipe**, and some ran concurrently: do not interpret the numbers or the
off/on timing difference as a hardware GPU benchmark or observer speedup. Event append overhead is included in
emulation, not isolated. No native rendering performance claim is justified by N0.

## N1 decisions and unresolved gates

The smallest verified pilot is the **partner-confirmation SimpleMenu at 19548–19701**, using the accompanying
DialogueBox/PortraitBox as the following vertical slice. Replay `tests/eos_opening_smoke.txt` with a fresh read-only
save and stop at 19601; add `--screenshot-at-frame 19560 /tmp/pilot.png` for the prompt. This avoids treating the
multi-window title/root menu or custom name keyboard as the first adapter. The targeted 19601-frame software
run exited 0; `/tmp/skypc-n0/pilot/yes-no.png` at 19560 was inspected.

Use an owned snapshot captured after guest updates, with session/engine/slot/generation identity. Frame diffs alone
cannot detect delete-and-reallocate to the same contents pointer between snapshots. Preserve lifecycle events as well.
Do not freeze title and common Yes/No menus around a single simple-menu adapter.
Keep raw string storage separate from guest-visible glyph/reveal state; reject uninitialized/unsupported states.

The draw queue needs explicit provenance. Continue observing first; no screen-rectangle erase, whole-layer disable,
or recursive `ntr_call` to a hooked replacement. Keep unknown classes/custom drawing in the original renderer.
Result/cancel values, disabled rows, partial menus, accent/icon decoding, portrait expressions/flips and unsupported
control codes remain fallback cases until a targeted trace/test verifies each one.
