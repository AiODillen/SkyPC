#pragma once
// Other players' teams on the running game (invasion_model.hpp is the team itself). A request names a team; the next turn of
// the leader's input loop puts it on the floor if the floor and the run allow it. Everything here runs on the game's thread,
// and a request is on the input timeline (`invade`), so replays need no server. EOS_INVASION_TRACE=1 logs each invader.
#include <cstdint>
#include <string>
#include <vector>

#include "ledger.hpp"  // ledger::Mem

struct NtrCpu;

namespace invasion {

struct Event {
    enum Type { Spawned, Won, Lost, RewardGiven } type;
    std::string token;
    uint16_t item = 0;
    std::string team_name;  // the game's bytes
};

void request(const std::string& token, const std::string& team);
// Once per guest frame, before the game runs it: follows the run (a trip to town ends it) and drops a request whose floor
// has passed.
void tick(const ledger::Mem& m, bool dungeon, bool ground);
void leader_frame(NtrCpu* c);  // from the leader's input loop (speed_hooks.cpp)
bool is_invader(NtrCpu* c, uint32_t monster);  // a monster struct of the floor's invaders
// HandleFaint (ledger_hooks.cpp's hook), before and after: Won once every invader has fainted, Lost when the leader is
// defeated (not revived) while one is still up.
void fainting(NtrCpu* c, uint32_t entity);
void fainted(NtrCpu* c, uint32_t entity);
std::vector<Event> take_events();

}  // namespace invasion
