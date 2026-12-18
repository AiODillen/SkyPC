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
            CHECK_AT(l.font <= picture.h * 0.0271f * card_scale, w, h, a, n);
            // Where the game's windows (from 8 DS pixels in, with their frames) have room beside the overlays, they keep it.
            const float s = picture.h / 192.0f, core_left = picture.x + picture.w / 2 - 128 * s;
            if (core_left + 7 * s >= w * 0.12f)
                for (const overlay::Box* b : {&l.cards, &l.floor, &l.map}) CHECK_AT(b->right() <= core_left + 8 * s, w, h, a, n);
        }
    }
}

// The co-op turn pill: inside the picture, centred, at its top, within its share of the width, so it is clear of the cards' column and the
// floor tab (automatic places) for every size, number of chips and card size.
void check_turn(int w, int h, Aspect aspect) {
    const overlay::Box screen{0, 0, float(w), float(h)};
    const overlay::Box picture = picture_for(w, h, aspect);
    const int a = int(aspect);
    for (int chips = 2; chips <= 4; chips++) for (int n : {0, 2, 4}) for (float card_scale : {0.5f, 1.0f, 2.0f}) {
        overlay::Input in;
        in.screen = screen;
        in.picture = picture;
        in.cards = n;
        in.card_scale = card_scale;
        in.floor = in.map = n > 0;
        in.turn = chips;
        const overlay::Layout l = overlay::layout(in);
        CHECK_AT(l.turn.w > 0 && l.turn.h > 0 && l.turn_font > 0, w, h, a, chips);
        CHECK_AT(inside(l.turn, screen), w, h, a, chips);
        CHECK_AT(l.turn.x >= picture.x - 0.5f && l.turn.right() <= picture.right() + 0.5f, w, h, a, chips);
        CHECK_AT(l.turn.y >= std::max(0.0f, picture.y) - 0.5f && l.turn.y < picture.y + picture.h * 0.05f + 1.0f, w, h, a, chips);
        CHECK_AT(std::abs(l.turn.x + l.turn.w / 2 - (picture.x + picture.w / 2)) < 0.6f, w, h, a, chips);  // (centred)
        CHECK_AT(l.turn.w <= overlay::kTurnMaxShare * picture.w + 0.5f, w, h, a, chips);
        CHECK_AT(l.turn.h < picture.h * 0.14f, w, h, a, chips);  // (a note, not a banner)
        CHECK_AT(std::abs(l.turn.w - overlay::turn_width_em(chips) * l.turn_font) < 0.5f, w, h, a, chips);
        // Clear of the automatic column's panels.
        for (const overlay::Box* b : {&l.cards, &l.floor, &l.map}) CHECK_AT(b->w <= 0 || b->right() <= l.turn.x + 0.5f, w, h, a, chips);
        if (picture.h >= 540 && picture.w >= 700) CHECK_AT(l.turn_font >= 8.0f, w, h, a, chips);  // (readable at ordinary sizes)
        // Not asked: no pill, and the rest of the layout is the same.
        in.turn = 0;
        const overlay::Layout without = overlay::layout(in);
        CHECK_AT(without.turn.w == 0 && without.cards.x == l.cards.x && without.cards.w == l.cards.w && without.map.y == l.map.y, w, h, a, chips);
    }
}

