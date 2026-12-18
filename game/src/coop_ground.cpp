// Co-op in town (docs/COOP.md "Town"): each guest's own Pokemon walks the ground maps beside the host's hero. A guest's
// actor is placed with the game's own function and given the hero's control, so the game's movement and walls apply; the
// control reads that player's pad instead (directions and B only: talking, menus and exits stay player 1's).
#include "coop.hpp"
#include "ntr/recomp.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace cfie {
std::atomic<uint32_t> coop_ground_pad[4]{};
bool seamless = false;
bool coop_hide_partner = true;
}

namespace {
constexpr uint32_t kGroundState = 0x02325838;  // ov11 GROUND_STATE_PTRS: +4 = the 24 live actors
constexpr uint32_t kActorSize = 0x250, kKind = 2, kSpecies = 0xA, kHalfX = 0x14, kHalfY = 0x18, kAttributes = 0x128,
                   kControl = 0x12C, kRole = 0x150, kBox = 0x15C, kHanger = 6, kActorAnimation = 0x18C;
constexpr uint32_t kFollowId = 0x328, kFollowActor = 0x32C;  // partner follow data: who is followed
constexpr uint32_t kPlaceActor = 0x022F8818, kDeleteActor = 0x022F8F18;
constexpr uint32_t kScriptVars = 0x022AB9EC;  // SCRIPT_VARS_VALUES (+0x34: GROUND_MAP)
constexpr uint32_t kCameras = 0x02389D38, kCameraSize = 0x54;
// The hero's attributes (0x03000743) without 0x100, being in other actors' way (a guest never blocks a doorway or the
// story's actors), and 0x400. Kept: 0x1 controlled, 0x40 walls, 0x200 objects.
constexpr uint32_t kGuestAttributes = 0x03000243;
constexpr int kFirstId = 0x16;  // entity ids of the "unit NPCs": one per guest

struct Guest {
    int actor = -1;     // its slot in the live actor list
    int away = 0;       // frames without free walking
    int32_t x = 0, y = 0;  // where it stood last, and on which map: it comes back there
    int map = -1;
};
Guest guests[4];
uint32_t placing = 0;  // species of the actor being placed (the lookup hook gives it)
uint16_t placing_id = 0;
uint32_t controlling = 0;  // the actor whose control is running
uint32_t borrowed[2] = {};  // camera targets to give back after the camera update (0: none; else actor + 1)
bool others_here = false;  // another player's actor stands on this map (the partner is not drawn then: hide_ground_actor)
int since_free = 1000;     // ground frames since the game let the player walk the hero (not in scenes or talk)

// Seamless: what the main thread knows of the others, and what it may tell them of this player.
std::mutex shared;
coop::Walker others[4], own;
uint64_t own_frame = 0;
uint32_t hero_held = 0;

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

// The ground map shown (the script variable the game keeps it in).
int map_now(NtrCpu* c) { return int16_t(ntr_rd16(c, kScriptVars + 0x34)); }

void centre(NtrCpu* c, uint32_t actor, int32_t& x, int32_t& y) {
    x = (int32_t(ntr_rd32(c, actor + kBox)) + int32_t(ntr_rd32(c, actor + kBox + 8))) / 2;
    y = (int32_t(ntr_rd32(c, actor + kBox + 4)) + int32_t(ntr_rd32(c, actor + kBox + 12))) / 2;
}

void remove(NtrCpu* c, Guest& g) {
    uint32_t regs[16];
    std::memcpy(regs, c->r, sizeof regs);
    call(c, kDeleteActor, uint32_t(g.actor), 0, 0, 0);
    std::memcpy(c->r, regs, sizeof regs);
    g.actor = -1;
}

void move_to(NtrCpu* c, uint32_t a, int32_t cx, int32_t cy) {
    const int32_t hx = int32_t(ntr_rd32(c, a + kHalfX)), hy = int32_t(ntr_rd32(c, a + kHalfY));
    ntr_wr32(c, a + kBox, uint32_t(cx - hx)), ntr_wr32(c, a + kBox + 4, uint32_t(cy - hy));
    ntr_wr32(c, a + kBox + 8, uint32_t(cx + hx)), ntr_wr32(c, a + kBox + 12, uint32_t(cy + hy));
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
    ntr_wr32(c, a + kAttributes, kGuestAttributes);
    ntr_wr16(c, a + kHanger, uint16_t(half(c, hero + kHanger)));  // (without one the game does not move an actor)
    ntr_wr8(c, a + kHanger + 2, ntr_rd8(c, hero + kHanger + 2));  // sector
    ntr_wr32(c, a + kControl, 1);
    int32_t cx, cy;
    centre(c, hero, cx, cy);
    cx += k == 1 ? -0x600 : k == 2 ? 0x600 : 0;  // a few pixels aside, still where the hero fits (nobody blocks anybody)
    cy += k == 3 ? 0x400 : 0;
    if (guests[k].map == map_now(c)) cx = guests[k].x, cy = guests[k].y;
    move_to(c, a, cx, cy);
    if (std::getenv("EOS_COOP_TRACE")) std::fprintf(stderr, "coop: town: player %d placed (actor %d, species %u)\n", k + 1, i, species);
}
}  // namespace

