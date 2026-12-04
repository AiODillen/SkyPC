#pragma once
// Wanted-team bounties on the running game (bounty_model.hpp is the state). A request names a team; the next pass of the
// ground loop writes its leader into an outlaw job. Everything runs on the game's thread, and a request is on the input
// timeline (`bounty`), so replays need no server.
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

#include "bounty_model.hpp"
#include "invasion.hpp"  // Event

struct NtrCpu;

namespace bounty {

// `item`: the bonus beating the team pays (0: none).
void request(const std::string& token, uint16_t item, const std::string& team);
// The save the game was started (or came back to the title) with: its bounties, from <save>.bounty. With `read_only` no
// file is written. on_save: the game wrote its save; flushed: that save went to disk.
void attach(const std::filesystem::path& save_path, std::span<const uint8_t> save, bool read_only);
void on_save();
void flushed(std::span<const uint8_t> save);
void ground_frame(NtrCpu* c);  // from the ground loop (speed_hooks.cpp)
// From the leader's input loop: on a bounty job's floor the outlaw is made the team's leader and the others appear.
// EOS_TEST_BOUNTY_JOB=dungeon:floor accepts a requested team as an outlaw job for that floor (test saves in a dungeon).
void leader_frame(NtrCpu* c);
std::vector<invasion::Event> take_events();
// HandleFaint (ledger_hooks.cpp's hook), before and after: won once every member has fainted (the bounty is over and
// the job is the game's), lost when the leader is defeated (not revived) while one is up.
void fainting(NtrCpu* c, uint32_t entity);
void fainted(NtrCpu* c, uint32_t entity);
const State& state();
// Teams the server has named that no job carries yet ("<token> <item> <team>"), kept in the file beside the save.
void set_ready(std::vector<std::string> ready);
const std::vector<std::string>& ready();

}  // namespace bounty
