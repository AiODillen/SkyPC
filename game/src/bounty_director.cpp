#include "bounty_director.hpp"

#include <algorithm>

namespace bounty {
namespace {
constexpr size_t kMostReady = 3, kMostUsed = 64;
std::string token_of(const std::string& line) { return line.substr(0, line.find(' ')); }
}  // namespace

void Director::offer(const std::vector<std::string>& lines) {
    for (const std::string& line : lines) {
        if (ready_.size() >= kMostReady) return;
        const std::string token = token_of(line);
        if (std::find(used_.begin(), used_.end(), token) != used_.end()) continue;
        if (std::any_of(ready_.begin(), ready_.end(), [&](const std::string& r) { return token_of(r) == token; })) continue;
        ready_.push_back(line);
    }
}

std::optional<std::string> Director::next(bool town, const std::function<bool(const std::string& team)>& takes) {
    if (pause_ > 0) {
        --pause_;
        return std::nullopt;
    }
    if (!town) return std::nullopt;
    for (auto it = ready_.begin(); it != ready_.end(); ++it) {
        const size_t team = it->find(' ', it->find(' ') + 1);  // "<token> <item> <team>"
        if (team == std::string::npos || !takes(it->substr(team + 1))) continue;
        std::string out = *it;
        ready_.erase(it);
        used_.push_back(token_of(out));
        if (used_.size() > kMostUsed) used_.erase(used_.begin());
        pause_ = kPause;
        return out;
    }
    return std::nullopt;
}

}  // namespace bounty
