// Custom menu layout (GOALS.md "Custom menu layouts that use the full screen"; user, 2026-11-07: "columns across width").
// While a menu is open, the native windows of its screen are spread over the whole window in three columns: menus at the
// left (root/parent/simple menus), the list in the middle (bag, team, moves, shop, advanced lists), boxes at the right
// (descriptions, area name, rank, team info). Each window keeps its DS proportions (the native panels draw the game's own
// layout scaled by width), all with one scale. Pure geometry: main.cpp feeds the windows and applies the boxes.
#pragma once

#include <vector>

namespace eos::menu_layout {

enum class Column { Menu, List, Info };
struct Box { float x = 0, y = 0, w = 0, h = 0; };
// One window: its column and its rectangle on its DS screen (DS px).
struct Item { Column column = Column::Menu; Box ds; };
struct Result {
    bool columns = false;   // false: keep the game's own places (not enough room, nothing to arrange)
    float scale = 0;        // window px per DS px
    std::vector<Box> boxes; // window px, one per item, in the items' order
};
// `view`: the screen's picture in window px (h = 192 DS px; w can be wider than the window, it is cropped);
// `win_w`/`win_h`: the window. `bottom`: window y the columns must end above (a talk box under them), 0 = none.
// One scale for all windows, at most 1.5x the picture's, at least 0.7x of it and 2 window px per DS px (or the picture's own
// scale, if that is smaller): where the columns do not fit at that (a 4:3 picture), the game's places stay.
// `boxes_alone`: boxes without a menu or list are arranged too (the boxes left for a few frames after a menu in columns
// closed, so they do not jump back to the game's places); otherwise such a set keeps the game's places.
Result arrange(const std::vector<Item>& items, Box view, float win_w, float win_h, float bottom = 0, bool boxes_alone = false);

// A job list with its Job Summary, which the DS shows on the other screen: single-screen play puts it right of the list.
// `ds`: the list screen's windows (DS px, the game's places: the list, its hint box, the job's actions over it), which keep their
// places relative to each other; `summary_w` x `summary_h`: the summary (DS px); `area`: the window px the pair may use (above a
// talk box, right of the HUD column); `max_scale`: window px per DS px at most (the picture's own). The scale and places come from
// the room the game's job screens take, so a submenu opening moves nothing.
struct Beside {
    bool ok = false;
    float scale = 0;
    std::vector<Box> boxes; // window px, one per `ds` item
    Box summary;
};
Beside beside_summary(const std::vector<Box>& ds, float summary_w, float summary_h, Box area, float max_scale);

// Talk boxes over stacked screens (user, 2026-12-07: everywhere): `screen` (window px) is one of two stacked pictures, half the
// window high; returns the picture that screen alone would have (same shape, as large as the window allows, centred), on which
// the talk box and its portrait are laid out so that they are as large as unstacked.
Box full_view(Box screen, float win_w, float win_h);

// Talk box rules (GOALS.md; user, 2026-12-08): it never hides more than the game's own box did.
// Over one screen: the box, its plate, name tag and portrait cut-in stay inside the rectangle the game's box is drawn in.
// `view`: the screen's picture (window px); `x`..`h`: the game's talk window (DS px); `size`: the Talk box size setting (1-1.5),
// which here only enlarges the text as far as the game's lines still fit (`h` says how many: one to three). `named`: a
// speaker's tag stands above the box. `ds`: text scale (window px per DS px).
struct TalkOver {
    Box box, face;  // face.w = 0 without a portrait
    float ds = 0;
};
TalkOver talk_over(Box view, float x, float y, float w, float h, bool portrait, bool named, float size);

// Over stacked screens: the game keeps the window's full height, always. Where enough width is left beside it (at a 720 px high
// window: 250 px = a 220 px box and three margins of 10; scales with the height) the box goes there, at most 67 % of the game's
// width, the portrait above its left end, and game and box are centred together. Else `fits` is false: the normal talk box
// (talk_over). `picture_w`: the stacked screens' width at full height.
struct SideTalk {
    bool fits = false;
    float picture_x = 0;  // where the stacked pair goes
    float ds = 0;
    Box box, face;  // as high as the game's three lines need at that width
};
SideTalk side_talk(float picture_w, float size, float win_w, float win_h);

// Whether the pair is moved aside this frame: from the first message of a cutscene to its end, as long as the window has room;
// never over black screens (nothing to make room for: the box is centred there).
inline bool keep_aside(bool aside, bool cutscene, bool fits, bool talk, bool black) { return cutscene && fits && !black && (aside || talk); }

// True once a picture width has held for kFrames frames in a row (one update per frame): a scene's stacked picture can widen a
// moment after it appears, and a pair moved aside before that would jump back.
struct Settled {
    static constexpr int kFrames = 30;
    float width = 0;
    int frames = 0;
    bool update(float w) {
        if (w != width) width = w, frames = 0;
        else if (frames < kFrames) ++frames;
        return w > 0 && frames >= kFrames;
    }
};

// A message that will move the pair aside once the picture's width has settled is not shown until then: drawn centred first,
// its box jumped aside half a second later.
inline bool hold_talk(bool aside, bool fits, bool talk, bool settled, bool black) { return fits && talk && !settled && !black && !aside; }

// How far right of its place the box beside is drawn while the pair (now at x, w wide) still glides to aside_x and its final
// width: it follows the picture's right edge (it can still be shrinking) instead of lying over it.
inline float slide_in(float x, float w, float aside_x, float final_w) { return std::max(0.0f, (x + w) - (aside_x + final_w)); }

// How far up the game's own boxes must move, together, to end above a talk box that grew over them (`clearance`: the name tag
// above it); boxes beside it do not count, and none goes above the window's top.
float lift_above(const std::vector<Box>& boxes, Box talk, float clearance);

// Keep the dungeon's team cards in view (user, 2026-11-29): the windows that cover `keep` (window px) move right of it, or below
// it, pushing the windows they then run into the same way (windows that overlapped before move together), or else right of it and
// narrower (proportions and bottom kept, at least 60%), as long as all stay inside win_w x win_h and no fixed window (movable[i]
// false: talk box, portrait) has to move; callers apply x, y, w and h. `rim`: a window's frame around its
// box; `gap`: room between frames. Returns false and leaves `boxes` as they were when neither direction fits.
bool clear_of(std::vector<Box>& boxes, const std::vector<bool>& movable, Box keep, float win_w, float win_h, float rim, float gap);

}  // namespace eos::menu_layout
