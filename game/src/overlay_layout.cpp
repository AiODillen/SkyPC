#include "overlay_layout.hpp"

#include <algorithm>

namespace overlay {

float turn_width_em(int chips) { return std::max(23.0f, 8.4f * float(std::clamp(chips, 2, 4)) + 1.2f); }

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
    // Vertically inside the picture: a picture shorter than the window (bars above and below it) keeps the HUD on the game, not
    // on the bars. (Sideways the column may use a bar beside the picture: that is room the game does not have.)
    const float top = std::max(screen.y, picture.y) + margin, bottom = std::min(screen.bottom(), picture.bottom()) - margin;
    const float room = bottom - top;
    const int n = std::clamp(in.cards, 0, 4);
    const float card_scale = std::clamp(in.card_scale, 0.5f, 2.0f);
    const float map_scale = std::clamp(in.map_scale, 0.5f, 2.0f);
    const bool cards_placed = in.cards_at[0] >= 0 && in.cards_at[1] >= 0;
    const bool map_placed = in.map_at[0] >= 0 && in.map_at[1] >= 0;
    const float available = std::max(l.column - margin, 0.0f);
    // (a placed panel keeps the column's sizes; only its cap is wider, so a larger request can grow past the column)
    const float placed_room = std::max(std::max(l.column, 0.30f * screen.w) - margin, 0.0f);
    // (the text at 100%: 2.7% of the picture's height; 2.1% was too small to read at 1280x720, user dump 20261127-122731)
    constexpr float kFont = 0.027f;
    const float base_font = std::min(kFont * picture.h, available / 11.5f);
    const float base_width = std::min(available, 15.0f * kFont * picture.h);
    if (in.turn >= 2) {  // the turn pill: top centre of the picture, in a share of its width so that it clears the cards' column
        const float width_em = turn_width_em(in.turn);
        const float font = std::min(0.9f * kFont * picture.h, kTurnMaxShare * picture.w / width_em);
        const float w = width_em * font, h = 4.4f * font;
        l.turn_font = font;
        l.turn = {picture.x + (picture.w - w) / 2.0f, top, w, h};
    }
    l.area = {screen.x + margin, top, std::max(screen.w - 2 * margin, 0.0f), std::max(room, 0.0f)};
    const auto at = [&](const float f[2], float w, float h, float& x, float& y) {
        x = l.area.x + std::clamp(f[0], 0.0f, 1.0f) * std::max(l.area.w - w, 0.0f);
        y = l.area.y + std::clamp(f[1], 0.0f, 1.0f) * std::max(l.area.h - h, 0.0f);
    };
    float k = 1.0f;
    for (int attempt = 0;; attempt++, k *= 0.9f) {
        float font = kFont * picture.h * card_scale * k;
        const float card_cap = cards_placed ? std::min(placed_room, available * card_scale * k) : available;
        const float width = std::max(std::min(card_cap, 15.0f * font), 0.0f);
        font = std::min(font, width / 11.5f);
        const float map_width = std::min(map_placed ? placed_room : available, base_width * map_scale * k);
        // Once the map reaches the column edge, its padding must stop growing too (otherwise a larger request
        // would make the actual map image smaller inside the fixed frame).
        const float pad = base_width > 0 ? 0.3f * base_font * map_width / base_width : 0;
        const float card_h = 3.55f * font, gap = 0.35f * font;
        const float cards_h = n * card_h + std::max(n - 1, 0) * gap;
        const float floor_h = in.floor ? 1.84f * font : 0.0f;
        const float aspect = std::max(in.map_aspect, 0.1f);
        float inner_w = std::max(map_width - 2 * pad, 0.0f), inner_h = inner_w / aspect;
        const float map_cap = 0.30f * room * map_scale * k - 2 * pad;
        if (inner_h > map_cap) inner_h = std::max(map_cap, 0.0f), inner_w = inner_h * aspect;
        const float map_h = in.map ? inner_h + 2 * pad : 0.0f;
        const float lower = map_h + floor_h + (in.map && in.floor ? gap : 0.0f);
        // (too short a window: everything smaller; placed panels need not share the column's height)
        const bool fits = cards_placed || map_placed ? cards_h <= room && lower <= room : cards_h + 0.15f * room + lower <= room;
        if (!fits && attempt < 20) continue;
        l.font = font, l.card_h = card_h, l.gap = gap, l.pad = pad;
        const float left = screen.x + margin;
        l.cards = {left, top, width, cards_h};
        if (cards_placed) at(in.cards_at, width, cards_h, l.cards.x, l.cards.y);
        // The map with the floor tab over it, as one group: at the bottom left, or where the player put it.
        const float map_w = in.map ? inner_w + 2 * pad : 0.0f, floor_w = in.floor ? 4.5f * font : 0.0f;
        l.map_group = {left, bottom - lower, std::max(map_w, floor_w), lower};
        if (map_placed) at(in.map_at, l.map_group.w, l.map_group.h, l.map_group.x, l.map_group.y);
        l.floor_right = map_placed && in.map_at[0] > 0.5f;
        if (in.map) l.map = {l.map_group.x, l.map_group.bottom() - map_h, map_w, map_h};
        if (in.floor) l.floor = {l.floor_right ? l.map_group.right() - floor_w : l.map_group.x, l.map_group.y, floor_w, floor_h};
        return l;
    }
}

void position_of(const Box& area, float w, float h, float x, float y, float out[2]) {
    out[0] = area.w > w ? std::clamp((x - area.x) / (area.w - w), 0.0f, 1.0f) : 0.0f;
    out[1] = area.h > h ? std::clamp((y - area.y) / (area.h - h), 0.0f, 1.0f) : 0.0f;
}

}  // namespace overlay
