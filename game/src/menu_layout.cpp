#include "menu_layout.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace eos::menu_layout {

Result arrange(const std::vector<Item>& items, Box view, float win_w, float win_h, float bottom, bool boxes_alone) {
    Result r;
    if (items.empty() || view.h <= 0 || win_w <= 0 || win_h <= 0) return r;
    if (!boxes_alone && std::none_of(items.begin(), items.end(), [](const Item& i) { return i.column != Column::Info; })) return r;
    // The visible part of the picture (a wide picture can be cropped at the window's sides), above a talk box if any.
    const float vx = std::max(view.x, 0.0f), vr = std::min(view.x + view.w, win_w);
    const float vy = std::max(view.y, 0.0f);
    float vb = std::min(view.y + view.h, win_h);
    if (bottom > 0) vb = std::min(vb, bottom);
    const float margin = view.h * 0.04f, gap = view.h * 0.025f;
    // (very wide windows: the columns stay within about 2:1 of the picture's height, not scattered over 32:9)
    const float cw = std::min(vr - vx - 2 * margin, view.h * 2.0f), ch = vb - vy - 2 * margin;
    if (cw <= 0 || ch <= 0) return r;

    // Columns in order, each with its windows in the game's order (top to bottom, then left to right).
    std::vector<std::vector<size_t>> cols;
    for (Column c : {Column::Menu, Column::List, Column::Info}) {
        std::vector<size_t> idx;
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].column == c && items[i].ds.w > 0 && items[i].ds.h > 0) idx.push_back(i);
        std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t b) {
            return items[a].ds.y != items[b].ds.y ? items[a].ds.y < items[b].ds.y : items[a].ds.x < items[b].ds.x;
        });
        if (!idx.empty()) cols.push_back(std::move(idx));
    }
    const size_t n = cols.size();
    std::vector<float> col_w(n, 0), col_h(n, 0);  // DS px
    for (size_t c = 0; c < n; ++c)
        for (size_t i : cols[c]) col_w[c] = std::max(col_w[c], items[i].ds.w), col_h[c] += items[i].ds.h;
    const float sum_w = std::accumulate(col_w.begin(), col_w.end(), 0.0f);

    // Stable geometry: a window that appears a frame later (the bag's description box, a submenu) must not move the others.
    // So the scale comes from a reference set of columns (a submenu such as the team member's, a list and a box), the columns have fixed
    // anchors (menus at the left edge, the list after the menu column's reference width, boxes at the right edge) and a fixed
    // top (a reference column of kRefH DS px centred). Only a set that does not fit that way is packed instead (scale from the
    // set itself, never larger; half the spare width between the columns).
    constexpr float kRefMenu = 96, kRefList = 144, kRefInfo = 144, kRefH = 136;
    // (at most 30% smaller than the picture's own scale, and at least 2 window px per DS px: a 4:3 picture keeps the game's places)
    const float s0 = view.h / 192.0f, s_min = std::max(std::min(s0, 2.0f), s0 * 0.7f) - 1e-4f;
    const float left = vx + (vr - vx - cw) / 2, right = left + cw;
    const float s_ref = std::min(s0 * 1.5f, (cw - 2 * gap) / (kRefMenu + kRefList + kRefInfo));
    float s = s_ref;
    for (size_t c = 0; c < n; ++c) s = std::min(s, (ch - gap * float(cols[c].size() - 1)) / col_h[c]);
    std::vector<float> col_x(n);
    for (size_t c = 0; c < n; ++c) {
        const Column kind = items[cols[c][0]].column;
        col_x[c] = kind == Column::Menu ? left : kind == Column::List ? left + kRefMenu * s + gap : right - col_w[c] * s;
    }
    bool anchored = s >= s_min;
    for (size_t c = 1; c < n && anchored; ++c) anchored = col_x[c] >= col_x[c - 1] + col_w[c - 1] * s + gap - 0.5f;
    if (anchored && n > 0) anchored = col_x[0] >= left - 0.5f;
    float top = vy + margin + std::max(0.0f, (ch - kRefH * s) / 2);
    if (!anchored) {
        s = std::min(s_ref, (cw - gap * float(n - 1)) / sum_w);  // (never larger than the anchored scale)
        for (size_t c = 0; c < n; ++c) s = std::min(s, (ch - gap * float(cols[c].size() - 1)) / col_h[c]);
        if (s < s_min) return r;  // too small: the game's own places
        const float used = s * sum_w + gap * float(n - 1), spare = cw - used;
        const float between = gap + (n > 1 ? spare * 0.5f / float(n - 1) : 0.0f);
        float x = left + (n > 1 ? spare * 0.25f : spare * 0.5f);
        for (size_t c = 0; c < n; ++c) col_x[c] = x, x += col_w[c] * s + between;
        top = vy + margin;
    }
    // (a column taller than the reference starts higher, so it still ends inside)
    for (size_t c = 0; c < n; ++c) top = std::min(top, vb - margin - (s * col_h[c] + gap * float(cols[c].size() - 1)));

    r.boxes.assign(items.size(), Box{});
    for (size_t c = 0; c < n; ++c) {
        float y = top;
        for (size_t i : cols[c]) {
            r.boxes[i] = {col_x[c], y, items[i].ds.w * s, items[i].ds.h * s};
            y += items[i].ds.h * s + gap;
        }
    }
    r.columns = true;
    r.scale = s;
    return r;
}


