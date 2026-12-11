// See invasion.hpp. Europe. A team is placed with the game's own SpawnMonster and then overwritten; the monsters are
// ordinary enemies in the sixteen enemy slots (the spike: docs/superpowers/specs/2026-12-02-invader-spike-results.md).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop.hpp"
#include "invasion.hpp"
#include "invasion_model.hpp"
#include "invasion_store.hpp"
#include "item_ledger.hpp"  // ledger::Origin
#include "item_ledger_store.hpp"  // ledger::save_hash
#include "ntr/recomp.h"

namespace invasion {
namespace {

constexpr uint32_t kDungeonPtr = 0x02354138, kLeaderPtr = 0x0235415C;
constexpr uint32_t kDungeonId = 0x748, kDungeonFloor = 0x749, kHiddenLand = 0x75E, kMissionFloor = 0x760;
constexpr uint32_t kFixedRoom = 0x40DA, kTeamEntities = 0x12B28, kEnemyEntities = 0x12B38, kTeamSlots = 4, kEnemySlots = 16;
constexpr uint32_t kConquestList = 0x022AB9EC + 0x1F7;  // DUNGEON_CONQUEST_LIST: bit id % 8 of byte id / 8
constexpr uint32_t kEntityMonster = 0xB4, kCannotGiveItems = 0x161;  // (set for guests)
constexpr uint32_t kNotTeamMember = 0x06, kLeader = 0x07, kHeldItem = 0x62, kUniqueId = 0xB0;
constexpr uint32_t kEntityTypeMonster = 1;
constexpr uint32_t kMoveDataPtr = 0x020AFFB0, kItemTablePtr = 0x020AFF78, kMonsterDataPtr = 0x020B12D0;
constexpr uint32_t kGetTile = 0x02336CCC, kLoadMonsterSprite = 0x022F800C, kSpawnMonster = 0x022FDA80;
constexpr uint32_t kLogMessageWithPopup = 0x0234C0BC;
constexpr uint8_t kCategoryHeldItems = 4, kCategoryMoney = 6;
constexpr uint16_t kItemKinds = 1400;
constexpr uint32_t kInitStandardItem = 0x0200CFE0, kAddItemToBagNoHeld = 0x0200F91C, kSpawnDroppedItem = 0x02346628;
constexpr uint16_t kShayminLand = 534, kShayminSky = 535;

struct Live {
    std::optional<std::pair<std::string, std::string>> pending;  // token, team
    uint16_t pending_reward = 0;
    uint16_t reward = 0;  // what beating this run's invaders pays
    uint16_t owed = 0;    // beaten: given at the leader's next turn
    int pending_floor = -1;                                      // dungeon << 8 | floor it waits on (-1: not seen yet)
    bool used = false;                                           // this run's invasion has happened
    int dungeon_seen = -1;
    std::vector<Invader> invaders;   // those still up, on the floor `floor`
    std::vector<Invader> guarded;    // others the rules hold for (a bounty's team)
    std::string token, team_name;
    int floor = -1;
    uint32_t leader_fainting = 0;
    // The file beside the save.
    std::filesystem::path file;
    Store store;
    bool read_only = true;
    std::optional<RunState> resume;    // the loaded save's invasion, until its floor is up again
    std::optional<RunState> at_write;  // the run when the game last wrote its save
    std::vector<Event> events;
};
Live& live() {
    static Live l;
    return l;
}

void refuse(const char* why) {
    std::fprintf(stderr, "invasion: refused (%s)\n", why);
    live().pending.reset();
}

uint32_t gcall(NtrCpu* c, uint32_t fn, uint32_t a0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0) {
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    c->r[0] = a0, c->r[1] = a1, c->r[2] = a2, c->r[3] = a3;
    ntr_call(c, fn);
    const uint32_t ret = c->r[0];
    std::memcpy(c->r, saved, sizeof saved);
    return ret;
}
bool in_ram(uint32_t a) { return a >= 0x02000000 && a < 0x02400000; }
bool tracing() {
    static const bool on = std::getenv("EOS_INVASION_TRACE") != nullptr;
    return on;
}
void note(const char* what) {
    if (tracing()) std::fprintf(stderr, "invasion: %s\n", what);
}

uint32_t monster_of(NtrCpu* c, uint32_t entity) {
    return in_ram(entity) && ntr_rd32(c, entity) == kEntityTypeMonster ? ntr_rd32(c, entity + kEntityMonster) : 0;
}
const Invader* listed(NtrCpu* c, const std::vector<Invader>& list, uint32_t monster) {
    if (list.empty() || !in_ram(monster) || !ntr_rd8(c, monster + kNotTeamMember)) return nullptr;
    const uint32_t id = ntr_rd32(c, monster + kUniqueId);
    for (const Invader& v : list)
        if (v.id == id) return &v;
    return nullptr;
}
// An invader of this run, or a monster guarded for someone else (a bounty's team).
const Invader* invader(NtrCpu* c, uint32_t monster) {
    const Invader* v = listed(c, live().invaders, monster);
    return v ? v : listed(c, live().guarded, monster);
}
// A move that takes items away meets this invader as it would meet Sticky Hold.
int holds_on(NtrCpu* c, uint32_t entity, const char* move) {
    if (!invader(c, monster_of(c, entity))) return 0;
    if (tracing()) std::fprintf(stderr, "invasion: held on (%s)\n", move);
    return 1;
}

bool cleared_before(NtrCpu* c, uint8_t dungeon) { return ntr_rd8(c, kConquestList + dungeon / 8) >> (dungeon % 8) & 1; }

// An ordinary random floor with no mission target and no guest or client in the team.
bool floor_allows(NtrCpu* c, uint32_t d) {
    if (cfie::coop || ntr_rd8(c, d + kFixedRoom) || ntr_rd8(c, d + kMissionFloor) || ntr_rd8(c, d + kHiddenLand)) return false;
    for (uint32_t i = 0; i < kTeamSlots; ++i) {
        const uint32_t e = ntr_rd32(c, d + kTeamEntities + 4 * i);
        if (!in_ram(e) || ntr_rd32(c, e) != 1) continue;
        const uint32_t m = ntr_rd32(c, e + kEntityMonster);
        if (in_ram(m) && ntr_rd8(c, m + kCannotGiveItems)) return false;
    }
    return true;
}

// What beating this run's invaders pays, at the leader's turn.
void give_reward(NtrCpu* c, uint32_t leader) {
    Live& l = live();
    const uint16_t id = std::exchange(l.owed, 0);
    Event e = pay(c, leader, id, "invasion " + l.token);
    if (!e.item) return;
    e.token = l.token, e.team_name = l.team_name;
    l.events.push_back(e);
}

RunState current() {
    const Live& l = live();
    if (l.resume) return *l.resume;  // (a write made while a quicksave is being resumed)
    if (!l.used) return {};
    return {uint8_t(l.dungeon_seen), uint16_t(l.floor), l.token, l.team_name, l.reward, l.invaders};
}

}  // namespace

void load_sprites(NtrCpu* c, uint16_t species) {
    gcall(c, kLoadMonsterSprite, species, 1);  // (1: this very form, not the floor's Deoxys)
    const uint16_t base = species % 600;
    if (base == kShayminLand || base == kShayminSky) {  // (it can change back in a fight)
        gcall(c, kLoadMonsterSprite, species - base + kShayminLand, 1);
        gcall(c, kLoadMonsterSprite, species - base + kShayminSky, 1);
    }
}

Invader dress(NtrCpu* c, uint32_t info, const Member& m) {
    ntr_wr8(c, info + 0xA, m.level);
    ntr_wr16(c, info + 0xE, m.iq);
    ntr_wr16(c, info + 0x10, m.hp);
    ntr_wr16(c, info + 0x12, m.hp);
    ntr_wr16(c, info + 0x16, 0);
    ntr_wr8(c, info + 0x1A, m.atk), ntr_wr8(c, info + 0x1B, m.spa);
    ntr_wr8(c, info + 0x1C, m.def), ntr_wr8(c, info + 0x1D, m.spd);
    for (uint32_t i = 0; i < m.skills.size(); ++i) ntr_wr8(c, info + 0x9C + i, m.skills[i]);
    // The held item: equipment only, and never to be had (the hooks below).
    const uint32_t items = ntr_rd32(c, kItemTablePtr);
    const bool carried = m.item && in_ram(items) && ntr_rd8(c, items + m.item * 16u + 4) == kCategoryHeldItems;
    ntr_wr8(c, info + 0x62, carried ? 1 : 0), ntr_wr8(c, info + 0x63, 0), ntr_wr16(c, info + 0x64, 0);
    ntr_wr16(c, info + 0x66, carried ? m.item : 0);
    const uint32_t moves = ntr_rd32(c, kMoveDataPtr);
    for (uint32_t i = 0; i < kMaxMoves; ++i) {
        const uint32_t at = info + 0x124 + 8 * i;
        for (int k = 0; k < 8; ++k) ntr_wr8(c, at + k, 0);
        if (i >= m.moves.size()) continue;
        ntr_wr8(c, at, 0x05);  // (exists, and the AI may use it)
        ntr_wr16(c, at + 4, m.moves[i].id);
        ntr_wr8(c, at + 6, ntr_rd8(c, moves + m.moves[i].id * 26u + 8));
        ntr_wr8(c, at + 7, m.moves[i].boost);
    }
    return Invader{ntr_rd32(c, info + kUniqueId), uint16_t(carried ? m.item : 0)};
}

size_t free_enemy_slots(NtrCpu* c, uint32_t d) {
    size_t free = 0;
    for (uint32_t i = 0; i < kEnemySlots; ++i) {
        const uint32_t e = ntr_rd32(c, d + kEnemyEntities + 4 * i);
        free += !in_ram(e) || ntr_rd32(c, e) != 1;
    }
    static const char* const cap = std::getenv("EOS_TEST_INVASION_ROOM");  // (testing: at most this many)
    return cap ? std::min(free, size_t(std::atoi(cap))) : free;
}

// Empty floor tiles for `n` monsters: 3 to 6 steps from the leader, then 2.
std::vector<std::pair<int, int>> free_tiles(NtrCpu* c, uint32_t leader, size_t n) {
    std::vector<std::pair<int, int>> out;
    const int lx = int16_t(ntr_rd16(c, leader + 4)), ly = int16_t(ntr_rd16(c, leader + 6));
    for (const int r : {3, 4, 5, 6, 2})
        for (int dy = -r; dy <= r && out.size() < n; ++dy)
            for (int dx = -r; dx <= r && out.size() < n; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                const int x = lx + dx, y = ly + dy;
                if (x < 1 || y < 1 || x > 54 || y > 30) continue;
                const uint32_t tile = gcall(c, kGetTile, uint32_t(x), uint32_t(y));
                if ((ntr_rd16(c, tile) & 3) == 1 && !ntr_rd32(c, tile + 0xC)) out.push_back({x, y});
            }
    return out;
}

// One member on the tile, made what the team string says. Empty: the game would not spawn it.
std::optional<Invader> place(NtrCpu* c, const Member& m, int x, int y) {
    load_sprites(c, m.species);
    const uint32_t sp = c->r[13];
    c->r[13] = sp - 64;
    const uint32_t data = c->r[13] + 16;
    for (int i = 0; i < 16; ++i) ntr_wr8(c, data + i, 0);
    ntr_wr16(c, data, m.species);
    ntr_wr16(c, data + 8, m.level);
    ntr_wr16(c, data + 0xA, uint16_t(x));
    ntr_wr16(c, data + 0xC, uint16_t(y));
    ntr_wr8(c, data + 0xE, 1);
    const uint32_t e = gcall(c, kSpawnMonster, data, 1);
    c->r[13] = sp;
    if (!in_ram(e) || ntr_rd32(c, e) != kEntityTypeMonster) return std::nullopt;
    const uint32_t info = ntr_rd32(c, e + kEntityMonster);
    const Invader out = dress(c, info, m);
    if (tracing())
        std::fprintf(stderr, "invasion: spawned %u as %u at %d,%d level %u hp %d item %u shop %u\n", unsigned(m.species),
                     unsigned(ntr_rd16(c, info + 2)), x, y, unsigned(ntr_rd8(c, info + 0xA)), int(int16_t(ntr_rd16(c, info + 0x10))),
                     unsigned(ntr_rd16(c, info + 0x66)), unsigned(ntr_rd8(c, info + 9)));
    return out;
}

void say(NtrCpu* c, uint32_t leader, const std::string& text) {
    const uint32_t sp = c->r[13];
    c->r[13] = sp - 64;
    for (size_t i = 0; i <= text.size(); ++i) ntr_wr8(c, c->r[13] + uint32_t(i), uint8_t(text.c_str()[i]));
    gcall(c, kLogMessageWithPopup, leader, c->r[13]);
    c->r[13] = sp;
}

Event pay(NtrCpu* c, uint32_t leader, uint16_t id, const std::string& detail) {
    Event e{Event::RewardGiven};
    const uint32_t table = ntr_rd32(c, kItemTablePtr);
    if (id >= kItemKinds || !in_ram(table) || ntr_rd8(c, table + id * 16u + 4) == kCategoryMoney) {
        note("reward refused (item)");
        return e;
    }
    const uint32_t sp = c->r[13];
    c->r[13] = sp - 32;
    const uint32_t item = c->r[13] + 8;
    for (int i = 0; i < 8; ++i) ntr_wr8(c, item + i, 0);
    gcall(c, kInitStandardItem, item, id, 0);  // (0: not sticky)
    ledger::next_items_from(c, ledger::Origin{"invader_reward", detail});
    const bool in_bag = gcall(c, kAddItemToBagNoHeld, item) & 0xff;
    static const bool drop_fails = std::getenv("EOS_TEST_DROP_FAILS") != nullptr;  // (testing: no place to drop)
    const bool dropped = !in_bag && !drop_fails && (gcall(c, kSpawnDroppedItem, leader, leader + 4, item, 1) & 0xff);
    ledger::items_done(c);
    c->r[13] = sp;
    e.item = id, e.at_feet = dropped, e.lost = !in_bag && !dropped;
    std::fprintf(stderr, "invasion: reward %u %s\n", unsigned(id), in_bag ? "to bag" : dropped ? "at the leader's feet" : "lost (no room)");
    say(c, leader, in_bag    ? "A reward for beating the team is in your bag."
                   : dropped ? "A reward for beating the team lies at your feet."
                             : "There was no room for the reward: it is lost.");
    return e;
}

void also_guard(std::vector<Invader> monsters) { live().guarded = std::move(monsters); }


// The team as the player's own ROM can hold it: every species and move has data.
bool rom_knows(NtrCpu* c, const Team& t) {
    const uint32_t monsters = ntr_rd32(c, kMonsterDataPtr), moves = ntr_rd32(c, kMoveDataPtr);
    if (!in_ram(monsters) || !in_ram(moves)) return false;
    for (const Member& m : t.members) {
        if (!ntr_rd16(c, monsters + m.species * 0x44u + 0x20)) return false;  // (base HP)
        for (const Move& v : m.moves)
            if (!ntr_rd8(c, moves + v.id * 26u + 8)) return false;  // (PP)
    }
    return true;
}

void attach(const std::filesystem::path& save_path, std::span<const uint8_t> save, bool read_only) {
    Live& l = live();
    std::filesystem::path file = save_path;
    file += ".invasion";
    if (save_path.empty()) read_only = true;
    if (file != l.file) {
        l.file = file;
        l.store = {};
        if (!save_path.empty() && !l.store.load(file))
            std::fprintf(stderr, "invasion: %s could not be read; kept as %s.bad\n", file.string().c_str(), file.string().c_str());
    }
    l.read_only = read_only;
    l.at_write.reset();
    l.used = false, l.dungeon_seen = -1, l.floor = -1, l.leader_fainting = 0, l.owed = 0;
    l.invaders.clear(), l.guarded.clear();
    l.resume = l.store.find(ledger::save_hash(save));
    if (l.resume && l.resume->token.empty()) l.resume.reset();
}

void on_save() { live().at_write = current(); }

void flushed(std::span<const uint8_t> save) {
    Live& l = live();
    if (!l.at_write) return;
    std::error_code ec;
    // (a player who never met an invader gets no file)
    if (!l.at_write->token.empty() || std::filesystem::exists(l.file, ec)) {
        l.store.commit(ledger::save_hash(save), *l.at_write);
        if (!l.read_only && !l.store.write(l.file)) std::fprintf(stderr, "invasion: cannot write %s\n", l.file.string().c_str());
    }
    l.at_write.reset();
}

void request(const std::string& token, uint16_t reward, const std::string& team) {
    live().pending_reward = reward;
    live().pending.emplace(token, team);
    live().pending_floor = -1;
}

void tick(const ledger::Mem& m, bool dungeon, bool ground) {
    Live& l = live();
    if (ground) {  // (back in town: the run is over)
        l.guarded.clear();
        l.used = false, l.dungeon_seen = -1, l.floor = -1, l.owed = 0;
        l.invaders.clear();
        l.resume.reset();
    }
    const uint32_t d = dungeon ? m.r32(kDungeonPtr) : 0;
    const bool there = in_ram(d) && m.r8(d + kDungeonFloor);
    if (there) {
        const int id = int(m.r8(d + kDungeonId));
        if (l.dungeon_seen >= 0 && l.dungeon_seen != id) l.used = false;  // (another dungeon straight away: another run)
        l.dungeon_seen = id;
    }
    const int floor = there ? int(m.r8(d + kDungeonId) << 8 | m.r8(d + kDungeonFloor)) : -1;
    if (there && l.resume && floor == l.resume->floor_key) {  // (a quicksave's floor is up again)
        l.used = true, l.dungeon_seen = l.resume->dungeon, l.floor = floor;
        l.token = l.resume->token, l.team_name = l.resume->name, l.reward = l.resume->reward, l.invaders = l.resume->up;
        l.resume.reset();
        std::fprintf(stderr, "invasion: resumed (%zu)\n", l.invaders.size());
    }
    if (there && floor != l.floor) l.invaders.clear(), l.floor = floor;  // (left behind)
    if (!l.pending) return;
    if (!there || (l.pending_floor >= 0 && l.pending_floor != floor)) refuse("floor");
    else l.pending_floor = floor;
}

void leader_frame(NtrCpu* c) {
    Live& l = live();
    if (!l.pending && !l.owed) return;
    const uint32_t d = ntr_rd32(c, kDungeonPtr), leader = ntr_rd32(c, kLeaderPtr);
    if (!in_ram(d) || !in_ram(leader)) return;
    if (l.owed) give_reward(c, leader);
    if (!l.pending) return;
    const auto [token, text] = *l.pending;
    const std::optional<Team> team = parse(text);
    if (!team || !rom_knows(c, *team)) return refuse("bad team");
    if (!floor_allows(c, d)) return refuse("floor");
    if (!cleared_before(c, uint8_t(ntr_rd8(c, d + kDungeonId)))) return refuse("first clear");
    if (l.used) return refuse("used");
    const size_t n = team->members.size();
    if (free_enemy_slots(c, d) < n) return refuse("no room");
    const auto tiles = free_tiles(c, leader, n);
    if (tiles.size() < n) return refuse("no room");
    l.pending.reset();
    std::vector<Invader> placed;
    for (size_t i = 0; i < n; ++i)
        if (const auto v = place(c, team->members[i], tiles[i].first, tiles[i].second)) placed.push_back(*v);
    if (placed.empty()) return refuse("no room");
    l.used = true;
    l.invaders = placed, l.token = token, l.team_name = team->name, l.reward = l.pending_reward;
    l.floor = int(ntr_rd8(c, d + kDungeonId) << 8 | ntr_rd8(c, d + kDungeonFloor));
    std::fprintf(stderr, "invasion: team %s arrived (%zu)\n", token.c_str(), placed.size());
    l.events.push_back({Event::Spawned, token, 0, team->name});
    say(c, leader, "Team " + team->name + " has appeared!");
}

bool cleared(const ledger::Mem& m, uint8_t dungeon) { return m.r8(kConquestList + dungeon / 8) >> (dungeon % 8) & 1; }

bool is_invader(NtrCpu* c, uint32_t monster) { return invader(c, monster) != nullptr; }

void fainting(NtrCpu* c, uint32_t entity) {
    Live& l = live();
    const uint32_t m = monster_of(c, entity);
    if (l.invaders.empty() || !in_ram(m)) return;
    if (const Invader* v = listed(c, l.invaders, m)) {
        l.invaders.erase(l.invaders.begin() + (v - l.invaders.data()));
        if (!l.invaders.empty()) return;
        std::fprintf(stderr, "invasion: won\n");
        l.owed = l.reward;
        l.events.push_back({Event::Won, l.token, l.reward, l.team_name});
    } else if (ntr_rd8(c, m + kLeader)) {
        l.leader_fainting = entity;
    }
}

void fainted(NtrCpu* c, uint32_t entity) {
    Live& l = live();
    if (!l.leader_fainting || l.leader_fainting != entity) return;
    l.leader_fainting = 0;
    if (l.invaders.empty() || ntr_rd32(c, entity) == kEntityTypeMonster) return;  // (still there: revived)
    l.invaders.clear();
    std::fprintf(stderr, "invasion: lost\n");
    l.events.push_back({Event::Lost, l.token, 0, l.team_name});
}

std::vector<Event> take_events() { return std::exchange(live().events, {}); }

}  // namespace invasion

