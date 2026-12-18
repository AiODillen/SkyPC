// Co-op mode (docs/COOP.md, coop.hpp).
// Camera: in co-op the dungeon camera's position sits between the two players (EOS_COOP_CAMERA_SLOT=N: team slot N, for
// tests) while the camera target (display_data::camera_target, read by many checks) stays the leader.
#include <mutex>
#include <vector>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>

#include "coop.hpp"
#include <algorithm>
#include <cstring>
#include "ntr/recomp.h"

namespace cfie {
bool coop = false;
std::atomic<int> coop_acting_slot{-1};
std::atomic<bool> coop_enemy_in_view{false};
std::atomic<int> coop_request_pass{0};
std::atomic<bool> coop_input_phase{false};
std::atomic<unsigned> coop_acts_mask{0};
}  // namespace cfie

namespace cfie {
int coop_view = -1;
std::atomic<unsigned> coop_dungeons{0};
int coop_players = 2;
int coop_scaling = 35;
}

namespace {
constexpr uint32_t kDungeonPtr = 0x02354138, kLeaderPtr = 0x0235415C;
constexpr uint32_t kTeamEntities = 0x12B28;  // dungeon + this: the team's 4 entity pointers

// Camera mode: 0 = the game's own, 1-3 = team slot N (testing), 4 = between team slots 0 and 1 (the two players; the
// co-op default). EOS_COOP_CAMERA_SLOT=N|mid overrides it.
constexpr int kCameraBetween = 4, kOwnView = 5;
int16_t game_camera_x = 0, game_camera_y = 0;  // the position UpdateCamera would have stored
int16_t game_tile_x = 0, game_tile_y = 0;      // the game's camera tile, while a function draws with one's own
int16_t own_tile_x = 0, own_tile_y = 0;        // the tile of this player's camera
bool drawing = false;

// Bags (docs/COOP.md "Bags"): the game's bag functions all go through one pointer (game_state_values::current_bag_ptr).
// Another player's turn points it at a bag of that player's own, made in the dungeon's memory and gone with it.
constexpr uint32_t kGameStatePtr = 0x020AFF70, kCurrentBag = 900, kBagSize = 300, kMemAlloc = 0x02001170;
uint32_t guest_bags = 0, host_bag = 0;  // 0: not in a co-op dungeon

void use_bag(NtrCpu* c, int slot) {
    const uint32_t state = ntr_rd32(c, kGameStatePtr);
    if (!state || !cfie::coop) return;
    if (!guest_bags) {
        uint32_t regs[16];
        std::memcpy(regs, c->r, sizeof regs);
        c->r[0] = 3 * kBagSize;
        c->r[1] = 0;
        ntr_call(c, kMemAlloc);
        const uint32_t made = c->r[0];
        std::memcpy(c->r, regs, sizeof regs);
        if (made < 0x02000000 || made >= 0x02400000) return;
        for (uint32_t i = 0; i < 3 * kBagSize; i += 4) ntr_wr32(c, made + i, 0);
        if (std::getenv("EOS_TEST_GUEST_ITEM"))  // testing: an Oran Berry in every guest's bag
            for (uint32_t k = 0; k < 3; ++k) ntr_wr8(c, made + k * kBagSize, 1), ntr_wr16(c, made + k * kBagSize + 4, 70);
        guest_bags = made;
        host_bag = ntr_rd32(c, state + kCurrentBag);
    }
    ntr_wr32(c, state + kCurrentBag, slot > 0 ? guest_bags + kBagSize * uint32_t(slot - 1) : host_bag);
}
bool asking = false;  // inside coop::any_view
int camera_mode() {
    if (cfie::coop_view >= 0) return kOwnView;
    static const int env = [] {
        const char* s = std::getenv("EOS_COOP_CAMERA_SLOT");
        if (!s) return -1;
        return std::string_view(s) == "mid" ? kCameraBetween : std::atoi(s);
    }();
    if (env >= 0) return env;
    return cfie::coop ? kCameraBetween : 0;
}

uint32_t team_monster(NtrCpu* c, uint32_t d, int slot) {
    const uint32_t e = ntr_rd32(c, d + kTeamEntities + 4u * uint32_t(coop::seat(slot)));
    return e && ntr_rd32(c, e) == 1 ? e : 0;  // (entity type 1 = monster)
}

// In UpdateCamera r5 = the camera target. Where the camera goes instead of the target: tile (x, y) and pixel position
// (entity +0xC/+0x10 units, 1/256 px). False = the game's own.
struct CameraAt { int tile_x, tile_y, px, py; };
bool camera_at(NtrCpu* c, CameraAt& at) {
    const int mode = camera_mode();
    if (mode <= 0 || mode > kOwnView) return false;
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d) return false;
    // (team control makes the member whose turn it is the leader, while the camera stays on the one before: for a view of
    // one's own, a camera on either player counts. Panning to anything else stays the game's.)
    if (c->r[5] != ntr_rd32(c, kLeaderPtr) &&
        !(mode == kOwnView && coop::owner(c, c->r[5]) >= 0))
        return false;
    auto read = [&](uint32_t e) {
        return CameraAt{int16_t(ntr_rd16(c, e + 4)), int16_t(ntr_rd16(c, e + 6)), int32_t(ntr_rd32(c, e + 0xC)),
                        int32_t(ntr_rd32(c, e + 0x10))};
    };
    if (mode != kCameraBetween) {
        const uint32_t e = team_monster(c, d, mode == kOwnView ? cfie::coop_view : mode);
        if (!e) return false;
        at = read(e);
        return true;
    }
    const uint32_t a = team_monster(c, d, 0), b = team_monster(c, d, 1);
    if (!a || !b) return false;
    const CameraAt p = read(a), q = read(b);
    at = {(p.tile_x + q.tile_x) / 2, (p.tile_y + q.tile_y) / 2, (p.px + q.px) / 2, (p.py + q.py) / 2};
    return true;
}

