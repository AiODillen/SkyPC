// The custom menu layout (game/src/menu_layout.cpp): columns in order across the window, one scale, DS proportions kept,
// everything inside the visible picture, no overlaps; the game's own places when there is no room.
#include <cmath>
#include <cstdio>
#include <vector>

#include "menu_layout.hpp"

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}
bool overlap(const eos::menu_layout::Box& a, const eos::menu_layout::Box& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}
}  // namespace

int main() {
    using namespace eos::menu_layout;
    {   // clear_of: the dungeon's X menu at 4:3 (960x720, 3.75 px per DS px) and team cards at the top left (2 members)
        const Box cards{10, 10, 170, 120};
        std::vector<Box> b = {{60, 60, 210, 360}, {330, 120, 570, 60}, {60, 480, 840, 180}};  // menu, area name, team info
        const std::vector<bool> mv(3, true);
        check(clear_of(b, mv, cards, 960, 720, 8, 8), "X menu at 4:3: cleared");
        for (const auto& x : b) check(!overlap(x, cards), "X menu at 4:3: clear of the cards");
        for (size_t i = 0; i < b.size(); ++i) for (size_t k = i + 1; k < b.size(); ++k) check(!overlap(b[i], b[k]), "X menu at 4:3: no new overlaps");
        for (const auto& x : b) check(x.x + x.w <= 960 && x.y + x.h <= 720, "X menu at 4:3: inside the window");
        // the moves list moves right; the help box under it stays
        std::vector<Box> m = {{60, 40, 540, 360}, {40, 540, 880, 140}};
        check(clear_of(m, {true, true}, cards, 960, 720, 8, 8) && m[0].x >= 196 && m[0].y == 40 && m[1].x == 40, "moves list moves right");
        // a wide box at the bottom beside the map (4:3): narrower, right of it, same bottom
        std::vector<Box> h = {{40, 540, 880, 140}};
        check(clear_of(h, {true}, {10, 480, 170, 230}, 960, 720, 8, 8) && h[0].x >= 196 && h[0].x + h[0].w <= 952 && std::fabs(h[0].y + h[0].h - 680) < 0.5f
              && std::fabs(h[0].w / h[0].h - 880.0f / 140.0f) < 1e-3f, "wide box narrowed beside the map");
        // a fixed window in the way: nothing moves
        std::vector<Box> f = {{60, 60, 210, 360}, {300, 60, 600, 200}};
        const auto f0 = f;
        check(!clear_of(f, {true, false}, {10, 10, 170, 600}, 960, 720, 8, 8) && f[0].x == f0[0].x && f[0].y == f0[0].y, "fixed window: unchanged");
    }
    // The ground bag: list (DS 144x136) + description box (144x24) + an area-name box; with the root menu (90x112).
    const std::vector<Item> bag = {
        {Column::Info, {56, 160, 144, 24}},
        {Column::List, {56, 16, 144, 136}},
        {Column::Menu, {8, 8, 90, 112}},
        {Column::Info, {120, 32, 128, 16}},
    };
    struct Size { float w, h; };
    for (Size win : {Size{1280, 720}, Size{1920, 1080}, Size{2560, 1080}, Size{2560, 720}, Size{1280, 800}}) {
        const float s0 = win.h / 192.0f, extra = (win.w / s0 - 256.0f) / 2.0f;
        const Box view{-0.0f, 0, (256 + 2 * extra) * s0, win.h};
        const Result r = arrange(bag, view, win.w, win.h);
        check(r.columns, "wide windows use columns");
        if (!r.columns) continue;
        check(r.scale >= s0 * 0.7f - 1e-3f && r.scale <= s0 * 1.5f + 1e-3f, "scale between 0.7x and 1.5x the picture's");
        for (size_t i = 0; i < bag.size(); ++i) {
            const Box& b = r.boxes[i];
            check(b.x >= 0 && b.y >= 0 && b.x + b.w <= win.w + 0.5f && b.y + b.h <= win.h + 0.5f, "inside the window");
            check(std::fabs(b.w / b.h - bag[i].ds.w / bag[i].ds.h) < 1e-3f, "DS proportions kept");
            for (size_t j = 0; j < i; ++j) check(!overlap(b, r.boxes[j]), "no overlaps");
        }
        check(r.boxes[2].x + r.boxes[2].w <= r.boxes[1].x && r.boxes[1].x + r.boxes[1].w <= r.boxes[0].x, "menu | list | info");
        check(r.boxes[3].y < r.boxes[0].y, "info boxes in the game's order (top first)");
        check(std::fabs(r.boxes[1].y - r.boxes[2].y) < 0.5f, "columns share the top");
    }
    {
        // 4:3 (a 4:3 picture, e.g. the Continue screen): no room beside the picture -> the game's places.
        check(!arrange(bag, {0, 0, 1024, 768}, 1024, 768).columns, "4:3: game's places");
        check(!arrange({{Column::Menu, {8, 8, 90, 112}}, {Column::Info, {8, 128, 100, 40}}}, {160, 0, 960, 720}, 1280, 720).columns,
              "4:3 picture in a 16:9 window: game's places");
    }
    {
        // A small window (512x384, 2 px per DS px): never smaller than that.
        const Result r = arrange(bag, {0, 0, 512, 384}, 512, 384);
        check(!r.columns || r.scale >= 2.0f - 1e-3f, "small window: not below 2 px per DS px");
    }
    {
        // Nothing but info boxes (an area name while walking): the game's places.
        check(!arrange({{Column::Info, {120, 32, 128, 16}}}, {0, 0, 1280, 720}, 1280, 720).columns, "info only: game's places");
    }
    {
        // A window appearing a frame later does not move the others: the bag list alone, then with its description box.
        const Box view{-213, 0, 1706, 720};
        const Result alone = arrange({{Column::List, {16, 16, 144, 136}}}, view, 1280, 720);
        const Result both = arrange({{Column::List, {16, 16, 144, 136}}, {Column::Info, {16, 160, 144, 16}}}, view, 1280, 720);
        const Result sub = arrange({{Column::Menu, {8, 8, 64, 96}}, {Column::List, {16, 16, 144, 136}}, {Column::Info, {16, 160, 144, 16}}}, view, 1280, 720);
        check(alone.columns && both.columns && sub.columns, "bag: columns");
        const auto same = [](const Box& a, const Box& b) { return std::fabs(a.x - b.x) < 0.01f && std::fabs(a.y - b.y) < 0.01f && std::fabs(a.w - b.w) < 0.01f; };
        check(same(alone.boxes[0], both.boxes[0]) && same(both.boxes[0], sub.boxes[1]), "list stays put");
        check(same(both.boxes[1], sub.boxes[2]), "description stays put");
        // The ground root menu, then its area name and rank boxes.
        const Result menu = arrange({{Column::Menu, {16, 16, 56, 72}}, {Column::Info, {104, 32, 136, 16}}}, view, 1280, 720);
        const Result more = arrange({{Column::Menu, {16, 16, 56, 72}}, {Column::Info, {104, 32, 136, 16}}, {Column::Info, {16, 136, 224, 40}}}, view, 1280, 720);
        check(menu.columns && more.columns && same(menu.boxes[0], more.boxes[0]), "root menu stays put");
    }
    {
        // Above a talk box: columns end above `bottom`.
        const Result r = arrange(bag, {-213, 0, 1706, 720}, 1280, 720, 500);
        for (const Box& b : r.boxes) check(!r.columns || b.y + b.h <= 500.5f, "above the talk box");
    }
    {
        // 32:9: the spread stays within about 2:1 of the height around the centre.
        const Result r = arrange(bag, {0, 0, 2560, 720}, 2560, 720);
        check(r.columns && r.boxes[2].x >= 1280 - 720 - 1 && r.boxes[0].x + r.boxes[0].w <= 1280 + 720 + 1, "32:9 spread capped");
    }
    if (failures) return 1;
    std::puts("menu_layout: ok");
    return 0;
}
