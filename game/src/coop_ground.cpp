// Co-op in town (docs/COOP.md "Town"): each guest's own Pokemon walks the ground maps beside the host's hero. A guest's
// actor is placed with the game's own function and given the hero's control, so the game's movement and walls apply; the
// control reads that player's pad instead (directions and B only: talking, menus and exits stay player 1's).
#include "coop.hpp"
#include "ntr/recomp.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace cfie {
std::atomic<uint32_t> coop_ground_pad[4]{};
}

namespace {
constexpr uint32_t kGroundState = 0x02325838;  // ov11 GROUND_STATE_PTRS: +4 = the 24 live actors
constexpr uint32_t kActorSize = 0x250, kKind = 2, kSpecies = 0xA, kHalfX = 0x14, kHalfY = 0x18, kAttributes = 0x128,
                   kControl = 0x12C, kRole = 0x150, kBox = 0x15C, kHanger = 6;
constexpr uint32_t kFollowId = 0x328, kFollowActor = 0x32C;  // partner follow data: who is followed
constexpr uint32_t kPlaceActor = 0x022F8818, kDeleteActor = 0x022F8F18;
constexpr uint32_t kPlayerAttributes = 0x03000743;
constexpr int kFirstId = 0x16;  // entity ids of the "unit NPCs": one per guest

struct Guest {
    int actor = -1;     // its slot in the live actor list
    int away = 0;       // frames without free walking
};
Guest guests[4];
uint32_t placing = 0;  // species of the actor being placed (the lookup hook gives it)
uint16_t placing_id = 0;
uint32_t controlling = 0;  // the actor whose control is running
int since_free = 1000;     // ground frames since the game let the player walk the hero (not in scenes or talk)

uint32_t actor_at(NtrCpu* c, int i) {
    const uint32_t base = ntr_rd32(c, kGroundState + 4);
    return base >= 0x02000000 && base < 0x02400000 ? base + kActorSize * uint32_t(i) : 0;
}
int16_t half(NtrCpu* c, uint32_t a) { return int16_t(ntr_rd16(c, a)); }

// Which player's actor this is (1-3), or 0.
int player_of(NtrCpu* c, uint32_t actor) {
    for (int k = 1; k < 4; ++k)
        if (guests[k].actor >= 0 && actor_at(c, guests[k].actor) == actor && half(c, actor + kKind) == kFirstId + k - 1) return k;
    return 0;
}

// The hero while the player walks it, or 0.
uint32_t walking_hero(NtrCpu* c) {
    for (int i = 0; i < 24; ++i) {
        const uint32_t a = actor_at(c, i);
        if (a && half(c, a + kKind) >= 0 && half(c, a + kRole) == 0 && ntr_rd32(c, a + kControl) == 1) return a;
    }
    return 0;
}

void call(NtrCpu* c, uint32_t fn, uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3) {
    c->r[0] = r0, c->r[1] = r1, c->r[2] = r2, c->r[3] = r3;
    ntr_call(c, fn);
}

void place(NtrCpu* c, int k, uint32_t species, uint32_t hero) {
    uint32_t regs[16];
    std::memcpy(regs, c->r, sizeof regs);
    c->r[13] = (c->r[13] - 0x40) & ~7u;
    const uint32_t sp = c->r[13], entry = sp + 0x10;
    for (uint32_t i = 0; i < 0x30; i += 4) ntr_wr32(c, sp + i, 0);  // (sp[0]: the stack argument)
    placing = species, placing_id = uint16_t(kFirstId + k - 1);
    ntr_wr16(c, entry, placing_id);
    ntr_wr8(c, entry + 2, 0);  // facing
    call(c, kPlaceActor, 0xFFFFFFFFu, entry, 0, 0);
    const int i = int32_t(c->r[0]);
    placing = 0;
    std::memcpy(c->r, regs, sizeof regs);
    const uint32_t a = i >= 0 && i < 24 ? actor_at(c, i) : 0;
    if (!a) return;
    guests[k].actor = i;
    ntr_wr32(c, a + kAttributes, kPlayerAttributes);
    ntr_wr16(c, a + kHanger, uint16_t(half(c, hero + kHanger)));  // (without one the game does not move an actor)
    ntr_wr8(c, a + kHanger + 2, ntr_rd8(c, hero + kHanger + 2));  // sector
    ntr_wr32(c, a + kControl, 1);
    const int32_t cx = (int32_t(ntr_rd32(c, hero + kBox)) + int32_t(ntr_rd32(c, hero + kBox + 8))) / 2;
    const int32_t cy = (int32_t(ntr_rd32(c, hero + kBox + 4)) + int32_t(ntr_rd32(c, hero + kBox + 12))) / 2 + 0x1000 * k;  // just below
    const int32_t hx = int32_t(ntr_rd32(c, a + kHalfX)), hy = int32_t(ntr_rd32(c, a + kHalfY));
    ntr_wr32(c, a + kBox, uint32_t(cx - hx)), ntr_wr32(c, a + kBox + 4, uint32_t(cy - hy));
    ntr_wr32(c, a + kBox + 8, uint32_t(cx + hx)), ntr_wr32(c, a + kBox + 12, uint32_t(cy + hy));
    if (std::getenv("EOS_COOP_TRACE")) std::fprintf(stderr, "coop: town: player %d placed (actor %d, species %u)\n", k + 1, i, species);
}
}  // namespace

