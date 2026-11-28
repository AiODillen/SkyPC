// Input bindings: what each DS button and app action is bound to on the keyboard and on a gamepad.
#pragma once

#include <SDL3/SDL.h>

#include "cfie_game.hpp"

#include <string>

namespace input {

enum class Action {
    // DS buttons
    A, B, X, Y, L, R, Start, Select, Up, Down, Left, Right,
    // App actions (pressed once, not held)
    OtherScreen, SwapScreens, Fullscreen, OpenMenu, ShowControls, ShowOriginal, CycleView,
    CycleLayout, SideScreenPosition, CycleRenderer, ResolutionDown, ResolutionUp, CycleFilter, CycleFrameRate,  // (were fixed keys)
    ShowHotkeys, SpeedUp, DungeonSpeed,
    UseMove1, UseMove2, UseMove3, UseMove4,  // in a dungeon: the leader uses that move
    AutoExplore,  // in a dungeon: the leader explores the floor on its own (cfie::auto_explore)
    WarpStairs, LevelUp, SkipFloors,  // cheats: in a dungeon, onto the stairs / team +5 levels / last floor or finish
    Count
};
constexpr int kActionCount = int(Action::Count);
constexpr int kFirstAppAction = int(Action::OtherScreen);

const char* action_label(Action a);  // for the menu, e.g. "Show other screen"
const char* action_group(Action a);  // its heading in the menu and on the Hotkeys page, e.g. "Window and view"
const char* action_help(Action a);   // one sentence for the Hotkeys page: what it does

// A gamepad input: a button, or an axis pushed one way (sticks) or pressed (triggers).
struct PadInput {
    enum class Kind : uint8_t { None, Button, Axis } kind = Kind::None;
    uint8_t index = 0;    // SDL_GamepadButton or SDL_GamepadAxis
    bool positive = true;  // axis direction (triggers are always positive)
    bool operator==(const PadInput&) const = default;

    static PadInput button(SDL_GamepadButton b) { return {Kind::Button, uint8_t(b), true}; }
    static PadInput axis(SDL_GamepadAxis a, bool positive) { return {Kind::Axis, uint8_t(a), positive}; }
};

struct Bindings {
    SDL_Scancode key[kActionCount]{};  // SDL_SCANCODE_UNKNOWN = unbound
    bool shift[kActionCount]{};        // app actions: the key with Shift held ("shift+F10"); a plain key does not fire with Shift
    PadInput pad[kActionCount]{};
    bool stick_moves = true;  // the left stick also works as the D-pad
    bool pad_stylus = true;   // the right stick moves a stylus cursor on the bottom screen, the right trigger touches
    int deadzone = 35;        // stick deadzone, percent of the full range
    // The character walks the stick's way at its speed, not the D-pad's eight directions (see cfie_pack_input).
    cfie::AnalogMovement analog_movement = cfie::AnalogMovement::SinglePlayer;

    static Bindings defaults();
    bool operator==(const Bindings&) const = default;
};

// Settings-file names: the action's key ("a", "other_screen"), and stable text forms of keys and pad inputs.
const char* action_id(Action a);
std::string key_to_string(SDL_Scancode sc);  // "" for none
bool key_from_string(const std::string& s, SDL_Scancode& out);
std::string pad_to_string(const PadInput& p);  // "east", "+leftx", "righttrigger", "" for none
bool pad_from_string(const std::string& s, PadInput& out);

// What to show for a binding: the key name for the user's keyboard layout, and the button name for the type of the
// connected gamepad (A/B/X/Y, Cross/Circle/Square/Triangle, LB/L1/L, ...).
std::string key_label(SDL_Scancode sc);
std::string pad_label(const PadInput& p, SDL_GamepadType type);

// Binds `a` to a key (or a pad input), as the settings menu does. An input another action already has changes places
// with it: that action gets what `a` had, so no input does two things. SDL_SCANCODE_UNKNOWN (or an empty PadInput)
// unbinds `a`.
void assign_key(Bindings& b, Action a, SDL_Scancode sc, bool shift = false);  // (`shift` only for app actions)

// What to show for an action's key, Shift included ("Shift+F10"); "" when unbound.
std::string binding_label(const Bindings& b, Action a);
// Settings-file form of an action's key, Shift included ("shift+F10"), and back.
std::string binding_to_string(const Bindings& b, Action a);
bool binding_from_string(const std::string& s, Bindings& b, Action a);
void assign_pad(Bindings& b, Action a, const PadInput& p);

// Whether a pad input is held, with `deadzone` (0-1) for stick axes.
bool pad_held(SDL_Gamepad* pad, const PadInput& p, float deadzone);

}  // namespace input
