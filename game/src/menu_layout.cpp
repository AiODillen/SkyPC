#include "menu_layout.hpp"

#include <algorithm>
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

}  // namespace eos::menu_layout
