// Seamless play's shared dungeon runs (docs/COOP.md "Seamless design"), the game's side. The player who goes to a dungeon
// starts it as usual; when it begins, everything the dungeon is built from is copied into a package. Every other
// player who joins puts that package into their own game (keeping what was there) and walks into the same dungeon; from
// there all games get the same input. At the end each takes its own state back; what the Pokemon earned comes home as in
// co-op (coop_character.cpp).
#include "coop.hpp"
#include "ntr/recomp.h"

#include <string>
#include <vector>
#include <deque>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace {
constexpr uint32_t kTeamTablePtr = 0x020B138C, kGameStatePtr = 0x020AFF70, kScriptVars = 0x022AB9EC, kSequence = 0x020AF7CC;
constexpr uint32_t kSetEnterDungeon = 0x0204EC84, kJumpToDungeon = 0x022E9ECC;  // main, ov11
constexpr uint32_t kGetMoney = 0x0200EDA4, kAddMoney = 0x0200EE00;               // the money carried
constexpr uint32_t kRoster = 0x984C, kRosterEntry = 0x68, kMemberIndex = 8, kHeld = 0x3E;
constexpr uint32_t kInitSize = 0x1AC, kTableSize = 0x9880, kStateSize = 900, kVarsSize = 0x400, kSequenceSize = 4;
constexpr size_t kPackage = coop::run::kPackageSize;
static_assert(kPackage == 6 + kInitSize + kTableSize + kStateSize + kVarsSize + kSequenceSize);

std::mutex lock;
enum class State { Idle, Starter, Joining, Running };
State state = State::Idle;
bool joined = false;                // Running as a joiner: own state is set aside
int requested = -1;                 // a dungeon this player's game is about to enter (for the vote)
int last_dungeon = -1;              // SetEnterDungeon's latest
bool enter_now = false, over = false, floor_begun = false, was_cleared = false;
int ran_dungeon = 0;  // dungeon_init::id of the run
bool story_run = false;                                 // the run was a visit for the story
bool holding_home = false, restore_now = false;         // a joiner watching another's story: `own` is kept for later
uint32_t money_at_start = 0;
int run_players = 2;
std::vector<uint8_t> package, own;  // the starter's blocks; a joiner's own while it is away
uint32_t floor_seed = 0;
std::atomic<bool> in_a_run{false};  // the first floor is made: until the dungeon ends

template <class F>
void blocks(NtrCpu* c, uint32_t init, F each) {  // (the package's order)
    const uint32_t table = ntr_rd32(c, kTeamTablePtr), game = ntr_rd32(c, kGameStatePtr);
    size_t at = 6;
    const struct { uint32_t address, size; } all[] = {
        {init, kInitSize}, {table, kTableSize}, {game, kStateSize}, {kScriptVars, kVarsSize}, {kSequence, kSequenceSize}};
    for (const auto& b : all) {
        each(b.address, b.size, at);
        at += b.size;
    }
}

uint32_t call(NtrCpu* c, uint32_t function, uint32_t r0) {
    uint32_t regs[16];
    std::memcpy(regs, c->r, sizeof regs);
    c->r[0] = r0;
    ntr_call(c, function);
    const uint32_t result = c->r[0];
    std::memcpy(c->r, regs, sizeof regs);
    return result;
}

// What was found in the dungeon is shared out; a joiner's defeat costs what it brought: now and then the held item.
void settle(NtrCpu* c, bool cleared, bool defeated, uint32_t money_now) {
    const uint32_t share = cleared && money_now > money_at_start ? (money_now - money_at_start) / uint32_t(run_players) : 0;
    if (!joined) {
        if (share) call(c, kAddMoney, uint32_t(-int32_t(share * uint32_t(run_players - 1))));
        return;
    }
    if (share) {
        call(c, kAddMoney, share);
        std::fprintf(stderr, "seamless: your share of the money: %u\n", share);
    }
    if (!defeated || !(floor_seed & 2)) return;
    const uint32_t table = ntr_rd32(c, kTeamTablePtr), roster = table ? ntr_rd32(c, table + kRoster) : 0;
    for (uint32_t i = 0; roster && i < 4; ++i) {
        const uint32_t e = roster + i * kRosterEntry;
        if (ntr_rd16(c, e + kMemberIndex) != 0 || !(ntr_rd8(c, e + kHeld) & 1)) continue;  // (the hero, holding something)
        for (uint32_t k = 0; k < 6; ++k) ntr_wr8(c, e + kHeld + k, 0);
        std::fprintf(stderr, "seamless: the held item was lost\n");
    }
}

void read_into(NtrCpu* c, uint32_t init, std::vector<uint8_t>& to) {
    to.resize(kPackage);
    blocks(c, init, [&](uint32_t a, uint32_t n, size_t at) {
        for (uint32_t i = 0; i < n; ++i) to[at + i] = ntr_rd8(c, a + i);
    });
}
}  // namespace

