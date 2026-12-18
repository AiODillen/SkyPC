// Player settings: what the settings menu edits, saved as `key = value` lines in settings.ini next to the save.
#pragma once

#include <algorithm>
#include <filesystem>
#include <string>

#include "cfie_game.hpp"
#include "input.hpp"
#include "ntr/runtime.hpp"
#include "video.hpp"

// melonDS's compute-shader renderer is switched off for now: widescreen, interpolation, Stable textures and texture
// smoothing are built on the OpenGL renderer, and none of them is done for compute. The code stays; set this to true to
// bring it back (a stored or requested "compute" becomes OpenGL while it is false).
inline constexpr bool kComputeRenderer = false;

// The picture's aspect ratio (OpenGL renderer). The DS's 256 x 192 picture grows by "extra" pixels on each side. Auto
// follows the window: whatever its shape, the picture is as wide as fits (in whole 8-pixel tiles).
// Native game-UI presentation. Off: original DS graphics/input only. Shadow: native panels are drawn next to the original
// (comparison, diagnostics). Supported: native replaces the original for verified window classes.
enum class NativeUiMode { Off, Shadow, Supported };
enum class GameFont { Pixel, Smooth };
// The look of the native menus, answer boxes and talk box (body class ms-<name>, native_ui.rcss). Rim is the default.
enum class MenuStyle { Classic, Soft, Cards, Rim, Glass };  // the native game windows' and HUD's letters: pixel font (Jersey 10) or smooth (Alegreya Sans)
enum class NativeWorldMode { Off, Shadow, Supported };
// Debugging (F1 > Debug): each native replacement can be switched back to the original on its own, live. All on (the default)
// leaves the decision to the settings above them (native_ui, native_world, team_overlay); a part that is off draws the original.
struct NativeParts {
    // Native game windows (interface.native_ui = supported)
    bool menus = true, rich_menus = true, advanced = true, collection = true, bag = true, moves = true;
    bool dialogue = true, portrait = true, textboxes = true, alert = true, sub_screen = true;
    // Native dungeon HUD (display.team_overlay)
    bool hud_cards = true, hud_map = true;
    // Native world (graphics.native_world = supported)
    bool floors = true, sprites = true;
    // Scene layouts (single layout): the table's shown screen and the other screen's windows over it (scene_layout.hpp)
    bool scene_layouts = true;
    // Custom menu layout (menu_layout.hpp): open menus spread in columns over the whole window; off: the game's places
    bool menu_columns = true;
    bool operator==(const NativeParts&) const = default;
};
enum class Aspect { Original, W16x9, W16x10, W21x9, W32x9, Auto };
inline int aspect_extra(Aspect a) {
    constexpr int kExtra[] = {0, 43, 26, 100, 214, 0};  // (192 * ratio - 256) / 2: 16:9, 16:10, 64:27, 32:9
    return kExtra[int(a)];
}
// The extra width for a window of this size in pixels: (192 * w / h - 256) / 2 rounded down to a multiple of 8, at most 32:9.
inline int window_extra(int w, int h) {
    if (w <= 0 || h <= 0) return 0;
    const double extra = (192.0 * w / h - 256.0) / 2.0;
    return extra < 8 ? 0 : std::min(216, int(extra / 8) * 8);
}

// How frames are timed with 3D at the display's refresh rate: shown in step with the display (vsync), or presented on a
// timer of the frontend's own, at once, for a variable refresh rate display (G-Sync, FreeSync).
enum class Pacing { Vsync, Variable };

// The language the game plays in: the DS firmware's language setting, which the game reads at start. The USA release
// has English, French and Spanish; the European adds German (a language a release lacks plays in English).
enum class NetJoinPolicy { Friends, Anyone, Ask };  // net.join_policy: who may ask to join the player's room
enum class GameLanguage { English, French, German, Spanish };

// Explorers of Sky draws the playable view (ground map, dungeon, menus) on the bottom screen; the top screen carries
// information (help text, dialogue, minimap-less status). Default: bottom screen main, no inset.
inline video::LayoutSettings default_layout() {
    video::LayoutSettings l;
    l.swap = true;
    l.second_screen = false;  // one screen at all times (GOALS.md)
    return l;
}

