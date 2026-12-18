// Game-specific glue for the hooks listed in game/config/<release>/hooks.txt (CFIE: USA, CFIP: Europe).
#include <unordered_map>
#include <array>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <string>

#include "coop.hpp"
#include "cfie_game.hpp"
#include "native_ui_observer.hpp"
#include "native_ui_bridge.hpp"
#include "native_world_scene.hpp"
#include "native_sprites_bridge.hpp"
#include "ntr/nitro.h"
#include "ntr/recomp.h"

extern "C" int ffcc_ground_layers[2];  // melonDS (patched): which BGs are ground maps, per engine
extern "C" int ffcc_map_layers;     // melonDS (patched): engine A layers that continue into the wide picture's sides (the dungeon floor)
extern "C" int ffcc_wide_3d_sides;  // melonDS (patched): 3D keeps its 4:3 place but may draw into the sides (the dungeon darkness)
extern "C" int ffcc_wide_obj;       // melonDS (patched): engine A OAM x below 256 + this is to the right of the screen

namespace cfie {
GameEvents events;
bool fast_saving = true;
AnalogMovement analog_movement = AnalogMovement::SinglePlayer;
uint16_t aspect = 0x1555;
int wide_extra = 0;
int view_extra = 0;
int reach_extra = 0;
bool early_reach = true;
bool exit_clamp = true;
int map_extra_limit = kMaxWideExtra;
bool scene_fit = false;
int scene_room_extra = kMaxNativeExtra;
bool native_wide = false;
bool mirror_edges = true;
bool repeat_edges = true;
bool wide_objects = true;
bool wide_bubbles = true;
bool wide_weather = true;
MapEdges map_edges;
bool wide_entrances = true;
bool free_walking = false;
bool wrap_floor = true;
bool picture_sheets = true;
bool screen_pictures = true;
bool story_pictures = true;
bool after_restore = true;
uint32_t still_picture[2] = {};
int engine_room[2] = {-1, -1};
std::atomic<bool> request_warp{false};
std::atomic<bool> track_stairs{false};
std::atomic<bool> request_stairs{false};
std::atomic<int> request_levels{0};
std::atomic<bool> request_skip{false};
std::atomic<bool> request_faint{false};
std::atomic<int> cheat_note{0};
std::atomic<int> wonder_mail_uses{0};
std::atomic<int> test_wonder_mail{0};
std::atomic<int> wonder_mail_prompts{0};
std::atomic<int> wonder_mail_choice{0};
std::atomic<int> wonder_mail_refused{0};
std::atomic<int> leader_x{-1}, leader_y{-1}, stairs_x{-1}, stairs_y{-1};
std::atomic<bool> native_dungeon_hud{false};
std::atomic<int> hud_floor{0};
std::atomic<bool> hud_floor_up{false};
std::atomic<int> hud_warning{0};
std::atomic<uint32_t> darkness_draws[2]{};
std::atomic<uint32_t> hud_calls{0};
std::atomic<bool> native_minimap{false};
uint16_t minimap_cells[32][32] = {};
std::atomic<uint32_t> minimap_writes{0};
uint16_t minimap_kept[32][32] = {};
uint8_t minimap_kept_px[32][32][64] = {};
std::atomic<int> leader_icon_x{-1}, leader_icon_y{-1};
std::atomic<bool> leader_icon_visible{false};
std::atomic<uint32_t> leader_icon_calls{0};
int camera_hook_calls = 0;
int map_layer_calls = 0;
Stick stick;
bool log_sounds = false;
bool log_movies = false;
int force_movie = 0;
}  // namespace cfie

namespace {
// Explorers of Sky (C2SP, Europe). Addresses are from the pmd-sky build.
constexpr uint32_t kOsIrqTable = 0x027E0000;                 // OS_IRQTable (DTCM)
constexpr uint32_t kReturnFromInterrupt = 0x01FF9650;        // ReturnFromInterrupt (ITCM)
constexpr uint32_t kDungeonTaskIndex = 0x023741EC;
constexpr uint32_t kDungeonTaskEntry = 0x023741F0;
constexpr uint32_t kDungeonTaskSp = 0x023741F4;
constexpr uint32_t kDungeonCallerSp = 0x023741F8;
constexpr uint32_t kDungeonTasks = 0x0237420C;
constexpr uint32_t kDungeonTaskCount = 0x02351CC4;

// The dungeon runs up to four cooperative tasks inside one NitroSDK thread. Its ARM scheduler saves
// r0-r12/lr and swaps SP. Each suspended guest frame also needs its own suspended host C call stack.
void dungeon_resume_task(NtrCpu* c, uint32_t task, uint32_t state) {
    const uint32_t sp = ntr_rd32(c, task + 12), entry = ntr_rd32(c, task + 16);
    ntr_wr32(c, kDungeonTaskSp, sp);
    ntr_wr32(c, kDungeonTaskEntry, entry);
    c->r[13] = sp;
    if (state == 2) ntr::nitro::restore_stack_context(c);
    else ntr::nitro::start_stack_context(c, entry);
}
}  // namespace

extern "C" void eos_os_irq_handler(NtrCpu* c) { ntr::nitro::irq_handler(c, kOsIrqTable, kReturnFromInterrupt); }

// Ground backgrounds (MAP_BG/bg_list.dat ids) that are sheets of separate screen-sized pictures, not one scene: the game cuts
// between them by moving the camera (the storm's lightning, the beach's sunset and sea, animation frames), so a wide picture would
// show the gap or the neighbouring picture and the clamp below would move each one off centre. They stay 4:3. The list is made
// from the ROM's maps by tools/picture_sheets.py. 286 S11P02C: the title card after Beach Cave (plain stone at x 3, stone with
// logo at x 267); the only one before cfie::picture_sheets (replaying an older bug dump).
static bool is_still_picture(int bg_id) {
    static constexpr int kSheets[] = {
#include "picture_sheets.inc"
    };
    // Single story pictures (the cutscene art maps up to 312 pixels wide, e.g. the Krabby close-ups): mirrored past their edges
    // otherwise (behaviours.txt "pictures"; tools/picture_sheets.py --write-pictures).
    static constexpr int kPictures[] = {
#include "story_pictures.inc"
    };
    if (cfie::story_pictures && std::find(std::begin(kPictures), std::end(kPictures), bg_id) != std::end(kPictures)) return true;
    if (!cfie::picture_sheets) return bg_id == 286;
    return std::find(std::begin(kSheets), std::end(kSheets), bg_id) != std::end(kSheets);
}

// Ground maps use persistent bg_screen tilemap buffers. Match those buffers to their hardware scroll
// registers instead of identifying a layer by its changing scroll value: engine A/B can draw with
// different camera samples, so comparing offsets at composite time drops alternate frames of the quiz.
static void mark_ground_layers(NtrCpu* c, uint32_t mr, bool extend) {
    constexpr uint32_t kGroundBgScreens = 0x023257FC;  // EU ov11_02324CBC: bg_screen[2 engines][2 layers]
    const uint32_t screens = ntr_rd32(c, kGroundBgScreens);
    if (screens < 0x02000000 || screens >= 0x02400000) return;
    const int count = std::clamp(int(int16_t(ntr_rd16(c, mr + 4))), 0, 2);
    for (int slot = 0; slot < 4; ++slot) {
        const uint32_t state = screens + uint32_t(slot * 0x1C);
        const uint32_t tilemap = ntr_rd32(c, state + 0x18);
        if (!tilemap) continue;
        bool matches = false;
        for (int layer = 0; layer < count; ++layer)
            matches |= tilemap == ntr_rd32(c, mr + 0x2C + uint32_t(layer * 4));
        if (!matches) continue;
        const uint32_t reg = ntr_rd32(c, state + 0xC);
        const int engine = (reg >> 12) & 1;
        const uint32_t base = 0x04000010 + uint32_t(engine * 0x1000);
        if (reg < base || reg > base + 12 || (reg & 3)) continue;
        const int bit = 1 << ((reg - base) / 4);
        if (extend) ffcc_ground_layers[engine] |= bit;
        else ffcc_ground_layers[engine] &= ~bit;
    }
}

// The engine (0 = A, 1 = B) whose bg_screen tilemaps this map_render draws, -1 if none is matched (as mark_ground_layers).
static int map_engine(NtrCpu* c, uint32_t mr) {
    const uint32_t screens = ntr_rd32(c, 0x023257FC);
    if (screens < 0x02000000 || screens >= 0x02400000) return -1;
    const int count = std::clamp(int(int16_t(ntr_rd16(c, mr + 4))), 0, 2);
    for (int slot = 0; slot < 4; ++slot) {
        const uint32_t state = screens + uint32_t(slot * 0x1C), tilemap = ntr_rd32(c, state + 0x18);
        for (int layer = 0; tilemap && layer < count; ++layer)
            if (tilemap == ntr_rd32(c, mr + 0x2C + uint32_t(layer * 4))) return int((ntr_rd32(c, state + 0xC) >> 12) & 1);
    }
    return -1;
}

// Ground mode: ov11_022EE9B0(map_render*, camera*) turns one map layer's camera position into the numbers the tilemap
// renderer works from (map_render + 0x34: x, 0x38: y, 0x3C/0x40: in tiles, 0x44/0x48: the first chunk column/row of the
// window drawn into the 512 x 256 background tilemap, 0x4C/0x50: the background's scroll within it). It is replaced by
// this version, the same except for a wide picture (cfie::wide_extra pixels more on each side of the 256-pixel screen):
//  - the camera is clamped to [extra, max - extra] (the map's width less the screen's is at map_render + 0x10; a map
//    narrower than the picture is centred), so the picture stays inside the map;
//  - the window starts early enough that the tilemap holds `extra` pixels of map left of the screen too (the game starts
//    it at the camera's chunk, which leaves 16 to 40 pixels), and the scroll is moved to match.
static int32_t last_cam_x = 0, last_cam_y = 0;
// The extra width the ground map window is drawn for: the picture's, or already the width it is about to get (cfie::reach_extra:
// a map loaded while a 4:3 still picture was shown is drawn wide at once; before, the picture widened a few frames later and
// showed the 4:3 window's stale tiles at its sides until the camera next crossed a chunk; behaviours.txt "reach").
static int ground_extra() {
    return std::min(cfie::early_reach ? std::max(cfie::wide_extra, cfie::reach_extra) : cfie::wide_extra, cfie::kMaxWideExtra);
}
// The sides of the scene's ground map with a screen transition (bit 0 left, bit 1 right): the scene's live events (ov11
// GROUND_STATE_PTRS EU 0x02325834 + 4 + 0x10: 32 x live_event, used when `hanger` (+4) is set; trigger box +0x10..+0x1F in 1/256
// map pixels) whose box touches the map's left or right end (within 8 pixels). `width`: the map's width in pixels.
static int32_t scene_max_x = -1, scene_map = -1;  // the scene map's camera range (its width less the screen's) and its GROUND_MAP id
constexpr uint32_t kScriptVars = 0x022AB9EC;      // EU SCRIPT_VARS_VALUES (+0x34: GROUND_MAP)
static int map_exits(NtrCpu* c, int32_t width) {
    const uint32_t list = ntr_rd32(c, 0x02325838 + 0x10);
    int sides = 0;
    for (int i = 0; list >= 0x02000000 && list < 0x023FFC00 && i < 32; ++i) {
        const uint32_t ev = list + 32u * uint32_t(i);
        if (!ntr_rd16(c, ev + 4)) continue;
        const int32_t x0 = int32_t(ntr_rd32(c, ev + 16)) / 256, y0 = int32_t(ntr_rd32(c, ev + 20)) / 256;
        const int32_t x1 = int32_t(ntr_rd32(c, ev + 24)) / 256, y1 = int32_t(ntr_rd32(c, ev + 28)) / 256;
        if (y1 <= y0) continue;
        if (x0 <= 8) sides |= 1;
        if (x1 >= width - 8) sides |= 2;
    }
    return sides;
}
// After the ground cameras' update (ov11 EU 0x022EBD30; camera 0 at 0x02389D38: +0x48/+0x4C its x/y, read by the map and the
// actors alike): at a side of the scene's map with a screen transition the camera stops where the wide picture's edge meets the
// map's (user, 2026-11-07: the scene is left at the picture's edge, as on the DS); a side without one shows black past the map
// (Presenter::set_map_edges). Exits on both sides of a map narrower than the picture: centred; never past the game's own range
// [0, max]. The width is the game's own reach (view_extra, the same whether native floors draw it or not) or the one it is about to
// get (reach_extra). behaviours.txt "exits".
extern "C" void eos_ground_camera_clamp(NtrCpu* c, const uint32_t*) {
    coop::ground_camera_done(c);
    const int reach = std::max(cfie::view_extra, cfie::early_reach ? cfie::reach_extra : 0);
    if (!cfie::exit_clamp || reach <= 0 || scene_max_x < 0 || int16_t(ntr_rd16(c, kScriptVars + 0x34)) != scene_map) return;
    constexpr uint32_t kCamera = 0x02389D38;
    const int32_t x = int32_t(ntr_rd32(c, kCamera + 0x48)), max_x = scene_max_x;
    const int sides = cfie::scene_fit ? 3 : map_exits(c, max_x + 256);  // ("fit" scenes: held inside the map on both sides, the actors move with the map)
    int32_t nx = x;
    if (sides == 3 && max_x < 2 * reach) nx = max_x / 2;
    else {
        if (sides & 1) nx = std::max(nx, int32_t(reach));
        if (sides & 2) nx = std::min(nx, max_x - reach);
    }
    nx = std::clamp(nx, int32_t(0), max_x);
    if (std::getenv("EOS_CAMPOS_TRACE")) std::fprintf(stderr, "CAMCLAMP x=%d -> %d max=%d sides=%d reach=%d\n", x, nx, max_x, sides, reach);
    if (nx != x) ntr_wr32(c, kCamera + 0x48, uint32_t(nx));
}
extern "C" void eos_ground_camera(NtrCpu* c) {
    const uint32_t mr = c->r[0], pos = c->r[1];
    int32_t x = int32_t(ntr_rd32(c, pos)), y = int32_t(ntr_rd32(c, pos + 4));
    if ((ntr_rd32(c, mr) & 0xFFFF) == 1) last_cam_x = x, last_cam_y = y;
    const int32_t raw_x = x;
    const int mode = int16_t(ntr_rd32(c, mr) & 0xFFFF);  // map_render::chunk_dimensions
    if (std::getenv("EOS_LOG_MAP")) {
        static uint32_t last_fn[2] = {};
        const uint32_t fn = ntr_rd32(c, mr + 0x18), slot = (mr & 0x10) ? 1 : 0;
        if (fn != last_fn[slot]) {
            last_fn[slot] = fn;
            std::fprintf(stderr, "map: render %08x fn %08x mode %d num_bgs %d wrap %d w %d h %d max %d,%d\n", mr, fn, mode, int(ntr_rd32(c, mr + 4) & 0xFFFF), int(ntr_rd32(c, mr + 4) >> 16 & 0xFF), int(ntr_rd32(c, mr + 8)), int(ntr_rd32(c, mr + 12)), int(ntr_rd32(c, mr + 0x10)), int(ntr_rd32(c, mr + 0x14)));
        }
    }
    if (mode == 1) cfie::map_layer_calls++;
    int extra = ground_extra();  // (the 512-pixel tilemap holds at most about 96 pixels more on each side)
    // The map_render is ground_bg + 0x210 (layer 0, with the backgrounds) or + 0x264 (layer 1); ground_bg + 0x1BE: the bg_list id.
    const uint32_t ground_bg = mr - ((ntr_rd32(c, mr + 4) & 0xFFFF) != 0 ? 0x210 : 0x264);
    // (A map at most 11 chunks / 264 pixels wide is one DS screen of art: all 64 such maps in the ROM are story pictures, logos,
    // warnings and skies, none a walkable room. Mirrored edges would show copies of the picture and its hidden 8-pixel strip.)
    // Kept per engine: only the engine on the screen shown keeps the picture 4:3 (main.cpp, shown_still_picture), so a sky on the
    // other screen (the sunset over the guild front, bg 339) does not. A map_render without a picture on an engine clears its
    // entry (before, a picture on engine B stayed set until ground mode ended: the guild front and hall stayed 4:3).
    const int engine = std::max(0, map_engine(c, mr));
    const bool screen = cfie::screen_pictures && mode == 1 && int32_t(ntr_rd32(c, mr + 8)) > 0 && int32_t(ntr_rd32(c, mr + 8)) <= 11;
    const bool picture = mode == 1 && (screen || is_still_picture(int16_t(ntr_rd32(c, ground_bg + 0x1BC) >> 16)));
    mark_ground_layers(c, mr, mode == 1 && !picture);
    uint32_t& still = cfie::still_picture[engine];
    if (std::getenv("EOS_PICTURE_TRACE") && (picture ? still != ground_bg : still != 0 && (mode == 1 || still == ground_bg)))
        std::fprintf(stderr, "picture: %s bg %d engine %d chunks %d (ground_bg %08x)\n", picture ? "on" : "off",
                     int(int16_t(ntr_rd32(c, ground_bg + 0x1BC) >> 16)), engine, int(ntr_rd32(c, mr + 8)), ground_bg);
    if (picture) still = ground_bg;
    else if (mode == 1 || still == ground_bg) still = 0;
    // Past the map's left/right edge the picture is black (the tilemap still holds the map's repeated/mirrored edge, draw_map_window),
    // so the camera stays where the game put it, except at a side with a screen transition (below).
    if (!cfie::mirror_edges) {  // (replaying a bug dump recorded before the mirrored edges: the camera is clamped inside the map, as then)
        if (mode == 1 && !picture) {
            const int32_t max_x = int32_t(ntr_rd32(c, mr + 0x10));
            if (max_x >= 0 && max_x <= 4096) cfie::map_extra_limit = std::clamp(max_x / 2 / 8 * 8, 0, cfie::kMaxWideExtra);
        }
        if (extra > 0 && mode == 1 && !picture) {
            const int32_t max_x = int32_t(ntr_rd32(c, mr + 0x10));
            if (max_x >= 0 && max_x <= 4096) {
                x = max_x < 2 * extra ? max_x / 2 : std::clamp(x, extra, max_x - extra);
                ntr_wr32(c, pos, uint32_t(x));
                cfie::camera_hook_calls++;
            } else extra = 0;
        } else extra = 0;
    } else {
        cfie::map_extra_limit = cfie::kMaxNativeExtra;
        // (the scene's map, for the camera clamp at screen transitions: eos_ground_camera_clamp)
        if (mode == 1 && !picture && map_engine(c, mr) == 0) {
            const int32_t max_x = int32_t(ntr_rd32(c, mr + 0x10));
            if (max_x >= 0 && max_x <= 4096) cfie::scene_room_extra = std::clamp(max_x / 2 / 8 * 8, 0, cfie::kMaxNativeExtra);
            if (max_x >= 0 && max_x <= 4096) scene_max_x = max_x, scene_map = int16_t(ntr_rd16(c, kScriptVars + 0x34));
            // "fit" scenes: the camera never lets the view reach past the map (no black either side, whatever the player does)
            if (cfie::scene_fit && extra > 0 && max_x >= 0 && max_x <= 4096) {
                x = max_x < 2 * extra ? max_x / 2 : std::clamp(x, extra, max_x - extra);
                ntr_wr32(c, pos, uint32_t(x));
            }
        }
        if (extra > 0 && mode == 1 && !picture) cfie::camera_hook_calls++;
        else extra = 0;
    }
    if (mode == 1 && engine >= 0) {  // (the art past the screen's sides at this camera: cfie::engine_room)
        const int32_t max_x = int32_t(ntr_rd32(c, mr + 0x10));
        const bool wraps = (ntr_rd32(c, mr + 4) >> 16 & 0xFF) != 0;
        int room = picture ? 0 : wraps ? cfie::kMaxNativeExtra : max_x < 0 || max_x > 4096 ? -1
                 : std::clamp(std::min(x, max_x - x), int32_t(0), int32_t(cfie::kMaxNativeExtra)) / 8 * 8;
        if (room >= 0) cfie::engine_room[engine] = cfie::engine_room[engine] < 0 ? room : std::min(cfie::engine_room[engine], room);
        if (std::getenv("EOS_ROOM_TRACE")) std::fprintf(stderr, "ROOM engine %d bg %d x %d max %d wrap %d picture %d -> %d\n", engine,
                                                         int(int16_t(ntr_rd32(c, ground_bg + 0x1BC) >> 16)), int(x), int(max_x), int(wraps), int(picture), room);
    }
    auto tiles = [](int32_t v) { return (v + ((v >> 2) >> 29 & 7)) >> 3; };  // the game's signed divide by 8
    ntr_wr32(c, mr + 0x34, uint32_t(x));
    ntr_wr32(c, mr + 0x3C, uint32_t(tiles(x)));
    ntr_wr32(c, mr + 0x38, uint32_t(y));
    ntr_wr32(c, mr + 0x40, uint32_t(tiles(y)));
    eos::sprites::ground_camera(c,mr,x,y);
    if (mode == 0) {
        for (uint32_t o = 0x44; o <= 0x50; o += 4) ntr_wr32(c, mr + o, 0);
    } else if (mode == 1) {
        int32_t col = tiles(x) / 3, scroll = x % 24 + 16;
        if (extra > 0) {
            col = x - extra >= 0 ? (x - extra) / 24 : (cfie::mirror_edges ? -((extra - x + 23) / 24) : 0);  // (floor: may start left of the map)
            scroll = x - col * 24 + 16;
        }
        ntr_wr32(c, mr + 0x44, uint32_t(col));
        ntr_wr32(c, mr + 0x48, uint32_t(tiles(y) / 3));
        ntr_wr32(c, mr + 0x4C, uint32_t(scroll));
        if (std::getenv("EOS_LOG_CAM")) {
            static int32_t last[2][4] = {};
            int32_t* l = last[(mr >> 2) & 1];
            const int32_t now[4] = {raw_x, x, col, scroll};
            if (std::memcmp(l, now, sizeof now)) {
                std::memcpy(l, now, sizeof now);
                std::fprintf(stderr, "cam: render %08x bg %d x %d -> %d y %d extra %d col %d scroll %d max %d\n", mr, int(int16_t(ntr_rd32(c, ground_bg + 0x1BC) >> 16)), raw_x, x, y, extra, col, scroll, int(ntr_rd32(c, mr + 0x10)));
            }
        }
        ntr_wr32(c, mr + 0x50, uint32_t(y % 24));
    }
}

