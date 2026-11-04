// Where the dungeon overlays go on the window (pure geometry, no UI): the team cards at the top left, the map at the bottom left
// with the floor tab over it, and the middle of the left edge left clear. Works for any window size and picture placement
// (letterbox bars beside or above the picture included: vertically the HUD stays within the picture); tests/test_overlay_layout.cpp
// checks the rules over many sizes.
#pragma once

namespace overlay {

struct Box {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
};

struct Input {
    Box screen;              // the window (pixels)
    Box picture;             // the main picture on it: the DS screen 192 pixels tall, 256 + 2 * extra wide
    int cards = 0;           // team members shown (0-4)
    bool floor = false;      // the floor tab is shown
    bool map = false;        // the map is shown
    float map_aspect = 1.75f;  // the shown part of the map, width / height
    float card_scale = 1.0f;  // requested card/text and map sizes; effective sizes shrink to fit
    float map_scale = 1.0f;
};

struct Layout {
    float column = 0;            // the column's width from the window's left edge (at most 20% of the window)
    float font = 0, card_h = 0, gap = 0, pad = 0;
    Box cards, floor, map;       // map: its frame; the image fills it less `pad` on each side
};

// The rules: the column is 20% of the window's width, or less, the room left of the game's 4:3 part plus 7 DS pixels (the game's
// windows start 16 pixels in and their frames 8) when that is at least 12% of the window, so nothing covers the game's windows.
// Sizes follow the picture's height (font 2.1% of it), the column's width and a cap on a card's width (15 em). The map is at most
// 30% of the column's height at map_scale=1. Card/text and map scales are independent requests (50-200%); both remain inside
// the column. If the window is too short for cards, a clear middle (15% of the height), the floor tab and the map, everything
// shrinks to fit. Portrait proportions, map crop/aspect and icon alignment are preserved by scaling their whole panel.
Layout layout(const Input& in);

}  // namespace overlay
