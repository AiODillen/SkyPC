#include "settings.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

// Each setting is a key with a getter and a setter, so loading and saving share one list.
struct Field {
    const char* key;
    std::string (*get)(const Settings&);
    bool (*set)(Settings&, const std::string&);
};

std::string str(bool b) { return b ? "true" : "false"; }

bool parse_bool(const std::string& v, bool& out) {
    if (v == "true" || v == "1" || v == "yes") out = true;
    else if (v == "false" || v == "0" || v == "no") out = false;
    else return false;
    return true;
}

bool parse_int(const std::string& v, int lo, int hi, int& out) {
    try {
        size_t used = 0;
        const int n = std::stoi(v, &used);
        if (used != v.size()) return false;
        out = std::clamp(n, lo, hi);
        return true;
    } catch (...) {
        return false;
    }
}

// A HUD panel's place (F1 > Settings > Interface > Arrange dungeon HUD): "auto" or "x,y" in thousandths of the free room.
std::string str_at(const int (&at)[2]) { return at[0] < 0 ? "auto" : std::to_string(at[0]) + "," + std::to_string(at[1]); }
bool parse_at(const std::string& v, int (&out)[2]) {
    if (v == "auto") return out[0] = out[1] = -1, true;
    const size_t comma = v.find(',');
    int x = 0, y = 0;
    if (comma == std::string::npos || !parse_int(v.substr(0, comma), 0, 1000, x) || !parse_int(v.substr(comma + 1), 0, 1000, y)) return false;
    return out[0] = x, out[1] = y, true;
}

// Enum <-> name tables.
template <typename E, size_t N>
bool parse_enum(const std::string& v, const char* const (&names)[N], E& out) {
    for (size_t i = 0; i < N; i++)
        if (v == names[i]) {
            out = E(i);
            return true;
        }
    return false;
}

const char* const kLayouts[] = {"single", "main-side", "stacked", "side", "windows"};
const char* const kAspects[] = {"4:3", "16:9", "16:10", "21:9", "32:9", "auto"};
const char* const kNativeUiModes[] = {"off", "shadow", "supported"};
const char* const kNativeWorldModes[] = {"off", "shadow", "supported"};
const char* const kGameFonts[] = {"pixel", "smooth"};
const char* const kMenuStyles[] = {"classic", "soft", "cards", "rim", "glass"};
const char* const kPacings[] = {"vsync", "variable"};
const char* const kAligns[] = {"top", "middle", "bottom"};
const char* const kRenderers[] = {"software", "opengl", "compute"};
const char* const kFilters[] = {"nearest", "linear", "sharp"};
const char* const kTextureSmoothings[] = {"off", "smooth", "sharp"};
const char* const kSpriteSmoothings[] = {"off", "sharp", "pixel-art"};
const char* const kLanguages[] = {"english", "french", "german", "spanish"};
const char* const kAnalogMovements[] = {"off", "single-player", "multiplayer"};

#define BOOL_FIELD(key, member)                                                   \
    Field {                                                                       \
        key, [](const Settings& s) { return str(s.member); },                    \
            [](Settings& s, const std::string& v) { return parse_bool(v, s.member); } \
    }
#define ENUM_FIELD(key, member, names)                                                \
    Field {                                                                           \
        key, [](const Settings& s) { return std::string(names[int(s.member)]); },     \
            [](Settings& s, const std::string& v) { return parse_enum(v, names, s.member); } \
    }

