// The file is text:
//   skypc-invasion 1
//   S <save hash> <dungeon> <floor key> <token or -> <team name in hex or -> <reward item> <unique id:held item, with commas, or ->
//   end
#include "invasion_store.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <system_error>

namespace invasion {
namespace {
constexpr const char* kHeader = "skypc-invasion 1";
constexpr const char* kNone = "-";

bool number(const std::string& text, uint64_t max, uint64_t& out) {
    if (text.empty() || text.size() > 10 || text.find_first_not_of("0123456789") != std::string::npos) return false;
    out = std::stoull(text);
    return out <= max;
}
bool hex(const std::string& text, size_t length) {
    return text.size() == length && text.find_first_not_of("0123456789abcdef") == std::string::npos;
}
std::string to_hex(const std::string& bytes) {
    std::string out;
    for (const char c : bytes) {
        char two[3];
        std::snprintf(two, sizeof two, "%02x", unsigned(static_cast<unsigned char>(c)));
        out += two;
    }
    return out;
}
bool from_hex(const std::string& text, std::string& out) {
    if (text.size() % 2 || !hex(text, text.size())) return false;
    for (size_t i = 0; i < text.size(); i += 2) out += char(std::stoul(text.substr(i, 2), nullptr, 16));
    return true;
}
}  // namespace

bool Store::parse(std::istream& in) {
    std::string line;
    if (!std::getline(in, line) || line != kHeader) return false;
    while (std::getline(in, line)) {
        if (line == "end") return true;
        std::istringstream fields(line);
        std::string tag, save, dungeon, floor, token, name, reward, up, more;
        if (!(fields >> tag >> save >> dungeon >> floor >> token >> name >> reward >> up) || (fields >> more) || tag != "S" || !hex(save, 16))
            return false;
        RunState s;
        uint64_t v = 0;
        if (!number(dungeon, 0xff, v)) return false;
        s.dungeon = uint8_t(v);
        if (!number(floor, 0xffff, v)) return false;
        s.floor_key = uint16_t(v);
        if (token != kNone) {
            if (!hex(token, 32)) return false;
            s.token = token;
        }
        if (name != kNone && !from_hex(name, s.name)) return false;
        if (!number(reward, 1399, v)) return false;
        s.reward = uint16_t(v);
        if (up != kNone) {
            std::istringstream ids(up);
            for (std::string id; std::getline(ids, id, ',');) {
                const size_t colon = id.find(':');
                uint64_t item = 0;
                if (colon == std::string::npos || !number(id.substr(0, colon), 0xffffffff, v) || !number(id.substr(colon + 1), 1399, item))
                    return false;
                s.up.push_back({uint32_t(v), uint16_t(item)});
            }
        }
        snapshots_.emplace_back(save, std::move(s));
    }
    return false;  // (cut short)
}

bool Store::load(const std::filesystem::path& file) {
    snapshots_.clear();
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return true;
    bool ok = false;
    {
        std::ifstream in(file);
        ok = in && parse(in) && snapshots_.size() <= kSnapshots;
    }
    if (ok) return true;
    snapshots_.clear();
    std::filesystem::path bad = file;
    bad += ".bad";
    std::filesystem::rename(file, bad, ec);
    return false;
}

void Store::commit(const std::string& hash, const RunState& s) {
    std::erase_if(snapshots_, [&](const auto& had) { return had.first == hash; });
    snapshots_.emplace_back(hash, s);
    if (snapshots_.size() > kSnapshots) snapshots_.erase(snapshots_.begin());
}

std::optional<RunState> Store::find(const std::string& hash) const {
    for (const auto& [save, s] : snapshots_)
        if (save == hash) return s;
    return std::nullopt;
}

bool Store::write(const std::filesystem::path& file) const {
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::trunc);
        out << kHeader << '\n';
        for (const auto& [save, s] : snapshots_) {
            out << "S " << save << ' ' << unsigned(s.dungeon) << ' ' << s.floor_key << ' ' << (s.token.empty() ? kNone : s.token)
                << ' ' << (s.name.empty() ? std::string(kNone) : to_hex(s.name)) << ' ' << s.reward << ' ';
            if (s.up.empty()) out << kNone;
            for (size_t i = 0; i < s.up.size(); ++i) out << (i ? "," : "") << s.up[i].id << ':' << s.up[i].item;
            out << '\n';
        }
        out << "end\n";
        if (!out.flush()) return false;
    }
    std::error_code ec;
    std::filesystem::rename(temporary, file, ec);
    return !ec;
}

}  // namespace invasion