struct Settings {
    // Display
    video::LayoutSettings layout = default_layout();
    bool fullscreen = false;
    int window_width = 1280;   // window coordinates (SDL scales these on high-DPI displays)
    int window_height = 720;
    Aspect aspect = Aspect::Auto;  // a wider picture (OpenGL renderer)
    bool fit_maps = true;  // ground: the camera stays inside every map and a narrow map cuts the wide view to its width (no black past its ends)
    bool team_overlay = true;  // dungeons: the team list is drawn by the port over the single screen (see team_overlay.hpp)
    int team_size = 100;       // native cards and floor text, percent (50-200); constrained by the left column
    int minimap_size = 100;    // native minimap, percent (50-200); constrained by the left column
    // Where the player put the team cards / the map with its floor tab (Arrange dungeon HUD): thousandths of the free room across
    // and down (0 = left/top edge, 1000 = right/bottom edge), {-1, -1} = the automatic left column (overlay::Input cards_at/map_at).
    int hud_cards_at[2] = {-1, -1};
    int hud_map_at[2] = {-1, -1};
    // Native rendering is the game (user, 2026-11-07): windows and world on by default; Off/Shadow (vanilla) are for debugging,
    // switched in F1 > Debug only.
    NativeUiMode native_ui = NativeUiMode::Supported;
    NativeWorldMode native_world = NativeWorldMode::Supported;
    NativeParts native_parts;    // debugging: per-part native/original switches (F1 > Debug)
    bool show_original = false;  // debugging: everything original, whatever the native settings (F1 > Debug, "Show original" key)
    video::LayoutSettings single_layout = default_layout();  // not saved: the single-screen layout the DS view returns to
    bool controls_overlay = false;  // a panel at the top right with the DS buttons, their keys, and which ones the game sees held (testing)
    bool hud_edges = false;   // wider than 4:3: the HUD at the edges of the picture rather than the middle
    int hud_scale = 100;      // the HUD's size in percent (50-200)
    // Graphics
    ntr::Renderer renderer = ntr::Renderer::OpenGL;
    int scale = 0;  // internal resolution multiplier, 0 = match the window
    video::Filter filter = video::Filter::Linear;
    bool better_polygons = false;
    bool hires_coordinates = true;
    ntr::TextureSmoothing texture_smoothing = ntr::TextureSmoothing::Off;  // blend the game's textures (OpenGL renderer)
    int sprite_smoothing = 0;  // native sprites (supported native world): 0 off, 1 sharp, 2 pixel-art (see native_sprites_pass.hpp)
    bool stable_textures = false;  // cut quads with warping texture coordinates into a grid (see ntr::VideoSettings)
    bool interpolate = true;    // 3D at 60 fps (frame interpolation)
    bool display_rate = false;  // with interpolate: 3D at the display's refresh rate (OpenGL/compute renderers)
    Pacing pacing = Pacing::Vsync;  // with display_rate
    int rate_cap = 0;           // with Pacing::Variable: frames per second to present (0 = the display's refresh rate)
    // Audio
    int volume = 100;  // percent
    bool menu_sounds = true;  // the game's own sounds for the menus
    // Interface
    int ui_scale = 0;           // the menus' size in percent (50-200), 0 = the display's
    GameFont game_font = GameFont::Pixel;  // letters of the native game windows and HUD (clearer text: Smooth)
    MenuStyle menu_style = MenuStyle::Rim;  // look of the native menus and talk box
    bool item_info = true;      // a details panel beside the bag / shop list (item_info.hpp): description, prices, a TM's move
    bool achievement_toasts = true;  // a toast when an achievement unlocks (achievements.hpp; RecompLauncher shows its own)
    bool turn_indicator = true;  // co-op dungeons with 2+ players: a pill at the top says who is at turn (coop_turn.hpp; picture only)
    int talk_size = 100;        // the native talk box's size in percent (100-150; its text is re-wrapped to it)
    bool skip_prelaunch = false;  // start straight into the game when it is set up
    bool check_updates = true;    // look for a newer release on GitHub at start (see update_check.hpp)
    bool preset_chosen = false;   // the Welcome window has been answered (it shows on the first run)
    bool greeting_shown = false;  // the first-start greeting (thanks, how to report bugs) has been closed
    bool suppress_preset = false;  // not saved: a test run offers no Welcome window (and leaves preset_chosen alone)
    // Game
    GameLanguage language = GameLanguage::English;
    bool skip_logos = true;
    bool fast_loading = true;  // cartridge reads without the card's delays
    bool fast_saving = true;   // save reads and writes at once instead of at the DS's pace
    int cpu_speed = 4;         // ARM9 clock: 1, 2 or 4 times the DS's
    int speedup = 4;           // the "Speed-up" key: 2, 3, 4 or 8 times the DS's frame rate, 0 = as fast as possible
    int dungeon_speed = 1;     // dungeons: walking, pauses, animations, battle log 1-4 times as fast (speed_hooks.cpp)
    bool skip_intro = true;    // the opening movie before the title: Start is pressed for the player (live play only)
    bool move_stats = false;  // move descriptions: the exact accuracy / power after the stars (emulation setting)
    bool skip_seen_scenes = false;  // cutscenes (acting scenes) already seen run as fast as possible, dialogue advanced (live play only)
    bool no_tips = false;      // DisableTips: no tutorial tip boxes in dungeons
    bool weather_no_stop = false;  // NoWeatherStop: weather damage messages do not stop a running player
    bool short_camera_pauses = false;  // ReduceJumpcutPauseTime: 12 frames instead of 60 before the camera moves to another Pokemon
    bool fast_chimecho = false;  // FastChimecho: the Assembly's add/remove/leader actions go straight back to the list
    bool team_control = false;  // CompleteTeamControl: Start on the leader's turn switches to playing every team member's turn
    int exp_share = 0;          // AddExperienceShare: percent of the team's experience other recruits get (0, 25, 50, 100)
    bool push_allies = false;   // PushAllies: walking into an ally pushes it, B + direction swaps
    int coop_scaling = 35;      // co-op: % more enemy HP and enemies per player beyond two (0 off)
    int coop_players = 2;       // co-op: how many players (2-4), team slots 0 on
    bool coop = false;          // co-op: a second player plays the partner in dungeons (docs/COOP.md; turns as team control)
    bool move_combo = false;    // L + A/B/X/Y: the dungeon leader uses move 1-4 (replaces the game's L+A set move, L+B message log)
    bool partner_traps = false;   // PartnersTriggerHiddenTraps
    bool pitfall_tweak = false;   // PitfallTrapTweak: going up, a pitfall drops you a floor
    bool no_one_room_mh = false;  // DisarmOneRoomMonsterHouses
    int starter = 0;              // the hero's species (male form id) instead of the personality quiz result; 0 = the quiz
    bool same_type_partner = false;  // SameTypePartner
    bool appraise_all = false;    // AppraiseAll: Xatu's appraisal opens every box in the bag at once
    int text_speed = 1;        // characters shown per step 1-4 times the game's, 5 = whole pages at once
    // Online (online.hpp). Off, and with no server, until the player says otherwise.
    bool online_enabled = false;
    std::string online_server;  // https://...
    bool online_share_team = false;  // others may meet your dungeon team
    bool online_invasions = false;   // another player's team may appear on a floor
    int online_invasion_rate = 1;    // 0 rare, 1 normal, 2 often
    bool online_bounties = false;    // other players' teams can turn up as wanted outlaws
    // Online play through the SkyPC server (skyonline/service.hpp; the new account/finder/relay client, separate from `online_*`
    // above). Off, and with no server, until the player says otherwise.
    bool net_enabled = false;
    std::string net_server;    // https://host[:port] (http only to this machine); empty: none
    std::string net_audience;  // the server's host name for signatures; empty: taken from net_server (net_audience_of)
    std::string net_relay;     // "host:port" of the UDP relay; empty: none
    NetJoinPolicy net_join_policy = NetJoinPolicy::Friends;  // who may even ask to join: friends only, anyone, or ask each time
    bool net_auto_accept = false;     // answer every join request with "yes" (the join_policy decides who may ask)
    bool net_appear_offline = false;  // presence is sent hidden: friends see the player as offline
    // Co-op over the network (netplay.hpp): the start screen's Co-op window.
    std::string coop_join;   // the address last joined
    bool coop_seamless = true;  // the Co-op window's mode: everyone in their own game, or one story together
    bool coop_hide_partner = true;  // town: while other players walk beside you, your partner is not drawn (docs/COOP.md "Town")
    // Controls
    input::Bindings controls = input::Bindings::defaults();
};

