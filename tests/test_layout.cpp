// Presenter::layout (pure geometry, no GL context): which screen is main, where the picture-in-picture goes.
#include <cstdio>

#include "video.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

namespace {

bool overlaps(const video::Rect& a, const video::Rect& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

video::LayoutSettings eos() {  // the player's EoS layout with the optional inset switched on
    video::LayoutSettings l;
    l.swap = true;
    l.second_screen = true;
    return l;
}

void test_default_is_one_screen() {
    video::Presenter p;
    video::LayoutSettings l;
    l.swap = true;
    p.layout(1920, 1080, l);
    CHECK(p.view_count() == 1);
    CHECK(p.view(0).screen == 1);
}

void test_wide_window_uses_the_pillar() {
    video::Presenter p;
    p.layout(1920, 1080, eos());
    CHECK(p.view_count() == 2);
    CHECK(p.view(0).screen == 1);  // bottom screen main
    CHECK(p.view(1).screen == 0);
    CHECK(!overlaps(p.view(0).rect, p.view(1).rect));  // the inset is beside the main screen, not over it
    CHECK(p.view(1).rect.x >= p.view(0).rect.x + p.view(0).rect.w);
    CHECK(p.view(1).rect.x + p.view(1).rect.w <= 1920);
    CHECK(p.view(1).rect.h >= 1080 * 0.14f);
}

void test_tall_window_uses_the_bar() {
    video::Presenter p;
    p.layout(752, 906, eos());
    CHECK(p.view_count() == 2);
    CHECK(!overlaps(p.view(0).rect, p.view(1).rect));
    CHECK(p.view(1).rect.y + p.view(1).rect.h <= p.view(0).rect.y);  // in the bar above
}

void test_square_window_falls_back_to_the_corner() {
    video::Presenter p;
    p.layout(800, 600, eos());  // exactly 4:3: no free bars
    CHECK(p.view_count() == 2);
    CHECK(overlaps(p.view(0).rect, p.view(1).rect));
    CHECK(p.view(1).rect.x < 100 && p.view(1).rect.y < 100);  // top left
}

void test_margin_off_keeps_the_corner() {
    video::Presenter p;
    video::LayoutSettings l = eos();
    l.pip_in_margin = false;
    p.layout(1920, 1080, l);
    CHECK(overlaps(p.view(0).rect, p.view(1).rect));
}

void test_dungeon_hides_the_inset() {
    video::Presenter p;
    p.layout(1920, 1080, eos());
    p.set_dungeon(true);
    CHECK(p.view_count() == 1);
    CHECK(p.view(0).screen == 1);
    p.set_dungeon(false);
    CHECK(p.view_count() == 2);
    video::LayoutSettings l = eos();
    l.dungeon_inset = true;
    p.layout(1920, 1080, l);
    p.set_dungeon(true);
    CHECK(p.view_count() == 2);
}

void test_touch_follows_the_layout() {
    video::Presenter p;
    p.layout(1920, 1080, eos());
    const video::Rect& r = p.view(0).rect;  // bottom screen in the middle
    float lx = 0, ly = 0;
    CHECK(p.screen_at(r.x + r.w / 2, r.y + r.h / 2, &lx, &ly) == 1);
    CHECK(lx > 120 && lx < 136 && ly > 90 && ly < 102);
    const video::Rect& i = p.view(1).rect;
    CHECK(p.screen_at(i.x + 1, i.y + 1, &lx, &ly) == 0);
}

}  // namespace

// Issue #3: a screen with the game's Controls chart is never the main view or the inset in the single layout, whichever
// screen the player's swap picks; with a chart on both (or the other screen blank) nothing is switched.
void test_chart_screen_is_never_main() {
    for (const bool swap : {false, true}) {
        for (const bool second : {false, true}) {
            video::Presenter p;
            video::LayoutSettings l;
            l.swap = swap;
            l.second_screen = second;
            p.layout(1920, 1080, l);
            p.set_chart_screens(1);  // the top screen shows the chart
            CHECK(p.main_screen() == 1);
            for (int i = 0; i < p.view_count(); i++) CHECK(p.view(i).screen == 1);
            p.set_chart_screens(2);  // the bottom screen
            CHECK(p.main_screen() == 0);
            for (int i = 0; i < p.view_count(); i++) CHECK(p.view(i).screen == 0);
            p.set_chart_screens(0);
            CHECK(p.main_screen() == (swap ? 1 : 0));  // gone: the player's choice again
        }
    }
    video::Presenter p;
    video::LayoutSettings l;
    p.layout(1920, 1080, l);
    p.set_chart_screens(3);  // both: nothing better to show
    CHECK(p.main_screen() == 0);
}

// A talk box beside a stacked cutscene pair (set_scene_aside): the pair glides to the left and back.
void test_stacked_pair_moves_aside() {
    video::Presenter p;
    video::LayoutSettings l;
    p.layout(1280, 720, l);
    p.set_scene_both(true);
    p.step_glide(10);
    CHECK(p.scene_stacked() && p.view_count() == 2);
    const float centred = p.view(0).rect.x, w = p.view(0).rect.w;
    p.set_scene_aside(40);
    CHECK(p.view(0).rect.x == centred);  // (a glide, no jump)
    p.step_glide(0.4f);
    CHECK(p.view(0).rect.x < centred && p.view(0).rect.x > 40);
    p.step_glide(10);
    CHECK(p.view(0).rect.x == 40 && p.view(1).rect.x == 40 && p.view(0).rect.w == w);
    p.layout(1280, 720, l);  // (laid out every frame: stays)
    CHECK(p.view(0).rect.x == 40);
    p.set_scene_aside(-1);
    p.step_glide(10);
    CHECK(p.view(0).rect.x == centred);
    p.set_scene_both(false);
    p.set_scene_aside(40);  // (one screen alone is never moved)
    p.step_glide(10);
    CHECK(p.view_count() == 1 && p.view(0).rect.x != 40);
}

// While the camera moves in from two screens to one, a talk box is laid out where the screen is going to be, not on the small
// picture it is coming from.
void test_target_rect_during_a_glide() {
    video::Presenter p;
    video::LayoutSettings l;
    p.layout(1280, 720, l);
    const float alone = p.view(0).rect.h;
    const int main_screen = p.view(0).screen;
    p.set_scene_both(true);
    CHECK(p.target_rect_of_screen(0) && p.target_rect_of_screen(0)->h == 360);
    p.step_glide(10);
    p.set_scene_both(false);
    CHECK(p.rect_of_screen(main_screen)->h < alone);
    CHECK(p.target_rect_of_screen(main_screen) && p.target_rect_of_screen(main_screen)->h == alone);
    CHECK(!p.target_rect_of_screen(1 - main_screen));  // (the screen leaving)
    p.step_glide(10);
    CHECK(p.target_rect_of_screen(main_screen)->h == alone);
}

int main() {
    test_target_rect_during_a_glide();
    test_stacked_pair_moves_aside();
    test_chart_screen_is_never_main();
    test_default_is_one_screen();
    test_wide_window_uses_the_pillar();
    test_tall_window_uses_the_bar();
    test_square_window_falls_back_to_the_corner();
    test_margin_off_keeps_the_corner();
    test_dungeon_hides_the_inset();
    test_touch_follows_the_layout();
    if (failures) std::fprintf(stderr, "%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
