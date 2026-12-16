// What the UI needs from the program (the program fills this in and the UI reads it): the settings it edits, and what
// to do for the buttons that act on the program.
#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "../input.hpp"
#include "../settings.hpp"
#include "../setup.hpp"

namespace ui {

struct SaveSpot {
    std::string label;  // shown in the Debug > Save spots list
    std::filesystem::path path;
};

struct App {
    Settings* settings = nullptr;  // edited in place; the program applies the changes when settings_changed is called
    bool compute_available = false;
    bool from_launcher = false;  // started by RecompLauncher: its page picks the view (display.aspect)
    const ::input::Bindings* bindings = nullptr;  // the "Open menu" button and key (settings->controls)

    std::function<void()> settings_changed;
    std::function<void()> save_settings;  // write settings.ini now
    std::function<void(const std::string&)> report_issue;   // Bug dump: close the form and capture a local report with its description
    std::function<void()> screenshot;
    std::function<void(const std::filesystem::path&)> load_bug_dump;  // Load dump: start this program again at a report's state.sky
    std::function<void()> ds_compare;          // Debug: open or close the DS comparison window (at the next frame)
    std::function<bool()> ds_compare_open;     // ... whether it is open
    std::function<std::string()> story_state;  // Debug > Story: where the story is now ("chapter 4.3, map 12")
    std::function<void(const std::string&)> story_jump;  // Debug > Story: go to a story point (story_jump.hpp spec) at the next free frame
    // Debug > Save spots: saves to test from (data dir "save_spots/", and "scenarios/*/start/game.sav" when it exists).
    std::function<std::vector<SaveSpot>()> save_spots;
    // Start this program again on a copy of the spot (the spot itself is never written) and press Continue by itself; with a
    // story_jump spec (may be empty) the game then goes to that story point.
    std::function<void(const SaveSpot&, const std::string&)> load_save_spot;
    std::function<std::string()> save_current_as_spot;  // copy the running game's save into save_spots/; returns its label ("" = failed)
    std::function<void()> quit;
    // Co-op: starts the program again as host or guest, with the settings coop_relay / coop_join.
    std::function<void(bool host)> coop_start;

    // Online (online_app.hpp): false in runs that are not the player's own play (nothing is then sent), and the hero's
    // name as UTF-8 ("" with no save loaded), the new account's default name.
    bool net_allowed = false;
    std::function<std::string()> hero_name;

    // Setup (the start screen builds the game from the player's ROM).
    std::filesystem::path data_dir, toolchain_dir;
    setup::Status status;                           // refreshed by the start screen after a build
    std::function<bool()> game_running;             // a game is running behind the UI
    std::function<void()> start_game;               // a build finished: start the game (behind the start screen)
};

App& app();

}  // namespace ui
