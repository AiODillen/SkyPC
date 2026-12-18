#pragma once
// Co-op (docs/COOP.md; coop_hooks.cpp): two players in a dungeon. Team slot 0 (the leader) is player 1, slot 1 player 2,
// slots 2-3 the AI. Built on Complete Team Control's manual mode (speed_hooks.cpp eos_tc_*), which co-op keeps on.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

struct NtrCpu;

namespace cfie {
extern bool coop;                         // setting game.coop (an emulation setting: it changes the game)
extern int coop_scaling;                  // % more enemy HP and enemies per player beyond two (game.coop_scaling)
extern int coop_players;                  // 2-4: team slots 0.. are players' (setting game.coop_players)
// Netplay: the team slot this player's dungeon camera follows (0 host, 1 guest), or -1: between the two (one screen).
// Only the picture: the camera's position does not feed the game (docs/COOP.md "Own views").
extern std::atomic<unsigned> coop_dungeons;  // dungeons begun in co-op (the ready check watches it)
extern std::atomic<uint32_t> coop_ground_pad[4];  // in town: each guest's held buttons
// Seamless play (docs/COOP.md "Seamless design"): every player runs their own game; the others only show in town.
extern bool seamless;
extern bool coop_hide_partner;  // setting coop.hide_partner: in town the own partner is not drawn while other players are on the map
extern int coop_view;
extern std::atomic<int> coop_acting_slot;  // the team slot whose turn takes input now (SetLeaderAction); -1 none
// Free roam (COOP.md step 2c): an enemy is in view of a player's member (published each frame of a player's turn); no
// enemy = a player who is not pressing anything passes while the other walks. coop_request_pass: slot + 1 whose turn is
// passed at its next input frame (main.cpp asks, recorded as the script step `pass N`), 0 none.
extern std::atomic<bool> coop_enemy_in_view;
extern std::atomic<int> coop_request_pass;
// The turn indicator (coop_turn.hpp) reads these; they only record what the hooks pass anyway, nothing reads them back into the game.
// coop_input_phase: the players' choosing is on (set on each pass of SetLeaderAction's input loop, cleared when team control hands the
// turn on or ends it: the moves, the partners' and the enemies' turns then follow). coop_acts_mask: a bit per team slot that has a turn
// in this fraction of the round (set when the first member's turn is over, from the speed table).
extern std::atomic<bool> coop_input_phase;
extern std::atomic<unsigned> coop_acts_mask;
}  // namespace cfie

namespace coop {
// Netplay: answers the guest function `function` (a visibility check, result in r0) for the game's camera and each
// player's, yes if any says so; the answer is in r0. 0 = not netplay (or already inside): do the check as usual.
int any_view(NtrCpu* c, std::uint32_t function);
// A guest's own character: a team_member entry of its own game (coop_character.cpp).
constexpr std::size_t kCharacter = 0x68;
bool character_ok(const std::vector<std::uint8_t>& entry);
void set_character(int slot, const std::vector<std::uint8_t>& entry);
void restore_team(NtrCpu* c, bool cleared, uint32_t guest_bags);
// What a guest takes home: its character's entry as it is now, and the items (6 bytes each) of cleared dungeons.
struct Progress {
    std::vector<uint8_t> entry, items;
    unsigned revision = 0;  // counts changes
};
const Progress& progress(int slot);
// Items waiting to be put into the bag of the own game; the ground's frames deliver them while there is room.
void deliver(const std::vector<uint8_t>& items);
std::vector<uint8_t> undelivered();
void ground_frame(NtrCpu* c);
uint32_t character_species(int player);  // of the character a guest brought, or 0
void ground_walk(NtrCpu* c);             // guests' actors in town, once per ground frame
void ground_camera_done(NtrCpu* c);
void ground_reset();
// The ground sprite cull hook: whether `actor` is the player's partner and other players walk on this map beside it (not drawn then).
bool hide_ground_actor(NtrCpu* c, uint32_t actor);
// Seamless play: where a player is in town. `free`: walking (not in a scene, menu, shop or dungeon).
struct Walker {
    bool free = false;
    int map = -1;
    int32_t x = 0, y = 0;  // 1/256 px
    uint32_t held = 0, species = 0;
};
void set_other(int index, const Walker& w);  // index 1-3: the other players
// This player's hero, as of the last ground frame; `frame` counts ground frames (no change: not in town).
Walker own_walker(uint64_t& frame);
void check_team(NtrCpu* c);
// The team slot player `player` (0-3) plays: the same number, unless guests' own characters are in the team.
int seat(int player);
// Netplay: `room` becomes the room of this player's Pokemon (0xFF: a corridor); else left as it is.
void own_room(NtrCpu* c, std::uint32_t& room);
}  // namespace coop

