// See bounty.hpp. Europe. The job lists are the game's own (struct mission, 32 bytes each); the facts are in
// docs/superpowers/specs/2026-12-04-bounty-spike-results.md.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "bounty.hpp"
#include "bounty_store.hpp"
#include "coop.hpp"
#include "invasion.hpp"
#include "invasion_model.hpp"
#include "item_ledger_store.hpp"  // ledger::save_hash
#include "ntr/recomp.h"

namespace bounty {
namespace {

constexpr uint32_t kJobsPtr = 0x020B13BC, kAccepted = 0x100, kBoard = 0x200, kCafe = 0x300, kSlots = 8, kJobSize = 32;
constexpr uint32_t kCheckMonsterForMissionType = 0x0205D384;
constexpr uint32_t kDungeonPtr = 0x02354138, kLeaderPtr = 0x0235415C, kEnemyEntities = 0x12B38, kEnemySlots = 16;
constexpr uint32_t kDungeonId = 0x748, kDungeonFloor = 0x749, kDestinationFloor = 0x760, kDestinationSpecies = 0x76E;
constexpr uint32_t kOrdinaryVisit = 0x798, kEntityMonster = 0xB4, kSpecies = 0x02, kBehaviour = 0xBC;
constexpr uint8_t kBehaviourOutlaw = 1;
constexpr uint32_t kNotTeamMember = 0x06, kLeader = 0x07, kUniqueId = 0xB0, kPendingCompletion = 0x01;
constexpr uint32_t kClearMissionData = 0x0205FD34, kCloseUpJobs = 0x0205E808;
constexpr uint32_t kAddMissionToJobList = 0x0205F434, kHandleFaint = 0x022F8938;
constexpr int kResumeTurns = 5;  // frames of the leader's turn before a resumed floor is taken as up
// The town counts as playing (its job lists are the save's) after this many passes of the ground loop.
constexpr int kSettledPasses = 300;

struct Request {
    std::string token, team;
    uint16_t item = 0;
};
struct Live {
    State state;
    std::vector<std::string> ready;
    std::optional<Request> pending;
    int passes = 0;
    std::vector<invasion::Event> events;
    bool resumed = false;  // the loaded save's run, until its floor is up again
    bool test_started_resumed = false;  // (testing) the run came from a save
    int resume_turns = 0;
    uint32_t leader_fainting = 0;
    uint32_t leader = 0;  // the leader's entity, as last seen at its turn (the game's pointer is empty outside it)
    // A beaten team: paid when its last member has fainted.
    uint16_t owed = 0;
    std::string owed_token, owed_name;
    // The file beside the save.
    std::filesystem::path file;
    Store store;
    bool read_only = true;
    std::optional<std::string> at_write;  // the state when the game last wrote its save
    std::vector<std::string> ready_at_write;
};
Live& live() {
    static Live l;
    return l;
}

bool in_ram(uint32_t a) { return a >= 0x02000000 && a < 0x02400000; }

uint32_t gcall(NtrCpu* c, uint32_t fn, uint32_t a0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0) {
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    c->r[0] = a0, c->r[1] = a1, c->r[2] = a2, c->r[3] = a3;
    ntr_call(c, fn);
    const uint32_t ret = c->r[0];
    std::memcpy(c->r, saved, sizeof saved);
    return ret;
}

Job read_job(NtrCpu* c, uint32_t at) {
    Job j;
    j.status = uint8_t(ntr_rd8(c, at)), j.type = uint8_t(ntr_rd8(c, at + 1)), j.subtype = uint8_t(ntr_rd8(c, at + 2));
    j.dungeon = uint8_t(ntr_rd8(c, at + 4)), j.floor = uint8_t(ntr_rd8(c, at + 5));
    j.description = int32_t(ntr_rd32(c, at + 8));
    j.client = uint16_t(ntr_rd16(c, at + 0xE)), j.target = uint16_t(ntr_rd16(c, at + 0x10));
    j.backup = uint16_t(ntr_rd16(c, at + 0x12));
    return j;
}
std::array<Job, kSlots> read_jobs(NtrCpu* c, uint32_t base) {
    std::array<Job, kSlots> out;
    for (uint32_t i = 0; i < kSlots; ++i) out[i] = read_job(c, base + i * kJobSize);
    return out;
}

// The first form of a member's species the game's own job check takes for this type of job (0: none).
uint16_t job_species(NtrCpu* c, uint8_t type, uint16_t species, uint16_t client) {
    const uint32_t sp = c->r[13];
    c->r[13] = sp - 64;
    const uint32_t subtype = c->r[13] + 8;
    ntr_wr32(c, subtype, 0);
    uint16_t found = 0;
    for (const uint16_t id : species_candidates(species))
        if (id != client && (gcall(c, kCheckMonsterForMissionType, type, subtype, id, 0) & 0xff)) {
            found = id;
            break;
        }
    c->r[13] = sp;
    return found;
}

bool tracing() {
    static const bool on = std::getenv("EOS_BOUNTY_TRACE") != nullptr;
    return on;
}

void refuse(const char* why) {
    std::fprintf(stderr, "bounty: ignored (%s)\n", why);
    live().pending.reset();
}

// The pending team into the places of the cafe's letter, if it is a normal challenge without a team and the team can
// fill all three.
bool attach_letter(NtrCpu* c, uint32_t jobs, const invasion::Team& team) {
    Live& l = live();
    const uint32_t at = jobs + kCafe;
    const Job letter = read_job(c, at);
    if (!open_letter(letter) || team.members.size() < 3 || l.state.list.size() >= kMaxBounties) return false;
    for (const Bounty& b : l.state.list)
        if (letter.same(b.job)) return false;
    std::array<uint16_t, 3> species{};
    for (size_t i = 0; i < species.size(); ++i)
        if (!(species[i] = job_species(c, kTypeChallenge, team.members[i].species, 0))) return false;
    for (uint32_t i = 0; i < species.size(); ++i) ntr_wr16(c, at + 0xE + 2 * i, species[i]);
    Job job = read_job(c, at);
    job.status = 0, job.subtype = 0;
    Bounty b{job, l.pending->token, l.pending->item, false, l.pending->team};
    b.original = {letter.client, letter.target, letter.backup};
    l.state.list.push_back(b);
    std::fprintf(stderr, "bounty: letter (dungeon %u floor %u, challengers %u %u %u) is team %s\n", unsigned(job.dungeon),
                 unsigned(job.floor), unsigned(species[0]), unsigned(species[1]), unsigned(species[2]), b.token.c_str());
    l.pending.reset();
    // Testing (no test save has the cafe open): what accepting the letter there does.
    static const bool take = std::getenv("EOS_TEST_BOUNTY_TAKE") != nullptr;
    if (take) gcall(c, kAddMissionToJobList, at), gcall(c, kClearMissionData, at);
    return true;
}

// The pending team onto the cafe's letter, or onto a job of the board.
void attach_team(NtrCpu* c, uint32_t jobs) {
    Live& l = live();
    const Request r = *l.pending;
    if (cfie::coop) return refuse("co-op");
    const auto team = invasion::parse(r.team);
    if (!team || !invasion::rom_knows(c, *team)) return refuse("bad team");
    if (attach_letter(c, jobs, *team)) return;
    if (l.state.made_today) return refuse("today");
    auto board = read_jobs(c, jobs + kBoard);
    const ledger::Mem mem{[c](uint32_t a) { return ntr_rd8(c, a); }, [c](uint32_t a) { return ntr_rd16(c, a); },
                          [c](uint32_t a) { return ntr_rd32(c, a); }};
    for (const Job& j : board)
        if (tracing())
            std::fprintf(stderr, "bounty: board status %u type %u subtype %u dungeon %u floor %u client %u target %u cleared %d\n", j.status,
                         j.type, j.subtype, j.dungeon, j.floor, j.client, j.target, int(invasion::cleared(mem, j.dungeon)));
    for (Job& j : board)  // (a job that has a team keeps it)
        for (const Bounty& b : l.state.list)
            if (j.same(b.job)) j.status = 0;
    const auto slot = choose(board, [&](uint8_t dungeon) { return invasion::cleared(mem, dungeon); });
    if (!slot) return refuse("no job");
    if (l.state.list.size() >= kMaxBounties) return refuse("full");
    const uint16_t species = job_species(c, kTypeArrest, team->members.front().species, board[*slot].client);
    if (!species) return refuse("species");
    const uint32_t at = jobs + kBoard + uint32_t(*slot) * kJobSize;
    ntr_wr16(c, at + 0x10, species);
    Job job = read_job(c, at);
    job.status = 0, job.subtype = 0;
    l.state.list.push_back({job, r.token, r.item, false, r.team});
    l.state.made_today = true;
    l.pending.reset();
    std::fprintf(stderr, "bounty: job %zu (dungeon %u floor %u, outlaw %u) is team %s\n", *slot, unsigned(job.dungeon),
                 unsigned(job.floor), unsigned(species), r.token.c_str());
}


uint32_t monster_of(NtrCpu* c, uint32_t entity) {
    return in_ram(entity) && ntr_rd32(c, entity) == 1 ? ntr_rd32(c, entity + kEntityMonster) : 0;
}

uint16_t floor_of(NtrCpu* c, uint32_t d) { return uint16_t(ntr_rd8(c, d + kDungeonId) << 8 | ntr_rd8(c, d + kDungeonFloor)); }

// The bounty whose accepted job is for this floor, on an ordinary visit.
Bounty* floor_bounty(NtrCpu* c, uint32_t d) {
    const uint32_t jobs = ntr_rd32(c, kJobsPtr);
    if (!in_ram(jobs) || ntr_rd8(c, d + kOrdinaryVisit) != 1) return nullptr;
    const uint8_t dungeon = uint8_t(ntr_rd8(c, d + kDungeonId)), floor = uint8_t(ntr_rd8(c, d + kDungeonFloor));
    for (const Job& j : read_jobs(c, jobs + kAccepted))
        if (j.status == kStatusAccepted && j.dungeon == dungeon && j.floor == floor)
            for (Bounty& b : live().state.list)
                if (b.job.same(j) && ntr_rd16(c, d + kDestinationSpecies) == (b.job.type == kTypeChallenge ? b.job.client : b.job.target))
                    return &b;
    return nullptr;
}

// Testing: the requested team (three or more) as an accepted normal challenge for a floor ahead, as the cafe's letter
// would become (the letter's own species {58, 57, 83} are the originals).
void testing_challenge(NtrCpu* c, uint32_t d, uint32_t jobs, const invasion::Team& team, int dungeon, int floor) {
    Live& l = live();
    if (team.members.size() < 3) return refuse("too small");
    std::array<uint16_t, 3> species{};
    for (size_t i = 0; i < species.size(); ++i)
        if (!(species[i] = job_species(c, kTypeChallenge, team.members[i].species, 0))) return refuse("species");
    const uint32_t at = jobs + kAccepted;
    for (uint32_t i = 0; i < kJobSize; ++i) ntr_wr8(c, at + i, 0);
    ntr_wr8(c, at, kStatusAccepted), ntr_wr8(c, at + 1, kTypeChallenge), ntr_wr8(c, at + 0xC, 0x96);
    ntr_wr8(c, at + 4, uint8_t(dungeon)), ntr_wr8(c, at + 5, uint8_t(floor));
    ntr_wr32(c, at + 8, 0x008d330b);
    for (uint32_t i = 0; i < 3; ++i) ntr_wr16(c, at + 0xE + 2 * i, species[i]);
    ntr_wr8(c, d + kOrdinaryVisit, 1);
    Job job = read_job(c, at);
    job.status = 0;
    Bounty b{job, l.pending->token, l.pending->item, false, l.pending->team};
    b.original = {58, 57, 83};
    l.state.list.push_back(b);
    l.pending.reset();
    std::fprintf(stderr, "bounty: challenge accepted for testing (dungeon %d floor %d, challengers %u %u %u)\n", dungeon, floor,
                 unsigned(species[0]), unsigned(species[1]), unsigned(species[2]));
}

// Testing (a save already in a dungeon has no board): the requested team as an accepted arrest job for a floor ahead.
void testing_job(NtrCpu* c, uint32_t d) {
    static const char* const spec = std::getenv("EOS_TEST_BOUNTY_JOB");
    Live& l = live();
    int dungeon = 0, floor = 0;
    if (!spec || !l.pending || !l.state.list.empty() || std::sscanf(spec, "%d:%d", &dungeon, &floor) != 2) return;
    const uint32_t jobs = ntr_rd32(c, kJobsPtr);
    const auto team = invasion::parse(l.pending->team);
    if (!in_ram(jobs) || !team || ntr_rd8(c, d + kDungeonFloor) >= floor) return;
    if (std::strstr(spec, ":challenge")) return testing_challenge(c, d, jobs, *team, dungeon, floor);
    constexpr uint16_t kClient = 81;  // Magnemite
    const uint16_t species = job_species(c, kTypeArrest, team->members.front().species, kClient);
    if (!species) return refuse("species");
    static const char* const other = std::getenv("EOS_TEST_BOUNTY_OTHER");  // (an ordinary job before it: species)
    const auto write = [&](uint32_t at, uint16_t target, uint32_t description) {
    for (uint32_t i = 0; i < kJobSize; ++i) ntr_wr8(c, at + i, 0);
    ntr_wr8(c, at, kStatusAccepted), ntr_wr8(c, at + 1, kTypeArrest);
    ntr_wr8(c, at + 4, uint8_t(dungeon)), ntr_wr8(c, at + 5, uint8_t(floor));
    ntr_wr32(c, at + 8, description);
    ntr_wr16(c, at + 0xE, kClient), ntr_wr16(c, at + 0x10, target);
    };
    const uint32_t at = jobs + kAccepted + (other ? kJobSize : 0);
    if (other) write(jobs + kAccepted, uint16_t(std::atoi(other)), 12346);
    write(at, species, 12345);
    ntr_wr8(c, d + kOrdinaryVisit, 1);  // (the test save is a story visit, where jobs do not count)
    Job job = read_job(c, at);
    job.status = 0;
    l.state.list.push_back({job, l.pending->token, l.pending->item, false, l.pending->team});
    l.pending.reset();
    std::fprintf(stderr, "bounty: job accepted for testing (dungeon %d floor %d, outlaw %u)\n", dungeon, floor, unsigned(species));
}

// As many of the waiting followers (the team's last members) as the floor has room for.
void place_waiting(NtrCpu* c, uint32_t d, uint32_t leader, const invasion::Team& team, Run& run) {
    if (!run.waiting) return;
    const size_t want = std::min<size_t>(run.waiting, invasion::free_enemy_slots(c, d));
    if (!want) return;
    for (const auto& [x, y] : invasion::free_tiles(c, leader, want)) {
        const invasion::Member& m = team.members[team.members.size() - run.waiting];
        --run.waiting;
        if (const auto v = invasion::place(c, m, x, y)) run.up.push_back(*v);
    }
}

// A challenge: the room's three native monsters (one for each written species, none twice) become the team's first three
// members; the others wait. A member whose real form differs from the written one appears as the written form.
void arrive_challenge(NtrCpu* c, uint32_t d, uint32_t leader, Bounty& b, const invasion::Team& team, uint16_t floor_key) {
    Live& l = live();
    const std::array<uint16_t, 3> written{b.job.client, b.job.target, b.job.backup};
    std::array<uint32_t, 3> found{};
    for (size_t k = 0; k < written.size(); ++k)
        for (uint32_t i = 0; i < kEnemySlots && !found[k]; ++i) {
            const uint32_t m = monster_of(c, ntr_rd32(c, d + kEnemyEntities + 4 * i));
            if (!in_ram(m) || ntr_rd16(c, m + kSpecies) != written[k] || std::find(found.begin(), found.end(), m) != found.end()) continue;
            found[k] = m;
        }
    if (std::find(found.begin(), found.end(), 0u) != found.end()) return;  // (not all there yet)
    Run run{floor_key, false, b.token, {}, uint8_t(team.members.size() - 3)};
    std::string seen;
    for (size_t k = 0; k < found.size(); ++k) {
        invasion::Member member = team.members[k];
        member.species = uint16_t(ntr_rd16(c, found[k] + kSpecies));  // (what the game spawned)
        run.up.push_back(invasion::dress(c, found[k], member));
        seen += (k ? " " : "") + std::to_string(member.species);
    }
    std::fprintf(stderr, "bounty: challengers dressed (%s)\n", seen.c_str());
    place_waiting(c, d, leader, team, run);
    std::fprintf(stderr, "bounty: team %s arrived (%zu)\n", b.token.c_str(), run.up.size());
    b.attempted = true;
    l.state.run = std::move(run);
    l.events.push_back({invasion::Event::Spawned, b.token, 0, team.name});
    invasion::say(c, leader, "Team " + team.name + " challenges you!");
}

// The floor's outlaw becomes the team's leader and the others join it.
void arrive(NtrCpu* c, uint32_t d, uint32_t leader, Bounty& b, uint16_t floor_key) {
    Live& l = live();
    const auto team = invasion::parse(b.team);
    if (!team || !invasion::rom_knows(c, *team)) return;
    if (b.job.type == kTypeChallenge) return arrive_challenge(c, d, leader, b, *team, floor_key);
    const uint16_t wanted = uint16_t(ntr_rd16(c, d + kDestinationSpecies)), real = team->members.front().species;
    uint32_t outlaw = 0;
    for (uint32_t i = 0; i < kEnemySlots && !outlaw; ++i) {
        const uint32_t m = monster_of(c, ntr_rd32(c, d + kEnemyEntities + 4 * i));
        if (!in_ram(m) || ntr_rd8(c, m + kBehaviour) != kBehaviourOutlaw) continue;
        if (const uint16_t s = uint16_t(ntr_rd16(c, m + kSpecies)); s == wanted || s == real) outlaw = m;
    }
    if (tracing()) {
        static uint32_t said = 0;
        if (said != d + floor_key)
            for (uint32_t i = 0; (said = d + floor_key) && i < kEnemySlots; ++i)
                if (const uint32_t m = monster_of(c, ntr_rd32(c, d + kEnemyEntities + 4 * i)); in_ram(m))
                    std::fprintf(stderr, "bounty: enemy %u species %u behaviour %u (destination %u, leader %u)\n", unsigned(i),
                                 unsigned(ntr_rd16(c, m + kSpecies)), unsigned(ntr_rd8(c, m + kBehaviour)), unsigned(wanted), unsigned(real));
    }
    if (!outlaw) return;
    invasion::Member boss = team->members.front();
    boss.species = uint16_t(ntr_rd16(c, outlaw + kSpecies));  // (what the game spawned)
    Run run{floor_key, false, b.token, {invasion::dress(c, outlaw, boss)}, uint8_t(team->members.size() - 1)};
    std::fprintf(stderr, "bounty: outlaw dressed (%u, level %u, hp %u, item %u)\n", unsigned(boss.species), unsigned(boss.level),
                 unsigned(boss.hp), unsigned(boss.item));
    place_waiting(c, d, leader, *team, run);
    std::fprintf(stderr, "bounty: team %s arrived (%zu)\n", b.token.c_str(), run.up.size());
    b.attempted = true;
    l.state.run = std::move(run);
    l.events.push_back({invasion::Event::Spawned, b.token, 0, team->name});
    invasion::say(c, leader, "Wanted team " + team->name + " is here!");
}

// Testing (to save the fight's run time): EOS_TEST_BOUNTY_BEATEN=n faints the first n of a team the moment it has
// arrived; EOS_TEST_BOUNTY_FINISH=1 faints every one still up once a resumed floor is up again. The game's own HandleFaint.
void testing_faint(NtrCpu* c, uint32_t d, uint32_t leader) {
    Live& l = live();
    static const char* const beaten = std::getenv("EOS_TEST_BOUNTY_BEATEN");
    static const bool finish = std::getenv("EOS_TEST_BOUNTY_FINISH") != nullptr;
    static bool done = false;
    if (done || !l.state.run || l.resumed || l.state.run->floor_key != floor_of(c, d)) return;
    const Run& run = *l.state.run;
    std::vector<uint32_t> victims;
    const size_t total = run.up.size() + run.waiting;
    const bool fresh = run.up.size() >= 3 && run.up.size() == total && !l.test_started_resumed;
    const size_t n = fresh && beaten ? std::min<size_t>(std::atoi(beaten), run.up.size()) : l.test_started_resumed && finish ? run.up.size() : 0;
    if (!n) return;
    for (size_t i = 0; i < n; ++i)
        for (uint32_t s = 0; s < kEnemySlots; ++s) {
            const uint32_t e = ntr_rd32(c, d + kEnemyEntities + 4 * s), m = monster_of(c, e);
            if (in_ram(m) && ntr_rd32(c, m + kUniqueId) == run.up[i].id) victims.push_back(e);
        }
    done = true;
    std::fprintf(stderr, "bounty: testing faints %zu\n", victims.size());
    for (const uint32_t e : victims) gcall(c, kHandleFaint, e, 1, leader);
}

// Tracing: once per floor with a bounty job, every enemy and the destination words.
void trace_room(NtrCpu* c, uint32_t d, uint16_t floor_key) {
    static uint32_t said = 0;
    const uint32_t jobs = ntr_rd32(c, kJobsPtr);
    if (said == d + floor_key || !in_ram(jobs) || ntr_rd8(c, d + kOrdinaryVisit) != 1) return;
    bool mine = false;
    for (const Job& j : read_jobs(c, jobs + kAccepted))
        for (const Bounty& b : live().state.list) mine |= j.status == kStatusAccepted && b.job.same(j) && j.dungeon * 256 + j.floor == floor_key;
    if (!mine) return;
    said = d + floor_key;
    std::string words;
    char hex[4];
    for (uint32_t i = 0; i < 0x20; ++i) std::snprintf(hex, sizeof hex, "%02x", unsigned(ntr_rd8(c, d + kDestinationFloor + i))), words += hex;
    std::fprintf(stderr, "bounty: room destination %s\n", words.c_str());
    for (uint32_t i = 0; i < kEnemySlots; ++i)
        if (const uint32_t m = monster_of(c, ntr_rd32(c, d + kEnemyEntities + 4 * i)); in_ram(m))
            std::fprintf(stderr, "bounty: room enemy %u species %u behaviour %u id %u\n", unsigned(i), unsigned(ntr_rd16(c, m + kSpecies)),
                         unsigned(ntr_rd8(c, m + kBehaviour)), unsigned(ntr_rd32(c, m + kUniqueId)));
}

}  // namespace

void request(const std::string& token, uint16_t item, const std::string& team) { live().pending = Request{token, team, item}; }

void attach(const std::filesystem::path& save_path, std::span<const uint8_t> save, bool read_only) {
    Live& l = live();
    std::filesystem::path file = save_path;
    file += ".bounty";
    if (save_path.empty()) read_only = true;
    if (file != l.file) {
        l.file = file;
        l.store = {};
        if (!save_path.empty() && !l.store.load(file))
            std::fprintf(stderr, "bounty: %s could not be read; kept as %s.bad\n", file.string().c_str(), file.string().c_str());
    }
    l.read_only = read_only;
    l.at_write.reset(), l.pending.reset();
    l.passes = 0;
    l.state = {};
    l.test_started_resumed = false;
    l.resumed = false, l.resume_turns = 0, l.leader_fainting = 0, l.leader = 0, l.owed = 0;
    l.ready = l.store.ready();
    if (const auto text = l.store.find(ledger::save_hash(save))) {
        if (const auto s = parse(*text)) l.state = *s;
        l.resumed = l.state.run.has_value();
        l.test_started_resumed = l.resumed;
        if (!l.state.list.empty()) std::fprintf(stderr, "bounty: restored (%zu)\n", l.state.list.size());
    }
}

void on_save() {
    Live& l = live();
    l.at_write = encode(l.state);
    l.ready_at_write = l.ready;
}

void flushed(std::span<const uint8_t> save) {
    Live& l = live();
    if (!l.at_write) return;
    std::error_code ec;
    // (a player who never saw a bounty gets no file)
    if (*l.at_write != encode(State{}) || !l.ready_at_write.empty() || std::filesystem::exists(l.file, ec)) {
        l.store.commit(ledger::save_hash(save), *l.at_write, l.ready_at_write);
        if (!l.read_only && !l.store.write(l.file)) std::fprintf(stderr, "bounty: cannot write %s\n", l.file.string().c_str());
    }
    l.at_write.reset();
}

void ground_frame(NtrCpu* c) {
    Live& l = live();
    if (l.passes < kSettledPasses) ++l.passes;
    if (!l.pending && l.state.list.empty() && !l.state.run) return;
    const uint32_t jobs = ntr_rd32(c, kJobsPtr);
    if (!in_ram(jobs)) return;
    // The town is playing and no quicksave waits to be resumed (a start passes through here too): a run is over.
    if (l.passes >= kSettledPasses && !l.resumed) {
        l.state.run.reset();
        const auto slots = failed(l.state, read_jobs(c, jobs + kAccepted));
        for (const size_t slot : slots) {
            gcall(c, kClearMissionData, jobs + kAccepted + uint32_t(slot) * kJobSize);
            std::fprintf(stderr, "bounty: job removed (slot %zu)\n", slot);
        }
        if (!slots.empty()) gcall(c, kCloseUpJobs, kSlots, jobs + kAccepted);
        const size_t before = l.state.list.size();
        const auto board = read_jobs(c, jobs + kBoard);
        std::vector<Job> offered(board.begin(), board.end());
        offered.push_back(read_job(c, jobs + kCafe));
        prune(l.state, offered, read_jobs(c, jobs + kAccepted));
        if (l.state.list.size() != before && slots.empty()) std::fprintf(stderr, "bounty: forgot %zu\n", before - l.state.list.size());
    }
    if (l.pending) attach_team(c, jobs);
}

void leader_frame(NtrCpu* c) {
    Live& l = live();
    if (!l.pending && l.state.list.empty() && !l.state.run) return;
    const uint32_t d = ntr_rd32(c, kDungeonPtr), leader = ntr_rd32(c, kLeaderPtr);
    if (!in_ram(d) || !in_ram(leader) || cfie::coop) return;
    l.leader = leader;
    testing_job(c, d);
    const uint16_t floor_key = floor_of(c, d);
    if (l.resumed && l.state.run) {  // (a quicksave, resumed on the team's floor or on another)
        const bool here = l.state.run->floor_key == floor_key;
        invasion::also_guard(here ? l.state.run->up : std::vector<invasion::Invader>{});
        if (++l.resume_turns < kResumeTurns) return;
        l.resumed = false;
        if (!here) std::fprintf(stderr, "bounty: resumed elsewhere\n");
        else {
            if (l.state.run->pending) ntr_wr8(c, d + kPendingCompletion, 1);  // (a quicksave does not keep it)
            std::fprintf(stderr, "bounty: resumed (%zu)\n", l.state.run->up.size());
        }
    }
    if (l.state.run && l.state.run->floor_key == floor_key) {
        Run& run = *l.state.run;
        invasion::also_guard(run.up);
        for (const Bounty& b : l.state.list)
            if (b.token == run.token)
                if (const auto team = invasion::parse(b.team)) place_waiting(c, d, leader, *team, run);
        run.pending = ntr_rd8(c, d + kPendingCompletion) != 0;
        invasion::also_guard(run.up);
        testing_faint(c, d, leader);
        return;
    }
    if (tracing()) trace_room(c, d, floor_key);
    if (Bounty* b = floor_bounty(c, d)) arrive(c, d, leader, *b, floor_key);
    if (l.state.run && l.state.run->floor_key == floor_key) invasion::also_guard(l.state.run->up);
    else invasion::also_guard({});
    testing_faint(c, d, leader);
}

void fainting(NtrCpu* c, uint32_t entity) {
    Live& l = live();
    const uint32_t d = ntr_rd32(c, kDungeonPtr), m = monster_of(c, entity);
    if (!l.state.run || !in_ram(d) || !in_ram(m)) return;
    if (!ntr_rd8(c, m + kNotTeamMember)) {  // (the attempt is lost wherever the leader falls)
        if (ntr_rd8(c, m + kLeader)) l.leader_fainting = entity;
        return;
    }
    if (l.state.run->floor_key != floor_of(c, d)) return;
    Run& run = *l.state.run;
    const uint32_t id = ntr_rd32(c, m + kUniqueId);
    if (!std::erase_if(run.up, [&](const invasion::Invader& v) { return v.id == id; })) return;
    if (!run.up.empty() || run.waiting) {
        std::fprintf(stderr, "bounty: beaten (%zu left)\n", run.up.size() + run.waiting);
        return;
    }
    // Every one: the job is the game's from here (its completion, its reward).
    const std::string token = run.token;
    for (const Bounty& b : l.state.list)
        if (b.token == token) {
            const auto team = invasion::parse(b.team);
            l.owed = b.item, l.owed_token = token, l.owed_name = team ? team->name : "";
        }
    std::erase_if(l.state.list, [&](const Bounty& b) { return b.token == token; });
    l.state.run.reset();
    std::fprintf(stderr, "bounty: won\n");
    l.events.push_back({invasion::Event::Won, token, l.owed, l.owed_name});
}

void fainted(NtrCpu* c, uint32_t entity) {
    Live& l = live();
    // (at once: the game offers to leave before the leader's next turn)
    if (l.owed) {
        if (const uint32_t m = monster_of(c, l.leader); in_ram(m) && ntr_rd8(c, m + kLeader)) {
            invasion::Event e = invasion::pay(c, l.leader, std::exchange(l.owed, 0), "bounty " + l.owed_token);
            if (e.item) e.token = l.owed_token, e.team_name = l.owed_name, l.events.push_back(e);
        }
    }
    if (!l.leader_fainting || l.leader_fainting != entity) return;
    l.leader_fainting = 0;
    if (!l.state.run || ntr_rd32(c, entity) == 1) return;  // (still there: revived)
    const std::string token = l.state.run->token;
    l.state.run.reset();  // (the job stays marked as tried: gone back in town)
    std::fprintf(stderr, "bounty: lost\n");
    l.events.push_back({invasion::Event::Lost, token});
}

std::vector<invasion::Event> take_events() { return std::exchange(live().events, {}); }

const State& state() { return live().state; }
void set_ready(std::vector<std::string> ready) { live().ready = std::move(ready); }
const std::vector<std::string>& ready() { return live().ready; }

}  // namespace bounty