const Field kFields[] = {
    ENUM_FIELD("display.layout", layout.layout, kLayouts),
    BOOL_FIELD("display.swap_screens", layout.swap),
    BOOL_FIELD("display.second_screen", layout.second_screen),
    BOOL_FIELD("display.auto_main_screen", layout.auto_main),
    BOOL_FIELD("display.dungeon_inset", layout.dungeon_inset),
    BOOL_FIELD("display.inset_in_margin", layout.pip_in_margin),
    BOOL_FIELD("display.fill_bars", layout.fill_bars),
    Field{"display.pip_size", [](const Settings& s) { return std::to_string(int(s.layout.pip_size * 100 + 0.5f)); },
          [](Settings& s, const std::string& v) {
              int n;
              if (!parse_int(v, 10, 50, n)) return false;
              s.layout.pip_size = n / 100.0f;
              return true;
          }},
    ENUM_FIELD("display.side_align", layout.side_align, kAligns),
    BOOL_FIELD("display.fullscreen", fullscreen),
    Field{"display.window_width", [](const Settings& s) { return std::to_string(s.window_width); },
          [](Settings& s, const std::string& v) { return parse_int(v, 400, 16384, s.window_width); }},
    Field{"display.window_height", [](const Settings& s) { return std::to_string(s.window_height); },
          [](Settings& s, const std::string& v) { return parse_int(v, 300, 16384, s.window_height); }},
    ENUM_FIELD("display.aspect", aspect, kAspects),
    BOOL_FIELD("display.fit_maps", fit_maps),
    BOOL_FIELD("display.team_overlay", team_overlay),
    Field{"display.team_size", [](const Settings& s) { return std::to_string(s.team_size); },
          [](Settings& s, const std::string& v) { return parse_int(v, 50, 200, s.team_size); }},
    Field{"display.minimap_size", [](const Settings& s) { return std::to_string(s.minimap_size); },
          [](Settings& s, const std::string& v) { return parse_int(v, 50, 200, s.minimap_size); }},
    Field{"display.hud_cards_at", [](const Settings& s) { return str_at(s.hud_cards_at); },
          [](Settings& s, const std::string& v) { return parse_at(v, s.hud_cards_at); }},
    Field{"display.hud_map_at", [](const Settings& s) { return str_at(s.hud_map_at); },
          [](Settings& s, const std::string& v) { return parse_at(v, s.hud_map_at); }},
    BOOL_FIELD("display.controls_overlay", controls_overlay),
    ENUM_FIELD("interface.native_ui", native_ui, kNativeUiModes),
    ENUM_FIELD("graphics.native_world", native_world, kNativeWorldModes),
    BOOL_FIELD("debug.show_original", show_original),
    BOOL_FIELD("debug.native.menus", native_parts.menus),
    BOOL_FIELD("debug.native.rich_menus", native_parts.rich_menus),
    BOOL_FIELD("debug.native.advanced_menus", native_parts.advanced),
    BOOL_FIELD("debug.native.collection", native_parts.collection),
    BOOL_FIELD("debug.native.bag", native_parts.bag),
    BOOL_FIELD("debug.native.moves", native_parts.moves),
    BOOL_FIELD("debug.native.dialogue", native_parts.dialogue),
    BOOL_FIELD("debug.native.portrait", native_parts.portrait),
    BOOL_FIELD("debug.native.textboxes", native_parts.textboxes),
    BOOL_FIELD("debug.native.alert", native_parts.alert),
    BOOL_FIELD("debug.native.sub_screen", native_parts.sub_screen),
    BOOL_FIELD("debug.native.hud_cards", native_parts.hud_cards),
    BOOL_FIELD("debug.native.hud_map", native_parts.hud_map),
    BOOL_FIELD("debug.native.floors", native_parts.floors),
    BOOL_FIELD("debug.native.sprites", native_parts.sprites),
    BOOL_FIELD("debug.native.scene_layouts", native_parts.scene_layouts),
    BOOL_FIELD("debug.native.menu_columns", native_parts.menu_columns),
    BOOL_FIELD("display.hud_edges", hud_edges),
    Field{"display.hud_size", [](const Settings& s) { return std::to_string(s.hud_scale); },
          [](Settings& s, const std::string& v) { return parse_int(v, 50, 200, s.hud_scale); }},
    Field{"graphics.renderer", [](const Settings& s) { return std::string(kRenderers[int(s.renderer)]); },
          [](Settings& s, const std::string& v) {
              if (!parse_enum(v, kRenderers, s.renderer)) return false;
              if (!kComputeRenderer && s.renderer == ntr::Renderer::Compute) s.renderer = ntr::Renderer::OpenGL;
              return true;
          }},
    Field{"graphics.scale", [](const Settings& s) { return s.scale ? std::to_string(s.scale) : std::string("auto"); },
          [](Settings& s, const std::string& v) {
              if (v == "auto") {
                  s.scale = 0;
                  return true;
              }
              return parse_int(v, 1, 16, s.scale);
          }},
    ENUM_FIELD("graphics.filter", filter, kFilters),
    BOOL_FIELD("graphics.better_polygons", better_polygons),
    BOOL_FIELD("graphics.hires_coordinates", hires_coordinates),
    BOOL_FIELD("graphics.stable_textures", stable_textures),
    ENUM_FIELD("graphics.sprite_smoothing", sprite_smoothing, kSpriteSmoothings),
    ENUM_FIELD("graphics.texture_smoothing", texture_smoothing, kTextureSmoothings),
    BOOL_FIELD("graphics.interpolate", interpolate),
    BOOL_FIELD("graphics.display_rate", display_rate),
    ENUM_FIELD("graphics.pacing", pacing, kPacings),
    Field{"graphics.rate_cap", [](const Settings& s) { return std::to_string(s.rate_cap); },
          [](Settings& s, const std::string& v) {
              if (!parse_int(v, 0, 1000, s.rate_cap)) return false;
              if (s.rate_cap != 0) s.rate_cap = std::max(s.rate_cap, 30);
              return true;
          }},
    Field{"audio.volume", [](const Settings& s) { return std::to_string(s.volume); },
          [](Settings& s, const std::string& v) { return parse_int(v, 0, 100, s.volume); }},
    BOOL_FIELD("audio.menu_sounds", menu_sounds),
    Field{"interface.ui_scale", [](const Settings& s) { return std::to_string(s.ui_scale); },
          [](Settings& s, const std::string& v) {
              int n;
              if (!parse_int(v, 0, 200, n) || (n != 0 && n < 50)) return false;
              s.ui_scale = n;
              return true;
          }},
    ENUM_FIELD("interface.game_font", game_font, kGameFonts),
    ENUM_FIELD("interface.menu_style", menu_style, kMenuStyles),
    BOOL_FIELD("interface.item_info", item_info),
    BOOL_FIELD("interface.achievement_toasts", achievement_toasts),
    Field{"interface.talk_size", [](const Settings& s) { return std::to_string(s.talk_size); },
          [](Settings& s, const std::string& v) { return parse_int(v, 100, 150, s.talk_size); }},
    BOOL_FIELD("interface.skip_prelaunch", skip_prelaunch),
    BOOL_FIELD("interface.check_updates", check_updates),
    BOOL_FIELD("interface.preset_chosen", preset_chosen),
    BOOL_FIELD("interface.greeting_shown", greeting_shown),
    ENUM_FIELD("game.language", language, kLanguages),
    BOOL_FIELD("game.skip_logos", skip_logos),
    BOOL_FIELD("game.fast_loading", fast_loading),
    BOOL_FIELD("game.fast_saving", fast_saving),
    BOOL_FIELD("game.skip_intro", skip_intro),
    BOOL_FIELD("game.skip_seen_scenes", skip_seen_scenes),
    BOOL_FIELD("game.no_tips", no_tips),
    BOOL_FIELD("game.weather_no_stop", weather_no_stop),
    BOOL_FIELD("game.short_camera_pauses", short_camera_pauses),
    BOOL_FIELD("game.fast_chimecho", fast_chimecho),
    BOOL_FIELD("game.team_control", team_control),
    BOOL_FIELD("game.push_allies", push_allies),
    BOOL_FIELD("game.move_combo", move_combo),
    BOOL_FIELD("game.coop", coop),
    BOOL_FIELD("game.partner_traps", partner_traps),
    BOOL_FIELD("game.pitfall_tweak", pitfall_tweak),
    BOOL_FIELD("game.no_one_room_mh", no_one_room_mh),
    BOOL_FIELD("game.same_type_partner", same_type_partner),
    BOOL_FIELD("game.appraise_all", appraise_all),
    BOOL_FIELD("game.move_stats", move_stats),
    Field{"game.starter", [](const Settings& s) { return std::to_string(s.starter); },
          [](Settings& s, const std::string& v) { return parse_int(v, 0, 599, s.starter); }},
    Field{"game.exp_share", [](const Settings& s) { return std::to_string(s.exp_share); },
          [](Settings& s, const std::string& v) { return parse_int(v, 0, 100, s.exp_share); }},
    Field{"game.coop_players", [](const Settings& s) { return std::to_string(s.coop_players); },
          [](Settings& s, const std::string& v) { return parse_int(v, 2, 4, s.coop_players); }},
    Field{"game.coop_scaling", [](const Settings& s) { return std::to_string(s.coop_scaling); },
          [](Settings& s, const std::string& v) { return parse_int(v, 0, 100, s.coop_scaling); }},
    Field{"game.dungeon_speed", [](const Settings& s) { return std::to_string(s.dungeon_speed); },
          [](Settings& s, const std::string& v) { return parse_int(v, 1, 4, s.dungeon_speed); }},
    Field{"game.text_speed", [](const Settings& s) { return s.text_speed >= 5 ? std::string("instant") : std::to_string(s.text_speed); },
          [](Settings& s, const std::string& v) {
              if (v == "instant") {
                  s.text_speed = 5;
                  return true;
              }
              return parse_int(v, 1, 4, s.text_speed);
          }},
    Field{"game.cpu_speed", [](const Settings& s) { return std::to_string(s.cpu_speed); },
          [](Settings& s, const std::string& v) {
              int n;
              if (!parse_int(v, 1, 4, n) || n == 3) return false;
              s.cpu_speed = n;
              return true;
          }},
    Field{"game.speedup", [](const Settings& s) { return std::to_string(s.speedup); },
          [](Settings& s, const std::string& v) {
              int n;
              if (!parse_int(v, 0, 8, n) || n == 1 || n == 5 || n == 6 || n == 7) return false;
              s.speedup = n;
              return true;
          }},
    BOOL_FIELD("online.enabled", online_enabled),
    BOOL_FIELD("online.share_team", online_share_team),
    BOOL_FIELD("online.invasions", online_invasions),
    BOOL_FIELD("online.bounties", online_bounties),
    Field{"online.invasion_rate", [](const Settings& s) { return std::to_string(s.online_invasion_rate); },
          [](Settings& s, const std::string& v) { return parse_int(v, 0, 2, s.online_invasion_rate); }},
    Field{"online.server", [](const Settings& s) { return s.online_server; },
          [](Settings& s, const std::string& v) {
              if (v.size() > 200 || v.find_first_of(" \t\r\n") != std::string::npos) return false;
              s.online_server = v;
              return true;
          }},
    Field{"coop.relay", [](const Settings& s) { return s.coop_relay; },
          [](Settings& s, const std::string& v) {
              if (v.size() > 200 || v.find_first_of(" \t\r\n") != std::string::npos) return false;
              s.coop_relay = v;
              return true;
          }},
    BOOL_FIELD("coop.seamless", coop_seamless),
    Field{"coop.join", [](const Settings& s) { return s.coop_join; },
          [](Settings& s, const std::string& v) {
              if (v.size() > 200 || v.find_first_of(" \t\r\n") != std::string::npos) return false;
              s.coop_join = v;
              return true;
          }},
    BOOL_FIELD("controls.stick_moves", controls.stick_moves),
    BOOL_FIELD("controls.pad_stylus", controls.pad_stylus),
    ENUM_FIELD("controls.analog_movement", controls.analog_movement, kAnalogMovements),
    Field{"controls.deadzone", [](const Settings& s) { return std::to_string(s.controls.deadzone); },
          [](Settings& s, const std::string& v) { return parse_int(v, 5, 90, s.controls.deadzone); }},
};

