// Achievements: table, rules and the player's unlocks (achievements.hpp).
#include "achievements.hpp"

#include <algorithm>
#include <bit>
#include <fstream>
#include <map>
#include <sstream>

namespace eos::ach {
namespace {

const char kTable[] =
#include "achievements.inc"
    ;

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}

bool field_of(const std::string& name, LogField& out) {
    static const std::map<std::string, LogField> kFields = {
        {"dungeons", LogField::Dungeons}, {"evolutions", LogField::Evolutions}, {"eggs", LogField::Eggs},
        {"faints", LogField::Faints},     {"joined", LogField::Joined},         {"battled", LogField::Battled},
        {"moves", LogField::Moves},       {"recycled", LogField::Recycled}};
    const auto it = kFields.find(name);
    if (it == kFields.end()) return false;
    out = it->second;
    return true;
}

bool conquered(const State& s, int id) { return id >= 0 && id < 256 && (s.conquest[size_t(id) / 8] >> (id % 8) & 1); }

std::string json_string(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') out += '\\', out += c;
        else if (c == '\n') out += "\\n";
        else if (uint8_t(c) < 0x20) continue;
        else out += c;
    }
    return out + "\"";
}

}  // namespace

const char* builtin_table() { return kTable; }

const std::vector<Def>& builtin() {
    static const std::vector<Def> defs = parse(kTable);
    return defs;
}

std::vector<Def> parse(const std::string& text, std::vector<std::string>* errors) {
    std::vector<Def> out;
    std::istringstream in(text);
    std::string raw;
    int n = 0;
    const auto fail = [&](const std::string& why) {
        if (errors) errors->push_back("line " + std::to_string(n) + ": " + why);
    };
    while (std::getline(in, raw)) {
        ++n;
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#') continue;
        const size_t bar1 = line.find('|'), bar2 = bar1 == std::string::npos ? bar1 : line.find('|', bar1 + 1);
        if (bar2 == std::string::npos) { fail("needs '| Title | Description'"); continue; }
        Def d;
        d.title = trim(line.substr(bar1 + 1, bar2 - bar1 - 1));
        d.description = trim(line.substr(bar2 + 1));
        std::istringstream w(line.substr(0, bar1));
        std::string rule;
        if (!(w >> d.id >> d.key >> d.points >> d.type >> d.category >> rule)) { fail("needs ID KEY POINTS TYPE CATEGORY RULE"); continue; }
        if (d.id <= 0) { fail("the id must be a number above 0"); continue; }
        if (d.type == "-") d.type.clear();
        if (d.points != 5 && d.points != 10 && d.points != 25 && d.points != 50) { fail("points must be 5, 10, 25 or 50"); continue; }
        if (!d.type.empty() && d.type != "progression" && d.type != "win" && d.type != "bonus") { fail("unknown type " + d.type); continue; }
        if (std::any_of(out.begin(), out.end(), [&](const Def& o) { return o.key == d.key || o.id == d.id; })) { fail("key or id used twice: " + d.key); continue; }
        std::string a, b;
        w >> a >> b;
        bool ok = !a.empty();
        if (rule == "cleared") {
            d.rule = Rule::Cleared;
            std::istringstream ids(a);
            for (std::string id; ok && std::getline(ids, id, ',');) {
                char* end = nullptr;
                const long v = std::strtol(id.c_str(), &end, 10);
                ok = end != id.c_str() && *end == 0 && v >= 0 && v < 256;
                d.dungeons.push_back(int(v));
            }
            d.goal = int(d.dungeons.size());
        } else if (rule == "cleared_count" || rule == "rank" || rule == "episodes") {
            d.rule = rule == "rank" ? Rule::Rank : rule == "episodes" ? Rule::Episodes : Rule::ClearedCount;
            d.goal = std::atoi(a.c_str());
            ok = ok && d.goal > 0;
            if (d.rule == Rule::Rank) ok = ok && d.goal <= 12;
            if (d.rule == Rule::Episodes) ok = ok && d.goal <= 8;
        } else if (rule == "log") {
            d.rule = Rule::Log;
            ok = ok && field_of(a, d.field);
            d.goal = std::atoi(b.c_str());
            ok = ok && d.goal > 0;
        } else {
            fail("unknown rule " + rule);
            continue;
        }
        if (!ok || d.title.empty()) { fail("bad arguments for " + rule + " (or no title)"); continue; }
        out.push_back(std::move(d));
    }
    return out;
}

int rank_of(const State& s) {
    int r = 0;
    while (r < 12 && s.rank_thresholds[size_t(r)] > 0 && s.rank_points >= s.rank_thresholds[size_t(r)]) ++r;  // (as GetRank)
    if (!s.guildmaster_open && r > 8) r = 8;
    return r;
}

