#include "item_ledger.hpp"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <random>
#include <utility>

namespace ledger {

namespace {
bool covers(std::span<const Box> covered, Box b) { return std::find(covered.begin(), covered.end(), b) != covered.end(); }
size_t units_of(const Item& i) { return i.stack ? i.quantity : 1; }
}  // namespace

void Ledger::hint(Hint h, Place p) {
    if (h != Hint::None) hints_.push_back({h, p});
}

void Ledger::expect_origin(uint16_t kind, Origin o, uint64_t frame) { origins_.push_back({kind, std::move(o), frame}); }
void Ledger::expect_end(uint16_t kind, const std::string& state, uint64_t frame) { ends_.push_back({kind, state, frame, frame}); }
void Ledger::expect_end_between(const std::string& state, uint64_t from, uint64_t to) { ends_.push_back({0, state, from, to}); }

void Ledger::offer(Place p, Item item, uint64_t frame) { offers_.push_back({p, item, frame}); }

void Ledger::appeared(Place p, Item item, uint64_t, int64_t time) {
    const size_t need = units_of(item);
    if (!need || places_.count(p)) return;
    Entry& e = places_[p] = Entry{item, {}};
    const std::string event = new_event(time, item.kind);
    for (size_t i = 0; i < need; ++i) e.units.push_back(new_unit(item.kind, event, p));
    ++revision_;
}

std::string Ledger::new_event(int64_t time, uint16_t kind) {
    Origin o = default_origin_;
    for (auto x = origins_.begin(); x != origins_.end(); ++x) {
        if (x->kind != kind) continue;
        o = x->origin;
        origins_.erase(x);
        break;
    }
    if (o.run.empty() && !run_.empty()) o.dungeon = dungeon_, o.floor = floor_, o.run = run_;
    const std::string id = ids_();
    events_[id] = Event{id, o, time};
    return id;
}

std::string Ledger::new_unit(uint16_t kind, const std::string& event, Place p) {
    const std::string id = ids_();
    records_[id] = Record{id, kind, event, "held"};
    where_[id] = p;
    changes_.push_back({Change::New, id, kind, {}, p, events_.at(event).origin.type, {}});
    return id;
}

void Ledger::lift(Place p, uint64_t frame) {
    std::erase_if(offers_, [&](const Offer& o) { return o.place == p; });
    const auto it = places_.find(p);
    if (it == places_.end()) return;
    to_limbo(it->second.units, frame);
    places_.erase(it);
    ++revision_;
}

void Ledger::leave_floor(uint64_t) {
    offers_.clear();
    for (auto it = places_.lower_bound({Box::Floor, 0}); it != places_.end() && it->first.box == Box::Floor;) {
        for (const auto& id : it->second.units) {
            Record& r = records_.at(id);
            r.state = "lost";
            where_.erase(id);
            changes_.push_back({Change::End, id, r.kind, it->first, {}, {}, r.state});
        }
        it = places_.erase(it);
        ++revision_;
    }
}

void Ledger::context(uint16_t dungeon, uint8_t floor, std::string run) {
    if (dungeon != dungeon_ || run != run_) ++revision_;
    dungeon_ = dungeon;
    floor_ = floor;
    run_ = std::move(run);
}

bool Ledger::box_differs(Box box, const Snapshot& now) const {
    auto a = places_.lower_bound({box, 0});
    auto b = now.lower_bound({box, 0});
    for (;; ++a, ++b) {
        const bool end_a = a == places_.end() || a->first.box != box, end_b = b == now.end() || b->first.box != box;
        if (end_a || end_b) return end_a != end_b;
        if (a->first != b->first || !(a->second.item == b->second)) return true;
    }
}

void Ledger::to_limbo(const std::vector<std::string>& units, uint64_t frame) {
    for (const auto& id : units) limbo_.push_back({id, frame});
}

void Ledger::apply_hints(std::span<const Box> covered, const Snapshot& now, uint64_t frame) {
    std::vector<Pending> later;
    for (const Pending& h : hints_) {
        if (!covers(covered, h.place.box)) {
            later.push_back(h);
            continue;
        }
        if (!box_differs(h.place.box, now)) continue;
        if (h.hint == Hint::Compacted) {
            std::vector<Entry> kept;
            for (auto n = places_.lower_bound({h.place.box, 0}); n != places_.end() && n->first.box == h.place.box;) {
                kept.push_back(std::move(n->second));
                n = places_.erase(n);
            }
            for (uint32_t i = 0; i < kept.size(); ++i) {
                for (const auto& id : kept[i].units) put(id, {h.place.box, i});
                places_.emplace(Place{h.place.box, i}, std::move(kept[i]));
            }
            continue;
        }
        const auto it = places_.find(h.place);
        if (it == places_.end()) continue;
        to_limbo(it->second.units, frame);
        places_.erase(it);
        if (h.hint != Hint::RemovedCompact) continue;
        // The entries after it close the gap.
        std::vector<std::pair<Place, Entry>> moved;
        for (auto n = places_.upper_bound(h.place); n != places_.end() && n->first.box == h.place.box;) {
            moved.emplace_back(Place{n->first.box, n->first.index - 1}, std::move(n->second));
            n = places_.erase(n);
        }
        for (auto& [p, e] : moved) {
            for (const auto& id : e.units) put(id, p);
            places_.emplace(p, std::move(e));
        }
    }
    hints_ = std::move(later);
}

void Ledger::put(const std::string& id, Place p) {
    const auto w = where_.find(id);
    if (w != where_.end() && w->second != p) changes_.push_back({Change::Move, id, records_.at(id).kind, w->second, p, {}, {}});
    where_[id] = p;
}

void Ledger::observe(std::span<const Box> covered, const Snapshot& now, uint64_t frame, int64_t time) {
    for (const Box b : covered)
        if (box_differs(b, now)) {  // (anything this call can change shows as a difference here)
            ++revision_;
            break;
        }
    apply_hints(covered, now, frame);

    // Units that are free to be somewhere else, per kind: first from the places that changed (in their old order, so identical
    // items keep their relative order), then those still waiting from before.
    std::map<uint16_t, std::deque<std::string>> pool;
    std::map<Place, size_t> wanted;  // places that need more units
    for (auto it = places_.begin(); it != places_.end();) {
        if (!covers(covered, it->first.box)) {
            ++it;
            continue;
        }
        const auto n = now.find(it->first);
        Entry& e = it->second;
        if (n != now.end() && n->second.kind == e.item.kind && n->second.stack == e.item.stack) {
            e.item = n->second;
            const size_t need = units_of(e.item);
            if (e.units.size() > need) {
                for (size_t i = need; i < e.units.size(); ++i) pool[e.item.kind].push_back(e.units[i]);
                e.units.resize(need);
            } else if (e.units.size() < need) {
                wanted[it->first] = need;
            }
            ++it;
            continue;
        }
        for (const auto& id : e.units) pool[e.item.kind].push_back(id);
        it = places_.erase(it);
    }
    for (const auto& [p, item] : now) {
        if (!covers(covered, p.box) || places_.count(p)) continue;
        places_[p] = Entry{item, {}};
        wanted[p] = units_of(item);
    }
    const size_t waiting = limbo_.size();
    std::map<std::string, uint64_t> since;
    for (size_t i = 0; i < waiting; ++i) {
        pool[records_.at(limbo_[i].id).kind].push_back(limbo_[i].id);
        since[limbo_[i].id] = limbo_[i].since;
    }
    limbo_.clear();

    std::map<uint16_t, std::string> event_for;  // one event per kind per observe
    for (const auto& [p, need] : wanted) {
        Entry& e = places_.at(p);
        const uint16_t kind = e.item.kind;
        auto& free = pool[kind];
        while (e.units.size() < need) {
            if (!free.empty()) {
                const std::string id = free.front();
                free.pop_front();
                records_.at(id).state = "held";
                put(id, p);
                e.units.push_back(id);
                continue;
            }
            auto ev = event_for.find(kind);
            if (ev == event_for.end()) ev = event_for.emplace(kind, new_event(time, kind)).first;
            e.units.push_back(new_unit(kind, ev->second, p));
        }
    }
    for (auto o = offers_.begin(); o != offers_.end();) {
        auto& free = pool[o->item.kind];
        const size_t need = units_of(o->item);
        if (places_.count(o->place) || !need || free.size() < need) {
            ++o;
            continue;
        }
        Entry& e = places_[o->place] = Entry{o->item, {}};
        for (size_t i = 0; i < need; ++i) {
            records_.at(free.front()).state = "held";
            put(free.front(), o->place);
            e.units.push_back(free.front());
            free.pop_front();
        }
        ++revision_;
        o = offers_.erase(o);
    }
    for (auto& [kind, free] : pool)
        for (const auto& id : free) {
            const auto s = since.find(id);
            limbo_.push_back({id, s != since.end() ? s->second : frame});
        }
}

void Ledger::settle(uint64_t frame) {
    std::vector<Limbo> keep;
    for (const Limbo& l : limbo_) {
        if (frame < l.since + kSettleFrames) {
            keep.push_back(l);
            continue;
        }
        Record& r = records_.at(l.id);
        r.state = fallback_.empty() ? "lost_track" : fallback_;
        for (auto x = ends_.begin(); x != ends_.end(); ++x) {
            const uint64_t apart = x->frame > l.since ? x->frame - l.since : l.since - x->frame;
            if (x->kind ? x->kind != r.kind || apart > kSettleFrames : l.since < x->frame || l.since > x->last) continue;
            r.state = x->state;
            if (x->kind) ends_.erase(x);  // (a kind-less one covers everything that vanished in its frame)
            break;
        }
        const Place last = where_.at(l.id);
        ++revision_;
        where_.erase(l.id);
        changes_.push_back({Change::End, l.id, r.kind, last, {}, {}, r.state});
    }
    limbo_ = std::move(keep);
    std::erase_if(offers_, [&](const Offer& x) { return frame >= x.frame + kSettleFrames; });
    std::erase_if(origins_, [&](const ExpectOrigin& x) { return frame >= x.frame + kSettleFrames; });
    // (an end's item may vanish up to kSettleFrames after the call that announced it, and is settled that long after)
    std::erase_if(ends_, [&](const ExpectEnd& x) { return frame >= x.last + 2 * kSettleFrames; });
}

void Ledger::restore(State s) {
    places_ = std::move(s.places);
    records_ = std::move(s.records);
    events_ = std::move(s.events);
    dungeon_ = s.dungeon;
    floor_ = 0;
    run_ = std::move(s.run);
    fallback_.clear();
    default_origin_ = {};
    offers_.clear();
    where_.clear();
    limbo_.clear();
    hints_.clear();
    origins_.clear();
    ends_.clear();
    changes_.clear();
    ++revision_;
    for (const auto& [p, e] : places_)
        for (const auto& id : e.units) where_[id] = p;
    for (auto& [id, r] : records_)
        if (r.state == "held" && !where_.count(id)) r.state = "lost_track";
}

std::vector<Change> Ledger::take_changes() { return std::exchange(changes_, {}); }

std::string random_id() {
    static std::random_device rd;
    char s[33];
    std::snprintf(s, sizeof s, "%08x%08x%08x%08x", unsigned(rd()), unsigned(rd()), unsigned(rd()), unsigned(rd()));
    return s;
}

}  // namespace ledger