// Panels placed by the player: inside the area at every position (corners included), the map's floor tab with it, the same sizes
// as the column at 100% (moving never resizes), and position_of gives back the position of a placed box.
void check_placed(int w, int h, Aspect aspect) {
    const overlay::Box screen{0, 0, float(w), float(h)};
    const int a = int(aspect);
    overlay::Input in;
    in.screen = screen;
    in.picture = picture_for(w, h, aspect);
    in.cards = 4;
    in.floor = in.map = true;
    const overlay::Layout automatic = overlay::layout(in);
    for (float fx : {0.0f, 0.3f, 1.0f}) for (float fy : {0.0f, 0.5f, 1.0f}) for (float scale : {1.0f, 2.0f}) {
        in.card_scale = in.map_scale = scale;
        in.cards_at[0] = fx, in.cards_at[1] = fy, in.map_at[0] = 1 - fx, in.map_at[1] = 1 - fy;
        const overlay::Layout l = overlay::layout(in);
        for (const overlay::Box* b : {&l.cards, &l.floor, &l.map, &l.map_group}) CHECK_AT(inside(*b, l.area), w, h, a, 4);
        CHECK_AT(inside(l.map, l.map_group) && inside(l.floor, l.map_group) && l.floor.bottom() <= l.map.y + 0.5f, w, h, a, 4);
        if (scale == 1 && l.cards.h <= l.area.h && l.map_group.h <= l.area.h && automatic.font == l.font) {
            CHECK_AT(std::abs(l.cards.w - automatic.cards.w) < 0.5f && std::abs(l.map.w - automatic.map.w) < 0.5f, w, h, a, 4);
        }
        float back[2];
        overlay::position_of(l.area, l.cards.w, l.cards.h, l.cards.x, l.cards.y, back);
        if (l.area.w - l.cards.w > 1) CHECK_AT(std::abs(back[0] - fx) < 0.01f, w, h, a, 4);
        if (l.area.h - l.cards.h > 1) CHECK_AT(std::abs(back[1] - fy) < 0.01f, w, h, a, 4);
        if (fx == 1.0f) CHECK_AT(!l.floor_right && l.floor.x == l.map.x, w, h, a, 4);  // (the map is at the left then)
        if (fx == 0.0f) CHECK_AT(l.floor_right && std::abs(l.floor.right() - l.map_group.right()) < 0.5f, w, h, a, 4);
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
    // A placed map at 200% grows past the 20% column (up to 30% of the window); in the column it stays capped.
    overlay::Input wide;
    wide.screen = wide.picture = {0, 0, 1280, 720};
    wide.picture = picture_for(1280, 720, Aspect::Auto);
    wide.cards = 2;
    wide.floor = wide.map = true;
    wide.map_scale = wide.card_scale = 2;
    const auto capped = overlay::layout(wide);
    wide.map_at[0] = wide.map_at[1] = 1;
    wide.cards_at[0] = 1, wide.cards_at[1] = 0;
    const auto grown = overlay::layout(wide);
    CHECK_AT(grown.map.w > capped.map.w + 10 && grown.map.w <= 1280 * 0.30f + 0.5f, 1280, 720, 0, 2);
    CHECK_AT(grown.cards.w > capped.cards.w + 10 && grown.map.right() > 1265 && grown.cards.right() > 1265 && grown.cards.y < 20, 1280, 720, 0, 2);
    const bool table = argc > 1 && std::strcmp(argv[1], "--table") == 0;
    const int sizes[][2] = {{640, 360},   {640, 480},   {800, 600},   {1024, 768},  {1280, 720},  {1280, 800},  {1366, 768},
                            {1440, 900},  {1600, 900},  {1920, 1080}, {1920, 1200}, {2560, 1080}, {2560, 1440}, {2560, 1600},
                            {3440, 1440}, {3840, 1600}, {3840, 2160}, {5120, 1440}, {5120, 2160}, {7680, 2160}, {7680, 4320},
                            {1080, 1920}, {768, 1024},  {1000, 1000}, {2160, 3840}, {1200, 300},  {3000, 600}};
    const Aspect aspects[] = {Aspect::Auto, Aspect::Original, Aspect::W16x9, Aspect::W16x10, Aspect::W21x9, Aspect::W32x9};
    for (Aspect aspect : aspects) {
        for (const auto& s : sizes) check(s[0], s[1], aspect), check_placed(s[0], s[1], aspect), check_turn(s[0], s[1], aspect);
        for (int w = 400; w <= 8000; w += 173)  // and a sweep of odd sizes
            for (int h = 300; h <= 4400; h += 151) check(w, h, aspect), check_turn(w, h, aspect);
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
