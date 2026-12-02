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
    using States = std::map<std::string, std::string>;  // item -> state
    struct Snapshot {
        std::string hash;
        std::map<Place, Entry> places;
        States changes;  // against the snapshot before it in the list (the first: everything); "-": no such item then
        uint16_t dungeon = 0;
        std::string run{};
    };
    static void apply(States& to, const States& changes);
    static States difference(const States& from, const States& to);
    States states_at(size_t i) const;  // every item that existed at snapshot i: its state
    void drop(size_t i);
    State expand(size_t i) const;
    bool parse(std::istream& in);
    bool consistent() const;

    std::map<std::string, Event> events_;
    std::map<std::string, Record> records_;  // kind and event; the state is per snapshot
    std::vector<Snapshot> snapshots_;
    States newest_;  // states_at the last snapshot
};

}  // namespace ledger