// Ground mode: four functions draw a map layer's tilemap window into the shadow tilemaps (map_render + 0x2C and, with a
// second background, + 0x30: two 32 x 32 blocks of 16-bit entries each, the second block holding tile columns 32-63):
//   ov11_022EEAAC (one background), ov11_022EEBF8 (one, wrapping around the map), ov11_022EED98 (two), ov11_022EEFC0
//   (two, wrapping). Each copies 12 chunks of 3 x 3 tiles per chunk row, from tile column 2, for 9 chunk rows: just the
// 256-pixel screen (map_render + 0x44/0x48: the first chunk column and row, + 0x24/0x28: the chunk maps, 64 entries per
// row, + 0x1C/0x20: the chunks' tiles, nine 16-bit entries each). This draws as many chunks per row as the picture's
// right edge needs (see eos_ground_camera), at most 20 (the tilemap's 64 columns); with no widening, the game's 12.
static void draw_map_window(NtrCpu* c, uint32_t mr, int layers, bool wrap) {
    const int32_t col = int32_t(ntr_rd32(c, mr + 0x44)), row = int32_t(ntr_rd32(c, mr + 0x48));
    const int32_t width = int32_t(ntr_rd32(c, mr + 8)), height = int32_t(ntr_rd32(c, mr + 12));
    int chunks = 12;
    if (ground_extra() > 0) {
        const int32_t scroll = int32_t(ntr_rd32(c, mr + 0x4C));  // where the screen's left edge is in the tilemap
        chunks = std::clamp((scroll - 16 + 256 + ground_extra() + 23) / 24 + 1, 12, 20);
    }
    if (wrap && (width <= 0 || height <= 0)) return;
    const bool repeat = !wrap && cfie::mirror_edges && cfie::repeat_edges;
    int periods[2] = {0, 0};
    if (repeat) eos::world::edge_periods(c, mr, layers, periods);
    for (int layer = 0; layer < layers; layer++) {
        const uint32_t chunk_map = ntr_rd32(c, mr + 0x24 + 4u * layer), tileset = ntr_rd32(c, mr + 0x1C + 4u * layer),
                       tilemap = ntr_rd32(c, mr + 0x2C + 4u * layer);
        for (int r = 0; r < 9; r++) {
            // (wrapping maps, e.g. the questionnaire's scrolling backgrounds: the window starts left of chunk 0 while the camera is
            // within `extra` of x 0, so the index wraps to the map's last chunks: a floored modulo, not C++'s negative remainder)
            const auto wrapped = [](int32_t v, int32_t n) { return cfie::wrap_floor ? (v % n + n) % n : v % n; };
            const int32_t cy = wrap ? wrapped(row + r, height) : row + r;
            for (int i = 0; i < chunks; i++) {
                int32_t cx = wrap ? wrapped(col + i, width) : col + i;
                bool mirrored = false;  // past the map's left/right edge: the map's edge chunks, mirrored (columns reversed, tiles flipped)
                if (repeat && width > 0) {
                    cx = cfie::edge_column(cx, width, periods[0], periods[1], mirrored);  // (or its outer wall repeated)
                } else if (!wrap && width > 0 && cfie::mirror_edges) {
                    if (cx < 0) cx = -cx - 1, mirrored = true;
                    if (cx >= width) cx = 2 * width - 1 - cx, mirrored = !mirrored;
                    cx = std::clamp(cx, 0, width - 1);
                }
                const uint32_t src = tileset + 18u * ntr_rd16(c, chunk_map + 2u * uint32_t(cx + cy * 64));
                const int tile_col = 2 + 3 * i;
                for (int k = 0; k < 3; k++) {
                    const int tile_row = 3 * r + k;
                    const uint32_t dst = tilemap + 2u * uint32_t((tile_col / 32) * 1024 + tile_row * 32 + tile_col % 32);
                    for (int t = 0; t < 3; t++) {
                        uint16_t e = ntr_rd16(c, src + 6u * k + 2u * (mirrored ? 2 - t : t));
                        if (mirrored) e ^= 0x400;  // horizontal flip
                        ntr_wr16(c, dst + 2u * t, e);
                    }
                }
            }
        }
    }
    eos::world::ground_capture(c, mr, layers, wrap, repeat);
    // (the camera, eos_ground_camera: the DS screen's top-left corner in the map, so the map's edges are at -x and width * 24 - x)
    if (!wrap && width > 0 && (!cfie::map_edges.on || cfie::map_edges.render == mr || width * 24 >= cfie::map_edges.width)) {
        const int32_t x = int32_t(ntr_rd32(c, mr + 0x34)), y = int32_t(ntr_rd32(c, mr + 0x38));
        cfie::map_edges = {true, -x, width * 24 - x, -y, width * 24, mr};
    } else if (wrap && cfie::map_edges.render == mr) {
        cfie::map_edges = {};  // (the same map_render now wraps, e.g. the questionnaire's waves after their first, non-wrapping draw: no ends)
    }
}
extern "C" void eos_map_render_1(NtrCpu* c) { draw_map_window(c, c->r[0], 1, false); }
extern "C" void eos_map_render_1w(NtrCpu* c) { draw_map_window(c, c->r[0], 1, true); }
extern "C" void eos_map_render_2(NtrCpu* c) { draw_map_window(c, c->r[0], 2, false); }
extern "C" void eos_map_render_2w(NtrCpu* c) { draw_map_window(c, c->r[0], 2, true); }

// Dungeon floor: the floor is engine A background 3, a 64 x 32 tilemap used as a ring buffer and scrolled to the camera's
// pixel position (dungeon + 0x1A224/0x1A226: its top-left corner). The game fills it from the camera's 8-pixel column,
// 33 columns x 27 rows, just the 256-pixel screen: UpdateTrapsVisibility (overlay 29 0x02337B1C) draws all of it, and as
// the camera moves UpdateCamera draws one new column (ov29_0233711C(dx, dy), dx 0 or 255) or row (ov29_023372A4(dx, dy),
// dy 0 or 192) at the edge. The three are replaced by these versions, the same except for a wide picture: `extra` pixels
// more on each side means 2 * ceil(extra / 8) more columns, and the edge columns move out by as much. Each map entry still
// comes from the game: ov29_02336DB0 gives the 3 x 3 entries of a map tile (wall, floor, trap, hallucination, ...), and
// sub_02051D8C puts one into the shadow tilemap that sub_02051E60 then sends to VRAM.
namespace {
constexpr uint32_t kDungeonPtr = 0x02354138, kIsSecretBazaar = 0x02339194, kTileEntries = 0x02337980,
                   kPutMapEntry = 0x020520C4, kFlushMap = 0x02052198;
constexpr uint32_t kCameraPixelX = 0x1A224, kCameraPixelY = 0x1A226, kGenInfo = 0x40C4;
int floor_drawn_cols = -1;  // the extra columns on each side of the last full drawing (-1: none since the floor began)

int floor_extra_cols() { return (std::clamp(cfie::wide_extra, 0, cfie::kMaxDungeonExtra) + 7) / 8; }
int floor_div(int v, int d) { return v >= 0 ? v / d : -((-v + d - 1) / d); }

// Draws the map entries of 8-pixel columns [col0, col0 + cols) and rows [row0, row0 + rows) (map coordinates, so
// negative or past the map's edge is fine: those are the game's out-of-bounds tiles) into the floor's ring buffer.
void draw_floor(NtrCpu* c, int col0, int row0, int cols, int rows) {
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d) return;
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    c->r[13] = (c->r[13] - 16) & ~7u;  // (stack arguments go at the new sp; what callees push goes below it)
    const uint32_t sp = c->r[13];
    const uint32_t flag_a = ntr_rd8(c, d + 0x1A244), flag_b = ntr_rd8(c, d + 0x1A245);
    ntr_call(c, kIsSecretBazaar);
    const uint32_t bazaar = c->r[0] & 0xFF;
    eos::world::floor_begin(c, d, bazaar);
    auto tile_entries = [&](int map_x, int map_y) {  // ov29_02336DB0(gen_info, x, y, 0, flag_a, flag_b, bazaar)
        c->r[0] = d + kGenInfo;
        c->r[1] = uint32_t(map_x);
        c->r[2] = uint32_t(map_y);
        c->r[3] = 0;
        ntr_wr32(c, sp, flag_a);
        ntr_wr32(c, sp + 4, flag_b);
        ntr_wr32(c, sp + 8, bazaar);
        ntr_call(c, kTileEntries);
        eos::world::floor_verify(map_x, map_y, c->r[0]);
        return c->r[0];
    };
    for (int i = 0; i < cols; i++) {
        const int x = col0 + i, map_x = floor_div(x, 3), tx = x - map_x * 3;
        uint32_t src = 0;
        int src_y = INT32_MIN;
        for (int j = 0; j < rows; j++) {
            const int y = row0 + j, map_y = floor_div(y, 3), ty = y - map_y * 3;
            if (map_y != src_y) src = tile_entries(map_x, src_y = map_y);
            c->r[0] = uint32_t(x & 0x3F);  // sub_02051D8C(x, y, entry, 1, 0): background 3 of engine A
            c->r[1] = uint32_t(y & 0x1F);
            c->r[2] = ntr_rd16(c, src + 2u * uint32_t(tx + ty * 3));
            c->r[3] = 1;
            ntr_wr32(c, sp, 0);
            ntr_call(c, kPutMapEntry);
        }
    }
    c->r[0] = 1;
    c->r[1] = 0;
    ntr_call(c, kFlushMap);
    std::memcpy(c->r, saved, sizeof saved);
}

void draw_whole_floor(NtrCpu* c) {
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d) return;
    const int cx = int16_t(ntr_rd16(c, d + kCameraPixelX)), cy = int16_t(ntr_rd16(c, d + kCameraPixelY));
    const int e = floor_extra_cols();
    draw_floor(c, (cx >> 3) - e, (cy >> 3) - 1, 33 + 2 * e, 27);
    floor_drawn_cols = e;
    ffcc_map_layers = e ? 1 << 3 | 1 << 2 : 0;  // (the compositor continues backgrounds 3 and 2, the tile grid, into the sides)
    ffcc_wide_3d_sides = e ? 1 : 0;
    ffcc_wide_obj = e ? std::clamp(cfie::wide_extra, 0, cfie::kMaxWideObj) : 0;  // (sprites: see eos_obj_offscreen)
}
}  // namespace

extern "C" void eos_dungeon_floor_draw(NtrCpu* c) { draw_whole_floor(c); }

// Tile grid (Y held): DrawTileGrid(pos, dir, only_pos, flag) (overlay 29 0x02337FF8) draws engine A background 2, a 64 x 32
// ring buffer scrolled like the floor, for 33 columns x 25 rows from the camera's 8-pixel column. Each map tile gets one of
// three 3 x 3 entry sets (dungeon + 0x1212C blank, + 0x1213E grid, + 0x12150 highlighted): with only_pos just pos is
// highlighted and the rest blank; otherwise tiles the leader cannot stand on or see are blank, the 6 tiles from pos in
// direction dir are highlighted and the rest show the grid if the Grids option is on. The same, as wide as the floor.
// HideTileGrid (0x0233836C) clears the buffer with blank entries: all 64 columns here (the game's clears 32).
extern "C" void eos_tile_grid_draw(NtrCpu* c) {
    constexpr uint32_t kDirections = 0x02352328, kGetLeader = 0x022E9F30, kCannotStand = 0x02300384, kCanSee = 0x022E3270,
                       kGridsOption = 0x0204B208;
    const uint32_t pos = c->r[0], dir = c->r[1], only_pos = c->r[2], flag = c->r[3] & 0xFF;
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d) return;
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    c->r[13] = (c->r[13] - 16) & ~7u;
    const uint32_t sp = c->r[13], tile = sp + 8;  // (a position for the callees)
    ntr_wr8(c, d + 0x1A251, flag);
    ntr_call(c, kGetLeader);
    const uint32_t leader = c->r[0];
    const int px = int16_t(ntr_rd16(c, pos)), py = int16_t(ntr_rd16(c, pos + 2));
    const int dx = int16_t(ntr_rd16(c, kDirections + dir * 4)), dy = int16_t(ntr_rd16(c, kDirections + dir * 4 + 2));
    eos::world::grid_begin(c, d);
    auto entry_set = [&](int x, int y) {
        constexpr uint32_t kBlank = 0x1212C, kGrid = 0x1213E, kLit = 0x12150;
        if (only_pos) return d + (x == px && y == py ? kLit : kBlank);
        ntr_wr16(c, tile, uint32_t(x));
        ntr_wr16(c, tile + 2, uint32_t(y));
        auto ask = [&](uint32_t f) {  // f(leader, &tile)
            c->r[0] = leader;
            c->r[1] = tile;
            ntr_call(c, f);
            return (c->r[0] & 0xFF) != 0;
        };
        if (ask(kCannotStand) || !ask(kCanSee)) return d + kBlank;
        for (int i = 0; i < 6; i++)
            if (x == px + i * dx && y == py + i * dy) return d + kLit;
        ntr_call(c, kGridsOption);
        return d + ((c->r[0] & 0xFF) ? kGrid : kBlank);
    };
    const int cx = int16_t(ntr_rd16(c, d + kCameraPixelX)), cy = int16_t(ntr_rd16(c, d + kCameraPixelY));
    const int e = floor_extra_cols(), col0 = (cx >> 3) - e, row0 = cy >> 3;
    for (int i = 0; i < 33 + 2 * e; i++) {
        const int x = col0 + i, map_x = floor_div(x, 3), tx = x - map_x * 3;
        uint32_t set = 0;
        int set_y = INT32_MIN;
        for (int j = 0; j < 25; j++) {
            const int y = row0 + j, map_y = floor_div(y, 3), ty = y - map_y * 3;
            if (map_y != set_y) {
                set = entry_set(map_x, set_y = map_y);
                eos::world::grid_observe(c, map_x, map_y, set);
            }
            c->r[0] = uint32_t(x & 0x3F);  // sub_02051D8C(x, y, entry, 0, 0): background 2 of engine A
            c->r[1] = uint32_t(y & 0x1F);
            c->r[2] = ntr_rd16(c, set + 2u * uint32_t(tx + ty * 3));
            c->r[3] = 0;
            ntr_wr32(c, sp, 0);
            ntr_call(c, kPutMapEntry);
        }
    }
    c->r[0] = c->r[1] = 0;
    ntr_call(c, kFlushMap);
    std::memcpy(c->r, saved, sizeof saved);
}