// What invaders may not do (hooks.txt). Their held item cannot be obtained: the reward is the prize (owner, 2026-12-03).
// The ways a monster's held item (monster +0x62) can leave it in play:
//   0x0230B058  ApplyDamage's drop block (a defeat): the item is dropped, or an ordinary enemy drop is rolled
//   0x0232CD80  DoMoveTakeaway (Thief, Covet): moved to the user
//   0x0232B158  DoMoveKnockOff: thrown to the floor
//   0x0232A7BC  DoMoveSwapItems (Trick, Switcheroo): exchanged
//   recruiting it (RecruitCheck): it would bring the item along
// (The other writers set up monsters, use items up, change flags or serve the team's own bag.) An invader that came
// without an item may come to hold one of the player's (a thrown item caught, Thief): that one is dropped as usual.
extern "C" int eos_invasion_drop(NtrCpu* c) {  // r7: the defeated monster
    const invasion::Invader* v = invasion::invader(c, c->r[7]);
    if (!v) return 0;
    const bool holds = ntr_rd8(c, c->r[7] + invasion::kHeldItem) & 1;
    if (holds && ntr_rd16(c, c->r[7] + invasion::kHeldItem + 4) != v->item) return 0;
    invasion::note("no drop");
    return 1;
}
extern "C" int eos_invasion_takeaway(NtrCpu* c) { return invasion::holds_on(c, c->r[7], "takeaway"); }  // r7: the target
extern "C" int eos_invasion_knock_off(NtrCpu* c) { return invasion::holds_on(c, c->r[6], "knock off"); }
extern "C" int eos_invasion_swap(NtrCpu* c) {  // r7: the user, r6: the target (its item must not come to the other either)
    return invasion::holds_on(c, c->r[7], "swap") || invasion::holds_on(c, c->r[6], "swap");
}
extern "C" int eos_invasion_evolve(NtrCpu* c) { return invasion::is_invader(c, c->r[6]); }  // r6: the victor
extern "C" int eos_test_recruit(NtrCpu* c);  // (coop_run.cpp: tests only)
extern "C" int eos_invasion_recruit(NtrCpu* c) {  // RecruitCheck(leader, target)
    if (eos_test_recruit(c)) return 1;
    if (!invasion::is_invader(c, invasion::monster_of(c, c->r[1]))) return 0;
    invasion::note("no recruit");
    c->r[0] = 0;
    return 1;
}
