#include "game_ui.hpp"
#include "host.hpp"
#include "ui.hpp"
#include "game_brightness.hpp"
#include "game_animation.hpp"
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
namespace ui::game_ui {
namespace {
std::mutex mutex;
std::shared_ptr<const Snapshot> latest, displayed;
Panel displayed_panel{};
bool panel_visible = false;
bool diagnostic = false;
std::optional<Action> queued;
PortraitView portrait_view;
std::array<Placement, eos::native_ui::kRichPanels> rich_menu_placement;
Placement moves_placement, alert_placement, collection_placement, advanced_placement, info_placement;
std::array<SideBox,kSideBoxes> side_boxes;
PortraitView side_portrait;
Placement side_panel;
std::string info_source;
bool captured = false;
bool backdrop = false;
bool smooth_font = false;
int menu_style = 3;  // MenuStyle::Rim
Placement placement, dialogue_placement, list_placement; std::vector<Placement> text_placement;
const std::string source = [] { std::string s = R"(<rml><head><link type="text/rcss" href="res/rml/theme.rcss"/><link type="text/rcss" href="res/rml/native_ui.rcss"/></head><body><div id="native-backdrop"/><div id="native-info"/><div id="native-ui-panel"><div id="native-ui-summary"/><div id="native-ui-status"/>
@@DROWS@@
</div>
<div id="native-list"><div id="native-list-title"/><div id="native-list-0" class="native-list-row"/><div id="native-list-1" class="native-list-row"/><div id="native-list-2" class="native-list-row"/><div id="native-list-3" class="native-list-row"/><div id="native-list-4" class="native-list-row"/><div id="native-list-5" class="native-list-row"/><div id="native-list-6" class="native-list-row"/><div id="native-list-7" class="native-list-row"/><div id="native-list-8" class="native-list-row"/><div id="native-list-9" class="native-list-row"/><div id="native-list-10" class="native-list-row"/><div id="native-list-11" class="native-list-row"/><div id="native-list-12" class="native-list-row"/><div id="native-list-13" class="native-list-row"/><div id="native-list-14" class="native-list-row"/><div id="native-list-15" class="native-list-row"/><div id="native-list-page"/><div id="native-list-prev" class="native-list-arrow">&lt;</div><div id="native-list-next" class="native-list-arrow">&gt;</div><div id="native-list-cur">&#xe037;</div></div>
<div id="native-dlg"><div class="dlg-plate"/><div class="dlg-box"/><div id="native-dlg-text"/><div id="native-dlg-name"/><div id="native-dlg-next"/></div><div id="native-portrait"/><div id="native-moves"></div><div id="native-alert"></div><div id="native-moves-prev" class="native-moves-arrow">&lt;</div><div id="native-moves-next" class="native-moves-arrow">&gt;</div>
<div id="native-coll"></div><div id="native-coll-prev" class="native-moves-arrow">&lt;</div><div id="native-coll-next" class="native-moves-arrow">&gt;</div>
<div id="native-moves-close" class="native-moves-arrow"/><div id="native-coll-close" class="native-moves-arrow"/>
<div id="native-adv"></div><div id="native-adv-prev" class="native-moves-arrow">&lt;</div><div id="native-adv-next" class="native-moves-arrow">&gt;</div><div id="native-adv-close" class="native-moves-arrow"/>
<div id="native-rmenu"></div><div id="native-rmenu-prev" class="native-moves-arrow">&lt;</div><div id="native-rmenu-next" class="native-moves-arrow">&gt;</div><div id="native-rmenu-close" class="native-moves-arrow"/><div id="native-rmenu1"></div><div id="native-rmenu1-prev" class="native-moves-arrow">&lt;</div><div id="native-rmenu1-next" class="native-moves-arrow">&gt;</div><div id="native-rmenu1-close" class="native-moves-arrow"/><div id="native-rmenu2"></div><div id="native-rmenu2-prev" class="native-moves-arrow">&lt;</div><div id="native-rmenu2-next" class="native-moves-arrow">&gt;</div><div id="native-rmenu2-close" class="native-moves-arrow"/>
<div id="native-txt0" class="native-txt"/><div id="native-txt1" class="native-txt"/><div id="native-txt2" class="native-txt"/><div id="native-txt3" class="native-txt"/><div id="native-txt4" class="native-txt"/><div id="native-txt5" class="native-txt"/><div id="native-side-panel" class="native-txt"/><div id="native-side0" class="native-txt"/><div id="native-side1" class="native-txt"/><div id="native-side2" class="native-txt"/><div id="native-side-portrait"/>
<div id="native-yn">@@NROWS@@<div id="native-yn-cur">&#xe037;</div></div>
</body></rml>)"; 
  std::string d, n; for (uint32_t i = 0; i < kMaxRows; ++i) { d += "<div id=\"native-ui-row-"+std::to_string(i)+"\" class=\"native-ui-row\"/>"; n += "<div id=\"native-yn-"+std::to_string(i)+"\" class=\"native-yn-row\"/>"; }
  s.replace(s.find("@@DROWS@@"),9,d); s.replace(s.find("@@NROWS@@"),9,n); return s; }();
std::string css_colour(uint16_t bgr555) {
    char b[8];
    const auto c = [&](int shift) { const int v = (bgr555 >> shift) & 31; return (v << 3) | (v >> 2); };
    std::snprintf(b, sizeof b, "#%02x%02x%02x", c(0), c(5), c(10));
    return b;
}
std::string escape(const std::string& s) {
    std::string t; for (char ch : s) { if (ch == '&') t += "&amp;"; else if (ch == '<') t += "&lt;"; else if (ch == '>') t += "&gt;"; else t += ch; }
    return t;
}
// An icon's pixels in the window palette as a UI image; index 0 is the empty window background (transparent). Returns the source name.
std::string icon_source(const IconAsset& a, const std::array<uint16_t,256>& palette) {
    uint64_t h = 14695981039346656037ull;
    const auto mix = [&](uint32_t v) { h = (h ^ v) * 1099511628211ull; };
    mix(a.width); mix(a.height);
    for (uint8_t p : a.pixels) { mix(p); mix(palette[p]); }
    char id[24]; std::snprintf(id, sizeof id, "%016llx", (unsigned long long)h);
    if (!has_ui_image(id)) {
        std::vector<uint8_t> rgba(size_t(a.width) * a.height * 4, 0);
        for (size_t i = 0; i < a.pixels.size() && i < size_t(a.width) * a.height; ++i) {
            if (!a.pixels[i]) continue;
            const uint16_t c = palette[a.pixels[i]];
            const auto ch = [&](int shift) { const int v = (c >> shift) & 31; return uint8_t((v << 3) | (v >> 2)); };
            rgba[i*4] = ch(0); rgba[i*4+1] = ch(5); rgba[i*4+2] = ch(10); rgba[i*4+3] = 255;
        }
        set_ui_image(id, a.width, a.height, std::move(rgba));
    }
    return std::string("uiimg:") + id;
}
// A ROM font glyph as a UI image in palette colour `colour` (for symbols the host font lacks, e.g. the male/female signs).
std::string glyph_source(const GlyphAsset& a, uint16_t colour) {
    char id[40]; std::snprintf(id, sizeof id, "g%04x-%u-%u-%04x", a.code(), a.mode, a.height, colour);
    if (!has_ui_image(id)) {
        const int w = std::max<int>(1, a.advance()), h = std::max<int>(1, a.height);
        const auto cov = a.coverage();
        const auto ch = [&](int shift) { const int v = (colour >> shift) & 31; return uint8_t((v << 3) | (v >> 2)); };
        std::vector<uint8_t> rgba(size_t(w) * h * 4, 0);
        for (int y = 0; y < h && y < 12; ++y) for (int x = 0; x < w && x < 12; ++x) if (cov[y*12+x]) {
            uint8_t* p = &rgba[(size_t(y)*w+x)*4]; p[0] = ch(0); p[1] = ch(5); p[2] = ch(10); p[3] = 255;
        }
        set_ui_image(id, w, h, std::move(rgba));
    }
    return std::string("uiimg:") + id;
}
// A window's glyph journal as RML rows (key: glyph row y in DS px), in the window palette (8bpp: glyph colours and icon pixels are
// palette indices): coloured text runs and icons in x order, icons joined to the nearest glyph row. Glyphs the host font cannot show
// (male/female signs, unknown codes) are drawn from the ROM font bitmap. `s` = host px per DS px for icons and bitmap glyphs.
// A gap of more than `gap` DS px between glyphs (spaces are glyphs too) starts a new item.
struct RowItem { int x; std::string rml; bool text = false; int end = 0; int icon = -1; bool blank = false; std::string plain; };
bool is_number(const std::string& s) { return !s.empty() && s.find_first_not_of("0123456789,") == std::string::npos; }
bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool splits_a_number(const std::string& left, const std::string& right) {  // "…1," | "000…"
    return left.size() > 1 && left.back() == ',' && is_digit(left[left.size()-2]) && !right.empty() && is_digit(right.front());
}
// `split`: {row y, x}: on that row an item also ends before the first glyph at or right of x (the entry caret goes there).
std::map<int, std::vector<RowItem>> rich_rows(const Window& w, const std::array<uint16_t,256>& palette, float s, int gap = 6, std::pair<int,int> split = {-1, 0}) {
    const auto px = [&](float v) { return std::to_string(int(v * s)) + "px"; };
    std::map<int, std::vector<RowItem>> rows;
    std::map<int, std::vector<const GlyphAtom*>> glyphs;
    for (const auto& g : w.text.glyphs) glyphs[g.y].push_back(&g);
    for (auto& [y, atoms] : glyphs) {
        std::stable_sort(atoms.begin(), atoms.end(), [](auto* a, auto* b) { return a->x < b->x; });
        RowItem cur; std::string text; int colour = -1, end = 0;
        // (RmlUi drops a whitespace-only span: e.g. the space after a speaker's colon icon before a coloured number; keep it as U+00A0)
        const auto flush = [&] { if (colour >= 0) { cur.blank = text.find_first_not_of(' ') == std::string::npos;
            if (cur.blank) { std::string t; for (size_t i = 0; i < text.size(); ++i) t += "\u00a0"; text = t; }
            cur.rml = "<span style='color:"+css_colour(palette[colour])+"'>"+escape(text)+"</span>"; cur.text = true; cur.end = end; cur.plain = text; rows[y].push_back(cur); } colour = -1; text.clear(); };
        for (const auto* g : atoms) {
            const uint32_t c = g->requested_code;
            if (c < 0x20 || c == 0x7F) continue;  // 0x7F: blank digit-width padding (right-aligned prices); the number keeps its own x
            const std::string u = glyph_utf8(c);
            if ((c == 0xBD || c == 0xBE || u == "?") && c != '?' && g->asset) {
                flush();
                rows[y].push_back({g->x, "<div class='icon' style='width:"+px(g->asset->advance())+";height:"+px(g->asset->height)
                    + ";decorator:image("+glyph_source(*g->asset,palette[g->colour])+" fill)'/>", false, g->x + g->advance});
                end = g->x + g->advance; continue;
            }
            if (colour >= 0 && (g->colour != colour || g->x > end + gap || (y == split.first && cur.x < split.second && g->x >= split.second))) flush();
            if (colour < 0) { cur = {g->x, {}}; colour = g->colour; }
            text += u; end = g->x + g->advance;
        }
        flush();
    }
    for (const auto& g : w.text.icons) if (g.asset) {
        int y = g.y, best = 7;
        for (const auto& [ry, items] : rows) if (std::abs(ry - g.y) < best) { best = std::abs(ry - g.y); y = ry; }
        if (g.index == 35) {  // the game's check mark (a move the team member uses; 34 is its blank place): a round badge in the UI's green
            const int d = std::max(1, int(std::lround(8 * s)));
            rows[y].push_back({g.x, "<div class='icon ui-check' style='width:"+std::to_string(d)+"px;height:"+std::to_string(d)+"px;line-height:"
                + std::to_string(d)+"px;font-size:"+std::to_string(int(d * 0.8f))+"px;margin-top:"+px(1)+"'>&#xe5ca;</div>", false, g.x + g.asset->width, int(g.index)});
            continue;
        }
        rows[y].push_back({g.x, "<div class='icon' style='width:"+px(g.asset->width)+";height:"+px(g.asset->height)
            + ";decorator:image("+icon_source(*g.asset,palette)+" fill)'/>", false, g.x + g.asset->width, int(g.index)});
    }
    for (auto& [y, items] : rows) {
        std::stable_sort(items.begin(), items.end(), [](const RowItem& a, const RowItem& b) { return a.x < b.x; });
        // The game pads a thousands comma to a digit's width: "1," and "000" are one number, not two columns.
        for (size_t i = 1; i < items.size();) {
            RowItem &a = items[i-1], &b = items[i];
            if (a.text && b.text && splits_a_number(a.plain, b.plain) && b.x - a.end <= 4)
                a.rml += b.rml, a.plain += b.plain, a.end = b.end, items.erase(items.begin() + i);
            else ++i;
        }
    }
    return rows;
}
// Positioned RML at `s` host px per DS px: separator lines, then one line per glyph row starting at the row's first x, its runs and
// icons flowing inline (the host font is narrower than the DS font, so absolute run positions would leave gaps). With `columns`
// every item placed apart by the game (more than 2 px gap: table columns, the digits of a number box) keeps its own DS x.
// `centre`: a row that is one line the game centred in the window (equal margins) stays centred (the host font is narrower).
// `caret`: {row y, x, line y}: the name entry's caret, inline before the first item at or right of x on that row (after the last one
// otherwise; at x above the entry line when the row is empty), so it stays with the host font's narrower text.
struct Caret { int row = -1, x = 0, line = 0; };
std::string rich_html(const Window& w, const std::array<uint16_t,256>& palette, float s, bool columns = false, bool centre = false, Caret caret = {}) {
    std::string html;
    const auto px = [&](float v) { return std::to_string(int(v * s)) + "px"; };
    for (const auto& r : w.text.rules) {
        html += "<div class='rule' style='left:"+px(r.x)+";top:"+px(r.y)+";width:"+px(r.width)+";height:"+px(1)+";background:"+css_colour(palette[r.colour])+"'/>";
        html += "<div class='rule' style='left:"+px(r.x)+";top:"+px(r.y+1)+";width:"+px(r.width)+";height:"+px(1)+";background:"+css_colour(palette[0x13])+"'/>";
    }
    const std::string ibeam = "<span class='kb-ibeam' style='height:"+px(10)+"'/>";
    const auto rows = rich_rows(w, palette, s, columns ? 2 : 6, {caret.row, caret.x});
    if (caret.row >= 0 && !rows.count(caret.row))
        html += "<div class='run' style='left:"+px(caret.x)+";top:"+px(caret.line-12)+";font-size:"+px(11)+"'>"+ibeam+"</div>";
    // The Job Summary's password rows: every letter centred on its own place, as the player has to read and copy them.
    const auto spaced = w.mission_details ? Snapshot::spaced_rows(w) : std::set<int>{};
    for (const auto& g : w.text.glyphs)
        if (spaced.count(g.y) && g.requested_code > 0x20 && g.requested_code != 0x7F)
            html += "<div class='run' style='left:"+px(g.x + (g.advance - 12) / 2.0f)+";width:"+px(12)+";text-align:center;top:"+px(g.y-1)+";font-size:"+px(11)
                + ";color:"+css_colour(palette[g.colour])+"'>"+escape(glyph_utf8(g.requested_code))+"</div>";
    for (const auto& [y, items] : rows) {
        if (spaced.count(y)) continue;
        if (y == caret.row) {  // one line from the row's first item: runs, the caret at its place
            html += "<div class='run' style='left:"+px(items.front().x)+";top:"+px(y-1)+";font-size:"+px(11)+"'>";
            bool placed = false;
            for (size_t i = 0; i < items.size(); ++i) {
                const auto& it = items[i];
                // (spaced entry places, the friend code's digits: each at the game's x; a name's letters touch and stay one line)
                if (i && it.x > items[i-1].end + 3) html += "</div><div class='run' style='left:"+px(it.x)+";top:"+px(y-1)+";font-size:"+px(11)+"'>";
                if (!placed && it.x >= caret.x) { html += ibeam; placed = true; }
                html += it.rml;
            }
            html += (placed ? "" : ibeam) + std::string("</div>");
            continue;
        }
        bool joined = !items.empty();
        for (size_t i = 1; i < items.size(); ++i) joined = joined && items[i].x <= items[i-1].end + 2;
        if (centre && joined && items.front().x >= 8 && std::abs(items.front().x - (w.width - items.back().end)) <= 4) {
            html += "<div class='run' style='left:0px;width:"+px(w.width)+";text-align:center;top:"+px(y-1)+";font-size:"+px(11)+"'>";
            for (const auto& it : items) html += it.rml;
            html += "</div>";
            continue;
        }
        if (columns) {  // items that follow each other without a gap (a colour change) share one positioned line
            // An amount alone on its row at the right edge (the money box) ends where the game's does: right-aligned. Not in
            // rows with more on them (price lists, "1/ 16"): there the game's end lies on the native window's border.
            const auto& first = items.front();
            if (items.size() == 1 && first.text && first.plain.size() > 1 && is_number(first.plain) && w.width - first.end <= 12) {
                html += "<div class='run' style='left:0px;width:"+px(first.end)+";text-align:right;top:"+px(y-1)+";font-size:"+px(11)+"'>"+first.rml+"</div>";
                continue;
            }
            for (size_t i = 0; i < items.size(); ++i) {
                // (an options menu's arrows stand at the game's x: a long value ("Use anywhere") reaches its right arrow, and the narrower
                // host font would pull the arrow out of its column)
                const bool pinned = w.fn == 0x0202D90C && items[i].icon >= 0;
                if (i == 0 || pinned || items[i].x > items[i-1].end + 2) html += std::string(i ? "</div>" : "")+"<div class='run' style='left:"+px(items[i].x)+";top:"+px(y-1)+";font-size:"+px(11)+"'>";
                html += items[i].rml;
            }
            html += "</div>";
            continue;
        }
        html += "<div class='run' style='left:"+px(items.front().x)+";top:"+px(y-1)+";font-size:"+px(11)+"'>";
        for (const auto& it : items) html += it.rml;
        html += "</div>";
    }
    return html;
}
// The name-entry boxes' input cursor (the guest's OBJ cursor is skipped for claimed windows): kind 3 = the letter arrow at the left of the
// selected key -> a slanted green bar behind that key (the run right of the arrow on its row); kind 5 = the entry caret (the guest's
// up-triangle under the insertion point): see entry_caret. Positions are screen DS px: drawn in the box that contains them.
std::string input_cursor_html(const Window& w, const Window::InputCursor& ic, const std::array<uint16_t,256>& palette, float s) {
    const auto px = [&](float v) { return std::to_string(int(v * s)) + "px"; };
    const int cx = ic.x - w.x, cy = ic.y - w.y;
    // (the arrow of the left column, ABC..END, stands left of the keyboard window; the caret's point is just above its y)
    const int py = ic.kind == 5 ? cy - 4 : cy;
    if (!w.interactive || !ic.shown || cx < -16 || cx >= w.width || py < 0 || py >= w.height) return {};
    if (ic.kind != 3) return {};
    int left = cx + 7, right = cx + 16, top = cy, dist = 7;  // no key found (blank cell): a key-sized bar right of the arrow
    for (const auto& [ry, items] : rich_rows(w, palette, s, 2))
        for (const auto& it : items) if (std::abs(ry - cy) < dist && it.x >= cx + 2 && it.x <= cx + 22) {
            left = it.x - 3; right = std::max(it.end, it.x + 7) + 3; top = ry; dist = std::abs(ry - cy); break;
        }
    return "<div class='kb-sel' style='left:"+px(left)+";top:"+px(top-2)+";width:"+px(right-left)+";height:"+px(14)+"'/>";
}
// A number entry's selected digit (the guest's up / down arrows around it are OBJ cursors, skipped for claimed windows): the menus'
// green bar behind the glyph at the cursor's place.
std::string digit_cursor_html(const Window& w, float s) {
    const auto px = [&](float v) { return std::to_string(int(v * s)) + "px"; };
    if (!w.digit_cursor.shown) return {};
    const int cx = w.digit_cursor.x - w.x, cy = w.digit_cursor.y - w.y;
    const eos::native_ui::GlyphAtom* best = nullptr;
    int distance = 16;
    for (const auto& g : w.text.glyphs) {
        const int d = std::abs(g.x - cx) + std::abs(g.y - cy) / 2;
        if (g.requested_code >= '0' && g.requested_code <= '9' && std::abs(g.x - cx) <= 8 && d < distance) best = &g, distance = d;
    }
    if (!best) return {};
    return "<div class='kb-sel' style='left:"+px(best->x-3)+";top:"+px(best->y-2)+";width:"+px(12)+";height:"+px(14)+"'/>";
}
// The entry caret (kind 5) in `w`: the insertion point is the guest triangle's x (its tip, x+1); the name is the glyph row above the
// entry line (the rule under it) and the caret goes before the first glyph at or right of x-1 (Caret: inline in that row).
Caret entry_caret(const Window& w, const Window::InputCursor& ic) {
    const int cx = ic.x - w.x, cy = ic.y - w.y;
    if (!w.interactive || !ic.shown || ic.kind != 5 || cx < 0 || cx >= w.width || cy - 4 < 0 || cy - 4 >= w.height) return {};
    int line = cy - 6;
    bool ruled = false;
    for (const auto& r : w.text.rules) if (cx + 1 >= r.x && cx + 1 <= r.x + r.width) line = r.y, ruled = true;
    // (without an entry line, the friend code's spaced digits, the triangle is under the middle of the digit it edits: the caret goes
    // before that digit)
    Caret c; c.x = ruled ? cx - 1 : cx - 5; c.line = line; c.row = std::max(0, line - 11);
    int best = -1;
    for (const auto& g : w.text.glyphs) if (g.y + 8 <= line && g.y > best) best = g.y;
    if (best >= 0 && line - best <= 16) c.row = best;
    return c;
}
// The talk box's key-wait arrows as pixel images (mint fill, dark outline): "down" (9x6, end of a page) and "right" (5x9, inside the text).
std::string wait_arrow(bool down) {
    const char* id = down ? "dlg-down" : "dlg-right";
    if (!has_ui_image(id)) {
        const int W = down ? 9 : 5, H = down ? 6 : 9;
        // down: rows 0..4 of widths 7,5,3,1 inside an outline; right: the same triangle turned
        const auto fill = [&](int x, int y) { const int a = down ? y : x, b = down ? x : y;
            return a >= 1 && a <= 4 && std::abs(b - (down ? 4 : 4)) <= 4 - a; };
        std::vector<uint8_t> rgba(size_t(W) * H * 4, 0);
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
            const bool f = fill(x, y), edge = !f && (fill(x-1,y) || fill(x+1,y) || fill(x,y-1) || fill(x,y+1));
            if (!f && !edge) continue;
            uint8_t* p = &rgba[(size_t(y) * W + x) * 4];
            p[0] = f ? 0xE8 : 0x03; p[1] = f ? 0xF6 : 0x11; p[2] = f ? 0xD2 : 0x0B; p[3] = 255;
        }
        set_ui_image(id, W, H, std::move(rgba));
    }
    return std::string("uiimg:") + id;
}
// A large interface size: frames are thick enough to cut a small box's own text, so they go around the box instead.
bool thick_frames(Rml::Element* e) { return e->GetContext() && e->GetContext()->GetDensityIndependentPixelRatio() > 1.25f; }
// A window panel at its placement (Placement::outside: grown by its frame, known once the element has been laid out).
void place_box(Rml::Element* e, const Placement& p) {
    const float b = p.outside || thick_frames(e) ? e->GetClientLeft() : 0.0f;
    e->SetProperty("left",std::to_string(int(p.x-b))+"px"); e->SetProperty("top",std::to_string(int(p.y-b))+"px");
    e->SetProperty("width",std::to_string(int(p.w+2*b))+"px"); e->SetProperty("height",std::to_string(int(p.h+2*b))+"px");
}
void queue_page(const std::shared_ptr<const Snapshot>& s, bool next) {
    if (!s) return;
    const auto* w = s->target();
    if (!w || w->pages < 2) return;
    queued = Action{w->key,w->page,next ? kPageNext : kPagePrev,0};
}
void queue_close(const std::shared_ptr<const Snapshot>& s) {
    if (!s) return;
    if (const auto* w = s->target()) queued = Action{w->key,w->page,kClose,0};
}
void queue(const std::shared_ptr<const Snapshot>& s, int r) {
    if (!s || r < 0) return;
    const auto* w = s->target();
    if (!w || size_t(r) >= w->rows.size() || !w->rows[r].enabled) return;
    queued = Action{w->key,w->page,uint32_t(r),w->rows[r].identity};
}
}
void set_placement(const Placement& p,const Placement& d,const Placement& l,const std::vector<Placement>& t) { std::lock_guard lock(mutex); text_placement = t; placement = p; dialogue_placement = d; list_placement = l; }
void set_menu_style(int style) { std::lock_guard lock(mutex); menu_style = style; }
void set_smooth_font(bool smooth) { std::lock_guard lock(mutex); smooth_font = smooth; }
void set_backdrop(bool shown) { std::lock_guard lock(mutex); backdrop = shown; }
void set_moves_placement(const Placement& p) { std::lock_guard lock(mutex); moves_placement = p; }
void set_collection_placement(const Placement& p) { std::lock_guard lock(mutex); collection_placement = p; }
void set_rich_menu_placements(const std::array<Placement, eos::native_ui::kRichPanels>& p) { std::lock_guard lock(mutex); rich_menu_placement = p; }
void set_advanced_placement(const Placement& p) { std::lock_guard lock(mutex); advanced_placement = p; }
void set_item_info(const Placement& p, const std::string& html) { std::lock_guard lock(mutex); info_placement = p; info_source = html; }
void set_alert_placement(const Placement& p) { std::lock_guard lock(mutex); alert_placement = p; }
void set_side_boxes(const std::array<SideBox,kSideBoxes>& s, const Placement& panel) { std::lock_guard lock(mutex); side_boxes = s; side_panel = panel; }
void set_side_portrait(const PortraitView& v) { std::lock_guard lock(mutex); side_portrait = v; }
void set_portrait(const PortraitView& v) { std::lock_guard lock(mutex); portrait_view = v; }
void set_diagnostic(bool shown) { std::lock_guard lock(mutex); diagnostic = shown; }
void publish(std::shared_ptr<const Snapshot> s) { std::lock_guard lock(mutex); latest = std::move(s); if (!latest) queued.reset(); }
std::optional<Action> take_action() { std::lock_guard lock(mutex); auto a = queued; queued.reset(); return a; }
void clear_actions() { std::lock_guard lock(mutex); queued.reset(); }
bool pointer_captured() { return captured; }
void release_pointer() { captured = false; }
bool pointer(const SDL_Event& e, float ratio) {
    if ((e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP)
        && (!host::window() || e.button.windowID != SDL_GetWindowID(host::window()))) return false;
    if (e.type == SDL_EVENT_MOUSE_MOTION && (!host::window() || e.motion.windowID != SDL_GetWindowID(host::window()))) return false;
    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
        std::lock_guard lock(mutex);
        if (!displayed || !panel_visible) return false;
        const auto p = displayed_panel;
        const float x = e.button.x*ratio, y = e.button.y*ratio;
        if (!p.contains(x,y)) return false;
        captured = true;
        if (y >= p.y+104) queue(displayed,int((y-p.y-104)/28));
        return true;
    }
    if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT && captured) { captured = false; return true; }
    return e.type == SDL_EVENT_MOUSE_MOTION && captured;
}
Diagnostic::Diagnostic() : Document(source,true,DocumentScope::Overlay) {
    panel_ = mDocument->GetElementById("native-ui-panel");
    backdrop_ = mDocument->GetElementById("native-backdrop");
    info_ = mDocument->GetElementById("native-info");
    summary_ = mDocument->GetElementById("native-ui-summary"); status_ = mDocument->GetElementById("native-ui-status");
    native_ = mDocument->GetElementById("native-yn");
    native_cursor_ = mDocument->GetElementById("native-yn-cur");
    dialogue_ = mDocument->GetElementById("native-dlg");
    dialogue_text_ = mDocument->GetElementById("native-dlg-text"); dialogue_name_ = mDocument->GetElementById("native-dlg-name"); dialogue_next_ = mDocument->GetElementById("native-dlg-next"); portrait_ = mDocument->GetElementById("native-portrait");
    alert_ = mDocument->GetElementById("native-alert");
    for (auto [p, id] : {std::pair{&moves_panel_, "native-moves"}, std::pair{&coll_panel_, "native-coll"}, std::pair{&rmenu_panel_[0], "native-rmenu"}, std::pair{&rmenu_panel_[1], "native-rmenu1"}, std::pair{&rmenu_panel_[2], "native-rmenu2"}, std::pair{&adv_panel_, "native-adv"}}) {
        p->box = mDocument->GetElementById(id);
        p->prev = mDocument->GetElementById(std::string(id)+"-prev"); p->next = mDocument->GetElementById(std::string(id)+"-next");
        p->close = mDocument->GetElementById(std::string(id)+"-close");
        listen(p->close,Rml::EventId::Click,[this](Rml::Event& e) { if (!any_document_visible()) { std::lock_guard lock(mutex); queue_close(shown_); } e.StopPropagation(); });
        listen(p->prev,Rml::EventId::Click,[this](Rml::Event& e) { if (!any_document_visible()) { std::lock_guard lock(mutex); queue_page(shown_,false); } e.StopPropagation(); });
        listen(p->next,Rml::EventId::Click,[this](Rml::Event& e) { if (!any_document_visible()) { std::lock_guard lock(mutex); queue_page(shown_,true); } e.StopPropagation(); });
        // Row click areas (`.hit`, data-row = row on the page) are rebuilt with the panel's RML; the click bubbles up to the panel.
        listen(p->box,Rml::EventId::Click,[this](Rml::Event& e) {
            const int r = e.GetTargetElement() ? e.GetTargetElement()->GetAttribute<int>("data-row",-1) : -1;
            if (r >= 0 && !any_document_visible()) { std::lock_guard lock(mutex); queue(shown_,r); }
            e.StopPropagation();
        });
    }
    for (int i = 0; i < kTextBoxes; ++i) textbox_[i] = mDocument->GetElementById("native-txt"+std::to_string(i));
    for (int i = 0; i < kSideBoxes; ++i) side_[i] = mDocument->GetElementById("native-side"+std::to_string(i));
    side_portrait_ = mDocument->GetElementById("native-side-portrait");
    side_panel_ = mDocument->GetElementById("native-side-panel");
    list_ = mDocument->GetElementById("native-list"); list_cursor_ = mDocument->GetElementById("native-list-cur"); list_title_ = mDocument->GetElementById("native-list-title");
    list_page_ = mDocument->GetElementById("native-list-page");
    list_prev_ = mDocument->GetElementById("native-list-prev"); list_next_ = mDocument->GetElementById("native-list-next");
    listen(list_prev_,Rml::EventId::Click,[this](Rml::Event& e) { if (!any_document_visible()) { std::lock_guard lock(mutex); queue_page(shown_,false); } e.StopPropagation(); });
    listen(list_next_,Rml::EventId::Click,[this](Rml::Event& e) { if (!any_document_visible()) { std::lock_guard lock(mutex); queue_page(shown_,true); } e.StopPropagation(); });
    for (uint32_t i = 0; i < 16; ++i) {
        list_rows_[i] = mDocument->GetElementById("native-list-"+std::to_string(i));
        listen(list_rows_[i],Rml::EventId::Click,[this,i](Rml::Event& e) {
            if (!any_document_visible()) { std::lock_guard lock(mutex); queue(shown_,i); }
            e.StopPropagation();
        });
    }
    for (uint32_t i = 0; i < kMaxRows; ++i) native_rows_[i] = mDocument->GetElementById("native-yn-"+std::to_string(i));
    for (uint32_t i = 0; i < kMaxRows; ++i) {
        // A click on a native row is the same queued action as a click on the diagnostic row: the router turns it into ordinary DS input.
        listen(native_rows_[i],Rml::EventId::Click,[this,i](Rml::Event& e) {
            if (!any_document_visible()) { std::lock_guard lock(mutex); queue(shown_,i); }
            e.StopPropagation();
        });
        rows_[i] = mDocument->GetElementById("native-ui-row-"+std::to_string(i));
        listen(rows_[i],Rml::EventId::Click,[this,i](Rml::Event& e) {
            if (!any_document_visible()) { std::lock_guard lock(mutex); queue(shown_,i); }
            e.StopPropagation();
        });
    }
}
void Diagnostic::show() { if (mDocument) mDocument->Show(Rml::ModalFlag::None,Rml::FocusFlag::None,Rml::ScrollFlag::None); }
void Diagnostic::update() {
    { std::lock_guard lock(mutex); shown_ = latest; }
    bool diag; { std::lock_guard lock(mutex); diag = diagnostic; }
    set_display(panel_,shown_ && diag && !any_document_visible() ? Rml::Style::Display::Block : Rml::Style::Display::None);
    {   // Item details (item_info.hpp): beside the bag / shop list, placed and filled by main.cpp.
        Placement ip; std::string html; { std::lock_guard lock(mutex); ip = info_placement; html = info_source; }
        const bool on = shown_ && ip.valid && !html.empty() && !any_document_visible();
        set_display(info_,on ? Rml::Style::Display::Block : Rml::Style::Display::None);
        if (on) {
            info_->SetProperty("left",std::to_string(int(ip.x))+"px"); info_->SetProperty("top",std::to_string(int(ip.y))+"px");
            // (as tall as its text, at least ip.h, at most to the window's bottom)
            info_->SetProperty("width",std::to_string(int(ip.w))+"px"); info_->SetProperty("min-height",std::to_string(int(ip.h))+"px");
            info_->SetProperty("max-height",std::to_string(int(std::max(ip.h,float(host::context()->GetDimensions().y)-4.0f-ip.y)))+"px");
            info_->SetProperty("font-size",std::to_string(std::max(12,int(ip.pad)))+"px");
            if (html != info_html_) { info_html_ = html; info_->SetInnerRML(html); }
        }
    }
    if (!shown_) { set_display(backdrop_,Rml::Style::Display::None); std::lock_guard lock(mutex); panel_visible = false; displayed.reset(); return; }
    const auto* w = shown_->target();
    const auto dimensions = host::context()->GetDimensions();
    const auto p = panel(dimensions.x,dimensions.y,w ? int(w->rows.size()) : 0);
    { std::lock_guard lock(mutex); displayed = shown_; displayed_panel = p; panel_visible = diag && !any_document_visible(); }
    panel_->SetProperty("left",std::to_string(p.x)+"px"); panel_->SetProperty("top",std::to_string(p.y)+"px");
    panel_->SetProperty("width",std::to_string(p.width)+"px"); panel_->SetProperty("height",std::to_string(p.height)+"px");
    std::ostringstream text; text << "N1 observer | frame " << shown_->frame << "\n";
    for (const auto& v : shown_->windows) text << int(v.key.screen) << ':' << int(v.key.slot) << ' ' << kind_name(v.kind) << " g" << v.key.generation << "  ";
    set_text_content(summary_,text.str());
    Placement pl, talk; bool dim, smooth; int style;
    { std::lock_guard lock(mutex); pl = placement; talk = dialogue_placement; dim = backdrop; smooth = smooth_font; style = menu_style; }
    if (auto* body = mDocument; body->IsClassSet("smooth") != smooth) body->SetClass("smooth", smooth);
    static const char* const kStyleClass[] = {"ms-classic", "ms-soft", "ms-cards", "ms-rim", "ms-glass"};
    for (int i = 0; i < 5; ++i) if (mDocument->IsClassSet(kStyleClass[i]) != (i == style)) mDocument->SetClass(kStyleClass[i], i == style);
    set_display(backdrop_,dim && !any_document_visible() ? Rml::Style::Display::Block : Rml::Style::Display::None);
    const auto* nm = shown_->menu();
    const bool yn = nm && pl.valid && !nm->rows.empty() && !any_document_visible();
    set_display(native_,yn ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (yn) {
        if (!pl.outside && thick_frames(native_)) {  // (pl.h's 4 spare px hold the frame at 100 %; the rest goes around)
            const float extra = std::max(0.0f, native_->GetClientLeft() - 2.0f);
            pl.x -= extra; pl.y -= extra; pl.w += 2*extra; pl.h += 2*extra;
        }
        // Mirrors the DS window: same size, same row order; drawn from the snapshot only (labels, selection, enabled state).
        int rowh = int((pl.h-2*pl.pad-4)/int(nm->rows.size()));
        // Text size from the width scale (the box as if grown evenly), at most what the row height holds: a menu that could not grow in
        // height (4 rows under a money box) keeps the text size of the same menu with 3 rows.
        const float k = nm->width > 0 ? (pl.w-2*pl.pad) / float(nm->width) : 0.0f;
        const float even = k > 0 ? (nm->height*k-4) / float(nm->rows.size()) : float(rowh);
        // (job screens, Placement::outside: the group is scaled as one, so a menu's text is the text boxes' size, 11 per DS px,
        // as it is once another menu opens over it)
        const int font = std::max(12,int(std::min(pl.outside ? 11.0f*k : even*0.5f,rowh*0.72f)));
        // Every style but Classic: rows about 1.8x the text instead of the game's tall rows, the box shrunk to them. A box above
        // the talk box keeps its bottom edge (it stays anchored to the talk box), any other keeps its top.
        float top = pl.y, h = pl.h;
        if (style != 0) {
            rowh = std::min(rowh, int(font*1.8f));
            h = float(rowh*int(nm->rows.size())) + 2*pl.pad + 4;
            if (shown_->dialogue() && talk.valid && pl.y + pl.h <= talk.y + talk.h*0.5f) top = pl.y + pl.h - h - (style == 1 ? 0 : 10);  // (clear of the talk box's rims and shadow; Soft has none)
        }
        native_->SetProperty("left",std::to_string(int(pl.x))+"px"); native_->SetProperty("top",std::to_string(int(top))+"px");
        native_->SetProperty("width",std::to_string(int(pl.w))+"px"); native_->SetProperty("height",std::to_string(int(h))+"px");
        native_->SetProperty("padding",std::to_string(int(pl.pad))+"px");
        native_->SetProperty("font-size",std::to_string(font)+"px");
        // The Double rim style's arrow cursor at the selected row, bobbing in two steps on the game's frame counter.
        const bool cur = nm->cursor && nm->selected < nm->rows.size();
        native_cursor_->SetClass("on", cur);
        if (cur) {
            native_cursor_->SetProperty("top",std::to_string(int(pl.pad) + int(nm->selected)*rowh)+"px");
            native_cursor_->SetProperty("height",std::to_string(rowh)+"px"); native_cursor_->SetProperty("line-height",std::to_string(rowh)+"px");
            native_cursor_->SetProperty("left",std::to_string(int(pl.pad) + (shown_->frame/24%2 ? font/8 : 0))+"px");
        }
        for (uint32_t i = 0; i < kMaxRows; ++i) {
            set_display(native_rows_[i],i < nm->rows.size() ? Rml::Style::Display::Block : Rml::Style::Display::None);
            if (i >= nm->rows.size()) continue;
            native_rows_[i]->SetProperty("height",std::to_string(rowh)+"px"); native_rows_[i]->SetProperty("line-height",std::to_string(rowh)+"px");
            native_rows_[i]->SetClass("sel",nm->cursor && nm->selected == uint32_t(i));
            native_rows_[i]->SetClass("disabled",!nm->rows[i].enabled);
            // (in a span: the Cards style slants the row and turns its text back upright)
            if (native_rows_[i]->GetNumChildren() != 1 || native_rows_[i]->GetFirstChild()->GetTagName() != "span") native_rows_[i]->SetInnerRML("<span/>");
            set_text_content(native_rows_[i]->GetFirstChild(),nm->rows[i].label);
            // Cards: each row slanted and stepped along the slant inside the box (top row rightmost, all rows the same width);
            // the selected card steps out to the left.
            if (style == 2) {
                const int step = std::max(4, font*3/10), n = int(nm->rows.size()), at = int(i);
                const bool sel = nm->cursor && nm->selected == i;
                native_rows_[i]->SetProperty("margin-left",std::to_string((n-1-at)*step)+"px");
                native_rows_[i]->SetProperty("margin-right",std::to_string(at*step)+"px");
                native_rows_[i]->SetProperty("transform",sel ? "translateX(-"+std::to_string(step*3/2)+"px) skewX(-12deg)" : std::string("skewX(-12deg)"));
            } else for (const char* prop : {"margin-left","margin-right","transform"}) native_rows_[i]->RemoveProperty(prop);
        }
    }
    const auto* lst = shown_->list();
    Placement lp; { std::lock_guard lock(mutex); lp = list_placement; }
    set_display(list_,lst && lp.valid && !any_document_visible() ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (lst && lp.valid) {
        // Line 0 of the glyph journal is the title, the next `visible` lines are the rows of the current page (selection = index on page).
        const auto lines = Snapshot::dialogue_lines(*lst);
        const size_t nrows = std::min<size_t>(lines.size() > 0 ? lines.size()-1 : 0,16);
        list_->SetProperty("left",std::to_string(int(lp.x))+"px"); list_->SetProperty("top",std::to_string(int(lp.y))+"px");
        list_->SetProperty("width",std::to_string(int(lp.w))+"px"); list_->SetProperty("height",std::to_string(int(lp.h))+"px");
        // Row height from the DS scale (8 rows + title/page room = 136 DS px in the ground bag: 12.4 DS px a row), so a short
        // list (the dungeon's one-item inventory) keeps the same text size; at most what the box holds.
        const float ls = lp.w / float(std::max(1,lst->width));
        const int rowh = std::max(14,int(std::min(12.4f*ls,lp.h/float(std::max<uint32_t>(lst->visible,1)+3))));
        list_->SetProperty("font-size",std::to_string(std::max(12,int(rowh*0.6f)))+"px");
        for (auto* e : {list_title_,list_page_}) { e->SetProperty("height",std::to_string(rowh)+"px"); e->SetProperty("line-height",std::to_string(rowh)+"px"); }
        set_text_content(list_title_,lines.empty() ? "" : lines[0]);
        for (uint32_t i = 0; i < 16; ++i) {
            set_display(list_rows_[i],i < nrows ? Rml::Style::Display::Block : Rml::Style::Display::None);
            if (i >= nrows) continue;
            list_rows_[i]->SetProperty("height",std::to_string(rowh)+"px"); list_rows_[i]->SetProperty("line-height",std::to_string(rowh)+"px");
            list_rows_[i]->SetClass("sel",lst->selected == i);
            set_text_content(list_rows_[i],lines[1+i]);
        }
        for (auto* e : {list_prev_,list_next_}) {
            set_display(e,lst->pages > 1 ? Rml::Style::Display::Block : Rml::Style::Display::None);
            e->SetProperty("height",std::to_string(rowh)+"px"); e->SetProperty("line-height",std::to_string(rowh)+"px");
        }
        set_text_content(list_page_,"");
        // The Double rim style's arrow cursor at the selected row (under the title row), bobbing like the menus' one.
        const bool lcur = lst->selected < nrows;
        list_cursor_->SetClass("on", lcur);
        if (lcur) {
            list_cursor_->SetProperty("top",std::to_string(rowh*int(1+lst->selected))+"px");
            list_cursor_->SetProperty("height",std::to_string(rowh)+"px"); list_cursor_->SetProperty("line-height",std::to_string(rowh)+"px");
            list_cursor_->SetProperty("left",std::to_string(2 + (shown_->frame/24%2 ? rowh/12 : 0))+"px");
        }  // the title line already carries "(page/pages)"
    }
    const auto* dlg = shown_->dialogue();
    Placement dp; { std::lock_guard lock(mutex); dp = dialogue_placement; }
    set_display(dialogue_,dlg && dp.valid && !any_document_visible() ? Rml::Style::Display::Block : Rml::Style::Display::None);
    // The game's screen fade (master brightness) applies to its windows: the port's fade with it.
    // (a screen-1 talk box, the only native window then, fades with engine B)
    const bool sub = dlg && dlg->key.screen == 1;
    apply_game_brightness(mDocument, {sub ? shown_->fade_sub : shown_->fade,
                                    sub ? shown_->fade_sub_white : shown_->fade_white, shown_->fade_white_level});
    if (dlg && dp.valid) {
        dialogue_->SetClass("plain",dlg->frameless);
        // Text is the guest's own glyph journal (what it has drawn so far), one line per glyph row; reveal and page waits follow the guest.
        dialogue_->SetProperty("left",std::to_string(int(dp.x))+"px"); dialogue_->SetProperty("top",std::to_string(int(dp.y))+"px");
        dialogue_->SetProperty("width",std::to_string(int(dp.w))+"px"); dialogue_->SetProperty("height",std::to_string(int(dp.h))+"px");
        // Font from the DS scale (host px per DS px), so a shorter box (the dungeon's 4-row help box) gets the same text size as the 5-row
        // story box (0.17 of its 40 DS px height, as before). The text sits upright inside the tilted layers (native_ui.rcss), clear of
        // their slanted edges.
        const float ds = dp.ds > 0 ? dp.ds : dp.h / float(std::max(1,dlg->height)) / (dp.slim ? kSlimTalk : 1.0f);
        // (the pixel font is smaller than the DS font at the same size: 8.2 per DS px)
        const float font = float(std::max(12,int(ds*8.2f)));
        dialogue_->SetProperty("font-size",std::to_string(int(font))+"px");
        dialogue_->SetProperty("line-height",std::to_string(std::max(14,int(ds*9.6f)))+"px");
        // (with the portrait cut-in at the left end, the text starts clear of it: its tilt and shadow reach into the box)
        bool cutin; { std::lock_guard lock(mutex); cutin = portrait_view.valid && portrait_view.cutin; }
        // (padding follows the text where its size does not follow the box)
        const float nom = dp.ds > 0 ? ds * 40 : dp.h;
        // (the name tag's border does not shrink with a small box: at least 12 px stay free above the text)
        const int side = int(nom*0.2f), top = std::max(int(nom*(dp.slim ? 0.08f : 0.15f)), dp.ds > 0 ? 12 : 0), left = cutin ? int(nom*0.34f) + 14 : side;
        dialogue_text_->SetProperty("left",std::to_string(left)+"px"); dialogue_text_->SetProperty("right",std::to_string(side)+"px");
        dialogue_text_->SetProperty("top",std::to_string(top)+"px"); dialogue_text_->SetProperty("bottom",std::to_string(int(nom*0.08f))+"px");
        // After the key press at a page's end the game scrolls the finished page up out of the box, row by row (Model::scroll), before
        // the next page prints. The rows left are the page's tail: re-wrapped to the box they read as different text for a few frames
        // (user, 2026-11-07). The page as last drawn slides up instead, clipped by the text area, as far as the game's has scrolled.
        const bool scrolling = dlg->text.scrolled > 0 && !dialogue_page_html_.empty();
        dialogue_text_->SetClass("scrolling",scrolling);
        if (scrolling) {
            if (dialogue_page_h_ < 0) dialogue_page_h_ = dialogue_text_->GetScrollHeight();  // (still the whole page's layout)
            const float f = std::min(1.0f, float(dlg->text.scrolled) / float(std::max(1, dialogue_page_bottom_)));
            const int shift = int(std::lround(f * dialogue_page_h_));
            const std::string t = "<div style='position:absolute;left:0px;right:0px;top:-"+std::to_string(shift)+"px;bottom:"+std::to_string(shift)+"px'>"
                + dialogue_page_html_ + "</div>";
            if (t != dialogue_html_) { dialogue_html_ = t; dialogue_text_->SetInnerRML(t); }
            set_display(dialogue_next_,Rml::Style::Display::None);
        } else {
            auto rows = rich_rows(*dlg,shown_->palette_of(*dlg),font / 11.0f);
            // A row with a column gap (> 6 DS px between items: labels with button icons in a right column) is a table: the game's layout,
            // not re-wrapped. Story text: coloured runs and icons, rows joined and re-wrapped to the box width (the guest wrapped at the DS width).
            bool table = false;
            for (const auto& [y, items] : rows) for (size_t i = 1; i < items.size(); ++i) table |= items[i].x > items[i-1].end + 6;
            // Text the game centred in the box (every row with equal margins: signs, announcements) stays centred. Decided on the guest's
            // rows before the speaker is cut off (the rest of "Name: text" can have equal margins by chance) and never with a speaker.
            // A row still printing (the last one before the text's end wait) can only be checked for its start: centred text starts
            // indented (x >= 8; left text starts at the box's margin) and never reaches past its mirror margin. Before, the printing row
            // counted as centred only when its margins happened to be equal: one frame centred, then left again (text jumping).
            bool centred = !table && !rows.empty();
            for (auto it = rows.begin(); it != rows.end(); ++it) {
                const auto& items = it->second;
                if (items.empty()) continue;
                const int left = items.front().x, right = dlg->width - items.back().end;
                const bool printing = std::next(it) == rows.end() && dlg->wait != 2;  // (wait 1: a key wait inside the text, more follows)
                centred = centred && left >= 8 && (printing ? right >= left - 4 : std::abs(left - right) <= 4);
            }
            // Better than the margins: the game's own text (Window::text_lines). Each drawn row is matched to a line of the shown page (the
            // page at the print cursor, or the one before it while that page waits for its key): its printed text is the start of the line.
            // Matched, a line's [CN] decides centring (exactly, from the first letter) and its finished width in the host font is known.
            std::map<int, const Window::TextLine*> row_line;
            if (!table && !rows.empty() && !dlg->text_lines.empty()) {
                const auto trim = [](std::string t) {
                    for (size_t i; (i = t.find("\u00a0")) != std::string::npos;) t.replace(i, 2, " ");
                    const size_t a = t.find_first_not_of(' '); if (a == std::string::npos) return std::string();
                    return t.substr(a, t.find_last_not_of(' ') - a + 1); };
                for (const int page : {dlg->cursor_page, dlg->cursor_page - 1}) {
                    std::vector<const Window::TextLine*> lines;
                    for (const auto& l : dlg->text_lines) if (l.page == page) lines.push_back(&l);
                    std::map<int, const Window::TextLine*> found;
                    size_t j = 0; bool ok = !lines.empty();
                    for (auto it = rows.begin(); ok && it != rows.end(); ++it) {
                        std::string text; bool after_colon = it != rows.begin();
                        for (const auto& item : it->second) {
                            if (!after_colon) { if (item.icon == 0x3C) { after_colon = true; text.clear(); continue; } }
                            if (item.text) text += item.plain;
                        }
                        text = trim(text);
                        if (text.empty()) continue;
                        while (j < lines.size() && trim(lines[j]->plain).compare(0, text.size(), text) != 0) ++j;
                        if (j == lines.size()) ok = false; else found[it->first] = lines[j++];
                    }
                    if (ok && !found.empty()) { row_line = std::move(found); break; }
                }
                if (!row_line.empty()) {
                    centred = true;
                    for (const auto& [y, line] : row_line) centred = centred && line->centred;
                }
            }
            // The speaker ("Name" + the colon icon 0x3C at the start of the first row) goes to the name tag.
            std::string name;
            if (!table && !rows.empty() && !dlg->frameless) {
                auto& first = rows.begin()->second;
                if (first.size() >= 2 && first[0].text && !first[0].blank && first[1].icon == 0x3C) {
                    name = first[0].rml;
                    first.erase(first.begin(), first.begin() + 2);
                    while (!first.empty() && first.front().blank) first.erase(first.begin());
                }
            }
            centred = centred && name.empty();
            // (a box cleared for its next page keeps the speaker's tag until the new text shows who speaks)
            if (rows.empty()) name = dialogue_name_html_;
            if (name != dialogue_name_html_) { dialogue_name_html_ = name; dialogue_name_->SetInnerRML(name); }
            set_display(dialogue_name_,name.empty() ? Rml::Style::Display::None : Rml::Style::Display::Block);
            std::string t; bool first = true;
            if (rows.empty()) centre_start_.clear();
            if (table) t = "<div class='table'>"+rich_html(*dlg,shown_->palette_of(*dlg),ds,true)+"</div>";
            else if (centred) {
                // Centred text keeps the game's rows (not re-wrapped), each centred in the text area. The host font is narrower than the
                // game's, so a row's start is where the finished row will start: the printed part's width plus the unprinted part (from
                // the game's mirror margin) at the learnt ratio, fixed when the row appears so it never moves while printing; once the
                // row is finished it is centred exactly (and the ratio learnt from it).
                auto* fonts = Rml::GetFontEngineInterface();
                const auto face = dialogue_text_->GetFontFaceHandle();
                const float area = dp.w - left - side;
                const Rml::String lang;
                const Rml::TextShapingContext shaping{lang};
                for (auto it = rows.begin(); it != rows.end(); ++it) {
                    const auto& [y, items] = *it;
                    if (items.empty()) continue;
                    float host = 0;
                    for (const auto& item : items)
                        host += item.text && fonts && face ? float(fonts->GetStringWidth(face, item.plain, shaping)) : float(item.end - item.x) * ds;
                    const int guest = items.back().end - items.front().x, full = dlg->width - 2 * items.front().x;
                    // (finished: a row follows, or the text waits at its end / the page's end)
                    const bool printing = std::next(it) == rows.end() && dlg->wait != 2;
                    const auto key = std::make_pair(y, items.front().x);
                    int start;
                    // A row seen printing keeps its start when finished (a few px off centre at most, never a jump); the ratio is learnt
                    // from it once. A row that appears whole is centred exactly.
                    auto found = centre_start_.find(key);
                    const auto line = row_line.find(y);
                    if (line != row_line.end() && line->second->measurable && fonts && face) {
                        // (the finished row's width from the game's text: centred exactly from its first letter, never moves)
                        // (in the font size set this frame: on the frame it changes the element's face is still the old size's)
                        auto sized = face;
                        if (fonts->GetFontMetrics(face).size != int(font)) {
                            const auto& cv = dialogue_text_->GetComputedValues();
                            if (const auto f = fonts->GetFontFaceHandle(cv.font_family(), cv.font_style(), cv.font_weight(), int(font))) sized = f;
                        }
                        const float width = float(fonts->GetStringWidth(sized, line->second->plain, shaping));
                        start = int(std::lround((area - width) / 2));
                    } else if (!printing && found == centre_start_.end()) {
                        start = int(std::lround((area - host) / 2));
                        if (centre_ratio_ <= 0 && guest > 40) centre_ratio_ = host / (guest * ds);
                    } else {
                        if (found == centre_start_.end()) {
                            const float ratio = centre_ratio_ > 0 ? centre_ratio_ : 0.62f;
                            found = centre_start_.emplace(key, CentreRow{int(std::lround((area - host - ratio * float(std::max(0, full - guest)) * ds) / 2))}).first;
                        }
                        if (!printing && !found->second.learnt && guest > 40) {
                            found->second.learnt = true;
                            centre_ratio_ = centre_ratio_ > 0 ? centre_ratio_ * 0.7f + 0.3f * host / (guest * ds) : host / (guest * ds);
                        }
                        start = found->second.start;
                    }
                    if (std::getenv("EOS_UI_CENTRE_TRACE")) std::fprintf(stderr,"CENTRE y=%d x=%d guest=%d full=%d host=%.1f ds=%.3f area=%.1f ratio=%.3f printing=%d matched=%d page=%d start=%d\n",y,items.front().x,guest,full,host,ds,area,centre_ratio_,int(printing),int(line != row_line.end()),dlg->cursor_page,start);
                    t += "<div style='display:block;white-space:pre;padding-left:"+std::to_string(std::max(0,start))+"px'>";
                    for (const auto& item : items) t += item.rml;
                    if (dlg->wait == 1 && std::next(it) == rows.end())
                        t += "<span class='dlg-more' style='width:"+std::to_string(int(ds*5))+"px;height:"+std::to_string(int(ds*9))+"px;decorator:image("+wait_arrow(false)+" fill)'/>";
                    t += "</div>";
                }
            }
            // The word still printing wraps as a whole from its first letter (user, 2026-11-27: it started at the row's end and jumped
            // to the next row once it no longer fit): its printed part and the unprinted rest (Window::word_rest, invisible) go in one
            // inline-block, which RmlUi moves to the next line whole. Without a rest the text flows as before, so it wraps the same.
            else {
            if (dlg->wait == 0 && !dlg->typing_word.empty() && !rows.empty()) {
                auto& items = rows.rbegin()->second;
                const auto hidden = [](const std::string& rest) { return "<span style='visibility:hidden'>"+escape(rest)+"</span>"; };
                if (!items.empty() && items.back().text && !items.back().blank) {
                    RowItem& last = items.back();
                    const size_t cut = last.plain.find_last_of(' ');
                    const std::string head = cut == std::string::npos ? std::string() : last.plain.substr(0, cut + 1);
                    const std::string word = cut == std::string::npos ? last.plain : last.plain.substr(cut + 1);
                    const std::string& full = dlg->typing_word;
                    // (the printed part must be the start of the guest's word, else the text and the buffer disagree: no change)
                    if (full.size() > word.size() && full.compare(0, word.size(), word) == 0) {
                        const std::string open = last.rml.substr(0, last.rml.find('>') + 1);
                        // (a head of only spaces would be a whitespace-only span, which RmlUi drops ("aura" + "h" of "has"):
                        // it goes to the end of the item before, as rows are joined)
                        std::string lead = head;
                        if (!lead.empty() && lead.find_first_not_of(' ') == std::string::npos && items.size() >= 2
                            && items[items.size()-2].rml.size() >= 7 && items[items.size()-2].rml.compare(items[items.size()-2].rml.size()-7, 7, "</span>") == 0) {
                            items[items.size()-2].rml.insert(items[items.size()-2].rml.size()-7, lead);
                            lead.clear();
                        } else if (!lead.empty() && lead.find_first_not_of(' ') == std::string::npos) {
                            std::string nbsp; for (size_t i = 0; i < lead.size(); ++i) nbsp += "\u00a0";  // (after an icon: kept as U+00A0)
                            lead = nbsp;
                        }
                        last.rml = (lead.empty() ? std::string() : open + escape(lead) + "</span>")
                            + "<span style='display:inline-block;white-space:nowrap'>" + (word.empty() ? std::string() : open + escape(word) + "</span>")
                            + hidden(full.substr(word.size())) + "</span>";
                    }
                }
            }
            // Rows are joined with a space inside the previous text span (RmlUi drops whitespace-only text between elements).
            for (const auto& [y, items] : rows) {
                if (items.empty()) continue;
                if (!first) { if (t.size() >= 7 && t.compare(t.size()-7,7,"</span>") == 0) t.insert(t.size()-7," "); else t += "<span> </span>"; }
                first = false; for (const auto& it : items) t += it.rml;
            }
            }
            // A key wait inside the text: the guest's arrow after the last glyph, here inline after the text.
            if (dlg->wait == 1 && !table && !centred) t += "<span class='dlg-more' style='width:"+std::to_string(int(ds*5))+"px;height:"+std::to_string(int(ds*9))
                + "px;decorator:image("+wait_arrow(false)+" fill)'/>";
            if (t != dialogue_html_) { dialogue_html_ = t; dialogue_text_->SetInnerRML(t); }
            // (the page as drawn, for its scroll-out; its height is measured on the first scroll frame, from this layout)
            if (dlg->text.scrolled == 0) {
                dialogue_page_html_ = t; dialogue_page_h_ = -1.0f; dialogue_page_bottom_ = 0;
                for (const auto& g : dlg->text.glyphs) dialogue_page_bottom_ = std::max(dialogue_page_bottom_, int(g.y) + int(g.asset ? g.asset->height : 12));
                for (const auto& g : dlg->text.icons) dialogue_page_bottom_ = std::max(dialogue_page_bottom_, int(g.y) + int(g.asset ? g.asset->height : 12));
            }
            dialogue_text_->SetProperty("text-align","left");
            // The wait at the end of a page / the text: a bobbing down arrow in the box's bottom-right corner.
            set_display(dialogue_next_,dlg->wait == 2 ? Rml::Style::Display::Block : Rml::Style::Display::None);
            if (dlg->wait == 2) {
                dialogue_next_->SetProperty("width",std::to_string(int(ds*9))+"px"); dialogue_next_->SetProperty("height",std::to_string(int(ds*6))+"px");
                // (narration without a frame: centred under the text, as the guest's arrow)
                dialogue_next_->SetProperty("right",dlg->frameless ? std::to_string(int(dp.w/2-ds*4.5f))+"px" : std::to_string(side)+"px");
                dialogue_next_->SetProperty("bottom",std::to_string(int(dp.h*0.1f))+"px");
                dialogue_next_->SetProperty("decorator","image("+wait_arrow(true)+" fill)");
            }
        }
    }
    PortraitView pv; { std::lock_guard lock(mutex); pv = portrait_view; }
    const bool pon = pv.valid && (shown_->portrait() || shown_->portrait_changing()) && get_portrait_image(pv.key) && !any_document_visible();
    set_display(portrait_,pon ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (pon) {
        portrait_->SetProperty("left",std::to_string(int(pv.place.x))+"px"); portrait_->SetProperty("top",std::to_string(int(pv.place.y))+"px");
        portrait_->SetProperty("width",std::to_string(int(pv.place.w))+"px"); portrait_->SetProperty("height",std::to_string(int(pv.place.h))+"px");
        portrait_->SetProperty("decorator","image("+portrait_source(pv.key)+" contain)");
        portrait_->SetClass("cutin",pv.cutin);
    }
    Placement mp, cp, ap0; std::array<Placement, eos::native_ui::kRichPanels> rp; { std::lock_guard lock(mutex); mp = moves_placement; cp = collection_placement; rp = rich_menu_placement; ap0 = advanced_placement; }
    rich_panel(moves_panel_,shown_->moves(),mp,false);
    rich_panel(coll_panel_,shown_->collection(),cp,true);
    const auto rich = shown_->rich_menus();  // menus with coloured names (the team list), and menus under another menu
    for (size_t k = 0; k < rich.size() || k < rp.size(); ++k) if (k < rp.size()) rich_panel(rmenu_panel_[k], k < rich.size() ? rich[k] : nullptr, rp[k], true);
    rich_panel(adv_panel_,shown_->advanced(),ap0,true);    // advanced menus (partner list, IQ skills)
    const auto* al = shown_->alert();
    Placement ap; { std::lock_guard lock(mutex); ap = alert_placement; }
    const bool alert_on = al && ap.valid && !any_document_visible();
    set_display(alert_,alert_on ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (alert_on) {
        alert_->SetProperty("left",std::to_string(int(ap.x))+"px"); alert_->SetProperty("top",std::to_string(int(ap.y))+"px");
        alert_->SetProperty("width",std::to_string(int(ap.w))+"px"); alert_->SetProperty("height",std::to_string(int(ap.h))+"px");
        const auto html = rich_html(*al,shown_->palette,ap.w / float(al->width));
        if (html != alert_html_) { alert_html_ = html; alert_->SetInnerRML(html); }
    }
    const auto tbs = shown_->textboxes();
    std::vector<Placement> tps; { std::lock_guard lock(mutex); tps = text_placement; }
    for (size_t k = 0; k < kTextBoxes; ++k) {
        const bool on = k < tbs.size() && k < tps.size() && tps[k].valid && !any_document_visible();
        set_display(textbox_[k],on ? Rml::Style::Display::Block : Rml::Style::Display::None);
        if (!on) continue;
        const auto& tp = tps[k];
        place_box(textbox_[k],tp);
        // Game layout: colours, icons and columns at the game's positions (e.g. the shop's "Money" box with the amount right-aligned below it).
        const float ts = tp.w / float(tbs[k]->width);
        std::string html;
        Caret caret;
        for (const auto* o : tbs) { html += input_cursor_html(*tbs[k],o->input_cursor,shown_->palette,ts);
            if (const auto c = entry_caret(*tbs[k],o->input_cursor); c.row >= 0) caret = c; }
        html += rich_html(*tbs[k],shown_->palette,ts,true,true,caret);
        if (html != textbox_html_[k]) { textbox_html_[k] = html; textbox_[k]->SetInnerRML(html); }
    }
    Placement panel; { std::lock_guard lock(mutex); panel = side_panel; }
    set_display(side_panel_,panel.valid && !any_document_visible() ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (panel.valid) place_box(side_panel_,panel);
    for (int k = 0; k < kSideBoxes; ++k) {   // The other screen's boxes beside a list (main.cpp).
        SideBox b; { std::lock_guard lock(mutex); b = side_boxes[k]; }
        side_[k]->SetClass("bare",panel.valid);
        const bool on = b.window && b.place.valid && !any_document_visible();
        set_display(side_[k],on ? Rml::Style::Display::Block : Rml::Style::Display::None);
        if (!on) continue;
        place_box(side_[k],b.place);
        const auto html = rich_html(*b.window,b.palette,b.place.w / float(b.window->width),true,true);
        if (html != side_html_[k]) { side_html_[k] = html; side_[k]->SetInnerRML(html); }
    }
    {
        PortraitView v; { std::lock_guard lock(mutex); v = side_portrait; }
        const bool on = v.valid && get_portrait_image(v.key) && !any_document_visible();
        set_display(side_portrait_,on ? Rml::Style::Display::Block : Rml::Style::Display::None);
        if (on) {
            place_box(side_portrait_,v.place);
            side_portrait_->SetProperty("decorator","image("+portrait_source(v.key)+" contain)");
        }
    }
    std::string result;
    if (w && w->has_cancel_result) {
        result = "result: " + std::string(w->has_result ? (w->cancelled ? "cancel" : "choice") : "none") + ", cancel value " + std::to_string(w->cancel_result);
        if (w->has_result && !w->cancelled) result += ", chosen " + std::to_string(w->chosen_result);
    }
    set_text_content(status_,w ? (result.empty() ? "Click a row: ordinary guest input" : result) : "Original UI; no verified input target");
    for (uint32_t i = 0; i < kMaxRows; ++i) {
        const bool row = w && i < w->rows.size();
        set_display(rows_[i],row ? Rml::Style::Display::Block : Rml::Style::Display::None);
        if (row) set_text_content(rows_[i],std::string(w->selected == uint32_t(i) ? "> " : "  ")+w->rows[i].label+(w->rows[i].enabled ? "" : " (disabled)"));
    }
    apply_game_animations(mDocument,shown_->frame);
}
void Diagnostic::rich_panel(RichPanel& p, const Window* mv, const Placement& mp, bool clickable) {
    const bool on = mv && mp.valid && !any_document_visible();
    set_display(p.box,on ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (!on) { for (auto* e : {p.prev,p.next,p.close}) set_display(e,Rml::Style::Display::None); return; }
    place_box(p.box,mp);
    const float s = mp.w / float(mv->width);  // DS px -> window px
    const auto runs = Snapshot::runs(*mv);
    std::set<int> yset; for (const auto& r : runs) yset.insert(r.y);
    const std::vector<int> ys(yset.begin(), yset.end());
    std::string html;
    // line 0 = header (row_line: the first row's line), then one line per row; a box without rows (count 0, e.g. the bank's amount box)
    // has no selection
    // (the moves lists: the row the guest's arrow points at, from its input cursor context in screen px)
    const int selrow = Snapshot::bar_line(*mv);  // (the line under the game's arrow, else the selected row's line)
    if (selrow >= 0) {
        // The bar is the same for every row and every panel: 14 DS px from the row's glyph top (the glyphs' ink is centred in it), moved
        // off the separator rules so it never covers one (the moves list has a rule 2 px above each row after the first).
        constexpr int kBar = 14;
        int top = selrow;
        for (const auto& r : mv->text.rules) if (r.y < top + kBar && r.y + 2 > top) top = r.y < selrow ? r.y + 2 : r.y - kBar;
        // (with the Double rim style's arrow cursor inside: shown by native_ui.rcss only in that style)
        html += "<div class=\"selrow\" style=\"top:"+std::to_string(int(std::lround(top*s)))+"px;height:"+std::to_string(int(std::lround(kBar*s)))+"px\"><div class=\"selcur\" style=\"width:"
              + std::to_string(int(10*s))+"px;line-height:"+std::to_string(int(std::lround(kBar*s)))+"px;font-size:"+std::to_string(int(11*s))+"px\">&#xe037;</div></div>";
    }
    html += digit_cursor_html(*mv,s);  // (behind the digits)
    html += rich_html(*mv,shown_->palette,s,true);  // game colours, icons, separator rules, columns at the game's x
    if (mv->jukebox_lock >= 0) {  // (centres in screen px, where the game puts its sprites: song list / playback controls)
        const bool list = mv->fn == 0x0233EB5C;
        const auto mark = [&](int cx, int cy, const char* glyph, const char* colour) {
            html += "<div style='position:absolute;font-family:Material Symbols Rounded;font-weight:normal;text-align:center;left:"+std::to_string(int((cx-mv->x-8)*s))
                +"px;top:"+std::to_string(int((cy-mv->y-7)*s))+"px;width:"+std::to_string(int(16*s))+"px;line-height:"+std::to_string(int(14*s))+"px;font-size:"
                +std::to_string(int(14*s))+"px;color:"+colour+"'>"+glyph+"</div>";
        };
        mark(list ? 160 : 228, list ? 22 : 82, mv->jukebox_lock ? "&#xe897;" : "&#xe898;", "#ffe14a");
        mark(list ? 180 : 228, list ? 22 : 96, mv->jukebox_repeat ? "&#xe040;" : "&#xe5c8;", "#ffffff");
    }
    const auto* tgt = shown_->target();
    // Rows the router can select (the input target's parsed rows, one per glyph line after the title): click areas from the row's line
    // to the next (13 DS px per row in the collection menu).
    if (clickable && tgt == mv) for (size_t r = 0; r < mv->rows.size() && r+mv->row_line < ys.size(); ++r) {
        const int top = ys[r+mv->row_line]-2, bottom = r+mv->row_line+1 < ys.size() ? ys[r+mv->row_line+1]-2 : top+13;
        html += "<div class=\"hit\" id=\""+p.box->GetId()+"-row-"+std::to_string(r)+"\" data-row=\""+std::to_string(r)+"\" style=\"top:"+std::to_string(int(top*s))
            + "px;height:"+std::to_string(int((bottom-top)*s))+"px\"/>";
    }
    // The page buttons sit outside the panel element (it clips), shown only while the page action would be accepted: over the
    // game's own page icons (0xE left, 0xF right, drawn in the panel) when it drew them, else at the panel's bottom right.
    const IconAtom* game_arrow[2] = {};
    const IconAtom* close = nullptr;  // the close icon (0xB): a click is one B press, while the window is the input target
    for (const auto& ic : mv->text.icons) if (ic.asset && (ic.index == 0xE || ic.index == 0xF)) game_arrow[ic.index-0xE] = &ic; else if (ic.asset && ic.index == 0xB) close = &ic;
    set_display(p.close,close && tgt == mv ? Rml::Style::Display::Block : Rml::Style::Display::None);
    if (close) {
        p.close->SetProperty("left",std::to_string(int(mp.x+(close->x-2)*s))+"px"); p.close->SetProperty("top",std::to_string(int(mp.y+(close->y-2)*s))+"px");
        p.close->SetProperty("width",std::to_string(int((close->asset->width+4)*s))+"px"); p.close->SetProperty("height",std::to_string(int((close->asset->height+4)*s))+"px");
    }
    Rml::Element* const arrows[2] = {p.prev,p.next};
    for (int k = 0; k < 2; ++k) {
        auto* e = arrows[k];
        set_display(e,tgt == mv && mv->pages > 1 ? Rml::Style::Display::Block : Rml::Style::Display::None);
        if (const auto* ic = game_arrow[k]) {
            if (!e->GetInnerRML().empty()) e->SetInnerRML("");
            e->SetProperty("left",std::to_string(int(mp.x+(ic->x-2)*s))+"px"); e->SetProperty("top",std::to_string(int(mp.y+(ic->y-2)*s))+"px");
            e->SetProperty("width",std::to_string(int((ic->asset->width+4)*s))+"px"); e->SetProperty("height",std::to_string(int((ic->asset->height+4)*s))+"px");
            continue;
        }
        if (e->GetInnerRML().empty()) e->SetInnerRML(k ? "&gt;" : "&lt;");
        e->SetProperty("left",std::to_string(int(mp.x+mp.w-(k ? 34 : 68)))+"px"); e->SetProperty("width","28px");
        e->SetProperty("top",std::to_string(int(mp.y+mp.h-int(16*s)-4))+"px"); e->SetProperty("height",std::to_string(int(16*s))+"px"); e->SetProperty("line-height",std::to_string(int(16*s))+"px");
        e->SetProperty("font-size",std::to_string(int(11*s))+"px");
    }
    if (html != p.html) { p.html = html; p.box->SetInnerRML(html); }
}
}
