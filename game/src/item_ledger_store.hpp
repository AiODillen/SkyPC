#pragma once
// The ledger's file beside the save (<save name>.ledger): a snapshot of the ledger for each of the last saves the game wrote,
// keyed by a hash of the save, so loading an older save or quicksave brings back its items. IDs ever issued stay in the file.
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "item_ledger.hpp"

namespace ledger {

std::string save_hash(std::span<const uint8_t> save);  // FNV-1a 64, 16 hex characters

class Store {
public:
    static constexpr size_t kSnapshots = 16;
    // A missing file: true, empty. One that cannot be read (damaged, newer version): renamed to <file>.bad, false, empty.
    bool load(const std::filesystem::path& file);
    void commit(const std::string& hash, const State& s);  // newest last; keeps kSnapshots
    std::optional<State> find(const std::string& hash) const;
    std::optional<State> newest() const;
    bool write(const std::filesystem::path& file) const;  // a temporary file, then renamed over it

private:
    struct Snapshot {
        std::string hash;
        std::map<Place, Entry> places;
        std::map<std::string, std::string> states;  // every item that existed then: its state
        uint16_t dungeon = 0;
        std::string run{};
    };
    State expand(const Snapshot& s) const;
    bool parse(std::istream& in);

    std::map<std::string, Event> events_;
    std::map<std::string, Record> records_;  // kind and event; the state is per snapshot
    std::vector<Snapshot> snapshots_;
};

}  // namespace ledger
