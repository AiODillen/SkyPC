#include "overlay_layout.hpp"

#include <algorithm>

namespace overlay {

Layout layout(const Input& in) {
    Layout l;
    const Box& screen = in.screen;
    const Box& picture = in.picture;
    if (screen.w <= 0 || screen.h <= 0 || picture.w <= 0 || picture.h <= 0) return l;
    const float s = picture.h / 192.0f;                                     // window pixels per DS pixel
    const float core_left = picture.x + picture.w / 2.0f - 128.0f * s;      // the left edge of the game's 4:3 part
    const float beside = core_left + 7.0f * s - screen.x;
    l.column = beside >= screen.w * 0.12f ? std::min(screen.w * 0.20f, beside) : screen.w * 0.20f;
    const float margin = 0.015f * std::min(picture.h, screen.h);
    const float top = screen.y + margin, bottom = screen.bottom() - margin, room = bottom - top;
    const int n = std::clamp(in.cards, 0, 4);
    float k = 1.0f;
    for (int attempt = 0;; attempt++, k *= 0.9f) {
        float font = 0.021f * picture.h * k;
        const float width = std::max(std::min(l.column - margin, 15.0f * font), 0.0f);
        font = std::min(font, width / 11.5f);
        const float card_h = 3.55f * font, gap = 0.35f * font, pad = 0.3f * font;
        const float cards_h = n * card_h + std::max(n - 1, 0) * gap;
        const float floor_h = in.floor ? 1.84f * font : 0.0f;
        float inner_w = std::max(width - 2 * pad, 0.0f), inner_h = inner_w / std::max(in.map_aspect, 0.1f);
        const float map_cap = 0.30f * room * k - 2 * pad;
        if (inner_h > map_cap) inner_h = std::max(map_cap, 0.0f), inner_w = inner_h * in.map_aspect;
        const float map_h = in.map ? inner_h + 2 * pad : 0.0f;
        const float lower = map_h + floor_h + (in.map && in.floor ? gap : 0.0f);
        if (cards_h + 0.15f * room + lower > room && attempt < 20) continue;  // (too short a window: everything smaller)
        l.font = font, l.card_h = card_h, l.gap = gap, l.pad = pad;
        const float left = screen.x + margin;
        l.cards = {left, top, width, cards_h};
        if (in.map) l.map = {left, bottom - map_h, inner_w + 2 * pad, map_h};
        if (in.floor) l.floor = {left, (in.map ? l.map.y - gap : bottom) - floor_h, 4.5f * font, floor_h};
        return l;
    }
}

}  // namespace overlay
