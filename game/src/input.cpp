#include "input.hpp"

#include <cstring>

namespace input {

namespace {

struct ActionInfo {
    const char* id;     // settings file
    const char* label;  // menu
    const char* group;  // heading on the Controls and Hotkeys pages
    const char* help;   // the Hotkeys page
};
constexpr const char* kDs = "DS buttons";
constexpr const char* kView = "Window and view";
constexpr const char* kPicture = "Picture";
constexpr const char* kSpeed = "Speed";
constexpr const char* kDungeon = "In a dungeon";
constexpr const char* kCheats = "Cheats";
const ActionInfo kActions[kActionCount] = {
    {"a", "A", kDs, "The DS's A button."},
    {"b", "B", kDs, "The DS's B button."},
    {"x", "X", kDs, "The DS's X button."},
    {"y", "Y", kDs, "The DS's Y button."},
    {"l", "L", kDs, "The DS's L button."},
    {"r", "R", kDs, "The DS's R button."},
    {"start", "Start", kDs, "The DS's Start button."},
    {"select", "Select", kDs, "The DS's Select button."},
    {"up", "Up", kDs, "The D-pad."},
    {"down", "Down", kDs, "The D-pad."},
    {"left", "Left", kDs, "The D-pad."},
    {"right", "Right", kDs, "The D-pad."},
    {"other_screen", "Show other screen", kView, "Single layout: shows or hides the other DS screen as a small picture."},
    {"swap_screens", "Swap screens", kView, "Swaps which DS screen is the main one."},
    {"fullscreen", "Fullscreen", kView, "Fullscreen on or off (Alt+Enter does the same)."},
    {"open_menu", "Open menu", kView, "Opens this menu."},
    {"show_controls", "Show controls overlay", kView, "Shows which keys and buttons press the DS's buttons, while you play."},
    {"show_original", "Show original rendering", kPicture, "Shows the game's own DS pictures instead of the port's native ones."},
    {"cycle_view", "View: DS / 16:9 / 21:9", kView, "One screen at 16:9 or 21:9, or both DS screens side by side."},
    {"cycle_layout", "Layout", kView, "Single, main + side, stacked, side by side, or a second window for the other screen."},
    {"side_screen_position", "Side screen position", kView, "Main + side layout: the side screen at the top, middle or bottom."},
    {"cycle_renderer", "Renderer", kPicture, "Software (exactly as the DS) or OpenGL (higher resolution)."},
    {"resolution_down", "Resolution down", kPicture, "OpenGL: one step lower; past 1x it matches the window again."},
    {"resolution_up", "Resolution up", kPicture, "OpenGL: one step higher; past 16x it matches the window again."},
    {"cycle_filter", "Filter", kPicture, "Scaling to the window: nearest, linear or sharp."},
    {"cycle_frame_rate", "3D frame rate", kPicture, "3D at the game's 30 fps, smoothed to 60 fps, or to the display's rate."},
    {"show_hotkeys", "Show hotkeys", kView, "Opens this list of hotkeys."},
    {"speed_up", "Speed-up (on/off)", kSpeed, "The game runs faster while it is on (Settings > Game > Speed-up)."},
    {"dungeon_speed", "Dungeon speed (1x-4x)", kSpeed, "Walking, messages and animations in dungeons, 1x to 4x."},
    {"use_move_1", "Use move 1", kDungeon, "The leader uses its first move."},
    {"use_move_2", "Use move 2", kDungeon, "The leader uses its second move."},
    {"use_move_3", "Use move 3", kDungeon, "The leader uses its third move."},
    {"use_move_4", "Use move 4", kDungeon, "The leader uses its fourth move."},
    {"auto_explore", "Auto-explore (dungeon)", kDungeon, "The leader explores the floor on its own until something needs you."},
    {"warp_stairs", "Cheat: onto the stairs", kCheats, "The leader is put on the stairs."},
    {"level_up", "Cheat: team +5 levels", kCheats, "Every team member gains 5 levels."},
    {"skip_floors", "Cheat: last floor / finish dungeon", kCheats, "On to the last floor, or the dungeon is finished."},
};

// Settings-file names of the gamepad buttons, by position (SDL's own names call the bottom button "a").
const char* const kButtonIds[] = {
    "south",    "east",         "west",          "north", "back",   "guide",  "start",   "leftstick",
    "rightstick", "leftshoulder", "rightshoulder", "dpup",  "dpdown", "dpleft", "dpright", "misc1",
    "paddle1",  "paddle2",      "paddle3",       "paddle4", "touchpad", "misc2", "misc3",  "misc4",
    "misc5",    "misc6",
};
static_assert(std::size(kButtonIds) == SDL_GAMEPAD_BUTTON_COUNT);
const char* const kAxisIds[] = {"leftx", "lefty", "rightx", "righty", "lefttrigger", "righttrigger"};
static_assert(std::size(kAxisIds) == SDL_GAMEPAD_AXIS_COUNT);

bool is_trigger(int axis) { return axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER; }

enum class Family { Xbox, PlayStation, Nintendo, GameCube, Other };
Family family(SDL_GamepadType t) {
    switch (t) {
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE: return Family::Xbox;
    case SDL_GAMEPAD_TYPE_PS3:
    case SDL_GAMEPAD_TYPE_PS4:
    case SDL_GAMEPAD_TYPE_PS5: return Family::PlayStation;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return Family::Nintendo;
    case SDL_GAMEPAD_TYPE_GAMECUBE: return Family::GameCube;
    default: return Family::Other;
    }
}

}  // namespace

const char* action_id(Action a) { return kActions[int(a)].id; }
const char* action_label(Action a) { return kActions[int(a)].label; }
const char* action_group(Action a) { return kActions[int(a)].group; }
const char* action_help(Action a) { return kActions[int(a)].help; }

Bindings Bindings::defaults() {
    Bindings b;
    auto bind = [&](Action a, SDL_Scancode k, PadInput p) {
        b.key[int(a)] = k;
        b.pad[int(a)] = p;
    };
    // Nintendo face-button positions, as on the DS: A is the right button, B the bottom one.
    bind(Action::A, SDL_SCANCODE_X, PadInput::button(SDL_GAMEPAD_BUTTON_EAST));
    bind(Action::B, SDL_SCANCODE_Z, PadInput::button(SDL_GAMEPAD_BUTTON_SOUTH));
    bind(Action::X, SDL_SCANCODE_S, PadInput::button(SDL_GAMEPAD_BUTTON_NORTH));
    bind(Action::Y, SDL_SCANCODE_A, PadInput::button(SDL_GAMEPAD_BUTTON_WEST));
    bind(Action::L, SDL_SCANCODE_Q, PadInput::button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER));
    bind(Action::R, SDL_SCANCODE_W, PadInput::button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER));
    bind(Action::Start, SDL_SCANCODE_RETURN, PadInput::button(SDL_GAMEPAD_BUTTON_START));
    bind(Action::Select, SDL_SCANCODE_RSHIFT, PadInput::button(SDL_GAMEPAD_BUTTON_BACK));
    bind(Action::Up, SDL_SCANCODE_UP, PadInput::button(SDL_GAMEPAD_BUTTON_DPAD_UP));
    bind(Action::Down, SDL_SCANCODE_DOWN, PadInput::button(SDL_GAMEPAD_BUTTON_DPAD_DOWN));
    bind(Action::Left, SDL_SCANCODE_LEFT, PadInput::button(SDL_GAMEPAD_BUTTON_DPAD_LEFT));
    bind(Action::Right, SDL_SCANCODE_RIGHT, PadInput::button(SDL_GAMEPAD_BUTTON_DPAD_RIGHT));
    // (no stick clicks by default: walking with an analog stick clicks them by accident, and the inset / swapped screen
    // that follows looks like a bug, GitHub issue #4. They can still be bound in Settings.)
    bind(Action::OtherScreen, SDL_SCANCODE_F3, {});
    bind(Action::SwapScreens, SDL_SCANCODE_F2, {});
    bind(Action::Fullscreen, SDL_SCANCODE_F11, {});
    bind(Action::OpenMenu, SDL_SCANCODE_F1, {});
    bind(Action::ShowControls, SDL_SCANCODE_GRAVE, {});  // (the key left of 1: ` or ^)
    bind(Action::ShowOriginal, SDL_SCANCODE_F4, {});     // (debugging: native rendering vs the game's own, see Settings::show_original)
    bind(Action::CycleView, SDL_SCANCODE_F10, {});
    // (fixed keys until 0.5.5, kept as the defaults)
    bind(Action::CycleLayout, SDL_SCANCODE_F10, {});
    b.shift[int(Action::CycleLayout)] = true;
    bind(Action::SideScreenPosition, SDL_SCANCODE_F4, {});
    b.shift[int(Action::SideScreenPosition)] = true;
    bind(Action::CycleRenderer, SDL_SCANCODE_F5, {});
    bind(Action::ResolutionDown, SDL_SCANCODE_F6, {});
    bind(Action::ResolutionUp, SDL_SCANCODE_F7, {});
    bind(Action::CycleFilter, SDL_SCANCODE_F8, {});
    bind(Action::CycleFrameRate, SDL_SCANCODE_F9, {});
    bind(Action::ShowHotkeys, SDL_SCANCODE_H, {});  // (H for help; Shift+F1 would be F1 to the menu, see ui::handle_event)
    bind(Action::WarpStairs, SDL_SCANCODE_PAGEDOWN, {});  // (cheats, in a dungeon: see cfie::request_stairs / request_levels)
    bind(Action::LevelUp, SDL_SCANCODE_PAGEUP, {});
    bind(Action::SkipFloors, SDL_SCANCODE_END, {});
    bind(Action::DungeonSpeed, SDL_SCANCODE_D, {});
    bind(Action::UseMove1, SDL_SCANCODE_1, {});         // (cfie::request_move)
    bind(Action::UseMove2, SDL_SCANCODE_2, {});
    bind(Action::UseMove3, SDL_SCANCODE_3, {});
    bind(Action::AutoExplore, SDL_SCANCODE_E, {});      // (cfie::auto_explore)
    bind(Action::UseMove4, SDL_SCANCODE_4, {});     // (Settings::dungeon_speed 1x -> 2x -> 3x -> 4x)
    bind(Action::SpeedUp, SDL_SCANCODE_TAB, {});         // (the game runs faster while on: Settings::speedup)       // (DS screens side by side -> 16:9 -> 21:9 single screen, see view_mode)
    return b;
}