// Which player's place `entity` has (0-3; by seat, coop::seat), or -1: not on the team.
int team_slot(NtrCpu* c, uint32_t entity) {
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d || !entity) return -1;
    for (int i = 0; i < 4; i++)
        if (ntr_rd32(c, d + kTeamEntities + 4u * uint32_t(coop::seat(i))) == entity) return i;
    return -1;
}
}  // namespace

namespace coop {
void own_room(NtrCpu* c, uint32_t& room) {
    if (cfie::coop_view < 0) return;
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    const uint32_t e = d ? team_monster(c, d, cfie::coop_view) : 0;
    if (!e) return;
    const int x = int16_t(ntr_rd16(c, e + 4)), y = int16_t(ntr_rd16(c, e + 6));
    if (x < 0 || y < 0 || x >= 56 || y >= 32) return;
    const uint32_t tile = ntr_rd32(c, d + uint32_t(y) * 0xE0 + uint32_t(x) * 4 + 0xD2E4);  // (GetTile's table)
    if (tile) room = ntr_rd8(c, tile + 7);
}

int any_view(NtrCpu* c, uint32_t function) {
    if (cfie::coop_view < 0 || drawing || asking) return 0;
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d) return 0;
    const uint32_t disp = d + 0x1A21C;
    // (what display_data holds of a camera: tile, pixel position, target)
    struct View { uint16_t tile_x, tile_y, px, py; uint32_t target; };
    const auto half = [&](uint32_t at) { return uint16_t(ntr_rd16(c, at)); };
    const View was{half(disp), half(disp + 2), half(disp + 8), half(disp + 10), ntr_rd32(c, disp + 0x10)};
    const auto set = [&](const View& v) {
        ntr_wr16(c, disp, v.tile_x), ntr_wr16(c, disp + 2, v.tile_y);
        ntr_wr16(c, disp + 8, v.px), ntr_wr16(c, disp + 10, v.py);
        ntr_wr32(c, disp + 0x10, v.target);
    };
    uint32_t regs[16], result = 0;
    std::memcpy(regs, c->r, sizeof regs);
    for (int slot = -1; slot < cfie::coop_players && !(result & 0xFF); ++slot) {
        View v{was.tile_x, was.tile_y, uint16_t(game_camera_x), uint16_t(game_camera_y), was.target};
        if (slot >= 0) {
            const uint32_t e = team_monster(c, d, slot);
            if (!e) continue;
            v = {half(e + 4), half(e + 6), uint16_t((int32_t(ntr_rd32(c, e + 0xC)) >> 8) - 0x80),
                 uint16_t((int32_t(ntr_rd32(c, e + 0x10)) >> 8) - 0x6C), e};
        }
        set(v);
        std::memcpy(c->r, regs, sizeof regs);
        asking = true;
        ntr_call(c, function);
        asking = false;
        result = c->r[0];
    }
    set(was);
    std::memcpy(c->r, regs, sizeof regs);
    c->r[0] = result;
    return 1;
}

