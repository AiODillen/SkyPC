// State the game hooks (CFIE, CFIP) share with the frontend.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>

namespace cfie {

struct GameEvents {
    // Background music started for the first time: the title screen (nothing before it plays BGM).
    bool title_bgm_started = false;
};

extern GameEvents events;

// Save reads and writes at once instead of at the DS's pace (see cfie_card_backup_request).
extern bool fast_saving;
// Settings > Game: dungeon speed 1-4 and text speed 1-4 (5 = instant); 1 = the game's own (speed_hooks.cpp).
extern int dungeon_speed;
extern int text_speed;
// Settings > Game toggles (speed_hooks.cpp; the SkyTemple patches of the same names): off = the game's own behaviour.
extern bool no_tips, weather_no_stop, short_camera_pauses, fast_chimecho;
// Complete Team Control (setting game.team_control; Start on the leader's turn switches manual mode). team_control_note: 1 = now
// automatic, 2 = now manual (a toast).
extern bool team_control;
// Exp. Share: percent of the team's experience every other recruited member gets (0 = off; speed_hooks.cpp).
extern int exp_share;
// Push allies: walking into an ally pushes it (B + direction swaps; speed_hooks.cpp).
extern bool push_allies;
// L + A/B/X/Y in a dungeon: the leader uses move 1-4 (speed_hooks.cpp eos_move_combo).
extern bool move_combo;
// Trap and floor options (speed_hooks.cpp).
extern bool partner_traps, pitfall_tweak, no_one_room_mh;
// Starter options: the hero species instead of the quiz result (0 = quiz), partners of the hero's type allowed.
extern int starter;
extern bool same_type_partner;
// Appraise all: Xatu's menu opens every box in the bag at once (speed_hooks.cpp).
extern bool appraise_all;
extern bool move_stats;  // the exact accuracy / power after a move description's stars (speed_hooks.cpp)
// Skip cutscenes already seen (main.cpp scene_skip, recorded as the script step `sceneskip N`): while a seen acting scene runs,
// ground mode runs its per-frame logic up to this many extra times per frame (speed_hooks.cpp eos_ground_repeat); 0 = off.
extern std::atomic<int> scene_repeat;
// Auto-explore (action auto_explore, script step `explore 1|0`): while set, the leader walks one step a turn toward the nearest
// item / unexplored tile / the stairs (speed_hooks.cpp eos_auto_explore, from eos_leader_cheats). explore_note: why it stopped
// (1 enemy in sight, 2 HP low, 3 at the stairs, 4 nothing left to reach), for a toast.
extern std::atomic<bool> auto_explore;
extern std::atomic<int> explore_note;
extern std::atomic<int> explore_dir;  // the step (enum direction_id) the frontend presses on the D-pad next frame; -1 none
extern std::atomic<int> team_control_note;

// Analog movement (see cfie_pack_input): when this console sends its stick in its input records. Every console of
// this build moves a character by the stick its records carry, whatever its own setting, so all stay in step.
// The 3D projection's aspect ratio (width over height, 4.12 fixed point): 0x1555 is the DS's 4:3.
extern uint16_t aspect;
// Explorers of Sky: the picture's extra pixels on each side (0 = 4:3), so the ground map's camera stays inside the map (see
// eos_ground_camera in cfie_hooks.cpp). Set by the frontend from what the renderer is using.
extern int wide_extra;
// The picture's extra pixels on each side as far as the game is concerned (what native floors would draw, whether or not they do):
// how far entities are displayed and dungeon darkness reaches with the "nativewide" key. 0 when the picture is 4:3.
extern int view_extra;
extern int reach_extra;   // ground: the picture's extra width ignoring a still picture shown now (the width a newly loaded map gets)
extern bool early_reach;
extern bool exit_clamp;   // at a ground map side with a screen transition the camera stops at the map's edge (behaviours.txt "exits")  // ground map windows are drawn for reach_extra too (behaviours.txt "reach")
// The widest picture the current ground map can fill: half the room the camera has in it (the map's width less the screen's), so
// the sides never show past its edges. Set by eos_ground_camera; the frontend keeps wide_extra at or under it.
// Past kMaxDungeonExtra / OAM's reach (native world): the dungeon darkness reaches as far as the picture, and monsters are displayed
// that far (eos_visible_on_screen, eos_display_rect). Off before a dump's "nativewide" key.
extern bool native_wide;
extern int map_extra_limit;
extern bool scene_fit;  // a scenes "fit" row matches: the camera stays where the view (scene_room_extra wide each side) is inside the map
extern int scene_room_extra;  // half of the shown ground map's camera range, in pixels (at most kMaxNativeExtra): the width that fills the map exactly (scene_layouts.txt "fit")
extern bool after_restore;  // past the bug-dump checkpoint (always true outside a replay)
extern bool mirror_edges;  // the picture shows the map mirrored past its edges (false while replaying an older bug dump)
// With mirror_edges: past the map's left/right edge its outer wall repeats (edge_column) instead of the map mirrored (false while
// replaying a bug dump recorded before this).
extern bool repeat_edges;
// Simple objects (shadows, dungeon floor items: AddSimpleObjToOam) drawn as far as monsters are displayed, parked off OAM past its
// reach (eos_ground_shadow, eos_monster_shadow, eos_item_range/eos_item_object; behaviours key "objects"; false while replaying a
// bug dump recorded before this).
extern bool wide_objects;
// Ground bubbles (the beach's Krabby bubbles) wrap past the wide picture's edges, not the DS screen's (eos_bubble_wrap_*; behaviours key
// "bubbles"; false while replaying a bug dump recorded before this).
extern bool wide_bubbles;
// 3D weather (fog, sandstorm, tileset weather) tiled across the wide dungeon picture (eos_weather_columns; behaviours key "weather";
// false while replaying a bug dump recorded before this).
extern bool wide_weather;
// Past a ground map's left/right edge (repeat_edges), per side: the map's outer wall, the block of its `period` edge chunk columns
// repeated as often as the picture needs (period: eos::world::edge_periods), or with period 0 (an edge that does not repeat, e.g.
// a river bank) its outer kEdgeBand chunk columns, alternately mirrored and not (seamless, and never more than that band of the map).
constexpr int kEdgeBand = 4;
// The map's chunk column shown at chunk column cx (any, also past the edges); mirrored: its columns reversed, tiles flipped.
inline int edge_column(int cx, int width, int left, int right, bool& mirrored) {
    mirrored = false;
    if (cx >= 0 && cx < width) return cx;
    const int period = cx < 0 ? left : right, d = cx < 0 ? -cx - 1 : cx - width;  // (d: chunks past the edge, from 0)
    if (period > 0) return cx < 0 ? period - 1 - d % period : width - period + d % period;
    const int band = std::min(kEdgeBand, width), o = d % band;
    mirrored = (d / band) % 2 == 0;
    const int inward = mirrored ? o : band - 1 - o;  // (columns from the edge)
    return cx < 0 ? inward : width - 1 - inward;
}
extern bool wrap_floor;  // wrapping ground maps left of chunk 0 read the map's last chunks (false while replaying an older bug dump)
extern bool screen_pictures;  // one-screen ground art on engine A stays 4:3 (behaviours.txt "screens")
extern bool story_pictures;  // the ROM's single story pictures (up to 312 px) stay 4:3 (behaviours.txt "pictures")
extern bool picture_sheets;  // the ROM's picture-sheet maps stay 4:3 (only bg 286 while replaying an older bug dump)
extern bool free_walking;    // the player walks a ground map (script request 3/5): no cutscene entrances (main.cpp)
extern bool wide_entrances;  // cutscene actors walk in from past the wide picture's edge (false while replaying an older bug dump)
// Where the ground map in view ends, on the DS screen (pixels: its left and right edges, its top), from the map windows drawn
// (draw_map_window; the widest map when two are). on: a map that ends (not a wrapping one). Presentation only (Presenter::set_map_edges).
struct MapEdges {
    bool on = false;
    int left = 0, right = 0, top = 0, width = 0;
    uint32_t render = 0;
};
extern MapEdges map_edges;
// Per graphics engine (0 = A, 1 = B): the ground_bg showing a still picture there (eos_ground_camera), 0 if none. While the
// screen shown shows one, the picture stays 4:3 (a sky or picture on the hidden screen does not).
extern uint32_t still_picture[2];
// Per graphics engine: the real art the ground map in view has past the DS screen on each side (pixels, the smaller side; 0 for a
// still picture, kMaxNativeExtra for a wrapping map), the least over its layers drawn this frame; -1 = none drawn since the frontend
// last read it (main.cpp resets it each frame). The width of scene_layouts.txt show=both scenes (both screens as wide as both have art).
extern int engine_room[2];
// Testing (input script `warp`): asks the game to warp the dungeon leader next to the stairs. Consumed by eos_debug_warp.
extern std::atomic<bool> request_warp;
// Testing (input script `go`): while set, the hook publishes where the dungeon leader and the stairs are (tiles), for the D-pad to steer by.
extern std::atomic<bool> track_stairs;
// Cheats (Page Down / Page Up / End, input script `stairs` / `levelup N` / `skipfloors`): while a dungeon waits for the
// leader's action, the leader is warped onto the stairs (with the stairs prompt) / every team member gains this many levels /
// the game goes to the dungeon's last floor (on the last floor: finishes it). Consumed by eos_leader_cheats.
extern std::atomic<bool> request_stairs;
extern std::atomic<int> request_levels;
extern std::atomic<bool> request_skip;
extern std::atomic<bool> request_faint;  // testing (input script `faint`): the leader faints
// Move keys (actions use_move_1..4, script step `move N`): the leader uses move slot N-1 at its next turn (speed_hooks.cpp).
extern std::atomic<int> request_move;
// The guest frame (FRAMES_SINCE_LAUNCH) on which L was last seen held while the leader waited for input (eos_move_combo): the
// frontend shows the moves that L + a button uses above the leader meanwhile.
extern std::atomic<uint32_t> l_held_frame;
// What a cheat could not do or did, for a toast (the frontend resets it): 1 boss fight (no skip), 2 to the last floor,
// 3 dungeon finished, 4 the warp onto the stairs failed.
extern std::atomic<int> cheat_note;
// Achievements (main.cpp achievements_tick): counts the Wonder Mail S passwords the game accepted (eos_wonder_mail, an `after`
// hook on WonderMailPasswordToMission). Testing: test_wonder_mail makes the next ground frame convert a mission to a password
// and back with the game's own functions (eos_ground_repeat), as entering that password would.
extern std::atomic<int> wonder_mail_uses;
extern std::atomic<int> test_wonder_mail;  // 1 the prompt, 2 a password (speed_hooks.cpp test_wonder_mail)
// The Wonder Mail S password prompt (string 286) was fetched: the frontend asks the player first (eos_custom_string counts it).
extern std::atomic<int> wonder_mail_prompts;
// The player's answer: 2 = use Wonder Mail S (achievements off for the save); anything else = keep achievements, so a typed
// password is refused (eos_wonder_mail makes the conversion fail; the game says the password is wrong). Counted refusals:
extern std::atomic<int> wonder_mail_choice;
extern std::atomic<int> wonder_mail_refused;
extern std::atomic<int> leader_x, leader_y, stairs_x, stairs_y;
// Dungeon HUD (eos_dungeon_hud): with native_dungeon_hud set (by the frontend, when its team panel is on) the game's own line at the
// top of the dungeon screen is not drawn; the hook publishes the floor it would show instead (0: none, e.g. a boss fight; up: "3F",
// else "B3F") and counts its calls (the game stops calling it while its HUD is hidden).
extern std::atomic<bool> native_dungeon_hud;
extern std::atomic<int> hud_floor;
extern std::atomic<bool> hud_floor_up;
extern std::atomic<int> hud_warning; // current guest window warning: 0 = normal, 1 = red (low HP), 3 = orange (empty belly)
// Passive darkness-form counters for EOS_EFFECT_CENSUS: room bands, corridor circle.
extern std::atomic<uint32_t> darkness_draws[2];
extern std::atomic<uint32_t> hud_calls;
// Dungeon map (eos_minimap_entry): the game's map is engine A background 1, 8bpp tiles; the hook keeps each tilemap entry the game
// writes on that screen here ([row][column], 32 x 32; the map is columns 1-28, rows 1-16, entry 0x1140 + n = character 0x140 + n,
// 0x1000 = blank) and counts the writes. With native_minimap set (the frontend draws the map itself) the layer only gets blanks.
extern std::atomic<bool> native_minimap;
extern uint16_t minimap_cells[32][32];
extern std::atomic<uint32_t> minimap_writes;
// The same cells without the blank writes (the game clears its map while a menu is open), reset on each new floor: what the map
// showed last, for the frontend's map under menus (written by the hook, so a replay rebuilds it).
extern uint16_t minimap_kept[32][32];
// Each kept cell's 8x8 character (8bpp palette indices), copied from VRAM when the game blanked the cell: menus reuse the map
// layer's characters for their text, so the kept map is drawn from these, never from VRAM.
extern uint8_t minimap_kept_px[32][32][64];
// The map's leader icon (eos_leader_icon, every frame the map shows it): the leader's map cell (x, y; 4 DS pixels each, the icon's
// top left is at map pixel 4x, 4y) and a count of the calls. With native_minimap set the game's own icon sprite is not drawn.
extern std::atomic<int> leader_icon_x, leader_icon_y;
extern std::atomic<bool> leader_icon_visible;
extern std::atomic<uint32_t> leader_icon_calls;
// The most extra pixels the 512-pixel ground tilemap can hold on each side.
constexpr int kMaxWideExtra = 96;
// The most the dungeon floor's 64-column ring buffer can show on each side (the window plus the column drawn next must fit in it).
constexpr int kMaxDungeonExtra = 112;
// The most any picture is wider on each side (32:9; window_extra's limit): native floors drawn from the whole map can fill it.
constexpr int kMaxNativeExtra = 216;
// The most a sprite can reach into each side: OAM's 9-bit x has to hold -64 - this to 256 + this.
constexpr int kMaxWideObj = 96;
// Set by the hook when it moves a ground camera (testing).
extern int camera_hook_calls;
// Ground map layers updated (mode-1 map_render calls), counted whether or not the picture is wide: where a ground map is running.
extern int map_layer_calls;
enum class AnalogMovement { Off, SinglePlayer, Multiplayer };
extern AnalogMovement analog_movement;

// The left stick as the frontend last read it, x to the right and y down, its length how far it is pushed past the
// deadzone (0 to 1); zero when it is not.
struct Stick {
    float x = 0, y = 0;
};
extern Stick stick;

// Menu sounds: asks the game to play its sound effect `id` (its own number for it, as the game's menus pass it). The
// effect starts at the game's next sound update, on the game's own thread; it is dropped if the game doesn't get there
// within a third of a second. Safe to call from any thread.
void queue_sound(uint16_t id);

// Logs the id of every sound effect the game starts (to stderr), to learn the numbers (--log-sounds).
extern bool log_sounds;

// The cutscene the game is playing (its movie object, movie/movie%03d.mods): which one (the number in the file name) and the
// number of the frame the game has decoded last (0 is the first). The picture on the DS's screen is that frame. Safe to
// call from any thread; `playing` is false between movies.
struct MovieState {
    bool playing = false;
    int id = 0;
    int frame = 0;
};
MovieState movie();

// Logs each frame of a cutscene the game decodes (to stderr), to learn the numbers (--log-movies).
extern bool log_movies;
// Debugging: every cutscene the game opens is this movie instead (0: as the game asks).
extern int force_movie;

// Picks the release the hooks' addresses are for: "CFIE" (USA, the default) or "CFIP" (Europe). False for any other
// code. Call it before the game starts.
bool select_release(const std::string& game_code);

// The hooks of game/config/<release>/hooks.txt by name, for the game module (null for a name that is not one).
void* find_hook(const char* name);

}  // namespace cfie