namespace coop::run {
void arm_start(uint32_t seed) {
    std::lock_guard<std::mutex> hold(lock);
    state = State::Starter, over = false, floor_begun = false;
    package.assign(kPackage, 0);
    for (int i = 0; i < 4; ++i) package[2 + i] = uint8_t(seed >> (8 * i));
    floor_seed = seed;
}

bool join(const std::vector<uint8_t>& from_starter, bool walk_in) {
    std::lock_guard<std::mutex> hold(lock);
    if (from_starter.size() != kPackage || from_starter[1] != 0) return false;  // (byte 1: the dungeon id stays below 256)
    package = from_starter;
    floor_seed = uint32_t(package[2] | package[3] << 8 | package[4] << 16 | uint32_t(package[5]) << 24);
    state = State::Joining, enter_now = walk_in, over = false, floor_begun = false;
    return true;
}

void cancel() {
    std::lock_guard<std::mutex> hold(lock);
    if (state == State::Starter || state == State::Joining) state = State::Idle;
    enter_now = false, in_a_run = false;
}

bool take_request(int& dungeon) {
    std::lock_guard<std::mutex> hold(lock);
    dungeon = requested;
    requested = -1;
    return dungeon >= 0;
}

bool take_package(std::vector<uint8_t>& out) {
    std::lock_guard<std::mutex> hold(lock);
    if (state != State::Running || joined || package.empty()) return false;
    out.swap(package);
    package.clear();
    return true;
}

bool running() {
    std::lock_guard<std::mutex> hold(lock);
    return state == State::Running;
}

bool in_floor() {
    std::lock_guard<std::mutex> hold(lock);
    return state == State::Running && floor_begun;
}

bool borrowed() {
    std::lock_guard<std::mutex> hold(lock);
    return holding_home || state == State::Joining || (state == State::Running && joined);
}

void keep_home() {
    std::lock_guard<std::mutex> hold(lock);
    holding_home = !own.empty();
}

void restore_home() {
    std::lock_guard<std::mutex> hold(lock);
    restore_now = holding_home;
}

bool cleared(int& dungeon) {
    std::lock_guard<std::mutex> hold(lock);
    dungeon = ran_dungeon;
    return was_cleared;
}

bool story_visit(const std::vector<uint8_t>& from_starter, uint8_t (&theirs)[4]) {
    constexpr size_t kVarsAt = 6 + kInitSize + kTableSize + kStateSize, kObjective = 6 + 0xD;
    if (from_starter.size() != kPackage || from_starter[kObjective] != 0) return false;
    std::memcpy(theirs, &from_starter[kVarsAt + 0xBA], 4);
    return true;
}

bool ran_for_story() {
    std::lock_guard<std::mutex> hold(lock);
    return story_run;
}

int story_step(const std::vector<uint8_t>& from_starter, const uint8_t (&own)[4]) {
    constexpr size_t kVarsAt = 6 + kInitSize + kTableSize + kStateSize, kObjective = 6 + 0xD;
    if (from_starter.size() != kPackage || from_starter[kObjective] != 0) return -1;  // (0: a visit for the story)
    const uint8_t* theirs = &from_starter[kVarsAt + 0xBA];  // SCENARIO_SELECT, then SCENARIO_MAIN chapter and step
    return theirs[0] == own[0] && theirs[1] == own[1] && theirs[2] == own[2] && own[3] <= theirs[3] ? theirs[3] : -1;
}

bool take_over() {
    std::lock_guard<std::mutex> hold(lock);
    const bool was = over;
    over = false;
    return was;
}

void ground_frame(NtrCpu* c) {  // once per ground frame: a joiner walks in
    int dungeon;
    {
        std::lock_guard<std::mutex> hold(lock);
        if (restore_now) {  // the other's story has been watched: this player's own state again
            restore_now = holding_home = false;
            const size_t skip = 6 + kInitSize;
            blocks(c, 0, [&](uint32_t a, uint32_t n, size_t at) {
                if (at < skip) return;
                for (uint32_t i = 0; i < n; ++i) ntr_wr8(c, a + i, own[at + i]);
            });
        }
        if (!enter_now) return;
        enter_now = false;
        dungeon = package[0] | package[1] << 8;
    }
    uint32_t regs[16];
    std::memcpy(regs, c->r, sizeof regs);
    c->r[0] = uint32_t(dungeon);
    ntr_call(c, kSetEnterDungeon);
    c->r[0] = 0;
    ntr_call(c, kJumpToDungeon);
    std::fprintf(stderr, "seamless: walking into dungeon %d (%u)\n", dungeon, c->r[0]);
    std::memcpy(c->r, regs, sizeof regs);
}

void dungeon_begins(NtrCpu* c) {  // RunDungeon's entry: r0 = dungeon_init
    std::lock_guard<std::mutex> hold(lock);
    const uint32_t init = c->r[0];
    if (state == State::Starter) {
        const std::vector<uint8_t> seed(package.begin() + 2, package.begin() + 6);
        read_into(c, init, package);
        const int dungeon = last_dungeon >= 0 ? last_dungeon : 0;
        package[0] = uint8_t(dungeon), package[1] = uint8_t(dungeon >> 8);
        std::copy(seed.begin(), seed.end(), package.begin() + 2);
        state = State::Running, joined = false;
        money_at_start = call(c, kGetMoney, 0);
    } else if (state == State::Joining) {
        if (!holding_home) read_into(c, init, own);  // (straight on from another's story: still the one kept)
        blocks(c, init, [&](uint32_t a, uint32_t n, size_t at) {
            for (uint32_t i = 0; i < n; ++i) ntr_wr8(c, a + i, package[at + i]);
        });
        state = State::Running, joined = true;
        money_at_start = call(c, kGetMoney, 0);
    }
}

void set_players(int players) {
    std::lock_guard<std::mutex> hold(lock);
    run_players = players < 2 ? 2 : players;
}

void dungeon_ends(NtrCpu* c, uint32_t init) {  // after RunDungeon (and the co-op team's return)
    std::lock_guard<std::mutex> hold(lock);
    if (state != State::Running) return;
    const int32_t end = init ? int32_t(ntr_rd32(c, init + 0xB0)) : 0;  // 1, 2, 4 = cleared
    was_cleared = end == 1 || end == 2 || end == 4;
    ran_dungeon = init ? ntr_rd8(c, init) : 0;
    story_run = init && ntr_rd8(c, init + 0xD) == 0;
    if (const char* found = std::getenv("EOS_TEST_FOUND_MONEY"))  // (testing; set in every game of the run)
        if (was_cleared) call(c, kAddMoney, uint32_t(std::atoi(found)));
    const uint32_t money_now = call(c, kGetMoney, 0);  // (still the dungeon's: the starter's, with what was found)
    std::fprintf(stderr, "seamless: dungeon result %d, money %u\n", int(end), unsigned(money_now));
    if (joined) {  // everything but the dungeon's own result goes back to what this player had
        size_t skip = 6 + kInitSize;
        blocks(c, 0, [&](uint32_t a, uint32_t n, size_t at) {
            if (at < skip) return;
            for (uint32_t i = 0; i < n; ++i) ntr_wr8(c, a + i, own[at + i]);
        });
    }
    settle(c, was_cleared, end == -1, money_now);
    if (joined) {
        holding_home = false;  // (own again; keep_home() holds it anew for another's scenes)
        const size_t skip = 6 + kInitSize;  // (what settle() changed belongs to what is kept)
        blocks(c, 0, [&](uint32_t a, uint32_t n, size_t at) {
            if (at < skip) return;
            for (uint32_t i = 0; i < n; ++i) own[at + i] = ntr_rd8(c, a + i);
        });
    }
    state = State::Idle, joined = false, over = true, in_a_run = false;
}
}  // namespace coop::run