namespace {
// Seamless: the others who walk on this map get an actor that walks as they press and stands where they stand.
void walk_others(NtrCpu* c, uint32_t hero) {
    coop::Walker seen[4];
    {
        std::lock_guard<std::mutex> lock(shared);
        ++own_frame;
        own.free = hero != 0;
        own.map = map_now(c);
        if (hero) {
            centre(c, hero, own.x, own.y);
            own.species = ntr_rd16(c, hero + kSpecies);
            own.held = hero_held;
        }
        for (int k = 1; k < 4; ++k) seen[k] = others[k];
    }
    for (int k = 1; k < 4; ++k) {
        Guest& g = guests[k];
        const coop::Walker& w = seen[k];
        uint32_t a = g.actor >= 0 ? actor_at(c, g.actor) : 0;
        if (a && half(c, a + kKind) != kFirstId + k - 1) g.actor = -1, a = 0;
        const bool show = w.free && w.species && w.map == map_now(c);
        cfie::coop_ground_pad[k].store(show ? w.held : 0, std::memory_order_relaxed);
        if (!hero || !show) {  // (this player's own scene or menu: after a moment, nobody else is in it)
            if (a && ++g.away > (hero ? 0 : 20)) remove(c, g);
            continue;
        }
        g.away = 0;
        if (!a) {
            g.map = -1;
            place(c, k, w.species, hero);
            a = g.actor >= 0 ? actor_at(c, g.actor) : 0;
            if (a) move_to(c, a, w.x, w.y);
            continue;
        }
        int32_t x, y;
        centre(c, a, x, y);
        const int32_t off = std::abs(x - w.x) + std::abs(y - w.y);
        if (off > 24 * 256 || (!(w.held & 0xF0) && off > 256)) move_to(c, a, w.x, w.y);
        if (static unsigned n = 0; ++n % 120 == 0 && std::getenv("EOS_COOP_TRACE"))
            std::fprintf(stderr, "seamless: map %d other %d at %d,%d (said %d,%d)\n", w.map, k, x >> 8, y >> 8, w.x >> 8, w.y >> 8);
    }
    if (static unsigned n = 0; hero && ++n % 120 == 0 && std::getenv("EOS_COOP_TRACE")) {
        int32_t x, y;
        centre(c, hero, x, y);
        std::fprintf(stderr, "seamless: map %d own %d,%d\n", map_now(c), x >> 8, y >> 8);
    }
}
}  // namespace

