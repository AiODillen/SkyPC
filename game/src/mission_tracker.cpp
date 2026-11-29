#include "mission_tracker.hpp"

#include <cstdlib>
#include <cstring>

#include "ntr/runtime.hpp"

namespace eos::mission_tracker {
namespace {
// EU addresses (pmdsky-debug; checked on the Drenched Bluff save, 2026-11-29).
constexpr uint32_t kDungeonPtr = 0x02354138;        // DUNGEON_PTR (overlay 29)
constexpr uint32_t kMissionListPtr = 0x020B13BC;    // MISSION_LIST_PTR: GetAcceptedMission = [this] + 0x100 + slot * 0x20
constexpr uint32_t kDungeonDataList = 0x0209E924;   // DUNGEON_DATA_LIST: 4 bytes a dungeon, +0 n_floors
constexpr uint32_t kDungeonRestrictions = 0x020A11E8;  // DUNGEON_RESTRICTIONS: 12 bytes a dungeon, +0 bit 0 goes up
constexpr uint32_t kConquestList = 0x022AB9EC + 0x1F7;  // SCRIPT_VARS_VALUES + DUNGEON_CONQUEST_LIST: a bit per dungeon id
constexpr int kJobSlots = 8;
constexpr int kDungeonCount = 180;

bool ram(uint32_t a) { return a >= 0x02000000 && a < 0x02400000; }

std::string monster_or(const Names& n, int id, const char* fallback) {
    if (id <= 0 || !n.monster) return fallback;
    std::string s = n.monster(id >= 600 ? id - 600 : id);
    return s.empty() ? fallback : s;
}
std::string item_or(const Names& n, int id, const char* fallback) {
    if (id <= 0 || !n.item) return fallback;
    std::string s = n.item(id);
    return s.empty() ? fallback : s;
}

// The job's goal in a few words (the game's own job titles are random flavour text; this is what has to be done).
std::string goal(const Mission& m, const Names& n) {
    const std::string client = monster_or(n, m.client, "the client"), target = monster_or(n, m.target, "the target");
    const std::string item = item_or(n, m.item, "the item");
    switch (m.type) {
    case 0: return "Rescue " + client;
    case 1: return "Rescue " + target;
    case 2: return "Escort " + client + " to " + target;
    case 3: return "Explore with " + client;
    case 4: return "Prospect with " + client;
    case 5: return "Guide " + client;
    case 6: return "Find " + item;
    case 7: return "Deliver " + item + " to " + client;
    case 8: return "Find " + target;
    case 9: return "Get " + item + " back from " + target;
    case 10: return "Arrest " + target;
    case 11: return "Challenge from " + client;
    case 12: return "Treasure memo: " + item;
    default: return "Special job";
    }
}
}  // namespace

std::string floor_label(int floor, bool up) { return (up ? "" : "B") + std::to_string(floor) + "F"; }

View build(const Dungeon& d, const std::vector<Mission>& jobs, const Names& names) {
    View v;
    if (d.id < 0) return v;
    v.title = names.dungeon ? names.dungeon(d.id) : std::string();
    const bool show_end = d.cleared && d.objective != 0 && d.floors > 0;  // (the last floor stays a secret until beaten, and in the story)
    v.floor = floor_label(d.floor, d.up) + (show_end ? " of " + floor_label(d.floors, d.up) : "");
    const auto where = [&](int floor) {
        std::string w = floor_label(floor, d.up);
        if (floor == d.floor) return w + " - this floor";
        if (floor > d.floor) { const int n = floor - d.floor; return w + " - " + std::to_string(n) + (n == 1 ? " floor" : " floors") + " ahead"; }
        return w + " - passed";
    };
    if (d.objective == 0) {
        v.lines.push_back({"Story: reach the end", "", Line::State::Goal});
    } else if (d.objective == 2) {
        const int f = d.rescue_floor > 0 ? d.rescue_floor : d.floor;
        v.lines.push_back({"Rescue another team", where(f), f == d.floor ? Line::State::Here : Line::State::Goal});
    }
    int elsewhere = 0, here = 0;
    for (const auto& m : jobs) {
        if (m.status == 0 || m.status == 4) continue;  // empty or suspended
        if (m.dungeon != d.id) { ++elsewhere; continue; }
        ++here;
        Line l;
        l.goal = goal(m, names);
        if (m.status == 6) { l.where = floor_label(m.floor, d.up) + " - done"; l.state = Line::State::Done; }
        else { l.where = where(m.floor); l.state = m.floor == d.floor ? Line::State::Here : Line::State::Goal; }
        v.lines.push_back(std::move(l));
    }
    if (here == 0 && d.objective != 0 && d.objective != 2) v.lines.push_back({"No jobs taken here", "", Line::State::Info});
    if (elsewhere > 0)
        v.lines.push_back({std::to_string(elsewhere) + (elsewhere == 1 ? " job" : " jobs") + " in other dungeons", "", Line::State::Info});
    return v;
}

Dungeon read_dungeon(ntr::Runtime& rt) {
    Dungeon d;
    const uint32_t p = rt.peek32(kDungeonPtr);
    if (!ram(p)) return d;
    const int id = rt.peek8(p + 0x748);
    if (id <= 0 || id >= kDungeonCount) return d;
    d.id = id;
    d.floor = rt.peek8(p + 0x749);
    d.rescue_floor = rt.peek8(p + 0x751);
    d.objective = rt.peek8(p + 0x798);
    d.floors = rt.peek8(kDungeonDataList + uint32_t(id) * 4);
    d.up = (rt.peek16(kDungeonRestrictions + uint32_t(id) * 12) & 1) != 0;
    d.cleared = (rt.peek8(kConquestList + uint32_t(id) / 8) >> (id % 8) & 1) != 0;
    return d;
}

std::vector<Mission> read_jobs(ntr::Runtime& rt) {
    std::vector<Mission> out;
    const uint32_t list = rt.peek32(kMissionListPtr);
    if (!ram(list)) return out;
    for (int i = 0; i < kJobSlots; ++i) {
        const uint32_t m = list + 0x100 + uint32_t(i) * 0x20;
        Mission j;
        j.status = rt.peek8(m);
        if (j.status == 0) continue;
        j.type = rt.peek8(m + 1); j.subtype = rt.peek8(m + 2);
        j.dungeon = rt.peek8(m + 4); j.floor = rt.peek8(m + 5);
        j.client = rt.peek16(m + 0xE); j.target = rt.peek16(m + 0x10); j.item = rt.peek16(m + 0x14);
        out.push_back(j);
    }
    return out;
}

std::vector<Mission> parse_fake(const char* text) {
    std::vector<Mission> out;
    if (!text) return out;
    const char* p = text;
    while (*p) {
        int v[7] = {0, 0, 0, 0, 0, 0, 5};
        int k = 0;
        while (*p && *p != ';' && k < 7) {
            char* end = nullptr;
            v[k++] = int(std::strtol(p, &end, 10));
            p = end;
            if (*p == ',') ++p;
            else break;
        }
        while (*p && *p != ';') ++p;
        if (*p == ';') ++p;
        if (k >= 3) { Mission m; m.type = v[0]; m.dungeon = v[1]; m.floor = v[2]; m.client = v[3]; m.target = v[4]; m.item = v[5]; m.status = v[6]; out.push_back(m); }
    }
    return out;
}

}  // namespace eos::mission_tracker