extern "C" void eos_bounty_new_day(NtrCpu*) { bounty::live().state.made_today = false; }  // GenerateDailyMissions

// MissionTargetEnemyIsDefeated: not while anyone of the team is up (or still to come).
extern "C" int eos_bounty_defeated(NtrCpu* c) {
    const auto& run = bounty::live().state.run;
    const uint32_t d = ntr_rd32(c, bounty::kDungeonPtr);
    if (!run || !bounty::in_ram(d) || (run->up.empty() && !run->waiting)) return 0;
    if (run->floor_key != bounty::floor_of(c, d)) return 0;
    c->r[0] = 0;
    return 1;
}

// ValidateNormalChallengeMission(template, mission): the game picks a letter's title and text by its three species, so a
// letter carrying a team shows the game its own species while the template is matched.
namespace bounty {
namespace {
uint32_t lettered = 0;  // the mission showing its original species
std::array<uint16_t, 3> written{};
}  // namespace
}  // namespace bounty

extern "C" void eos_bounty_letter_before(NtrCpu* c) {
    using namespace bounty;
    lettered = 0;
    const uint32_t at = c->r[1];
    if (!in_ram(at) || live().state.list.empty()) return;
    const Job j = read_job(c, at);
    if (j.type != kTypeChallenge) return;
    for (const Bounty& b : live().state.list)
        if (b.job.same(j)) {
            lettered = at, written = {j.client, j.target, j.backup};
            for (uint32_t i = 0; i < 3; ++i) ntr_wr16(c, at + 0xE + 2 * i, b.original[i]);
            return;
        }
}