int owner(NtrCpu* c, uint32_t entity) {
    if (!cfie::coop) return -1;
    const int slot = team_slot(c, entity);
    return slot >= 0 && slot < cfie::coop_players ? slot : -1;
}

void note_leader_frame(NtrCpu* c) {
    switch_to(c, ntr_rd32(c, kLeaderPtr));
    if (!cfie::coop) return;
    // (the turn indicator: a player's turn is open; as the first player's begins, who has a turn in this fraction)
    if (!cfie::coop_input_phase.exchange(true, std::memory_order_relaxed) && cfie::coop_acting_slot.load(std::memory_order_relaxed) == 0)
        cfie::coop_acts_mask.store(fraction_acts(c), std::memory_order_relaxed);
    turns::loop_top(c);
    const bool seen = enemy_in_view(c);
    if (cfie::coop_enemy_in_view.exchange(seen, std::memory_order_relaxed) != seen && std::getenv("EOS_COOP_TRACE"))
        std::fprintf(stderr, "coop: enemy %s (frame %u)\n", seen ? "in view" : "gone", ntr_rd32(c, 0x022A3E8C));
}

void switch_to(NtrCpu* c, uint32_t entity) {
    const int slot = cfie::coop ? team_slot(c, entity) : -1;
    use_bag(c, slot < cfie::coop_players ? slot : 0);
    const bool changed = cfie::coop_acting_slot.exchange(slot, std::memory_order_relaxed) != slot;
    if (changed && slot >= 0) {
        constexpr uint32_t kInput = 0x0237D294;  // DUNGEON_BUTTON_INPUT: +0 held, +2 pressed
        ntr_wr16(c, kInput, 0);
        ntr_wr16(c, kInput + 2, 0);
    }
    if (changed && std::getenv("EOS_COOP_TRACE")) {
        const uint32_t d = ntr_rd32(c, kDungeonPtr);
        int pos[4][2] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}};
        for (int i = 0; i < cfie::coop_players && d; i++)
            if (const uint32_t e = ntr_rd32(c, d + kTeamEntities + 4u * uint32_t(coop::seat(i))))
                pos[i][0] = int16_t(ntr_rd16(c, e + 4)), pos[i][1] = int16_t(ntr_rd16(c, e + 6));
        char more[48] = "";
        for (int i = 2, n = 0; i < cfie::coop_players; i++)
            n += std::snprintf(more + n, sizeof more - n, ", slot %d at %d,%d", i, pos[i][0], pos[i][1]);
        std::fprintf(stderr, "coop: slot %d acts (frame %u), slot 0 at %d,%d, slot 1 at %d,%d%s\n", slot, ntr_rd32(c, 0x022A3E8C),
                     pos[0][0], pos[0][1], pos[1][0], pos[1][1], more);
    }
}
}  // namespace coop

// Simultaneous moves (COOP.md step 2b): the game shows pending moves (DisplayActions) before each leader turn, and team control
// before each member's turn, with a camera move to the member. In co-op player 2's turn skips both: player 1's move stays
// pending, player 2 chooses on the same picture, and both moves (with the AI's) are shown together on player 1's next turn.
static bool player2_turn(NtrCpu* c) {  // (any player but the first)
    return coop::owner(c, ntr_rd32(c, kLeaderPtr)) > 0;
}
extern "C" int eos_coop_skip_display(NtrCpu* c) {  // RunLeaderTurn 0x022ECD48 `bl DisplayActions` (r0 = shown anything)
    if (!player2_turn(c)) return 0;
    c->r[0] = 0;
    return 1;
}
extern "C" int eos_coop_skip_camera(NtrCpu* c) {  // SetLeaderAction 0x022F18E0 `bl TryPointCameraToMonster` (the leader)
    return player2_turn(c) ? 1 : 0;
}

// SetLeaderAction's frame loop, after its top (0x022F1AC4, `jump` to the pass-turn path 0x022F1D48: SetLeaderActionFields(1),
// dungeon::pass_turn): free roam's pass for the acting slot, when main.cpp asked for it (cfie::coop_request_pass).
extern "C" int eos_coop_pass(NtrCpu* c) {
    const int want = cfie::coop_request_pass.load(std::memory_order_relaxed);
    if (!want || !cfie::coop) return 0;
    cfie::coop_request_pass.store(0, std::memory_order_relaxed);
    if (want - 1 != team_slot(c, ntr_rd32(c, kLeaderPtr))) return 0;  // (stale: another slot's turn by now)
    if (std::getenv("EOS_COOP_TRACE")) std::fprintf(stderr, "coop: slot %d passes (frame %u)\n", want - 1, ntr_rd32(c, 0x022A3E8C));
    return 1;
}