namespace coop {
// Once per ground frame.
void ground_walk(NtrCpu* c) {
    if (!cfie::coop) return;
    if (since_free < 1000) ++since_free;
    const uint32_t hero = since_free <= 3 ? walking_hero(c) : 0;
    for (int k = 1; k < cfie::coop_players; ++k) {
        Guest& g = guests[k];
        const uint32_t species = character_species(k);
        uint32_t a = g.actor >= 0 ? actor_at(c, g.actor) : 0;
        if (a && half(c, a + kKind) != kFirstId + k - 1) g.actor = -1, a = 0;  // (the map changed)
        if (!hero) {  // a scene or a menu: after a moment the guests step out of it
            if (a && ++g.away > 20) {
                uint32_t regs[16];
                std::memcpy(regs, c->r, sizeof regs);
                call(c, kDeleteActor, uint32_t(g.actor), 0, 0, 0);
                std::memcpy(c->r, regs, sizeof regs);
                g.actor = -1;
            }
            continue;
        }
        g.away = 0;
        if (!a && species) place(c, k, species, hero);
    }
}

void ground_reset() {
    for (Guest& g : guests) g = {};
}
}  // namespace coop

extern "C" void eos_coop_guest_species(NtrCpu* c, const uint32_t* args) {  // after the entity -> species lookup
    if (!placing) return;
    ntr_wr16(c, args[0], placing_id);
    ntr_wr16(c, args[1], uint16_t(placing));
}

extern "C" void eos_coop_ground_control(NtrCpu* c) {  // the actor control, on entry: r0 = actor + 0x12C
    controlling = c->r[0] - kControl;
}

extern "C" void eos_coop_ground_buttons(NtrCpu* c) {  // after its pad reads: held at sp+6, pressed at sp+4
    if (!cfie::coop) return;
    const int k = player_of(c, controlling);
    if (!k) {  // (the pad is only read while walking is allowed)
        if (controlling == walking_hero(c)) since_free = 0;
        return;
    }
    constexpr uint32_t kWalk = 0xF0 | 0x2;  // directions and B
    ntr_wr16(c, c->r[13] + 6, uint16_t(cfie::coop_ground_pad[k].load(std::memory_order_relaxed) & kWalk));
    ntr_wr16(c, c->r[13] + 4, 0);
    // The partner follows whoever was controlled last; that stays the hero.
    const uint32_t follow = ntr_rd32(c, kGroundState), hero = walking_hero(c);
    if (hero && follow >= 0x02000000 && follow < 0x02400000) {
        ntr_wr16(c, follow + kFollowId, uint16_t(half(c, hero)));
        ntr_wr32(c, follow + kFollowActor, hero);
    }
}