extern "C" void eos_tile_grid_hide(NtrCpu* c) {
    if (const auto d=ntr_rd32(c,kDungeonPtr)) eos::world::grid_begin(c,d,true);
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    c->r[13] = (c->r[13] - 8) & ~7u;
    const uint32_t sp = c->r[13];
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 64; x++) {
            c->r[0] = uint32_t(x);
            c->r[1] = uint32_t(y);
            c->r[2] = c->r[3] = 0;
            ntr_wr32(c, sp, 0);
            ntr_call(c, kPutMapEntry);
        }
    c->r[0] = c->r[1] = 0;
    ntr_call(c, kFlushMap);
    if (const uint32_t d = ntr_rd32(c, kDungeonPtr)) ntr_wr8(c, d + 0x1A251, 0);
    std::memcpy(c->r, saved, sizeof saved);
}

// Sprites: sub_0201B9B0(x) is AddWanFragmentToOam's test for a sprite piece left of -64 or right of the screen (x >= 256),
// which is then not put in OAM. With a wide dungeon picture (ffcc_wide_obj) the sides count as on screen. OAM's 9-bit x
// then means -64 - extra to 256 + extra, which fits for extra up to 96 (kMaxWideObj).
// Dungeon: IsPositionVisibleAndOnScreen(pos) (overlay 29 0x022E3624), which ShouldDisplayEntity asks before a monster is drawn
// (and before a message about it is shown): within 6 tiles across and 5 up or down of the camera's tile (display_data +
// 0: dungeon + 0x1A21C), then in sight (lit floor, no camera target, or IsPositionActuallyInSight). The same, with the
// range across widened by the sprites' reach into the wide picture's sides (ffcc_wide_obj), so monsters there are drawn.
// How far entities are displayed into each side of a wide picture (dungeon and ground): with behaviours.txt "nativewide" the whole
// picture native floors draw (cfie::view_extra; native sprites draw them there: eos_obj_offscreen still culls OAM objects at
// ffcc_wide_obj and the native group survives that), else ffcc_wide_obj. view_extra does not depend on the native world setting,
// so rendering choices do not change the game.
static int side_reach() {
    if (!ffcc_wide_obj) return 0;
    return cfie::native_wide ? std::max(cfie::view_extra, int(ffcc_wide_obj)) : int(ffcc_wide_obj);
}
// Cutscene entrances (wide_entrance): the picture's reach, or the width it is about to get (cfie::reach_extra, behaviours.txt "reach").
// A scene that follows a 4:3 still picture places its actors a few frames before the picture is wide again (the beach after the
// Krabby close-ups: Piplup at x 285 was placed at reach 0, never parked, and stood in the wide picture's right side).
static int entrance_reach() { return std::max(side_reach(), cfie::early_reach ? cfie::reach_extra : 0); }
extern "C" void eos_visible_on_screen(NtrCpu* c) {
    if (coop::any_view(c, 0x022E3624)) return;
    constexpr uint32_t kLitFloor = 0x022E3EE4, kHasDropeye = 0x0230297C, kActuallyInSight = 0x022E9A7C;
    const uint32_t pos = c->r[0], disp = ntr_rd32(c, kDungeonPtr) + 0x1A21C;
    const int across = 6 + (side_reach() + 23) / 24;
    if (std::abs(int16_t(ntr_rd16(c, disp)) - int16_t(ntr_rd16(c, pos))) > across ||
        std::abs(int16_t(ntr_rd16(c, disp + 2)) - int16_t(ntr_rd16(c, pos + 2))) > 5) {
        c->r[0] = 0;
        return;
    }
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    const uint32_t target = ntr_rd32(c, disp + 0x10);
    c->r[0] = disp;
    ntr_call(c, kLitFloor);
    uint32_t result = 1;
    if ((c->r[0] & 0xFF) == 0 && target && !std::getenv("EOS_TEST_ALL_IN_SIGHT")) {  // (testing: everything within the range is in sight)
        c->r[0] = target;
        ntr_call(c, kHasDropeye);
        c->r[2] = c->r[0];
        c->r[0] = disp;
        c->r[1] = pos;
        ntr_call(c, kActuallyInSight);
        result = c->r[0];
    }
    std::memcpy(c->r, saved, sizeof saved);
    c->r[0] = result;
}

// Cutscene entrances in a wide ground picture. A scene puts an actor that is to walk in at (or just past) the DS screen's edge,
// e.g. Koffing and Zubat on the beach at x 261/253 (US ov11_022F7E78 places a layout's actors; their position is the collision
// box, live_actor +0x15C..+0x168, 1/256 px). On the DS the edge hides them; the wide picture shows them standing there and they
// walk in only ~20 px. So an actor whose centre is first drawn within 16 px of a DS edge or in the side beyond it is parked: not
// drawn while it stays where it was put and the camera does not move. When it starts a scripted move inward (Move*/Slide* opcodes,
// not the random ones), it is put e + 48 px further out, past the wide picture's edge (the same for all, so a group keeps its
// formation). The move's target is fixed when the move starts (RunNextOpcode keeps it at routine +0x58), so it walks the longer
// way to the same place. Anything else (a teleport, the camera moving, an outward or random move) shows it where it is. Only with
// a wide ground picture (ffcc_wide_obj) and cfie::wide_entrances (off while replaying a dump recorded before this).
namespace {
constexpr uint32_t kGroundState = 0x02325838;  // ov11 GROUND_STATE_PTRS (EU): +4 = the 24 live actors, 0x250 bytes each
constexpr uint32_t kActorSize = 0x250, kActorAnimation = 0x18C, kActorBox = 0x15C, kActorRoutine = 0x38;
enum class Entrance : uint8_t { none, placed, parked, entering };
struct EntranceState {
    Entrance state = Entrance::none;
    int side = 0;
    int16_t kind = 0;
    int32_t box_x = 0, box_y = 0, camera = 0, shift = 0;
};
EntranceState entrances[24];

bool entrance_move(uint16_t op) {  // Move*/Slide* to a position, mark, actor or offset (not the random, height, special or turn ones)
    return (op >= 175 && op <= 198 && op != 181 && op != 188 && op != 190) || (op >= 272 && op <= 294 && op != 278 && op != 285 && op != 286);
}

void shift_actor(NtrCpu* c, uint32_t actor, int32_t dx) {
    ntr_wr32(c, actor + kActorBox, ntr_rd32(c, actor + kActorBox) + uint32_t(dx));
    ntr_wr32(c, actor + kActorBox + 8, ntr_rd32(c, actor + kActorBox + 8) + uint32_t(dx));
}

// Called from the ground sprite cull point with r5 = the sprite's animation and r1 its screen x; may hide it (r1 off the screen).
void wide_entrance(NtrCpu* c, int e) {
    const uint32_t base = ntr_rd32(c, kGroundState + 4), actor = c->r[5] - kActorAnimation;
    if (base < 0x02000000 || actor < base || (actor - base) % kActorSize || (actor - base) / kActorSize >= 24) return;
    EntranceState& s = entrances[(actor - base) / kActorSize];
    if (s.state == Entrance::none) return;
    const int x = int32_t(c->r[1]);
    const int32_t box_x = int32_t(ntr_rd32(c, actor + kActorBox)), box_y = int32_t(ntr_rd32(c, actor + kActorBox + 4));
    const int32_t camera = (box_x + int32_t(ntr_rd32(c, actor + kActorBox + 8))) / 512 - x;
    if (e <= 0 || int16_t(ntr_rd16(c, actor + 2)) != s.kind) {
        s.state = Entrance::none;
        return;
    }
    // (free walking: the player's team arriving at a map's edge, or residents standing there, are not cutscene entrances; the hero
    // stayed hidden in the wide side after a map change until it moved, user 2026-11-27)
    if (cfie::free_walking && s.state != Entrance::entering) {
        s.state = Entrance::none;
        return;
    }
    auto hide = [&] { c->r[1] = 1000; };
    switch (s.state) {
    case Entrance::placed:
        s.side = x >= 240 && x < 256 + e + 16 ? 1 : x < 16 && x >= -e - 16 ? -1 : 0;
        if (!s.side || box_x != s.box_x || box_y != s.box_y) {
            s.state = Entrance::none;
            return;
        }
        s.state = Entrance::parked;
        s.camera = camera;
        hide();
        return;
    case Entrance::parked: {
        if (box_x == s.box_x && box_y == s.box_y) {
            if (camera != s.camera) s.state = Entrance::none;
            else hide();
            return;
        }
        const uint32_t routine = actor + kActorRoutine, at = ntr_rd32(c, routine + 0x34);
        const bool moving = int16_t(ntr_rd16(c, routine + 0x44)) != 0 && at >= 0x02000000 && at < 0x02400000 && entrance_move(ntr_rd16(c, at));
        if (!moving || (box_x - s.box_x) * s.side >= 0 || camera != s.camera) {
            s.state = Entrance::none;
            return;
        }
        s.shift = s.side * (e + 48) * 256;  // (from the 16 px band: 32 px past the wide edge or more)
        shift_actor(c, actor, s.shift);
        s.box_x = box_x + s.shift;
        s.state = Entrance::entering;
        hide();
        return;
    }
    case Entrance::entering:
        if (box_x == s.box_x && int16_t(ntr_rd16(c, actor + kActorRoutine + 0x44)) == 0) shift_actor(c, actor, -s.shift);  // (it could not move from there)
        s.state = Entrance::none;
        return;
    default:
        return;
    }
}
}  // namespace

// The layout loader (US ov11_022F7E78, EU 022f8818) placed an actor: r0 its index, or -1.
extern "C" void eos_actor_placed(NtrCpu* c, const uint32_t*) {
    const int idx = int32_t(c->r[0]);
    const uint32_t base = ntr_rd32(c, kGroundState + 4);
    if (idx < 0 || idx >= 24 || base < 0x02000000) return;
    const uint32_t actor = base + kActorSize * uint32_t(idx);
    EntranceState& s = entrances[idx];
    s = {};
    if (entrance_reach() <= 0 || !cfie::wide_entrances) return;
    s.state = Entrance::placed;
    s.kind = int16_t(ntr_rd16(c, actor + 2));
    s.box_x = int32_t(ntr_rd32(c, actor + kActorBox));
    s.box_y = int32_t(ntr_rd32(c, actor + kActorBox + 4));
}

// Ground sprites (ov11_022F5460): the game skips a sprite whose screen x is outside -64..320. r1 holds that x just before the test; moving
// it to the nearest passing value for sprites inside the wide picture's margin keeps them drawn (the real x is used for drawing).
extern "C" void eos_ground_sprite_cull(NtrCpu* c) {
    wide_entrance(c, cfie::wide_entrances ? entrance_reach() : 0);
    if (coop::hide_ground_actor(c, c->r[5])) c->r[1] = 4000;  // (the partner while others walk beside the hero, coop_ground.cpp)
    const int x = int32_t(c->r[1]), e = side_reach();
    if (std::getenv("EOS_CULL_TRACE")) {  // per entity (r5), only when its x/y/flags change
        static std::unordered_map<uint32_t, std::array<int, 3>> last;
        const int y = int32_t(c->r[6]), fl = ntr_rd16(c, c->r[5] + 0x90);
        auto& l = last[c->r[5]];
        if (l[0] != x || l[1] != y || l[2] != fl) { l = {x, y, fl}; std::fprintf(stderr, "ENT %08x x=%d y=%d flags=%04x e=%d\n", c->r[5], x, y, fl, e); }
    }
    if (e <= 0) return;
    if (x < -64 && x >= -64 - e) c->r[1] = uint32_t(-64);
    else if (x >= 320 && x < 320 + e) c->r[1] = 319;
}


// Ground bubbles (ov11 EU 0x02315C58, US ov11_02315278: each bubble of the beach's Krabby bubbles, one call a frame): the position is kept
// in DS screen coordinates (x/y 20.12 at +4/+8, moved along when the camera moves) and wraps at the DS screen's edges: mode 1 past
// x -96 goes 368 px right (to ~270), modes 0 and 2+ past x -48 go 340 px right, mode 0 above y -224 restarts at x 280. A wide picture
// showed them vanish at its left edge and reappear inside its right side, where actors walk in (user, 2026-11-07). Point hooks at the
// tests (r2 = x in pixels, r1 = x in 20.12, used by the wrap): with reach e the wrap is e further left and lands e further right.
static void bubble_wrap(NtrCpu* c, int limit) {
    const int e = cfie::wide_bubbles ? side_reach() : 0;
    const int x = int32_t(c->r[2]);
    if (e <= 0 || x >= limit) return;
    if (x >= limit - e) c->r[2] = uint32_t(limit);   // (still in the picture's side: no wrap yet)
    else c->r[1] += uint32_t(2 * e) << 12;           // (wraps: lands as far past the right edge as on the DS)
}
extern "C" void eos_bubble_wrap_96(NtrCpu* c) { bubble_wrap(c, -96); }  // EU 0x02315DD8, mode 1, before `mvn r0, #0x5f`
extern "C" void eos_bubble_wrap_48(NtrCpu* c) { bubble_wrap(c, -48); }  // EU 0x02315D7C (mode 0) / 0x02315DFC (2+), before `mvn r0, #0x2f`
// EU 0x02315DA8, mode 0, after `strlt r0, [r8, #4]` (x = 280 when y (ip) < -224): past the wide right edge instead.
extern "C" void eos_bubble_respawn(NtrCpu* c) {
    const int e = cfie::wide_bubbles ? side_reach() : 0;
    if (e > 0 && int32_t(c->r[12]) < -224) ntr_wr32(c, c->r[8] + 4, ntr_rd32(c, c->r[8] + 4) + (uint32_t(e) << 12));
}

// Ground clouds: ov11_022F2B28 places each cloud (a 3D element) at x = table - camera and parks it at x=300 unless -256 <= x <= 256. For a
// cloud in the wide picture's sides r0 (the x just before the test) is moved to the nearest passing value; the real x is stored.
extern "C" void eos_ground_cloud_x(NtrCpu* c) {
    const int x = int32_t(c->r[0]), e = side_reach();
    if (e <= 0) return;
    if (x > 256 && x <= 256 + e) c->r[0] = 256;
    else if (x < -256 && x >= -256 - e) c->r[0] = uint32_t(-256);
}