int progress(const Def& d, const State& s) {
    if (!s.valid) return 0;
    int p = 0;
    switch (d.rule) {
    case Rule::Cleared:
        for (const int id : d.dungeons) p += conquered(s, id);
        break;
    case Rule::ClearedCount:
        for (const uint8_t b : s.conquest) p += std::popcount(b);
        break;
    case Rule::Log: p = int(std::min<uint32_t>(s.log[size_t(d.field)], 1u << 30)); break;
    case Rule::Rank: return rank_of(s) >= d.goal ? d.goal : 0;  // (no bar: ranks are not steps of equal size)
    case Rule::Episodes: p = std::popcount(s.episodes); break;
    }
    return std::min(p, d.goal);
}

Tracker::Tracker(const std::vector<Def>& defs) : last_(defs.size(), -1), holding_(defs.size(), false) {
    for (const Def& d : defs) entries_.push_back({&d, 0, false, 0});
}

void Tracker::load(const std::filesystem::path& file) {
    std::lock_guard lock(mutex_);
    file_ = file;
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream w(line);
        std::string key;
        int progress = 0, unlocked = 0;
        long long at = 0;
        if (!(w >> key >> progress >> unlocked)) continue;
        w >> at;
        for (Entry& e : entries_)
            if (e.def->key == key) e.progress = std::clamp(progress, 0, e.def->goal), e.unlocked = unlocked != 0, e.unlocked_at = at;
    }
}

bool Tracker::save() const {
    std::lock_guard lock(mutex_);
    if (file_.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    const std::filesystem::path tmp = file_.string() + ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) return false;
        out << "# SkyPC achievements: key progress unlocked unlock-time\n";
        for (const Entry& e : entries_)
            if (e.progress || e.unlocked) out << e.def->key << ' ' << e.progress << ' ' << int(e.unlocked) << ' ' << e.unlocked_at << '\n';
        if (!out) return false;
    }
    std::filesystem::rename(tmp, file_, ec);
    if (ec) return false;
    dirty_ = false;
    return true;
}

std::vector<const Def*> Tracker::update(const State& s, int64_t now) {
    std::vector<const Def*> unlocked;
    std::lock_guard lock(mutex_);
    if (!s.valid) {
        std::fill(last_.begin(), last_.end(), -1);
        std::fill(holding_.begin(), holding_.end(), false);
        return unlocked;
    }
    for (size_t i = 0; i < entries_.size(); ++i) {
        Entry& e = entries_[i];
        const int p = progress(*e.def, s);
        const bool steady = p == last_[i];  // (the same on two reads in a row)
        last_[i] = p;
        holding_[i] = steady && p >= e.def->goal;
        if (!steady || e.unlocked) continue;
        if (p > e.progress) e.progress = p, dirty_ = true;
        if (p >= e.def->goal) {
            e.unlocked = true, e.unlocked_at = now, dirty_ = true;
            unlocked.push_back(e.def);
        }
    }
    return unlocked;
}

std::vector<std::string> Tracker::holding() const {
    std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    for (size_t i = 0; i < entries_.size(); ++i)
        if (holding_[i]) out.push_back(entries_[i].def->key);
    return out;
}

std::vector<Entry> Tracker::entries() const {
    std::lock_guard lock(mutex_);
    return entries_;
}

void Tracker::clear_one(const std::string& key) {
    {
        std::lock_guard lock(mutex_);
        for (size_t i = 0; i < entries_.size(); ++i)
            if (entries_[i].def->key == key) entries_[i].progress = 0, entries_[i].unlocked = false, entries_[i].unlocked_at = 0, last_[i] = -1;
        dirty_ = true;
    }
    save();
}

void Tracker::clear_all() {
    {
        std::lock_guard lock(mutex_);
        for (Entry& e : entries_) e.progress = 0, e.unlocked = false, e.unlocked_at = 0;
        std::fill(last_.begin(), last_.end(), -1);
        dirty_ = true;
    }
    save();
}

bool Tracker::dirty() const {
    std::lock_guard lock(mutex_);
    return dirty_;
}

Tracker& tracker() {
    static Tracker t(builtin());
    return t;
}

std::string events_list_json(const std::vector<Def>& defs, const std::string& game, const std::string& versions) {
    std::string out = "{\n  \"format\": 1,\n  \"game\": " + json_string(game) + ",\n  \"source\": \"events\",\n  \"console\": \"nds\",\n"
                      "  \"versions\": " + json_string(versions) + ",\n  \"achievements\": [\n";
    for (size_t i = 0; i < defs.size(); ++i) {
        const Def& d = defs[i];
        out += "    {\"id\": " + std::to_string(d.id) + ", \"title\": " + json_string(d.title) + ", \"description\": " +
               json_string(d.description) + ", \"points\": " + std::to_string(d.points);
        if (d.type == "bonus") out += ", \"bonus\": true";
        else if (!d.type.empty()) out += ", \"type\": " + json_string(d.type);
        out += ", \"event\": " + json_string(d.key) + "}";
        out += i + 1 < defs.size() ? ",\n" : "\n";
    }
    return out + "  ]\n}\n";
}

}  // namespace eos::ach
