#pragma once
// The host's side of wanted teams: keeps the teams the server has named and says when one is to be put on a board
// (bounty.hpp does that). Pure: no guest memory or network.
#include <optional>
#include <string>
#include <vector>

namespace bounty {

class Director {
public:
    static constexpr int kPause = 600;  // calls after a team before the next: the game has taken it by then, or refused it
    void offer(const std::vector<std::string>& lines);  // "<token> <item> <team>"; at most three are kept, a token once
    // Once a frame. In town, with a job on the board that can take a team and none attached today: the next team,
    // which is no longer ready.
    std::optional<std::string> next(bool town, bool eligible, bool made_today);
    const std::vector<std::string>& ready() const { return ready_; }
    int wanted() const { return 3 - int(ready_.size()); }  // how many more the server is to be asked for

private:
    std::vector<std::string> ready_, used_;  // used_: tokens
    int pause_ = 0;
};

}  // namespace bounty