namespace coop {
void set_other(int index, const Walker& w) {
    std::lock_guard<std::mutex> lock(shared);
    if (index > 0 && index < 4) others[index] = w;
}

Walker own_walker(uint64_t& frame) {
    std::lock_guard<std::mutex> lock(shared);
    frame = own_frame;
    return own;
}

namespace {
// Once per ground frame, the town part: the guests' actors.
void walk_town(NtrCpu* c) {
    if (since_free < 1000) ++since_free;
    const uint32_t hero = since_free <= 3 ? walking_hero(c) : 0;
    if (cfie::seamless) return walk_others(c, hero);
    if (static unsigned n = 0; hero && ++n % 120 == 0 && std::getenv("EOS_COOP_TRACE"))
        for (int k = 1; k < cfie::coop_players; ++k)
            if (const uint32_t a = guests[k].actor >= 0 ? actor_at(c, guests[k].actor) : 0) {
                int32_t hx, hy, gx, gy;
                centre(c, hero, hx, hy), centre(c, a, gx, gy);
                std::fprintf(stderr, "coop: town: map %d hero %d,%d player %d %d,%d\n", map_now(c), hx >> 8, hy >> 8, k + 1, gx >> 8, gy >> 8);
            }
    for (int k = 1; k < cfie::coop_players; ++k) {
        Guest& g = guests[k];
        const uint32_t species = character_species(k);
        uint32_t a = g.actor >= 0 ? actor_at(c, g.actor) : 0;
        if (a && half(c, a + kKind) != kFirstId + k - 1) g.actor = -1, a = 0;  // (the map changed)
        if (!hero) {  // a scene or a menu: after a moment the guests step out of it
            if (a && ++g.away > 20) remove(c, g);
            continue;
        }
        g.away = 0;
        if (a) centre(c, a, g.x, g.y), g.map = map_now(c);
        if (!a && species) place(c, k, species, hero);
    }
}
}  // namespace

// Once per ground frame. The partner is hidden while another player's actor is on the map: they leave it (after a moment)
// in scenes, talk and menus, which brings the partner back, as the scripts and cutscenes need it.
void ground_walk(NtrCpu* c) {
    others_here = false;
    if (!cfie::coop && !cfie::seamless) return;
    walk_town(c);
    for (int k = 1; k < 4; ++k)
        if (const uint32_t a = guests[k].actor >= 0 ? actor_at(c, guests[k].actor) : 0; a && half(c, a + kKind) == kFirstId + k - 1)
            others_here = true;
}

// The ground sprite cull hook: `animation` is the sprite's animation (actor + 0x18C). The partner is the actor with role 1
// (the hero's is 0, the guests' and the townspeople's -1; read from the running game, EU).
bool hide_ground_actor(NtrCpu* c, uint32_t animation) {
    static int last = -1;  // (trace) 1 hidden, 0 shown
    const uint32_t base = ntr_rd32(c, kGroundState + 4), actor = animation - kActorAnimation;
    if (base < 0x02000000 || actor < base || (actor - base) % kActorSize || (actor - base) / kActorSize >= 24) return false;
    if (half(c, actor + kKind) < 0 || half(c, actor + kRole) != 1) return false;
    const bool hide = others_here && cfie::coop_hide_partner;
    if (int(hide) != last && std::getenv("EOS_COOP_TRACE")) std::fprintf(stderr, "coop: partner %s\n", hide ? "hidden" : "shown");
    last = hide;
    return hide;
}

// Online, each player's screen follows their own Pokemon in town: for the length of the game's camera update a camera
// that follows the hero follows this player's actor instead (ov11 cameras: +0 kind 2 = an actor, +4 which).
void ground_camera_done(NtrCpu* c) {
    for (uint32_t i = 0; i < 2; ++i)
        if (borrowed[i]) ntr_wr32(c, kCameras + i * kCameraSize + 4, borrowed[i] - 1), borrowed[i] = 0;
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
    if (!cfie::coop && !cfie::seamless) return;
    const int k = player_of(c, controlling);
    if (!k) {  // (the pad is only read while walking is allowed)
        if (controlling == walking_hero(c)) {
            since_free = 0;
            std::lock_guard<std::mutex> lock(shared);
            hero_held = ntr_rd16(c, c->r[13] + 6) & 0xF2u;
        }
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

extern "C" void eos_coop_ground_camera(NtrCpu* c) {  // before the ground cameras' update
    const int k = cfie::coop_view;
    if (!cfie::coop || k < 1 || k >= 4 || guests[k].actor < 0) return;
    const uint32_t mine = actor_at(c, guests[k].actor), hero = walking_hero(c);
    if (!mine || !hero || half(c, mine + kKind) != kFirstId + k - 1) return;
    for (uint32_t i = 0; i < 2; ++i) {
        const uint32_t camera = kCameras + i * kCameraSize;
        const uint32_t target = ntr_rd32(c, camera + 4);
        if (ntr_rd32(c, camera) != 2 || int16_t(target) != half(c, hero)) continue;
        borrowed[i] = target + 1;
        ntr_wr32(c, camera + 4, uint32_t(guests[k].actor));
    }
}
