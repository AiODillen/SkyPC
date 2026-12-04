// See bounty.hpp. Europe. The job lists are the game's own (struct mission, 32 bytes each); the facts are in
// docs/superpowers/specs/2026-12-04-bounty-spike-results.md.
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

constexpr uint32_t kJobsPtr = 0x020B13BC, kAccepted = 0x100, kBoard = 0x200, kSlots = 8, kJobSize = 32;
constexpr uint32_t kCheckMonsterForMissionType = 0x0205D384;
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
    return j;
}
std::array<Job, kSlots> read_jobs(NtrCpu* c, uint32_t base) {
    std::array<Job, kSlots> out;
    for (uint32_t i = 0; i < kSlots; ++i) out[i] = read_job(c, base + i * kJobSize);
    return out;
}

// The first of the leader's species the game's own job check takes as an outlaw (0: none).
uint16_t job_species(NtrCpu* c, uint16_t species, uint16_t client) {
    const uint32_t sp = c->r[13];
    c->r[13] = sp - 64;
    const uint32_t subtype = c->r[13] + 8;
    ntr_wr32(c, subtype, 0);
    uint16_t found = 0;
    for (const uint16_t id : species_candidates(species))
        if (id != client && (gcall(c, kCheckMonsterForMissionType, kTypeArrest, subtype, id, 0) & 0xff)) {
            found = id;
            break;
        }
    c->r[13] = sp;
    return found;
}

void refuse(const char* why) {
    std::fprintf(stderr, "bounty: ignored (%s)\n", why);
    live().pending.reset();
}

// The pending team onto a job of the board.
void attach_team(NtrCpu* c, uint32_t jobs) {
    Live& l = live();
    const Request r = *l.pending;
    if (cfie::coop) return refuse("co-op");
    if (l.state.made_today) return refuse("today");
    const auto team = invasion::parse(r.team);
    if (!team || !invasion::rom_knows(c, *team)) return refuse("bad team");
    auto board = read_jobs(c, jobs + kBoard);
    const ledger::Mem mem{[c](uint32_t a) { return ntr_rd8(c, a); }, [c](uint32_t a) { return ntr_rd16(c, a); },
                          [c](uint32_t a) { return ntr_rd32(c, a); }};
    static const bool trace = std::getenv("EOS_BOUNTY_TRACE") != nullptr;
    for (const Job& j : board)
        if (trace)
            std::fprintf(stderr, "bounty: board status %u type %u subtype %u dungeon %u floor %u client %u target %u cleared %d\n", j.status,
                         j.type, j.subtype, j.dungeon, j.floor, j.client, j.target, int(invasion::cleared(mem, j.dungeon)));
    for (Job& j : board)  // (a job that has a team keeps it)
        for (const Bounty& b : l.state.list)
            if (j.same(b.job)) j.status = 0;
    const auto slot = choose(board, [&](uint8_t dungeon) { return invasion::cleared(mem, dungeon); });
    if (!slot) return refuse("no job");
    if (l.state.list.size() >= kMaxBounties) return refuse("full");
    const uint16_t species = job_species(c, team->members.front().species, board[*slot].client);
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
    l.ready = l.store.ready();
    if (const auto text = l.store.find(ledger::save_hash(save))) {
        if (const auto s = parse(*text)) l.state = *s;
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
    if (!l.pending && l.state.list.empty()) return;
    const uint32_t jobs = ntr_rd32(c, kJobsPtr);
    if (!in_ram(jobs)) return;
    if (l.passes >= kSettledPasses) {
        const size_t before = l.state.list.size();
        prune(l.state, read_jobs(c, jobs + kBoard), read_jobs(c, jobs + kAccepted));
        if (l.state.list.size() != before) std::fprintf(stderr, "bounty: forgot %zu\n", before - l.state.list.size());
    }
    if (l.pending) attach_team(c, jobs);
}

const State& state() { return live().state; }
void set_ready(std::vector<std::string> ready) { live().ready = std::move(ready); }
const std::vector<std::string>& ready() { return live().ready; }

}  // namespace bounty

extern "C" void eos_bounty_new_day(NtrCpu*) { bounty::live().state.made_today = false; }  // GenerateDailyMissions
