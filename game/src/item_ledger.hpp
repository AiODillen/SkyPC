#pragma once
// The item ledger (docs/superpowers/specs/2026-12-02-soft-online-design.md, 1b): an ID and a history for every item the player
// owns, kept beside the save. The game's item records carry no ID, so the ledger follows them from place to place: it is fed
// what is in each place (observe) and hints about which of several identical items moved. Pure: no guest memory, no files.
#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace ledger {

enum class Box : uint8_t { Bag, BagEpisode, BagRescue, Storage, Held, Floor };
struct Place {
    Box box;
    uint32_t index;  // Held: team slot; Floor: x | y << 16
    auto operator<=>(const Place&) const = default;
};
struct Item {
    uint16_t kind = 0, quantity = 0;
    uint8_t flags = 0;
    bool stack = false;  // quantity is a count (thrown items): one ID per unit
    bool operator==(const Item&) const = default;
};
using Snapshot = std::map<Place, Item>;  // occupied places only
// RemovedCompact / RemovedInPlace: the item at `p` is the one leaving (the later ones close the gap / stay). Compacted: p's
// box closed all its gaps, in order.
enum class Hint : uint8_t { None, RemovedCompact, RemovedInPlace, Compacted };

struct Origin {
    std::string type = "unknown";
    std::string detail;
    uint16_t dungeon = 0;
    uint8_t floor = 0;
    std::string run;
    bool operator==(const Origin&) const = default;
};
struct Event {
    std::string id;
    Origin origin;
    int64_t time = 0;
    bool operator==(const Event&) const = default;
};
struct Record {
    std::string id;
    uint16_t kind = 0;
    std::string event;
    std::string state = "held";  // held, used, lost, sold, given, lost_track
    bool operator==(const Record&) const = default;
};
struct Entry {
    Item item;
    std::vector<std::string> units;
    bool operator==(const Entry&) const = default;
};
// Everything the ledger holds at one moment: what is stored beside each save.
struct State {
    std::map<Place, Entry> places;
    std::map<std::string, Record> records;
    std::map<std::string, Event> events;
    uint16_t dungeon = 0;  // the dungeon and run being played (empty run: none)
    std::string run{};
    bool operator==(const State&) const = default;
};
struct Change {
    enum Type { New, Move, End };
    Type type;
    std::string id;
    uint16_t kind = 0;
    Place from{}, to{};  // New: to; End: from (the last place it had)
    std::string origin, state;
};

class Ledger {
public:
    using IdSource = std::function<std::string()>;
    explicit Ledger(IdSource ids) : ids_(std::move(ids)) {}

    // What is about to happen at `p`; applies at the next observe of p's box, only if that box differs from what is held here
    // (so a mover that calls another mover removes once).
    void hint(Hint h, Place p);
    // The next new items of `kind` come from `o` / the next items of `kind` that vanish ended as `state` (kind 0 for an end:
    // whatever vanishes in this very frame).
    void expect_origin(uint16_t kind, Origin o, uint64_t frame);
    void expect_end(uint16_t kind, const std::string& state, uint64_t frame);
    // Whatever vanished in the frames `from`..`to` ended as `state` (a thrown item: the flight takes many frames).
    void expect_end_between(const std::string& state, uint64_t from, uint64_t to);
    // The floor is not observed (only the items the player put there are followed). offer: the game put `item` on tile `p`;
    // it takes units of that kind that are free at one of the next observes, if any (a natural item gets none). lift: the
    // item leaves tile `p`; its units are free for the next observe. leave_floor: what is still on the floor ends as lost.
    void offer(Place p, Item item, uint64_t frame);
    // appeared: a new item the player is given on tile `p` (an invasion reward), with the origin in force.
    void appeared(Place p, Item item, uint64_t frame, int64_t time);
    void lift(Place p, uint64_t frame);
    void leave_floor(uint64_t frame);
    // Where new items come into being from here on (an empty run: not in a dungeon).
    void context(uint16_t dungeon, uint8_t floor, std::string run);
    // New items nothing else was said about come from `o` from here on (Origin{}: unknown again).
    void new_items_come_from(Origin o) { default_origin_ = std::move(o); }
    // The state of items that vanish with nothing said about them, instead of "lost_track" ("" back to that).
    void vanished_as(std::string state) { fallback_ = std::move(state); }
    // What the covered boxes hold now.
    void observe(std::span<const Box> covered, const Snapshot& now, uint64_t frame, int64_t time);
    // Ends what stayed unclaimed for kSettleFrames; drops stale expectations.
    void settle(uint64_t frame);
    static constexpr uint64_t kSettleFrames = 30;

    const std::map<Place, Entry>& places() const { return places_; }
    const std::map<std::string, Record>& records() const { return records_; }
    const std::map<std::string, Event>& events() const { return events_; }
    std::vector<Change> take_changes();
    // The items that left their place and are not claimed or ended yet, the latest last.
    std::vector<std::string> waiting() const {
        std::vector<std::string> out;
        for (const Limbo& l : limbo_) out.push_back(l.id);
        return out;
    }
    const std::string& run() const { return run_; }
    uint16_t dungeon() const { return dungeon_; }
    State state() const { return {places_, records_, events_, dungeon_, run_}; }
    uint64_t revision() const { return revision_; }  // moves whenever what state() returns may have
    // Replaces what is held with `s` and forgets everything waiting. An item `s` calls held but places nowhere is lost track of.
    void restore(State s);

private:
    std::string new_event(int64_t time, uint16_t kind);
    std::string new_unit(uint16_t kind, const std::string& event, Place p);
    struct Limbo {
        std::string id;
        uint64_t since;
    };
    struct Pending {
        Hint hint;
        Place place;
    };
    struct ExpectOrigin {
        uint16_t kind;
        Origin origin;
        uint64_t frame;
    };
    struct ExpectEnd {
        uint16_t kind;
        std::string state;
        uint64_t frame, last;  // (kind 0: what vanished in frame..last)
    };
    struct Offer {
        Place place;
        Item item;
        uint64_t frame;
    };
    void apply_hints(std::span<const Box> covered, const Snapshot& now, uint64_t frame);
    bool box_differs(Box box, const Snapshot& now) const;
    void to_limbo(const std::vector<std::string>& units, uint64_t frame);
    void put(const std::string& id, Place p);

    IdSource ids_;
    std::map<Place, Entry> places_;
    std::map<std::string, Record> records_;
    std::map<std::string, Event> events_;
    std::map<std::string, Place> where_;  // the last place of every held or waiting item
    std::vector<Limbo> limbo_;
    std::vector<Pending> hints_;
    std::vector<ExpectOrigin> origins_;
    std::vector<ExpectEnd> ends_;
    std::vector<Change> changes_;
    std::vector<Offer> offers_;
    uint64_t revision_ = 0;
    uint16_t dungeon_ = 0;
    uint8_t floor_ = 0;
    std::string run_, fallback_;
    Origin default_origin_;
};

std::string random_id();  // 128 random bits, 32 hex characters

}  // namespace ledger