void assign_key(Bindings& b, Action a, SDL_Scancode sc, bool shift) {
    shift = shift && int(a) >= kFirstAppAction && sc != SDL_SCANCODE_UNKNOWN;
    const SDL_Scancode old = b.key[int(a)];
    const bool old_shift = b.shift[int(a)];
    if (sc != SDL_SCANCODE_UNKNOWN)
        for (int i = 0; i < kActionCount; i++)
            // (a DS button is held with or without Shift, so it clashes with either form of its key)
            if (i != int(a) && b.key[i] == sc && (b.shift[i] == shift || i < kFirstAppAction || int(a) < kFirstAppAction)) {
                b.key[i] = old;
                b.shift[i] = old_shift && i >= kFirstAppAction;
            }
    b.key[int(a)] = sc;
    b.shift[int(a)] = shift;
}

std::string binding_label(const Bindings& b, Action a) {
    const std::string key = key_label(b.key[int(a)]);
    return key.empty() || !b.shift[int(a)] ? key : "Shift+" + key;
}

std::string binding_to_string(const Bindings& b, Action a) {
    const std::string key = key_to_string(b.key[int(a)]);
    return key.empty() || !b.shift[int(a)] ? key : "shift+" + key;
}

bool binding_from_string(const std::string& s, Bindings& b, Action a) {
    const bool shift = s.size() > 6 && (s.compare(0, 6, "shift+") == 0 || s.compare(0, 6, "Shift+") == 0);
    SDL_Scancode sc;
    if (!key_from_string(shift ? s.substr(6) : s, sc)) return false;
    b.key[int(a)] = sc;
    b.shift[int(a)] = shift && int(a) >= kFirstAppAction && sc != SDL_SCANCODE_UNKNOWN;
    return true;
}

