// See ledger.hpp. Europe: BAG_ITEMS_PTR_MIRROR 0x020AFF70 -> three bags of 50 items (6 bytes: u8 flags (bit 0: exists),
// u8 held_by, u16 quantity, s16 id), then the storage at +0x38A (s16 id[1000], 0 empty) and +0xB5A (u16 quantity[1000]).
// ITEM_DATA_TABLE_PTRS 0x020AFF78 -> item_data[], 16 bytes each, u8 category at +4.
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <string>
#include <vector>

#include "bounty.hpp"
#include "invasion.hpp"
#include "item_ledger.hpp"
#include "item_ledger_store.hpp"
#include "ledger_origins.hpp"
#include "ledger.hpp"
#include "ntr/recomp.h"

namespace ledger {
namespace {

constexpr uint32_t kBagPtr = 0x020AFF70, kItemTablePtr = 0x020AFF78;
constexpr uint32_t kDungeonPtr = 0x02354138, kDungeonId = 0x748, kDungeonFloor = 0x749;
// SpecialProcAddItemToBag and AddItemToBagNoHeld: wrappers around AddItemToBag; their callers are the sites.
constexpr uint32_t kBagWrappers = 0x0200F8F4, kBagWrappersEnd = 0x0200F92C;
constexpr uint32_t kEntityTypeMonster = 1;  // entity + 0
constexpr uint32_t kEntityMonster = 0xB4, kMonsterLeader = 0x07, kMonsterHp = 0x10;
constexpr uint32_t kBagSize = 50, kBags = 3, kStorageSize = 1000, kStorageIds = 0x38A, kStorageQuantities = 0xB5A;
constexpr uint32_t kItemKinds = 1400;
constexpr uint8_t kCategoryMoney = 6, kCategoryThrownArc = 1;

struct Live {
    Ledger ledger{random_id};
    Store store;
    std::filesystem::path file;
    bool read_only = true;
    std::optional<State> at_write;  // what was held when the game last wrote its save
    uint64_t at_write_revision = 0;
    bool looked = false;      // the items have been read since the save was attached
    uint64_t frame = 0;       // the last frame looked at (guest hooks happen "in" it)
    int floor_seen = -1;      // dungeon << 8 | floor of the last frame in a dungeon
    bool in_ground = false, defeated = false;
    uint32_t picking = 0;  // inside TryLeaderItemPickUp: its tile position's address
    int slot_overlay = -1;  // the overlay in the slot the menus of town share (12-28)
    uint32_t no_held_lr = 0;  // who called AddItemToBagNoHeld
    std::optional<Origin> gift;  // while the host is giving an item (next_items_from)
    int throwing = 0;      // inside UseThrowableItem: the flight outlasts the settle time
    uint64_t thrown_at = 0;  // the frame that throw started
    std::optional<std::pair<Place, Item>> lifted;  // the tile item a running AddItemToBag may be taking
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

std::function<void(const State&)>& listener() {
    static std::function<void(const State&)> told;
    return told;
}

void commit(Live& l, const std::string& hash, const State& s) {
    if (l.read_only) return;
    l.store.commit(hash, s);
    if (!l.store.write(l.file)) std::fprintf(stderr, "ledger: cannot write %s\n", l.file.string().c_str());
    else if (listener()) listener()(s);
    if (!tracing()) return;
    unsigned held = 0, unknown = 0, lost = 0;
    for (const auto& [id, r] : s.records) {
        held += r.state == "held";
        lost += r.state == "lost_track";
        unknown += s.events.at(r.event).origin.type == "unknown";
    }
    std::fprintf(stderr, "ledger: commit %s held %u unknown %u lost_track %u\n", hash.c_str(), held, unknown, lost);
}

// A save is hundreds of write requests over many frames: copy what is held only when it has changed.
void capture(Live& l) {
    if (l.at_write && l.at_write_revision == l.ledger.revision()) return;
    l.at_write = l.ledger.state();
    l.at_write_revision = l.ledger.revision();
    if (tracing()) std::fprintf(stderr, "ledger: captured for a save (frame %llu)\n", (unsigned long long)l.frame);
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
    l.floor_seen = -1;
    l.defeated = false;
    l.throwing = 0;
    l.picking = 0;
    l.lifted.reset();
    const std::string hash = save_hash(save);
    auto s = l.store.find(hash);
    l.unsaved_hash = s || save.empty() ? std::string() : hash;
    if (!s) s = l.store.newest();
    l.ledger.restore(s ? std::move(*s) : State{});
}

namespace {
const std::vector<CallSite>& sites() {
    static const std::vector<CallSite> s = parse_origins(
#include "ledger_origins.inc"
    );
    return s;
}
// The module an address belongs to: the arm9 program, the shared overlay 10, or the mode's overlay.
int overlay_of(uint32_t a) {
    if (a < 0x022BD3C0) return -1;
    if (a < 0x022DCB80) return 10;
    if (a >= 0x0238AC80) return live().slot_overlay;
    return live().in_ground ? 11 : 29;
}
const CallSite* site(uint32_t lr) {
    const CallSite* s = origin_for(sites(), lr, overlay_of(lr));
    if (!s && tracing()) std::fprintf(stderr, "ledger: callsite %d %08x\n", overlay_of(lr), lr);
    return s;
}
// What the game's item places hold right now.
bool look(const Mem& m) {
    Live& l = live();
    Snapshot now;
    if (!read_bags(m, now)) return false;
    l.ledger.observe(kBagBoxes, now, l.frame, std::time(nullptr));
    trace(l.ledger.take_changes());
    return true;
}
Mem guest(NtrCpu* c) {
    return {[c](uint32_t a) { return uint32_t(ntr_rd8(c, a)); }, [c](uint32_t a) { return uint32_t(ntr_rd16(c, a)); },
            [c](uint32_t a) { return uint32_t(ntr_rd32(c, a)); }};
}
// A look from inside a guest function, once the per-frame looks have started.
void look_now(NtrCpu* c) {
    if (live().looked) look(guest(c));
}
}  // namespace

namespace {
// The dungeon being played: a run ID for each visit (a resumed quicksave brings its own), and floors left behind.
void follow_dungeon(const Mem& m, bool dungeon, bool ground) {
    Live& l = live();
    l.in_ground = ground;
    if (ground) {
        if (!l.ledger.run().empty()) {
            l.ledger.leave_floor(l.frame);
            l.ledger.context(0, 0, "");
        }
        l.floor_seen = -1;
        return;
    }
    const uint32_t d = dungeon ? m.r32(kDungeonPtr) : 0;
    if (!in_ram(d)) return;
    const uint8_t id = uint8_t(m.r8(d + kDungeonId)), floor = uint8_t(m.r8(d + kDungeonFloor));
    if (!floor) return;
    std::string run = l.ledger.run();
    if (run.empty() || l.ledger.dungeon() != id) {
        run = random_id();
        l.ledger.leave_floor(l.frame);
        l.ledger.vanished_as("");
        l.defeated = false;
        if (tracing()) std::fprintf(stderr, "ledger: run %s started dungeon %u\n", run.c_str(), unsigned(id));
    } else if (l.floor_seen >= 0 && l.floor_seen != (id << 8 | floor)) {
        l.ledger.leave_floor(l.frame);
    }
    l.floor_seen = id << 8 | floor;
    l.ledger.context(id, floor, std::move(run));
}
Place tile(NtrCpu* c, uint32_t pos) { return {Box::Floor, uint32_t(ntr_rd16(c, pos)) | uint32_t(ntr_rd16(c, pos + 2)) << 16}; }
}  // namespace

std::string run_id() { return live().ledger.run(); }

void tick(const Mem& m, uint64_t frame, bool dungeon, bool ground, int slot_overlay) {
    Live& l = live();
    l.slot_overlay = slot_overlay;
    l.frame = frame;
    follow_dungeon(m, dungeon, ground);
    if (!look(m)) return;
    if (!l.throwing) l.ledger.settle(frame);  // (a thrown item is in the air)
    trace(l.ledger.take_changes());
    if (l.looked) return;
    l.looked = true;
    if (tracing()) std::fprintf(stderr, "ledger: bags at %08x\n", m.r32(kBagPtr));
    // The first look: a session that never saves still keeps its IDs, and a write made before it (resuming a quicksave
    // rewrites the save) gets what is really held.
    if (l.at_write) capture(l);
    else if (!l.unsaved_hash.empty()) commit(l, l.unsaved_hash, l.ledger.state());
    else if (!l.read_only && listener()) listener()(l.ledger.state());
    l.unsaved_hash.clear();
}

void on_commit(std::function<void(const State&)> told) { listener() = std::move(told); }

void on_save(std::span<const uint8_t>) {
    Live& l = live();
    // What is waiting for a new place is not in what the game writes: it is gone for this save.
    l.ledger.settle(l.frame + Ledger::kSettleFrames);
    trace(l.ledger.take_changes());
    capture(l);
}

void flushed(std::span<const uint8_t> save) {
    Live& l = live();
    if (!l.at_write) return;
    const std::string hash = save_hash(save);
    l.unsaved_hash = l.looked ? std::string() : hash;
    commit(l, hash, *l.at_write);
    l.at_write.reset();
    if (l.defeated && l.in_ground) {  // (the defeat's losses are in this save)
        l.defeated = false;
        l.ledger.vanished_as("");
    }
}

void compacted(NtrCpu* c, uint32_t items) {
    Live& l = live();
    if (!l.looked) return;
    const uint32_t bags = ntr_rd32(c, kBagPtr);
    for (uint32_t b = 0; b < kBags; ++b)
        if (items == bags + b * kBagSize * 6) l.ledger.hint(Hint::Compacted, {static_cast<Box>(static_cast<uint32_t>(Box::Bag) + b), 0});
    look(guest(c));
}

void storage_compacting(NtrCpu* c) { look_now(c); }
void storage_compacted(NtrCpu* c) {
    if (!live().looked) return;
    live().ledger.hint(Hint::Compacted, {Box::Storage, 0});
    look(guest(c));
}

void used(NtrCpu* c) {
    Live& l = live();
    if (!l.looked) return;
    look(guest(c));
    l.ledger.expect_end(0, "used", l.frame);
}

void spawned(NtrCpu* c, uint32_t pos, uint32_t at) {
    Live& l = live();
    if (!l.looked) return;
    const uint32_t table = ntr_rd32(c, kItemTablePtr);
    if (!in_ram(table)) return;
    if (const auto it = item(guest(c), table, ntr_rd16(c, at + 4), ntr_rd16(c, at + 2), ntr_rd8(c, at))) {
        if (l.gift) l.ledger.appeared(tile(c, pos), *it, l.frame, std::time(nullptr));  // (ours: it has an ID where it lies)
        else l.ledger.offer(tile(c, pos), *it, l.frame);
        look(guest(c));
    }
}

void throwing(NtrCpu* c) {
    used(c);
    if (!live().throwing++) live().thrown_at = live().frame;
}

void thrown(NtrCpu* c) {
    Live& l = live();
    if (!l.throwing) return;
    look_now(c);
    // A stack in the bag is counted down in place, some frames before anything else is called: what left during the throw
    // and did not land was used (unless the leader went down meanwhile).
    if (!--l.throwing && !l.defeated && l.looked) l.ledger.expect_end_between("used", l.thrown_at, l.frame);
}

namespace {
// New items nothing says otherwise about: picked up while a pickup runs, else unknown.
Origin base_origin() {
    if (live().gift) return *live().gift;  // (a failed add of ours must not lose it)
    return live().picking ? Origin{"floor_pickup"} : Origin{};
}
}  // namespace

void picking(uint32_t pos) {
    Live& l = live();
    l.picking = pos;
    l.ledger.new_items_come_from(base_origin());
}

void no_held(uint32_t lr) { live().no_held_lr = lr; }

// Before a call that adds items: the call site says where they come from.
void adding_from(NtrCpu* c) {
    if (!live().looked) return;
    look_now(c);
    uint32_t lr = c->r[14];
    if (lr >= kBagWrappers && lr < kBagWrappersEnd) lr = live().no_held_lr;
    const CallSite* s = site(lr);
    if (!s || is_end_type(s->type)) return;
    Origin o{s->type, s->detail};
    // What comes out of a box records which box it was: the item that has just left.
    if (const auto left = live().ledger.waiting(); s->type == "box" && !left.empty()) o.detail = "box " + left.back();
    live().ledger.new_items_come_from(std::move(o));
}
void added_to(NtrCpu* c) {
    look_now(c);
    live().ledger.new_items_come_from(base_origin());
}

void next_items_from(NtrCpu* c, Origin origin) {
    if (!live().looked) return;
    look_now(c);
    live().gift = origin;
    live().ledger.new_items_come_from(std::move(origin));
}
void items_done(NtrCpu* c) {
    if (!live().looked) return;
    live().gift.reset();
    added_to(c);
}

// Before a call that removes items: the call site may say what happens to them.
void removing(NtrCpu* c) {
    Live& l = live();
    if (!l.looked) return;
    if (const CallSite* s = site(c->r[14]); s && is_end_type(s->type)) {
        look_now(c);
        l.ledger.expect_end(0, s->type, l.frame);
    }
}

// The pickup adds the item to the bag before it takes it off the floor: free it here, so the bag claims its ID.
void adding(NtrCpu* c) {
    Live& l = live();
    adding_from(c);
    if (!l.looked || !l.picking) return;
    const auto it = l.ledger.places().find(tile(c, l.picking));
    if (it == l.ledger.places().end()) return;
    l.lifted.emplace(it->first, it->second.item);
    l.ledger.lift(l.lifted->first, l.frame);
}

void added(NtrCpu* c, bool ok) {
    Live& l = live();
    added_to(c);
    if (!l.lifted) return;
    if (!ok) {  // (no room: it stays on the floor)
        l.ledger.offer(l.lifted->first, l.lifted->second, l.frame);
        look_now(c);
    }
    l.lifted.reset();
}

void lifting(NtrCpu* c, uint32_t pos) {
    Live& l = live();
    if (!l.looked) return;
    l.ledger.lift(tile(c, pos), l.frame);
    look(guest(c));
}

namespace {
bool is_leader(NtrCpu* c, uint32_t entity) {
    const uint32_t monster = in_ram(entity) ? ntr_rd32(c, entity + kEntityMonster) : 0;
    return in_ram(monster) && ntr_rd8(c, monster + kMonsterLeader);
}
}  // namespace

void fainting(NtrCpu* c, uint32_t entity) {
    Live& l = live();
    if (!l.looked || !is_leader(c, entity)) return;
    look(guest(c));
    l.defeated = true;
    l.ledger.vanished_as("lost");
}

void fainted(NtrCpu* c, uint32_t entity) {
    Live& l = live();
    if (!l.defeated || !is_leader(c, entity) || ntr_rd32(c, entity) != kEntityTypeMonster) return;  // (gone: defeated)
    if (int16_t(ntr_rd16(c, ntr_rd32(c, entity + kEntityMonster) + kMonsterHp)) <= 0) return;
    l.defeated = false;  // (revived)
    l.ledger.vanished_as("");
}

}  // namespace ledger

// Guest hooks (hooks.txt "Item ledger"): a look right after every mover of items, so that nested and repeated moves each
// resolve on their own. They only read.
extern "C" void eos_ledger_look(NtrCpu* c, const uint32_t*) { ledger::look_now(c); }
// RemoveEmptyItems(items, count): most removals zero a bag slot and close the gap with it. Before: the gap shows which item
// left. After: the rest moved up in order.
extern "C" void eos_ledger_look_before(NtrCpu* c) {
    ledger::look_now(c);
    ledger::removing(c);
}
extern "C" void eos_ledger_compacted(NtrCpu* c, const uint32_t* entry) { ledger::compacted(c, entry[0]); }
// MaybeUpdateStorage closes the storage's gaps: the gap shows which item left, then the rest moved up in order.
extern "C" void eos_ledger_storage_compacting(NtrCpu* c) { ledger::storage_compacting(c); }
extern "C" void eos_ledger_storage_compacted(NtrCpu* c, const uint32_t*) { ledger::storage_compacted(c); }
// RemoveUsedItem: what vanishes during it was used.
extern "C" void eos_ledger_use(NtrCpu* c) { ledger::used(c); }
// The floor: SpawnItem(pos, item, flag), RemoveGroundItem(pos, flag); a throw uses its item (unless it lands).
extern "C" void eos_ledger_spawned(NtrCpu* c, const uint32_t* entry) {
    if (c->r[0]) ledger::spawned(c, entry[0], entry[1]);
}
extern "C" void eos_ledger_lift(NtrCpu* c) { ledger::lifting(c, c->r[0]); }
// HandleFaint(fainted, ...): the leader's defeat loses what vanishes from then on.
extern "C" void eos_ledger_fainting(NtrCpu* c) {
    ledger::fainting(c, c->r[0]);
    invasion::fainting(c, c->r[0]);
    bounty::fainting(c, c->r[0]);
}
extern "C" void eos_ledger_fainted(NtrCpu* c, const uint32_t* entry) {
    ledger::fainted(c, entry[0]);
    invasion::fainted(c, entry[0]);
    bounty::fainted(c, entry[0]);
}
// TryLeaderItemPickUp(pos, ...), TryNonLeaderItemPickUp(entity) (its tile: the position at entity + 4) and AddItemToBag.
extern "C" void eos_ledger_picking_entity(NtrCpu* c) { ledger::picking(c->r[0] + 4); }
extern "C" void eos_ledger_picking(NtrCpu* c) { ledger::picking(c->r[0]); }
extern "C" void eos_ledger_picked(NtrCpu*, const uint32_t*) { ledger::picking(0); }
extern "C" void eos_ledger_adding(NtrCpu* c) { ledger::adding(c); }
extern "C" void eos_ledger_added(NtrCpu* c, const uint32_t*) { ledger::added(c, c->r[0] != 0); }
// UseThrowableItem: what leaves was used, unless it lands.
extern "C" void eos_ledger_throwing(NtrCpu* c) { ledger::throwing(c); }
extern "C" void eos_ledger_thrown(NtrCpu* c, const uint32_t*) { ledger::thrown(c); }
// The adds and removes whose callers say where items come from and go to (ledger_origins.txt).
extern "C" void eos_ledger_no_held(NtrCpu* c) { ledger::no_held(c->r[14]); }
extern "C" void eos_ledger_storing(NtrCpu* c) { ledger::adding_from(c); }
extern "C" void eos_ledger_stored(NtrCpu* c, const uint32_t*) { ledger::added_to(c); }
extern "C" void eos_ledger_removing(NtrCpu* c) { ledger::removing(c); }