// Ground clouds, set 1 (Treasure Town; ov11_022F2B28, EU 022f34cc): 35 3D elements (ov11_023892A0, 0x48 bytes each). The game puts cloud i at
// x = T1[i] - vx % 1152 and y = T1[i + 35] - vy % 1180 (C remainders; vx, the scroll, falls by 0.5 a frame, so clouds drift right and up) and
// parks it at 300 unless -256..256. Each cloud wraps at its own place, which is off the 4:3 screen but inside a wide picture. This version wraps
// all clouds at one place far outside the wide picture on each side (x in [-512-e, 640-e)), so clouds drift in from the left edge and out of the
// right edge of the whole picture. The same positions modulo 1152; y as the game has it. Only used with a wide picture (ffcc_wide_obj > 0)
// and for set 1: else the game's own code runs (and old bug dumps replay exactly).
extern "C" int eos_ground_clouds(NtrCpu* c) {
    constexpr uint32_t kInitElement = 0x0201E874, kRenderElement = 0x0201F270, kLiterals = 0x022F34CC + 0x3DC;
    const int e = side_reach();
    if (std::getenv("EOS_CLOUD_TRACE")) { static int n = 0; if (n++ % 120 == 0) std::fprintf(stderr, "CLOUDCALL e=%d mode=%u r1=%08x\n", e, ntr_rd32(c, ntr_rd32(c, kLiterals) + 0xC), c->r[1]); }
    if (e <= 0) return 0;
    const uint32_t S = ntr_rd32(c, kLiterals), arr = ntr_rd32(c, kLiterals + 8), T1 = ntr_rd32(c, kLiterals + 12), scroll = c->r[1];
    if (ntr_rd32(c, kLiterals + 4) != 0x49C || S < 0x02000000 || S >= 0x02400000 || arr < 0x02000000 || arr >= 0x02400000 || T1 < 0x02000000 ||
        scroll < 0x02000000 || scroll >= 0x02800000 || ntr_rd32(c, S + 0xC) != 1)
        return 0;
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    const int32_t vx = int32_t(ntr_rd32(c, scroll)), vy = int32_t(ntr_rd32(c, scroll + 4)), left = -512 - std::min(e, cfie::kMaxWideObj);  // (wider: the wrap stays past the right edge)
    bool hidden[0x30] = {};  // parked clouds are not drawn at all: the wide 3D layer would still draw a tile parked beside the picture
    if (std::getenv("EOS_CLOUD_TRACE")) std::fprintf(stderr, "CLOUD vx=%d vy=%d cam=%d,%d e=%d\n", vx, vy, last_cam_x, last_cam_y, e);
    for (uint32_t i = 0; i < 35; ++i) {
        const uint32_t ent = arr + 0x48 * i;
        int64_t u = int64_t(int32_t(ntr_rd32(c, T1 + 4 * i))) - vx - left;
        int32_t x = left + int32_t(((u % 1152) + 1152) % 1152);
        int32_t y = int32_t(ntr_rd32(c, T1 + 0x8C + 4 * i)) - vy % 0x49C;
        if (std::getenv("EOS_CLOUD_TABLE")) { static bool once[35]; if (!once[i]) { once[i] = true; std::fprintf(stderr, "CLOUDTABLE #%u x0=%d y0=%d param=%08x\n", i, int32_t(ntr_rd32(c, T1 + 4 * i)), int32_t(ntr_rd32(c, T1 + 0x8C + 4 * i)), ntr_rd32(c, T1 + 0x118 + 4 * i)); } }
        if (std::getenv("EOS_CLOUD_TRACE")) {  // a cloud that jumps while any part of it could be inside the picture
            static int32_t prev[35];
            if (std::abs(x - prev[i]) > 24 && ((x > -e - 260 && x < 256 + e) && (prev[i] > -e - 260 && prev[i] < 256 + e))) std::fprintf(stderr, "CLOUDJUMP #%u %d -> %d\n", i, prev[i], x);
            prev[i] = x;
        }
        if (std::getenv("EOS_CLOUD_LIST")) { static int calls = 0; if (i == 0) ++calls; if (calls == 60 && x <= 256 + e && y >= -256 && y <= 256) std::fprintf(stderr, "CLOUDAT #%u x=%d y=%d\n", i, x, y); }
        if (const char* t = std::getenv("EOS_CLOUD_TEST_X")) { x = i == 4 ? std::atoi(t) : 0x400; y = i == 4 ? 0 : 300; }  // testing: one cloud (element 4: column 4 is never parked) at a fixed place
        if (i % 7 < 3 && (cfie::after_restore || !std::getenv("EOS_REPLAY_OLDCLOUD"))) x = 0x400, hidden[i] = true;  // (columns 0-2 are columns 4-6 one period (1152) to the left: the same tile twice in a wrap-around window)
        if ((x > 256 + e && !std::getenv("EOS_CLOUD_TEST_X")) || (cfie::after_restore && std::getenv("EOS_CLOUD_OFF"))) x = 0x400, hidden[i] = true;  // (parked, off the picture)
        if (std::getenv("EOS_CLOUD_EQUIV")) {  // after parking: the game's visible set (-256..256) vs mine in the same range
            const int32_t xv = int32_t(ntr_rd32(c, T1 + 4 * i)) - vx % 1152;
            const bool gv = xv >= -256 && xv <= 256, mv = x >= -256 && x <= 256;
            if (gv && mv && xv != x) std::fprintf(stderr, "CLOUDDIFF #%u game=%d mine=%d vx=%d\n", i, xv, x, vx);
            if (gv && !mv) std::fprintf(stderr, "CLOUDMISSING #%u game shows x=%d mine %d vx=%d\n", i, xv, x, vx);
            if (!gv && mv) std::fprintf(stderr, "CLOUDEXTRA #%u game hides (x=%d) mine shows %d vx=%d\n", i, xv, x, vx);
        }
        if (y > 256 || y < -256) y = 300, hidden[i] = true;
        ntr_wr32(c, ent, uint32_t(x));
        ntr_wr32(c, ent + 4, uint32_t(y));
        ntr_wr8(c, ent + 0x44, 0);
        const uint32_t sp = saved[13] - 16;
        ntr_wr32(c, sp, 0);
        ntr_wr32(c, sp + 4, 0);
        c->r[13] = sp;
        c->r[0] = ent + 8;
        c->r[1] = ntr_rd32(c, S + 8);
        c->r[2] = 0;
        c->r[3] = ntr_rd32(c, T1 + 0x118 + 4 * i);
        ntr_call(c, kInitElement);
        c->r[13] = saved[13];
        if (std::getenv("EOS_CLOUD_LIST") && i < 3) { static int dumps = 0; if (dumps++ < 6) { std::fprintf(stderr, "CLOUDELEM #%u:", i); for (int k = 0; k < 24; ++k) std::fprintf(stderr, " %d", int16_t(ntr_rd16(c, ent + 8 + 2 * k))); std::fprintf(stderr, "\n"); } }
        ntr_wr16(c, ent + 8, uint16_t(x));
        ntr_wr16(c, ent + 0xA, uint16_t(y));
        ntr_wr8(c, ent + 0x37, 0x34);
        ntr_wr8(c, ent + 0x45, uint8_t(ntr_rd8(c, ent + 0x45) & ~2));
        ntr_wr8(c, ent + 0x46, 0x3F);
        ntr_wr16(c, ent + 0x32, 0x7E);
    }
    if (std::getenv("EOS_CLOUD_FRAMES") && cfie::after_restore) {  // every call: the drawn tiles (i:x,y)
        static int n = 0;
        std::fprintf(stderr, "CF %d vx=%d vy=%d cam=%d,%d e=%d:", n++, vx, vy, last_cam_x, last_cam_y, e);
        for (uint32_t i = 0; i < 35; ++i)
            if (!hidden[i]) std::fprintf(stderr, " %u:%d,%d", i, int32_t(ntr_rd32(c, arr + 0x48 * i)), int32_t(ntr_rd32(c, arr + 0x48 * i + 4)));
        std::fprintf(stderr, "\n");
    }
    for (uint32_t i = 0; i < 0x30; ++i) {
        const uint32_t ent = arr + 0x48 * i;
        if (ntr_rd8(c, ent + 0x45) & 2) continue;
        if (i < 35 && hidden[i] && (cfie::after_restore || !std::getenv("EOS_REPLAY_OLDCLOUD"))) continue;  // (a replay of an older dump still draws them: its memory must match)
        if (cfie::after_restore && std::getenv("EOS_CLOUD_OFF")) continue;  // (testing: no 3D cloud drawn at all)
        c->r[0] = ent + 8;
        ntr_call(c, kRenderElement);
    }
    std::memcpy(c->r, saved, sizeof saved);
    return 1;
}

// ShouldDisplayEntity (ov29 0x022E2EB4) first tests the entity's pixel position against the camera: -m..255+m across (m = 32, 64
// for monsters), which hid monsters 64 px past the DS edge of a wide picture. Before `rsb r3, r6, #0` (r2 = x offset, r7 = y offset)
// the x offset is moved in by the sides' reach (only with "nativewide": a game decision, also for its messages).
extern "C" void eos_display_rect(NtrCpu* c) {
    if (!cfie::native_wide) return;
    const int x = int32_t(c->r[2]), e = side_reach();
    if (x < 0) c->r[2] = uint32_t(std::min(0, x + e));
    else if (x > 255) c->r[2] = uint32_t(std::max(255, x - e));
}

// Shadows are simple objects (AddSimpleObjToOam, EU 0x0201BA94): a template's attributes with the x already cut to OAM's 9 bits,
// never culled across. OAM x 0..255+ffcc_wide_obj is drawn to the right, the rest to the left (melonDS patch), so a shadow outside
// -(256 - w)..255 + w would show on the wrong side: with "objects" it is parked below the screen (template y 192), and the native
// sprite pass draws it at its true place (eos::sprites::simple_object).
static bool shadow_in_oam(int x) { const int w = ffcc_wide_obj; return w <= 0 || (x >= -(256 - w) && x < 256 + w); }  // (4:3: as the game)
static void park_shadow(NtrCpu* c, uint32_t t) { ntr_wr16(c, t + 6, uint16_t((ntr_rd16(c, t + 6) & 0xF) | (192 << 4))); }

// Ground shadows: sub_02058AFC(type, pos, ...) (EU 0x02058E78), before its `bl AddSimpleObjToOam` (r1 = the template, r6 = the
// sprite's screen position). The template's x is pos.x plus a small offset, cut to 9 bits; its y (bits 4-15 of the 4th word) is whole.
extern "C" void eos_ground_shadow(NtrCpu* c) {
    const uint32_t t = c->r[1];
    const int px = int16_t(ntr_rd16(c, c->r[6]));
    const int x = px + ((((int(ntr_rd16(c, t + 2)) - px) & 0x1FF) ^ 0x100) - 0x100), y = int16_t(ntr_rd16(c, t + 6)) >> 4;
    const bool parked = cfie::wide_objects && !shadow_in_oam(x);
    if (parked) park_shadow(c, t);
    if (std::getenv("EOS_SHADOW_TRACE")) std::fprintf(stderr, "SHADOW ground x=%d y=%d parked=%d w=%d\n", x, y, parked, int(ffcc_wide_obj));
    eos::sprites::simple_object(c, x, y, parked);
}

// A dungeon shadow template (0x0237D488 + yellow * 72 + type * 12: OAM attributes, then x/y offsets at +8/+10) placed at screen x/y
// and added as the game's shadow code does (AddSimpleObjToOam, depth 0); parked past OAM's reach, announced to the native sprite pass.
static void add_dungeon_shadow(NtrCpu* c, uint32_t t, int x, int y) {
    constexpr uint32_t kSimpleObjects = 0x020B0508, kAddSimpleObjToOam = 0x0201BA94;
    const int sx = x + int16_t(ntr_rd16(c, t + 8)), sy = y + int16_t(ntr_rd16(c, t + 10));
    ntr_wr16(c, t + 2, uint16_t((ntr_rd16(c, t + 2) & 0xFE00) | (sx & 0x1FF)));
    ntr_wr16(c, t + 6, uint16_t((ntr_rd16(c, t + 6) & 0xF) | ((sy << 4) & 0xFFF0)));
    const bool parked = !shadow_in_oam(sx);
    if (parked) park_shadow(c, t);
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    eos::sprites::simple_object(c, sx, sy, parked);
    c->r[0] = ntr_rd32(c, kSimpleObjects);
    c->r[1] = t;
    c->r[2] = 0;
    ntr_call(c, kAddSimpleObjToOam);
    std::memcpy(c->r, saved, sizeof saved);
}
constexpr uint32_t kShadowTemplates = 0x0237D488;

// DisplayMonsterShadow(show, type, yellow, x, y) (ov29 EU 0x02304888) draws nothing unless -32 < x < 287 (and -32 < y < 224). With
// "objects" the range across is widened by the sides' reach (as eos_display_rect for the monsters); the rest is the game's code.
extern "C" int eos_monster_shadow(NtrCpu* c) {
    const int e = cfie::wide_objects ? side_reach() : 0;
    if (e <= 0) return 0;
    const int x = int32_t(c->r[3]), y = int16_t(ntr_rd16(c, c->r[13]));
    if (x <= -32 - e || y <= -32 || x >= 287 + e || y >= 224 || c->r[1] == 6) return 1;
    const uint32_t t = kShadowTemplates + uint32_t(int16_t(c->r[2])) * 72 + c->r[1] * 12;
    if (c->r[0]) add_dungeon_shadow(c, t, x, y);
    return 1;
}

// DisplayThrownItemShadow(x, y, type) (ov29 EU 0x022E9E38; map pixels) draws the shadow (template type, not yellow) at x/y less the
// camera (dungeon + 0x1A224/6) only if -16 <= x < 271 and -16 <= y < 208, and returns whether it did. Widened across as above.
extern "C" int eos_thrown_shadow(NtrCpu* c) {
    const int e = cfie::wide_objects ? side_reach() : 0;
    if (e <= 0) return 0;
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    const int x = int32_t(c->r[0]) - int16_t(ntr_rd16(c, d + 0x1A224)), y = int32_t(c->r[1]) - int16_t(ntr_rd16(c, d + 0x1A226));
    const bool shown = x >= -16 - e && y >= -16 && x < 271 + e && y < 208;
    if (shown) add_dungeon_shadow(c, kShadowTemplates + c->r[2] * 12, x, y);
    c->r[0] = shown;
    return 1;
}

// Dungeon simple objects that test a screen x against a fixed range and then put it, cut to 9 bits, in a template for
// AddSimpleObjToOam. With "objects": before the test an x within the sides' reach is moved to the nearest passing value
// (widen_x), and before the call the template gets the true x back (plus whatever the code added to the moved x), parked past
// OAM's reach, and announced to the native sprite pass (restore_x).
struct WideX { int x = 0, moved = 0; };
static void widen_x(NtrCpu* c, int reg, int lo, int hi, WideX& w) {
    w.x = w.moved = int32_t(c->r[reg]);
    if (const char* dx = std::getenv("EOS_TEST_SIMPLE_DX")) w.x = w.moved = w.x + std::atoi(dx);  // (testing: as if the object were further across)
    const int e = cfie::wide_objects ? side_reach() : 0;
    if (e <= 0) return;
    if (w.x < lo && w.x >= lo - e) w.moved = lo;
    else if (w.x > hi && w.x <= hi + e) w.moved = hi;
    c->r[reg] = uint32_t(w.moved);
}
static void restore_x(NtrCpu* c, uint32_t t, const WideX& w, const char* what) {
    const int x = w.x + (((((ntr_rd16(c, t + 2) & 0x1FF) - w.moved) & 0x1FF) ^ 0x100) - 0x100), y = int16_t(ntr_rd16(c, t + 6)) >> 4;
    bool parked = false;
    if (cfie::wide_objects && side_reach() > 0) {
        ntr_wr16(c, t + 2, uint16_t((ntr_rd16(c, t + 2) & 0xFE00) | (x & 0x1FF)));
        parked = !shadow_in_oam(x);
        if (parked) park_shadow(c, t);
    }
    if (std::getenv("EOS_SHADOW_TRACE") && w.x != w.moved) std::fprintf(stderr, "%s x=%d y=%d parked=%d\n", what, x, y, parked);
    eos::sprites::simple_object(c, x, y, parked);
}

// Floor items: DisplayItem (ov29 EU 0x023463B4): screen x in r8 (and y in r9), drawn only if -32 <= x <= 287 (`cmp r8, r2`);
// template 0x0237D464 (r1 at the call).
static WideX item_x;
extern "C" void eos_item_range(NtrCpu* c) { widen_x(c, 8, -32, 287, item_x); }
extern "C" void eos_item_object(NtrCpu* c) { restore_x(c, c->r[1], item_x, "ITEM"); }

// Stat-change arrows over a monster ("Attack fell"): ov29_022DD0A4 (EU 0x022DD9E4): screen x in r5 (and y in r4), drawn only if
// -32 <= x < 255 (`cmp r5, r3`); template 0x0235411C (r1 at the call).
static WideX arrow_x;
extern "C" void eos_stat_arrow_range(NtrCpu* c) { widen_x(c, 5, -32, 254, arrow_x); }
extern "C" void eos_stat_arrow_object(NtrCpu* c) { restore_x(c, c->r[1], arrow_x, "ARROW"); }

extern "C" void eos_obj_offscreen(NtrCpu* c) {
    const int x = int32_t(c->r[0]), e = ffcc_wide_obj;
    c->r[0] = x < -64 - e || x >= 256 + e;
}

// Dungeon darkness: ov29_022ED184(rooms, room, display_data) dims everything the leader cannot see with 3D rectangles of a
// small dark texture (tiling elements through Render3dElement64), drawn over the floor at half alpha. In a corridor (or
// with display_data + 0x34 set, or no room: 0xFF) it is a frame around a 96 x 96 light circle in the middle of the screen;
// in a room it is the bands outside the room's on-screen rectangle (rooms + room * 0x1C + 0x0C: x0, y0, x1, y1 in map
// pixels; display_data + 8: the camera) and four 32 x 32 rounded corners. This is the game's function with the screen's
// edges (0 and 256) moved out to the wide picture's (the 3D layer keeps its 4:3 place: ffcc_wide_3d_sides).
extern "C" void eos_dungeon_darkness(NtrCpu* c) {
    constexpr uint32_t kDarkness = 0x0235419C, kTextureParams = 0x0237D59C, kPalettes = 0x020B052C, kInitElement = 0x0201E7CC,
                       kRenderElement = 0x0201F270;
    const uint32_t rooms = c->r[0], disp = c->r[2];
    uint32_t room = c->r[1];
    coop::own_room(c, room);  // (netplay: the light is around this player's Pokemon, not the camera's target)
    if (!ntr_rd8(c, kDarkness)) return;
    const bool frame = ntr_rd8(c, disp + 0x34) != 0;
    if (!frame && (ntr_rd8(c, disp + 0x23) || ntr_rd8(c, disp + 0x24) || ntr_rd8(c, disp + 0x30))) return;
    const uint8_t alpha = ntr_rd8(c, kDarkness + 4);
    if (std::getenv("EOS_EFFECT_TRACE")) {
        static unsigned previous = ~0u;
        if (previous != alpha) std::fprintf(stderr, "darkness DRAW alpha=%u room=%u frame=%d\n", unsigned(alpha), room, frame);
        previous = alpha;
    }
    cfie::darkness_draws[frame || room == 0xFF].fetch_add(1, std::memory_order_relaxed);
    const int e = cfie::native_wide ? std::clamp(cfie::view_extra, 0, cfie::kMaxNativeExtra) : std::clamp(cfie::wide_extra, 0, cfie::kMaxDungeonExtra), left = -e, right = 256 + e;
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    c->r[13] = (c->r[13] - 64) & ~7u;
    const uint32_t el = c->r[13];  // a render_3d_element_64
    c->r[0] = el;
    ntr_call(c, kInitElement);
    ntr_wr8(c, el + 0x3C, 5);  // RENDER64_TILING
    ntr_wr16(c, el + 0x14, ntr_rd16(c, kTextureParams));
    ntr_wr32(c, el + 0x20, 0x400);
    ntr_wr32(c, el + 0x24, ntr_rd32(c, ntr_rd32(c, kPalettes) + 0xE0) + 0x3A00);
    ntr_wr8(c, el + 0x2F, alpha);
    ntr_wr16(c, el + 0x2A, 0x30);                      // z index
    ntr_wr8(c, el + 0x3E, 0x22);                       // polygon id
    auto texture = [&](int x, int y, int w, int h) {
        ntr_wr16(c, el + 0x16, uint32_t(x));
        ntr_wr16(c, el + 0x18, uint32_t(y));
        ntr_wr16(c, el + 0x1A, uint32_t(w));
        ntr_wr16(c, el + 0x1C, uint32_t(h));
    };
    auto quad = [&](int x0, int y0, int x1, int y1) {
        const int v[8] = {x0, y0, x1, y0, x0, y1, x1, y1};
        for (int i = 0; i < 8; i++) ntr_wr16(c, el + 2u * i, uint32_t(v[i]));
        c->r[0] = el;
        ntr_call(c, kRenderElement);
    };
    texture(0, 0, 4, 4);
    if (frame || room == 0xFF) {
        quad(left, 0, right, 48);
        quad(left, 144, right, 192);
        quad(left, 48, 80, 144);
        quad(176, 48, right, 144);
        texture(0, 0, 96, 96);  // the light circle
        quad(80, 48, 176, 144);
    } else {
        const uint32_t r = rooms + uint32_t(int16_t(room) * 0x1C);
        const int16_t cx = int16_t(ntr_rd16(c, disp + 8)), cy = int16_t(ntr_rd16(c, disp + 0xA));
        const int x0 = int16_t(ntr_rd32(c, r + 0xC) - cx), y0 = int16_t(ntr_rd32(c, r + 0x10) - cy);
        const int x1 = int16_t(ntr_rd32(c, r + 0x14) - cx), y1 = int16_t(ntr_rd32(c, r + 0x18) - cy);
        if (y0 > 0) quad(left, 0, right, y0);
        const int below = std::max(y1, 0);
        if (192 - below > 0) quad(left, below, right, 192);
        const int top = std::max(y0, 0), height = std::min(y1 - top, 192);
        if (x0 > left) quad(left, top, x0, top + height);
        if (right - x1 > 0) quad(x1, top, right, top + height);
        auto corner = [&](int x, int y, int tx, int ty) {
            if (x <= -32 - e || y <= -32 || x >= 288 + e || y >= 224) return;
            texture(tx, ty, 48, 48);
            quad(x, y, x + 32, y + 32);
        };
        corner(x0, y0, 0, 0);
        corner(x1 - 32, y0, 48, 0);
        corner(x0, y1 - 32, 0, 48);
        corner(x1 - 32, y1 - 32, 48, 48);
    }
    std::memcpy(c->r, saved, sizeof saved);
}

