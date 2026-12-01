#pragma once
// Testing: the native UI checker. Every frame it compares what the game holds for each window the port draws natively (the line its
// own row arrow points at, read from the window's input cursor context) with what the native panel shows (the line or row under the
// selection bar). A difference that lasts kFrames frames is reported once as a "native check: FAIL ..." log line; the scenario tests
// fail on any such line (tools/scenario_test.py). On with EOS_UI_CHECK=1 (the scenario runner sets it).
#include "native_ui_model.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace eos::native_ui {

struct CheckIssue {
    uint32_t fn = 0;
    int slot = 0;
    std::string what;  // one line: which window, what the game shows, what the native panel shows
};

// The windows the native UI draws in this snapshot (as main.cpp/game_ui pick them) and, for each, the difference between the
// game's selection and the native one, if any. Pure: no state, for unit tests.
std::vector<CheckIssue> check_snapshot(const Snapshot& s);
// One window: a panel drawn from the journal (rich, advanced, collection, moves) or a Simple/Parent menu drawn from its rows.
void check_panel(std::vector<CheckIssue>& out, const Window& w, const char* panel);
void check_menu(std::vector<CheckIssue>& out, const Window& w);

class Checker {
public:
    static constexpr int kFrames = 3;  // (a difference must last this long: one-frame transitions are not reported)
    // Feeds one frame; returns the issues that just became reportable (each once until it goes away).
    std::vector<CheckIssue> frame(const Snapshot& s);
private:
    struct Seen { std::string key; int frames = 0; bool reported = false; };
    std::vector<Seen> seen_;
};

}  // namespace eos::native_ui