// Reads the settings that are present in `path` into `s` (unknown keys and bad values are ignored).
// Returns false if the file does not exist.
bool load_settings(const std::filesystem::path& path, Settings& s);
bool save_settings(const std::filesystem::path& path, const Settings& s);
// Sets one setting by its settings.ini key and value ("display.aspect", "21:9"). False if either is not valid.
bool set_setting(Settings& s, const std::string& key, const std::string& value);

// net.server as the settings accept it: empty, or "https://host[:port]" (no user name, path, query or blanks; at most 200
// characters); "http://" only to this machine (127.0.0.1, localhost, [::1]).
bool valid_net_server(const std::string& url);
// The host name the server signs for: net_audience if set, else the host of net_server (lower case, no port; "" when neither
// gives one). The audience a client uses is whatever the server operator publishes with the build; this is its default.
std::string net_audience_of(const Settings& s);

// What is in effect: the native settings unless "show original" is on (then everything is the game's own rendering).
inline NativeUiMode native_ui_mode(const Settings& s) { return s.show_original ? NativeUiMode::Off : s.native_ui; }
inline NativeWorldMode native_world_mode(const Settings& s) { return s.show_original ? NativeWorldMode::Off : s.native_world; }
inline bool native_hud_cards(const Settings& s) { return !s.show_original && s.team_overlay && s.native_parts.hud_cards; }
inline bool native_hud_map(const Settings& s) { return !s.show_original && s.team_overlay && s.native_parts.hud_map; }