void assign_pad(Bindings& b, Action a, const PadInput& p) {
    const PadInput old = b.pad[int(a)];
    if (p.kind != PadInput::Kind::None)
        for (int i = 0; i < kActionCount; i++)
            if (i != int(a) && b.pad[i] == p) b.pad[i] = old;
    b.pad[int(a)] = p;
}

std::string key_to_string(SDL_Scancode sc) {
    if (sc == SDL_SCANCODE_UNKNOWN) return "";
    const char* n = SDL_GetScancodeName(sc);
    return n ? n : "";
}

bool key_from_string(const std::string& s, SDL_Scancode& out) {
    if (s.empty() || s == "none") {
        out = SDL_SCANCODE_UNKNOWN;
        return true;
    }
    const SDL_Scancode sc = SDL_GetScancodeFromName(s.c_str());
    if (sc == SDL_SCANCODE_UNKNOWN) return false;
    out = sc;
    return true;
}

std::string pad_to_string(const PadInput& p) {
    switch (p.kind) {
    case PadInput::Kind::Button: return p.index < SDL_GAMEPAD_BUTTON_COUNT ? kButtonIds[p.index] : "";
    case PadInput::Kind::Axis:
        if (p.index >= SDL_GAMEPAD_AXIS_COUNT) return "";
        if (is_trigger(p.index)) return kAxisIds[p.index];
        return std::string(p.positive ? "+" : "-") + kAxisIds[p.index];
    default: return "";
    }
}

bool pad_from_string(const std::string& s, PadInput& out) {
    if (s.empty() || s == "none") {
        out = {};
        return true;
    }
    for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++)
        if (s == kButtonIds[i]) {
            out = PadInput::button(SDL_GamepadButton(i));
            return true;
        }
    const bool sign = s[0] == '+' || s[0] == '-';
    const std::string name = sign ? s.substr(1) : s;
    for (int i = 0; i < SDL_GAMEPAD_AXIS_COUNT; i++)
        if (name == kAxisIds[i] && sign != is_trigger(i)) {
            out = PadInput::axis(SDL_GamepadAxis(i), !sign || s[0] == '+');
            return true;
        }
    return false;
}