Beside beside_summary(const std::vector<Box>& ds, float summary_w, float summary_h, Box area, float max_scale) {
    Beside r;
    if (ds.empty() || summary_w <= 0 || summary_h <= 0 || area.w <= 0 || area.h <= 0 || max_scale <= 0) return r;
    // The job screens' own room (DS px): list at 16,16 (208x136), its hint box under it, the job's actions reaching 16 past its right.
    float x0 = 16, y0 = 16, x1 = 240, y1 = 176;
    for (const auto& b : ds)
        if (b.w > 0) x0 = std::min(x0, b.x), y0 = std::min(y0, b.y), x1 = std::max(x1, b.x + b.w), y1 = std::max(y1, b.y + b.h);
    constexpr float kGap = 10; // DS px between the two (room for both frames' rims and shadows)
    const float w = x1 - x0 + kGap + summary_w, h = std::max(y1 - y0, summary_h), margin = area.h * 0.025f;
    const float s = std::min({max_scale, (area.w - 2 * margin) / w, (area.h - 2 * margin) / h});
    if (s <= 0) return r;
    const float left = area.x + (area.w - w * s) / 2, top = area.y + (area.h - h * s) / 2;
    for (const auto& b : ds) r.boxes.push_back({left + (b.x - x0) * s, top + (b.y - y0) * s, b.w * s, b.h * s});
    r.summary = {left + (x1 - x0 + kGap) * s, top, summary_w * s, summary_h * s};
    r.scale = s;
    r.ok = true;
    return r;
}

namespace {
bool hits(const Box& a, const Box& b, float m) {  // the boxes come closer than m
    return a.x < b.x + b.w + m && b.x < a.x + a.w + m && a.y < b.y + b.h + m && b.y < a.y + a.h + m;
}
}  // namespace

Box full_view(Box screen, float win_w, float win_h) {
    if (screen.w <= 0 || screen.h <= 0 || win_w <= 0 || win_h <= 0) return screen;
    // (the height one screen alone gets: the window's, unless even a 4:3 picture would be wider than the window; a wider
    // picture is cut at the sides, as unstacked)
    const float s = std::min(win_h / screen.h, win_w / std::min(screen.w, screen.h * 4.0f / 3.0f)), h = screen.h * s;
    const float w = std::min(screen.w * s, win_w);
    return {(win_w - w) / 2, (win_h - h) / 2, w, h};
}

namespace {
// The game's longest page, three lines of its 224 px box, in the narrower host font (DS px of text).
constexpr float kPageText = 3 * 224 * 0.65f;
}  // namespace

TalkOver talk_over(Box view, float x, float y, float w, float h, bool portrait, bool named, float size) {
    TalkOver r;
    const float s = view.h / 192.0f, extra = (view.w / s - 256.0f) / 2.0f;
    // (the game draws its box's frame around the window: about 5.5 px at the sides, 4 above, 5 below)
    const Box f{view.x + (x - 5.5f + extra) * s, view.y + (y - 4) * s, (w + 11) * s, (h + 9) * s};
    const float cut = portrait ? std::min(f.h - 2 * s, 47 * s) : 0;
    const float left = f.x + cut * 0.95f, top = f.y + (named ? 9.6f : 1.0f) * s;  // (9.6: the name tag stands above the box)
    // (the plate behind the box reaches 1.5 % past its left, 2.5 % past its right and 9 % below it)
    r.box.x = left + 0.015f * (f.x + f.w - left);
    r.box.w = (f.x + f.w - r.box.x) / 1.025f;
    r.box.y = top;
    r.box.h = (f.y + f.h - top) / 1.09f;
    if (portrait) r.face = {f.x, f.y + f.h - cut - s, cut, cut};
    const float rows = std::clamp(std::floor((h - 4) / 12 + 0.5f), 1.0f, 3.0f);
    r.ds = std::min({s * size, r.box.h / (rows * 9.6f + 6.4f), 3 * (r.box.w - 14) / (kPageText + 3 * 21.6f)});
    return r;
}

