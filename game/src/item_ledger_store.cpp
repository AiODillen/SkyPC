// The file is text, one thing per line:
//   skypc-ledger 1
//   E <event> <time> <dungeon> <floor> <run or -> <type> <detail, the rest of the line>
//   R <item> <kind> <event>
//   S <save hash>                                  a snapshot; its P and T lines follow
//   P <box> <index> <kind> <quantity> <flags> <stack> <units> <item>...
//   T <item> <state>
//   N <dungeon> <run>                              the run being played, if any
//   end
#include "item_ledger_store.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <system_error>

namespace ledger {

namespace {
constexpr const char* kHeader = "skypc-ledger 1";
std::string one_line(std::string s) {
    std::replace(s.begin(), s.end(), '\n', ' ');
    std::replace(s.begin(), s.end(), '\r', ' ');
    return s;
}
}  // namespace

std::string save_hash(std::span<const uint8_t> save) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (const uint8_t b : save) h = (h ^ b) * 0x100000001b3ull;
    char s[17];
    std::snprintf(s, sizeof s, "%016llx", static_cast<unsigned long long>(h));
    return s;
}

void Store::commit(const std::string& hash, const State& s) {
    events_.insert(s.events.begin(), s.events.end());
    records_.insert(s.records.begin(), s.records.end());
    Snapshot snap{hash, s.places, {}, s.dungeon, s.run};
    for (const auto& [id, r] : s.records) snap.states[id] = r.state;
    std::erase_if(snapshots_, [&](const Snapshot& x) { return x.hash == hash; });
    snapshots_.push_back(std::move(snap));
    if (snapshots_.size() > kSnapshots) snapshots_.erase(snapshots_.begin(), snapshots_.end() - kSnapshots);
}

State Store::expand(const Snapshot& s) const {
    State out;
    out.places = s.places;
    out.dungeon = s.dungeon;
    out.run = s.run;
    for (const auto& [id, state] : s.states) {
        Record r = records_.at(id);
        r.state = state;
        out.events[r.event] = events_.at(r.event);
        out.records[id] = std::move(r);
    }
    return out;
}

std::optional<State> Store::find(const std::string& hash) const {
    for (const Snapshot& s : snapshots_)
        if (s.hash == hash) return expand(s);
    return std::nullopt;
}

std::optional<State> Store::newest() const {
    if (snapshots_.empty()) return std::nullopt;
    return expand(snapshots_.back());
}

bool Store::parse(std::istream& in) {
    std::string line;
    if (!std::getline(in, line) || line != kHeader) return false;
    while (std::getline(in, line)) {
        std::istringstream l(line);
        std::string tag;
        l >> tag;
        if (tag == "end") return true;
        if (tag == "E") {
            Event e;
            unsigned floor = 0;
            if (!(l >> e.id >> e.time >> e.origin.dungeon >> floor >> e.origin.run >> e.origin.type)) return false;
            e.origin.floor = static_cast<uint8_t>(floor);
            if (e.origin.run == "-") e.origin.run.clear();
            if (l.get() == ' ') std::getline(l, e.origin.detail);
            events_[e.id] = std::move(e);
        } else if (tag == "R") {
            Record r;
            if (!(l >> r.id >> r.kind >> r.event) || !events_.count(r.event)) return false;
            records_[r.id] = std::move(r);
        } else if (tag == "S") {
            Snapshot s;
            if (!(l >> s.hash)) return false;
            snapshots_.push_back(std::move(s));
        } else if (tag == "P") {
            unsigned box = 0, flags = 0, stack = 0;
            size_t units = 0;
            Place p{};
            Entry e;
            if (snapshots_.empty() || !(l >> box >> p.index >> e.item.kind >> e.item.quantity >> flags >> stack >> units) ||
                box > static_cast<unsigned>(Box::Floor) || units > 0xFFFF)
                return false;
            p.box = static_cast<Box>(box);
            e.item.flags = static_cast<uint8_t>(flags);
            e.item.stack = stack != 0;
            for (size_t i = 0; i < units; ++i) {
                std::string id;
                if (!(l >> id) || !records_.count(id)) return false;
                e.units.push_back(std::move(id));
            }
            snapshots_.back().places[p] = std::move(e);
        } else if (tag == "T") {
            std::string id, state;
            if (snapshots_.empty() || !(l >> id >> state) || !records_.count(id)) return false;
            snapshots_.back().states[id] = state;
        } else if (tag == "N") {
            if (snapshots_.empty() || !(l >> snapshots_.back().dungeon >> snapshots_.back().run)) return false;
        } else {
            return false;
        }
    }
    return false;  // (no "end": cut short)
}

bool Store::load(const std::filesystem::path& file) {
    *this = {};
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return true;
    bool ok = false;
    {
        std::ifstream in(file, std::ios::binary);
        ok = in && parse(in);
    }
    // (every item a snapshot places must have a state in it)
    if (ok)
        for (const Snapshot& s : snapshots_)
            for (const auto& [p, e] : s.places)
                for (const auto& id : e.units) ok = ok && s.states.count(id);
    if (ok) return true;
    *this = {};
    std::filesystem::path bad = file;
    bad += ".bad";
    std::filesystem::rename(file, bad, ec);
    return false;
}

bool Store::write(const std::filesystem::path& file) const {
    std::filesystem::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary);
        out << kHeader << '\n';
        for (const auto& [id, e] : events_) {
            out << "E " << id << ' ' << e.time << ' ' << e.origin.dungeon << ' ' << unsigned(e.origin.floor) << ' '
                << (e.origin.run.empty() ? "-" : e.origin.run) << ' ' << e.origin.type;
            if (!e.origin.detail.empty()) out << ' ' << one_line(e.origin.detail);
            out << '\n';
        }
        for (const auto& [id, r] : records_) out << "R " << id << ' ' << r.kind << ' ' << r.event << '\n';
        for (const Snapshot& s : snapshots_) {
            out << "S " << s.hash << '\n';
            for (const auto& [p, e] : s.places) {
                out << "P " << unsigned(p.box) << ' ' << p.index << ' ' << e.item.kind << ' ' << e.item.quantity << ' '
                    << unsigned(e.item.flags) << ' ' << int(e.item.stack) << ' ' << e.units.size();
                for (const auto& id : e.units) out << ' ' << id;
                out << '\n';
            }
            for (const auto& [id, state] : s.states) out << "T " << id << ' ' << state << '\n';
            if (!s.run.empty()) out << "N " << s.dungeon << ' ' << s.run << '\n';
        }
        out << "end\n";
        out.flush();
        if (!out) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, file, ec);
    return !ec;
}

}  // namespace ledger