// The view hotkey (F10) and F1 > Debug: the DS's two 4:3 screens side by side (top left), or one wide screen at 16:9 or 21:9.
enum class View { Ds, Wide16x9, Wide21x9, Other };
inline View view_mode(const Settings& s) {
    if (s.layout.layout == video::Layout::SideBySide && s.aspect == Aspect::Original) return View::Ds;
    if (s.layout.layout == video::Layout::Single && s.aspect == Aspect::W16x9) return View::Wide16x9;
    if (s.layout.layout == video::Layout::Single && s.aspect == Aspect::W21x9) return View::Wide21x9;
    return View::Other;
}
inline void set_view_mode(Settings& s, View v) {
    if (v == View::Other || v == view_mode(s)) return;
    if (s.layout.layout == video::Layout::Single) s.single_layout = s.layout;  // (what to come back to)
    if (v == View::Ds) {
        s.layout.layout = video::Layout::SideBySide;
        s.layout.swap = false;  // (the top screen on the left, as on the console)
        s.aspect = Aspect::Original;
    } else {
        s.layout = s.single_layout;
        s.layout.layout = video::Layout::Single;
        s.aspect = v == View::Wide16x9 ? Aspect::W16x9 : Aspect::W21x9;
    }
}
// --follow-input (the DS comparison window, ds_compare.hpp): whatever the session's settings say, both 4:3 screens side by
// side, drawn by the game itself, 3D at the DS's 30 fps, in a window (the other window paces it).
inline void follower_view(Settings& s) {
    set_view_mode(s, View::Ds);
    s.show_original = true;
    s.interpolate = s.display_rate = false;
    s.fullscreen = false;
    s.controls_overlay = false;
}
// DS -> 16:9 -> 21:9 -> DS (any other view goes to DS first).
inline View next_view(View v) { return v == View::Ds ? View::Wide16x9 : v == View::Wide16x9 ? View::Wide21x9 : View::Ds; }
inline const char* view_label(View v) {
    return v == View::Ds ? "DS screens side by side" : v == View::Wide16x9 ? "16:9 single screen"
         : v == View::Wide21x9 ? "21:9 single screen" : "Custom";
}

// The Welcome presets are still to be answered (and this run is not a test run).
inline bool preset_pending(const Settings& s) { return !s.preset_chosen && !s.suppress_preset; }
// The first-start greeting is still to be shown (also to players who answered the presets before it existed).
inline bool greeting_pending(const Settings& s) { return !s.greeting_shown && !s.suppress_preset; }
