// Seamless play's shared dungeon runs (docs/COOP.md "Seamless design"), the game's side. The player who goes to a dungeon
// starts it as usual; when it begins, everything the dungeon is built from is copied into a package. Every other
// player who joins puts that package into their own game (keeping what was there) and walks into the same dungeon; from
// there all games get the same input. At the end each takes its own state back; what the Pokemon earned comes home as in
// co-op (coop_character.cpp).
#include "coop.hpp"
#include "ntr/recomp.h"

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
constexpr size_t kPackage = 6 + kInitSize + kTableSize + kStateSize + kVarsSize + kSequenceSize;  // u16 dungeon, u32 seed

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
    if (from_starter.size() != kPackage) return false;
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
