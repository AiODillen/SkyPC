#pragma once
// The file beside the save (<save name>.invasion): the dungeon run's invasion as it was at each of the last saves the game
// wrote, keyed by ledger::save_hash, so that a quicksave resumes with its invaders. Nothing in the game's save changes.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace invasion {

struct Invader {
    uint32_t id = 0;    // monster +0xB0
    uint16_t item = 0;  // the held item it came with (0: none), which cannot be obtained
    bool operator==(const Invader&) const = default;
};

struct RunState {
    uint8_t dungeon = 0;
    uint16_t floor_key = 0;    // dungeon << 8 | floor the invaders are on
    std::string token;         // empty: no invasion in this run
    std::string name;          // the team's name, the game's bytes
    uint16_t reward = 0;       // the item beating it pays (0: none)
    std::vector<Invader> up;   // the invaders still up
    bool operator==(const RunState&) const = default;
};

class Store {
public:
    static constexpr size_t kSnapshots = 16;
    // A missing file: true, empty. One that cannot be read: renamed to <file>.bad, false, empty.
    bool load(const std::filesystem::path& file);
    void commit(const std::string& hash, const RunState& s);  // newest last; keeps kSnapshots
    std::optional<RunState> find(const std::string& hash) const;
    bool write(const std::filesystem::path& file) const;  // a temporary file, then renamed over it

private:
    bool parse(std::istream& in);
    std::vector<std::pair<std::string, RunState>> snapshots_;
};

}  // namespace invasion
