# N2 copied draw and cursor provenance

`Window::draw` is bounded, owned observation evidence. It does not authorize suppression or establish full visibility.
All guest bodies and ordinary input remain active. `EOS_UI_DRAW_TRACE=/tmp/draw.trace` enables collection without the
native diagnostics overlay; the diagnostics flag also collects snapshots. No game descriptor bytes belong in git.

## Copied window queue

EU `02028D58` compacts main-engine window descriptors into `022A881C`: 20 pairs, 128 bytes each. Queue indices differ
from window slots. At **02028EB4**, the inline copy has completed: R6 identifies the original window, R1 is the next pair
count. Exact source/destination comparison binds the copied bytes to the live session/scene/allocation generation key.
Queue builds/reset invalidate tags; duplicate ownership fails closed until the next build. Queue pointers are not used as ownership identities.

`Render3dElement64` (`0201F270`) accepts ownership only at the queue consumer returns **02029154/0202915C**, with exact
pair/part alignment, current identity and matching copied 64-byte payload. Per-window passes retain queue index, part,
build serial and owned descriptor bytes (maximum 64 per frame). These are backdrop (type 2) and border (type 6) passes.
**Text is a separate BG tile-map path**, not part of either descriptor. EU **02028758** (`sub_02028464` in the US decomp)
and **02028AD4** (`sub_020287E0`) are the producer/ordering sites; **02028758 is now observed** (after hook `eos_ui_text_map_completed`, `Window::text_map`/`text_map_current`),
which proves the original draws that window's text from the BG map, not that the map is displayed. VRAM commits alone do not prove
that the corresponding text map is currently displayed.

## Cursor to hardware OAM

Cursor **02029E00**, SwitchAnimation **0201CFF8** and DisplayAnimation **0201C660** use bounded scopes keyed by the host
NitroSDK/cooperative task fiber and CPU mode. An unknown nested producer masks its ancestor. Return/caller/animation
checks prevent attributing unrelated actors to the active cursor. The 40-byte completed cursor context is copied.

The pilot cursor uses **OAM**, not the 3D texture path. AddWanFragmentToOam **0201B770** scopes the producer; successful
logical appends are observed at **0200B75C** after the three attributes and count have been written. Unknown appends
clear ownership too. `GroupOamObjs` **0200B57C** clears grouped tags and the completed copy at **0200B608** propagates
matching six-byte attributes from logical indices to their actual reordered destinations. Memcpy32 return **0200B670**
validates `CopyAttributesToOam`'s info/source/destination/full length and tags actual hardware attributes. Frame capture
checks hardware bytes again. Physical indices 0–127 are engine A and 128–255 engine B; auxiliary copies can overlap
these regions and overwrite ownership. Published `OamPass` values contain only physical indices and six owned bytes.

These attributes establish a submitted cursor slot, not its decoded OBJ tile/palette pixels or its final composition.
Pass vectors describe accepted submissions this frame, not visibility: the move list at frame 7800 has no accepted root
passes in that snapshot but remains visible. Never interpret an empty vector as permission to omit a window.
A zero high-level call count does not revoke still-resident matching hardware evidence. A successful WAN call may
append nothing when full; only the completed append/group/hardware chain establishes a slot.

The alternative texture route is observed too: allocator **01FF8C78** revokes reused tags, completed enqueue at
**01FF8CD8** binds copied 40-byte GPU payloads to the validated animation owner, and **01FF8A10** checks actual draw
payload/address/current identity. A queue tag alone is not a rendered cursor. No live texture-route cursor was seen in
the opening/pilot or dungeon menu fixtures; retain fallback for unverified routes.

## Recompiler and bounds

The new `point` hook executes on reaching an **existing decoded instruction**, before its ARM condition is evaluated.
It never creates/splits a function or changes cycle accounting. Unknown, duplicate and ambiguous sites are errors.
Constant propagation is cleared across calls. Executed generated-C tests cover taken/not-taken conditions, nested calls,
entry/return argument integrity and unchanged discovery. Existing `after` hooks supply copied entry registers.

Host execution-context identity is a runtime helper, without changing the generated-module ABI. Scopes cap depth at 16
and live contexts at 128; empty contexts are reclaimed. OAM trackers cap eight producer batches, 128 objects per batch
and 256 hardware slots; exhaustion drops evidence. Main RAM/DTCM reads and copied descriptors are bounded. Scene/session/
slot generation changes revoke association; snapshots own all bytes and remain independent of guest storage.

## Trace and checks

W records identify a window and counts; R copied passes, S cursor contexts, T actually rendered texture payloads and O
hardware OAM attributes. `tools/native_ui_draws.py` decodes metadata and validates frame counts without printing payloads:

```sh
python3 tools/native_ui_draws.py /tmp/draw.trace --frame 19560
python3 tools/native_ui_draws.py /tmp/draw.trace
ctest --test-dir build -R 'after_hook|native_ui|stack_context' --output-on-failure
```

Use `tests/eos_opening_smoke.txt` fresh for 19801 frames (pilot Yes/No at 19560), and the Beach Cave save with
`tests/eos_ui_dungeon_inventory.txt` for 11201 frames (moves at 6600/7800). Use `--renderer software` for 640x480
single-screen evidence. The 9001-frame OpenGL N0 gate uses 640x360, **--scale 1**, `tests/eos_resume_smoke.txt`, no settings,
`graphics.display_rate=false`, `display.team_overlay=false`, isolated data directories and read-only saves.

Next: bind BG text-map placement/order, current OBJ tiles/palettes, palette/brightness/transparency and complete native
shadow composition. Keep whole-window fallback until every visual producer of the pilot is understood.

Evidence under `/tmp/skypc-n2-draw/`: independent pilot RAM audit at 19560 matches six descriptors in both their original
windows and copied queue plus three cursor contexts. Final `gate-scale1/` exits 0 at 9001; all 9000 RAM/clock and picture
rows match N0 exactly. Its trace has 3,618 root passes, 365 hardware cursor slots, zero unsupported flags and 796 passes
whose queue indices differ from window slots. Frame 9000 inspected. All 21 ctest cases have passed (20-case run excluding
audio, separate audio, final affected 5-case rerun); both two-case Python glyph/draw suites pass.

Final software dungeon replay (`dungeon-final/`): 7801 frames, exit 0; inspected move pages at 6600/7800. Window slot 2's
cursor reaches engine A hardware slot **4**, position **(16,36)**, tile 1016/palette 15. Its trace has 14,772 root passes,
2,087 hardware cursor slots and zero unsupported flags. Synthetic tests cover unknown overwrites, reordered destinations,
changed payloads, stale generations, engine B offsets and scope isolation/exhaustion/lifetime.
