// Adapted from Dusklight (CC0), src/dusk/ui/ui.hpp
#pragma once

#include "../portrait_table.hpp"
#include "../overlay_layout.hpp"

#include <RmlUi/Core.h>
#include <SDL3/SDL_events.h>

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

#include "nav_types.hpp"
#include "sound.hpp"

namespace ui {
class Document;

using u8 = std::uint8_t;
using u32 = std::uint32_t;

// The interface's time (popups, animations). Real, except in unpaced test runs: there it moves with the emulated frames
// (advance_frame_time), so that a screenshot does not depend on how fast the run was.
void advance_frame_time(double seconds) noexcept;
double frame_time() noexcept;  // seconds moved so far; below 0: real time

struct clock {
    using duration = std::chrono::steady_clock::duration;
    using rep = duration::rep;
    using period = duration::period;
    using time_point = std::chrono::time_point<clock, duration>;
    static constexpr bool is_steady = true;
    static time_point now() noexcept;
};

enum class DocumentScope : u8 {
    None,
    Prelaunch,
    Window,
    MenuBar,
    Overlay,
};

struct Toast {
    Rml::String type;
    Rml::String title;
    Rml::String content;
    clock::duration duration;
};

struct Insets {
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
    float left = 0.0f;

    bool operator==(const Insets& other) const noexcept {
        return top == other.top && right == other.right && bottom == other.bottom &&
               left == other.left;
    }
};

// Loads nothing the host has not: the context must exist (ui::host::init).
bool initialize() noexcept;
void shutdown() noexcept;

// Gives the UI an event of the window: keyboard, text, mouse and gamepad. The program calls it for every event first.
void handle_event(const SDL_Event& event) noexcept;
void update() noexcept;

// While set, every event goes to `capture` before anything else; when it returns true the event is used up (the binding
// controls take the next key or button this way).
using EventCapture = std::function<bool(const SDL_Event&)>;
void set_event_capture(EventCapture capture) noexcept;

Document& push_document(
    std::unique_ptr<Document> doc, bool show = true, bool passive = false) noexcept;

namespace detail {
Document& pop_to_or_push_document(bool (*matches)(Document&),
    const std::function<std::unique_ptr<Document>()>& create,
    const std::function<void(Document&)>& configure);
}

template <typename T, typename Configure, typename... Args>
T& pop_to_or_push(Configure&& configure, Args&&... args) {
    return static_cast<T&>(detail::pop_to_or_push_document(
        [](Document& document) { return dynamic_cast<T*>(&document) != nullptr; },
        [&]() -> std::unique_ptr<Document> {
            return std::make_unique<T>(std::forward<Args>(args)...);
        },
        [&](Document& document) {
            std::invoke(std::forward<Configure>(configure), static_cast<T&>(document));
        }));
}

void bring_document_to_front(Document& doc) noexcept;
void uncover_top_document() noexcept;
Document* find_document(DocumentScope scope) noexcept;
void close_all_documents() noexcept;
bool any_document_visible() noexcept;
bool is_prelaunch_open() noexcept;
bool game_obscured_below(const Document& doc) noexcept;
Document* top_document() noexcept;

std::string escape(std::string_view str) noexcept;
// escape() with each line break as <br/> (RML shows a line break as a space).
std::string escape_lines(std::string_view str) noexcept;
Rml::Element* append(Rml::Element* parent, const Rml::String& tag) noexcept;
Rml::Element* append_text(Rml::Element* parent, const Rml::String& text) noexcept;
Rml::Element* append_text_element(
    Rml::Element* parent, const Rml::String& tag, const Rml::String& text) noexcept;
void clear_children(Rml::Element* parent) noexcept;
void set_text_content(Rml::Element* parent, const Rml::String& text) noexcept;
void set_display(Rml::Element* element, Rml::Style::Display display) noexcept;

NavCommand map_nav_event(const Rml::Event& event) noexcept;
Insets safe_area_insets(Rml::Context* context) noexcept;

void push_toast(Toast toast) noexcept;
// report::open_url / report::reveal for a button: when no browser or file manager could be asked, the link (or folder)
// is copied to the clipboard and a note says so.
void open_link(const std::string& url) noexcept;
void reveal_path(const std::filesystem::path& path) noexcept;

// Asks "Quit?" in a window of its own (the menu's Quit tab, the start screen's Quit and the window's close button).
// Does nothing if it is already asking.
void request_quit_confirm();
// Opens the Hotkeys page (every hotkey, its key and button, and what it does); the "Show hotkeys" action, H by default.
void open_hotkeys() noexcept;
std::deque<Toast>& get_toasts() noexcept;
void show_menu_notification() noexcept;
bool consume_menu_notification_request() noexcept;

// The dungeon team panel (drawn by the overlay from the game's memory, see team_overlay.hpp): up to four cards over the left of
// the main picture, whose rectangle (window pixels) it is placed and sized by. count 0 hides it.
struct TeamCardView {
    int species = 0;
    eos::PortraitKey portrait; // Resolved asset, including species inheritance.
    char name[11] = {};
    int level = 0, hp = 0, max_hp = 0;
    float xp = -1;  // 0-1 through this level, or -1 when not known
    bool leader = false;
};
struct TeamPanelView {
    uint16_t brightness = 0; // engine A master brightness; updated every frame, independently of the HUD's data cadence
    float brightness_white_level = 1.0f;
    float card_scale = 1.0f, map_scale = 1.0f;
    float cards_at[2] = {-1, -1}, map_at[2] = {-1, -1};  // placed by the player (overlay::Input), negative = the left column
    bool smooth_font = false;  // Settings > Interface > Game text = Smooth
    bool leader_visible = false;  // guest FlashLeaderIcon phase, never host wall-clock time
    int warning = 0; // current guest warning phase (1 = low HP/red, 3 = starving/orange)
    int count = 0;
    bool cards_shown = true;  // the cards (off: the game's own HUD line; F1 > Debug), the map alone stays
    TeamCardView cards[4];
    int floor = 0;          // the dungeon floor shown under the cards (0: none)
    bool floor_up = false;  // a dungeon that goes up: "3F", else "B3F"
    bool map = false;         // the dungeon map is shown (set_minimap_image), at the bottom left
    float map_crop[4] = {0, 0, 224, 128};  // the part of the map image to show (x, y, w, h in its pixels)
    int leader_x = -1, leader_y = -1;      // the map's blinking leader icon (4 x 4 map image pixels, top left), -1: none
    bool hide_cards = false;  // a game window is where the cards are
    bool hide_map = false;    // a game window is where the map (and the floor) is
    // The co-op turn pill (coop_turn.hpp): who is at turn. Shown while turn.players >= 2 (it needs no cards or map), at the top centre.
    struct Turn {
        int players = 0;                // 0: not shown
        int kind = 0;                   // coop::TurnKind
        int seat = -1;                  // whom the headline is about
        bool mine = false;
        int chip[4] = {};               // coop::Chip by seat
        std::string headline;
        std::string name[4];            // the Pokemon's nickname by seat
        bool hide = false;              // a game window is where the pill is
    } turn;
    float x = 0, y = 0, w = 0, h = 0;      // the main picture (window pixels)
    float sx = 0, sy = 0, sw = 0, sh = 0;  // the window
    // The dungeon menu's mission tracker (eos::mission_tracker): shown while tracker_w > 0, at the window px (x, y), tracker_w wide.
    struct TrackerLine { std::string goal, where; int state = 1; /* 0 info, 1 goal, 2 on this floor, 3 done */ };
    float tracker_x = 0, tracker_y = 0, tracker_w = 0, tracker_h = 0;  // (h: at most; 0 = any)
    std::string tracker_title, tracker_floor;
    std::vector<TrackerLine> tracker_lines;
    // L held on the leader's turn: the moves L + a button uses, as the DS buttons around a point above the leader's head (window px).
    struct WheelMove { std::string name; int pp = 0, max_pp = 0; bool usable = true, set = false; };
    bool wheel = false, wheel_four = false;  // four: L + A/B/X/Y = moves 1-4 (game.move_combo); else L + A = the set move
    float wheel_x = 0, wheel_y = 0;          // the leader's head
    WheelMove wheel_moves[4];                // A, B, X, Y (only A without four)
};
void set_team_panel(const TeamPanelView& view) noexcept;
void set_team_brightness(uint16_t value, float white_level = 1.0f) noexcept;
// Where the dungeon overlays of this view go (overlay::layout, window pixels).
overlay::Layout team_layout(const TeamPanelView& view) noexcept;
// The dungeon map as an image of kMinimapW x kMinimapH pixels (RGBA, premultiplied alpha), drawn by the overlay through the
// texture named minimap_source(); the renderer takes each new image before it draws (take_minimap_image). Thread-safe.
constexpr int kMinimapW = 224, kMinimapH = 128;
void set_minimap_image(const uint8_t* rgba) noexcept;
bool take_minimap_image(std::vector<uint8_t>& out) noexcept;
const char* minimap_source() noexcept;
// A portrait (40 x 40 RGBA, read from the game's data) the UI can show. Keys include resolved species/expression,
// ROM flip variant and hardware mirror; portrait_source serializes the complete texture identity.
// Set before the card that shows it is updated; the texture is made the first time it is drawn.
void set_portrait_image(eos::PortraitKey key, const uint8_t* rgba) noexcept;
const std::vector<uint8_t>* get_portrait_image(eos::PortraitKey key) noexcept;
std::string portrait_source(eos::PortraitKey key);
// Small images made from game data (native UI icons), RGBA premultiplied, under a source name "uiimg:<id>"; the texture is made the
// first time it is drawn. Images are never replaced: an id names fixed pixels. Thread-safe.
void set_ui_image(const std::string& id, int width, int height, std::vector<uint8_t> rgba) noexcept;
bool has_ui_image(const std::string& id) noexcept;
bool get_ui_image(const std::string& id, int& width, int& height, std::vector<uint8_t>& rgba) noexcept;
const TeamPanelView& get_team_panel() noexcept;
// The "Arrange dungeon HUD" screen is open (hud_arrange.hpp): the HUD stays shown over the interface and is not hidden under game
// windows.
bool hud_arranging() noexcept;

// The controls overlay (settings.controls_overlay, toggled by the "Show controls" key): the twelve DS buttons in the order of
// input::Action, each with its key (and gamepad input while a pad is connected), lit while the game gets it. Set every input frame.
constexpr int kDsButtons = 12;
struct ControlsView {
    bool shown = false;
    bool down[kDsButtons] = {};
    std::string key[kDsButtons], pad[kDsButtons];  // labels; "" = unbound (pad: also no pad connected)
    bool touching = false;
    int tx = 0, ty = 0;                // the touch on the bottom screen (DS pixels)
    float stick_x = 0, stick_y = 0;    // analog movement the game gets (-1..1)
    bool replay = false;               // an --input-script drives the game
    std::string toggle;                // the key that hides the panel
    uint64_t frame = 0;
    float sw = 0, sh = 0;              // the window (pixels)
};
void set_controls_view(const ControlsView& view) noexcept;  // thread-safe
ControlsView get_controls_view() noexcept;

// The UI's size from the settings (Auto, or 50-200%).
void apply_scale() noexcept;

}  // namespace ui
