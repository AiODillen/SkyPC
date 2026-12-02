// See ledger.hpp. Europe: BAG_ITEMS_PTR_MIRROR 0x020AFF70 -> three bags of 50 items (6 bytes: u8 flags (bit 0: exists),
// u8 held_by, u16 quantity, s16 id), then the storage at +0x38A (s16 id[1000], 0 empty) and +0xB5A (u16 quantity[1000]).
// ITEM_DATA_TABLE_PTRS 0x020AFF78 -> item_data[], 16 bytes each, u8 category at +4.
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <string>
#include <vector>

#include "item_ledger.hpp"
#include "item_ledger_store.hpp"
#include "ledger.hpp"

namespace ledger {
namespace {

constexpr uint32_t kBagPtr = 0x020AFF70, kItemTablePtr = 0x020AFF78;
constexpr uint32_t kBagSize = 50, kBags = 3, kStorageSize = 1000, kStorageIds = 0x38A, kStorageQuantities = 0xB5A;
constexpr uint32_t kItemKinds = 1400;
constexpr uint8_t kCategoryMoney = 6, kCategoryThrownArc = 1;

struct Live {
    Ledger ledger{random_id};
    Store store;
    std::filesystem::path file;
    bool read_only = true;
    std::optional<State> at_write;  // what was held when the game last wrote its save
    bool looked = false;      // the items have been read since the save was attached
    std::string unsaved_hash;  // the save on disk, while its snapshot is from before the first look (or missing)
};
Live& live() {
    static Live l;
    return l;
}

bool tracing() {
    static const bool on = std::getenv("EOS_LEDGER_TRACE") != nullptr;
    return on;
}
std::string where(Place p) {
    static const char* const kNames[] = {"bag", "bag_episode", "bag_rescue", "storage", "held", "floor"};
    return std::string(kNames[static_cast<int>(p.box)]) + ':' + std::to_string(p.index);
}
void trace(const std::vector<Change>& changes) {
    if (!tracing()) return;
    for (const Change& c : changes) {
        if (c.type == Change::New)
            std::fprintf(stderr, "ledger: new %s kind %u origin %s at %s\n", c.id.c_str(), c.kind, c.origin.c_str(), where(c.to).c_str());
        else if (c.type == Change::Move)
            std::fprintf(stderr, "ledger: move %s %s -> %s\n", c.id.c_str(), where(c.from).c_str(), where(c.to).c_str());
        else
            std::fprintf(stderr, "ledger: end %s %s at %s\n", c.id.c_str(), c.state.c_str(), where(c.from).c_str());
    }
}

bool in_ram(uint32_t a) { return a >= 0x02000000 && a < 0x02400000; }

// One item of the game, if it is one the ledger tracks (not money).
std::optional<Item> item(const Mem& m, uint32_t table, uint16_t kind, uint16_t quantity, uint8_t flags) {
    if (!kind || kind >= kItemKinds) return std::nullopt;
    const uint32_t category = m.r8(table + kind * 16u + 4);
    if (category == kCategoryMoney) return std::nullopt;
    return Item{kind, quantity, flags, category <= kCategoryThrownArc};
}

// The bags and the storage; false while the game has not set them up.
bool read_bags(const Mem& m, Snapshot& out) {
    const uint32_t p = m.r32(kBagPtr), table = m.r32(kItemTablePtr);
    if (!in_ram(p) || !in_ram(table)) return false;
    for (uint32_t b = 0; b < kBags; ++b)
        for (uint32_t i = 0; i < kBagSize; ++i) {
            const uint32_t at = p + b * kBagSize * 6 + i * 6;
            const uint8_t flags = uint8_t(m.r8(at));
            if (!(flags & 1)) continue;
            if (const auto it = item(m, table, uint16_t(m.r16(at + 4)), uint16_t(m.r16(at + 2)), flags))
                out[{static_cast<Box>(static_cast<uint32_t>(Box::Bag) + b), i}] = *it;
        }
    for (uint32_t i = 0; i < kStorageSize; ++i) {
        const uint16_t kind = uint16_t(m.r16(p + kStorageIds + 2 * i));
        if (!kind) continue;
        if (const auto it = item(m, table, kind, uint16_t(m.r16(p + kStorageQuantities + 2 * i)), 1))
            out[{Box::Storage, i}] = *it;
    }
    return true;
}

constexpr Box kBagBoxes[] = {Box::Bag, Box::BagEpisode, Box::BagRescue, Box::Storage};

void commit(Live& l, const std::string& hash, const State& s) {
    if (l.read_only) return;
    l.store.commit(hash, s);
    if (!l.store.write(l.file)) std::fprintf(stderr, "ledger: cannot write %s\n", l.file.string().c_str());
    if (!tracing()) return;
    unsigned held = 0, unknown = 0, lost = 0;
    for (const auto& [id, r] : s.records) {
        held += r.state == "held";
        lost += r.state == "lost_track";
        unknown += s.events.at(r.event).origin.type == "unknown";
    }
    std::fprintf(stderr, "ledger: commit %s held %u unknown %u lost_track %u\n", hash.c_str(), held, unknown, lost);
}

}  // namespace

void attach(const std::filesystem::path& save_path, std::span<const uint8_t> save, bool read_only) {
    Live& l = live();
    std::filesystem::path file = save_path;
    file += ".ledger";
    if (save_path.empty()) read_only = true;
    if (file != l.file) {
        l.file = file;
        l.store = {};
        if (!save_path.empty() && !l.store.load(file))
            std::fprintf(stderr, "ledger: %s could not be read; kept as %s.bad, starting a new one\n", file.string().c_str(),
                         file.string().c_str());
    }
    l.read_only = read_only;
    l.at_write.reset();
    l.looked = false;
    const std::string hash = save_hash(save);
    auto s = l.store.find(hash);
    l.unsaved_hash = s || save.empty() ? std::string() : hash;
    if (!s) s = l.store.newest();
    l.ledger.restore(s ? std::move(*s) : State{});
}

void tick(const Mem& m, uint64_t frame) {
    Live& l = live();
    Snapshot now;
    if (!read_bags(m, now)) return;
    l.ledger.observe(kBagBoxes, now, frame, std::time(nullptr));
    l.ledger.settle(frame);
    trace(l.ledger.take_changes());
    if (l.looked) return;
    l.looked = true;
    // The first look: a session that never saves still keeps its IDs, and a write made before it (resuming a quicksave
    // rewrites the save) gets what is really held.
    if (l.at_write) l.at_write = l.ledger.state();
    else if (!l.unsaved_hash.empty()) commit(l, l.unsaved_hash, l.ledger.state());
    l.unsaved_hash.clear();
}

void on_save(std::span<const uint8_t>) { live().at_write = live().ledger.state(); }

void flushed(std::span<const uint8_t> save) {
    Live& l = live();
    if (!l.at_write) return;
    const std::string hash = save_hash(save);
    l.unsaved_hash = l.looked ? std::string() : hash;
    commit(l, hash, *l.at_write);
    l.at_write.reset();
}

}  // namespace ledger