extern "C" void eos_bounty_letter_after(NtrCpu* c, const uint32_t*) {
    using namespace bounty;
    if (!lettered) return;
    for (uint32_t i = 0; i < 3; ++i) ntr_wr16(c, lettered + 0xE + 2 * i, written[i]);
    lettered = 0;
}

// GetOutlawSpawnData(out): a leader of a form the job could not name spawns as itself.
extern "C" void eos_bounty_outlaw(NtrCpu* c, const uint32_t* entry) {
    const uint32_t d = ntr_rd32(c, bounty::kDungeonPtr), out = entry[0];
    if (!bounty::in_ram(d)) return;  // (`out` is on the stack)
    const bounty::Bounty* b = bounty::floor_bounty(c, d);
    if (bounty::tracing())
        std::fprintf(stderr, "bounty: outlaw spawn data %u floor %u visit %u job %s\n", unsigned(ntr_rd16(c, out)),
                     unsigned(ntr_rd8(c, d + bounty::kDungeonFloor)), unsigned(ntr_rd8(c, d + bounty::kOrdinaryVisit)), b ? "yes" : "no");
    if (!b || ntr_rd16(c, out) != b->job.target) return;
    const auto team = invasion::parse(b->team);
    if (!team || team->members.front().species == b->job.target || !invasion::rom_knows(c, *team)) return;
    const uint16_t real = team->members.front().species;
    invasion::load_sprites(c, real);
    ntr_wr16(c, out, real);
    std::fprintf(stderr, "bounty: outlaw spawns as %u\n", unsigned(real));
}
