#pragma once
// The online service's client (docs/superpowers/specs/2026-12-02-soft-online-design.md, 1c): on a thread of its own it
// makes the account and sends the server what the ledger has committed. Nothing here touches the game.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "item_ledger.hpp"

namespace online {

struct Candidate {
    std::string run;    // the ledger run it was asked for
    std::string token;  // 32 hex: what the result is reported under
    std::string team;   // checked (invasion_model.hpp)
    uint16_t reward = 0;
    int chance = 0;     // 0-100 per floor
};

struct Config {
    bool enabled = false;  // the setting, and this run may send (not a script, replay or dump)
    std::string server;    // https://... (http only for this machine)
    std::string team_name;  // the game's bytes; empty: "Team"
    bool share_team = false, invasions = false, bounties = false;  // switching share_team off takes the shared team back
    std::filesystem::path data_dir, save_path;
    bool operator==(const Config&) const = default;
};

void configure(const Config& c);      // cheap when nothing changed
void committed(ledger::State state);  // the ledger as it was just written
std::string status();                 // one line for the settings window
void delete_data();                   // "delete my online data": asks the server, then forgets the account
// A dungeon run's first floor: shares `team` if that is on, asks for a team to be invaded by if `ask_candidates`, and
// asks for news. One attempt each: a late answer is of no use.
void entered_dungeon(std::string run, std::string team, bool ask_candidates, int ask_bounties);  // how many (0: none)
std::optional<Candidate> take_candidate();
std::vector<Candidate> take_bounties();  // wanted teams the server named; `reward`: the bonus; no run, no chance
void result(const std::string& token, bool won);  // `won`: the invaders were all beaten; tried until the server answers
std::vector<std::string> take_news();             // lines to show
void shutdown();                      // stops the thread; a request in flight is cancelled

}  // namespace online
