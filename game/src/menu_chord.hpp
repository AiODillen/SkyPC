// The gamepad's menu chord (R + Start opens the menu, see ui/input.cpp) must not reach the game: R alone is "talk with partner" in
// town, and the game read it for the few frames before the interface took the keys (issue #3). From the moment both are held
// until both are let go the game sees neither; one pressed alone is the game's as before.
#pragma once

namespace input {

class MenuChordFilter {
public:
    // The buttons' state this frame; returns whether the chord is on (the game gets neither R nor Start).
    bool update(bool start_held, bool r_held) {
        if (start_held && r_held) on_ = true;
        else if (!start_held && !r_held) on_ = false;
        return on_;
    }

private:
    bool on_ = false;
};

}  // namespace input