extern "C" void eos_run_enter_set(NtrCpu* c) {  // SetEnterDungeon's entry: which dungeon
    std::lock_guard<std::mutex> hold(lock);
    last_dungeon = int16_t(c->r[0]);
}

extern "C" void eos_run_jump(NtrCpu*) {  // the ground's jump to dungeon mode
    std::lock_guard<std::mutex> hold(lock);
    if (cfie::seamless && state == State::Idle && last_dungeon >= 0) requested = last_dungeon;
}

extern "C" void eos_run_seed(NtrCpu* c) {  // SetDungeonRngPreseed23Bit's entry
    std::lock_guard<std::mutex> hold(lock);
    if (state == State::Running) c->r[0] = floor_seed;
}

// The general-purpose generator (enemies' wandering among others) also starts each floor from the floor's seed: each
// game's own had been drawn from a different number of times.
extern "C" void eos_run_floor(NtrCpu* c, const uint32_t* args) {  // after InitDungeonRng(seed)
    std::lock_guard<std::mutex> hold(lock);
    if (state != State::Running) return;
    ntr_wr16(c, kSequence, uint16_t(args[0] ^ args[0] >> 16));
    floor_begun = true, in_a_run = true;
}

// The input thread also draws from it, once a frame and again while a button is held, to stir it. When those draws fall
// between the game's own depends on how long the game took, which differs a little between games that came here by
// different ways. In a run they are not made.
extern "C" int eos_run_rand(NtrCpu* c) {  // instead of Rand16Bit, for those two calls
    if ((c->r[14] != 0x020036B4 && c->r[14] != 0x020036E4) || !in_a_run.load(std::memory_order_relaxed)) return 0;
    c->r[0] = ntr_rd16(c, kSequence);
    return 1;
}