// RunFractionalTurn's partner AI loops skip a monster whose "leader" flag (monster +7) is set: a player-owned member is
// skipped the same way, its turns come from its player (eos_tc_partners).
extern "C" void eos_coop_ai_skip_r4(NtrCpu* c) {  // 0x022EC75C `cmp r0, #0` (entity r4)
    if (coop::owner(c, c->r[4]) >= 0) c->r[0] = 1;
}
extern "C" void eos_coop_ai_skip_r7(NtrCpu* c) {  // 0x022EC8FC `cmp r0, #0` (entity r7)
    if (coop::owner(c, c->r[7]) >= 0) c->r[0] = 1;
}


// UpdateCamera (EU 0x022E3874), before each store of the camera's position (r2 = the target's value):
extern "C" void eos_coop_camera_tile_x(NtrCpu* c) {   // 0x022E38FC `strh r2, [r4]`
    // (netplay: the camera's tile stays the game's: what is "on screen" and so how long a turn's animations take is read
    // from it, and both games must agree. Only the pixel position, below, is the player's own.)
    CameraAt at;
    const bool moved = camera_at(c, at);
    own_tile_x = int16_t(moved ? at.tile_x : int(c->r[2]));
    if (moved && cfie::coop_view < 0) c->r[2] = uint32_t(at.tile_x);
}
extern "C" void eos_coop_camera_tile_y(NtrCpu* c) {   // 0x022E3904 `strh r2, [r4, #2]`
    CameraAt at;
    const bool moved = camera_at(c, at);
    own_tile_y = int16_t(moved ? at.tile_y : int(c->r[2]));
    if (moved && cfie::coop_view < 0) c->r[2] = uint32_t(at.tile_y);
}
extern "C" void eos_coop_camera_pixel_x(NtrCpu* c) {  // 0x022E3914 `strh r2, [r4, #8]`
    game_camera_x = int16_t(c->r[2]);
    if (CameraAt at; camera_at(c, at)) c->r[2] = uint32_t((at.px >> 8) - 0x80);
}
extern "C" void eos_coop_camera_pixel_y(NtrCpu* c) {  // 0x022E3924 `strh r2, [r4, #0xa]`
    game_camera_y = int16_t(c->r[2]);
    if (CameraAt at; camera_at(c, at)) c->r[2] = uint32_t((at.py >> 8) - 0x6C);
}

// Netplay: what the game asks about visibility sets how long a turn takes (an attack on screen is animated), so both
// machines, whose cameras differ, must get one answer: yes if the game's camera or either player's would show it. Both
// players then also see what happens around their own Pokemon.
extern "C" int eos_coop_display_entity(NtrCpu* c) {  // ShouldDisplayEntity
    return coop::any_view(c, 0x022E2EB4);
}
extern "C" int eos_coop_minimap_entity(NtrCpu* c) {  // ShouldMinimapDisplayEntity: enemies near either player on the map
    return coop::any_view(c, 0x022E2DD8);
}

// The other way round: what is drawn is decided by this player's camera (the tile too, which otherwise stays the game's),
// or items beside one's own Pokemon would be missing when the other player is far away.
extern "C" void eos_coop_draw_begin(NtrCpu* c) {  // on entry of a function that only draws
    if (cfie::coop_view < 0) return;
    const uint32_t disp = ntr_rd32(c, kDungeonPtr) + 0x1A21C;
    game_tile_x = int16_t(ntr_rd16(c, disp)), game_tile_y = int16_t(ntr_rd16(c, disp + 2));
    ntr_wr16(c, disp, uint16_t(own_tile_x));
    ntr_wr16(c, disp + 2, uint16_t(own_tile_y));
    drawing = true;
}
extern "C" void eos_coop_draw_end(NtrCpu* c, const uint32_t*) {
    if (!drawing) return;
    const uint32_t disp = ntr_rd32(c, kDungeonPtr) + 0x1A21C;
    ntr_wr16(c, disp, uint16_t(game_tile_x));
    ntr_wr16(c, disp + 2, uint16_t(game_tile_y));
    drawing = false;
}

