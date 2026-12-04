#pragma once
// The host's side of invasions: what of the own team is shared, and when another player's team is asked to appear. It
// reads guest memory and decides; the network is online.hpp, the placing invasion.hpp. No platform code.
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "invasion_model.hpp"
#include "ledger.hpp"  // ledger::Mem
#include "online.hpp"  // online::Candidate

namespace invasion {

// The team in the dungeon as it travels (invasion_model.hpp): no guests, no entries that are no Pokemon, only held
// equipment, numbers held in range, names without text tags. Nobody left, or no dungeon: none.
std::optional<Team> read_own_team(const ledger::Mem& m);

class Director {
public:
    struct Seen {
        std::string run;  // the ledger's run ID; empty: not in a dungeon visit
        int floor = -1;   // dungeon << 8 | floor
        bool dungeon = false, cleared = false, coop = false;
    };
    struct Ask {
        std::string run, team;
        bool candidates = false;  // ask for a team to be invaded by, not only share
        bool bounties = false;    // ask for wanted teams
    };
    // Once per frame. Once per run, after the team has been on its first floor for a second (`team` is read only then):
    // what to tell the server. With no setting on: nothing.
    std::optional<Ask> entry(const Seen& s, bool share, bool invasions, const std::function<std::optional<std::string>()>& team,
                             bool bounties = false);
    void offer(online::Candidate c);  // an answer: kept only for the run being played
    // Once per frame, after entry: one roll per floor for the held team, in a cleared dungeon. Success: the `invade`
    // step's text ("TOKEN REWARD TEAM"). `rate`: 0 rare (half the server's chance), 1 normal, 2 often (double).
    std::optional<std::string> roll(const Seen& s, bool invasions, int rate, uint32_t random);
    void arrived(const std::string& token);  // the held team is on a floor: it will not be asked to appear again

private:
    std::string run_, asked_;
    std::optional<online::Candidate> held_;
    int frames_ = 0, rolled_floor_ = -1;
};

}  // namespace invasion
