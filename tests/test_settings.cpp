// Settings: the settings.ini round trip (every key, including the interface ones and the bindings) and the binding
// swap rules of the controls window.
#include <fstream>
#include <cstdio>
#include <filesystem>
#include <string>

#include "settings.hpp"

static int failures = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (!(cond)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                                   \
        }                                                                                 \
    } while (0)

namespace {

std::filesystem::path temp_ini() {
    return std::filesystem::temp_directory_path() / "ffcc_test_settings.ini";
}

void test_eos_layout_defaults() {
    Settings d;
    CHECK(d.layout.swap);      // Explorers of Sky: gameplay is on the bottom screen
    CHECK(!d.layout.second_screen);  // single screen at all times: no inset by default
    CHECK(d.native_ui == NativeUiMode::Supported);
    CHECK(d.native_world == NativeWorldMode::Supported);
    CHECK(d.controls.pad_stylus);  // right stick = stylus cursor
    CHECK(d.layout.fill_bars);  // bars beside the main screen show a blurred copy
    CHECK(d.layout.auto_main);  // a blank screen is hidden, the other becomes main
    Settings a, b;
    a.layout.auto_main = false;
    CHECK(save_settings(temp_ini(), a));
    CHECK(load_settings(temp_ini(), b));
    CHECK(!b.layout.auto_main);
}

void test_round_trip() {
    Settings a;
    a.ui_scale = 125;
    a.native_ui = NativeUiMode::Shadow;
    a.native_world = NativeWorldMode::Shadow;
    a.window_width = 3440;
    a.window_height = 1440;
    a.texture_smoothing = ntr::TextureSmoothing::Sharp;
    a.skip_prelaunch = true;
    a.menu_sounds = false;
    a.preset_chosen = true;
    a.volume = 40;
    a.hud_scale = 150;
    a.team_size = 125;
    a.minimap_size = 75;
    a.hud_cards_at[0] = 1000, a.hud_cards_at[1] = 0;
    a.team_overlay = false;
    a.language = GameLanguage::German;
    input::assign_key(a.controls, input::Action::OpenMenu, SDL_SCANCODE_F9);
    input::assign_pad(a.controls, input::Action::OpenMenu, input::PadInput::button(SDL_GAMEPAD_BUTTON_GUIDE));
    const auto path = temp_ini();
    CHECK(save_settings(path, a));
    Settings b;
    CHECK(load_settings(path, b));
    CHECK(b.ui_scale == 125);
    CHECK(b.native_ui == NativeUiMode::Shadow);
    CHECK(b.native_world == NativeWorldMode::Shadow);
    CHECK(b.window_width == 3440);
    CHECK(b.window_height == 1440);
    CHECK(b.texture_smoothing == ntr::TextureSmoothing::Sharp);
    CHECK(b.skip_prelaunch);
    CHECK(!b.menu_sounds);
    CHECK(b.preset_chosen);
    CHECK(b.volume == 40);
    CHECK(b.hud_scale == 150);
    CHECK(b.team_size == 125 && b.minimap_size == 75 && !b.team_overlay);
    CHECK(b.hud_cards_at[0] == 1000 && b.hud_cards_at[1] == 0 && b.hud_map_at[0] == -1 && b.hud_map_at[1] == -1);
    CHECK(b.language == GameLanguage::German);
    CHECK(b.controls == a.controls);
    CHECK(b.controls.key[int(input::Action::OpenMenu)] == SDL_SCANCODE_F9);
    std::filesystem::remove(path);
}

void test_defaults_survive() {
    const Settings d;
    const auto path = temp_ini();
    CHECK(save_settings(path, d));
    Settings b;
    b.ui_scale = 90;
    b.menu_sounds = false;
    CHECK(load_settings(path, b));
    CHECK(b.ui_scale == d.ui_scale);
    CHECK(b.menu_sounds == d.menu_sounds);
    CHECK(b.controls == d.controls);
    CHECK(d.controls.key[int(input::Action::OpenMenu)] == SDL_SCANCODE_F1);
    std::filesystem::remove(path);
}

void test_alpha_defaults() {
    Settings s;
    CHECK(preset_pending(s));  // (a first run offers the presets)
    s.suppress_preset = true;  // (a test run does not, and never saves that)
    CHECK(!preset_pending(s));
    const auto path = std::filesystem::temp_directory_path() / "ffcc_test_preset.ini";
    CHECK(save_settings(path, s));
    Settings back;
    CHECK(load_settings(path, back));
    CHECK(!back.suppress_preset && !back.preset_chosen);
    std::filesystem::remove(path);
}

void test_set_setting() {
    Settings s;
    CHECK(set_setting(s, "graphics.renderer", "compute"));  // (the compute renderer is switched off: OpenGL instead)
    CHECK(s.renderer == (kComputeRenderer ? ntr::Renderer::Compute : ntr::Renderer::OpenGL));
    CHECK(set_setting(s, "interface.ui_scale", "150"));
    CHECK(s.ui_scale == 150);
    CHECK(!set_setting(s, "interface.ui_scale", "20"));  // (0 or 50-200)
    CHECK(s.ui_scale == 150);
    CHECK(set_setting(s, "interface.skip_prelaunch", "true"));
    CHECK(s.skip_prelaunch);
    CHECK(set_setting(s, "audio.menu_sounds", "false"));
    CHECK(!s.menu_sounds);
    CHECK(set_setting(s, "controls.deadzone", "100"));  // (clamped, like the other numbers)
    CHECK(s.controls.deadzone == 90);
    CHECK(set_setting(s, "graphics.texture_smoothing", "smooth"));
    CHECK(s.texture_smoothing == ntr::TextureSmoothing::Smooth);
    CHECK(!set_setting(s, "graphics.texture_smoothing", "blurry"));
    CHECK(s.texture_smoothing == ntr::TextureSmoothing::Smooth);
    CHECK(set_setting(s, "display.window_width", "1920"));
    CHECK(set_setting(s, "display.window_height", "1080"));
    CHECK(s.window_width == 1920 && s.window_height == 1080);
    CHECK(set_setting(s, "display.window_width", "399"));
    CHECK(set_setting(s, "display.window_height", "299"));
    CHECK(s.window_width == 400 && s.window_height == 300);
    CHECK(set_setting(s, "display.window_width", "16385"));
    CHECK(s.window_width == 16384);
    CHECK(!set_setting(s, "display.window_height", "invalid"));
    CHECK(s.window_height == 300);
    CHECK(!set_setting(s, "no.such_key", "1"));
    CHECK(set_setting(s, "graphics.native_world", "shadow"));
    CHECK(s.native_world == NativeWorldMode::Shadow);
    CHECK(set_setting(s, "graphics.native_world", "supported"));
    CHECK(s.native_world == NativeWorldMode::Supported);
    CHECK(set_setting(s, "display.team_size", "250"));
    CHECK(set_setting(s, "display.minimap_size", "20"));
    CHECK(s.team_size == 200 && s.minimap_size == 50);
    CHECK(!set_setting(s, "display.team_size", "invalid"));
    CHECK(s.team_size == 200);
    CHECK(set_setting(s, "display.hud_map_at", "250,1200") && s.hud_map_at[0] == 250 && s.hud_map_at[1] == 1000);
    CHECK(!set_setting(s, "display.hud_map_at", "250") && s.hud_map_at[0] == 250);
    CHECK(set_setting(s, "display.hud_map_at", "auto") && s.hud_map_at[0] == -1 && s.hud_map_at[1] == -1);
    // Online is off and has no server until the player says so.
    CHECK(!s.online_enabled && s.online_server.empty());
    CHECK(set_setting(s, "online.enabled", "true") && s.online_enabled);
    CHECK(set_setting(s, "online.server", "https://online.example.org") && s.online_server == "https://online.example.org");
    CHECK(!set_setting(s, "online.server", "https://a b") && s.online_server == "https://online.example.org");
    CHECK(!set_setting(s, "online.server", std::string(201, 'a')));
    const auto file = std::filesystem::temp_directory_path() / "skypc_test_settings_online.ini";
    CHECK(save_settings(file, s));
    Settings back;
    CHECK(load_settings(file, back) && back.online_enabled && back.online_server == s.online_server);
    CHECK(set_setting(s, "online.server", "") && s.online_server.empty());
    // Sharing the team and being invaded are separate, and both off until asked for.
    CHECK(!s.online_share_team && !s.online_invasions && s.online_invasion_rate == 1);
    CHECK(set_setting(s, "online.share_team", "true") && s.online_share_team && !s.online_invasions);
    CHECK(set_setting(s, "online.invasions", "true") && s.online_invasions);
    CHECK(set_setting(s, "online.invasion_rate", "2") && s.online_invasion_rate == 2);
    CHECK(!set_setting(s, "online.invasion_rate", "often") && s.online_invasion_rate == 2);
    CHECK(set_setting(s, "online.invasion_rate", "7") && s.online_invasion_rate == 2);
    CHECK(!s.online_bounties && set_setting(s, "online.bounties", "true") && s.online_bounties);
    CHECK(save_settings(file, s));
    Settings invaded;
    CHECK(load_settings(file, invaded) && invaded.online_share_team && invaded.online_invasions && invaded.online_invasion_rate == 2 && invaded.online_bounties);
    std::filesystem::remove(file);
}

void test_net_settings() {
    Settings s;
    // The new online client is off, with no server, until the player says so; the old online.* keys are separate.
    CHECK(!s.net_enabled && s.net_server.empty() && s.net_audience.empty() && s.net_relay.empty());
    CHECK(s.net_join_policy == NetJoinPolicy::Friends && !s.net_auto_accept && !s.net_appear_offline);
    CHECK(set_setting(s, "net.enabled", "true") && s.net_enabled && !s.online_enabled);
    CHECK(set_setting(s, "net.server", "https://online.example.org") && s.net_server == "https://online.example.org");
    CHECK(s.online_server.empty());
    // net.server: https anywhere, http only to this machine, no path, user name, blanks, junk; a bad value changes nothing
    for (const char* ok : {"", "https://a.b", "https://online.example.org:8443", "http://127.0.0.1:8080", "http://localhost", "http://[::1]:9",
                           "https://[2001:db8::1]:443"}) {
        Settings t = s;
        CHECK(set_setting(t, "net.server", ok) && t.net_server == ok);
    }
    for (const char* bad : {"http://example.org", "ftp://x", "https://", "https://a b", "https://a/x", "https://a/", "https://a?x=1", "https://u@a",
                            "https://a:", "https://a:x", "https://a:99999", "https://a:0", "example.org", "https://-a", "https://a..", "https://a\\b",
                            "http://127.0.0.1.example.org", "https://[zz]", "https://[]", "https://a\n"}) {
        Settings t = s;
        CHECK(!set_setting(t, "net.server", bad));
        CHECK(t.net_server == s.net_server);
    }
    CHECK(!set_setting(s, "net.server", "https://" + std::string(200, 'a')) && s.net_server == "https://online.example.org");
    // audience: derived from the server when empty, set when given
    CHECK(net_audience_of(s) == "online.example.org");
    s.net_server = "https://Online.Example.org:8443";
    CHECK(net_audience_of(s) == "online.example.org");
    CHECK(set_setting(s, "net.audience", "play.example.org") && net_audience_of(s) == "play.example.org");
    CHECK(!set_setting(s, "net.audience", "a b") && !set_setting(s, "net.audience", "a/b") && !set_setting(s, "net.audience", "host:1") &&
          !set_setting(s, "net.audience", ".a") && s.net_audience == "play.example.org");
    CHECK(set_setting(s, "net.audience", "Play.Example.org") && net_audience_of(s) == "Play.Example.org");  // an explicit one is kept verbatim
    CHECK(set_setting(s, "net.audience", "") && s.net_audience.empty() && net_audience_of(s) == "online.example.org");
    s.net_server = "https://[2001:db8::1]";
    CHECK(net_audience_of(s).empty());
    s.net_server.clear();
    CHECK(net_audience_of(s).empty());
    // relay: host:port
    for (const char* ok : {"", "relay.example.org:7777", "127.0.0.1:1", "[::1]:65535"}) {
        Settings t = s;
        CHECK(set_setting(t, "net.relay", ok) && t.net_relay == ok);
    }
    for (const char* bad : {"relay.example.org", "relay.example.org:", "relay.example.org:0", "relay.example.org:70000", "relay.example.org:x", ":7777", "a b:1",
                            "[::1]", "[::1]:", "[zz]:1", "a:b:1", "https://relay:1"}) {
        Settings t = s;
        CHECK(!set_setting(t, "net.relay", bad) && t.net_relay == s.net_relay);
    }
    // join policy: friends | anyone | ask
    CHECK(set_setting(s, "net.join_policy", "anyone") && s.net_join_policy == NetJoinPolicy::Anyone);
    CHECK(set_setting(s, "net.join_policy", "ask") && s.net_join_policy == NetJoinPolicy::Ask);
    CHECK(!set_setting(s, "net.join_policy", "everyone") && !set_setting(s, "net.join_policy", "") && s.net_join_policy == NetJoinPolicy::Ask);
    CHECK(set_setting(s, "net.join_policy", "friends") && s.net_join_policy == NetJoinPolicy::Friends);
    CHECK(set_setting(s, "net.auto_accept", "true") && s.net_auto_accept);
    CHECK(!set_setting(s, "net.auto_accept", "maybe") && s.net_auto_accept);
    CHECK(set_setting(s, "net.appear_offline", "1") && s.net_appear_offline);
    // saved and read back
    CHECK(set_setting(s, "net.server", "https://online.example.org") && set_setting(s, "net.relay", "relay.example.org:7777"));
    CHECK(set_setting(s, "net.audience", "play.example.org") && set_setting(s, "net.join_policy", "ask"));
    const auto file = std::filesystem::temp_directory_path() / "skypc_test_settings_net.ini";
    CHECK(save_settings(file, s));
    Settings back;
    CHECK(load_settings(file, back) && back.net_enabled && back.net_server == s.net_server && back.net_audience == "play.example.org" &&
          back.net_relay == s.net_relay && back.net_join_policy == NetJoinPolicy::Ask && back.net_auto_accept && back.net_appear_offline);
    // bad values in the file are ignored (the default stays)
    {
        std::ofstream f(file);
        f << "net.enabled = true\nnet.server = http://example.org\nnet.relay = nope\nnet.join_policy = all\nnet.auto_accept = x\n";
    }
    Settings bad;
    CHECK(load_settings(file, bad) && bad.net_enabled && bad.net_server.empty() && bad.net_relay.empty() &&
          bad.net_join_policy == NetJoinPolicy::Friends && !bad.net_auto_accept);
    std::filesystem::remove(file);
}

void test_coop_hide_partner() {
    Settings s;
    CHECK(s.coop_hide_partner);  // on by default: town shows the players' own Pokemon, not the host's partner too
    CHECK(set_setting(s, "coop.hide_partner", "false") && !s.coop_hide_partner);
    CHECK(!set_setting(s, "coop.hide_partner", "maybe") && !s.coop_hide_partner);
    const auto file = std::filesystem::temp_directory_path() / "skypc_test_settings_hide_partner.ini";
    CHECK(save_settings(file, s));
    Settings back;
    CHECK(load_settings(file, back) && !back.coop_hide_partner);
    std::filesystem::remove(file);
}

void test_turn_indicator() {
    Settings s;
    CHECK(s.turn_indicator);  // on by default (it only shows in co-op dungeons with 2+ players)
    CHECK(set_setting(s, "interface.turn_indicator", "false") && !s.turn_indicator);
    CHECK(!set_setting(s, "interface.turn_indicator", "perhaps") && !s.turn_indicator);
    const auto file = std::filesystem::temp_directory_path() / "skypc_test_settings_turn_indicator.ini";
    CHECK(save_settings(file, s));
    Settings back;
    CHECK(load_settings(file, back) && !back.turn_indicator);
    std::filesystem::remove(file);
}

void test_assign_key_swaps() {
    using input::Action;
    auto b = input::Bindings::defaults();
    const auto a = b.key[int(Action::A)], bb = b.key[int(Action::B)];
    // B takes A's key: A gets B's old one, so no key does two things.
    input::assign_key(b, Action::B, a);
    CHECK(b.key[int(Action::B)] == a);
    CHECK(b.key[int(Action::A)] == bb);
    // Unbinding.
    input::assign_key(b, Action::X, SDL_SCANCODE_UNKNOWN);
    CHECK(b.key[int(Action::X)] == SDL_SCANCODE_UNKNOWN);
    // Binding a key nobody has takes nothing from anyone.
    const auto before = b;
    input::assign_key(b, Action::Y, SDL_SCANCODE_F12);
    CHECK(b.key[int(Action::Y)] == SDL_SCANCODE_F12);
    for (int i = 0; i < input::kActionCount; i++)
        if (i != int(Action::Y)) CHECK(b.key[i] == before.key[i]);
}

void test_assign_pad_swaps() {
    using input::Action;
    using input::PadInput;
    auto b = input::Bindings::defaults();
    const PadInput a = b.pad[int(Action::A)], bb = b.pad[int(Action::B)];
    input::assign_pad(b, Action::B, a);
    CHECK(b.pad[int(Action::B)] == a);
    CHECK(b.pad[int(Action::A)] == bb);
    input::assign_pad(b, Action::X, PadInput{});
    CHECK(b.pad[int(Action::X)].kind == PadInput::Kind::None);
    // An axis in one direction is not the same input as the other direction.
    input::assign_pad(b, Action::Up, PadInput::axis(SDL_GAMEPAD_AXIS_RIGHTY, false));
    input::assign_pad(b, Action::Down, PadInput::axis(SDL_GAMEPAD_AXIS_RIGHTY, true));
    CHECK(b.pad[int(Action::Up)] == PadInput::axis(SDL_GAMEPAD_AXIS_RIGHTY, false));
    CHECK(b.pad[int(Action::Down)] == PadInput::axis(SDL_GAMEPAD_AXIS_RIGHTY, true));
}

// Hotkeys with Shift: F10 and Shift+F10 are two actions; the settings file keeps "shift+F10"; capture swaps only the same form.
void test_shift_bindings() {
    using input::Action;
    auto b = input::Bindings::defaults();
    CHECK(b.key[int(Action::CycleView)] == SDL_SCANCODE_F10 && !b.shift[int(Action::CycleView)]);
    CHECK(b.key[int(Action::CycleLayout)] == SDL_SCANCODE_F10 && b.shift[int(Action::CycleLayout)]);
    CHECK(input::binding_label(b, Action::CycleLayout) == "Shift+F10");
    CHECK(input::binding_to_string(b, Action::CycleLayout) == "shift+F10");
    // Shift+F10 for the renderer: the layout (Shift+F10) gets the renderer's old F5; the view (plain F10) keeps its key.
    input::assign_key(b, Action::CycleRenderer, SDL_SCANCODE_F10, true);
    CHECK(b.key[int(Action::CycleRenderer)] == SDL_SCANCODE_F10 && b.shift[int(Action::CycleRenderer)]);
    CHECK(b.key[int(Action::CycleLayout)] == SDL_SCANCODE_F5 && !b.shift[int(Action::CycleLayout)]);
    CHECK(b.key[int(Action::CycleView)] == SDL_SCANCODE_F10 && !b.shift[int(Action::CycleView)]);
    // A DS button never takes Shift.
    input::assign_key(b, Action::A, SDL_SCANCODE_K, true);
    CHECK(b.key[int(Action::A)] == SDL_SCANCODE_K && !b.shift[int(Action::A)]);
    Settings a;
    a.controls = b;
    const auto path = temp_ini();
    CHECK(save_settings(path, a));
    Settings c;
    CHECK(load_settings(path, c));
    CHECK(c.controls == b);
    std::filesystem::remove(path);
}

// A settings file from before the hotkey actions: a new action keeps its default key unless the file gave it to another.
void test_new_actions_from_old_file() {
    using input::Action;
    const auto path = temp_ini();
    {
        std::FILE* f = std::fopen(path.string().c_str(), "w");
        std::fputs("controls.a.key = F5\ncontrols.open_menu.key = F1\n", f);  // (A on F5: the new renderer default)
        std::fclose(f);
    }
    Settings s;
    CHECK(load_settings(path, s));
    CHECK(s.controls.key[int(Action::A)] == SDL_SCANCODE_F5);
    CHECK(s.controls.key[int(Action::CycleRenderer)] == SDL_SCANCODE_UNKNOWN);  // (would have pressed A too)
    CHECK(s.controls.key[int(Action::CycleFilter)] == SDL_SCANCODE_F8);         // (F8 is nobody's: default kept)
    CHECK(s.controls.key[int(Action::CycleLayout)] == SDL_SCANCODE_F10 && s.controls.shift[int(Action::CycleLayout)]);
    CHECK(s.controls.key[int(Action::ShowHotkeys)] == SDL_SCANCODE_H);
    std::filesystem::remove(path);
}

}  // namespace

// (for tools/rl_manifest_test.py: what recomplauncher.json writes into settings.ini must be what the game reads)
//   --defaults FILE      writes the default settings
//   --accepts KEY VALUE  exit 0 if the game takes the value
int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--defaults") return save_settings(argv[2], Settings{}) ? 0 : 1;
    if (argc == 4 && std::string(argv[1]) == "--accepts") {
        Settings s;
        return set_setting(s, argv[2], argv[3]) ? 0 : 1;
    }
    test_shift_bindings();
    test_new_actions_from_old_file();
    test_eos_layout_defaults();
    test_round_trip();
    test_defaults_survive();
    test_set_setting();
    test_alpha_defaults();
    test_net_settings();
    test_coop_hide_partner();
    test_turn_indicator();
    test_assign_key_swaps();
    test_assign_pad_swaps();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::puts("ok");
    return 0;
}
