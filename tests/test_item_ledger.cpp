// The item ledger (game/src/item_ledger.cpp): every item the player owns keeps one ID while the game moves it about.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "item_ledger.hpp"
#include "item_ledger_store.hpp"
#include "ledger_origins.hpp"

using namespace ledger;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAIL: %s\n", what), failures++;
}
Ledger make() {
    static int n = 0;
    return Ledger([] { return "i" + std::to_string(++n); });
}
constexpr uint16_t kBerry = 70, kOther = 71, kSpike = 5;
Item berry() { return {kBerry, 0, 1, false}; }
Item other() { return {kOther, 0, 1, false}; }
Item spikes(uint16_t n) { return {kSpike, n, 1, true}; }
Place bag(uint32_t i) { return {Box::Bag, i}; }
Place storage(uint32_t i) { return {Box::Storage, i}; }
const std::vector<Box> kBag{Box::Bag}, kBoth{Box::Bag, Box::Storage};

std::string id_at(const Ledger& l, Place p) {
    const auto it = l.places().find(p);
    return it == l.places().end() || it->second.units.empty() ? "" : it->second.units[0];
}
std::string origin_of(const Ledger& l, const std::string& id) { return l.events().at(l.records().at(id).event).origin.type; }
std::vector<std::string> all_units(const Ledger& l) {
    std::vector<std::string> v;
    for (const auto& [p, e] : l.places()) v.insert(v.end(), e.units.begin(), e.units.end());
    return v;
}
void no_duplicates(const Ledger& l, const char* what) {
    const auto v = all_units(l);
    check(std::set<std::string>(v.begin(), v.end()).size() == v.size(), what);
}
// A bag with three identical berries.
Ledger three(std::string& a, std::string& b, std::string& c) {
    Ledger l = make();
    l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}, {bag(2), berry()}}, 1, 100);
    a = id_at(l, bag(0)), b = id_at(l, bag(1)), c = id_at(l, bag(2));
    return l;
}
}  // namespace

