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
    // Vertically inside the picture: a picture shorter than the window (bars above and below it) keeps the HUD on the game, not
    // on the bars. (Sideways the column may use a bar beside the picture: that is room the game does not have.)
    const float top = std::max(screen.y, picture.y) + margin, bottom = std::min(screen.bottom(), picture.bottom()) - margin;
    const float room = bottom - top;
    const int n = std::clamp(in.cards, 0, 4);
    const float card_scale = std::clamp(in.card_scale, 0.5f, 2.0f);
    const float map_scale = std::clamp(in.map_scale, 0.5f, 2.0f);
    const float available = std::max(l.column - margin, 0.0f);
    const float base_font = std::min(0.021f * picture.h, available / 11.5f);
    const float base_width = std::min(available, 15.0f * 0.021f * picture.h);
    float k = 1.0f;
    for (int attempt = 0;; attempt++, k *= 0.9f) {
        float font = 0.021f * picture.h * card_scale * k;
        const float width = std::max(std::min(available, 15.0f * font), 0.0f);
        font = std::min(font, width / 11.5f);
        const float map_width = std::min(available, base_width * map_scale * k);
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
