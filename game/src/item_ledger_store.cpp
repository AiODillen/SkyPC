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
#include <set>
#include <sstream>
#include <system_error>

namespace ledger {

namespace {
constexpr const char* kHeader = "skypc-ledger 2";
constexpr const char* kHeader1 = "skypc-ledger 1";  // every snapshot listed every state; still read
constexpr const char* kGone = "-";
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

void Store::apply(States& to, const States& changes) {
    for (const auto& [id, state] : changes)
        if (state == kGone) to.erase(id);
        else to[id] = state;
}

Store::States Store::difference(const States& from, const States& to) {
    States out;
    auto a = from.begin();
    auto b = to.begin();
    while (a != from.end() || b != to.end()) {
        if (b == to.end() || (a != from.end() && a->first < b->first)) out.emplace(a++->first, kGone);
        else if (a == from.end() || b->first < a->first) out.insert(*b++);
        else {
            if (a->second != b->second) out.insert(*b);
            ++a, ++b;
        }
    }
    return out;
}

Store::States Store::states_at(size_t i) const {
    States out;
    for (size_t k = 0; k <= i; ++k) apply(out, snapshots_[k].changes);
    return out;
}

// The snapshot after the dropped one takes over its changes (its own win).
void Store::drop(size_t i) {
    if (i + 1 < snapshots_.size()) {
        States& next = snapshots_[i + 1].changes;
        next.insert(snapshots_[i].changes.begin(), snapshots_[i].changes.end());
        if (i == 0) std::erase_if(next, [](const auto& c) { return c.second == kGone; });
    }
    snapshots_.erase(snapshots_.begin() + static_cast<ptrdiff_t>(i));
    if (i == snapshots_.size()) newest_ = snapshots_.empty() ? States{} : states_at(i - 1);
}

void Store::commit(const std::string& hash, const State& s) {
    events_.insert(s.events.begin(), s.events.end());
    records_.insert(s.records.begin(), s.records.end());
    for (size_t i = snapshots_.size(); i-- > 0;)
        if (snapshots_[i].hash == hash) drop(i);
    States now;
    for (const auto& [id, r] : s.records) now.emplace_hint(now.end(), id, r.state);
    snapshots_.push_back({hash, s.places, difference(newest_, now), s.dungeon, s.run});
    newest_ = std::move(now);
    while (snapshots_.size() > kSnapshots) drop(0);
}

State Store::expand(size_t i) const {
    const Snapshot& s = snapshots_[i];
    State out;
    out.places = s.places;
    out.dungeon = s.dungeon;
    out.run = s.run;
    for (const auto& [id, state] : states_at(i)) {
        Record r = records_.at(id);
        r.state = state;
        out.events[r.event] = events_.at(r.event);
        out.records[id] = std::move(r);
    }
    return out;
}

std::optional<State> Store::find(const std::string& hash) const {
    for (size_t i = 0; i < snapshots_.size(); ++i)
        if (snapshots_[i].hash == hash) return expand(i);
    return std::nullopt;
}

std::optional<State> Store::newest() const {
    if (snapshots_.empty()) return std::nullopt;
    return expand(snapshots_.size() - 1);
}

// Every item a snapshot places must exist in it, in one place only.
bool Store::consistent() const {
    States states;
    for (const Snapshot& s : snapshots_) {
        apply(states, s.changes);
        std::set<std::string> placed;
        for (const auto& [p, e] : s.places)
            for (const auto& id : e.units)
                if (!states.count(id) || !placed.insert(id).second) return false;
    }
    return true;
}

bool Store::parse(std::istream& in) {
    std::string line;
    if (!std::getline(in, line) || (line != kHeader && line != kHeader1)) return false;
    const bool whole = line == kHeader1;
    while (std::getline(in, line)) {
        std::istringstream l(line);
        std::string tag;
        l >> tag;
        if (tag == "end") {
            States before;
            if (whole)  // (version 1: turn the full lists into changes)
                for (Snapshot& x : snapshots_) {
                    States full = std::move(x.changes);
                    x.changes = difference(before, full);
                    before = std::move(full);
                }
            if (!snapshots_.empty()) newest_ = states_at(snapshots_.size() - 1);
            return true;
        }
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
            snapshots_.back().changes[id] = state;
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
    if (ok && consistent()) return true;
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
            for (const auto& [id, state] : s.changes) out << "T " << id << ' ' << state << '\n';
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
