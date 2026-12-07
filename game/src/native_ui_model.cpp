#include "native_ui_model.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace eos::native_ui {
namespace {
struct Memory {
    const Read& read;
    bool ok = true;
    uint32_t get(uint32_t a, size_t n = 4) {
        uint8_t b[4]{};
        if (!guest_data(a, n) || !read(a, b, n)) { ok = false; return 0; }
        uint32_t v = 0;
        for (size_t i = 0; i < n; ++i) v |= uint32_t(b[i]) << (8*i);
        return v;
    }
};
Kind classify(uint32_t fn) {
    switch (fn) {
    case 0x0202B8BC: return Kind::SimpleMenu;
    case 0x0202AEF0: return Kind::ParentMenu;
    case 0x0202C058: case 0x02031530: case 0x0202CAFC: case 0x0202D90C: case 0x02030DDC: return Kind::AdvancedMenu;
    case 0x022BD7B4: return Kind::Inventory;
    case 0x0202F77C: return Kind::Dialogue;
    case 0x0202FA00: return Kind::Portrait;
    case 0x0202FD50: return Kind::Text;
    case 0x02030204: case 0x02030080: return Kind::Passive;
    case 0x02030568: return Kind::Alert;
    case 0x0202E9FC: return Kind::ScrollBox;
    default: return Kind::Unknown;
    }
}
bool interactive(Kind k) {
    return k == Kind::SimpleMenu || k == Kind::ParentMenu || k == Kind::AdvancedMenu || k == Kind::Inventory || k == Kind::ScrollBox || k == Kind::Unknown;
}
uint64_t identity(const Row& r) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : r.label) h = (h ^ c) * 1099511628211ull;
    return (h ^ uint32_t(r.result)) * 1099511628211ull;
}
bool matches(const Snapshot& s, const Action& a) {
    const auto* w = s.target();
    if (a.row == kPagePrev || a.row == kPageNext) return w && w->key == a.key && w->page == a.page && w->pages > 1;
    if (a.row == kClose) return w && w->key == a.key && w->page == a.page;
    return w && w->key == a.key && w->page == a.page && a.row < w->rows.size()
        && w->rows[a.row].enabled && w->rows[a.row].identity == a.identity;
}
}
const char* kind_name(Kind k) {
    switch (k) {
    case Kind::SimpleMenu: return "SimpleMenu"; case Kind::ParentMenu: return "ParentMenu";
    case Kind::AdvancedMenu: return "Paged/custom menu"; case Kind::Inventory: return "Inventory";
    case Kind::Dialogue: return "Dialogue"; case Kind::Portrait: return "Portrait";
    case Kind::Text: return "TextBox"; case Kind::Passive: return "Info"; case Kind::Alert: return "Alert"; case Kind::ScrollBox: return "ScrollBox"; default: return "Unknown";
    }
}
bool journal_panel(uint32_t fn, uint64_t overlays) {
    return fn == 0x02030DDC || fn == 0x0202D90C || ((fn == 0x0233EB5C || fn == 0x0233F504) && (overlays & (uint64_t(1)<<9)));
}
static bool list_window(const Window& w) {
    return w.kind == Kind::Inventory && w.key.screen == 0 && !w.text.unsupported && w.text.glyphs.size() > 1 && w.width > 0 && w.height > 0
        && w.visible >= 1 && w.visible <= 16 && w.selected < w.visible;
}
static bool journal_window(const Window& w) {
    return w.kind == Kind::AdvancedMenu && w.key.screen == 0 && !w.text.unsupported && !w.text.glyphs.empty() && w.width > 0 && w.height > 0;
}
static bool moves_window(const Window& w) { return journal_window(w) && journal_panel(w.fn, ~uint64_t(0)); }
static bool collection_window(const Window& w) { return journal_window(w) && w.fn == 0x0202CAFC; }
static bool advanced_window(const Window& w) {
    return (w.fn == 0x0202C058 || w.fn == 0x02031530) && w.kind == Kind::AdvancedMenu && w.drawable && w.key.screen == 0 && w.width > 0 && w.height > 0;
}
static bool alert_window(const Window& w) {
    return w.kind == Kind::Alert && w.key.screen == 0 && !w.text.unsupported && w.state >= 1 && w.state <= 3 && w.width > 0 && w.height > 0;
}
static bool panel_of_its_kind(const Window& w) {
    return list_window(w) || moves_window(w) || collection_window(w) || advanced_window(w) || alert_window(w)
        || (w.kind == Kind::Dialogue && w.state != 0);
}
const Window* Snapshot::menu() const {
    const Window* result = nullptr;
    for (const auto& w : windows) if ((w.kind == Kind::SimpleMenu || w.kind == Kind::ParentMenu) && w.drawable && !w.rich) {
        if (result) return nullptr;
        result = &w;
    }
    return result;
}
// A plain menu over open ones (the job list's Delete: Yes/No over Take Job / Delete / Exit, which stays): there is one plain menu
// panel, so the one waiting for input (else the newest, in the highest slot) keeps it and the others are drawn from their glyph
// journals as rich menus beside it. Without this all were hidden and none drawn.
void stack_plain_menus(Snapshot& s) {
    std::vector<Window*> plain;
    for (auto& w : s.windows) if ((w.kind == Kind::SimpleMenu || w.kind == Kind::ParentMenu) && w.drawable && !w.rich) plain.push_back(&w);
    if (plain.size() < 2) return;
    Window* front = plain.back();
    for (Window* w : plain) if (w->actionable) { front = w; break; }
    for (Window* w : plain) {
        if (w == front) continue;
        const auto lines = Snapshot::dialogue_lines(*w);
        const size_t count = w->rows.size();
        if (w->text.unsupported || (lines.size() != count && lines.size() != count+1)) continue;
        w->rich = true; w->row_line = uint32_t(lines.size() - count); w->count = uint32_t(count);
        w->actionable = false;
    }
}
std::vector<const Window*> Snapshot::drawn() const {
    std::vector<const Window*> out;
    for (const Window* w : {menu(), list(), dialogue(), portrait(), portrait_changing(), moves(), collection(), advanced(), alert()})
        if (w) out.push_back(w);
    for (const Window* w : rich_menus()) out.push_back(w);
    for (const Window* w : textboxes()) out.push_back(w);
    return out;
}
const Window* Snapshot::advanced() const {
    for (const auto& w : windows) if (advanced_window(w)) return &w;
    return nullptr;
}
// Rows of an advanced menu's current page (the last page may be short); 0 if the context is not a sane paged list.
// On a short last page the context's `visible` (+0xC4) is that page's row count (the partner list's last page: Munchlax alone, 19 = 3 x 6 + 1).
uint32_t advanced_rows_on_page(uint32_t visible, uint32_t page, uint32_t pages, uint32_t count) {
    if (visible >= 1 && pages > 1 && pages <= 64 && page + 1 == pages && count > pages*visible && (count - visible) % (pages - 1) == 0) {
        const uint32_t per = (count - visible) / (pages - 1);
        return per >= visible && per <= 16 ? visible : 0;
    }
    if (visible < 1 || visible > 16 || pages < 1 || pages > 64 || page >= pages || count < 1 || count > pages*visible) return 0;
    return std::min(visible, count - std::min(count, page*visible));
}
std::vector<const Window*> Snapshot::rich_menus() const {
    std::vector<const Window*> out;
    for (const auto& w : windows)
        if ((w.kind == Kind::SimpleMenu || w.kind == Kind::ParentMenu) && w.drawable && w.rich && w.key.screen == 0 && !w.text.unsupported
            && w.width > 0 && w.height > 0 && out.size() < kRichPanels) out.push_back(&w);
    return out;
}
const Window* Snapshot::list() const {
    for (const auto& w : windows) if (list_window(w)) return &w;
    return nullptr;
}
// Passive boxes drawn like TextBoxes (text, colours, icons in the game's layout): the ground menu's area name (0x02030080) and the
// ov11 team-info box under it (0x022FF944: rank, points, money). Scroll boxes (EU UpdateScrollBox 0x0202E9FC: the "Info" descriptions of
// items, IQ skills, tactics, moves) too; they stay an input window (interactive, never actionable: no clicks reach the list under them).
bool passive_box(uint32_t fn) { return fn == 0x02030080 || fn == 0x022FF944 || fn == 0x0233FB7C; }
// The panels of the other kinds draw one window each. A further one of a kind (which is taken from the game all the same) is drawn
// as a text box in the game's layout: without its selection bar, but there.
std::vector<const Window*> Snapshot::textboxes() const {
    std::vector<const Window*> out;
    const auto add = [&](const Window& w) { if (out.size() < kTextBoxes && std::find(out.begin(), out.end(), &w) == out.end()) out.push_back(&w); };
    const auto text = [](const Window& w) { return w.key.screen == 0 && !w.text.unsupported && !w.text.glyphs.empty() && w.width > 0 && w.height > 0; };
    for (const auto& w : windows)
        if ((w.kind == Kind::Text || w.kind == Kind::ScrollBox || (w.kind == Kind::Passive && passive_box(w.fn))) && text(w)) add(w);
    const Window* const shown[] = {list(), moves(), collection(), advanced(), alert(), dialogue()};
    for (const auto& w : windows) {
        if (!text(w) || std::find(std::begin(shown), std::end(shown), &w) != std::end(shown)) continue;
        if (panel_of_its_kind(w)) add(w);
    }
    return out;
}
const Window* Snapshot::job_summary() const {
    for (const auto& w : windows)
        if (w.mission_details && w.key.screen == 1 && !w.text.unsupported && !w.text.glyphs.empty() && w.width > 0 && w.height > 0) return &w;
    return nullptr;
}
std::vector<const Window*> Snapshot::side_boxes() const {
    std::vector<const Window*> out;
    for (const auto& w : windows)
        if (w.side_box && w.key.screen == 1 && !w.text.unsupported && !w.text.glyphs.empty() && w.width > 0 && w.height > 0) out.push_back(&w);
    return out;
}
const Window* Snapshot::portrait() const {
    const auto* d = dialogue();
    if (!d) return nullptr;
    for (const auto& w : windows)
        if (w.kind == Kind::Portrait && w.key.screen == d->key.screen && w.portrait_asset_candidate && w.width > 0 && w.height > 0) return &w;
    return nullptr;
}
// The same window in its one-frame loading (2: expression change) or closing (4) state: the port keeps drawing the previous portrait
// then (the original is claimed in those states too), so nothing flickers or jumps.
const Window* Snapshot::portrait_changing() const {
    const auto* d = dialogue();
    if (!d) return nullptr;
    for (const auto& w : windows)
        if (w.kind == Kind::Portrait && w.key.screen == d->key.screen && (w.state == 2 || w.state == 4) && w.width > 0 && w.height > 0) return &w;
    return nullptr;
}
const Window* Snapshot::moves() const {
    for (const auto& w : windows) if (moves_window(w)) return &w;
    return nullptr;
}
const Window* Snapshot::collection() const {
    for (const auto& w : windows) if (collection_window(w)) return &w;
    return nullptr;
}
const Window* Snapshot::alert() const {
    for (const auto& w : windows) if (alert_window(w)) return &w;
    return nullptr;
}
// A raw glyph code as UTF-8. One-byte codes follow Windows-1252, as the ROM font (checked against its bitmaps), except BC/BD/BE,
// which are drawn as left arrow, male and female signs; Shift-JIS 81A8-81AB are the arrows the game uses in text (right, left, up, down).
size_t rich_label_code(std::string_view t) {
    if (t.starts_with("[CR]")) return 4;
    if (t.starts_with("[CS:") && t.size() >= 6 && t[4] > 32 && t[4] < 127 && t[5] == ']') return 6;
    auto argument = [&](std::string_view head, auto ok) -> size_t {
        if (!t.starts_with(head)) return 0;
        size_t k = head.size(), n = 0;
        for (; k < t.size() && t[k] != ']'; ++k, ++n) if (!ok(t[k])) return 0;
        return k < t.size() && n >= 1 && n <= 4 ? k+1 : 0;
    };
    if (const size_t n = argument("[CLUM_SET:",[](char c){return c >= '0' && c <= '9';})) return n;
    return argument("[M:",[](char c){return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');});
}
std::string glyph_utf8(uint32_t c) {
    static const uint16_t cp1252[32] = {0x20AC,0,0x201A,0x0192,0x201E,0x2026,0x2020,0x2021,0x02C6,0x2030,0x0160,0x2039,0x0152,0,0x017D,0,
        0,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x02DC,0x2122,0x0161,0x203A,0x0153,0,0x017E,0x0178};
    uint32_t u = c;
    if (c >= 0x80 && c < 0xA0) u = cp1252[c-0x80];
    else if (c == 0x7F) u = ' '; // blank digit-width padding (right-aligned numbers)
    else if (c == 0xBC) u = 0x2190;
    else if (c == 0xBD) u = 0x2642;
    else if (c == 0xBE) u = 0x2640;
    else if (c >= 0x81A8 && c <= 0x81AB) { static const uint16_t arrows[4] = {0x2192,0x2190,0x2191,0x2193}; u = arrows[c-0x81A8]; }
    else if (c >= 0x100) u = 0;
    if (!u) return "?";
    if (u < 0x80) return std::string(1, char(u));
    if (u < 0x800) return {char(0xC0 | (u>>6)), char(0x80 | (u&63))};
    return {char(0xE0 | (u>>12)), char(0x80 | ((u>>6)&63)), char(0x80 | (u&63))};
}
int Snapshot::bar_line(const Window& w) {
    std::set<int> yset; for (const auto& r : runs(w)) yset.insert(r.y);
    const std::vector<int> ys(yset.begin(), yset.end());
    // A list whose entries take two lines (the job boards: title, then place and floor) has more lines than entries, so `selected`
    // is not a line number there: the bar follows the game's arrow (its input cursor context, screen px) whenever it shows one.
    const Window::InputCursor* arrow = w.input_cursor.shown ? &w.input_cursor : w.cursor && w.game_cursor.shown ? &w.game_cursor : nullptr;
    if (arrow) {
        for (size_t k = w.row_line; k < ys.size(); ++k) if (std::abs(ys[k] - (arrow->y - w.y)) <= 6) return ys[k];
        return -1;
    }
    return w.count > 0 && w.cursor && w.selected+w.row_line < ys.size() ? ys[w.selected+w.row_line] : -1;
}
std::set<int> Snapshot::spaced_rows(const Window& w) {
    std::map<int,std::vector<int>> rows;
    for (const auto& g : w.text.glyphs) if (g.requested_code > 0x20 && g.requested_code != 0x7F) rows[g.y].push_back(g.x);
    std::set<int> out;
    for (auto& [y,xs] : rows) {
        std::sort(xs.begin(),xs.end());
        bool spaced = xs.size() >= 10;
        for (size_t i = 1; spaced && i < xs.size(); ++i) spaced = xs[i]-xs[i-1] >= 8;
        if (spaced) out.insert(y);
    }
    return out;
}
std::vector<TextRun> Snapshot::runs(const Window& w) {
    std::map<int,std::vector<const GlyphAtom*>> rows;
    for (const auto& g : w.text.glyphs) rows[g.y].push_back(&g);
    std::vector<TextRun> out;
    for (auto& [y,atoms] : rows) {
        std::stable_sort(atoms.begin(),atoms.end(),[](auto* a,auto* b){ return a->x < b->x; });
        TextRun cur; int end = 0; bool open = false;
        for (const auto* g : atoms) {
            const uint32_t c = g->requested_code;
            if (c < 0x20) continue;
            if (open && (g->colour != cur.colour || g->x > end + 6)) { out.push_back(cur); open = false; }
            if (!open) { cur = {g->x,y,g->colour,{}}; open = true; }
            cur.text += glyph_utf8(c);
            end = g->x + g->advance;
        }
        if (open) out.push_back(cur);
    }
    return out;
}
const Window* Snapshot::dialogue() const {
    // The main screen's box first: with one on each screen (the friend code entry: instructions above, the question below) the other
    // screen's came first in the list and the main one, claimed, was never drawn.
    for (const int screen : {0, 1})
    for (const auto& w : windows)
        // (state 0 = DIALOGUE_BOX_STATE_INACTIVE: the box stays allocated but hidden, e.g. under the Kecleon shop's goods list.
        // An empty journal is a box just cleared for the next text (questionnaire: the frame between two questions): the game still
        // shows its frame, so the native box stays too; it vanished for that frame before.)
        if (w.kind == Kind::Dialogue && w.key.screen == screen && w.state != 0 && !w.text.unsupported && w.width > 0 && w.height > 0) return &w;
    return nullptr;
}
std::vector<std::string> Snapshot::dialogue_lines(const Window& w) {
    std::map<int,std::vector<const GlyphAtom*>> rows;
    for (const auto& g : w.text.glyphs) rows[g.y].push_back(&g);
    std::vector<std::string> out;
    for (auto& [y,atoms] : rows) {
        std::stable_sort(atoms.begin(),atoms.end(),[](auto* a,auto* b){ return a->x < b->x; });
        std::string line; int end = 0;
        for (const auto* g : atoms) {
            const uint32_t c = g->requested_code;
            if (c < 0x20) continue;
            if (!line.empty() && g->x > end + 6 && line.back() != ' ') line += ' '; // a column gap (e.g. "Money: 363   Savings: 0")
            line += glyph_utf8(c); end = g->x + g->advance;
        }
        out.push_back(std::move(line));
    }
    return out;
}
const Window* Snapshot::target() const {
    const Window* result = nullptr;
    for (const auto& w : windows) if (interactive(w.kind)) {
        if (result || !w.actionable) return nullptr;
        result = &w;
    }
    return result;
}
void Model::invalidate(int slot) {
    if (slot < 0 || slot >= 20) { invalidate_all(); return; }
    ++slots_[slot].generation;
    slots_[slot].live = false;
    slots_[slot].text={};slots_[slot].map.reset();
    slots_[slot].transferred.reset();slots_[slot].destination=0;
}
size_t Model::text_lines(int slot) const {
    if (slot < 0 || slot >= 20) return 0;
    std::set<int> ys; for (const auto& g : slots_[slot].text.glyphs) ys.insert(g.y);
    return ys.size();
}
void Model::invalidate_all() { ++scene_; for (int i=0;i<20;++i) invalidate(i); }
void Model::record_text_map(int slot,uint32_t contents,uint32_t update,const TextMap& map) {
    if(slot<0 || slot>=20) return;
    auto& s=slots_[slot];
    if(s.contents!=contents || s.update!=update) {invalidate(slot);s.contents=contents;s.update=update;}
    s.live=true;
    auto record=std::make_shared<TextMap>(map);record->serial=++text_map_serial_;
    s.map=std::move(record);
}
void Model::begin_clear(int i) {
    if(i<0 || i>=20){invalidate_all();return;}
    ++slots_[i].generation;slots_[i].text={};
}
void Model::clear_text(int slot,uint32_t contents,uint32_t update) {
    // The before hook already revoked identity. Bind the completed reset to the actual live header.
    if (slot<0 || slot>=20) { invalidate_all();return; }
    auto& s=slots_[slot];
    if(s.contents!=contents || s.update!=update){s.transferred.reset();s.destination=0;}
    s.contents=contents;s.update=update;s.live=true;
    s.text={};s.text.from_clear=true;
}
void Model::record_glyph(int i,uint32_t contents,uint32_t update,GlyphAtom atom) {
    if(i<0 || i>=20) return;
    auto& s=slots_[i];
    if(s.contents!=contents || s.update!=update) {invalidate(i);++s.generation;s.contents=contents;s.update=update;}
    s.live=true;
    if(!atom.asset || atom.advance<0 || atom.advance>64) {s.text.unsupported=true;return;}
    if(s.text.glyphs.size()+s.text.icons.size()>=2048) {s.text.unsupported=true;return;}
    // Dialogue / TextBox page turn: the guest wipes the window pixels without ClearWindow, then prints from the top again. A glyph above and not to the
    // right of the previous one can only be a new page, so the journal restarts (otherwise the old page stays under the new text). A glyph above but
    // to the right is the next column of a box drawn column by column (the name-entry keyboard), not a new page; so is a glyph left of
    // everything drawn so far (the dungeon team-info box prints Belly/Money/Weather/Play first, then the names and HP left of them).
    const auto left_of_all=[&]{return std::all_of(s.text.glyphs.begin(),s.text.glyphs.end(),[&](const GlyphAtom& g){return g.x>=atom.x+atom.advance;});};
    // A later glyph landing on that earlier text shows the guest had wiped it after all (a new page whose first line is wider than all
    // of the old page's lines, e.g. centred narration): the earlier text goes. (Exactly the same place is a redraw, e.g. the play time.)
    const auto overlaps=[&](const GlyphAtom& g){return g.y==atom.y && g.x!=atom.x && g.x<atom.x+atom.advance && atom.x<g.x+g.advance;};
    auto& t=s.text;
    // Not a page turn: a glyph in an empty row with text above it fills a gap (the "Adventure Record" box prints its title and lower labels
    // first, then "Name:" between them).
    const auto fills_gap=[&]{return std::any_of(t.glyphs.begin(),t.glyphs.end(),[&](const GlyphAtom& g){return g.y+12<=atom.y;})
        && std::none_of(t.glyphs.begin(),t.glyphs.end(),[&](const GlyphAtom& g){return g.y<atom.y+12 && atom.y<g.y+12;});};
    if((update==0x0202F77C || update==0x0202FD50) && !t.glyphs.empty() && atom.y<t.glyphs.back().y && atom.x<=t.glyphs.back().x && !fills_gap()) {
        if(left_of_all()) {t.column_glyphs=t.glyphs.size();t.column_icons=t.icons.size();}
        else {t.glyphs.clear();t.icons.clear();t.column_glyphs=t.column_icons=0;}
    } else if(t.column_glyphs && std::any_of(t.glyphs.begin(),t.glyphs.begin()+t.column_glyphs,overlaps)) {
        t.glyphs.erase(t.glyphs.begin(),t.glyphs.begin()+t.column_glyphs);
        t.icons.erase(t.icons.begin(),t.icons.begin()+std::min(t.column_icons,t.icons.size()));
        t.column_glyphs=t.column_icons=0;
    }
    // Drawing again at exactly the same place covers the old glyph (the alert box redraws its incoming message every scroll frame).
    const auto same=[&](const GlyphAtom& g){return g.x==atom.x && g.y==atom.y;};
    t.column_glyphs-=std::count_if(t.glyphs.begin(),t.glyphs.begin()+t.column_glyphs,same);
    std::erase_if(t.glyphs,same);
    atom.ordinal=uint32_t(s.text.glyphs.size()+s.text.icons.size());
    s.text.glyphs.push_back(std::move(atom));
    t.scrolled=0;
}
void Model::record_rule(int i,uint32_t contents,uint32_t update,RuleAtom rule) {
    if(i<0 || i>=20)return;
    auto& s=slots_[i];
    if(s.contents!=contents || s.update!=update){invalidate(i);s.contents=contents;s.update=update;}
    s.live=true;
    std::erase_if(s.text.rules,[&](const RuleAtom& r){return r.x==rule.x && r.y==rule.y;});
    if(s.text.rules.size()>=64){s.text.unsupported=true;return;}
    rule.ordinal=uint32_t(s.text.glyphs.size()+s.text.icons.size()+s.text.rules.size());s.text.rules.push_back(rule);
}
void Model::scroll(int i,uint32_t contents,uint32_t update,int rows) {
    // Mirrors the guest's pixel scroll: everything moves up; what leaves the top is gone (the bottom rows become empty).
    if(i<0 || i>=20)return;
    auto& s=slots_[i];
    if(s.contents!=contents || s.update!=update){invalidate(i);s.contents=contents;s.update=update;s.live=true;s.text.unsupported=true;return;}
    auto& t=s.text;
    t.column_glyphs=t.column_icons=0;
    t.scrolled+=rows;
    for(auto& g:t.glyphs)g.y-=rows;
    for(auto& g:t.icons)g.y-=rows;
    for(auto& r:t.rules)r.y-=rows;
    std::erase_if(t.glyphs,[](const GlyphAtom& g){return g.y+int(g.asset ? g.asset->height : 12)<=0;});
    std::erase_if(t.icons,[](const IconAtom& g){return g.y+int(g.asset ? g.asset->height : 12)<=0;});
    std::erase_if(t.rules,[](const RuleAtom& r){return r.y+2<=0;});
}
void Model::record_icon(int i,uint32_t contents,uint32_t update,IconAtom atom) {
    if(i<0 || i>=20)return;
    auto& s=slots_[i];
    if(s.contents!=contents || s.update!=update){invalidate(i);s.contents=contents;s.update=update;}
    s.live=true;
    if(!atom.asset || atom.advance!=atom.asset->width || s.text.glyphs.size()+s.text.icons.size()>=2048) {
        s.text.unsupported=true;return;
    }
    if(std::erase_if(s.text.icons,[&](const IconAtom& g){return g.x==atom.x && g.y==atom.y;}))s.text.column_glyphs=s.text.column_icons=0;
    atom.ordinal=uint32_t(s.text.glyphs.size()+s.text.icons.size());s.text.icons.push_back(std::move(atom));s.text.scrolled=0;
}
bool Model::transfer(const Read& read,const Read& video,uint32_t source,uint32_t destination,uint32_t length) {
    if(!video || !length)return false;
    Memory m{read};int match=-1;
    for(int i=0;i<20;++i) {
        const uint32_t w=window_list+i*window_stride;
        const auto active=m.get(w+0xB6,1);
        if(active && m.get(w+0x24)==source && m.get(w+0x28)==destination && m.get(w+0x2C)==length) {
            if(match!=-1){slots_[match].transferred.reset();slots_[i].transferred.reset();return false;}
            match=i;
        }
    }
    if(!m.ok || match<0)return false;
    auto& s=slots_[match];s.transferred.reset();s.destination=0;
    const uint32_t w=window_list+match*window_stride;
    const uint32_t cols=m.get(w+6,1),rows=m.get(w+7,1),screen=m.get(w+8,1);
    const uint32_t contents=m.get(w+12),update=m.get(w),valid=m.get(w+0xB6,1);
    const uint32_t base=screen==0 ? 0x06000000 : 0x06200000,limit=screen==0 ? 0x06080000 : 0x06220000;
    if(!m.ok || valid>3 || screen>1 || !cols || cols>32 || !rows || rows>32 || length!=cols*rows*64
        || source!=m.get(w+0x14) || length!=m.get(w+0x1C) || destination!=m.get(w+0x18)
        || source<0x02000000 || source>0x02400000-length || destination<base || destination>limit-length
        || (destination&3) || contents<0x02000000 || contents>=0x02400000 || !m.ok)return false;
    auto commit=std::make_shared<RasterCommit>();commit->tiles.resize(length);
    std::vector<uint8_t> cpu(length);
    if(!read(source,cpu.data(),length) || !video(destination,commit->tiles.data(),length) || cpu!=commit->tiles)return false;
    if(s.contents!=contents || s.update!=update){invalidate(match);s.contents=contents;s.update=update;}
    s.live=true;commit->serial=++transfer_serial_;commit->width=uint16_t(cols*8);commit->height=uint16_t(rows*8);
    commit->screen=uint8_t(screen);commit->text=s.text;s.destination=destination;s.transferred=std::move(commit);
    return true;
}
void Model::reset() { ++session_; invalidate_all(); overlays_ = 0; }
// Another overlay set: windows run by overlay code (their update function may now mean another window) are revoked. Windows run by main
// ARM9 code (dialogue, TextBoxes, menus) keep their journal: a shop overlay loading in the frame a speaker's name is printed must not
// drop the name. Keys change for all (scene_).
void Model::scene(uint64_t mask) {
    if (mask == overlays_) return;
    overlays_ = mask; ++scene_;
    for (int i = 0; i < 20; ++i) if (!slots_[i].live || slots_[i].update < 0x02000000 || slots_[i].update >= 0x020B0000) invalidate(i);
}
std::optional<Key> Model::key_for(const Read& read,int i) {
    if(i<0 || i>=20)return {};
    Memory m{read};const uint32_t w=window_list+i*window_stride;
    const auto valid=m.get(w+0xB6,1),fn=m.get(w),ptr=m.get(w+12),screen=m.get(w+8,1);
    if(!m.ok || !valid || valid>3 || screen>1 || ptr<0x02000000 || ptr>0x02400000-4)return {};
    auto& s=slots_[i];
    if(!s.live || s.contents!=ptr || s.update!=fn){invalidate(i);s.contents=ptr;s.update=fn;}
    s.live=true;return Key{session_,scene_,s.generation,uint8_t(screen),uint8_t(i)};
}
std::shared_ptr<const Snapshot> Model::capture(const Read& read, uint64_t frame,const Read& video,const std::function<void(Window&)>& decorate) {
    auto out = std::make_shared<Snapshot>(); out->frame = frame;
    Memory m{read};
    for (int i = 0; i < 20; ++i) {
        const uint32_t w = window_list + i * window_stride;
        const uint32_t valid = m.get(w + 0xB6, 1), fn = m.get(w), ptr = m.get(w + 12), screen = m.get(w+8, 1);
        auto& slot = slots_[i];
        if (!m.ok) {
            invalidate(i); Window failed; failed.key = {session_,scene_,slot.generation,0,uint8_t(i)};
            failed.fallback = "window header read failed"; out->windows.push_back(std::move(failed)); m.ok = true; continue;
        }
        if (!valid) { if (slot.live) invalidate(i); continue; }
        if (!slot.live || slot.contents != ptr || slot.update != fn) {
            ++slot.generation;slot.text={};slot.map.reset();slot.transferred.reset();slot.destination=0;
        }
        slot.live = true; slot.contents = ptr; slot.update = fn;
        Window v;
        v.key = {session_, scene_, slot.generation, uint8_t(screen), uint8_t(i)};
        v.kind = classify(fn); v.fn = fn;
        if (v.kind == Kind::Inventory && !(overlays_ & (uint64_t(1)<<10))) v.kind = Kind::Unknown;
        if (journal_panel(fn, overlays_) && fn != 0x02030DDC) v.kind = Kind::AdvancedMenu;
        // ov9 Sky Jukebox "Locked" box, shown over the playback controls: a passive text box.
        if (fn == 0x0233FB7C && (overlays_ & (uint64_t(1)<<9))) v.kind = Kind::Passive;
        // ov11 ground team-info box: display only. Overlay code shares the address space, so it counts only while overlay 11 is loaded.
        if (fn == 0x022FF944 && (overlays_ & (uint64_t(1)<<11))) v.kind = Kind::Passive;
        v.x = 8*m.get(w+4,1); v.y = 8*m.get(w+5,1); v.width = 8*m.get(w+6,1); v.height = 8*m.get(w+7,1);
        v.priority = m.get(w+0xB4,1);
        v.text=slot.text;
        v.text_map=slot.map;
        if(v.text_map) v.text_map_current = v.text_map->screen==screen && v.text_map->x==m.get(w+4,1) && v.text_map->y==m.get(w+5,1)
            && v.text_map->w==m.get(w+6,1) && v.text_map->h==m.get(w+7,1) && v.text_map->base==m.get(w+0x30,2)
            && v.text_map->vertical==(m.get(w+0x11,1)!=0);
        v.transferred=slot.transferred;
        if(video && v.transferred && screen==v.transferred->screen && v.width==v.transferred->width && v.height==v.transferred->height
            && slot.destination==m.get(w+0x18)) {
            std::vector<uint8_t> current(v.transferred->tiles.size());
            v.raster_current=video(slot.destination,current.data(),current.size()) && current==v.transferred->tiles;
        }
        v.fallback = "original graphics; adapter pending";
        if (screen > 1 || valid > 3 || ptr < 0x02000000 || ptr > 0x02400000-4) {
            v.kind = Kind::Unknown; v.fallback = "invalid window/contents";v.transferred.reset();v.raster_current=false;
        } else if (v.kind == Kind::SimpleMenu || v.kind == Kind::ParentMenu) {
            v.state = m.get(ptr+0x19C); v.selected = m.get(ptr+0xC0); v.page = m.get(ptr+0xCC); v.pages = m.get(ptr+0xD0);
            const uint32_t count = m.get(ptr+0xD4), visible = m.get(ptr+0xC4), items = m.get(ptr+0x198), flags = m.get(ptr+0x14);
            // EU IsMenuOptionActive reads input flags +0x10 and resolved option-state pointer +0xAC (ctx = contents+4).
            const uint32_t states = m.get(ptr+0xB0);
            if (std::getenv("EOS_UI_MENU_TRACE")) std::fprintf(stderr,"MENU f=%llu slot=%d kind=%d valid=%u state=%u count=%u visible=%u pages=%u page=%u sel=%u flags=%x items=%08x\n",(unsigned long long)frame,i,int(v.kind),valid,v.state,count,visible,v.pages,v.page,v.selected,flags,items);
            // ParentMenu: +0xD0 is not a page count there (garbage seen). Flag 0x400000 (partial_menu) only keeps a menu open after a pick.
            if (std::getenv("EOS_UI_LABEL_TRACE") && count >= 1 && count <= kMaxRows && items >= 0x02000000 && items <= 0x02400000-(count+1)*260)
                for (uint32_t r = 0; r < count; ++r) {
                    std::string t; for (uint32_t k = 0; k < 64; ++k) { const auto c = m.get(items+r*260+k,1); if (!c) break; char b[8]; std::snprintf(b,sizeof b,(c>=32&&c<127)?"%c":"\\x%02x",unsigned(c)); t += b; }
                    std::fprintf(stderr,"LABEL f=%llu slot=%d row=%u %s\n",(unsigned long long)frame,i,r,t.c_str());
                }
            const bool parent = v.kind == Kind::ParentMenu;
            if (parent) { v.pages = 1; v.page = 0; }
            // no_cursor (0x800000) / invisible_cursor (0x4000000, e.g. a menu shown while the talk box above it still prints): drawn
            // without the selection bar, no clicks.
            const uint32_t bad_flags = 0x1000000 | 0x8000000 | 0x10000000;
            bool safe = valid == 2 && v.state <= 9 && count >= 1 && count <= kMaxRows && visible == count && v.pages == 1 && v.page == 0 && v.selected < count
                && (flags & 1) && !(flags & bad_flags)
                && items >= 0x02000000 && items <= 0x02400000 - (count+1)*260;
            if (safe) for (uint32_t r = 0; r < count; ++r) {
                Row row; bool ended = false;
                for (uint32_t k = 0; k < 256; ++k) {
                    const auto c = m.get(items+r*260+k,1);
                    if (!c) { ended = true; break; }
                    if (c == 0x81 && k+1 < 256) {  // Shift-JIS arrows the game uses in labels: 81A8 right, 81A9 left, 81AA up, 81AB down
                        const auto d = m.get(items+r*260+k+1,1);
                        static const char* const arrows[4] = {"\u2192","\u2190","\u2191","\u2193"};
                        if (d < 0xA8 || d > 0xAB) { safe = false; break; }
                        row.label += arrows[d-0xA8]; ++k; continue;
                    }
                    if (c == '[') {  // colour codes ([CS:x]..[CR]), column stops and icons (rich_label_code); any other code stays unsupported
                        std::string t; for (uint32_t j = 0; j < 16 && k+j < 256; ++j) { const auto d = m.get(items+r*260+k+j,1); if (!d) break; t += char(d); }
                        if (const size_t n = rich_label_code(t)) { k += uint32_t(n)-1; v.rich = true; continue; }
                        safe = false; break;
                    }
                    if (c >= 0xA0) { row.label += glyph_utf8(c); v.rich = true; continue; }  // accented letters (cp1252, as the font)
                    if (c < 32 || c > 126) { safe = false; break; }
                    row.label += char(c);
                }
                safe &= ended && !row.label.empty();
                row.result = int32_t(m.get(items+r*260+256));
                // States: main RAM, or the stack in DTCM (the dungeon's move actions). Only bit 0 means unavailable.
                row.enabled = !(flags & 0x200) || (guest_data(states,count) && !(m.get(states+r,1) & 1));
                row.identity = identity(row); v.rows.push_back(std::move(row));
            }
            // The result is read in any state (it becomes valid as the menu leaves state 4), independent of row safety.
            if (count >= 1 && count <= 64 && items >= 0x02000000 && items <= 0x02400000 - (count+1)*260) {
                v.has_result = m.get(ptr+0x1A0,1) != 0; v.cancelled = m.get(ptr+0x1A1,1) != 0;
                v.cancel_result = int32_t(m.get(items+count*260+256)); v.has_cancel_result = m.ok && m.get(items+count*260,1) == 0;
                if (v.selected < count) v.chosen_result = int32_t(m.get(items+v.selected*260+256));
            }
            // A rich menu is drawn from its journal: one line per row, after a title line if the journal has one more line than rows.
            if (safe && v.rich) {
                const auto lines = Snapshot::dialogue_lines(v);
                if (v.text.unsupported || (lines.size() != count && lines.size() != count+1)) safe = false;
                else v.row_line = uint32_t(lines.size() - count);
                v.count = count;
            }
            v.cursor = !(flags & (0x800000|0x4000000));
            v.drawable = safe && m.ok; v.actionable = v.drawable && v.state == 4 && v.cursor;
            v.fallback = v.actionable ? "pilot input ready; original graphics" : "unsupported menu state/rows/flags";
        } else if (v.kind == Kind::Inventory) {
            // Same input-context layout as the menus (contents+4): state +0x19C, selection on page +0xC0, visible +0xC4, page +0xCC, pages +0xD0, count +0xD4.
            v.state = m.get(ptr+0x19C); v.selected = m.get(ptr+0xC0); v.page = m.get(ptr+0xCC); v.pages = m.get(ptr+0xD0);
            v.visible = m.get(ptr+0xC4); v.count = m.get(ptr+0xD4);
            // List page waiting for input (inventory state 3, cf. IsInventoryMenuState3): rows are the journal's lines after the title; the router moves the guest cursor to the
            // row (D-pad) and presses A. Identity covers the label, so a changed list invalidates a queued click.
            const auto lines = Snapshot::dialogue_lines(v);
            // Rows on the current page = journal lines after the title (the last page may be short); `selected` indexes them.
            const size_t on_page = lines.size() > 1 ? lines.size()-1 : 0;
            if (m.ok && v.state == 3 && valid == 2 && !v.text.unsupported && v.pages >= 1 && v.pages <= 64 && v.page < v.pages
                && v.visible >= 1 && v.visible <= 16 && on_page >= 1 && on_page <= v.visible && v.selected < on_page
                && v.count >= on_page && v.count <= v.pages*v.visible) {
                for (size_t r = 0; r < on_page; ++r) {
                    Row row; row.label = lines[1+r]; row.enabled = true; row.identity = identity(row); v.rows.push_back(std::move(row));
                }
                v.actionable = true;
            }
        } else if (v.kind == Kind::AdvancedMenu && journal_panel(fn, overlays_)) {
            // Moves list: same input-context layout as the other menus (contents+4): state +0x19C, selection +0xC0, page +0xCC, pages +0xD0.
            // The other panels have layouts of their own: only the arrow is read (no clicks: v.actionable stays false).
            if (fn == 0x02030DDC) {
            v.state = m.get(ptr+0x19C); v.selected = m.get(ptr+0xC0); v.page = m.get(ptr+0xCC); v.pages = m.get(ptr+0xD0); v.count = m.get(ptr+0xD4);
            // Idle with one page-able list: the input target only while no other interactive window exists (target() requires exactly one), so page
            // presses can never reach an action submenu opened from it. Rows stay empty: only page actions match.
            v.actionable = v.state == 23 && v.pages >= 1 && v.pages <= 16 && v.page < v.pages;
            }
            // The row arrow comes from the window's input cursor context (kind 1 = row arrow while choosing, 2 = while a submenu is open over
            // it; at the row's screen y): the selection bar follows that. The list's own selection (+0xC0) stays 0 in the moves list (the
            // pages are team members, count = pages), and the "forget a move" list after a level-up has no list input at all (count 0).
            // Without a shown arrow (the member summary: Stats / Features / Info) there is no row cursor, as in the original.
            {
                const uint32_t ctx = 0x022A845C + uint32_t(i) * 0x30;
                auto& ic = v.input_cursor;
                ic.kind = m.get(ctx+4); ic.x = int32_t(m.get(ctx+0xC)); ic.y = int32_t(m.get(ctx+0x10));
                ic.shown = m.get(ctx,1) != 0 && m.get(ctx+0x2A,1) == m.get(w+8,1) && (ic.kind == 1 || ic.kind == 2);
                // A number entry in this kind of window (EU digit input menu: the bank's "Deposit?"): kind 7 at the selected digit.
                if (ic.kind == 7 && m.get(ctx,1) != 0 && m.get(ctx+0x2A,1) == m.get(w+8,1)) v.digit_cursor = {true, ic.kind, ic.x, ic.y};
            }
            v.cursor = v.input_cursor.shown;
            if (fn == 0x0233F504) v.row_line = 0;  // (the playback controls have no title line: the first line is a row)
            // Sky Jukebox: the lock and repeat symbols are the game's sprites (ov01 jukebox scene, EU work pointer 0x0233C8E4; its shown
            // state +0x4C: locked +0x15, repeat +0x16), under the native panel: the port draws its own at the same places.
            if ((fn == 0x0233EB5C || fn == 0x0233F504) && (overlays_ & (uint64_t(1)<<1))) {
                const uint32_t work = m.get(0x0233C8E4);
                if (work >= 0x02000000 && work <= 0x02400000-0x100) { v.jukebox_lock = m.get(work+0x61,1) != 0; v.jukebox_repeat = m.get(work+0x62,1) != 0; }
            }
            // An entry screen in this kind of window (the friend code: the code box and the digit pad beside it, cursor kinds 5 / 3, as the
            // name-entry keyboard): drawn as interactive text boxes with their cursor. As "moves lists" only one of the two was drawn, and
            // the other stayed blank: no digits to pick.
            if (fn == 0x02030DDC) {
                const uint32_t ctx = 0x022A845C + uint32_t(i) * 0x30;
                auto& ic = v.input_cursor;
                if (m.get(ctx,1) != 0 && m.get(ctx+0x2A,1) == m.get(w+8,1) && (ic.kind == 3 || ic.kind == 5)) {
                    v.kind = Kind::Text; v.interactive = true; v.actionable = false; ic.shown = true;
                }
            }
            if (std::getenv("EOS_UI_MOVES_TRACE")) std::fprintf(stderr,"MOVES f=%llu slot=%d state=%u sel=%u page=%u pages=%u count=%u flags=%x ic=%d,%u,%d,%d\n",(unsigned long long)frame,i,v.state,v.selected,v.page,v.pages,v.count,m.get(ptr+0x14),v.input_cursor.shown,v.input_cursor.kind,v.input_cursor.x,v.input_cursor.y);
        } else if (v.kind == Kind::AdvancedMenu && (fn == 0x0202C058 || fn == 0x02031530)) {
            // Advanced menu (EU UpdateAdvancedMenu 0x0202C058: partner list, IQ skills, ...): input context at contents+4 as the menus, state +0x19C.
            // The team selection menu (EU UpdateTeamSelectionMenu 0x02031530) has the same layout.
            v.state = m.get(ptr+0x19C); v.selected = m.get(ptr+0xC0); v.visible = m.get(ptr+0xC4); v.page = m.get(ptr+0xCC); v.pages = m.get(ptr+0xD0); v.count = m.get(ptr+0xD4);
            // The menu's own flags (struct advanced_menu +0xFC), not the input context's copy (+0x14): ResumeAdvancedMenu clears no_cursor
            // (0x800000) only in the menu's, e.g. the crossroads Destination list, made as a display-only menu and then resumed for input
            // (its copy keeps 0x800000; the bar never showed, bug-20261201-184022-80179).
            const uint32_t flags = m.get(ptr+0xFC);
            if (std::getenv("EOS_UI_ADV_TRACE")) std::fprintf(stderr,"ADV f=%llu slot=%d state=%u sel=%u visible=%u page=%u pages=%u count=%u flags=%x lines=%zu\n",(unsigned long long)frame,i,
                v.state,v.selected,v.visible,v.page,v.pages,v.count,flags,Snapshot::dialogue_lines(v).size());
            // Drawn from the journal: a title line if flagged (menu_title 0x800), then one line per row of the page; the row cursor unless
            // no_cursor (0x800000) / invisible_cursor (0x4000000). Waiting for input in state 3 (4 = picked): the router moves the guest
            // cursor with Up/Down and presses A, pages with Left/Right, as in the collection menu.
            const auto lines = Snapshot::dialogue_lines(v);
            const uint32_t rows = advanced_rows_on_page(v.visible,v.page,v.pages,v.count);
            v.row_line = (flags & 0x800) ? 1 : 0; v.cursor = !(flags & (0x800000|0x4000000));
            v.drawable = m.ok && valid == 2 && !v.text.unsupported && rows >= 1 && lines.size() == rows + v.row_line && v.selected < rows;
            if (v.drawable) for (uint32_t r = 0; r < rows; ++r) {
                Row row; row.label = lines[v.row_line+r]; row.enabled = true; row.identity = identity(row); v.rows.push_back(std::move(row));
            }
            v.actionable = v.drawable && v.state == 3;
        } else if (v.kind == Kind::AdvancedMenu && fn == 0x0202CAFC) {
            // Collection menu (shop goods, storage lists): state +0x1AC (struct collection_menu); input context at contents+4 as the menus.
            v.state = m.get(ptr+0x1AC); v.selected = m.get(ptr+0xC0); v.visible = m.get(ptr+0xC4); v.page = m.get(ptr+0xCC); v.pages = m.get(ptr+0xD0); v.count = m.get(ptr+0xD4);
            if (std::getenv("EOS_UI_COLL_TRACE")) std::fprintf(stderr,"COLL f=%llu slot=%d state=%u sel=%u visible=%u page=%u pages=%u count=%u flags=%x\n",(unsigned long long)frame,i,
                v.state,v.selected,v.visible,v.page,v.pages,v.count,m.get(ptr+0x14));
            // Waiting for input in state 3 (4 = picked, 7 = submenu open over it, 6 = closing). As the bag list: rows = the journal's lines after
            // the title, `selected` indexes them on the page; the router moves the guest cursor with Up/Down and presses A, pages with Left/Right.
            // Unlike the bag list, `visible` (+0xC4) is the row count of the current page (1 on the storage bag's page 2/2 with 9 items).
            const auto lines = Snapshot::dialogue_lines(v);
            const size_t on_page = lines.size() > 1 ? lines.size()-1 : 0;
            if (m.ok && v.state == 3 && valid == 2 && !v.text.unsupported && v.pages >= 1 && v.pages <= 64 && v.page < v.pages
                && v.visible >= 1 && v.visible <= 16 && on_page == v.visible && v.selected < on_page && v.count >= on_page) {
                for (size_t r = 0; r < on_page; ++r) {
                    Row row; row.label = lines[1+r]; row.enabled = true; row.identity = identity(row); v.rows.push_back(std::move(row));
                }
                v.actionable = true;
            }
        } else if (v.kind == Kind::Alert) {
            v.state = m.get(ptr+4);  // 0 idle, 1 opening, 2 shown/next message, 3 scrolling, 4-5 closing
        } else if (v.kind == Kind::Dialogue) {
            v.state = m.get(ptr+4);
            const auto box = m.get(w+9,1); v.frameless = box == 0xFA || box == 0xFB;
            const auto start = m.get(ptr+0x94), cursor = m.get(ptr+0x98);
            if (v.state == 2 && start == ptr+0x128 && cursor >= start && cursor <= start+1024) v.reveal_offset = int(cursor-start);
            if (v.reveal_offset >= 0) {
                const uint32_t end = start + 1024;
                const auto at = [&](uint32_t a) { return a < end ? uint8_t(m.get(a,1)) : uint8_t(0); };
                const auto stop = [](uint8_t b) { return b == 0 || b == ' ' || b < 0x20 || (b >= 0x80 && b < 0xA0); };
                uint32_t from = cursor;  // the word's start: back over letters and whole tags
                while (from > start) {
                    const uint8_t b = at(from - 1);
                    if (b == ']') { uint32_t o = from - 1; while (o > start && at(o) != '[' && from - o < 32) --o; if (at(o) != '[') break; from = o; continue; }
                    if (stop(b)) break;
                    --from;
                }
                for (uint32_t a = from; a < end; ++a) {
                    const uint8_t b = at(a);
                    if (b == '[') {  // a tag ([CS:x], [CR], ...): skipped; a tag that is not closed ends the word
                        uint32_t e = a + 1; while (e < end && e < a + 32 && at(e) != ']' && at(e) != 0) ++e;
                        if (at(e) != ']') break;
                        a = e; continue;
                    }
                    if (stop(b)) break;
                    if (b < 0x80) v.typing_word += char(b);
                    else { v.typing_word += char(0xC0 | (b >> 6)); v.typing_word += char(0x80 | (b & 0x3F)); }  // Latin-1
                }
                {   // the text as pages of lines (Window::text_lines)
                    Window::TextLine line; int page = 0; bool speaker = false;
                    const auto finish = [&] { v.text_lines.push_back(line); line = {}; line.page = page; };
                    for (uint32_t a = start; a < end; ++a) {
                        if (v.cursor_page < 0 && a >= cursor) v.cursor_page = page;
                        const uint8_t b = at(a);
                        if (b == 0) break;
                        if (b == '[') {
                            uint32_t e = a + 1; std::string tag;
                            while (e < end && e < a + 32 && at(e) != ']' && at(e) != 0) tag += char(at(e++));
                            if (at(e) != ']') { line.measurable = false; continue; }
                            a = e;
                            const std::string name = tag.substr(0, tag.find(':'));
                            if (name == "STS") speaker = true;
                            else if (name == "STE") speaker = false;
                            else if (name == "CN") line.centred = true;
                            else if (name == "C" || name == "P") {
                                finish(); ++page; line.page = page;
                                if (at(a + 1) == '\n') ++a;  // (the line break after a page end belongs to it)
                            }
                            else if (name != "CS" && name != "CR" && name != "K" && name != "W" && name != "R" && !speaker) line.measurable = false;
                            continue;
                        }
                        if (speaker) continue;
                        if (b == '\n') { finish(); continue; }
                        if (b < 0x20) continue;
                        if (b < 0x80) line.plain += char(b);
                        else if (b >= 0xA0 && b != 0xBD && b != 0xBE) { line.plain += char(0xC0 | (b >> 6)); line.plain += char(0x80 | (b & 0x3F)); }
                        else { line.measurable = false; if (b >= 0x80 && b < 0xA0) ++a; }  // (0x81..: two-byte symbols; 0xBD/0xBE: ROM-font signs)
                    }
                    if (v.cursor_page < 0) v.cursor_page = page;
                    if (!line.plain.empty() || line.centred) finish();
                }
                if (std::getenv("EOS_UI_PAGE_TRACE")) {  // testing: the dialogue's whole text when it changes
                    static std::string last; std::string all;
                    for (uint32_t a = start; a < end && at(a); ++a) { const uint8_t b = at(a); char t[6]; std::snprintf(t, sizeof t, b >= 32 && b < 127 ? "%c" : "<%02x>", int(b)); all += t; }
                    if (all != last) { last = all; std::fprintf(stderr, "PAGE %s\n", all.c_str()); } }
                if (std::getenv("EOS_UI_WORD_TRACE")) std::fprintf(stderr, "WORD at=%d '%s'\n", v.reveal_offset, v.typing_word.c_str());
            }
        } else if (v.kind == Kind::Portrait) {
            v.state = m.get(ptr+4);
            // Loading (state 2): the params being loaded are the pending set (+0x18, flags +0x24..; the shown set +0x8 is still the
            // previous speaker), so the port can show the new picture in that frame already.
            const uint32_t at = v.state == 2 ? 0x18 : 0x8;
            const auto p = m.get(ptr+at); v.portrait = p & 0xFFFF; v.expression = (p>>16)&255; v.portrait_layout = p>>24;
            v.portrait_try_flip = m.get(ptr+at+0xC,1) != 0;
            v.portrait_has_flip = m.get(ptr+at+0xD,1) != 0;
            v.portrait_flip = m.get(ptr+at+0xE,1) != 0;
            v.portrait_allow_default = m.get(ptr+at+0xF,1) != 0;
            v.portrait_asset_candidate = v.state == 3 && m.get(ptr+0x29,1) == 0;
        } else if (v.kind == Kind::Text) {
            // The name-entry keyboard and its field: text_box callback (+4) in the keyboard code (EU SetupAndShowKeyboard 0x02036AA8 up to
            // DigitInputMenuInit 0x0203975C), set at creation. Drawn natively like other TextBoxes, plus their cursor from the input context.
            const uint32_t cb = m.get(ptr+4);
            v.interactive = cb >= 0x02036AA8 && cb < 0x0203975C;
            // The job lists' summary box (EU CreateJobSummary 0x02069B98 -> callback 0x0206A058; the other job details box, EU
            // 0x02069B28 -> 0x02069E84).
            v.mission_details = cb == 0x0206A058 || cb == 0x02069E84;
            // The Recycle Shop's item name, Trade Requirement and Info boxes (EU overlay functions at +8; +4 is 0).
            const uint32_t draw = m.get(ptr+8);
            v.side_box = !cb && (draw == 0x0238C40C || draw == 0x0238C580 || draw == 0x0238C5F4);
            // A team member's summary beside a team list: its header and stats boxes.
            v.side_merged = cb == 0x0203D118 || cb == 0x0203D2C8;  // (user, 2026-12-07: as one window)
            v.side_box |= v.side_merged;
            if (v.interactive) {
                const uint32_t ctx = 0x022A845C + uint32_t(i) * 0x30;
                auto& ic = v.input_cursor;
                ic.kind = m.get(ctx+4); ic.x = int32_t(m.get(ctx+0xC)); ic.y = int32_t(m.get(ctx+0x10));
                ic.shown = m.get(ctx,1) != 0 && m.get(ctx+0x2A,1) == 0 && (ic.kind == 3 || ic.kind == 5);
            }
        }
        if (!m.ok) { v.actionable = false; v.drawable = false; v.portrait_asset_candidate = false;v.text={};v.text.unsupported=true;
            v.transferred.reset();v.raster_current=false;
            v.kind = Kind::Unknown; v.fallback = "bounded read failed"; m.ok = true; }
        if (v.kind == Kind::SimpleMenu || v.kind == Kind::ParentMenu || v.kind == Kind::AdvancedMenu || v.kind == Kind::Inventory) {
            const uint32_t ctx = 0x022A845C + uint32_t(i) * 0x30;
            auto& gc = v.game_cursor;
            gc.kind = m.get(ctx+4); gc.x = int32_t(m.get(ctx+0xC)); gc.y = int32_t(m.get(ctx+0x10));
            gc.shown = m.get(ctx,1) != 0 && m.get(ctx+0x2A,1) == screen && (gc.kind == 1 || gc.kind == 2);
            if (!m.ok) { gc = {}; m.ok = true; }
            if (std::getenv("EOS_UI_CURSOR_TRACE")) std::fprintf(stderr,"GCUR f=%llu slot=%d fn=%08x shown=%d kind=%u at=%d,%d win=%d,%d sel=%u lines=%zu\n",
                (unsigned long long)frame,i,fn,int(gc.shown),gc.kind,gc.x,gc.y,v.x,v.y,v.selected,Snapshot::dialogue_lines(v).size());
        }
        if (std::getenv("EOS_UI_WIN_TRACE")) {  // testing: every window per snapshot: kind, state, rect, header bytes +0x9..+0x17, text-map serial
            std::string hdr; for (uint32_t k = 9; k < 0x18; ++k) { char t[4]; std::snprintf(t,sizeof t,"%02x",unsigned(m.get(w+k,1))); hdr += t; }
            std::fprintf(stderr,"WIN f=%llu slot=%d fn=%08x kind=%s state=%u rect=%d,%d,%dx%d prio=%d hdr=%s map=%llu cur=%d c4=%08x c8=%08x\n",(unsigned long long)frame,i,fn,
                kind_name(v.kind),v.state,v.x/8,v.y/8,v.width/8,v.height/8,v.priority,hdr.c_str(),(unsigned long long)(v.text_map?v.text_map->serial:0),int(v.text_map_current),
                m.get(ptr+4),m.get(ptr+8));
        }
        if(decorate)decorate(v);
        out->windows.push_back(std::move(v));
    }
    stack_plain_menus(*out);
    return out;
}
void Router::cancel() { pending_ = false; pulses_ = 0; }
bool Router::request(const Snapshot& s, const Action& a) {
    cancel();
    if (!matches(s,a)) return false;
    action_ = a; deadline_ = s.frame+90; next_pulse_ = s.frame+1; pending_ = true; return true;
}
Sample Router::resolve(const Snapshot& s, Sample in, bool application, bool release, bool replay) {
    if (replay) { cancel(); return in; } // input is already the recorded final DS stream
    if (application || release) { cancel(); return {}; }
    if (!pending_) return in;
    if (in.held || in.pressed || in.touch || in.ax || in.ay || s.frame > deadline_ || !matches(s,action_)) { cancel(); return in; }
    // Neutral frames are mandatory between ordinary key pulses. Re-check guest selection each time.
    if (s.frame < next_pulse_) return {};
    if (++pulses_ > 16) { cancel(); return {}; }
    const auto& w = *s.target();
    if (action_.row == kPagePrev || action_.row == kPageNext || action_.row == kClose) {  // pages: D-pad Right = bit 4 (16) / Left = bit 5 (32); close: B = bit 1 (2); one press, then neutral
        const uint32_t b = action_.row == kClose ? 2u : action_.row == kPageNext ? 16u : 32u;
        cancel(); return {b, b, false, 0, 0};
    }
    const uint32_t bit = w.selected == action_.row ? 1u : w.selected < action_.row ? 128u : 64u;
    next_pulse_ = s.frame+4;
    if (bit == 1) cancel();
    return {bit, bit, false, 0, 0};
}
bool Panel::contains(float px, float py) const { return px >= x && py >= y && px < x+width && py < y+height; }
Panel panel(int w, int h, int rows) {
    const int width = std::min(300, std::max(160,w-16));
    return {std::max(0,w-width-8), 8, width, std::min(std::max(64,h-16), 104 + rows*28)};
}
}
namespace eos::native_ui {
Kind window_kind(uint32_t fn) { return classify(fn); }
}