std::string key_label(SDL_Scancode sc) {
    if (sc == SDL_SCANCODE_UNKNOWN) return "";
    const char* n = SDL_GetKeyName(SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false));
    if (!n || !*n) n = SDL_GetScancodeName(sc);
    return n ? n : "";
}

std::string pad_label(const PadInput& p, SDL_GamepadType type) {
    const Family f = family(type);
    if (p.kind == PadInput::Kind::Axis) {
        switch (p.index) {
        case SDL_GAMEPAD_AXIS_LEFTX: return p.positive ? "Left stick right" : "Left stick left";
        case SDL_GAMEPAD_AXIS_LEFTY: return p.positive ? "Left stick down" : "Left stick up";
        case SDL_GAMEPAD_AXIS_RIGHTX: return p.positive ? "Right stick right" : "Right stick left";
        case SDL_GAMEPAD_AXIS_RIGHTY: return p.positive ? "Right stick down" : "Right stick up";
        case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
            return f == Family::PlayStation ? "L2" : f == Family::Nintendo ? "ZL" : f == Family::GameCube ? "L" : "LT";
        case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
            return f == Family::PlayStation ? "R2" : f == Family::Nintendo ? "ZR" : f == Family::GameCube ? "R" : "RT";
        default: return "";
        }
    }
    if (p.kind != PadInput::Kind::Button) return "";
    const auto b = SDL_GamepadButton(p.index);
    switch (b) {
    case SDL_GAMEPAD_BUTTON_SOUTH:
    case SDL_GAMEPAD_BUTTON_EAST:
    case SDL_GAMEPAD_BUTTON_WEST:
    case SDL_GAMEPAD_BUTTON_NORTH:
        switch (SDL_GetGamepadButtonLabelForType(type, b)) {
        case SDL_GAMEPAD_BUTTON_LABEL_A: return "A";
        case SDL_GAMEPAD_BUTTON_LABEL_B: return "B";
        case SDL_GAMEPAD_BUTTON_LABEL_X: return "X";
        case SDL_GAMEPAD_BUTTON_LABEL_Y: return "Y";
        case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return "Cross";
        case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return "Circle";
        case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return "Square";
        case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return "Triangle";
        default:
            return b == SDL_GAMEPAD_BUTTON_SOUTH  ? "Bottom button"
                   : b == SDL_GAMEPAD_BUTTON_EAST ? "Right button"
                   : b == SDL_GAMEPAD_BUTTON_WEST ? "Left button"
                                                  : "Top button";
        }
    case SDL_GAMEPAD_BUTTON_BACK:
        return f == Family::PlayStation ? "Share" : f == Family::Nintendo ? "-" : f == Family::Xbox ? "View" : "Back";
    case SDL_GAMEPAD_BUTTON_START:
        return f == Family::PlayStation ? "Options" : f == Family::Nintendo ? "+" : f == Family::Xbox ? "Menu" : "Start";
    case SDL_GAMEPAD_BUTTON_GUIDE:
        return f == Family::PlayStation ? "PS" : f == Family::Nintendo ? "Home" : f == Family::Xbox ? "Xbox" : "Guide";
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return f == Family::PlayStation ? "L3" : "Left stick click";
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return f == Family::PlayStation ? "R3" : "Right stick click";
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
        return f == Family::PlayStation ? "L1" : f == Family::Nintendo ? "L" : f == Family::GameCube ? "Z (left)" : "LB";
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
        return f == Family::PlayStation ? "R1" : f == Family::Nintendo ? "R" : f == Family::GameCube ? "Z" : "RB";
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return "D-pad up";
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "D-pad down";
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "D-pad left";
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "D-pad right";
    case SDL_GAMEPAD_BUTTON_TOUCHPAD: return "Touchpad";
    case SDL_GAMEPAD_BUTTON_MISC1:
        return f == Family::PlayStation ? "Mic" : f == Family::Nintendo ? "Capture" : f == Family::Xbox ? "Share" : "Misc";
    default: return pad_to_string(p);
    }
}

bool pad_held(SDL_Gamepad* pad, const PadInput& p, float deadzone) {
    if (!pad) return false;
    switch (p.kind) {
    case PadInput::Kind::Button: return SDL_GetGamepadButton(pad, SDL_GamepadButton(p.index));
    case PadInput::Kind::Axis: {
        const float v = SDL_GetGamepadAxis(pad, SDL_GamepadAxis(p.index)) / 32767.0f;
        const float threshold = is_trigger(p.index) ? 0.5f : deadzone;
        return p.positive ? v > threshold : v < -threshold;
    }
    default: return false;
    }
}

}  // namespace input