// Fairness (docs/COOP.md): the game expects a hero and a partner; every further player makes enemies tougher and more.
static int coop_scale_percent() {  // 100 = as the game
    return cfie::coop ? 100 + cfie::coop_scaling * std::max(cfie::coop_players - 2, 0) : 100;
}
extern "C" void eos_coop_enemy_hp(NtrCpu* c, const uint32_t*) {  // after SpawnMonster: r0 = the entity
    const int percent = coop_scale_percent();
    const uint32_t e = c->r[0];
    if (percent == 100 || e < 0x02000000 || e >= 0x02400000 || ntr_rd32(c, e) != 1) return;
    const uint32_t m = ntr_rd32(c, e + 0xB4);
    // (+6: not on the team; +8 / +9: an ally or a shopkeeper stay as they are)
    if (!ntr_rd8(c, m + 6) || ntr_rd8(c, m + 8) || ntr_rd8(c, m + 9)) return;
    const int was = int16_t(ntr_rd16(c, m + 0x12));
    const uint16_t now = uint16_t(std::clamp(was * percent / 100, 1, 999));
    ntr_wr16(c, m + 0x12, now);
    ntr_wr16(c, m + 0x10, now);
    if (std::getenv("EOS_COOP_TRACE")) std::fprintf(stderr, "coop: enemy %u hp %d -> %u\n", unsigned(ntr_rd16(c, m + 2)), was, unsigned(now));
}
extern "C" void eos_coop_enemy_density(NtrCpu* c) {  // GenerateFloor, on entry: floor_properties::enemy_density
    const int percent = coop_scale_percent();
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (percent == 100 || !d) return;
    const uint32_t at = d + 0x286B2 + 6;
    const int was = int8_t(ntr_rd8(c, at));  // (negative: that many exactly)
    if (!was) return;
    const int now = std::clamp(was * percent / 100, -127, 127);
    ntr_wr8(c, at, uint8_t(now));
    if (std::getenv("EOS_COOP_TRACE")) std::fprintf(stderr, "coop: enemy density %d -> %d\n", was, now);
}

// One page each in a co-op dungeon (8 items). The host's bag keeps what it holds; it only takes no more beyond a page.
extern "C" void eos_coop_bag_capacity(NtrCpu* c, const uint32_t*) {  // after GetCurrentBagCapacity
    if (guest_bags && c->r[0] > 8) c->r[0] = 8;
}
extern "C" void eos_coop_dungeon_over(NtrCpu* c, const uint32_t* args) {  // after RunDungeon: the host's bag again
    if (const uint32_t state = ntr_rd32(c, kGameStatePtr); state && host_bag) ntr_wr32(c, state + kCurrentBag, host_bag);
    const int32_t end = args[0] ? int32_t(ntr_rd32(c, args[0] + 0xB0)) : 0;  // dungeon_init: 1, 2, 4 = cleared
    coop::ground_reset();  // (the town's actors are made anew)
    coop::restore_team(c, end == 1 || end == 2 || end == 4, guest_bags);
    guest_bags = host_bag = 0;
    coop::run::dungeon_ends(c, args[0]);
}

namespace {
std::vector<uint8_t> waiting;  // items from co-op for the own bag, 6 bytes each
std::mutex waiting_lock;
}  // namespace

namespace coop {
void deliver(const std::vector<uint8_t>& items) {
    const std::lock_guard<std::mutex> hold(waiting_lock);
    waiting = items;
}
std::vector<uint8_t> undelivered() {
    const std::lock_guard<std::mutex> hold(waiting_lock);
    return waiting;
}
void ground_frame(NtrCpu* c) {
    const std::lock_guard<std::mutex> hold(waiting_lock);
    if (waiting.size() < 6) return;
    const uint32_t state = ntr_rd32(c, 0x020AFF70), bag = state ? ntr_rd32(c, state + 900) : 0;  // current_bag_ptr
    if (!bag) return;
    uint32_t regs[16];
    std::memcpy(regs, c->r, sizeof regs);
    ntr_call(c, 0x0200EE2C);  // GetCurrentBagCapacity
    const uint32_t room = std::min<uint32_t>(c->r[0], 50);
    std::memcpy(c->r, regs, sizeof regs);
    for (uint32_t i = 0; i < room && waiting.size() >= 6; ++i) {
        if (ntr_rd8(c, bag + 6 * i) & 1) continue;
        for (uint32_t b = 0; b < 6; ++b) ntr_wr8(c, bag + 6 * i + b, waiting[b]);
        ntr_wr8(c, bag + 6 * i + 1, 0);  // held by nobody
        std::fprintf(stderr, "coop: item %u delivered to the bag\n", unsigned(waiting[4] | waiting[5] << 8));
        waiting.erase(waiting.begin(), waiting.begin() + 6);
    }
}
}  // namespace coop