// 3D weather (RenderWeather3D, EU ov29 0x02339694: fog, sandstorm and tileset weather): each of two layers is a 3 x 3 grid of 128 x 128
// tiles (render_3d_element_64, 0x40 apart, rows 0xC0 apart) at x = column * 128 + scroll (scroll -128..0), so its three columns cover
// 384 px from the scroll: in a wide dungeon one side stopped a few tiles past the DS edge (fog/sandstorm cut at x 608 of 640, 21:9).
// Point hook after each row's columns (EU 0x02339750; r6 = layer, sl = the row's first tile, r9 = its y, r4 = scroll x 24.8): more
// columns, from the row's first tile moved across, as far as the darkness reaches (eos_dungeon_darkness). Behaviours key "weather".
extern "C" void eos_weather_columns(NtrCpu* c) {
    constexpr uint32_t kRenderElement = 0x0201F270;
    if (!cfie::wide_weather || !ffcc_wide_3d_sides || int32_t(c->r[9]) >= 192) return;
    const int e = cfie::native_wide ? std::clamp(cfie::view_extra, 0, cfie::kMaxNativeExtra) : std::clamp(cfie::wide_extra, 0, cfie::kMaxDungeonExtra);
    if (e <= 0) return;
    const uint32_t tile = c->r[10];
    const int scroll = int32_t(c->r[4]) >> 8;
    const uint16_t x = ntr_rd16(c, tile);
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    auto draw = [&](int at) {
        ntr_wr16(c, tile, uint16_t(at));
        c->r[0] = tile;
        ntr_call(c, kRenderElement);
    };
    for (int at = scroll - 128; at + 128 > -e; at -= 128) draw(at);
    for (int at = scroll + 3 * 128; at < 256 + e; at += 128) draw(at);
    ntr_wr16(c, tile, x);
    std::memcpy(c->r, saved, sizeof saved);
}

extern "C" void eos_dungeon_floor_column(NtrCpu* c) {
    const int dx = int32_t(c->r[0]), dy = int32_t(c->r[1]), e = floor_extra_cols();
    if (e != floor_drawn_cols) return draw_whole_floor(c);  // (the picture's width changed: all of it)
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d) return;
    const int cx = int16_t(ntr_rd16(c, d + kCameraPixelX)), cy = int16_t(ntr_rd16(c, d + kCameraPixelY));
    draw_floor(c, (cx + dx + (dx >= 128 ? 8 * e : -8 * e)) >> 3, ((cy + dy) >> 3) - 1, 1, 27);
}

extern "C" void eos_dungeon_floor_row(NtrCpu* c) {
    const int dx = int32_t(c->r[0]), dy = int32_t(c->r[1]), e = floor_extra_cols();
    if (e != floor_drawn_cols) return draw_whole_floor(c);
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d) return;
    const int cx = int16_t(ntr_rd16(c, d + kCameraPixelX)), cy = int16_t(ntr_rd16(c, d + kCameraPixelY));
    draw_floor(c, ((cx + dx) >> 3) - e, (cy + dy) >> 3, 33 + 2 * e, 1);
}

extern "C" void eos_dungeon_tasks_reset(NtrCpu* c) {
    floor_drawn_cols = -1;
    ffcc_map_layers = ffcc_wide_3d_sides = ffcc_wide_obj = 0;
    // Overlay reload has already zeroed the task descriptors on some ground -> dungeon transitions.
    // Match the allocations used by the guest initializer, not its possibly erased saved-SP fields.
    ntr::nitro::discard_stack_contexts(c, 0x027E0068, 0x027E2068);
    ntr::nitro::discard_stack_contexts(c, 0x02374290, 0x0237D290);
}

extern "C" void eos_dungeon_task_init(NtrCpu* c) {
    const uint32_t slot = c->r[0];
    if (slot == 0) ntr::nitro::discard_stack_contexts(c, 0x027E0068, 0x027E2068);
    else if (slot < 4) {
        const uint32_t base = 0x02374290 + (slot - 1) * 0x3000;
        ntr::nitro::discard_stack_contexts(c, base, base + 0x3000);
    }
}

// Testing: called from the dungeon task yield (every frame the dungeon waits), the leader is warped onto the stairs with the
// game's own TryWarp(user, target, WARP_POSITION_EXACT, &stairs), so a script can reach the next floor without exploring.
static void debug_warp(NtrCpu* c) {
    constexpr uint32_t kDungeonPtr = 0x02354138, kGetLeader = 0x022E9F30, kTryWarp = 0x02321770, kGetStairsPos = 0x02336F90;
    if (ntr_rd32(c, kDungeonPtr) == 0) return;
    coop::check_team(c);  // (co-op: a resumed quicksave keeps its own team)
    if (const char* w = std::getenv("EOS_TEST_WEATHER")) {  // testing: the floor's weather (enum weather_id 1-7)
        const uint32_t d = ntr_rd32(c, kDungeonPtr), id = uint32_t(std::atoi(w)) & 7;
        ntr_wr8(c, d + 0xCD39, uint8_t(id));       // dungeon::natural_weather
        ntr_wr16(c, d + 0xCD3A + 2 * id, 500);     // dungeon::weather_turns
    }
    if (const char* n = std::getenv("EOS_TEST_PARTY")) {  // testing: the team has N members from the next floor on
        const uint32_t table = ntr_rd32(c, 0x020B138C);   // TEAM_MEMBER_TABLE_PTR; +0x984C: the active team, 0x68 each
        if (table) {
            const uint32_t team = ntr_rd32(c, table + 0x984C);
            constexpr uint16_t kSpecies[2] = {7, 4};  // Squirtle, Charmander
            for (int i = 2; team && i < std::atoi(n) && i < 4; ++i) {
                const uint32_t to = team + 0x68u * uint32_t(i), from = team + 0x68;
                if ((ntr_rd8(c, to) & 1) || !(ntr_rd8(c, from) & 1)) continue;
                for (uint32_t k = 0; k < 0x68; ++k) ntr_wr8(c, to + k, ntr_rd8(c, from + k));
                ntr_wr16(c, to + 0xC, kSpecies[i - 2]);
                std::fprintf(stderr, "test party: member %d added (copy of species %u)\n", i, unsigned(ntr_rd16(c, from + 0xC)));
            }
        }
    }
    if (std::getenv("EOS_TEST_BAG")) {  // testing: an Oran Berry in the bag the first leader frame uses (the host's)
        static uint32_t done_for = 0;
        const uint32_t state = ntr_rd32(c, 0x020AFF70), bag = state ? ntr_rd32(c, state + 900) : 0;
        if (bag && !done_for) {
            done_for = bag;
            ntr_wr8(c, bag, 1);        // item::flags: exists
            ntr_wr16(c, bag + 4, 70);  // item::id: Oran Berry
        }
    }
    if (std::getenv("EOS_TEST_DARK")) {  // testing: a dark floor (display_data: visibility range 2, no light)
        const uint32_t disp = ntr_rd32(c, kDungeonPtr) + 0x1A21C;
        ntr_wr8(c, disp + 0x21, 2), ntr_wr8(c, disp + 0x23, 0), ntr_wr8(c, disp + 0x24, 0), ntr_wr8(c, disp + 0x2D, 1);
    }
    if (cfie::track_stairs.load(std::memory_order_relaxed)) {  // (the `go` step: where the leader and the stairs are)
        uint32_t saved_regs[16];
        std::memcpy(saved_regs, c->r, sizeof saved_regs);
        c->r[13] -= 32;
        const uint32_t slot = c->r[13];
        ntr_call(c, kGetLeader);
        if (const uint32_t leader = c->r[0]) {
            const uint32_t pos = ntr_rd32(c, leader + 4);
            cfie::leader_x = int16_t(pos & 0xFFFF);
            cfie::leader_y = int16_t(pos >> 16);
            c->r[0] = slot;
            c->r[1] = slot + 4;
            ntr_call(c, kGetStairsPos);
            cfie::stairs_x = int16_t(ntr_rd16(c, slot));  // (GetStairsSpawnPosition stores 16-bit coordinates)
            cfie::stairs_y = int16_t(ntr_rd16(c, slot + 4));
        }
        std::memcpy(c->r, saved_regs, sizeof saved_regs);
    }
    if (!cfie::request_warp.load(std::memory_order_relaxed)) return;
    cfie::request_warp = false;
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    c->r[13] -= 32;  // (a scratch frame: what the callees push goes below it)
    const uint32_t scratch = c->r[13];
    ntr_call(c, kGetLeader);
    if (const uint32_t leader = c->r[0]) {
        // WARP_POSITION_EXACT to the stairs spawn position: TryWarp reads a struct position through r3.
        c->r[0] = scratch + 8;  // x, y out
        c->r[1] = scratch + 12;
        ntr_call(c, kGetStairsPos);
        ntr_wr16(c, scratch, uint16_t(ntr_rd32(c, scratch + 8)));
        ntr_wr16(c, scratch + 2, uint16_t(ntr_rd32(c, scratch + 12)));
        if (const char* off = std::getenv("EOS_WARP_OFFSET")) {  // testing: "dx,dy" tiles from the leader instead of the stairs
            int dx = 0, dy = 0;
            std::sscanf(off, "%d,%d", &dx, &dy);
            const uint32_t at = ntr_rd32(c, leader + 4);
            ntr_wr16(c, scratch, uint16_t(int16_t(at & 0xFFFF) + dx));
            ntr_wr16(c, scratch + 2, uint16_t(int16_t(at >> 16) + dy));
        }
        if (const char* item = std::getenv("EOS_WARP_ITEM")) {  // testing: "n,dx[,dx2...]": dx tiles right of floor item n (dungeon + 0x12BC8:
            static int warps = 0;                                // the items); the k-th warp uses the k-th dx (the last one after that)
            int n = 0, dx = 0;
            std::sscanf(item, "%d", &n);
            const char* p = item;
            for (int k = 0; k <= warps && (p = std::strchr(p, ',')); ++k) dx = std::atoi(++p);
            ++warps;
            for (uint32_t k = 0; k < 64; ++k)
                if (const uint32_t o = ntr_rd32(c, ntr_rd32(c, kDungeonPtr) + 0x12BC8 + 4u * k); o && ntr_rd32(c, o) == 3 && warps == 1) {
                    const uint32_t at = ntr_rd32(c, o + 4);
                    std::fprintf(stderr, "debug warp: floor item %u at (%d,%d)\n", k, int16_t(at & 0xFFFF), int16_t(at >> 16));
                }
            if (const uint32_t it = ntr_rd32(c, ntr_rd32(c, kDungeonPtr) + 0x12BC8 + 4u * uint32_t(n))) {
                const uint32_t at = ntr_rd32(c, it + 4);
                std::fprintf(stderr, "debug warp: item %d at (%d,%d)\n", n, int16_t(at & 0xFFFF), int16_t(at >> 16));
                ntr_wr16(c, scratch, uint16_t(int16_t(at & 0xFFFF) + dx));
                ntr_wr16(c, scratch + 2, uint16_t(int16_t(at >> 16)));
            }
        }
        if (const char* mon = std::getenv("EOS_WARP_MONSTER")) {  // testing: "n,dx": dx tiles right of monster n (4-19: not the team)
            const uint32_t list = ntr_rd32(c, kDungeonPtr) + 0x12B78;
            int n = 4, dx = 2;
            std::sscanf(mon, "%d,%d", &n, &dx);
            for (uint32_t k = 4; k < 20; ++k)
                if (const uint32_t e = ntr_rd32(c, list + 4u * k); e && ntr_rd32(c, e) == 1) {
                    const uint32_t at = ntr_rd32(c, e + 4);
                    std::fprintf(stderr, "debug warp: monster %u at (%d,%d)\n", k, int16_t(at & 0xFFFF), int16_t(at >> 16));
                    if (int(k) == n) {
                        ntr_wr16(c, scratch, uint16_t(int16_t(at & 0xFFFF) + dx));
                        ntr_wr16(c, scratch + 2, uint16_t(int16_t(at >> 16)));
                    }
                }
        }
        uint32_t who = leader;  // testing: EOS_WARP_WHO=<n> warps team member n (dungeon + 0x12B78: the team's entities) instead
        if (const char* w = std::getenv("EOS_WARP_WHO"))
            if (const uint32_t m = ntr_rd32(c, ntr_rd32(c, kDungeonPtr) + 0x12B78 + 4u * uint32_t(std::atoi(w)))) who = m;
        c->r[0] = who;
        c->r[1] = who;
        c->r[2] = std::getenv("EOS_WARP_NEAR") ? 1 : 3;  // WARP_POSITION_EXACT onto the stairs, or (EOS_WARP_NEAR) WARP_STAIRS_2: within 2 tiles
        c->r[3] = scratch;
        ntr_call(c, kTryWarp);
        const uint32_t now = ntr_rd32(c, leader + 4);
        std::fprintf(stderr, "debug warp: leader %08x, stairs (%d,%d), now at (%d,%d)\n", leader, int(ntr_rd32(c, scratch + 8)), int(ntr_rd32(c, scratch + 12)),
                     int16_t(now & 0xFFFF), int16_t(now >> 16));
    }
    std::memcpy(c->r, saved, sizeof saved);
}

// Cheats (Page Down / Page Up / End, input script `stairs` / `levelup N` / `skipfloors`): in SetLeaderAction's wait for the
// player (EU 0x022F3318, before `mov r0, #15; bl AdvanceFrame`), where the game itself shows messages and menus. A nonzero
// return continues at 0x022F3324, the loop's own exit once an action is set (hooks.txt `jump`): SetLeaderAction returns, and
// RunLeaderTurn ends the floor (IsFloorOver) or runs the action.
//   stairs: the leader is warped onto the stairs (TryWarp, WARP_POSITION_EXACT) and gets the stairs prompt (StairsMenuAfterStep,
//           as after a step); "Proceed" sets the leader's action, which the loop then hands back.
//   levels: LevelUpItemEffect (the Golden Seed's: "grew to Lv. N", stats, new moves) for every team member.
//   skip:   before the last floor, the floor number becomes the one before it and the floor ends (dungeon::end_floor_flag, as the
//           stairs do), so the game loads the last floor; on the last floor the floor ends, which finishes the dungeon.
//           Not during a boss fight (IsCurrentFixedRoomBossFight): story flags hang on beating it.
int eos_auto_explore(NtrCpu* c);  // (speed_hooks.cpp)
extern "C" int eos_leader_cheats(NtrCpu* c) {
    constexpr uint32_t kDungeonPtr = 0x02354138, kGetLeader = 0x022E9F30, kTryWarp = 0x02321770, kGetStairsPos = 0x02336F90,
                       kStairsMenu = 0x0234F504, kLevelUpItemEffect = 0x02303488, kGetNbFloors = 0x0204F8B4,
                       kBossFight = 0x022E11C0, kHandleFaint = 0x022F8938;
    const bool theirs = coop::turns::active() && !coop::turns::mine(c);
    bool stairs = false, skip = false, faint = false;
    int levels = 0;
    if (theirs) {  // another player's turn: wait for their choice (and do what they cheated first)
        uint8_t cheats = 0;
        const int got = coop::turns::arrived(c, cheats);
        if (got != 2) {
            if (got == 1) coop::turns::write(c);
            return got;
        }
        levels = cheats >> 4, skip = (cheats & 1) != 0, faint = (cheats & 2) != 0, stairs = (cheats & 4) != 0;
    } else if (uint8_t cheats = 0; coop::turns::active() && coop::turns::cheat(cheats)) {  // (theirs, while it is our turn)
        levels = cheats >> 4, skip = (cheats & 1) != 0, faint = (cheats & 2) != 0, stairs = (cheats & 4) != 0;
    } else {
        eos_auto_explore(c);  // (Auto-explore: picks the D-pad step the frontend presses next frame)
        stairs = cfie::request_stairs.exchange(false, std::memory_order_relaxed);
        levels = cfie::request_levels.exchange(0, std::memory_order_relaxed);
        skip = cfie::request_skip.exchange(false, std::memory_order_relaxed);
        faint = cfie::request_faint.exchange(false, std::memory_order_relaxed);
        if (coop::turns::active() && (levels > 0 || skip || faint || stairs))  // (tests; players have no cheats online)
            coop::turns::note_cheats(uint8_t((skip ? 1 : 0) | (faint ? 2 : 0) | (stairs ? 4 : 0) | levels << 4));
    }
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if ((!stairs && levels <= 0 && !skip && !faint) || !d) return 0;
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    c->r[13] = (c->r[13] - 32) & ~7u;
    const uint32_t scratch = c->r[13];
    int leave = 0;
    ntr_call(c, kGetLeader);
    if (const uint32_t leader = c->r[0]) {
        const uint32_t action = ntr_rd32(c, leader + 0xB4) + 0x4A;  // (monster::action, its id first)
        for (uint32_t i = 0; levels > 0 && i < 4; ++i) {
            const uint32_t m = ntr_rd32(c, d + 0x12B78 + 4 * i);  // (the team's entities)
            if (!m || ntr_rd32(c, m) != 1) continue;              // (entity type 1: a monster)
            const uint32_t info = ntr_rd32(c, m + 0xB4);
            const int before = ntr_rd8(c, info + 0xA);
            ntr_wr32(c, scratch, 1);  // stack[0]: the team member's "I leveled up!" line
            c->r[0] = leader;
            c->r[1] = m;
            c->r[2] = uint32_t(levels);
            c->r[3] = 1;  // messages
            ntr_call(c, kLevelUpItemEffect);
            std::fprintf(stderr, "cheat: team member %u Lv %d -> %d\n", i, before, int(ntr_rd8(c, info + 0xA)));
        }
        if (skip) {
            c->r[0] = ntr_rd8(c, d + 0x748);
            ntr_call(c, kGetNbFloors);
            const int last = int(c->r[0]), floor = ntr_rd8(c, d + 0x749);
            ntr_call(c, kBossFight);
            const bool boss = (c->r[0] & 0xFF) != 0;
            std::fprintf(stderr, "cheat: skip, floor %d of %d%s\n", floor, last, boss ? ", boss fight" : "");
            if (boss) cfie::cheat_note = 1;
            else {
                if (floor + 1 < last) ntr_wr8(c, d + 0x749, uint8_t(last - 1));
                cfie::cheat_note = floor < last ? 2 : 3;
                ntr_wr8(c, d + 6, 1);  // end_floor_flag
                if (!ntr_rd16(c, action)) ntr_wr16(c, action, 1);  // (any action leaves the loop; the floor ends before it runs)
                leave = 1;
            }
        }
        if (faint) {  // HandleFaint(leader, damage source: past the moves, responsible: itself)
            c->r[0] = leader;
            c->r[1] = 592;  // DAMAGE_SOURCE_HUNGER: its sentence needs no attacker
            c->r[2] = leader;
            ntr_call(c, kHandleFaint);
            std::fprintf(stderr, "cheat: leader fainted\n");
            if (!ntr_rd16(c, action)) ntr_wr16(c, action, 1);
            leave = 1;
        }
        if (stairs && !leave) {
            c->r[0] = scratch + 8;
            c->r[1] = scratch + 12;
            ntr_call(c, kGetStairsPos);
            const int sx = int16_t(ntr_rd16(c, scratch + 8)), sy = int16_t(ntr_rd16(c, scratch + 12));  // (16-bit outputs)
            ntr_wr16(c, scratch + 4, uint16_t(sx));
            ntr_wr16(c, scratch + 6, uint16_t(sy));
            c->r[0] = leader;
            c->r[1] = leader;
            c->r[2] = 3;  // WARP_POSITION_EXACT
            c->r[3] = scratch + 4;
            ntr_call(c, kTryWarp);
            const uint32_t at = ntr_rd32(c, leader + 4);
            const bool on = int16_t(at & 0xFFFF) == sx && int16_t(at >> 16) == sy;
            std::fprintf(stderr, "cheat: stairs (%d,%d), leader now at (%d,%d)\n", sx, sy, int16_t(at & 0xFFFF), int16_t(at >> 16));
            if (!on) cfie::cheat_note = 4;
            else {
                c->r[0] = leader;
                c->r[1] = 0;
                ntr_call(c, kStairsMenu);
                leave = ntr_rd16(c, action) != 0;  // ("Proceed")
            }
        }
    }
    std::memcpy(c->r, saved, sizeof saved);
    return leave;
}

