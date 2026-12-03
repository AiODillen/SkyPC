#pragma once
// The online service's client (docs/superpowers/specs/2026-12-02-soft-online-design.md, 1c): on a thread of its own it
// makes the account and sends the server what the ledger has committed. Nothing here touches the game.
#include <filesystem>
#include <string>

#include "item_ledger.hpp"

namespace online {

struct Config {
    bool enabled = false;  // the setting, and this run may send (not a script, replay or dump)
    std::string server;    // https://... (http only for this machine)
    std::string team_name;  // the game's bytes; empty: "Team"
    std::filesystem::path data_dir, save_path;
    bool operator==(const Config&) const = default;
};

void configure(const Config& c);      // cheap when nothing changed
void committed(ledger::State state);  // the ledger as it was just written
std::string status();                 // one line for the settings window
void delete_data();                   // "delete my online data": asks the server, then forgets the account
void shutdown();                      // stops the thread; a request in flight is cancelled

}  // namespace online