int main() {
    {   // a_gift_on_the_floor_has_an_id (an invasion reward dropped for a full bag: not a natural floor item)
        Ledger l = make();
        l.context(3, 2, "run");
        const Place tile{Box::Floor, 5};
        l.new_items_come_from({"invader_reward", "invasion x"});
        l.appeared(tile, berry(), 10, 100);
        l.new_items_come_from({});
        const auto id = id_at(l, tile);
        check(!id.empty() && origin_of(l, id) == "invader_reward", "the reward on the floor has an ID and its origin");
        const auto changes = l.take_changes();
        check(changes.size() == 1 && changes[0].type == Change::New && changes[0].to == tile, "told as new on its tile");
        l.lift(tile, 20);
        l.observe(kBag, {{bag(0), berry()}}, 21, 101);
        check(id_at(l, bag(0)) == id, "picked up, it is the same item");
    }
    {   // first_sight_is_unknown
        Ledger l = make();
        l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}}, 1, 100);
        const auto a = id_at(l, bag(0)), b = id_at(l, bag(1));
        check(!a.empty() && !b.empty() && a != b, "first sight: two IDs");
        check(origin_of(l, a) == "unknown" && origin_of(l, b) == "unknown", "first sight: unknown origin");
        const auto ch = l.take_changes();
        check(ch.size() == 2 && ch[0].type == Change::New && ch[0].origin == "unknown" && ch[0].to == bag(0), "first sight: two new changes");
        check(l.take_changes().empty(), "changes are taken once");
        no_duplicates(l, "first sight: no duplicates");
    }
    {   // remove_middle_of_identical
        std::string a, b, c;
        Ledger l = three(a, b, c);
        l.hint(Hint::RemovedCompact, bag(1));
        l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}}, 2, 100);
        l.settle(2 + Ledger::kSettleFrames);
        check(id_at(l, bag(0)) == a && id_at(l, bag(1)) == c, "remove middle: A and C stay");
        check(l.records().at(b).state == "lost_track", "remove middle: B lost track");
        no_duplicates(l, "remove middle: no duplicates");
    }
    {   // in_place_removal
        std::string a, b, c;
        Ledger l = three(a, b, c);
        l.hint(Hint::RemovedInPlace, bag(1));
        l.observe(kBag, {{bag(0), berry()}, {bag(2), berry()}}, 2, 100);
        check(id_at(l, bag(0)) == a && id_at(l, bag(2)) == c, "in place: A and C keep their places");
    }
    {   // use_sets_state
        std::string a, b, c;
        Ledger l = three(a, b, c);
        l.take_changes();
        l.hint(Hint::RemovedCompact, bag(1));
        l.expect_end(kBerry, "used", 2);
        l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}}, 2, 100);
        l.settle(2 + Ledger::kSettleFrames);
        check(l.records().at(b).state == "used", "use: B used");
        bool ended = false;
        for (const auto& ch : l.take_changes()) ended |= ch.type == Change::End && ch.id == b && ch.state == "used" && ch.from == bag(1);
        check(ended, "use: end change names the last place");
    }
    {   // deposit_keeps_id
        Ledger l = make();
        l.observe(kBoth, {{bag(0), berry()}}, 1, 100);
        const auto a = id_at(l, bag(0));
        l.observe(kBoth, {}, 2, 100);
        l.settle(3);
        l.observe(kBoth, {{storage(0), berry()}}, 7, 100);
        check(id_at(l, storage(0)) == a, "deposit: same ID in storage");
        check(l.records().at(a).state == "held", "deposit: held");
    }
    {   // sort_keeps_relative_order
        Ledger l = make();
        l.observe(kBag, {{bag(0), berry()}, {bag(1), other()}, {bag(2), berry()}}, 1, 100);
        const auto a = id_at(l, bag(0)), x = id_at(l, bag(1)), b = id_at(l, bag(2));
        l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}, {bag(2), other()}}, 2, 100);
        check(id_at(l, bag(0)) == a && id_at(l, bag(1)) == b && id_at(l, bag(2)) == x, "sort: A, B, X");
        no_duplicates(l, "sort: no duplicates");
    }
    {   // stack_split_and_merge
        Ledger l = make();
        l.observe(kBag, {{bag(0), spikes(10)}}, 1, 100);
        auto units = all_units(l);
        const std::set<std::string> ten(units.begin(), units.end());
        check(ten.size() == 10, "stack: ten IDs");
        l.observe(kBag, {{bag(0), spikes(6)}, {bag(1), spikes(4)}}, 2, 100);
        units = all_units(l);
        check(std::set<std::string>(units.begin(), units.end()) == ten && units.size() == 10, "stack split: same ten");
        check(l.places().at(bag(1)).units.size() == 4, "stack split: four in the second");
        l.observe(kBag, {{bag(0), spikes(10)}}, 3, 100);
        units = all_units(l);
        check(std::set<std::string>(units.begin(), units.end()) == ten && units.size() == 10, "stack merge: same ten");
    }
    {   // stack_throw_one
        Ledger l = make();
        l.observe(kBag, {{bag(0), spikes(10)}}, 1, 100);
        l.expect_end(kSpike, "used", 2);
        l.observe(kBag, {{bag(0), spikes(9)}}, 2, 100);
        l.settle(2 + Ledger::kSettleFrames);
        int used = 0;
        for (const auto& [id, r] : l.records()) used += r.state == "used";
        check(all_units(l).size() == 9 && used == 1, "throw one: nine held, one used");
    }
    {   // new_item_takes_origin
        Ledger l = make();
        l.expect_origin(kBerry, Origin{"shop"}, 1);
        l.observe(kBag, {{bag(0), berry()}}, 1, 100);
        check(origin_of(l, id_at(l, bag(0))) == "shop", "new item: origin shop");
    }
    {   // failed_add_leaves_nothing
        Ledger l = make();
        l.expect_origin(kBerry, Origin{"shop"}, 1);
        l.observe(kBag, {}, 1, 100);
        l.settle(1 + Ledger::kSettleFrames);
        check(l.records().empty(), "failed add: no phantom item");
        l.observe(kBag, {{bag(0), berry()}}, 40, 100);
        check(origin_of(l, id_at(l, bag(0))) == "unknown", "failed add: origin does not stick");
    }
    {   // nested_hint_applies_once
        std::string a, b, c;
        Ledger l = three(a, b, c);
        l.hint(Hint::RemovedCompact, bag(0));
        const Snapshot two{{bag(0), berry()}, {bag(1), berry()}};
        l.observe(kBag, two, 2, 100);
        l.hint(Hint::RemovedCompact, bag(0));
        l.observe(kBag, two, 2, 100);
        check(id_at(l, bag(0)) == b && id_at(l, bag(1)) == c, "nested hint: applied once");
    }
    {   // uncovered_box_untouched
        Ledger l = make();
        l.observe(kBoth, {{bag(0), berry()}, {storage(0), other()}}, 1, 100);
        const auto x = id_at(l, storage(0));
        l.observe(kBag, {}, 2, 100);
        check(id_at(l, storage(0)) == x && id_at(l, bag(0)).empty(), "uncovered box: storage unchanged");
    }
    {   // compaction_keeps_identical_order: the game zeroes an item, then closes the gap
        std::string a, b, c;
        Ledger l = three(a, b, c);
        l.observe(kBag, {{bag(1), berry()}, {bag(2), berry()}}, 2, 100);
        l.hint(Hint::Compacted, bag(0));
        l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}}, 2, 100);
        check(id_at(l, bag(0)) == b && id_at(l, bag(1)) == c, "compaction: B, C in order");
    }
    {   // any_kind_end: "what vanishes now was used", without knowing its kind
        std::string a, b, c;
        Ledger l = three(a, b, c);
        l.expect_end(0, "used", 5);
        l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}}, 5, 100);
        l.observe(kBag, {{bag(0), berry()}}, 6, 100);
        l.settle(6 + Ledger::kSettleFrames);
        check(l.records().at(c).state == "used", "any kind: vanished in that frame: used");
        check(l.records().at(b).state == "lost_track", "any kind: vanished later: not used");
    }
    const Place tile{Box::Floor, 12 | 34 << 16};
    {   // floor_put: an offered tile takes the ID that left the bag, in either order of the two
        for (const bool offer_first : {true, false}) {
            std::string a, b, c;
            Ledger l = three(a, b, c);
            if (offer_first) {
                l.offer(tile, berry(), 5);
                l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}, {bag(2), berry()}}, 5, 100);
                check(!l.places().count(tile), "floor: nothing free yet, nothing placed");
            }
            l.hint(Hint::RemovedInPlace, bag(2));
            l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}}, 6, 100);
            if (!offer_first) l.offer(tile, berry(), 6);
            l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}}, 7, 100);
            check(l.places().count(tile) && l.places().at(tile).units == std::vector<std::string>{c}, "floor: the ID is on the tile");
            l.lift(tile, 400);
            l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}, {bag(2), berry()}}, 400, 100);
            check(id_at(l, bag(2)) == c && !l.places().count(tile), "floor: picked up: the same ID");
            check(l.records().size() == 3, "floor: nothing minted");
        }
    }
    {   // floor_natural: a spawn nobody gave anything to gets no ID, and the offer goes stale
        std::string a, b, c;
        Ledger l = three(a, b, c);
        l.offer(tile, berry(), 5);
        l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}, {bag(2), berry()}}, 5, 100);
        l.settle(5 + Ledger::kSettleFrames);
        l.hint(Hint::RemovedInPlace, bag(2));
        l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}}, 100, 100);
        check(!l.places().count(tile) && l.records().size() == 3, "natural spawn: no ID, stale offer gone");
    }
    {   // floor_left: what is still on the floor when it is left behind ends as lost
        std::string a, b, c;
        Ledger l = three(a, b, c);
        l.offer(tile, berry(), 5);
        l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}}, 5, 100);
        l.leave_floor(900);
        l.settle(900 + Ledger::kSettleFrames);
        check(l.records().at(c).state == "lost" && !l.places().count(tile), "floor left: lost");
    }
    {   // context_and_fallback: new events carry the run; after a defeat, what vanishes is lost
        std::string a, b, c;
        Ledger l = three(a, b, c);
        l.context(7, 3, "run1");
        l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}, {bag(2), berry()}, {bag(3), berry()}}, 5, 100);
        const Origin o = l.events().at(l.records().at(id_at(l, bag(3))).event).origin;
        check(o.dungeon == 7 && o.floor == 3 && o.run == "run1", "context: dungeon, floor, run");
        l.vanished_as("lost");
        l.observe(kBag, {{bag(0), berry()}}, 500, 100);
        l.settle(500 + Ledger::kSettleFrames);
        check(l.records().at(c).state == "lost", "defeat: lost");
    }
    {   // parse_origins: comments, a detail with spaces, a bad line named by number
        const auto sites = parse_origins("# comment\n\nmain 0200F928 gift  \nov019 0238A140 shop Kecleon, in town # trailing\n");
        check(sites.size() == 2 && sites[0].module == "main" && sites[0].lr == 0x0200F928 && sites[0].type == "gift" &&
                  sites[0].detail.empty(), "origins: a plain line");
        check(sites.size() == 2 && sites[1].module == "ov019" && sites[1].type == "shop" && sites[1].detail == "Kecleon, in town",
              "origins: detail with spaces");
        check(origin_for(sites, 0x0238A140, 19) == &sites[1] && !origin_for(sites, 0x0238A140, 29), "origins: by module");
        check(origin_for(sites, 0x0200F928, -1) == &sites[0] && !origin_for(sites, 0x0200F92C, -1), "origins: by address");
        for (const char* bad : {"main 0200F928\n", "main zz shop\n", "main 0200F928 stolen\n"}) {
            try {
                parse_origins(std::string("# one\n") + bad);
                check(false, "origins: bad line rejected");
            } catch (const std::runtime_error& e) {
                check(std::string(e.what()).find("line 2") != std::string::npos, "origins: the bad line's number");
            }
        }
    }
    {   // default_origin: while the game is doing something, new items come from it
        Ledger l = make();
        l.new_items_come_from(Origin{"floor_pickup"});
        l.observe(kBag, {{bag(0), berry()}}, 1, 100);
        l.new_items_come_from({});
        l.observe(kBag, {{bag(0), berry()}, {bag(1), other()}}, 2, 100);
        check(origin_of(l, id_at(l, bag(0))) == "floor_pickup" && origin_of(l, id_at(l, bag(1))) == "unknown", "default origin");
    }
    {   // waiting: what just left is named until it is claimed or settled
        std::string a, b, c;
        Ledger l = three(a, b, c);
        l.hint(Hint::RemovedInPlace, bag(2));
        l.observe(kBag, {{bag(0), berry()}, {bag(1), berry()}}, 5, 100);
        check(l.waiting() == std::vector<std::string>{c}, "waiting: the item that left");
        l.settle(5 + Ledger::kSettleFrames);
        check(l.waiting().empty(), "waiting: settled");
    }
    {   // ended_between: what vanished during a stretch (a flight, longer than the settle time) ended that way
        Ledger l = make();
        l.observe(kBag, {{bag(0), spikes(2)}, {bag(1), berry()}}, 1, 100);
        const auto s2 = l.places().at(bag(0)).units[1], x = id_at(l, bag(1));
        l.observe(kBag, {{bag(0), spikes(1)}, {bag(1), berry()}}, 11, 100);
        l.expect_end_between("used", 10, 200);
        l.observe(kBag, {{bag(0), spikes(1)}}, 201, 100);
        l.settle(300);
        check(l.records().at(s2).state == "used", "ended between: the thrown unit");
        check(l.records().at(x).state == "lost_track", "ended between: not what vanished afterwards");
    }
    {   // revision: moves only when what state() returns does
        Ledger l = make();
        auto last = l.revision();
        const auto moved = [&] { return std::exchange(last, l.revision()) != l.revision(); };
        l.observe(kBag, {{bag(0), spikes(2)}}, 1, 100);
        check(moved(), "revision: new items");
        l.observe(kBag, {{bag(0), spikes(2)}}, 2, 100);
        l.settle(2);
        l.context(0, 0, "");
        check(!moved(), "revision: the same again is no change");
        l.observe(kBag, {{bag(0), spikes(1)}}, 3, 100);
        check(moved(), "revision: a smaller stack");
        l.settle(3 + Ledger::kSettleFrames);
        check(moved(), "revision: an end");
        l.observe(kBag, {{bag(0), Item{kSpike, 1, 3, true}}}, 40, 100);
        check(moved(), "revision: other flags");
        l.context(7, 1, "run");
        check(moved(), "revision: a run");
        l.lift(bag(0), 41);
        check(moved(), "revision: a lift");
        l.restore(State{});
        check(moved(), "revision: restore");
        l.observe(kBag, {{bag(0), berry()}}, 50, 100);
        l.observe(kBag, {}, 51, 100);
        moved();
        l.offer({Box::Floor, 3}, berry(), 52);
        l.observe(kBag, {}, 52, 100);
        check(moved(), "revision: a tile claims what had left");
    }
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("skypc-ledger-test-" + random_id());
    fs::create_directories(dir);
    const fs::path file = dir / "game.sav.ledger";
    {   // round_trip
        Ledger l = make();
        l.expect_origin(kBerry, Origin{"shop", "Kecleon, in town", 3, 7, "run1"}, 1);
        l.observe(kBoth, {{bag(0), berry()}, {storage(5), spikes(3)}}, 1, 1234);
        Store s;
        check(s.load(file) && !s.newest(), "round trip: a missing file is an empty store");
        l.context(7, 3, "run9");
        s.commit("aaaa", l.state());
        check(s.write(file), "round trip: written");
        Store r;
        check(r.load(file), "round trip: loaded");
        check(r.find("aaaa") && *r.find("aaaa") == l.state(), "round trip: same state");
        check(r.find("aaaa")->run == "run9" && r.find("aaaa")->dungeon == 7, "round trip: run kept");
    }
    {   // reload_older_save
        Ledger l = make();
        l.observe(kBag, {{bag(0), berry()}}, 1, 100);
        const auto a = id_at(l, bag(0));
        Store s;
        s.commit("h1", l.state());
        l.expect_end(kBerry, "used", 2);
        l.observe(kBag, {}, 2, 100);
        l.settle(2 + Ledger::kSettleFrames);
        s.commit("h2", l.state());
        fs::remove(file);
        check(s.write(file), "reload: written");
        Store r;
        check(r.load(file), "reload: loaded");
        check(r.find("h2")->records.at(a).state == "used" && r.find("h2")->places.empty(), "reload: h2 has A used");
        Ledger back = make();
        back.restore(*r.find("h1"));
        check(back.records().at(a).state == "held" && id_at(back, bag(0)) == a, "reload: h1 has A held and placed");
        check(back.take_changes().empty(), "reload: restoring is not a change");
    }
    {   // unknown_hash_uses_newest_then_reconciles
        Ledger l = make();
        l.observe(kBag, {{bag(0), berry()}, {bag(1), other()}}, 1, 100);
        const auto a = id_at(l, bag(0)), x = id_at(l, bag(1));
        Store s;
        s.commit("h1", l.state());
        check(!s.find("zzzz") && s.newest(), "unknown hash: only newest");
        Ledger back = make();
        back.restore(*s.newest());
        back.observe(kBag, {{bag(0), berry()}, {bag(1), spikes(1)}}, 100, 100);
        back.settle(100 + Ledger::kSettleFrames);
        check(id_at(back, bag(0)) == a, "unknown hash: matching item keeps its ID");
        check(origin_of(back, id_at(back, bag(1))) == "unknown", "unknown hash: new item unknown");
        check(back.records().at(x).state == "lost_track", "unknown hash: missing item lost track");
        no_duplicates(back, "unknown hash: no duplicates");
    }
    {   // truncated_file, garbage_file, newer_version
        Ledger l = make();
        l.observe(kBag, {{bag(0), berry()}}, 1, 100);
        Store s;
        s.commit("h1", l.state());
        check(s.write(file), "bad files: written");
        std::string good;
        {
            std::ifstream in(file, std::ios::binary);
            good.assign(std::istreambuf_iterator<char>(in), {});
        }
        std::string newer = good;
        newer.replace(0, newer.find('\n'), "skypc-ledger 3");
        const std::pair<const char*, std::string> cases[] = {
            {"truncated", good.substr(0, good.size() / 2)}, {"garbage", "\x01\x02 not a ledger\n"}, {"newer version", newer}};
        for (const auto& [name, text] : cases) {
            const fs::path bad = dir / "game.sav.ledger.bad";
            fs::remove(bad);
            std::ofstream(file, std::ios::binary) << text;
            Store r;
            check(!r.load(file), name);
            check(fs::exists(bad) && !fs::exists(file), "bad file: kept aside");
            check(!r.newest(), "bad file: empty store");
        }
    }
    {   // keeps_16
        Ledger l = make();
        l.observe(kBag, {{bag(0), berry()}}, 1, 100);
        Store s;
        for (int i = 0; i < 20; ++i) s.commit("k" + std::to_string(i), l.state());
        check(!s.find("k3") && s.find("k4") && s.find("k19"), "keeps 16: the oldest four are gone");
        const uint8_t one[] = {1, 2, 3};
        check(save_hash(one).size() == 16 && save_hash(one) != save_hash(std::span<const uint8_t>(one, 2)), "save hash");
    }
    {   // snapshots_do_not_repeat_every_state: the file grows with the items, not with items x snapshots
        Ledger l = make();
        Snapshot now;
        for (uint32_t i = 0; i < 500; ++i) now[storage(i)] = berry();
        l.observe(kBoth, now, 1, 100);
        Store s;
        for (uint32_t i = 0; i < 16; ++i) {
            now[bag(i)] = other();
            l.observe(kBoth, now, 2 + i, 100);
            s.commit("g" + std::to_string(i), l.state());
        }
        check(s.write(file), "growth: written");
        std::ifstream in(file, std::ios::binary);
        size_t states = 0;
        for (std::string line; std::getline(in, line);) states += line.rfind("T ", 0) == 0;
        check(states <= 516, "growth: one state line per item plus what changed");
    }
    {   // snapshots_stay_exact: an abandoned timeline, a rewritten snapshot and dropped old ones
        Ledger l = make();
        l.observe(kBag, {{bag(0), berry()}, {bag(1), other()}}, 1, 100);
        Store s;
        const State h1 = l.state();
        s.commit("h1", h1);
        l.expect_end(kBerry, "used", 2);
        l.observe(kBag, {{bag(1), other()}, {bag(2), spikes(2)}}, 2, 100);
        l.settle(2 + Ledger::kSettleFrames);
        const State h2 = l.state();
        s.commit("h2", h2);
        l.restore(h1);
        l.observe(kBag, {{bag(0), berry()}, {bag(1), other()}, {bag(3), berry()}}, 100, 100);
        const State h3 = l.state();
        s.commit("h3", h3);
        const auto exact = [&](const Store& x, const char* hash, const State& want) { return x.find(hash) && *x.find(hash) == want; };
        const auto both = [&](const char* what) {
            check(s.write(file), what);
            Store r;
            check(r.load(file), what);
            check(exact(s, "h2", h2) && exact(s, "h3", h3) && exact(r, "h2", h2) && exact(r, "h3", h3), what);
        };
        both("exact: after an abandoned timeline");
        check(exact(s, "h1", h1), "exact: the first one");
        s.commit("h1", h1);  // (taken out of the middle of the list, put at the end)
        both("exact: after a rewrite");
        check(exact(s, "h1", h1) && *s.newest() == h1, "exact: rewritten is newest");
        for (int i = 0; i < 12; ++i) s.commit("x" + std::to_string(i), h3);
        s.commit("x13", h1);
        both("exact: with 16 kept");
        s.commit("x14", h3);  // (h2 is the oldest now and goes)
        check(!s.find("h2") && exact(s, "h3", h3) && exact(s, "x14", h3), "exact: after dropping the oldest");
        s.commit("x14", h2);  // (the newest rewritten)
        s.commit("x15", h2);
        check(exact(s, "x14", h2) && exact(s, "x15", h2) && exact(s, "x13", h1), "exact: after rewriting the newest");
    }
    {   // version_1_file: the first format listed every state in every snapshot
        std::ofstream(file, std::ios::binary) << "skypc-ledger 1\nE e 5 0 0 - unknown\nR a 70 e\nR b 70 e\n"
                                                 "S h1\nP 0 0 70 0 1 0 1 a\nT a held\n"
                                                 "S h2\nP 0 0 70 0 1 0 1 b\nT b held\nend\n";
        Store r;
        check(r.load(file), "version 1: loaded");
        check(r.find("h1") && r.find("h1")->records.count("a") && !r.find("h1")->records.count("b"), "version 1: h1");
        check(r.find("h2") && r.find("h2")->records.count("b") && !r.find("h2")->records.count("a"), "version 1: h2");
    }
    {   // one_item_in_two_places: such a file is damaged (loading it would break the ledger during play)
        std::ofstream(file, std::ios::binary) << "skypc-ledger 1\nE e 5 0 0 - unknown\nR a 70 e\n"
                                                 "S h1\nP 0 0 70 0 1 0 1 a\nP 0 1 70 0 1 0 1 a\nT a held\nend\n";
        Store r;
        check(!r.load(file), "one item in two places: rejected");
    }
    fs::remove_all(dir);
    if (!failures) std::puts("item ledger: ok");
    return failures ? 1 : 0;
}
