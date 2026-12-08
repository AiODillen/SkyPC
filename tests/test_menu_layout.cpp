// The custom menu layout (game/src/menu_layout.cpp): columns in order across the window, one scale, DS proportions kept,
// everything inside the visible picture, no overlaps; the game's own places when there is no room.
#include <cmath>
#include <cstdio>
#include <utility>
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
    {   // beside_summary: a job list (26x17 tiles), its hint box, the job's actions and the Yes/No over them, with the Job Summary
        // (28x20 tiles) the DS shows on its other screen, at 16:9, 4:3, 21:9 and a small window
        const eos::menu_layout::Box list{16, 16, 208, 136}, hint{16, 160, 208, 16}, actions{176, 40, 64, 48}, yesno{176, 112, 64, 32};
        for (const auto [W, H] : {std::pair{1280.0f, 720.0f}, std::pair{960.0f, 720.0f}, std::pair{1680.0f, 720.0f}, std::pair{640.0f, 480.0f}, std::pair{2560.0f, 1440.0f}}) {
            const eos::menu_layout::Box area{0, 0, W, H};
            const auto alone = eos::menu_layout::beside_summary({list, hint}, 224, 160, area, H / 192.0f);
            const auto menus = eos::menu_layout::beside_summary({list, hint, actions, yesno}, 224, 160, area, H / 192.0f);
            check(alone.ok && menus.ok && menus.boxes.size() == 4, "job summary: arranged");
            if (!alone.ok || !menus.ok) continue;
            auto all = menus.boxes; all.push_back(menus.summary);
            for (const auto& b : all) check(b.x >= 0 && b.y >= 0 && b.x + b.w <= W + 0.5f && b.y + b.h <= H + 0.5f, "job summary: inside the window");
            for (const auto& b : menus.boxes) check(!overlap(b, menus.summary), "job summary: covers neither the list nor a menu");
            check(std::fabs(menus.summary.w - 224 * menus.scale) < 0.5f && std::fabs(menus.summary.h - 160 * menus.scale) < 0.5f, "job summary: DS proportions");
            check(menus.summary.x > menus.boxes[0].x + menus.boxes[0].w, "job summary: right of the list");
            check(std::fabs(menus.summary.y - menus.boxes[0].y) < 0.5f, "job summary: level with the list's top");
            // the list's screen keeps the game's own relative places (a submenu lies where the game puts it)
            check(std::fabs(menus.boxes[2].x - menus.boxes[0].x - 160 * menus.scale) < 0.5f && std::fabs(menus.boxes[1].y - menus.boxes[0].y - 144 * menus.scale) < 0.5f, "job summary: the game's places");
            // a submenu opening moves nothing
            check(std::fabs(alone.boxes[0].x - menus.boxes[0].x) < 0.5f && std::fabs(alone.summary.x - menus.summary.x) < 0.5f && alone.scale == menus.scale, "job summary: stable with submenus");
            check(menus.scale <= H / 192.0f + 1e-3f, "job summary: never larger than the picture's scale");
        }
        // a talk box under it: the area ends above the box
        const auto cut = eos::menu_layout::beside_summary({list, hint}, 224, 160, {0, 0, 1280, 500}, 3.75f);
        check(cut.ok && cut.summary.y + cut.summary.h <= 500.5f, "job summary: above a talk box");
        check(!eos::menu_layout::beside_summary({}, 224, 160, {0, 0, 1280, 720}, 3.75f).ok, "job summary: no list, nothing");
    }

    using namespace eos::menu_layout;
    {   // full_view: stacked screens are half the window high; the talk box is laid out on the picture one screen alone would have
        const Box half{460, 360, 360, 360};  // a 4:3 picture would be 480x360; here the lower stacked screen at 1280x720
        const Box a = full_view({400, 360, 480, 360}, 1280, 720);
        check(a.x == 160 && a.y == 0 && a.w == 960 && a.h == 720, "full view: window height, centred, the screen's shape");
        const Box wide = full_view({320, 360, 640, 360}, 1280, 720);
        check(wide.x == 0 && wide.w == 1280 && wide.h == 720, "full view: a wide screen fills the window");
        const Box very_wide = full_view({130, 360, 1020, 360}, 1280, 720);  // (a wide stacked pair, cut at the sides unstacked)
        check(very_wide.h == 720 && very_wide.w == 1280 && very_wide.x == 0, "full view: a very wide screen keeps the window height");
        const Box narrow = full_view({0, 400, 480, 360}, 480, 800);
        check(narrow.w == 480 && narrow.h == 360 && narrow.y == 220, "full view: a narrow window limits it by its width");
        check(full_view(half, 0, 0).w == half.w, "full view: no window, unchanged");
    }
    {   // talk_over (user, 2026-12-08): over one screen the box, its portrait and name tag stay inside the game's own box
        const auto inside = [](const TalkOver& t, Box f, bool face) {
            const bool box = t.box.x - 0.015f * t.box.w >= f.x - 0.5f && t.box.x + 1.025f * t.box.w <= f.x + f.w + 0.5f
                             && t.box.y - 9.4f * t.ds >= f.y - 0.5f && t.box.y + 1.09f * t.box.h <= f.y + f.h + 0.5f;
            return box && (!face || (t.face.x >= f.x - 0.5f && t.face.y >= f.y - 0.5f && t.face.y + t.face.h <= f.y + f.h + 0.5f));
        };
        const Box view{0, 0, 1280, 720};  // (3.75 window px per DS px; the game's box 16,136 224x40 is drawn about 235 x 49)
        const Box foot{(16 - 5.5f + 42.667f) * 3.75f, 132 * 3.75f, 235 * 3.75f, 49 * 3.75f};
        for (const bool face : {false, true})
            for (const float size : {1.0f, 1.5f}) {
                const TalkOver t = talk_over(view, 16, 136, 224, 40, face, true, size);
                check(inside(t, foot, face), "talk over: inside the game's box");
                check(t.box.x + 1.025f * t.box.w >= foot.x + foot.w - 1, "talk over: as wide as the game's box");
                check(t.ds >= 0.9f * 3.75f, "talk over: text stays readable");
                check(3 * 9.6f * t.ds + 6.4f * t.ds <= t.box.h + 0.5f, "talk over: the game's three lines fit its height");
                check(3 * (t.box.w - 14 - 21.6f * t.ds) >= 437 * t.ds - 0.5f, "talk over: and its width");
                check(face ? t.face.w >= 45 * 3.75f && t.box.x >= t.face.x + t.face.w * 0.9f : t.face.w == 0, "talk over: the portrait at the left end");
            }
        // Short boxes (title help line, "Select a Song", the moves help): as large a text as the story box, not a third of it
        for (const auto& [h, named] : {std::pair<float, bool>{16, false}, {24, false}, {32, false}, {32, true}}) {
            const TalkOver t = talk_over(view, 16, 176 - h, 224, h, false, named, 1.0f);
            const float rows = h < 20 ? 1.0f : 2.0f, fy = (176 - h - 4) * 3.75f;
            check(t.ds >= 3.75f - 0.01f, "talk over: short box keeps the text size");
            check(rows * 9.6f * t.ds + 6.4f * t.ds <= t.box.h + 0.5f, "talk over: short box holds its rows");
            check(t.box.y - (named ? 9.4f * t.ds : 0) >= fy - 0.5f && t.box.y + 1.09f * t.box.h <= fy + (h + 9) * 3.75f + 0.5f,
                  "talk over: short box inside the game's");
        }
        const TalkOver top = talk_over(view, 16, 8, 224, 40, false, true, 1.0f);
        check(top.box.y < 100, "talk over: where the game's box is");
    }
    {   // side_talk (user, 2026-12-08): the game keeps the window's full height; text goes beside it only where there is room
        // (at 720: 250 px free), at most 67 % of the game's width; game and box are centred together. Pixels at 720 high.
        const auto near = [](float a, float b) { return a > b - 1 && a < b + 1; };
        const auto good = [&](float pw, float size, float w, float h, const char* what) {
            const SideTalk t = side_talk(pw, size, w, h);
            const float lines = std::ceil(436.8f * t.ds / (t.box.w - 16 * t.ds));
            check(t.fits && t.box.w <= 0.67f * pw + 0.5f && t.box.w >= std::min(h * 220 / 720, 0.67f * pw) - 0.5f, what);
            const float right = w - (t.box.x + t.box.w), gap = t.box.x - (t.picture_x + pw);
            check(t.picture_x > 0 && gap > 0 && near(t.picture_x, right), what);  // (centred as one group)
            check(t.box.y + t.box.h <= h && t.face.y >= 0 && t.face.y + t.face.h <= t.box.y && t.face.x + t.face.w <= t.box.x + t.box.w + 0.5f, what);
            check(lines * 9.6f * t.ds + 9.2f * t.ds <= t.box.h + 0.5f && t.ds <= t.box.w / 90 + 0.001f, what);
            return t;
        };
        check(near(good(480, 1.0f, 1280, 720, "side talk 16:9 narrow").box.w, 321.6f), "side talk 16:9 narrow: box 67 %");
        good(480, 1.0f, 960, 720, "side talk 4:3 narrow");
        check(good(1020, 1.0f, 1280, 720, "side talk 16:9 wide").box.w >= 219.5f, "side talk 16:9 wide: 260 px are enough");
        good(1020, 1.5f, 1680, 720, "side talk 21:9 wide, 150 %");
        good(1020, 1.0f, 2560, 720, "side talk 32:9 wide");
        good(533.33f, 1.5f, 1280, 800, "side talk 16:10, 150 %");
        check(!side_talk(1031, 1.0f, 1280, 720).fits, "side talk: 249 px are not enough");
        check(!side_talk(960, 1.0f, 960, 720).fits, "side talk 4:3 wide: the game fills the window");
        check(!side_talk(0, 1.0f, 1280, 720).fits, "side talk: no picture");
    }
    {   // keep_aside: moves at the first message and stays until the cutscene ends
        check(keep_aside(false, true, true, true, false), "aside: a message in a cutscene with room");
        check(!keep_aside(false, true, true, false, false), "aside: not before the first message");
        check(!keep_aside(false, true, true, true, true), "aside: not for a message over black screens");
        check(keep_aside(true, true, true, false, false), "aside: stays between messages");
        check(!keep_aside(true, true, true, true, true), "aside: black screens keep the box centred");
        check(!keep_aside(true, false, true, true, false), "aside: over with the cutscene");
        check(!keep_aside(true, true, false, true, false), "aside: back when the window no longer has room");
    }
    {   // Settled: a scene's stacked picture can widen a moment after it appears; nothing moves aside until its width holds
        Settled s;
        check(!s.update(480), "settled: not at once");
        for (int i = 0; i < Settled::kFrames - 1; ++i) s.update(480);
        check(s.update(480), "settled: after half a second of one width");
        check(!s.update(630), "settled: a new width starts over");
        for (int i = 0; i < 100; ++i) s.update(0);
        check(!s.update(0), "settled: no picture is never settled");
    }
    {   // hold_talk: a box that is going beside the pair is not drawn centred first (while the picture's width settles)
        check(hold_talk(false, true, true, false, false), "hold: a message while the width settles");
        check(!hold_talk(false, true, true, true, false), "hold: not once settled");
        check(!hold_talk(true, true, true, false, false), "hold: not when the pair is already aside");
        check(!hold_talk(false, false, true, false, false), "hold: not where the box stays centred");
        check(!hold_talk(false, true, false, false, false), "hold: nothing without a message");
        check(!hold_talk(false, true, true, false, true), "hold: not over black screens");
    }
    {   // slide_in: the box beside comes in with the sliding picture, never on top of it
        check(slide_in(400, 480, 43, 480) == 357, "slide: as far right as the picture still is");
        check(slide_in(43, 600, 43, 480) == 120, "slide: a picture still shrinking to its size reaches further right");
        check(slide_in(43, 480, 43, 480) == 0, "slide: at rest");
        check(slide_in(20, 480, 43, 480) == 0, "slide: never left of its place");
    }
    {   // lift_above: boxes of the game under a talk box that grew over them (the footprint quiz's answers) move up together
        const Box talk{40, 600, 880, 120};
        const std::vector<Box> answers = {{268, 463, 390, 34}, {268, 598, 390, 34}};
        check(lift_above(answers, talk, 40) == 632 - 560, "lift: the lowest box ends above the talk box and its name tag");
        check(lift_above({{268, 100, 390, 34}}, talk, 40) == 0, "lift: boxes already clear stay");
        check(lift_above({{930, 650, 20, 34}}, talk, 40) == 0, "lift: a box beside the talk box stays");
        check(lift_above({{268, 20, 390, 34}, {268, 598, 390, 34}}, talk, 40) == 20, "lift: never above the window's top");
    }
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