// Turn sync (docs/COOP.md "Seamless: turn sync"): the games of a run are not in step frame by frame. What each player
// chooses on their turn is sent, and every game applies it at the same turn, however long it took to get there. The
// dungeon's generator state goes along, so a game that strayed is noticed and set right.
namespace coop::turns {
namespace {
constexpr uint32_t kLeaderPtrAt = 0x0235415C, kDungeonPtr = 0x02354138, kPrng = 0x02354170, kEntities = 0x12B28;
constexpr uint32_t kActionAt = 0x4A, kActionSize = 20, kPrngSize = 0x28, kTeam = 0x12B78;
// A choice: u32 turn, u8 seat, u8 cheats, the four team members' actions (walking into an ally gives the ally one too),
// the dungeon's generator.
// What a player's menus change without being an action: each member's IQ skills and tactic (monster +0x90, 0x1C bytes)
// and its moves with their switches (+0x124, 32 bytes). It goes with the turn.
constexpr uint32_t kSkillsAt = 0x90, kSkillsSize = 0x1C, kMovesAt = 0x124, kMovesSize = 32, kSetup = kSkillsSize + kMovesSize;
constexpr size_t kActions = 6, kGenerator = kActions + 4 * kActionSize, kSetups = kGenerator + kPrngSize,
                 kMessage = kSetups + 4 * kSetup;
constexpr uint8_t kAnswer = 0x40;  // (in the seat byte: not a turn but the answer to a question)
constexpr size_t kAnswerBytes = kMessage - kActions;

uint32_t member(NtrCpu* c, uint32_t i) {  // a team member's info, 0 if there is none
    const uint32_t d = ntr_rd32(c, 0x02354138), e = d ? ntr_rd32(c, d + kTeam + 4 * i) : 0;
    return e && ntr_rd32(c, e) == 1 ? ntr_rd32(c, e + 0xB4) : 0;
}
constexpr uint32_t kInput = 0x0237D294;  // DUNGEON_BUTTON_INPUT: +0 held, +2 pressed
constexpr uint8_t kCheat = 0x80;

std::mutex lock;
std::atomic<bool> on{false};
int local = 0;
unsigned others = 0;                         // seats played elsewhere
uint32_t seq = 0;                            // turns taken
std::deque<std::vector<uint8_t>> in, out;
std::vector<uint8_t> applying;               // the command written this turn
std::deque<std::vector<uint8_t>> replies;    // answers to questions, as they came
bool executing = false;                      // turns are running: a question now comes up in every game
std::atomic<bool> question_here{false};      // this game's player is answering one
// Walking moves Pokemon while the game reads the D-pad (an ally in the way changes places), so another game's walk is not
// written: this game presses the same direction and its own code does the rest.
std::atomic<int> walk_dir{-1};
int walk_waited = 0;
std::atomic<unsigned> loop_count{0};  // passes of the turn's wait

// Whatever a game does while a turn waits (talking, menus) may draw random numbers the others never draw. So every game
// keeps the generator as the turn's wait began and gives it back when the turn's action runs.
std::vector<uint8_t> kept_prng;
uint32_t kept_turn = ~0u;

uint32_t acting(NtrCpu* c) {  // the monster whose turn it is: its info
    const uint32_t e = ntr_rd32(c, kLeaderPtrAt);
    return e ? ntr_rd32(c, e + 0xB4) : 0;
}

int walk_of(NtrCpu* c, const std::vector<uint8_t>& m) {  // the direction, if the acting Pokemon's choice is a step
    const uint32_t info = acting(c);
    for (uint32_t k = 0; k < 4; ++k) {
        const size_t at = kActions + k * kActionSize;
        if (info && member(c, k) == info) return m[at] == 2 && !m[at + 1] ? m[at + 2] & 7 : -1;
    }
    return -1;
}

// Testing (EOS_TEST_RECRUIT=1): every enemy is down to 1 HP at each turn, and every defeated one asks to join the team, so
// an ordinary attack leads to the recruiting questions. All games do it at the same turn.
bool defeat_due = false;  // (testing) this turn's action is the enemy's defeat
bool recruit_test_on() {
    static const bool on = std::getenv("EOS_TEST_RECRUIT") != nullptr;
    return on;
}
void hurt_enemies(NtrCpu* c) {
    if (!recruit_test_on()) return;
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    for (uint32_t i = 4; d && i < 20; ++i) {
        const uint32_t e = ntr_rd32(c, d + kEntities + 4 * i);
        if (!e || ntr_rd32(c, e) != 1) continue;
        if (const uint32_t info = ntr_rd32(c, e + 0xB4); ntr_rd16(c, info + 0x10) > 1) ntr_wr16(c, info + 0x10, 1);
    }
}

// (turn 6, once) the first enemy is defeated by the acting Pokemon: the game goes on to ask about recruiting it.
void defeat_first_enemy(NtrCpu* c) {
    const uint32_t d = ntr_rd32(c, kDungeonPtr), killer = ntr_rd32(c, kLeaderPtrAt);
    for (uint32_t i = 4; d && killer && i < 20; ++i) {
        const uint32_t e = ntr_rd32(c, d + kEntities + 4 * i);
        if (!e || ntr_rd32(c, e) != 1) continue;
        uint32_t saved[16];
        std::memcpy(saved, c->r, sizeof saved);
        c->r[13] = (c->r[13] - 0x60) & ~7u;
        const uint32_t info = c->r[13] + 0x10;  // (0x48 bytes, as in the damage code)
        std::fprintf(stderr, "seamless: test: enemy %u is defeated and offered to join\n", i);
        c->r[0] = info, c->r[1] = e;
        ntr_call(c, 0x022F9A64);  // FillRecruitInfo
        c->r[0] = killer, c->r[1] = e, c->r[2] = info;
        ntr_call(c, 0x0230EAD8);  // TryRecruit
        std::fprintf(stderr, "seamless: test: recruited %u\n", c->r[0] & 0xFF);
        std::memcpy(c->r, saved, sizeof saved);
        return;
    }
}

uint64_t state_hash(NtrCpu* c) {  // what every game must agree on at a turn: the generator, who stands where, their HP
    uint64_t h = 1469598103934665603ull;
    const auto mix = [&h](uint32_t v) { h = (h ^ v) * 1099511628211ull; };
    for (uint32_t i = 0; i < kPrngSize; i += 4) mix(ntr_rd32(c, kPrng + i));
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    for (uint32_t i = 0; d && i < 20; ++i) {
        const uint32_t e = ntr_rd32(c, d + kEntities + 4 * i);
        if (!e || ntr_rd32(c, e) != 1) continue;
        mix(ntr_rd32(c, e + 4)), mix(ntr_rd16(c, ntr_rd32(c, e + 0xB4) + 0x10));
    }
    return h;
}
}  // namespace

void start(int me, unsigned elsewhere) {
    std::lock_guard<std::mutex> hold(lock);
    local = me, others = elsewhere, seq = 0, applying.clear(), out.clear(), walk_dir = -1, kept_turn = ~0u, executing = false;
    on = true;  // (what already arrived stays: another game may be ahead)
}
void stop() {
    std::lock_guard<std::mutex> hold(lock);
    on = false, in.clear(), replies.clear(), out.clear(), walk_dir = -1;
}
bool active() { return on.load(std::memory_order_relaxed); }
void present(unsigned elsewhere) {
    std::lock_guard<std::mutex> hold(lock);
    others &= elsewhere;
}
void receive(const std::vector<uint8_t>& message) {
    std::lock_guard<std::mutex> hold(lock);
    if (message.size() != kMessage) return;
    auto& queue = message[4] == kAnswer ? replies : in;
    if (queue.size() < 256) queue.push_back(message);  // (a game takes them turn by turn; a flood is not kept)
}
bool take_outgoing(std::vector<uint8_t>& message) {
    std::lock_guard<std::mutex> hold(lock);
    if (out.empty()) return false;
    message = std::move(out.front());
    out.pop_front();
    return true;
}
int walking() { return walk_dir.load(std::memory_order_relaxed); }
unsigned loops() { return loop_count.load(std::memory_order_relaxed); }
bool elsewhere(int slot) {
    if (!active() || slot < 0) return false;
    std::lock_guard<std::mutex> hold(lock);
    return slot != local && (others >> slot & 1);
}
bool mine(NtrCpu* c) {
    if (!active()) return true;
    const int slot = coop::owner(c, ntr_rd32(c, kLeaderPtrAt));
    std::lock_guard<std::mutex> hold(lock);
    return slot < 0 || slot == local || !(others >> slot & 1);  // (nobody else's: the one who is here chooses)
}
// A cheat used here: the others do the same before this turn's choice (a message of its own, marked in the slot byte).
void note_cheats(uint8_t cheats) {
    std::lock_guard<std::mutex> hold(lock);
    kept_turn = ~0u;
    executing = true;
    std::vector<uint8_t> m(kMessage);
    const uint32_t turn = seq + 1;
    std::memcpy(m.data(), &turn, 4);
    m[4] = kCheat, m[5] = cheats;
    out.push_back(std::move(m));
}

// In the turn's wait for input, on another player's turn: nothing of this player's reaches the game. True once their choice
// is here (1), or a cheat they used first (2).
bool cheat(uint8_t& cheats) {
    std::lock_guard<std::mutex> hold(lock);
    if (in.empty() || in.front()[4] != kCheat) return false;
    cheats = in.front()[5];
    in.pop_front();
    kept_turn = ~0u;
    executing = true;
    return true;
}
int arrived(NtrCpu* c, uint8_t& cheats) {
    std::lock_guard<std::mutex> hold(lock);
    while (!in.empty()) {
        uint32_t n = 0;
        std::memcpy(&n, in.front().data(), 4);
        if (n >= seq + 1) break;
        in.pop_front();  // (a turn this game already took)
    }
    if (walk_dir >= 0) {  // pressing: chosen() ends it; a step that will not happen is written instead
        if (++walk_waited < 240) return 0;
        std::fprintf(stderr, "seamless: turn %u: the step did not happen here, written\n", seq + 1);
        walk_dir = -1;
        return 1;
    }
    if (in.empty()) return 0;
    if (in.front()[4] == kCheat) {
        cheats = in.front()[5];
        in.pop_front();
        kept_turn = ~0u;  // (a cheat may change the floor: take the generator anew)
        executing = true;
        return 2;
    }
    applying = std::move(in.front());
    in.pop_front();
    if (const int dir = walk_of(c, applying); dir >= 0) {
        walk_dir = dir, walk_waited = 0;
        return 0;
    }
    return 1;
}

// Writes the choice that arrived (after its cheats ran).
void write(NtrCpu* c) {
    std::lock_guard<std::mutex> hold(lock);
    const uint32_t info = acting(c);
    if (!info || applying.size() != kMessage) return;
    for (uint32_t m = 0; m < 4; ++m)
        if (const uint32_t at = member(c, m))
            for (uint32_t i = 0; i < kActionSize; ++i) ntr_wr8(c, at + kActionAt + i, applying[kActions + m * kActionSize + i]);
}

namespace {
// A question the game asks while turns run (learn a move, yes or no) comes up in every game at the same point. One player
// answers it; the other games wait there and take the answer. `fn` is the game function that asks, `data`/`size` what it
// changes besides its result.
int test_answer() {  // testing: the next of EOS_TEST_ANSWERS, or -1
    static std::vector<int> answers = [] {
        std::vector<int> v;
        if (const char* s = std::getenv("EOS_TEST_ANSWERS"))
            for (const char* p = s; *p;) {
                v.push_back(std::atoi(p));
                while (*p && *p != ',') ++p;
                if (*p == ',') ++p;
            }
        return v;
    }();
    static size_t next = 0;
    return next < answers.size() ? answers[next++] : -1;
}
std::atomic<int> recruiting_who{0};  // (1-based) whose recruiting this game waits for; 0: none
std::atomic<int> answering_who{0};   // (1-based) who answers the question asked now; 0: none (shown by the turn indicator)
bool recruiting_here = false;  // this game runs the recruiting (the tail of TryRecruit sends it to the roster)
bool inside = false;  // (what a question asks in turn, such as its "are you sure?", belongs to who answers it)
int ask(NtrCpu* c, uint32_t fn, int chooser, uint32_t data, uint32_t size) {
    if (inside && recruiting_here) {  // (a question of the recruiting: only this game is asking; tests answer it by script)
        if (const int a = test_answer(); a >= 0) {
            if (fn == 0x0234FC14)
                for (uint32_t i = 0; i < 7; ++i) ntr_wr8(c, data + i, uint8_t("Tester"[i]));
            c->r[0] = uint32_t(a);
            return 1;
        }
        return 0;
    }
    if (inside || !active() || size + 0 > kAnswerBytes) return 0;
    {
        std::lock_guard<std::mutex> hold(lock);
        if (!executing) return 0;  // (a question of a menu this player opened: nobody else sees it)
    }
    const auto trace = [&](const char* when) {  // (testing: what the question is about)
        if (!std::getenv("EOS_COOP_TRACE")) return;
        std::string bytes;
        char two[4];
        for (uint32_t i = 0; i < size; ++i) std::snprintf(two, sizeof two, "%02x", unsigned(ntr_rd8(c, data + i))), bytes += two;
        std::fprintf(stderr, "seamless: question %s (player %d answers) %s\n", when, chooser + 1, bytes.c_str());
    };
    trace("asked");
    struct Answering {  // (the turn indicator shows who is asked, for as long as this question lasts)
        Answering(int who) { answering_who.store(who, std::memory_order_relaxed); }
        ~Answering() { answering_who.store(0, std::memory_order_relaxed); }
    } answering(chooser + 1);
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    uint32_t result = 0;
    for (;;) {
        std::vector<uint8_t> reply;
        bool theirs = false;
        {
            std::lock_guard<std::mutex> hold(lock);
            theirs = chooser != local && (others >> chooser & 1);
            if (theirs && !replies.empty()) reply = std::move(replies.front()), replies.pop_front();
        }
        if (!reply.empty()) {
            for (uint32_t i = 0; i < size; ++i) ntr_wr8(c, data + i, reply[kActions + i]);
            result = reply[5];
            std::fprintf(stderr, "seamless: player %d answered %u\n", chooser + 1, result);
            break;
        }
        std::memcpy(c->r, saved, sizeof saved);
        const uint32_t fifth = ntr_rd32(c, c->r[13]);  // (menus take a fifth argument on the stack)
        c->r[13] = (c->r[13] - 32) & ~7u;
        ntr_wr32(c, c->r[13], fifth);
        if (theirs) {  // wait a frame
            c->r[0] = 0;
            ntr_call(c, 0x022EA990);  // AdvanceFrame
            continue;
        }
        inside = true, question_here = true;  // (ours, or theirs and they are gone)
        if (const int auto_answer = fn == 0x0230EAD8 ? -1 : test_answer(); auto_answer >= 0) {
            if (fn == 0x0234FC14)  // the name keyboard: "Tester" is typed
                for (uint32_t i = 0; i < 7; ++i) ntr_wr8(c, data + i, uint8_t("Tester"[i]));
            c->r[0] = uint32_t(auto_answer);
        } else {
            ntr_call(c, fn);
        }
        inside = false, question_here = false;
        result = c->r[0] & 0xFF;
        std::vector<uint8_t> m(kMessage);
        std::lock_guard<std::mutex> hold(lock);
        std::memcpy(m.data(), &seq, 4);
        m[4] = kAnswer, m[5] = uint8_t(result);
        for (uint32_t i = 0; i < size; ++i) m[kActions + i] = ntr_rd8(c, data + i);
        out.push_back(std::move(m));
        std::fprintf(stderr, "seamless: answered %u here\n", result);
        break;
    }
    trace("settled");
    std::memcpy(c->r, saved, sizeof saved);
    c->r[0] = result;
    return 1;
}
}  // namespace
bool test_recruit() { return recruit_test_on(); }
void after_chosen(NtrCpu* c) {  // (testing) once the turn is told: the action runs, the first enemy is defeated first
    {
        std::lock_guard<std::mutex> hold(lock);
        if (!defeat_due) return;
        defeat_due = false;
    }
    defeat_first_enemy(c);
}
bool asking() { return question_here.load(std::memory_order_relaxed); }
int recruiting_player() { return recruiting_who.load(std::memory_order_relaxed); }
int answering_player() { return answering_who.load(std::memory_order_relaxed); }
unsigned gone(int players) {
    if (!active()) return 0;
    std::lock_guard<std::mutex> hold(lock);
    unsigned mask = 0;
    for (int i = 0; i < players && i < 4; ++i)
        if (i != local && !(others >> i & 1)) mask |= 1u << i;
    return mask;
}

void loop_top(NtrCpu* c) {
    if (!active()) return;
    executing = false;
    loop_count.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> hold(lock);
        if (kept_turn != seq) {
            kept_turn = seq, kept_prng.resize(kPrngSize);
            for (uint32_t i = 0; i < kPrngSize; ++i) kept_prng[i] = ntr_rd8(c, kPrng + i);
        }
    }
    if (walk_dir < 0 && !mine(c)) ntr_wr16(c, kInput, 0), ntr_wr16(c, kInput + 2, 0);  // (another game's turn)
}