// Seamless play's shared dungeon runs (coop_run.cpp).
namespace coop::run {
// The starter's state for a shared dungeon: u16 dungeon, u32 seed, then dungeon_init, team table, game state, script
// variables and the input generator's sequence.
inline constexpr std::size_t kPackageSize = 6 + 0x1AC + 0x9880 + 900 + 0x400 + 4;
void arm_start(uint32_t seed);  // this player's next dungeon is a shared one: package it
// The starter's state for that dungeon; `walk_in`: take this game there (not needed when it is going by itself).
bool join(const std::vector<uint8_t>& package, bool walk_in);
// While a joiner watches the starter's story its own state is kept (borrowed()), until restore_home().
void keep_home();
void restore_home();
bool story_visit(const std::vector<std::uint8_t>& package, std::uint8_t (&scenario)[4]);  // the starter's story there
bool ran_for_story();  // the last run was a visit for the story
void cancel();
bool take_request(int& dungeon);  // this player's game is about to enter a dungeon
bool take_package(std::vector<uint8_t>& out);  // the starter's, once the dungeon has begun
bool running();   // a shared dungeon is on
bool in_floor();  // ... and its first floor is being made: from here on every game gets the same input
bool borrowed();  // this game holds the starter's state: nothing of it may be saved
bool take_over();  // the shared dungeon just ended
void ground_frame(NtrCpu* c);
void set_players(int players);  // how many are in the run (the money's shares)
void dungeon_begins(NtrCpu* c);
void dungeon_ends(NtrCpu* c, uint32_t init);
bool cleared(int& dungeon);  // how the last run ended, and which dungeon it was
// The run is the next step of this player's main story too (a story visit, the same chapter, not further than the
// starter): the story step to go on from, else -1. `scenario`: SCENARIO_SELECT and SCENARIO_MAIN.
int story_step(const std::vector<std::uint8_t>& package, const std::uint8_t (&scenario)[4]);
}  // namespace coop::run

namespace coop {
// The player (0 = player 1, 1 = player 2) who plays team member `entity`, or -1 for the AI (and when co-op is off).
int owner(NtrCpu* c, uint32_t entity);
// SetLeaderAction's per-frame loop (speed_hooks.cpp eos_move_combo): publishes the acting slot for the input router. On the
// first frame of another slot's turn the dungeon input (DUNGEON_BUTTON_INPUT) is cleared: this frame's input was routed for
// the slot before (the router learns the slot only now), so the turn waits a frame and takes its own player's input.
void note_leader_frame(NtrCpu* c);
// Team control hands the turn to `entity` (speed_hooks.cpp eos_tc_partners): the same publish and clear at once, since the
// next turn may read its input in this same frame.
void switch_to(NtrCpu* c, uint32_t entity);
// Whether a monster not on the team (allied NPCs and shopkeepers aside) can be seen by a player's member (speed_hooks.cpp,
// with auto-explore's CanSeeTarget).
bool enemy_in_view(NtrCpu* c);
// The turn indicator: a bit per team slot of the players' members that have a turn in this fraction of the round (speed_hooks.cpp).
unsigned fraction_acts(NtrCpu* c);
}  // namespace coop

namespace coop::turns {  // turn sync between the games of a seamless run (coop_run.cpp)
void start(int me, unsigned elsewhere);  // the seats played in other games
void stop();
bool active();
void present(unsigned elsewhere);  // who is still there
void receive(const std::vector<std::uint8_t>& message);
bool take_outgoing(std::vector<std::uint8_t>& message);
bool elsewhere(int slot);                   // that seat's turns are chosen in another game
int walking();                              // another game's step to press here (0-7: down, then anticlockwise), or -1
unsigned loops();                           // counts up while the game waits for a turn (not while a message holds it)
bool mine(NtrCpu* c);                       // the turn is chosen in this game
bool cheat(uint8_t& cheats);                // another game cheated: do the same here
int arrived(NtrCpu* c, std::uint8_t& cheats);  // another's turn: their choice is here (1) or a cheat of theirs (2)
void write(NtrCpu* c);
void note_cheats(std::uint8_t cheats);
void chosen(NtrCpu* c);
void loop_top(NtrCpu* c);  // each pass of the turn's wait
void after_chosen(NtrCpu* c);
bool test_recruit();         // testing: EOS_TEST_RECRUIT
bool asking();             // this game's player is answering a question every game asked
int ask_moves(NtrCpu* c);
int ask_yes_no(NtrCpu* c);
int ask_message_yes_no(NtrCpu* c);
int ask_name(NtrCpu* c);
int try_recruit(NtrCpu* c);
int recruit_tail(NtrCpu* c);
int recruit_message(NtrCpu* c);
int recruiting_player();  // (1-based) whose recruiting this game waits for; 0: none
int answering_player();   // (1-based) who answers the question every game is asking now (this game's player or another); 0: none
unsigned gone(int players);  // seats (a bit each, below `players`) that were played in other games and have left: this game chooses for them
}  // namespace coop::turns
