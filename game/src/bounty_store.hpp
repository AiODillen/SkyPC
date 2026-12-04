#pragma once
// The file beside the save (<save name>.bounty): the bounty state as it was at each of the last saves the game wrote,
// keyed by ledger::save_hash, and the teams the server has named that no job carries yet. Nothing in the game's save
// changes.
#include <filesystem>
#include <istream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bounty {

class Store {
public:
    static constexpr size_t kSnapshots = 16, kReady = 3;
    // A missing file: true, empty. One that cannot be read: renamed to <file>.bad, false, empty.
    bool load(const std::filesystem::path& file);
    // `state`: bounty_model.hpp's string. `ready`: "<token> <item> <team>" lines, the first kReady are kept.
    void commit(const std::string& hash, const std::string& state, const std::vector<std::string>& ready);
    std::optional<std::string> find(const std::string& hash) const;
    const std::vector<std::string>& ready() const { return ready_; }
    bool write(const std::filesystem::path& file) const;  // a temporary file, then renamed over it

private:
    bool parse(std::istream& in);
    std::vector<std::pair<std::string, std::string>> snapshots_;
    std::vector<std::string> ready_;
};

bool ready_line_ok(const std::string& line);  // "<token> <item> <team>"

}  // namespace bounty
