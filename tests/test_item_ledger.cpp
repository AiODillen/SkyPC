// The item ledger (game/src/item_ledger.cpp): every item the player owns keeps one ID while the game moves it about.
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "item_ledger.hpp"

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
    if (!failures) std::puts("item ledger: ok");
    return failures ? 1 : 0;
}