SideTalk side_talk(float picture_w, float size, float win_w, float win_h) {
    SideTalk r;
    if (picture_w <= 0 || win_w <= 0 || win_h <= 0) return r;
    const float narrowest = std::min(win_h * 220 / 720, 0.67f * picture_w), edge = win_h / 72;
    const float free = win_w - picture_w;
    if (free - 3 * edge < narrowest - 0.5f) return r;
    const float mg = std::clamp((free - narrowest) / 3, edge, win_h * 0.035f);
    const float w = std::min(0.67f * picture_w, free - 3 * mg);
    r.picture_x = (free - mg - w) / 2;
    const float face = std::min(win_h * 0.26f, w * 0.6f), gap = win_h * 0.07f;  // (gap: the name tag)
    const float most = win_h - face - gap - 2 * mg;
    float h = 0;
    for (r.ds = std::min(win_h / 192.0f * 1.12f * size, w / 90);; r.ds *= 0.95f) {
        const float lines = std::ceil(kPageText * r.ds / std::max(1.0f, w - 16 * r.ds));
        h = std::max(40 * r.ds, lines * 9.6f * r.ds + 9.2f * r.ds);
        if (h <= most || r.ds < 1) break;
    }
    r.fits = true;
    r.box = {r.picture_x + picture_w + mg, win_h - mg - h, w, h};
    r.face = {r.box.x, r.box.y - gap - face, face, face};
    return r;
}

float lift_above(const std::vector<Box>& boxes, Box talk, float clearance) {
    float lift = 0, top = 1e9f;
    for (const auto& b : boxes) {
        top = std::min(top, b.y);
        if (b.x < talk.x + talk.w && talk.x < b.x + b.w) lift = std::max(lift, b.y + b.h - (talk.y - clearance));
    }
    return std::min(lift, std::max(top, 0.0f));
}

bool clear_of(std::vector<Box>& boxes, const std::vector<bool>& movable, Box keep, float win_w, float win_h, float rim, float gap) {
    const size_t n = boxes.size();
    if (movable.size() != n || keep.w <= 0 || keep.h <= 0) return false;
    bool any = false;
    for (const auto& b : boxes) any |= b.w > 0 && hits(b, keep, rim + gap);
    if (!any) return true;
    for (const int how : {0, 1, 2}) {  // right, down, right and smaller
        const bool down = how == 1;
        std::vector<Box> out = boxes;
        std::vector<bool> moved(n, false);
        std::vector<size_t> queue;
        bool ok = true;
        // (to: the window's new x (right) or y (down); windows that overlapped it in the game's layout come along by as much)
        const auto move = [&](size_t i, float to) {
            float& v = down ? out[i].y : out[i].x;
            if (to <= v) return;
            if (!movable[i]) { ok = false; return; }
            const float d = to - v;
            v = to; moved[i] = true; queue.push_back(i);
            for (size_t k = 0; k < n; ++k)
                if (k != i && boxes[k].w > 0 && hits(boxes[k], boxes[i], 0) && (down ? out[k].y : out[k].x) < (down ? boxes[k].y : boxes[k].x) + d) {
                    if (!movable[k]) { ok = false; return; }
                    (down ? out[k].y : out[k].x) = (down ? boxes[k].y : boxes[k].x) + d; moved[k] = true; queue.push_back(k);
                }
        };
        for (size_t i = 0; i < n && ok; ++i) {
            if (boxes[i].w <= 0 || !hits(boxes[i], keep, rim + gap)) continue;
            if (how == 2) {  // (narrowed to end at the window's edge, proportions kept, bottom kept; not under 60%)
                if (!movable[i]) { ok = false; break; }
                const float x = keep.x + keep.w + gap + rim, w = std::min(boxes[i].w, win_w - rim - x);
                if (w < boxes[i].w * 0.6f) { ok = false; break; }
                const float h = boxes[i].h * w / boxes[i].w;
                out[i].y = boxes[i].y + boxes[i].h - h; out[i].w = w; out[i].h = h;
            }
            move(i, (down ? keep.y + keep.h : keep.x + keep.w) + gap + rim);
        }
        for (size_t q = 0; q < queue.size() && ok && q < 64 * n; ++q) {
            const size_t i = queue[q];
            for (size_t k = 0; k < n && ok; ++k)
                // (only windows that would overlap are pushed; frames that come close stay)
                if (k != i && out[k].w > 0 && !hits(boxes[k], boxes[i], 0) && hits(out[k], out[i], 0))
                    move(k, (down ? out[i].y + out[i].h : out[i].x + out[i].w) + 2 * rim + gap);
        }
        if (!ok) continue;
        for (size_t i = 0; i < n && ok; ++i)
            if (moved[i]) ok = out[i].x + out[i].w + rim <= win_w && out[i].y + out[i].h + rim <= win_h && !hits(out[i], keep, rim + gap * 0.5f);
        if (ok) { boxes = out; return true; }
    }
    return false;
}

}  // namespace eos::menu_layout