extern "C" void eos_dungeon_tasks_dispatch(NtrCpu* c) {
    ntr::nitro::save_stack_context(c);
    ntr_wr32(c, kDungeonCallerSp, c->r[13]);
    const uint32_t count = ntr_rd32(c, kDungeonTaskCount);
    for (uint32_t i = 0; i < count; ++i) {
        ntr_wr32(c, kDungeonTaskIndex, i);
        const uint32_t task = kDungeonTasks + i * 32, state = ntr_rd16(c, task);
        if (state != 1 && state != 2) continue;
        ntr_wr32(c, 0x0237428C, i);
        c->cycles += 40;
        dungeon_resume_task(c, task, state);
        return;
    }
    ntr_wr32(c, kDungeonTaskIndex, count);
    ntr::nitro::restore_stack_context(c);
}

extern "C" void eos_dungeon_task_yield(NtrCpu* c) {
    debug_warp(c);
    if (floor_drawn_cols >= 0 && floor_extra_cols() != floor_drawn_cols) draw_whole_floor(c);  // (the picture's width changed while the camera stands)
    ntr::nitro::save_stack_context(c);
    const uint32_t sp = c->r[13], index = ntr_rd32(c, kDungeonTaskIndex);
    const uint32_t task = kDungeonTasks + index * 32;
    ntr_wr32(c, kDungeonTaskSp, sp);
    if (ntr_rd16(c, task) == 1) ntr_wr32(c, task, 2);
    ntr_wr32(c, task + 12, sp);
    ntr_wr32(c, task + 16, ntr_rd32(c, kDungeonTaskEntry));
    const uint32_t count = ntr_rd32(c, kDungeonTaskCount);
    for (uint32_t i = index + 1; i < count; ++i) {
        ntr_wr32(c, kDungeonTaskIndex, i);
        const uint32_t next = kDungeonTasks + i * 32, state = ntr_rd16(c, next);
        if (state != 1 && state != 2) continue;
        c->cycles += 40;
        dungeon_resume_task(c, next, state);
        return;
    }
    ntr_wr32(c, kDungeonTaskIndex, count);
    c->r[13] = ntr_rd32(c, kDungeonCallerSp);
    ntr::nitro::restore_stack_context(c);
}

