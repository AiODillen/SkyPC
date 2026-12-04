#pragma once
// Other players' teams on the running game (invasion_model.hpp is the team itself). A request names a team; the next turn of
// the leader's input loop puts it on the floor if the floor and the run allow it. Everything here runs on the game's thread,
// and a request is on the input timeline (`invade`), so replays need no server. EOS_INVASION_TRACE=1 logs each invader.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "invasion_model.hpp"
#include "invasion_store.hpp"  // Invader
#include "ledger.hpp"  // ledger::Mem

struct NtrCpu;

namespace invasion {

struct Event {
    enum Type { Spawned, Won, Lost, RewardGiven } type;
    std::string token;
    uint16_t item = 0;
    std::string team_name;  // the game's bytes
    bool at_feet = false;   // RewardGiven: the bag was full
    bool lost = false;      // RewardGiven: the bag was full and there was nowhere to put it down either
};

// `reward`: the item beating the whole team pays (0: none), into the bag, else at the leader's feet.
void request(const std::string& token, uint16_t reward, const std::string& team);
// The save the game was started (or came back to the title) with: the invasion it was left in, from <save>.invasion. With
// `read_only` no file is written. on_save: the game wrote its save; flushed: that save went to disk.
void attach(const std::filesystem::path& save_path, std::span<const uint8_t> save, bool read_only);
void on_save();
void flushed(std::span<const uint8_t> save);
// Once per guest frame, before the game runs it: follows the run (a trip to town ends it) and drops a request whose floor
// has passed.
void tick(const ledger::Mem& m, bool dungeon, bool ground);
void leader_frame(NtrCpu* c);  // from the leader's input loop (speed_hooks.cpp)
bool cleared(const ledger::Mem& m, uint8_t dungeon);  // cleared before, by the game's own list
bool rom_knows(NtrCpu* c, const Team& t);              // every species and move of the team has data in this ROM
bool is_invader(NtrCpu* c, uint32_t monster);  // a monster struct of the floor's invaders (or guarded, below)
// Placing members of a team, for invasions and bounties. free_tiles: empty floor tiles near the leader, at most `n`.
// place: one member spawned on the tile. dress: an existing monster (its struct) made what the member says.
size_t free_enemy_slots(NtrCpu* c, uint32_t dungeon);
std::vector<std::pair<int, int>> free_tiles(NtrCpu* c, uint32_t leader, size_t n);
std::optional<Invader> place(NtrCpu* c, const Member& m, int x, int y);
Invader dress(NtrCpu* c, uint32_t monster, const Member& m);
void load_sprites(NtrCpu* c, uint16_t species);
// The reward for a beaten team, at once: into the bag, else at the leader's feet; `detail` is the ledger's note.
// The event is a RewardGiven without token and team name.
Event pay(NtrCpu* c, uint32_t leader, uint16_t item, const std::string& detail);
void also_guard(std::vector<Invader> monsters);  // these obey every invader rule too; replaces the list before
void say(NtrCpu* c, uint32_t leader, const std::string& text);  // a message with the dungeon log
// HandleFaint (ledger_hooks.cpp's hook), before and after: Won once every invader has fainted, Lost when the leader is
// defeated (not revived) while one is still up.
void fainting(NtrCpu* c, uint32_t entity);
void fainted(NtrCpu* c, uint32_t entity);
std::vector<Event> take_events();

}  // namespace invasion
