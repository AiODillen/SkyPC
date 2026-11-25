// What the UI needs from the program (the program fills this in and the UI reads it): the settings it edits, and what
// to do for the buttons that act on the program.
#pragma once

#include <filesystem>
#include <functional>
#include <string>

#include "../input.hpp"
#include "../settings.hpp"
#include "../setup.hpp"

namespace ui {

struct App {
    Settings* settings = nullptr;  // edited in place; the program applies the changes when settings_changed is called
    bool compute_available = false;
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
    std::function<void()> quit;

    // Setup (the start screen builds the game from the player's ROM).
    std::filesystem::path data_dir, toolchain_dir;
    setup::Status status;                           // refreshed by the start screen after a build
    std::function<bool()> game_running;             // a game is running behind the UI
    std::function<void()> start_game;               // a build finished: start the game (behind the start screen)
};

App& app();

}  // namespace ui