// Dungeon HUD: DisplayUi (overlay 29 0x0233645C) draws the line at the top of the dungeon screen every frame ("B1F Lv. 5 HP 33/33"
// and an HP bar, as 3D elements) and, when the leader's HP is low or the belly is empty, makes the window frames blink red/orange.
// With the port's own team panel (cfie::native_dungeon_hud) this version keeps the blinking and, instead of drawing, hands the
// floor to the frontend (cfie::hud_floor and friends); the level and HP are on the panel's cards. Otherwise the game's runs.
extern "C" int eos_pitfall_ui(NtrCpu*);
extern "C" int eos_dungeon_hud(NtrCpu* c) {
    if (eos_pitfall_ui(c)) return 1;  // (game.pitfall_tweak: no HUD while falling; speed_hooks.cpp)
    if (!cfie::native_dungeon_hud.load(std::memory_order_relaxed)) return 0;
    constexpr uint32_t kHudState = 0x0237D68C, kFramesPassed = 0x0237D450, kHasLowHealth = 0x022FC01C, kCeilFixed = 0x0205139C,
                       kSetWindowsColor = 0x02027D5C, kDefaultWindowsColor = 0x0234DB60, kGoesUp = 0x020515C0,
                       kBossFight = 0x022E11C0;
    const uint32_t d = ntr_rd32(c, kDungeonPtr);
    if (!d) return 1;
    const uint32_t leader = ntr_rd32(c, d + 0x1A21C + 0x10);  // (display_data + 0x10: the monster the camera follows)
    if (!leader || !ntr_rd32(c, leader) || ntr_rd8(c, kHudState + 0x12)) return 1;  // (no monster there, or the HUD is hidden)
    uint32_t saved[16];
    std::memcpy(saved, c->r, sizeof saved);
    const uint32_t info = ntr_rd32(c, leader + 0xB4);
    c->r[0] = leader;
    ntr_call(c, kHasLowHealth);
    const bool low = c->r[0] != 0;
    c->r[0] = ntr_rd16(c, info + 0x146) | ntr_rd16(c, info + 0x148) << 16;  // the belly (a fixed-point pair)
    ntr_call(c, kCeilFixed);
    const bool starving = c->r[0] == 0;
    const bool blink = (ntr_rd32(c, kFramesPassed) & 0x10) != 0;
    cfie::hud_warning.store(low ? (blink ? 0 : 1) : (starving && blink ? 3 : 0), std::memory_order_relaxed);
    if (std::getenv("EOS_HUD_TRACE") && cfie::hud_calls.load(std::memory_order_relaxed) % 60 == 0)
        std::fprintf(stderr, "HUD warning: low=%d starving=%d phase=%d\n", low, starving, blink);
    auto set_color = [&](uint32_t palette) {
        c->r[0] = palette;
        c->r[1] = 0;
        ntr_call(c, kSetWindowsColor);
    };
    if (low) set_color(blink ? 0 : 1);
    else ntr_call(c, kDefaultWindowsColor);
    if (starving && !low) {
        if (blink) set_color(3);
        else ntr_call(c, kDefaultWindowsColor);
    }
    c->r[0] = ntr_rd8(c, d + 0x748);
    ntr_call(c, kGoesUp);
    const bool up = (c->r[0] & 0xFF) != 0;
    ntr_call(c, kBossFight);
    const bool boss = (c->r[0] & 0xFF) != 0;
    std::memcpy(c->r, saved, sizeof saved);
    cfie::hud_floor.store(boss ? 0 : int(ntr_rd8(c, d + 0x749)) + int16_t(ntr_rd16(c, d + 0x1E)), std::memory_order_relaxed);
    cfie::hud_floor_up.store(up, std::memory_order_relaxed);
    cfie::hud_calls.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

// Dungeon map: ov29_02339F2C(x, y, entry, screen) (overlay 29 0x0233AAFC) puts one tilemap entry of the map's layer (background 1
// of the screen's engine; the layer table at *0x0235412C + screen * 12 + 0x24) for everything that shows, redraws or clears the map.
// The entries for the dungeon's screen (0) are kept for the frontend's own map (cfie::minimap_cells); while it draws the map, the
// layer gets the game's blank entry (0x1000) instead, so the map is not in the DS picture.
extern "C" int eos_minimap_entry(NtrCpu* c) {
    if (c->r[3] != 0) return 0;
    const int x = int16_t(c->r[0]), y = int16_t(c->r[1]);
    // Kept cells (the map under menus): a new dungeon floor (DUNGEON_PTR +0x748 id / +0x749 floor) starts them empty; a cell blanked
    // after it showed something keeps its entry and a copy of its character as it is now (still the map's: the menu's text comes
    // after), read through BG1CNT's character base.
    static uint32_t kept_floor = 0;
    const uint32_t dungeon = ntr_rd32(c, 0x02354138);
    const uint32_t floor = dungeon >= 0x02000000 && dungeon < 0x02400000 ? 0x10000u | ntr_rd16(c, dungeon + 0x748) : 0;
    if (floor != kept_floor) { kept_floor = floor; std::memset(cfie::minimap_kept, 0, sizeof cfie::minimap_kept); }
    if (x >= 0 && x < 32 && y >= 0 && y < 32) {
        const uint16_t old = cfie::minimap_cells[y][x], now = uint16_t(c->r[2]);
        if ((now & 0x3FF) == 0 && (old & 0x3FF) != 0) {
            const uint32_t chars = 0x06000000 + ((ntr_rd16(c, 0x0400000A) >> 2) & 0xF) * 0x4000 + (old & 0x3FFu) * 64;
            for (uint32_t i = 0; i < 16; i++) { const uint32_t w = ntr_rd32(c, chars + i * 4); std::memcpy(&cfie::minimap_kept_px[y][x][i * 4], &w, 4); }
            cfie::minimap_kept[y][x] = old;
        } else if ((now & 0x3FF) != 0) {
            cfie::minimap_kept[y][x] = 0;  // (shown by the game itself; kept again when it blanks it)
        }
        cfie::minimap_cells[y][x] = now;
    }
    cfie::minimap_writes.fetch_add(1, std::memory_order_relaxed);
    if (cfie::native_minimap.load(std::memory_order_relaxed)) c->r[2] = 0x1000;
    return 0;
}

// The map's blinking leader icon: FlashLeaderIcon(only_top_screen) (overlay 29 0x0233A5F4) adds it as a sprite every other 8
// frames, at the leader's map cell (ov29_0235376C + 2/+4, EU 0x02354384; x >= 100: none), on the top screen's map (top screen
// option 3) and, with r0 = 0 and the map open, over the dungeon's screen. While the port draws the map, the call keeps the top-screen
// icon and its blink counter (r0 = 1) and only reports the cell, for the port's own icon.
extern "C" int eos_leader_icon(NtrCpu* c) {
    if (!cfie::native_minimap.load(std::memory_order_relaxed)) return 0;
    constexpr uint32_t kLeaderCell = 0x02354384;
    const int x = int16_t(ntr_rd16(c, kLeaderCell + 2)), y = int16_t(ntr_rd16(c, kLeaderCell + 4));
    // FlashLeaderIcon increments ov29_0237CFB8+1 before testing bit 3, unless the dungeon hides the icon.
    // EU symbols: ov29_0237CFB8 = 0237DBB8, DUNGEON_PTR = 02354138. Observe only; the guest still advances it.
    const uint32_t dungeon = ntr_rd32(c, 0x02354138);
    const bool visible = dungeon && !ntr_rd8(c, dungeon + 0x1A249) && x >= 0 && x < 100
        && ((ntr_rd8(c, 0x0237DBB9) + 1) & 8) == 0;
    cfie::leader_icon_visible.store(visible, std::memory_order_relaxed);
    cfie::leader_icon_x.store(x < 100 ? x : -1, std::memory_order_relaxed);
    cfie::leader_icon_y.store(y, std::memory_order_relaxed);
    cfie::leader_icon_calls.fetch_add(1, std::memory_order_relaxed);
    if (std::getenv("EOS_LOG_ICON") && cfie::leader_icon_calls % 60 == 0) std::fprintf(stderr, "leader icon: %d,%d r0=%u\n", x, y, c->r[0]);
    c->r[0] = 1;
    return 0;
}

extern "C" void eos_observe_NewWindow(NtrCpu* c) { eos::native_ui::lifecycle_new(c); eos::observe::event(c, "NewWindow"); }
extern "C" void eos_observe_DeleteWindow(NtrCpu* c) { eos::native_ui::lifecycle_slot(int(c->r[0])); eos::observe::event(c, "DeleteWindow"); }
extern "C" void eos_observe_UpdateWindow(NtrCpu* c) { eos::observe::event(c, "UpdateWindow"); }
extern "C" void eos_observe_ClearWindow(NtrCpu* c) { eos::native_ui::lifecycle_clear(int(c->r[0])); eos::observe::event(c, "ClearWindow"); }
extern "C" int eos_ui_draw_suppress(NtrCpu* c) { return eos::native_ui::suppress_draw_pass(c) ? 1 : 0; }
extern "C" int eos_ui_cursor_suppress(NtrCpu* c) { return eos::native_ui::suppress_cursor(c) ? 1 : 0; }
extern "C" int eos_ui_text_map_suppress(NtrCpu* c) { return eos::native_ui::suppress_text_map(c,int(c->r[0])) ? 1 : 0; }
extern "C" void eos_ui_text_map_completed(NtrCpu* c,const uint32_t* entry) { eos::native_ui::text_map_completed(c,entry); }
extern "C" void eos_ui_sub_map_copy_begin(NtrCpu* c) { eos::native_ui::sub_map_copy_begin(c); }
extern "C" void eos_ui_sub_map_copied(NtrCpu* c,const uint32_t* entry) { eos::native_ui::sub_map_copied(c,entry); }
extern "C" void eos_ui_clear_begin(NtrCpu* c) { eos::native_ui::lifecycle_clear(int(c->r[0])); }
extern "C" void eos_observe_CreateSimpleMenuInternal(NtrCpu* c) { eos::observe::event(c, "CreateSimpleMenuInternal"); }
extern "C" void eos_observe_CreateDialogueBox(NtrCpu* c) { eos::observe::event(c, "CreateDialogueBox"); }
extern "C" void eos_observe_ShowStringIdInDialogueBox(NtrCpu* c) { eos::observe::event(c, "ShowStringIdInDialogueBox"); }
extern "C" void eos_observe_ShowStringInDialogueBox(NtrCpu* c) { eos::observe::event(c, "ShowStringInDialogueBox"); }
extern "C" void eos_observe_ShowPortraitInPortraitBox(NtrCpu* c) { eos::observe::event(c, "ShowPortraitInPortraitBox"); }
extern "C" void eos_observe_DrawTextInWindow(NtrCpu* c) { eos::observe::event(c, "DrawTextInWindow"); }
extern "C" void eos_observe_DrawChar(NtrCpu* c) { eos::observe::event(c, "DrawChar"); }
extern "C" void eos_ui_glyph_completed(NtrCpu* c,const uint32_t* entry) { eos::native_ui::glyph_completed(c,entry); }
extern "C" void eos_ui_clear_completed(NtrCpu* c,const uint32_t* entry) { eos::native_ui::clear_completed(c,entry); }
extern "C" void eos_ui_window_created(NtrCpu* c,const uint32_t* entry) { eos::native_ui::window_created(c,entry); }
extern "C" void eos_ui_icon_completed(NtrCpu* c,const uint32_t* entry) { eos::native_ui::icon_completed(c,entry); }
extern "C" void eos_ui_rule_completed(NtrCpu* c,const uint32_t* entry) { eos::native_ui::rule_completed(c,entry); }
extern "C" void eos_ui_bar_completed(NtrCpu* c,const uint32_t* entry) { eos::native_ui::bar_completed(c,entry); }
extern "C" void eos_ui_scroll1_completed(NtrCpu* c,const uint32_t* entry) { eos::native_ui::scroll_completed(c,entry,1); }
extern "C" void eos_ui_scroll2_completed(NtrCpu* c,const uint32_t* entry) { eos::native_ui::scroll_completed(c,entry,2); }
extern "C" void eos_ui_transfer_completed(NtrCpu* c,const uint32_t* entry) { eos::native_ui::transfer_completed(c,entry); eos::native_ui::draw_oam_transfer(c,entry); eos::sprites::transfer(c,entry); }
extern "C" void eos_observe_PreprocessString(NtrCpu* c) { eos::observe::event(c, "PreprocessString"); }
extern "C" void eos_observe_Render3dElement64(NtrCpu* c) { eos::native_ui::draw_submit(c); eos::observe::event(c, "Render3dElement64"); }

extern "C" void eos_ui_delete_alt(NtrCpu* c) { eos::native_ui::lifecycle_slot(int(c->r[0])); }
extern "C" void eos_ui_windows_reset(NtrCpu*) { eos::native_ui::lifecycle_reset(); }

extern "C" void eos_sprite_palette_published(NtrCpu* c,const uint32_t* e) { eos::sprites::palette_published(c,e); }
extern "C" void eos_sprite_palette_completed(NtrCpu* c,const uint32_t* e) { eos::sprites::palette_completed(c,e); }
extern "C" void eos_sprite_wan_resolved(NtrCpu* c,const uint32_t* e) { eos::sprites::wan_resolved(c,e); }
extern "C" void eos_sprite_tile_resolved(NtrCpu* c,const uint32_t* e) { eos::sprites::tile_resolved(c,e); }

extern "C" void eos_ui_draw_queue_begin(NtrCpu* c) { eos::native_ui::draw_queue_begin(c); }
extern "C" void eos_ui_draw_queue_reset(NtrCpu* c) { eos::native_ui::draw_queue_reset(c); }
extern "C" void eos_ui_draw_pair_copied(NtrCpu* c) { eos::native_ui::draw_pair_copied(c); }
extern "C" void eos_ui_draw_cursor_begin(NtrCpu* c) { eos::native_ui::draw_cursor_begin(c); }
extern "C" void eos_ui_draw_switch_begin(NtrCpu* c) { eos::native_ui::draw_switch_begin(c); }
extern "C" void eos_ui_draw_animation_begin(NtrCpu* c) { eos::native_ui::draw_animation_begin(c); eos::sprites::animation_begin(c); }
extern "C" void eos_ui_draw_gpu_allocate(NtrCpu* c) { eos::native_ui::draw_gpu_allocate(c); }
extern "C" void eos_ui_draw_texture_copied(NtrCpu* c) { eos::native_ui::draw_texture_copied(c); }
extern "C" void eos_ui_draw_texture_rendered(NtrCpu* c) { eos::native_ui::draw_texture_rendered(c); }
extern "C" void eos_ui_draw_cursor_end(NtrCpu* c,const uint32_t* e) { eos::native_ui::draw_cursor_end(c,e); }
extern "C" void eos_ui_draw_switch_end(NtrCpu* c,const uint32_t* e) { eos::native_ui::draw_switch_end(c,e); }
extern "C" void eos_ui_draw_animation_end(NtrCpu* c,const uint32_t* e) { eos::native_ui::draw_animation_end(c,e); eos::sprites::animation_end(c,e); }
extern "C" void eos_ui_draw_oam_begin(NtrCpu* c) { eos::native_ui::draw_oam_begin(c); eos::sprites::fragment_begin(c); }
extern "C" void eos_ui_draw_oam_object(NtrCpu* c) { eos::native_ui::draw_oam_object(c); eos::sprites::object(c); }
extern "C" void eos_ui_draw_oam_group_begin(NtrCpu* c) { eos::native_ui::draw_oam_group_begin(c); eos::sprites::grouping(c); }
extern "C" void eos_ui_draw_oam_grouped(NtrCpu* c) { eos::native_ui::draw_oam_grouped(c); eos::sprites::grouped(c); }
extern "C" void eos_ui_draw_oam_completed(NtrCpu* c,const uint32_t* e) { eos::native_ui::draw_oam_completed(c,e); eos::sprites::fragment_end(c,e); }

// Speed hooks (speed_hooks.cpp).
extern "C" void eos_tc_mode_switch(NtrCpu*);
extern "C" void eos_tc_wait_check(NtrCpu*);
extern "C" void eos_tc_action_begin(NtrCpu*);
extern "C" void eos_tc_action_end(NtrCpu*);
extern "C" void eos_tc_equip(NtrCpu*);
extern "C" void eos_tc_guest_moves(NtrCpu*);
extern "C" void eos_tc_orb(NtrCpu*);
extern "C" void eos_exp_share(NtrCpu*);
extern "C" int eos_exp_share_check(NtrCpu*);
extern "C" int eos_exp_share_quiet(NtrCpu*);
extern "C" void eos_exp_share_max(NtrCpu*);
extern "C" void eos_exp_share_summary(NtrCpu*);
extern "C" int eos_push_ally(NtrCpu*);
extern "C" int eos_push_swap(NtrCpu*);
extern "C" void eos_partner_traps(NtrCpu*);
extern "C" void eos_pitfall_floor(NtrCpu*);
extern "C" int eos_pitfall_ui(NtrCpu*);
extern "C" void eos_pitfall_reset(NtrCpu*);
extern "C" int eos_no_one_room_mh(NtrCpu*);
extern "C" void eos_starter_r1(NtrCpu*);
extern "C" void eos_starter_r3(NtrCpu*);
extern "C" void eos_starter_r4(NtrCpu*);
extern "C" int eos_same_type_partner(NtrCpu*);
extern "C" void eos_starter_text(NtrCpu*);
extern "C" int eos_custom_string(NtrCpu*);
extern "C" int eos_appraise_menu(NtrCpu*);
extern "C" int eos_appraise_choice(NtrCpu*);
extern "C" void eos_appraise_start(NtrCpu*);
extern "C" void eos_appraise_money(NtrCpu*);
extern "C" void eos_appraise_loop(NtrCpu*);
extern "C" int eos_ground_repeat(NtrCpu*);
extern "C" void eos_move_stat_accuracy(NtrCpu*, const uint32_t*);
extern "C" void eos_move_stat_power(NtrCpu*, const uint32_t*);
extern "C" void eos_wonder_mail(NtrCpu*, const uint32_t*);
extern "C" void eos_appraise_step(NtrCpu*);
extern "C" void eos_appraise_box(NtrCpu*);
extern "C" void eos_appraise_next(NtrCpu*);
extern "C" void eos_tc_team_menu(NtrCpu*);
extern "C" void eos_tc_rest_menu(NtrCpu*);
extern "C" int eos_tc_partners(NtrCpu*);
extern "C" int eos_tc_partners_skip(NtrCpu*);
extern "C" void eos_bounty_new_day(NtrCpu*);
extern "C" int eos_bounty_defeated(NtrCpu*);
extern "C" void eos_bounty_outlaw(NtrCpu*, const uint32_t*);
extern "C" void eos_bounty_letter_before(NtrCpu*);
extern "C" void eos_bounty_letter_after(NtrCpu*, const uint32_t*);
extern "C" int eos_invasion_drop(NtrCpu*);
extern "C" int eos_invasion_takeaway(NtrCpu*);
extern "C" int eos_invasion_knock_off(NtrCpu*);
extern "C" int eos_invasion_swap(NtrCpu*);
extern "C" int eos_invasion_evolve(NtrCpu*);
extern "C" int eos_no_rescue_attempts(NtrCpu*);
extern "C" int eos_no_rescue_menu(NtrCpu*);
extern "C" int eos_invasion_recruit(NtrCpu*);
extern "C" int eos_tc_skip(NtrCpu*);
extern "C" int eos_tc_wind(NtrCpu*);
extern "C" int eos_move_key(NtrCpu*);
extern "C" void eos_move_combo(NtrCpu*);
extern "C" void eos_qol_weather_begin(NtrCpu*);
extern "C" void eos_qol_weather_end(NtrCpu*);
extern "C" void eos_qol_chimecho_r3(NtrCpu*);
extern "C" void eos_qol_chimecho_r1(NtrCpu*);
extern "C" void eos_qol_chimecho_r0(NtrCpu*);
extern "C" void eos_qol_chimecho_r1eq(NtrCpu*);
extern "C" int eos_qol_dungeon_tip(NtrCpu*);
extern "C" int eos_qol_weather_log(NtrCpu*);
extern "C" int eos_qol_chimecho_skip(NtrCpu*);
extern "C" void eos_speed_dungeon_frame(NtrCpu*);
extern "C" void eos_speed_walk(NtrCpu*);
extern "C" void eos_speed_alert_pause(NtrCpu*);
extern "C" void eos_speed_floor_card(NtrCpu*);
extern "C" void eos_speed_fade_r0(NtrCpu*);
extern "C" void eos_speed_fade_r1(NtrCpu*);
extern "C" void eos_speed_camera_pause(NtrCpu*);
extern "C" void eos_coop_ai_skip_r4(NtrCpu*);
extern "C" int eos_coop_skip_display(NtrCpu*);
extern "C" int eos_coop_skip_camera(NtrCpu*);
extern "C" int eos_coop_pass(NtrCpu*);
extern "C" void eos_ledger_look(NtrCpu*, const uint32_t*);
extern "C" void eos_ledger_look_before(NtrCpu*);
extern "C" void eos_ledger_compacted(NtrCpu*, const uint32_t*);
extern "C" void eos_ledger_storage_compacting(NtrCpu*);
extern "C" void eos_ledger_storage_compacted(NtrCpu*, const uint32_t*);
extern "C" void eos_ledger_use(NtrCpu*);
extern "C" void eos_ledger_picking(NtrCpu*);
extern "C" void eos_ledger_no_held(NtrCpu*);
extern "C" void eos_ledger_storing(NtrCpu*);
extern "C" void eos_ledger_stored(NtrCpu*, const uint32_t*);
extern "C" void eos_ledger_removing(NtrCpu*);
extern "C" void eos_ledger_throwing(NtrCpu*);
extern "C" void eos_ledger_thrown(NtrCpu*, const uint32_t*);
extern "C" void eos_ledger_picking_entity(NtrCpu*);
extern "C" void eos_ledger_picked(NtrCpu*, const uint32_t*);
extern "C" void eos_ledger_adding(NtrCpu*);
extern "C" void eos_ledger_added(NtrCpu*, const uint32_t*);
extern "C" void eos_ledger_spawned(NtrCpu*, const uint32_t*);
extern "C" void eos_ledger_lift(NtrCpu*);
extern "C" void eos_ledger_fainting(NtrCpu*);
extern "C" void eos_ledger_fainted(NtrCpu*, const uint32_t*);
extern "C" void eos_coop_ai_skip_r7(NtrCpu*);
extern "C" void eos_coop_camera_tile_x(NtrCpu*);
extern "C" void eos_coop_camera_tile_y(NtrCpu*);
extern "C" void eos_coop_camera_pixel_x(NtrCpu*);
extern "C" void eos_coop_camera_pixel_y(NtrCpu*);
extern "C" int eos_coop_display_entity(NtrCpu*);
extern "C" void eos_coop_enemy_hp(NtrCpu*, const uint32_t*);
extern "C" void eos_coop_enemy_density(NtrCpu*);
extern "C" void eos_coop_bag_capacity(NtrCpu*, const uint32_t*);
extern "C" void eos_coop_dungeon_over(NtrCpu*, const uint32_t*);
extern "C" void eos_coop_team(NtrCpu*);
extern "C" void eos_run_enter_set(NtrCpu*);
extern "C" void eos_run_jump(NtrCpu*);
extern "C" void eos_run_seed(NtrCpu*);
extern "C" int eos_ask_moves(NtrCpu*);
extern "C" int eos_ask_yes_no(NtrCpu*);
extern "C" int eos_ask_join(NtrCpu*);
extern "C" int eos_ask_name(NtrCpu*);
extern "C" int eos_try_recruit(NtrCpu*);
extern "C" int eos_recruit_tail(NtrCpu*);
extern "C" int eos_recruit_message(NtrCpu*);
extern "C" int eos_turn_stairs(NtrCpu*);
extern "C" int eos_run_rand(NtrCpu*);
extern "C" void eos_run_floor(NtrCpu*, const uint32_t*);
extern "C" void eos_coop_guest_species(NtrCpu*, const uint32_t*);
extern "C" void eos_coop_ground_control(NtrCpu*);
extern "C" void eos_coop_ground_camera(NtrCpu*);
extern "C" void eos_coop_ground_buttons(NtrCpu*);
extern "C" int eos_coop_minimap_entity(NtrCpu*);
extern "C" void eos_coop_draw_begin(NtrCpu*);
extern "C" void eos_coop_draw_end(NtrCpu*, const uint32_t*);
extern "C" int eos_speed_projectile(NtrCpu*);
extern "C" int eos_speed_alert_box(NtrCpu*);
extern "C" int eos_speed_animation(NtrCpu*);
extern "C" void eos_speed_text(NtrCpu*);

// The frontend features below were written for another game and are inert until EoS versions exist.
namespace cfie {
void queue_sound(uint16_t) {}
MovieState movie() { return {}; }
bool select_release(const std::string& game_code) { return game_code == "C2SP"; }

void* find_hook(const char* name) {
    static const struct {
        const char* name;
        void* fn;
    } kHooks[] = {
        {"eos_tc_mode_switch", reinterpret_cast<void*>(&eos_tc_mode_switch)},
        {"eos_tc_wait_check", reinterpret_cast<void*>(&eos_tc_wait_check)},
        {"eos_tc_action_begin", reinterpret_cast<void*>(&eos_tc_action_begin)},
        {"eos_tc_action_end", reinterpret_cast<void*>(&eos_tc_action_end)},
        {"eos_tc_equip", reinterpret_cast<void*>(&eos_tc_equip)},
        {"eos_tc_guest_moves", reinterpret_cast<void*>(&eos_tc_guest_moves)},
        {"eos_tc_orb", reinterpret_cast<void*>(&eos_tc_orb)},
        {"eos_exp_share", reinterpret_cast<void*>(&eos_exp_share)},
        {"eos_exp_share_check", reinterpret_cast<void*>(&eos_exp_share_check)},
        {"eos_exp_share_quiet", reinterpret_cast<void*>(&eos_exp_share_quiet)},
        {"eos_exp_share_max", reinterpret_cast<void*>(&eos_exp_share_max)},
        {"eos_exp_share_summary", reinterpret_cast<void*>(&eos_exp_share_summary)},
        {"eos_push_ally", reinterpret_cast<void*>(&eos_push_ally)},
        {"eos_push_swap", reinterpret_cast<void*>(&eos_push_swap)},
        {"eos_partner_traps", reinterpret_cast<void*>(&eos_partner_traps)},
        {"eos_pitfall_floor", reinterpret_cast<void*>(&eos_pitfall_floor)},
        {"eos_pitfall_ui", reinterpret_cast<void*>(&eos_pitfall_ui)},
        {"eos_pitfall_reset", reinterpret_cast<void*>(&eos_pitfall_reset)},
        {"eos_no_one_room_mh", reinterpret_cast<void*>(&eos_no_one_room_mh)},
        {"eos_starter_r1", reinterpret_cast<void*>(&eos_starter_r1)},
        {"eos_starter_r3", reinterpret_cast<void*>(&eos_starter_r3)},
        {"eos_starter_r4", reinterpret_cast<void*>(&eos_starter_r4)},
        {"eos_same_type_partner", reinterpret_cast<void*>(&eos_same_type_partner)},
        {"eos_starter_text", reinterpret_cast<void*>(&eos_starter_text)},
        {"eos_custom_string", reinterpret_cast<void*>(&eos_custom_string)},
        {"eos_appraise_menu", reinterpret_cast<void*>(&eos_appraise_menu)},
        {"eos_appraise_choice", reinterpret_cast<void*>(&eos_appraise_choice)},
        {"eos_appraise_start", reinterpret_cast<void*>(&eos_appraise_start)},
        {"eos_appraise_money", reinterpret_cast<void*>(&eos_appraise_money)},
        {"eos_appraise_loop", reinterpret_cast<void*>(&eos_appraise_loop)},
        {"eos_ground_repeat", reinterpret_cast<void*>(&eos_ground_repeat)},
        {"eos_move_stat_accuracy", reinterpret_cast<void*>(&eos_move_stat_accuracy)},
        {"eos_move_stat_power", reinterpret_cast<void*>(&eos_move_stat_power)},
        {"eos_wonder_mail", reinterpret_cast<void*>(&eos_wonder_mail)},
        {"eos_appraise_step", reinterpret_cast<void*>(&eos_appraise_step)},
        {"eos_appraise_box", reinterpret_cast<void*>(&eos_appraise_box)},
        {"eos_appraise_next", reinterpret_cast<void*>(&eos_appraise_next)},
        {"eos_tc_team_menu", reinterpret_cast<void*>(&eos_tc_team_menu)},
        {"eos_tc_rest_menu", reinterpret_cast<void*>(&eos_tc_rest_menu)},
        {"eos_tc_partners", reinterpret_cast<void*>(&eos_tc_partners)},
        {"eos_tc_partners_skip", reinterpret_cast<void*>(&eos_tc_partners_skip)},
        {"eos_bounty_new_day", reinterpret_cast<void*>(&eos_bounty_new_day)},
        {"eos_bounty_defeated", reinterpret_cast<void*>(&eos_bounty_defeated)},
        {"eos_bounty_outlaw", reinterpret_cast<void*>(&eos_bounty_outlaw)},
        {"eos_bounty_letter_before", reinterpret_cast<void*>(&eos_bounty_letter_before)},
        {"eos_bounty_letter_after", reinterpret_cast<void*>(&eos_bounty_letter_after)},
        {"eos_invasion_drop", reinterpret_cast<void*>(&eos_invasion_drop)},
        {"eos_invasion_takeaway", reinterpret_cast<void*>(&eos_invasion_takeaway)},
        {"eos_invasion_knock_off", reinterpret_cast<void*>(&eos_invasion_knock_off)},
        {"eos_invasion_swap", reinterpret_cast<void*>(&eos_invasion_swap)},
        {"eos_no_rescue_attempts", reinterpret_cast<void*>(&eos_no_rescue_attempts)},
        {"eos_no_rescue_menu", reinterpret_cast<void*>(&eos_no_rescue_menu)},
        {"eos_invasion_evolve", reinterpret_cast<void*>(&eos_invasion_evolve)},
        {"eos_invasion_recruit", reinterpret_cast<void*>(&eos_invasion_recruit)},
        {"eos_tc_skip", reinterpret_cast<void*>(&eos_tc_skip)},
        {"eos_tc_wind", reinterpret_cast<void*>(&eos_tc_wind)},
        {"eos_move_key", reinterpret_cast<void*>(&eos_move_key)},
        {"eos_move_combo", reinterpret_cast<void*>(&eos_move_combo)},
        {"eos_qol_weather_begin", reinterpret_cast<void*>(&eos_qol_weather_begin)},
        {"eos_qol_weather_end", reinterpret_cast<void*>(&eos_qol_weather_end)},
        {"eos_qol_chimecho_r3", reinterpret_cast<void*>(&eos_qol_chimecho_r3)},
        {"eos_qol_chimecho_r1", reinterpret_cast<void*>(&eos_qol_chimecho_r1)},
        {"eos_qol_chimecho_r0", reinterpret_cast<void*>(&eos_qol_chimecho_r0)},
        {"eos_qol_chimecho_r1eq", reinterpret_cast<void*>(&eos_qol_chimecho_r1eq)},
        {"eos_qol_dungeon_tip", reinterpret_cast<void*>(&eos_qol_dungeon_tip)},
        {"eos_qol_weather_log", reinterpret_cast<void*>(&eos_qol_weather_log)},
        {"eos_qol_chimecho_skip", reinterpret_cast<void*>(&eos_qol_chimecho_skip)},
        {"eos_speed_dungeon_frame", reinterpret_cast<void*>(&eos_speed_dungeon_frame)},
        {"eos_speed_walk", reinterpret_cast<void*>(&eos_speed_walk)},
        {"eos_speed_alert_pause", reinterpret_cast<void*>(&eos_speed_alert_pause)},
        {"eos_speed_floor_card", reinterpret_cast<void*>(&eos_speed_floor_card)},
        {"eos_speed_fade_r0", reinterpret_cast<void*>(&eos_speed_fade_r0)},
        {"eos_speed_fade_r1", reinterpret_cast<void*>(&eos_speed_fade_r1)},
        {"eos_speed_camera_pause", reinterpret_cast<void*>(&eos_speed_camera_pause)},
        {"eos_coop_ai_skip_r4", reinterpret_cast<void*>(&eos_coop_ai_skip_r4)},
        {"eos_coop_skip_display", reinterpret_cast<void*>(&eos_coop_skip_display)},
        {"eos_coop_skip_camera", reinterpret_cast<void*>(&eos_coop_skip_camera)},
        {"eos_coop_pass", reinterpret_cast<void*>(&eos_coop_pass)},
        {"eos_ledger_look", reinterpret_cast<void*>(&eos_ledger_look)},
        {"eos_ledger_look_before", reinterpret_cast<void*>(&eos_ledger_look_before)},
        {"eos_ledger_compacted", reinterpret_cast<void*>(&eos_ledger_compacted)},
        {"eos_ledger_storage_compacting", reinterpret_cast<void*>(&eos_ledger_storage_compacting)},
        {"eos_ledger_storage_compacted", reinterpret_cast<void*>(&eos_ledger_storage_compacted)},
        {"eos_ledger_use", reinterpret_cast<void*>(&eos_ledger_use)},
        {"eos_ledger_picking", reinterpret_cast<void*>(&eos_ledger_picking)},
        {"eos_ledger_no_held", reinterpret_cast<void*>(&eos_ledger_no_held)},
        {"eos_ledger_storing", reinterpret_cast<void*>(&eos_ledger_storing)},
        {"eos_ledger_stored", reinterpret_cast<void*>(&eos_ledger_stored)},
        {"eos_ledger_removing", reinterpret_cast<void*>(&eos_ledger_removing)},
        {"eos_ledger_throwing", reinterpret_cast<void*>(&eos_ledger_throwing)},
        {"eos_ledger_thrown", reinterpret_cast<void*>(&eos_ledger_thrown)},
        {"eos_ledger_picking_entity", reinterpret_cast<void*>(&eos_ledger_picking_entity)},
        {"eos_ledger_picked", reinterpret_cast<void*>(&eos_ledger_picked)},
        {"eos_ledger_adding", reinterpret_cast<void*>(&eos_ledger_adding)},
        {"eos_ledger_added", reinterpret_cast<void*>(&eos_ledger_added)},
        {"eos_ledger_spawned", reinterpret_cast<void*>(&eos_ledger_spawned)},
        {"eos_ledger_lift", reinterpret_cast<void*>(&eos_ledger_lift)},
        {"eos_ledger_fainting", reinterpret_cast<void*>(&eos_ledger_fainting)},
        {"eos_ledger_fainted", reinterpret_cast<void*>(&eos_ledger_fainted)},
        {"eos_coop_ai_skip_r7", reinterpret_cast<void*>(&eos_coop_ai_skip_r7)},
        {"eos_coop_camera_tile_x", reinterpret_cast<void*>(&eos_coop_camera_tile_x)},
        {"eos_coop_camera_tile_y", reinterpret_cast<void*>(&eos_coop_camera_tile_y)},
        {"eos_coop_camera_pixel_x", reinterpret_cast<void*>(&eos_coop_camera_pixel_x)},
        {"eos_coop_camera_pixel_y", reinterpret_cast<void*>(&eos_coop_camera_pixel_y)},
        {"eos_coop_enemy_hp", reinterpret_cast<void*>(&eos_coop_enemy_hp)},
        {"eos_coop_bag_capacity", reinterpret_cast<void*>(&eos_coop_bag_capacity)},
        {"eos_coop_team", reinterpret_cast<void*>(&eos_coop_team)},
        {"eos_run_enter_set", reinterpret_cast<void*>(&eos_run_enter_set)},
        {"eos_run_jump", reinterpret_cast<void*>(&eos_run_jump)},
        {"eos_run_seed", reinterpret_cast<void*>(&eos_run_seed)},
        {"eos_run_rand", reinterpret_cast<void*>(&eos_run_rand)},
        {"eos_ask_moves", reinterpret_cast<void*>(&eos_ask_moves)},
        {"eos_ask_join", reinterpret_cast<void*>(&eos_ask_join)},
        {"eos_try_recruit", reinterpret_cast<void*>(&eos_try_recruit)},
        {"eos_recruit_tail", reinterpret_cast<void*>(&eos_recruit_tail)},
        {"eos_recruit_message", reinterpret_cast<void*>(&eos_recruit_message)},
        {"eos_ask_name", reinterpret_cast<void*>(&eos_ask_name)},
        {"eos_ask_yes_no", reinterpret_cast<void*>(&eos_ask_yes_no)},
        {"eos_turn_stairs", reinterpret_cast<void*>(&eos_turn_stairs)},
        {"eos_run_floor", reinterpret_cast<void*>(&eos_run_floor)},
        {"eos_coop_guest_species", reinterpret_cast<void*>(&eos_coop_guest_species)},
        {"eos_coop_ground_camera", reinterpret_cast<void*>(&eos_coop_ground_camera)},
        {"eos_coop_ground_control", reinterpret_cast<void*>(&eos_coop_ground_control)},
        {"eos_coop_ground_buttons", reinterpret_cast<void*>(&eos_coop_ground_buttons)},
        {"eos_coop_dungeon_over", reinterpret_cast<void*>(&eos_coop_dungeon_over)},
        {"eos_coop_enemy_density", reinterpret_cast<void*>(&eos_coop_enemy_density)},
        {"eos_coop_display_entity", reinterpret_cast<void*>(&eos_coop_display_entity)},
        {"eos_coop_minimap_entity", reinterpret_cast<void*>(&eos_coop_minimap_entity)},
        {"eos_coop_draw_begin", reinterpret_cast<void*>(&eos_coop_draw_begin)},
        {"eos_coop_draw_end", reinterpret_cast<void*>(&eos_coop_draw_end)},
        {"eos_speed_projectile", reinterpret_cast<void*>(&eos_speed_projectile)},
        {"eos_speed_alert_box", reinterpret_cast<void*>(&eos_speed_alert_box)},
        {"eos_speed_animation", reinterpret_cast<void*>(&eos_speed_animation)},
        {"eos_speed_text", reinterpret_cast<void*>(&eos_speed_text)},
        {"eos_ui_draw_queue_begin", reinterpret_cast<void*>(&eos_ui_draw_queue_begin)},
        {"eos_ui_draw_queue_reset", reinterpret_cast<void*>(&eos_ui_draw_queue_reset)},
        {"eos_ui_draw_pair_copied", reinterpret_cast<void*>(&eos_ui_draw_pair_copied)},
        {"eos_ground_sprite_cull", reinterpret_cast<void*>(&eos_ground_sprite_cull)},
        {"eos_bubble_wrap_96", reinterpret_cast<void*>(&eos_bubble_wrap_96)},
        {"eos_bubble_wrap_48", reinterpret_cast<void*>(&eos_bubble_wrap_48)},
        {"eos_bubble_respawn", reinterpret_cast<void*>(&eos_bubble_respawn)},
        {"eos_actor_placed", reinterpret_cast<void*>(&eos_actor_placed)},
        {"eos_ground_cloud_x", reinterpret_cast<void*>(&eos_ground_cloud_x)},
        {"eos_ground_clouds", reinterpret_cast<void*>(&eos_ground_clouds)},
        {"eos_ui_draw_cursor_begin", reinterpret_cast<void*>(&eos_ui_draw_cursor_begin)},
        {"eos_ui_draw_switch_begin", reinterpret_cast<void*>(&eos_ui_draw_switch_begin)},
        {"eos_ui_draw_animation_begin", reinterpret_cast<void*>(&eos_ui_draw_animation_begin)},
        {"eos_ui_draw_gpu_allocate", reinterpret_cast<void*>(&eos_ui_draw_gpu_allocate)},
        {"eos_ui_draw_texture_copied", reinterpret_cast<void*>(&eos_ui_draw_texture_copied)},
        {"eos_ui_draw_texture_rendered", reinterpret_cast<void*>(&eos_ui_draw_texture_rendered)},
        {"eos_ui_draw_cursor_end", reinterpret_cast<void*>(&eos_ui_draw_cursor_end)},
        {"eos_ui_draw_switch_end", reinterpret_cast<void*>(&eos_ui_draw_switch_end)},
        {"eos_ui_draw_animation_end", reinterpret_cast<void*>(&eos_ui_draw_animation_end)},
        {"eos_sprite_palette_published", reinterpret_cast<void*>(&eos_sprite_palette_published)},
        {"eos_sprite_palette_completed", reinterpret_cast<void*>(&eos_sprite_palette_completed)},
        {"eos_sprite_wan_resolved", reinterpret_cast<void*>(&eos_sprite_wan_resolved)},
        {"eos_sprite_tile_resolved", reinterpret_cast<void*>(&eos_sprite_tile_resolved)},
        {"eos_ui_draw_oam_begin", reinterpret_cast<void*>(&eos_ui_draw_oam_begin)},
        {"eos_ui_draw_oam_object", reinterpret_cast<void*>(&eos_ui_draw_oam_object)},
        {"eos_ui_draw_oam_group_begin", reinterpret_cast<void*>(&eos_ui_draw_oam_group_begin)},
        {"eos_ui_draw_oam_grouped", reinterpret_cast<void*>(&eos_ui_draw_oam_grouped)},
        {"eos_ui_draw_oam_completed", reinterpret_cast<void*>(&eos_ui_draw_oam_completed)},
        {"eos_ui_delete_alt", reinterpret_cast<void*>(&eos_ui_delete_alt)},
        {"eos_ui_glyph_completed", reinterpret_cast<void*>(&eos_ui_glyph_completed)},
        {"eos_ui_clear_completed", reinterpret_cast<void*>(&eos_ui_clear_completed)},
        {"eos_ui_window_created", reinterpret_cast<void*>(&eos_ui_window_created)},
        {"eos_ui_draw_suppress", reinterpret_cast<void*>(&eos_ui_draw_suppress)},
        {"eos_ui_cursor_suppress", reinterpret_cast<void*>(&eos_ui_cursor_suppress)},
        {"eos_ui_text_map_suppress", reinterpret_cast<void*>(&eos_ui_text_map_suppress)},
        {"eos_ui_text_map_completed", reinterpret_cast<void*>(&eos_ui_text_map_completed)},
        {"eos_ui_sub_map_copy_begin", reinterpret_cast<void*>(&eos_ui_sub_map_copy_begin)},
        {"eos_ui_sub_map_copied", reinterpret_cast<void*>(&eos_ui_sub_map_copied)},
        {"eos_ui_clear_begin", reinterpret_cast<void*>(&eos_ui_clear_begin)},
        {"eos_ui_icon_completed", reinterpret_cast<void*>(&eos_ui_icon_completed)},
        {"eos_ui_rule_completed", reinterpret_cast<void*>(&eos_ui_rule_completed)},
        {"eos_ui_bar_completed", reinterpret_cast<void*>(&eos_ui_bar_completed)},
        {"eos_ui_scroll1_completed", reinterpret_cast<void*>(&eos_ui_scroll1_completed)},
        {"eos_ui_scroll2_completed", reinterpret_cast<void*>(&eos_ui_scroll2_completed)},
        {"eos_ui_transfer_completed", reinterpret_cast<void*>(&eos_ui_transfer_completed)},
        {"eos_ui_windows_reset", reinterpret_cast<void*>(&eos_ui_windows_reset)},
        {"eos_observe_NewWindow", reinterpret_cast<void*>(&eos_observe_NewWindow)},
        {"eos_observe_DeleteWindow", reinterpret_cast<void*>(&eos_observe_DeleteWindow)},
        {"eos_observe_UpdateWindow", reinterpret_cast<void*>(&eos_observe_UpdateWindow)},
        {"eos_observe_ClearWindow", reinterpret_cast<void*>(&eos_observe_ClearWindow)},
        {"eos_observe_CreateSimpleMenuInternal", reinterpret_cast<void*>(&eos_observe_CreateSimpleMenuInternal)},
        {"eos_observe_CreateDialogueBox", reinterpret_cast<void*>(&eos_observe_CreateDialogueBox)},
        {"eos_observe_ShowStringIdInDialogueBox", reinterpret_cast<void*>(&eos_observe_ShowStringIdInDialogueBox)},
        {"eos_observe_ShowStringInDialogueBox", reinterpret_cast<void*>(&eos_observe_ShowStringInDialogueBox)},
        {"eos_observe_ShowPortraitInPortraitBox", reinterpret_cast<void*>(&eos_observe_ShowPortraitInPortraitBox)},
        {"eos_observe_DrawTextInWindow", reinterpret_cast<void*>(&eos_observe_DrawTextInWindow)},
        {"eos_observe_DrawChar", reinterpret_cast<void*>(&eos_observe_DrawChar)},
        {"eos_observe_PreprocessString", reinterpret_cast<void*>(&eos_observe_PreprocessString)},
        {"eos_observe_Render3dElement64", reinterpret_cast<void*>(&eos_observe_Render3dElement64)},
        {"eos_os_irq_handler", reinterpret_cast<void*>(&eos_os_irq_handler)},
        {"eos_ground_camera", reinterpret_cast<void*>(&eos_ground_camera)},
        {"eos_ground_camera_clamp", reinterpret_cast<void*>(&eos_ground_camera_clamp)},
        {"eos_map_render_1", reinterpret_cast<void*>(&eos_map_render_1)},
        {"eos_map_render_1w", reinterpret_cast<void*>(&eos_map_render_1w)},
        {"eos_map_render_2", reinterpret_cast<void*>(&eos_map_render_2)},
        {"eos_map_render_2w", reinterpret_cast<void*>(&eos_map_render_2w)},
        {"eos_dungeon_hud", reinterpret_cast<void*>(&eos_dungeon_hud)},
        {"eos_minimap_entry", reinterpret_cast<void*>(&eos_minimap_entry)},
        {"eos_leader_icon", reinterpret_cast<void*>(&eos_leader_icon)},
        {"eos_dungeon_darkness", reinterpret_cast<void*>(&eos_dungeon_darkness)},
        {"eos_visible_on_screen", reinterpret_cast<void*>(&eos_visible_on_screen)},
        {"eos_obj_offscreen", reinterpret_cast<void*>(&eos_obj_offscreen)},
        {"eos_display_rect", reinterpret_cast<void*>(&eos_display_rect)},
        {"eos_ground_shadow", reinterpret_cast<void*>(&eos_ground_shadow)},
        {"eos_monster_shadow", reinterpret_cast<void*>(&eos_monster_shadow)},
        {"eos_thrown_shadow", reinterpret_cast<void*>(&eos_thrown_shadow)},
        {"eos_weather_columns", reinterpret_cast<void*>(&eos_weather_columns)},
        {"eos_item_range", reinterpret_cast<void*>(&eos_item_range)},
        {"eos_item_object", reinterpret_cast<void*>(&eos_item_object)},
        {"eos_stat_arrow_range", reinterpret_cast<void*>(&eos_stat_arrow_range)},
        {"eos_stat_arrow_object", reinterpret_cast<void*>(&eos_stat_arrow_object)},
        {"eos_dungeon_floor_draw", reinterpret_cast<void*>(&eos_dungeon_floor_draw)},
        {"eos_dungeon_floor_column", reinterpret_cast<void*>(&eos_dungeon_floor_column)},
        {"eos_dungeon_floor_row", reinterpret_cast<void*>(&eos_dungeon_floor_row)},
        {"eos_tile_grid_draw", reinterpret_cast<void*>(&eos_tile_grid_draw)},
        {"eos_tile_grid_hide", reinterpret_cast<void*>(&eos_tile_grid_hide)},
        {"eos_dungeon_tasks_reset", reinterpret_cast<void*>(&eos_dungeon_tasks_reset)},
        {"eos_dungeon_task_init", reinterpret_cast<void*>(&eos_dungeon_task_init)},
        {"eos_dungeon_tasks_dispatch", reinterpret_cast<void*>(&eos_dungeon_tasks_dispatch)},
        {"eos_dungeon_task_yield", reinterpret_cast<void*>(&eos_dungeon_task_yield)},
        {"eos_leader_cheats", reinterpret_cast<void*>(&eos_leader_cheats)},
        {"ntr_nitro_save_context", reinterpret_cast<void*>(&ntr_nitro_save_context)},
        {"ntr_nitro_load_context", reinterpret_cast<void*>(&ntr_nitro_load_context)},
        {"ntr_nitro_init_context", reinterpret_cast<void*>(&ntr_nitro_init_context)},
    };
    for (const auto& h : kHooks)
        if (std::strcmp(h.name, name) == 0) return h.fn;
    return nullptr;
}
}  // namespace cfie
