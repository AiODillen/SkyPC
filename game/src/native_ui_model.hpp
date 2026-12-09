#pragma once
#include "native_ui_text.hpp"
#include "native_ui_draw.hpp"
#include <array>
#include <cstdint>
#include <cstddef>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace eos::native_ui {
constexpr uint32_t window_list = 0x022A921C, window_stride = 0xE0;
constexpr int kRichPanels = 3; // menus drawn from their journal at once (Snapshot::rich_menus)
constexpr int kTextBoxes = 6; // TextBoxes and passive boxes drawn at once (Snapshot::textboxes)
bool passive_box(uint32_t fn); // a passive box drawn as a TextBox (area name, ov11 team info)
// Windows drawn as a text panel from their glyph journal, their row arrow from the window's input cursor (Snapshot::moves()): the moves
// lists (0x02030DDC), and the options menus (0x0202D90C: Options, Window Option) and the Sky Jukebox's song list (ov9 0x0233EB5C) and
// playback controls (ov9 0x0233F504). The ov9 ones count only while overlay 9 is loaded (overlay code shares the address space).
bool journal_panel(uint32_t fn, uint64_t overlays);
uint32_t advanced_rows_on_page(uint32_t visible, uint32_t page, uint32_t pages, uint32_t count); // rows on an advanced menu's page (0: not a sane list)
constexpr uint32_t kMaxRows = 8; // single-page SimpleMenus up to this many rows are supported by the pilot adapter
enum class Kind { Unknown, SimpleMenu, ParentMenu, AdvancedMenu, Inventory, Dialogue, Portrait, Text, Passive, Alert, ScrollBox };
const char* kind_name(Kind kind);
Kind window_kind(uint32_t fn); // a window's kind from its update function (header +0); overlay windows (Inventory) need their overlay
// Length of a text code at the start of t that a rich menu label (drawn from its glyph journal) may carry: "[CR]", "[CS:x]" (colour),
// "[CLUM_SET:n]" (column stop, the dungeon team list's heart column), "[M:xx]" (icon); 0 = a code the port does not draw.
size_t rich_label_code(std::string_view t);
std::string glyph_utf8(uint32_t code); // raw guest glyph code -> UTF-8 (Latin-1, Shift-JIS arrows 81A8-81AB, else '?')
struct Row { uint64_t identity = 0; int32_t result = 0; std::string label; bool enabled = false; };
struct RasterCommit {
    uint64_t serial=0;
    uint16_t width=0,height=0;
    uint8_t screen=0;
    TextPage text;
    std::vector<uint8_t> tiles; // Owned 8bpp tile bytes after the actual guest VRAM copy, including all raster producers.
};
// The completed BG text-map write of EU 02028758 (US sub_02028464): the window rectangle (tiles) filled with consecutive tile ids from
// the window's tile base (+0x30; a rotated fill when +0x11). Observed only; the guest alone writes the map.
struct TextMap {
    uint64_t serial = 0;
    uint8_t x = 0, y = 0, w = 0, h = 0, screen = 0;
    uint16_t base = 0;
    bool vertical = false; // header +0x11
    bool visible_arg = false; // r1: the show flag passed by the caller
};
struct TextRun { int x = 0, y = 0; uint8_t colour = 0; std::string text; };
struct Window {
    Key key;
    uint32_t fn = 0; // window update function (header +0)
    Kind kind = Kind::Unknown;
    int x = 0, y = 0, width = 0, height = 0, priority = 0;
    bool original_owns_graphics = true; // N2 must establish complete draw provenance before transfer.
    bool actionable = false; // input allowed: drawable and the menu is waiting (state 4)
    bool drawable = false;   // rows parsed safely in any state of a live (valid==2) menu: the native draw may replace the original
    // A menu whose labels carry colour codes ([CS:x]..[CR]) or non-ASCII letters (the team list: names in the team colours, the team
    // name as title): drawn in the game's layout from its glyph journal (rich_menu()), its rows' labels without the codes.
    bool rich = false;
    uint32_t row_line = 1;   // rich panels: the journal line of the first row (after a title line, if any)
    int8_t jukebox_lock = -1, jukebox_repeat = -1; // Sky Jukebox windows: input lock and repeat on/off (-1: not a jukebox window)
    bool cursor = true;      // rich panels: the guest shows a row cursor (drawn as the selection bar)
    std::string fallback;
    uint32_t state = 0, page = 0, pages = 0, selected = 0, visible = 0, count = 0; // visible/count: Inventory list only
    bool interactive = false; // name-entry keyboard / field TextBox (the port draws its letter cursor and entry caret from `input_cursor`)
    bool mission_details = false; // a TextBox filled by the job lists' mission-details callbacks: the "Job Summary"
    bool side_box = false; // a box the DS shows beside a list on its other screen (the Recycle Shop's): Snapshot::side_boxes
    bool side_merged = false; // side boxes drawn on one shared panel (a team member's summary: its boxes overlap)
    // The window's input cursor context (EU 0x022A845C + slot*0x30: +0 active, +4 kind, +0xC/+0x10 screen px, +0x2A screen), read for the
    // name-entry boxes: kind 3 = the letter arrow (left of the selected key), 5 = the entry caret (up-triangle under the insertion point).
    // The context is not the box it points into (the field's context holds the keyboard's arrow and vice versa): positions are screen px.
    struct InputCursor { bool shown = false; uint32_t kind = 0; int x = 0, y = 0; } input_cursor;
    // The same context read for every menu window (Simple/Parent/Advanced/Inventory kinds): where the game's own row arrow is (screen px).
    // The truth the native selection is checked against (native_ui_check) and that multi-line panels put their bar on.
    InputCursor game_cursor;
    InputCursor digit_cursor; // a number entry (the bank's amount): the digit Up / Down changes (cursor kind 7, screen px)
    std::vector<Row> rows;
    // SimpleMenu result protocol (EU GetSimpleMenuResult 0x0202B870): contents+0x1A0 = a choice was made, +0x1A1 = it was a
    // cancel. A choice returns rows[selected].result; a cancel returns the terminator row's value (the row after the last, empty
    // label), `cancel_result`. Both are observed only; the guest alone writes them.
    bool has_result = false, cancelled = false, has_cancel_result = false;
    int32_t cancel_result = 0, chosen_result = 0; // chosen_result: the selected row's stored value (valid when has_result && !cancelled)
    // Reveal/portrait metadata alone does not establish visibility; CPU journals and VRAM commits are separate below.
    int reveal_offset = -1;
    // Dialogue, while printing: the whole word at the guest's print cursor (its text between spaces / line breaks, tags skipped; UTF-8;
    // the next word when the cursor is just past a space), so the native layout can wrap the whole word before its first letter shows.
    std::string typing_word;
    // Dialogue, while shown: the game's whole text as lines (split at line breaks; pages end at [C] / [P]), tags removed (UTF-8), and
    // the page the print cursor is in (at a page's end wait the cursor is already past its [C]: the page before is the one shown).
    // `centred`: the line starts with [CN]. `measurable`: plain text only (no icons or two-byte symbols), so its width in the host
    // font is the width of the finished row. The speaker block [STS]..[STE] is left out (the port shows it in the name tag).
    struct TextLine { int page = 0; bool centred = false, measurable = true; std::string plain; };
    std::vector<TextLine> text_lines;
    int cursor_page = -1;
    bool frameless = false; // header +0x9 box type 0xFA/0xFB: no frame or backdrop (narration on a black screen)
    uint8_t wait = 0; // dialogue waiting for a key: 1 inside the text ([K]: an arrow after the text), 2 at the end of a page / the text
    uint16_t portrait = 0;
    uint8_t expression = 0, portrait_layout = 0;
    bool portrait_flip = false;
    bool portrait_try_flip = false, portrait_has_flip = false, portrait_allow_default = false;
    bool portrait_asset_candidate = false; // Stable render params only; does not establish window/draw visibility.
    TextPage text;
    std::shared_ptr<const RasterCommit> transferred;
    bool raster_current=false; // Exact bytes/geometry still match mapped VRAM; does not establish visibility/ownership.
    DrawEvidence draw;
    // Latest completed map write for this allocation, and whether it still equals the window's current rectangle/tile base.
    // Establishes that the original draws this window's text from the BG map; not that the map is displayed or unobscured.
    std::shared_ptr<const TextMap> text_map;
    bool text_map_current = false;
};
// Guest data the model may read: main RAM and the DTCM (stack of the game's modal menu loops).
constexpr bool guest_data(uint32_t a, size_t n) {
    return n <= 0x400000 && ((a >= 0x02000000 && a <= 0x02400000-n) || (n <= 0x4000 && a >= 0x027E0000 && a <= 0x027E4000-n));
}
struct Snapshot {
    uint64_t frame = 0;
    std::vector<Window> windows;
    const Window* target() const; // only one unambiguous, fully verified pilot menu
    std::vector<const Window*> drawn() const; // every window the port draws (a window it took from the game but not in here is lost)
    const Window* menu() const; // the one actionable Simple/ParentMenu the port draws; unlike target() other unknown windows do not block drawing (input still needs target())
    const Window* list() const; // the screen-0 ov10 inventory list the port draws itself: title + rows from its glyph journal
    std::vector<const Window*> textboxes() const; // first screen-0 TextBox (0x0202FD50, description/area name) with a plain glyph journal
    // The Job Summary the job lists put on the other DS screen (screen 1), once printed. Not in drawn(): it is never taken from the
    // game; single-screen play, which hides that screen, shows a copy beside the list.
    const Window* job_summary() const;
    // The other screen's printed boxes that belong beside a list (the Recycle Shop's name, Trade Requirement and Info), as
    // job_summary: never taken from the game; single-screen play shows copies.
    std::vector<const Window*> side_boxes() const;
    const Window* portrait() const; // portrait window on the dialogue's screen with a stable asset while a dialogue is shown (supported mode)
    // The same window in its one-frame loading (2: expression change) or closing (4) state, while a dialogue is shown: the port keeps
    // drawing the previous portrait then (the original is claimed in those states too), so nothing flickers or jumps.
    const Window* portrait_changing() const;
    const Window* moves() const; // the dungeon moves list (0x02030DDC) drawn as a coloured text panel from its glyph journal
    const Window* advanced() const; // the advanced menu (EU UpdateAdvancedMenu 0x0202C058: partner list, IQ skills) in the game's layout from its journal
    std::vector<const Window*> rich_menus() const; // drawable Simple/Parent menus drawn in the game's layout from their journal (Window::rich)
    const Window* collection() const; // the collection menu (EU UpdateCollectionMenu 0x0202CAFC: shop goods, storage lists) in the game's layout from its journal
    const Window* alert() const; // the dungeon alert box / battle log (EU UpdateAlertBox 0x02030568) while shown (states 1-3): runs, icons and separators
    float fade = 0.0f; bool fade_white = false; // engine A master brightness: 0 = none, 1 = fully faded (to black, or white)
    float fade_sub = 0.0f; bool fade_sub_white = false; // the same for engine B (screen-1 windows)
    float fade_white_level = 1.0f; // same white endpoint as the completed renderer output
    std::array<uint16_t,256> palette{}; // engine A BG palette (BGR555; screen-0 windows are 8bpp, glyph colours and icon pixels index it)
    std::array<uint16_t,256> palette_sub{}; // engine B BG palette (screen-1 windows: the questionnaire's aura reading)
    const std::array<uint16_t,256>& palette_of(const Window& w) const { return w.key.screen == 1 ? palette_sub : palette; }
    static std::vector<TextRun> runs(const Window& w); // journal -> positioned runs (one per contiguous same-colour stretch of a row)
    // Rows (glyph y) of letters set in places of their own (the Job Summary's Wonder Mail S password: 10+ glyphs, each at least 8 px
    // from the next): drawn glyph by glyph, since the host font's wider letters ran into each other in a flowing run.
    static std::set<int> spaced_rows(const Window& w);
    // Panels drawn from the journal (rich, advanced, collection, moves): the journal line (its glyph-top y in window px) the native
    // selection bar is on, or -1 for none. The line under the game's own arrow when it shows one, else the selected row's line.
    static int bar_line(const Window& w);
    const Window* dialogue() const; // the screen-0 (or screen-1) dialogue box the port draws itself (supported mode): drawn glyphs only, no unsupported raster
    static std::vector<std::string> dialogue_lines(const Window& w); // glyph journal -> UTF-8 lines (raw codes read as Latin-1)
};
class Model {
public:
    void reset(); // runtime detach/attach, replay restart, mode changes
    void scene(uint64_t overlays);
    void invalidate(int slot); // called before delete, clear/rebuild, allocation
    void invalidate_all();
    void clear_text(int slot,uint32_t contents,uint32_t update);
    void begin_clear(int slot); // Revokes actions/pending text but preserves the last VRAM copy until a new transfer.
    void record_glyph(int slot,uint32_t contents,uint32_t update,GlyphAtom atom);
    void record_icon(int slot,uint32_t contents,uint32_t update,IconAtom atom);
    void record_text_map(int slot,uint32_t contents,uint32_t update,const TextMap& map);
    void record_rule(int slot,uint32_t contents,uint32_t update,RuleAtom rule);
    void scroll(int slot,uint32_t contents,uint32_t update,int rows); // the window's pixels moved up `rows` (EU ITCM 01FF9128 / 01FF929C)
    bool transfer(const Read& read,const Read& video,uint32_t source,uint32_t destination,uint32_t length);
    std::optional<Key> key_for(const Read& read,int slot);
    size_t text_lines(int slot) const; // distinct glyph rows in the slot's journal (as Snapshot::dialogue_lines)
    std::shared_ptr<const Snapshot> capture(const Read& read, uint64_t frame,const Read& video={},const std::function<void(Window&)>& decorate={});
private:
    struct Slot { uint64_t generation = 1; uint32_t contents = 0, update = 0, destination=0;
        bool live = false; TextPage text;std::shared_ptr<const TextMap> map;std::shared_ptr<const RasterCommit> transferred; };
    std::array<Slot, 20> slots_{};
    uint64_t session_ = 1, scene_ = 1, overlays_ = 0;
    uint64_t transfer_serial_=0,text_map_serial_=0;
};
// `row` is a list row, or kPagePrev/kPageNext: one ordinary D-pad Left/Right press on a multi-page list (the guest turns the page),
// or kClose: one B press (the list's close icon, 0xB).
constexpr uint32_t kClose = 0xFFFFFFFDu, kPagePrev = 0xFFFFFFFEu, kPageNext = 0xFFFFFFFFu;
struct Action { Key key; uint32_t page = 0, row = 0; uint64_t identity = 0; };
// Exactly the ordinary DS inputs recorded by the existing input recorder.
struct Sample { uint32_t held = 0, pressed = 0; bool touch = false; float ax = 0, ay = 0; };
// Two drawable plain menus: all but the one waiting for input is drawn as the rich menu (run at the end of Model::capture).
void stack_plain_menus(Snapshot& s);
class Router {
public:
    bool request(const Snapshot& snapshot, const Action& action);
    Sample resolve(const Snapshot& snapshot, Sample input, bool application_ui, bool held_release, bool replay);
    void cancel();
    bool pending() const { return pending_; }
private:
    Action action_{};
    bool pending_ = false;
    uint64_t deadline_ = 0, next_pulse_ = 0;
    int pulses_ = 0;
};
struct Panel { int x, y, width, height; bool contains(float px, float py) const; };
Panel panel(int width, int height, int rows);
}
