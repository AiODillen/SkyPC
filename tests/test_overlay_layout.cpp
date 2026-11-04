// overlay::layout (the dungeon overlays: team cards, floor tab, map) at every window size and aspect setting: the picture comes
// from Presenter::layout with the extra width the game would use in a dungeon, and the rules of overlay_layout.hpp are checked.
#include <algorithm>
#include <cstdio>
#include <cstring>

#include "overlay_layout.hpp"
#include "settings.hpp"
#include "video.hpp"

static int failures = 0;
static int reported = 0;
#define CHECK_AT(cond, w, h, a, n)                                                                                         \
    do {                                                                                                                  \
        if (!(cond)) {                                                                                                    \
            failures++;                                                                                                   \
            if (reported++ < 30)                                                                                          \
                std::fprintf(stderr, "%s:%d: %dx%d aspect %d cards %d: CHECK failed: %s\n", __FILE__, __LINE__, w, h, a, n, \
                             #cond);                                                                                      \
        }                                                                                                                 \
    } while (0)

namespace {

constexpr int kMaxDungeonExtra = 112;  // (cfie::kMaxDungeonExtra)

overlay::Box picture_for(int w, int h, Aspect aspect) {
    const int extra = std::min(aspect == Aspect::Auto ? window_extra(w, h) : aspect_extra(aspect), kMaxDungeonExtra);
    video::Presenter p;
    p.set_wide(extra, true);
    p.set_dungeon(true);
    video::LayoutSettings l;
    l.swap = true;
    p.layout(w, h, l);
    const video::Rect& r = p.main_rect();
    return {float(r.x), float(r.y), float(r.w), float(r.h)};
}

bool inside(const overlay::Box& b, const overlay::Box& s) {
    return b.w <= 0 || (b.x >= s.x - 0.5f && b.y >= s.y - 0.5f && b.right() <= s.right() + 0.5f && b.bottom() <= s.bottom() + 0.5f);
}

void check(int w, int h, Aspect aspect) {
    const overlay::Box screen{0, 0, float(w), float(h)};
    const overlay::Box picture = picture_for(w, h, aspect);
    const int a = int(aspect);
    for (int n = 1; n <= 4; n++) {
        overlay::Input in;
        in.screen = screen;
        in.picture = picture;
        in.cards = n;
        in.floor = in.map = true;
        for (float card_scale : {0.5f, 1.0f, 2.0f}) for (float map_scale : {0.5f, 1.0f, 2.0f})
        for (float map_aspect : {0.8f, 1.75f, 3.0f}) {
            in.card_scale = card_scale;
            in.map_scale = map_scale;
            in.map_aspect = map_aspect;
            const overlay::Layout l = overlay::layout(in);
            // Everything on the window, in a column at most 20% of its width.
            for (const overlay::Box* b : {&l.cards, &l.floor, &l.map}) {
                CHECK_AT(inside(*b, screen), w, h, a, n);
                CHECK_AT(b->right() <= w * 0.20f + 0.5f, w, h, a, n);
            }
            // Within the picture's height (not on bars above/below it): cards at its top, the floor tab and map at its bottom,
            // a clear middle between them.
            const float top = std::max(0.0f, picture.y), bottom = std::min(float(h), picture.bottom()), span = bottom - top;
            const float room = span * 0.97f;
            CHECK_AT(l.cards.bottom() + 0.14f * room <= l.floor.y, w, h, a, n);
            CHECK_AT(l.floor.bottom() <= l.map.y + 0.5f, w, h, a, n);
            CHECK_AT(l.cards.y >= top - 0.5f && l.map.bottom() <= bottom + 0.5f, w, h, a, n);
            CHECK_AT(l.cards.y < top + span * 0.05f && l.map.bottom() > bottom - span * 0.05f, w, h, a, n);
            // Cards not stretched; the map keeps its shape; text readable at ordinary window sizes.
            CHECK_AT(l.cards.w <= 15.0f * l.font + 0.5f, w, h, a, n);
            const float inner_w = l.map.w - 2 * l.pad, inner_h = l.map.h - 2 * l.pad;
            CHECK_AT(inner_h > 0 && std::abs(inner_w / inner_h - map_aspect) < 0.02f, w, h, a, n);
            if (card_scale == 1 && map_scale == 1 && std::min(w, h) >= 540 && picture.h >= 540)
                CHECK_AT(l.font >= 9.0f, w, h, a, n);
            CHECK_AT(l.font <= picture.h * 0.0211f * card_scale, w, h, a, n);
            // Where the game's windows (from 8 DS pixels in, with their frames) have room beside the overlays, they keep it.
            const float s = picture.h / 192.0f, core_left = picture.x + picture.w / 2 - 128 * s;
            if (core_left + 7 * s >= w * 0.12f)
                for (const overlay::Box* b : {&l.cards, &l.floor, &l.map}) CHECK_AT(b->right() <= core_left + 8 * s, w, h, a, n);
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    // Independent requests must actually change the rendered sizes when space permits.
    overlay::Input independent;
    independent.screen = independent.picture = {0, 0, 3840, 2160};
    independent.cards = 1;
    independent.floor = independent.map = true;
    const auto normal = overlay::layout(independent);
    independent.card_scale = 0.5f;
    const auto small_cards = overlay::layout(independent);
    CHECK_AT(small_cards.font < normal.font && small_cards.cards.h < normal.cards.h, 3840, 2160, 0, 1);
    CHECK_AT(std::abs(small_cards.map.w - normal.map.w) < 0.01f, 3840, 2160, 0, 1);
    independent.card_scale = 1;
    independent.map_scale = 0.5f;
    const auto small_map = overlay::layout(independent);
    CHECK_AT(small_map.map.w < normal.map.w && small_map.map.h < normal.map.h, 3840, 2160, 0, 1);
    CHECK_AT(std::abs(small_map.font - normal.font) < 0.01f, 3840, 2160, 0, 1);
    independent.map_scale = 2;
    const auto large_map = overlay::layout(independent);
    CHECK_AT(large_map.map.w - 2 * large_map.pad >= normal.map.w - 2 * normal.pad, 3840, 2160, 0, 1);
    const bool table = argc > 1 && std::strcmp(argv[1], "--table") == 0;
    const int sizes[][2] = {{640, 360},   {640, 480},   {800, 600},   {1024, 768},  {1280, 720},  {1280, 800},  {1366, 768},
                            {1440, 900},  {1600, 900},  {1920, 1080}, {1920, 1200}, {2560, 1080}, {2560, 1440}, {2560, 1600},
                            {3440, 1440}, {3840, 1600}, {3840, 2160}, {5120, 1440}, {5120, 2160}, {7680, 2160}, {7680, 4320},
                            {1080, 1920}, {768, 1024},  {1000, 1000}, {2160, 3840}, {1200, 300},  {3000, 600}};
    const Aspect aspects[] = {Aspect::Auto, Aspect::Original, Aspect::W16x9, Aspect::W16x10, Aspect::W21x9, Aspect::W32x9};
    for (Aspect aspect : aspects) {
        for (const auto& s : sizes) check(s[0], s[1], aspect);
        for (int w = 400; w <= 8000; w += 173)  // and a sweep of odd sizes
            for (int h = 300; h <= 4400; h += 151) check(w, h, aspect);
    }
    if (table) {  // a look at the numbers: --table
        for (const auto& s : sizes) {
            overlay::Input in;
            in.screen = {0, 0, float(s[0]), float(s[1])};
            in.picture = picture_for(s[0], s[1], Aspect::Auto);
            in.cards = 4;
            in.floor = in.map = true;
            const overlay::Layout l = overlay::layout(in);
            std::printf("%5dx%-5d picture %5.0fx%-5.0f column %5.0f (%4.1f%%) font %5.1f cards %4.0fx%-4.0f map %4.0fx%-4.0f clear %4.1f%%\n",
                        s[0], s[1], in.picture.w, in.picture.h, l.column, 100 * l.column / s[0], l.font, l.cards.w, l.cards.h,
                        l.map.w, l.map.h, 100 * (l.floor.y - l.cards.bottom()) / s[1]);
        }
    }
    if (failures) std::fprintf(stderr, "%d failures\n", failures);
    return failures ? 1 : 0;
}
