// Achievements, after Dusklight's (src/dusk/achievements.cpp, CC0): a table of achievements, each with a rule on the
// game's save state, checked a few times a second while a game runs; unlocks are kept in the data folder, shown as a toast
// and in F1 > Achievements. Under RecompLauncher (RL_SESSION set) every achievement whose rule holds is also sent to the
// launcher as a Recomp Achievements event (rl_channel.hpp), which does its own toasts, syncing and leaderboards.
// The table is game/src/achievements.txt (compiled in; its header explains the rules).
// Pure logic: the program reads the game's memory into a State (main.cpp achievements_tick). ctest achievements.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace eos::ach {

enum class Rule { Cleared, ClearedCount, Log, Rank, Episodes };
// Adventure log counters (pmdsky-debug struct adventure_log, word offsets / 4).
enum class LogField { Dungeons, Evolutions, Eggs, Faints, Joined, Battled, Moves, Recycled, Count };

struct Def {
    std::string key, title, description, category, type;  // type: progression / win / bonus / "" (achievements.txt)
    int id = 0;  // its number in RecompLauncher's list (stable)
    int points = 5;
    Rule rule = Rule::Cleared;
    std::vector<int> dungeons;  // Cleared
    LogField field = LogField::Dungeons;
    int goal = 1;  // the number the rule counts to (Cleared: the number of dungeons)
    bool counter() const { return goal > 1; }  // shows a progress bar
};

// What the rules read, from the running game (EU addresses in main.cpp).
struct State {
    bool valid = false;                  // a game is loaded (in ground or dungeon mode, the log is there)
    std::array<uint8_t, 32> conquest{};  // DUNGEON_CONQUEST_LIST: dungeon id n = bit n % 8 of byte n / 8
    uint8_t episodes = 0;                // SPECIAL_EPISODE_CONQUEST bits
    std::array<uint32_t, size_t(LogField::Count)> log{};
    uint32_t rank_points = 0;
    bool guildmaster_open = false;  // PERFORMANCE_PROGRESS_LIST flag 22: without it the game's GetRank stops at Master (8)
    std::array<uint32_t, 13> rank_thresholds{};  // RANK_UP_TABLE +4 of each 16-byte entry: the points to leave rank n (EU: 100 300 1600 ...)
};

// Parses the table; bad lines are skipped and reported in `errors` ("line N: why").
std::vector<Def> parse(const std::string& text, std::vector<std::string>* errors = nullptr);
const char* builtin_table();       // game/src/achievements.txt
const std::vector<Def>& builtin();  // parsed once

int rank_of(const State& s);
// How far `d` is: 0..d.goal (d.goal = the rule holds).
int progress(const Def& d, const State& s);

struct Entry {
    const Def* def = nullptr;
    int progress = 0;
    bool unlocked = false;
    int64_t unlocked_at = 0;  // unix seconds, 0 = unknown
};

// The player's achievements: progress and unlocks, kept in a small text file (one line per key: "key progress unlocked time").
// Thread-safe: the game thread updates it, the UI reads it.
class Tracker {
public:
    explicit Tracker(const std::vector<Def>& defs);
    void load(const std::filesystem::path& file);  // also sets where save() writes
    bool save() const;
    // Checks every rule against `s`. A rule must hold on two calls in a row before it unlocks (a read in the middle of the
    // game loading its save sees half-written memory). Returns the newly unlocked ones. `now` = unix seconds.
    std::vector<const Def*> update(const State& s, int64_t now);
    // The keys whose rules hold in `s` and held last time too (sent to RecompLauncher, which keeps unlocks itself).
    std::vector<std::string> holding() const;
    std::vector<Entry> entries() const;
    void clear_one(const std::string& key);
    void clear_all();
    bool dirty() const;

private:
    mutable std::mutex mutex_;
    std::vector<Entry> entries_;
    std::vector<int> last_;  // progress at the last update (-1 = none yet)
    std::vector<bool> holding_;
    std::filesystem::path file_;
    mutable bool dirty_ = false;
};

Tracker& tracker();  // the program's (built-in table)

// RecompLauncher's events list (Recomp Achievements list format 1) for the table, as JSON text.
std::string events_list_json(const std::vector<Def>& defs, const std::string& game, const std::string& versions);

}  // namespace eos::ach