// Bindings: "controls.<action>.key = X" (or "shift+F10") and "controls.<action>.pad = east" for every action (empty =
// unbound). `key_seen` (optional) marks the actions whose key the file names.
bool set_binding(Settings& s, const std::string& key, const std::string& value, bool* key_seen = nullptr) {
    constexpr char kPrefix[] = "controls.";
    if (key.rfind(kPrefix, 0) != 0) return false;
    const size_t dot = key.rfind('.');
    const std::string action = key.substr(sizeof(kPrefix) - 1, dot - (sizeof(kPrefix) - 1)), what = key.substr(dot + 1);
    for (int i = 0; i < input::kActionCount; i++) {
        if (action != input::action_id(input::Action(i))) continue;
        if (what == "key") {
            if (key_seen) key_seen[i] = true;
            return input::binding_from_string(value, s.controls, input::Action(i));
        }
        if (what == "pad") return input::pad_from_string(value, s.controls.pad[i]);
    }
    return false;
}

std::string trim(const std::string& s) {
    const size_t b = s.find_first_not_of(" \t\r"), e = s.find_last_not_of(" \t\r");
    return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
}

}  // namespace

bool load_settings(const std::filesystem::path& path, Settings& s) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    bool key_seen[input::kActionCount] = {};
    while (std::getline(f, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
        if (key == "display.widescreen") {  // (before the aspect ratio setting)
            bool on;
            if (parse_bool(value, on) && on && s.aspect == Aspect::Original) s.aspect = Aspect::W16x9;
            continue;
        }
        for (const Field& fd : kFields)
            if (key == fd.key) fd.set(s, value);
        set_binding(s, key, value, key_seen);
    }
    // An action newer than the file (0.5.5's hotkeys: they were fixed keys before) keeps its default key only if the file
    // gave that key to nothing else, so a key the player had chosen does not suddenly do two things.
    bool any_seen = false;
    for (bool b : key_seen) any_seen |= b;
    for (int i = 0; any_seen && i < input::kActionCount; i++) {
        if (key_seen[i] || s.controls.key[i] == SDL_SCANCODE_UNKNOWN) continue;
        for (int j = 0; j < input::kActionCount; j++)
            if (j != i && key_seen[j] && s.controls.key[j] == s.controls.key[i] &&
                (s.controls.shift[j] == s.controls.shift[i] || j < input::kFirstAppAction)) {
                s.controls.key[i] = SDL_SCANCODE_UNKNOWN;
                s.controls.shift[i] = false;
                break;
            }
    }
    return true;
}

bool set_setting(Settings& s, const std::string& key, const std::string& value) {
    for (const Field& fd : kFields)
        if (key == fd.key) return fd.set(s, value);
    return set_binding(s, key, value);
}

bool save_settings(const std::filesystem::path& path, const Settings& s) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream f(path);
    if (!f) return false;
    f << "# SkyPC settings (written by the settings menu)\n";
    for (const Field& fd : kFields) f << fd.key << " = " << fd.get(s) << "\n";
    for (int i = 0; i < input::kActionCount; i++) {
        const char* id = input::action_id(input::Action(i));
        f << "controls." << id << ".key = " << input::binding_to_string(s.controls, input::Action(i)) << "\n";
        f << "controls." << id << ".pad = " << input::pad_to_string(s.controls.pad[i]) << "\n";
    }
    return bool(f);
}