void chosen(NtrCpu* c) {
    if (!active()) return;
    const int slot = coop::owner(c, ntr_rd32(c, kLeaderPtrAt));
    const uint32_t info = acting(c);
    if (!info) return;
    // Not turns: the loop also ends with nothing chosen (a window closed), and looking or talking uses none up. Those stay
    // in the game of the player who does them.
    const uint16_t what = ntr_rd16(c, info + kActionAt);
    for (const uint16_t local_only : {0, 12, 19, 25, 27, 28})
        if (what == local_only) return;
    {
        std::lock_guard<std::mutex> hold(lock);
        if (kept_turn == seq)
            for (uint32_t i = 0; i < kept_prng.size(); ++i) ntr_wr8(c, kPrng + i, kept_prng[i]);
    }
    executing = true;
    hurt_enemies(c);
    const uint64_t h = state_hash(c);
    std::lock_guard<std::mutex> hold(lock);
    ++seq;
    defeat_due = recruit_test_on() && seq == 6;
    if (std::getenv("EOS_COOP_TRACE")) {
        std::fprintf(stderr, "seamless: turn %u slot %d action %u state %016llx\n", seq, slot, unsigned(info ? ntr_rd16(c, info + kActionAt) : 0),
                     static_cast<unsigned long long>(h));
        if (const uint32_t d = ntr_rd32(c, kDungeonPtr)) {  // (what the hash is made of, to find a difference)
            std::string board;
            for (uint32_t i = 0; i < 20; ++i)
                if (const uint32_t e = ntr_rd32(c, d + kEntities + 4 * i); e && ntr_rd32(c, e) == 1)
                    board += " " + std::to_string(ntr_rd16(c, e + 4)) + "," + std::to_string(ntr_rd16(c, e + 6)) + ":" +
                             std::to_string(ntr_rd16(c, ntr_rd32(c, e + 0xB4) + 0x10));
            std::fprintf(stderr, "seamless: board %u%s\n", seq, board.c_str());
        }
    }
    const bool theirs = slot >= 0 && slot != local && (others >> slot & 1);
    if (theirs && applying.size() == kMessage) {  // their choice runs now: the same point the sender took its generator at
        walk_dir = -1;
        for (uint32_t k = 0; k < 4; ++k)
            if (const uint32_t at = member(c, k))
                for (uint32_t i = 0; i < kSetup; ++i)
                    ntr_wr8(c, at + (i < kSkillsSize ? kSkillsAt + i : kMovesAt + i - kSkillsSize), applying[kSetups + k * kSetup + i]);
        bool strayed = false;
        for (uint32_t i = 0; i < kPrngSize; ++i) strayed |= ntr_rd8(c, kPrng + i) != applying[kGenerator + i];
        if (strayed) {
            std::fprintf(stderr, "seamless: turn %u: strayed, set right\n", seq);
            for (uint32_t i = 0; i < kPrngSize; ++i) ntr_wr8(c, kPrng + i, applying[kGenerator + i]);
        }
        applying.clear();
    }
    if (!theirs && info) {  // (chosen here: tell the others)
        std::vector<uint8_t> m(kMessage);
        std::memcpy(m.data(), &seq, 4);
        m[4] = uint8_t(slot < 0 ? 0 : slot);
        for (uint32_t k = 0; k < 4; ++k)
            if (const uint32_t at = member(c, k))
                for (uint32_t i = 0; i < kActionSize; ++i) m[kActions + k * kActionSize + i] = ntr_rd8(c, at + kActionAt + i);
        for (uint32_t i = 0; i < kPrngSize; ++i) m[kGenerator + i] = ntr_rd8(c, kPrng + i);
        for (uint32_t k = 0; k < 4; ++k)
            if (const uint32_t at = member(c, k))
                for (uint32_t i = 0; i < kSetup; ++i)
                    m[kSetups + k * kSetup + i] = ntr_rd8(c, at + (i < kSkillsSize ? kSkillsAt + i : kMovesAt + i - kSkillsSize));
        out.push_back(std::move(m));
    }
    applying.clear();
}
int ask_moves(NtrCpu* c) {  // which move to forget: the player of that Pokemon, else whoever started the dungeon
    const int slot = coop::owner(c, c->r[0]);
    return ask(c, 0x023506F8, slot < 0 ? 0 : slot, c->r[1], 64);  // (the moves: 8 of 8 bytes, edited in place)
}
int ask_yes_no(NtrCpu* c) {  // buying, selling and the like: whoever started the dungeon
    return ask(c, 0x0234E118, 0, 0, 0);
}
// Recruiting: only the player whose Pokemon defeated the one that may join is asked (join, nickname, name) and gets it, into the
// roster (Chimecho assembly), not the team. The other games show a notice and wait; the floor stays the same in all of them.
int ask_message_yes_no(NtrCpu* c) { return ask(c, 0x0234E3C0, 0, 0, 0); }
int ask_name(NtrCpu* c) { return ask(c, 0x0234FC14, 0, c->r[0], 10); }
int try_recruit(NtrCpu* c) {  // TryRecruit(defeater, recruit, info)
    if (inside || !active()) return 0;
    {
        std::lock_guard<std::mutex> hold(lock);
        if (!executing) return 0;
    }
    const uint32_t user = c->r[0], recruit = c->r[1];
    const int who = std::max(0, coop::owner(c, user));
    recruiting_who = who == local ? 0 : who + 1;
    recruiting_here = who == local;
    const int done = ask(c, 0x0230EAD8, who, 0, 0);
    recruiting_here = false;
    recruiting_who = 0;
    if (done && who != local && (c->r[0] & 0xFF)) {  // joined elsewhere: it leaves the floor here as well
        c->r[0] = recruit, c->r[1] = 563 /* DAMAGE_SOURCE_TRANSFORM_FRIEND */, c->r[2] = user;
        ntr_call(c, 0x022F8938);  // HandleFaint
        c->r[0] = 1;
    }
    return done;
}
// The "joined the team" message of TryRecruit, said for the assembly instead (the name is the member's, at +0x5E).
int recruit_message(NtrCpu* c) {
    if (!recruiting_here || c->r[0] != 0xC7E) return 0;
    const uint32_t member = c->r[13] + 0xAC;
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    ntr_call(c, 0x02025B54);  // AllocateTemp1024ByteBufferFromPool
    const uint32_t buf = c->r[0];
    std::string text;
    for (uint32_t i = 0; i < 10 && ntr_rd8(c, member + 0x5E + i); ++i) text += char(ntr_rd8(c, member + 0x5E + i));
    text += " was sent to Chimecho Assembly!";
    for (size_t i = 0; i <= text.size(); ++i) ntr_wr8(c, buf + uint32_t(i), i < text.size() ? uint8_t(text[i]) : 0);
    c->r[0] = buf;
    ntr_call(c, 0x0234C750);  // ov29_0234BB50
    ntr_call(c, 0x0234BC34);  // GetMessageLogPreprocessorArgs
    c->r[1] = c->r[0], c->r[0] = buf, c->r[2] = 0, c->r[3] = 0;
    c->r[13] = (c->r[13] - 32) & ~7u;
    ntr_wr32(c, c->r[13], 1);
    ntr_call(c, 0x0234E2C8);  // ov29_0234D6C8: the message window
    std::memcpy(c->r, saved, sizeof saved);
    return 1;
}
// Inside TryRecruit, where it would put the recruit into a team slot: it goes to the roster instead, and leaves the floor.
int recruit_tail(NtrCpu* c) {
    if (!recruiting_here) return 0;
    c->r[0] = c->r[13] + 0xAC, c->r[1] = 0xFFFFFFFFu;
    ntr_call(c, 0x0230F070);  // adds the member to the roster
    c->r[0] = c->r[9], c->r[1] = 563, c->r[2] = c->r[10];
    ntr_call(c, 0x022F8938);  // HandleFaint(recruit, TRANSFORM_FRIEND, defeater)
    c->r[4] = 1, c->r[5] = 0;
    std::fprintf(stderr, "seamless: recruit sent to the assembly\n");
    return 1;
}
}  // namespace coop::turns

extern "C" int eos_ask_moves(NtrCpu* c) { return coop::turns::ask_moves(c); }
extern "C" int eos_ask_yes_no(NtrCpu* c) { return coop::turns::ask_yes_no(c); }
extern "C" int eos_test_recruit(NtrCpu* c) {  // RecruitCheck: (testing) a defeated enemy always asks to join
    if (!coop::turns::test_recruit()) return 0;
    c->r[0] = 1;
    return 1;
}
extern "C" int eos_ask_join(NtrCpu* c) { return coop::turns::ask_message_yes_no(c); }
extern "C" int eos_try_recruit(NtrCpu* c) { return coop::turns::try_recruit(c); }
extern "C" int eos_recruit_message(NtrCpu* c) { return coop::turns::recruit_message(c); }
extern "C" int eos_recruit_tail(NtrCpu* c) { return coop::turns::recruit_tail(c); }
extern "C" int eos_ask_name(NtrCpu* c) { return coop::turns::ask_name(c); }

extern "C" int eos_turn_stairs(NtrCpu* c) {  // StairsMenuAfterStep: only the one whose turn it is answers it
    if (coop::turns::mine(c)) return 0;
    c->r[0] = 0;
    return 1;
}
