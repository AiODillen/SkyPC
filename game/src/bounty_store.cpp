// The file is text:
//   skypc-bounty 1
//   R <token> <bonus item> <team>
//   S <save hash> <state>
//   end
#include "bounty_store.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <system_error>

#include "bounty_model.hpp"
#include "invasion_model.hpp"

namespace bounty {
namespace {
constexpr const char* kHeader = "skypc-bounty 1";
bool hex(const std::string& text, size_t length) {
    return text.size() == length && text.find_first_not_of("0123456789abcdef") == std::string::npos;
}
}  // namespace

bool ready_line_ok(const std::string& line) {
    std::istringstream in(line);
    std::string token, item, team, more;
    if (!(in >> token >> item >> team) || (in >> more) || line != token + ' ' + item + ' ' + team) return false;
    if (!hex(token, 32) || item.size() > 4 || item.find_first_not_of("0123456789") != std::string::npos || std::stoi(item) > 1399)
        return false;
    return invasion::parse(team).has_value();
}

bool Store::parse(std::istream& in) {
    std::string line;
    if (!std::getline(in, line) || line != kHeader) return false;
    while (std::getline(in, line)) {
        if (line == "end") return true;
        if (line.rfind("R ", 0) == 0) {
            if (!ready_line_ok(line.substr(2)) || ready_.size() >= kReady) return false;
            ready_.push_back(line.substr(2));
        } else if (line.rfind("S ", 0) == 0 && line.size() > 19 && line[18] == ' ') {
            const std::string hash = line.substr(2, 16), state = line.substr(19);
            if (!hex(hash, 16) || !bounty::parse(state) || snapshots_.size() >= kSnapshots) return false;
            snapshots_.emplace_back(hash, state);
        } else {
            return false;
        }
    }
    return false;  // (cut short)
}

bool Store::load(const std::filesystem::path& file) {
    snapshots_.clear(), ready_.clear();
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return true;
    bool ok = false;
    {
        std::ifstream in(file);
        ok = in && parse(in);
    }
    if (ok) return true;
    snapshots_.clear(), ready_.clear();
    std::filesystem::path bad = file;
    bad += ".bad";
    std::filesystem::rename(file, bad, ec);
    return false;
}

void Store::commit(const std::string& hash, const std::string& state, const std::vector<std::string>& ready) {
    std::erase_if(snapshots_, [&](const auto& had) { return had.first == hash; });
    snapshots_.emplace_back(hash, state);
    if (snapshots_.size() > kSnapshots) snapshots_.erase(snapshots_.begin());
    ready_.assign(ready.begin(), ready.begin() + std::min(ready.size(), kReady));
}

std::optional<std::string> Store::find(const std::string& hash) const {
    for (const auto& [save, state] : snapshots_)
        if (save == hash) return state;
    return std::nullopt;
}

bool Store::write(const std::filesystem::path& file) const {
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::trunc);
        out << kHeader << '\n';
        for (const std::string& line : ready_) out << "R " << line << '\n';
        for (const auto& [save, state] : snapshots_) out << "S " << save << ' ' << state << '\n';
        out << "end\n";
        if (!out.flush()) return false;
    }
    std::error_code ec;
    std::filesystem::rename(temporary, file, ec);
    return !ec;
}

}  // namespace bounty
