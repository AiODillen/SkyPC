// SkyPC: Pokémon Mystery Dungeon: Explorers of Sky recomp -- game executable (development frontend).
//
//   skypc <your dump.nds>
//
// Shows the screens in a choice of layouts (by default the top screen with the bottom one as a picture-in-picture),
// with keyboard/gamepad input, touch via the mouse and audio output. Video goes through OpenGL, which also lets
// melonDS render the screens at a multiple of the DS resolution. The interface is a port of Dusklight's (src/ui): a
// start screen over the window on every launch (once the game is built it runs behind that screen; the first time the
// ROM is chosen and the game built from it there), and a menu on F1 or R+Start, drawn over the game (which keeps running,
// as online play needs, but gets no input). The settings are kept in settings.ini next to the save. The game runs on
// its own thread so that dragging the window does not stop it.
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <bit>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <deque>
#include <functional>
#include <optional>
#include <random>
#include <sstream>
#include <cctype>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "app_icon.hpp"
#include "cfie_game.hpp"
#include "coop.hpp"
#include "coop_turn.hpp"
#include "coop_peer.hpp"
#include "ntr/hash.hpp"
#include "bounty.hpp"
#include "bounty_director.hpp"
#include "invasion.hpp"
#include "invasion_director.hpp"
#include "ledger.hpp"
#include "online.hpp"
#include "crash_report.hpp"
#include "game_module.hpp"
#include "report.hpp"
#include "input.hpp"
#include "menu_chord.hpp"
#include "input_script.hpp"
#include "main_thread.hpp"
#include "ntr/rom.hpp"
#include "ntr/runtime.hpp"
#include "perf_log.hpp"
#include "native_ui_observer.hpp"
#include "screen_survey.hpp"
#include "native_ui_bridge.hpp"
#include "native_ui_check.hpp"
#include "netplay_session.hpp"
#include "native_world_bridge.hpp"
#include "native_sprites_pass.hpp"
#include "scene_layout.hpp"
#include "story_jump.hpp"
#include "achievements.hpp"
#include "rl_channel.hpp"
#include "item_info.hpp"

namespace {
const char kStoryPoints[] =
#include "story_points.inc"
    ;
}  // namespace
#include "menu_layout.hpp"
#include "mission_tracker.hpp"
#include "ui/game_ui.hpp"
#include "settings.hpp"
#include "setup.hpp"
#include "ui/app.hpp"
#include "ui/file_dialog.hpp"
#include "ui/host.hpp"
#include "ui/input.hpp"
#include "ui/menu_bar.hpp"
#include "ui/modal.hpp"
#include "ui/overlay.hpp"
#include "process.hpp"
#include "ds_compare.hpp"
#include "online_play.hpp"
#include "ui/online_app.hpp"
#include "ui/online_text.hpp"
#include "ui/prelaunch.hpp"
#include "update_check.hpp"
#include "ui/preset.hpp"
#include "ui/rom_setup.hpp"
#include "ui/sound.hpp"
#include "ui/ui.hpp"
#include "ui/ui_script.hpp"
#include "level_table.hpp"
#include "portrait_table.hpp"
#include "team_overlay.hpp"
#include "video.hpp"

extern "C" int ffcc_ground_layers[2];  // melonDS (patched): the ground map BG mask for each engine
int g_window_w = 0, g_window_h = 0;  // --window-size (0: the layout's default)
extern "C" int ffcc_map_layers;  // melonDS (patched): engine A layers that continue into the sides (the dungeon floor)
extern "C" int ffcc_ring_extra;  // melonDS (patched): the most a hardware BG map shows on each side (past it: native or blank)
extern "C" int ffcc_wide_3d_sides;  // melonDS (patched): 3D keeps its 4:3 place but may draw into the sides (dungeons, wide ground maps)
extern "C" int ffcc_wide_obj;  // melonDS (patched): engine A OAM x below 256 + this is right of the screen (the dungeon)

namespace {

constexpr int kScreenW = 256, kScreenH = 192;
constexpr double kFrameSeconds = 560190.0 / 33513982.0;  // one DS frame (59.8261 Hz)
constexpr char kTitle[] = "Pokémon Mystery Dungeon: Explorers of Sky";

std::vector<uint8_t> read_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
}

using ScriptStep = input_script::Step;

// The settings that decide what the emulation does (the rest only changes how it is shown): a recording lists them
// (`# require`) and a replay refuses to run with others, because the run would drift from the recording.
std::map<std::string, std::string> emulation_settings(const Settings& s) {
    const char* analog[] = {"off", "single-player", "multiplayer"};
    std::map<std::string, std::string> m = {{"cpu_speed", std::to_string(s.cpu_speed)},
            {"fast_loading", s.fast_loading ? "1" : "0"},
            {"fast_saving", s.fast_saving ? "1" : "0"},
            {"skip_logos", s.skip_logos ? "1" : "0"},
            {"dungeon_speed", std::to_string(s.dungeon_speed)},
            {"text_speed", std::to_string(s.text_speed)},
            {"no_tips", s.no_tips ? "1" : "0"},
            {"weather_no_stop", s.weather_no_stop ? "1" : "0"},
            {"short_camera_pauses", s.short_camera_pauses ? "1" : "0"},
            {"fast_chimecho", s.fast_chimecho ? "1" : "0"},
            {"team_control", s.team_control ? "1" : "0"},
            {"exp_share", std::to_string(s.exp_share)},
            {"push_allies", s.push_allies ? "1" : "0"},
            {"move_combo", s.move_combo ? "1" : "0"},
            {"coop", s.coop ? "1" : "0"},
            {"coop_players", std::to_string(s.coop_players)},
            {"coop_scaling", std::to_string(s.coop_scaling)},
            {"partner_traps", s.partner_traps ? "1" : "0"},
            {"pitfall_tweak", s.pitfall_tweak ? "1" : "0"},
            {"no_one_room_mh", s.no_one_room_mh ? "1" : "0"},
            {"starter", std::to_string(s.starter)},
            {"same_type_partner", s.same_type_partner ? "1" : "0"},
            {"appraise_all", s.appraise_all ? "1" : "0"},
            {"move_stats", s.move_stats ? "1" : "0"},
            {"analog_movement", analog[std::clamp(int(s.controls.analog_movement), 0, 2)]},
            {"aspect", std::to_string(int(s.aspect))}};
    // Hiding the partner in town skips its sprite in the game's own draw (eos_ground_sprite_cull), which also stops its
    // animation in emulated memory: in co-op every game must do the same (a guest takes the host's). Only co-op places
    // others in town, so a game alone does not list it.
    if (s.coop) m["coop_hide_partner"] = s.coop_hide_partner ? "1" : "0";
    return m;
}

// The other way round, for a netplay guest: takes the host's "language=N key=value ..." (emulation_settings) over. The
// values come from the other machine, so they are held in range; what this version does not know stays different.
void apply_emulation_settings(Settings& s, const std::string& text) {
    const std::pair<const char*, bool*> flags[] = {
        {"fast_loading", &s.fast_loading}, {"fast_saving", &s.fast_saving}, {"skip_logos", &s.skip_logos},
        {"no_tips", &s.no_tips}, {"weather_no_stop", &s.weather_no_stop}, {"short_camera_pauses", &s.short_camera_pauses},
        {"fast_chimecho", &s.fast_chimecho}, {"team_control", &s.team_control}, {"push_allies", &s.push_allies},
        {"move_combo", &s.move_combo}, {"coop", &s.coop}, {"partner_traps", &s.partner_traps},
        {"pitfall_tweak", &s.pitfall_tweak}, {"no_one_room_mh", &s.no_one_room_mh},
        {"same_type_partner", &s.same_type_partner}, {"appraise_all", &s.appraise_all}, {"move_stats", &s.move_stats},
        {"coop_hide_partner", &s.coop_hide_partner}};
    std::istringstream in(text);
    for (std::string word; in >> word;) {
        const size_t eq = word.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = word.substr(0, eq), value = word.substr(eq + 1);
        const int n = std::atoi(value.c_str());
        for (const auto& [name, flag] : flags)
            if (key == name) *flag = n != 0;
        if (key == "language") s.language = GameLanguage(std::clamp(n, 0, int(GameLanguage::Spanish)));
        if (key == "cpu_speed") s.cpu_speed = n == 1 || n == 2 ? n : 4;
        if (key == "dungeon_speed") s.dungeon_speed = std::clamp(n, 1, 4);
        if (key == "text_speed") s.text_speed = std::clamp(n, 1, 5);
        if (key == "coop_scaling") s.coop_scaling = std::clamp(n, 0, 100);
        if (key == "coop_players") s.coop_players = std::clamp(n, 2, 4);
        if (key == "exp_share") s.exp_share = std::clamp(n, 0, 100);
        if (key == "starter") s.starter = std::clamp(n, 0, 0x4FF);
        if (key == "aspect") s.aspect = Aspect(std::clamp(n, 0, int(Aspect::Auto)));
        if (key == "analog_movement")
            s.controls.analog_movement = decltype(s.controls.analog_movement)(value == "off" ? 0 : value == "multiplayer" ? 2 : 1);
    }
}

// The opening movie's scripts: ".../T02A01xx" to ".../T02A04xx" (the title screen is T02A05xx).
// Settings > Game toggles that change the game (speed_hooks.cpp).
void apply_qol(const Settings& s) {
    cfie::no_tips = s.no_tips;
    cfie::weather_no_stop = s.weather_no_stop;
    cfie::short_camera_pauses = s.short_camera_pauses;
    cfie::fast_chimecho = s.fast_chimecho;
    cfie::team_control = s.team_control;
    cfie::exp_share = s.exp_share;
    cfie::push_allies = s.push_allies;
    cfie::move_combo = s.move_combo;
    cfie::coop = s.coop;
    cfie::coop_players = std::clamp(s.coop_players, 2, 4);
    cfie::coop_scaling = std::clamp(s.coop_scaling, 0, 100);
    cfie::coop_hide_partner = s.coop_hide_partner;  // (in co-op one of emulation_settings: it changes the partner's animation)
    cfie::partner_traps = s.partner_traps;
    cfie::pitfall_tweak = s.pitfall_tweak;
    cfie::no_one_room_mh = s.no_one_room_mh;
    cfie::starter = s.starter;
    cfie::same_type_partner = s.same_type_partner;
    cfie::appraise_all = s.appraise_all;
    cfie::move_stats = s.move_stats;
}

bool is_intro_script(const std::string& s) {
    const size_t i = s.rfind("/T02A0");
    return i != std::string::npos && i + 6 < s.size() && s[i + 6] >= '1' && s[i + 6] <= '4';
}

namespace Part = eos::native_ui::part;  // (native game-window classes, F1 > Debug)

struct CheckpointSettings {
    uint64_t frame;
    Settings value;
    int kind = 0;  // 0: apply settings; 1: menu closed; 2: layout hotkey
};

constexpr uint64_t kCheapWarmup = 30;  // frames of full drawing before a screenshot (tools/shot_ab.py)

class SdlHost final : public ntr::Host {
public:
    // The game runs on a thread of its own, so that it keeps going while the window is dragged or resized (Windows
    // runs a modal loop inside the thread that owns the window for the duration) or while the menu is open. The
    // main thread owns the window and the event queue (open_window, pump_until_done, ~SdlHost); the game thread
    // owns OpenGL, the audio and everything else (init_graphics ... shutdown_graphics). It reads events with
    // SDL_PeepEvents, which does not pump the queue, and sends the few window changes it makes to the main thread.
    bool open_window() {
        // The window's close button asks first (ui::request_quit_confirm); SDL's own QUIT after the last window closes
        // must not bypass that. A QUIT is then only the system's (logoff, Ctrl+C).
        SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
            std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
            return false;
        }
        // Sound is optional: a Linux system without ALSA or PulseAudio libraries still plays, silently.
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
            std::fprintf(stderr, "no sound: %s\n", SDL_GetError());
        window_ = SDL_CreateWindow(kTitle, g_window_w ? g_window_w : settings.window_width,
                                   g_window_h ? g_window_h : settings.window_height,
                                   SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
        if (!window_) {
            std::fprintf(stderr, "cannot open the game window: %s\n", SDL_GetError());
            return false;
        }
        // Reflect command-line sizes and any size constraints imposed by the window manager in the menu.
        SDL_GetWindowSize(window_, &settings.window_width, &settings.window_height);
        applied_window_width_ = settings.window_width;
        applied_window_height_ = settings.window_height;
        return true;
    }

    // Main thread: keeps the window alive and its events flowing until the game thread is done.
    void pump_until_done() {
        double last = seconds();
        while (!done_) {
            SDL_PumpEvents();  // (also runs what the game thread asked of the main thread)
            SDL_Delay(2);
            const double now = seconds();
            if (perf && now - last > 0.25)  // (a window drag or resize: Windows holds this thread for the duration)
                std::fprintf(stderr, "perf: the window's thread was busy for %.0f ms (frame %llu)\n", (now - last) * 1000.0,
                             (unsigned long long)frames_.load());
            last = now;
        }
    }
    void finish() {
        checkpoint_recorder_.close();
        std::error_code ec;
        if (!checkpoint_input_.empty()) std::filesystem::remove(checkpoint_input_, ec);
        done_ = true;
    }

    // Game thread. The save the game writes (the release being played decides it, which is known once the game is loaded).
    void use_save_path(const std::filesystem::path& save_path) { save_path_ = save_path; }

    // Game thread.
    bool init_graphics(const std::filesystem::path& save_path) {
        use_save_path(save_path);
        if (!presenter_.init(window_, allow_flip_model)) {
            std::fprintf(stderr, "cannot open the game window: %s\n", SDL_GetError());
            return false;
        }
        update_layout();
        presenter_.overlay = [this] { draw_ui(); };
        init_ui();

        SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 48000};
        audio_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (audio_) {
            SDL_SetAudioStreamGain(audio_, settings.volume / 100.0f);
            SDL_ResumeAudioStreamDevice(audio_);
        }
        next_frame_ = std::chrono::steady_clock::now();
        skipping_ = settings.skip_logos;
        if (skipping_) presenter_.present(nullptr, settings.filter);  // black until the title screen
        return true;
    }

    // Game thread, once the runtime is gone.
    void shutdown_graphics() {
        compare_.reset();  // (the DS window quits at the pipe's end)
        world_shadow_.shutdown();
        flush_save();
        online::shutdown();  // (what that last write committed is sent next time)
        if (settings_dirty_ && !settings_path.empty()) save_settings(settings_path, settings);
        if (ui_ready_) {
            ui::shutdown();
            ui::host::shutdown();
            ui_ready_ = false;
        }
        settings.layout.layout = video::Layout::Single;  // (closes the second window; not saved)
        sync_second_window();
        if (audio_) SDL_DestroyAudioStream(audio_);
        audio_ = nullptr;
        if (gamepad_) SDL_CloseGamepad(gamepad_);
        gamepad_ = nullptr;
        if (gamepad2_) SDL_CloseGamepad(gamepad2_);
        gamepad2_ = nullptr;
        presenter_.shutdown();
    }

    ~SdlHost() override {
        if (exe_icon_thread_.joinable()) exe_icon_thread_.join();  // (never leave the exe half swapped)
        if (window_) SDL_DestroyWindow(window_);
        SDL_Quit();
    }

    // The renderer settings that `settings` asks for at the current window size.
    ntr::VideoSettings wanted_video() const {
        ntr::VideoSettings v;
        v.renderer = settings.renderer;
        if (v.renderer == ntr::Renderer::Compute && !presenter_.has_compute()) v.renderer = ntr::Renderer::OpenGL;
        // Match the window: render at least as many pixels as a screen covers (any excess is filtered down).
        v.scale = settings.scale ? settings.scale
                                 : std::clamp(int(std::ceil(presenter_.largest_screen_height() / kScreenH - 0.01f)), 1, 16);
        if (v.renderer == ntr::Renderer::Software) v.scale = 1;  // native only
        v.better_polygons = settings.better_polygons;
        v.hires_coordinates = settings.hires_coordinates;
        v.stable_textures = settings.stable_textures;
        v.texture_smoothing = settings.texture_smoothing;
        eos::sprites::smoothing = settings.sprite_smoothing;
        v.interpolate = settings.interpolate;
        v.wide_extra = settled_extra_ >= 0 ? settled_extra_ : wanted_extra();  // (see settle_extra)
        v.wide_2d = true;  // Explorers of Sky is 2D: both screens, backgrounds included, are wide
        // (The HUD treatment moves any sprite cluster touching the 4:3 edge: only the dungeon has that HUD. In ground mode it
        // pushed characters and statues crossing x 0/256 out by the picture's extra width.)
        v.hud_edges = settings.hud_edges && presenter_.dungeon();
        v.hud_scale = presenter_.dungeon() ? settings.hud_scale : 100;
        // (the software renderer can't draw extra frames: it stays at 60)
        v.display_rate = settings.interpolate && settings.display_rate && v.renderer != ntr::Renderer::Software;
        return v;
    }

    void attach(ntr::Runtime* rt) {
        world_shadow_.reset();
        eos::native_ui::lifecycle_reset();
        native_ui_router_.cancel();
        runtime_ = rt;
        world_supported(*rt);
        minimap_native_ = hud_map_on();
        claims_ = claim_config();
        sent_video_ = rt->video();
        sync_video();
        update_title();
        // The first run greets the player (thanks, how to report bugs), then offers the Welcome presets, once the game
        // is up (as Dusklight does after it has started).
        if (ui_ready_ && greeting_pending(settings)) ui::push_document(ui::make_greeting());
        else if (ui_ready_ && preset_pending(settings)) ui::push_document(std::make_unique<ui::PresetWindow>());
    }

    // The game is gone (its window stays for the start screen).
    void detach() {
        eos::screen_survey::finish();
        eos::native_ui::lifecycle_reset();
        native_ui_router_.cancel();
        native_ui_snapshot_.reset();
        ui::game_ui::publish({});
        runtime_ = nullptr;
    }

    // Testing: what the presenter measures for --frame-hash (the picture) and --perf-log (the GPU time).
    void test_logs(bool pictures, bool gpu) {
        presenter_.hash_pictures(pictures);
        presenter_.keep_picture(std::getenv("EOS_HASH_REFERENCE") != nullptr);
        presenter_.gpu_timing(gpu);
    }

    bool on_frame(const ntr::Frame& frame) override {
        if (!show_frame(frame)) return false;
        // Input last, once the frame has been shown and paced: the runtime hands it to the DS for the frame that runs
        // next, so the game reads a sample taken just before that frame rather than one a frame or two old. Events
        // are handled right before sampling, so the presses they count and the held state agree.
        if (!pump_events()) return false;
        if (restore_frame && frames_ == restore_frame) {
            const bool matches = checkpoint_hash() == restore_hash;
            std::fprintf(stderr, "bug state: frame %llu, memory/clock %s\n", (unsigned long long)restore_frame,
                         matches ? "MATCH" : "MISMATCH");
            restore_ok = matches;
            script.clear();
            if (const char* post = std::getenv("EOS_POST_SCRIPT")) {  // testing: an input script (absolute frames) that starts at the checkpoint
                input_script::Script post_script;
                std::string error;
                if (input_script::load(post, post_script, error)) script = post_script.steps;
                else std::fprintf(stderr, "EOS_POST_SCRIPT: %s\n", error.c_str());
            }
            if (const char* out = std::getenv("EOS_RESTORE_SAVE_OUT")) {  // testing: from here on, in-game saves of this session go to this file
                use_save_path(out);
                read_only_save = false;
                std::fprintf(stderr, "bug state: saves go to %s\n", out);
            }
            script_quit_ = 0;
            mix_real_input = mix_after_restore;  // (e.g. UI-script clicks on native windows after the checkpoint)
            restore_frame = 0;
            restore_progress_ = nullptr;  // (closed below with the other documents)
            restore_extra_ = -1;
            restore_widths.clear();
            unpaced = restore_was_unpaced;
            if (verify_state_only) return false;
            // (the DS window goes on at once: the width the other window gave the game makes its memory differ)
            bool waiting = !std::getenv("EOS_RESTORE_AUTORESUME") && !follow_input;  // (testing: no dialog)
            bool continue_anyway = false;  // "Continue anyway" on a differing replay (a fix changed the game's behaviour since the dump)
            ui::close_all_documents();
            if (follow_input) std::fprintf(stderr, "ds view: caught up at frame %llu, following\n", (unsigned long long)frames_);
            if (!matches && (std::getenv("EOS_RESTORE_CONTINUE") || follow_input)) waiting = false;
            else if (waiting || !matches) ui::push_document(std::make_unique<ui::Modal>(ui::Modal::Props{
                .title = matches ? "Bug checkpoint loaded" : "Checkpoint replay differed",
                .bodyText = matches ? "The captured frame is ready. Resume when you are ready to investigate."
                                    : "Emulated memory or clock differs from the report. This replay did not reproduce the saved state exactly "
                                      "(expected when this build changed the game since the dump, e.g. a viewport fix). You can still look around from here.",
                .actions = matches ? std::vector<ui::ModalAction>{ui::ModalAction{.label = "Resume", .onPressed = [&](ui::Modal& m) {
                                         waiting = false; m.pop();
                                     }}}
                                   : std::vector<ui::ModalAction>{
                                         ui::ModalAction{.label = "Continue anyway", .onPressed = [&](ui::Modal& m) {
                                             continue_anyway = true; waiting = false; m.pop();
                                         }},
                                         ui::ModalAction{.label = "Close", .onPressed = [&](ui::Modal& m) {
                                             waiting = false; m.pop();
                                         }}},
                .onDismiss = [&](ui::Modal& m) { waiting = false; m.pop(); },
            }));
            while (waiting && !quit_requested_) {
                if (!pump_events()) return false;
                presenter_.present(&frame, settings.filter, script_shot_.empty() ? nullptr : script_shot_.c_str());
                script_shot_.clear();
                SDL_Delay(8);
            }
            if (!matches && !continue_anyway && !std::getenv("EOS_RESTORE_CONTINUE") && !follow_input) return false;  // (testing: go on from a differing replay)
            native_ui_router_.cancel(); ui::game_ui::clear_actions();
            eos::native_ui::lifecycle_reset();
            input_hold_ = true;
        }
        while (restore_event_ < restore_settings.size() && restore_settings[restore_event_].frame == frames_) {
            const auto event = restore_settings[restore_event_++];
            settings = event.value;
            if (follow_input) follower_view(settings);
            // --window-size is a host-output override for replay checks. Keep it across the recorded settings
            // timeline; the separate recorded width timeline still determines the guest's gameplay viewport.
            if (g_window_w && g_window_h) {
                settings.window_width = g_window_w;
                settings.window_height = g_window_h;
            }
            if (event.kind == 1) resumed();
            else if (event.kind == 2) update_layout();
            else apply_settings();
        }
        if (compare_at_frame && frames_ >= compare_at_frame) compare_at_frame = 0, compare_requested_ = true;
        if (compare_requested_) {
            compare_requested_ = false;
            toggle_compare();
        }
        if (compare_ && frames_ % 30 == 0 && !compare_->running()) {
            compare_.reset();
            ui::push_toast({"info", "DS window closed", "", std::chrono::seconds(2)});
        }
        if (follow_input && !restore_frame) {
            if (!follow_frame()) return false;
        } else if (net_ && !net_->hosting()) {
            if (!net_frame()) return false;
        } else
            update_input();
        if (const char* at = std::getenv("EOS_SPEEDUP_AT"); at && frames_ == std::strtoull(at, nullptr, 10))  // (testing: the Speed-up key)
            app_action(input::Action::SpeedUp);
        return true;
    }

    // The game's menus and message boxes come first: an overlay is hidden while one of them overlaps it (the dungeon's main menu
    // opens at the top left). The picture maps to DS x -extra..256+extra, y 0..192.
    bool under_window(const ui::TeamPanelView& view, const overlay::Box& b) {
        if (view.h <= 0 || b.w <= 0 || b.h <= 0) return false;
        for (const auto& w : native_ui_bounds_)
            if (w.x < b.right() && b.x < w.right() && w.y < b.bottom() && b.y < w.bottom()) return true;
        eos::WindowRect windows[20];
        const int n = eos::read_main_windows(*runtime_, windows, native_slots_);
        const float s = view.h / 192.0f, extra = (view.w / s - 256.0f) / 2.0f;
        const float x0 = (b.x - view.x) / s - extra, x1 = x0 + b.w / s, y0 = (b.y - view.y) / s, y1 = y0 + b.h / s;
        constexpr int kFrame = 8;  // (a window's frame is drawn around its rectangle)
        for (int i = 0; i < n; i++)
            if (windows[i].x0 - kFrame < x1 && x0 < windows[i].x1 + kFrame && windows[i].y0 - kFrame < y1 && y0 < windows[i].y1 + kFrame)
                return true;
        return false;
    }

    // Dungeons: the team's names and numbers are read from the game's memory (eos::read_team) for the UI's own team panel
    // (ui::TeamPanelView): nothing is taken from either DS screen.
    void team_update(bool dungeon) {
        ui::TeamPanelView view;
        view.card_scale = settings.team_size / 100.0f;
        view.smooth_font = settings.game_font == GameFont::Smooth;
        view.map_scale = settings.minimap_size / 100.0f;
        for (int i = 0; i < 2; i++) {
            view.cards_at[i] = settings.hud_cards_at[0] < 0 ? -1.0f : settings.hud_cards_at[i] / 1000.0f;
            view.map_at[i] = settings.hud_map_at[0] < 0 ? -1.0f : settings.hud_map_at[i] / 1000.0f;
        }
        const bool cards = hud_cards_on(), map = hud_map_on();
        cfie::native_dungeon_hud.store(cards, std::memory_order_relaxed);  // (the game's HUD line is not drawn)
        cfie::native_minimap.store(map, std::memory_order_relaxed);        // (nor its map: drawn by the overlay)
        if (map != minimap_native_) {  // switched during a floor: the game's map layer gets its entries back, or blanks
            minimap_native_ = map;
            if (dungeon && frames_ > redraws_from) restore_minimap_layer(map);
        }
        view.cards_shown = cards;
        // The floor, while the game would show its HUD (it calls the hook every frame then; see eos_dungeon_hud).
        const uint32_t hud_calls = cfie::hud_calls.load(std::memory_order_relaxed);
        if (dungeon && hud_calls != hud_calls_seen_) {
            view.warning = cfie::hud_warning.load(std::memory_order_relaxed);
            view.floor = cfie::hud_floor.load(std::memory_order_relaxed);
            view.floor_up = cfie::hud_floor_up.load(std::memory_order_relaxed);
        }
        hud_calls_seen_ = hud_calls;
        if (dungeon && (cards || map)) {
            team_count_ = eos::read_team(*runtime_, team_);
            for (int i = 0; i < team_count_; i++) {  // experience: the bar spans this level's range of the species' table
                team_[i].exp_level_start = levels.total_exp(team_[i].species, team_[i].level);
                team_[i].exp_next = levels.total_exp(team_[i].species, team_[i].level + 1);
            }
        } else {
            team_count_ = 0;
        }
        view.count = std::min(team_count_, 4);
        if (const char* fake = std::getenv("EOS_FAKE_TEAM"); fake && view.count > 0) {  // testing the layout: repeat the members up to n
            for (int i = view.count; i < std::min(std::atoi(fake), 4); i++) team_[i] = team_[i % view.count];
            view.count = std::clamp(std::atoi(fake), view.count, 4);
        }
        for (int i = 0; i < view.count; i++) {
            const eos::TeamMember& m = team_[i];
            ui::TeamCardView& c = view.cards[i];
            std::memcpy(c.name, m.name, sizeof c.name);
            c.species = m.species;
            if (const auto key = portraits.resolve(m.species,0,false,false)) {
                c.portrait = *key;
                if (portraits_sent_.insert(*key).second)
                    if (const auto* rgba = portraits.rgba(*key)) ui::set_portrait_image(*key, rgba->data());
            }
            c.level = m.level;
            c.hp = m.hp;
            c.max_hp = m.max_hp;
            c.leader = m.leader;
            if (m.exp_next > m.exp_level_start && m.exp_level_start >= 0)
                c.xp = std::clamp(float(m.exp - m.exp_level_start) / float(m.exp_next - m.exp_level_start), 0.0f, 1.0f);
        }
        if (dungeon && map && (frames_ % 2 == 0 || !map_shown_)) {  // the map (its pixels change without new entries, so redrawn; at once while none shows, e.g. a replay's first frame)
            static uint8_t rgba[eos::kMinimapW * eos::kMinimapH * 4];
            // The game blanks its map while a menu is open (user, 2026-11-29: the map stays in view in menus): with a window open the
            // map is drawn from the cells it showed last on this floor (cfie::minimap_kept, kept by the hook, so replays match).
            bool shown = eos::read_minimap(*runtime_, cfie::minimap_cells, rgba);
            // (also between two menus, when no window is open for a few frames; minimap_kept is empty again on a new floor)
            if (!shown) shown = eos::read_minimap(*runtime_, cfie::minimap_kept, cfie::minimap_kept_px, rgba);
            if (shown) ui::set_minimap_image(rgba);
            map_shown_ = shown;
        }
        view.map = dungeon && map && map_shown_;
        if (!cards) view.floor = 0;  // (the floor is on the game's own HUD line then)
        // The leader icon, while the game would show it (it calls the hook every frame then; see eos_leader_icon).
        const uint32_t icon_calls = cfie::leader_icon_calls.load(std::memory_order_relaxed);
        if (view.map && icon_calls != icon_calls_seen_ && cfie::leader_icon_x.load(std::memory_order_relaxed) >= 0) {
            view.leader_x = 4 * cfie::leader_icon_x.load(std::memory_order_relaxed);
            view.leader_y = 4 * cfie::leader_icon_y.load(std::memory_order_relaxed) + eos::kMinimapTileY;
            view.leader_visible = cfie::leader_icon_visible.load(std::memory_order_relaxed);
        }
        icon_calls_seen_ = icon_calls;
        if (view.floor > 0 && view.floor != extent_floor_) floor_extent_known_ = false, extent_floor_ = view.floor;  // (a new floor)
        if (view.map && (frames_ % 60 == 0 || !floor_extent_known_)) floor_extent_known_ = eos::read_floor_extent(*runtime_, floor_extent_);
        if (!dungeon) floor_extent_known_ = false;
        if (floor_extent_known_) {
            const eos::FloorExtent& e = floor_extent_;
            float x = e.x0 * 4.0f, y = e.y0 * 4.0f + eos::kMinimapTileY, w = (e.x1 - e.x0 + 1) * 4.0f, h = (e.y1 - e.y0 + 1) * 4.0f;
            const float min_w = 96, min_h = 64;  // (a tiny floor, e.g. a boss room, is not blown up)
            if (w < min_w) x -= (min_w - w) / 2, w = min_w;
            if (h < min_h) y -= (min_h - h) / 2, h = min_h;
            view.map_crop[0] = x, view.map_crop[1] = y, view.map_crop[2] = w, view.map_crop[3] = h;
        }
        if (presenter_.view_count() > 0) {  // (the picture also outside dungeons: Arrange dungeon HUD shows its outlines there)
            const auto& r = presenter_.main_rect();
            view.x = r.x, view.y = r.y, view.w = r.w, view.h = r.h;
            view.sw = float(presenter_.layout_width()), view.sh = float(presenter_.layout_height());
        }
        hud_cards_box_ = hud_map_box_ = {};  // (outside dungeons there is no HUD for windows to keep clear of)
        if (view.count > 0 && presenter_.view_count() > 0 && !ui::hud_arranging()) {
            const overlay::Layout l = ui::team_layout(view);
            hud_cards_box_ = view.cards_shown ? l.cards : overlay::Box{};
            hud_column_ = l.column;
            if (view.map) {
                overlay::Box g = l.map_group;
                if (g.w <= 0) g = l.map;
                hud_map_box_ = g;
            } else hud_map_box_ = {};
            view.hide_cards = under_window(view, l.cards);
            // Windows that could not move off the cards (place_native_ui): the cards in the automatic column go to the free place
            // nearest their own for as long as the windows are open (not over the map), so the team stays in view.
            if (view.hide_cards && view.cards_shown && view.cards_at[0] < 0) {
                const auto& a = l.area;
                const float cw = l.cards.w, ch = l.cards.h;
                constexpr int kSteps = 24;
                float best = -1, bx = 0, by = 0;
                for (int iy = 0; iy <= kSteps; ++iy) for (int ix = 0; ix <= kSteps; ++ix) {
                    const overlay::Box b{a.x + (a.w - cw) * ix / kSteps, a.y + (a.h - ch) * iy / kSteps, cw, ch};
                    const float dx = b.x - l.cards.x, dy = b.y - l.cards.y, dist = dx * dx + dy * dy;
                    if (best >= 0 && dist >= best) continue;
                    if (view.map && b.x < l.map_group.right() && l.map_group.x < b.right() && b.y < l.map_group.bottom() && l.map_group.y < b.bottom()) continue;
                    if (under_window(view, b)) continue;
                    best = dist, bx = b.x, by = b.y;
                }
                if (best >= 0) {
                    overlay::position_of(a, cw, ch, bx, by, view.cards_at);
                    view.hide_cards = under_window(view, ui::team_layout(view).cards);
                    if (view.hide_cards) view.cards_at[0] = view.cards_at[1] = -1;
                }
            }
            view.hide_map = (view.map && under_window(view, l.map)) || (view.floor > 0 && under_window(view, l.floor));
        } else if (presenter_.view_count() == 0) {
            view.count = 0;
        }
        view.turn = turn_view_;
        if (!dungeon) view.turn = {};
        if (view.turn.players >= 2 && presenter_.view_count() > 0 && !ui::hud_arranging())
            view.turn.hide = under_window(view, ui::team_layout(view).turn);
        // L held on the leader's turn (cfie::l_held_frame, set by eos_move_combo in the leader's input loop): the moves L + a button
        // uses, above the leader's head: the leader's moves (DUNGEON leader 0x0235415C, monster +0x124, 8 bytes each: flags +0 bit 0
        // exists, bit 3 set; +2 bit 0 sealed; id +4, PP +6), placed from the leader's pixel position (entity +0xC/+0x10, >> 8) minus
        // the camera's (dungeon +0x1A21C + 8), which the DS shows at its top left, at the picture's scale.
        if (dungeon && view.count > 0 && view.h > 0 && item_text.loaded()) {
            const uint32_t now = runtime_->peek32(0x022A3E8C), held = cfie::l_held_frame.load(std::memory_order_relaxed);
            const uint32_t d = runtime_->peek32(0x02354138), leader = runtime_->peek32(0x0235415C);
            const auto ram = [](uint32_t a) { return a >= 0x02000000 && a < 0x02400000; };
            // (no window check: L is only seen in the leader's input loop, which also runs while the battle log is still shown; with
            // Complete Team Control the controlled member is the leader for its turn)
            if (held && now - held <= 2 && ram(d) && ram(leader) && ram(runtime_->peek32(leader + 0xB4))) {
                const uint32_t info = runtime_->peek32(leader + 0xB4), table = runtime_->peek32(0x020AFFB0);
                view.wheel = true;
                view.wheel_four = settings.move_combo;
                for (int i = 0; i < 4; ++i) {
                    const uint32_t mv = info + 0x124 + 8 * uint32_t(i);
                    const uint8_t flags = uint8_t(runtime_->peek8(mv));
                    if (!(flags & 1)) continue;
                    if (!view.wheel_four && !(flags & 8)) continue;  // (L + A: only the set move)
                    const int id = int(runtime_->peek16(mv + 4));
                    auto& w = view.wheel_moves[view.wheel_four ? i : 0];
                    w.name = eos::item_info::plain(item_text.raw(eos::item_info::kMoveNameBase + uint32_t(id)));
                    w.pp = int(runtime_->peek8(mv + 6));
                    w.max_pp = ram(table) ? int(runtime_->peek8(table + uint32_t(id) * 26 + 8)) : w.pp;
                    w.set = (flags & 8) != 0;
                    w.usable = w.pp > 0 && !(flags & 0x20) && !(runtime_->peek8(mv + 2) & 1);
                }
                const float s = view.h / 192.0f, extra = (view.w / s - 256.0f) / 2.0f;
                const int lx = int(runtime_->peek32(leader + 0xC)) >> 8, ly = int(runtime_->peek32(leader + 0x10)) >> 8;
                const int cx = int(int16_t(runtime_->peek16(d + 0x1A21C + 8))), cy = int(int16_t(runtime_->peek16(d + 0x1A21C + 10)));
                view.wheel_x = view.x + (extra + float(lx - cx)) * s;
                view.wheel_y = view.y + float(ly - cy - 30) * s;  // (about the top of a sprite standing on its tile)
            }
        }
        if (dungeon && tracker_box_.w > 0 && view.count > 0) {
            namespace mt = eos::mission_tracker;
            const mt::Dungeon dg = mt::read_dungeon(*runtime_);
            auto jobs = mt::read_jobs(*runtime_);
            for (const auto& f : mt::parse_fake(std::getenv("EOS_FAKE_JOBS"))) jobs.push_back(f);
            mt::Names names;
            const auto str = [this](uint32_t id) { return item_text.loaded() ? eos::item_info::plain(item_text.raw(id)) : std::string(); };
            names.monster = [&](int id) { return str(8737 + uint32_t(id)); };   // (EU: monster names 8737 + id, dungeons 16567 + id)
            names.item = [&](int id) { return str(eos::item_info::kNameBase + uint32_t(id)); };
            names.dungeon = [&](int id) { return str(16567 + uint32_t(id)); };
            if (dg.id >= 0) {
                const mt::View tv = mt::build(dg, jobs, names);
                view.tracker_x = tracker_box_.x; view.tracker_y = tracker_box_.y; view.tracker_w = tracker_box_.w; view.tracker_h = tracker_box_.h;
                view.tracker_title = tv.title; view.tracker_floor = tv.floor;
                for (const auto& ln : tv.lines)
                    view.tracker_lines.push_back({ln.goal, ln.where, ln.state == mt::Line::State::Info ? 0 : ln.state == mt::Line::State::Here ? 2 : ln.state == mt::Line::State::Done ? 3 : 1});
            }
        }
        ui::set_team_panel(view);
    }

    // The co-op turn pill (coop_turn.hpp): who is at turn, from what the hooks already publish (cfie::coop_acting_slot, coop_input_phase,
    // coop_acts_mask, coop_enemy_in_view), the seamless run's turn sync and the guests that left. Every frame, so that the 6-frame
    // hold keeps it from flickering; the picture takes it in team_update. Reads only: no game state, replay or network message
    // depends on it. EOS_COOP_TRACE: "coop: turn bar: ..." when the shown state changes (the scenarios expect these).
    void turn_update(bool dungeon) {
        coop::TurnInput in;
        in.shown = dungeon && settings.turn_indicator && cfie::coop && cfie::coop_players >= 2 && presenter_.view_count() > 0;
        if (!in.shown) {
            turn_tracker_.reset();
            turn_view_ = {};
            return;
        }
        in.players = std::clamp(cfie::coop_players, 2, 4);
        in.view = cfie::coop_view;
        in.acting = cfie::coop_acting_slot.load(std::memory_order_relaxed);
        in.input_phase = cfie::coop_input_phase.load(std::memory_order_relaxed);
        in.enemy_in_view = cfie::coop_enemy_in_view.load(std::memory_order_relaxed);
        in.acts = cfie::coop_acts_mask.load(std::memory_order_relaxed);
        in.lost = (coop::turns::active() ? coop::turns::gone(in.players) : net_left_) & ((1u << in.players) - 1);
        in.answering = coop::turns::answering_player();
        const coop::TurnState before = turn_tracker_.state();
        const coop::TurnState& now = turn_tracker_.update(frames_, in);
        if (turn_names_at_ == 0 || frames_ >= turn_names_at_ + 12 || now != before) {  // (the nicknames, now and then)
            turn_names_at_ = frames_ + 1;
            eos::TeamMember members[4];
            const int n = eos::read_team(*runtime_, members);
            for (int i = 0; i < n; ++i)
                if (members[i].slot >= 0 && members[i].slot < 4) turn_names_[members[i].slot] = members[i].name;
            if (std::getenv("EOS_COOP_TRACE")) {  // (when they change)
                std::string who;
                for (int i = 0; i < now.players; ++i) who += (i ? "," : "") + turn_names_[i];
                if (who != turn_names_trace_)
                    turn_names_trace_ = who, std::fprintf(stderr, "coop: turn bar names %s (frame %llu)\n", who.c_str(), (unsigned long long)frames_);
            }
        }
        const char* names[4] = {turn_names_[0].c_str(), turn_names_[1].c_str(), turn_names_[2].c_str(), turn_names_[3].c_str()};
        ui::TeamPanelView::Turn& v = turn_view_;
        v.players = now.players;
        v.kind = int(now.kind);
        v.seat = now.seat;
        v.mine = now.mine;
        for (int i = 0; i < 4; ++i) v.chip[i] = int(now.chip[i]), v.name[i] = turn_names_[i];
        v.headline = coop::turn_headline(now, names);
        if (now != before && std::getenv("EOS_COOP_TRACE")) {
            std::string who;  // (the chips' nicknames, by seat)
            for (int i = 0; i < now.players; ++i) who += (i ? "," : "") + turn_names_[i];
            std::fprintf(stderr, "coop: turn bar: %s \"%s\" names %s (frame %llu)\n", coop::turn_trace(now).c_str(), v.headline.c_str(), who.c_str(), (unsigned long long)frames_);
        }
    }
    ui::TeamPanelView::Turn turn_view_;

    // The dungeon map's BG layer (screen 0; the layer table at *0x0235412C + 0x24, a BG map object as EU sub_0200B3FC writes:
    // +0 layout, +1 dirty, +0x14 size, +0x18 RAM buffer). The game writes an entry only when a cell changes (eos_minimap_entry),
    // so switching the native map on or off during a floor rewrites the cells it has drawn: blanks (0x1000) while the port draws
    // the map, else the entries the game wrote (cfie::minimap_cells). Called at a frame boundary, from settings, so replays match.
    void restore_minimap_layer(bool blank) {
        const uint32_t table = runtime_->peek32(0x0235412C);
        if (table < 0x02000000 || table >= 0x02400000) return;
        const uint32_t obj = runtime_->peek32(table + 0x24);
        if (obj < 0x02000000 || obj >= 0x02400000 || runtime_->peek8(obj) != 0 || runtime_->peek32(obj + 0x14) != 0x800) return;
        const uint32_t buffer = runtime_->peek32(obj + 0x18);
        if (buffer < 0x02000000 || buffer > 0x02400000 - 0x800) return;
        // The layer is shared with the windows' text (engine A BG1): only cells that still hold what the other mode left there
        // change (the map entry <-> blank), so a window open over the map keeps its text.
        constexpr uint16_t kBlank = 0x1000;
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 32; x++) {
                const uint16_t cell = cfie::minimap_cells[y][x];
                if (!cell || cell == kBlank) continue;  // (never written by the game, or a blank of its own)
                const uint32_t a = buffer + (y * 32 + x) * 2;
                const uint16_t now = uint16_t(runtime_->peek16(a));
                if (now != (blank ? cell : kBlank)) continue;
                const uint16_t v = blank ? kBlank : cell;
                runtime_->poke8(a, v & 0xFF);
                runtime_->poke8(a + 1, v >> 8);
            }
        runtime_->poke8(obj + 1, 1);  // (copied to VRAM at the next VBlank)
    }

    // The native dungeon HUD is laid out for one screen (a left column over the picture): with both screens shown (the DS view,
    // F10) the game draws its own HUD line and map. (Old dumps: from their checkpoint on, behaviours.txt "redraws N".)
    bool hud_layout() const { return settings.layout.layout == video::Layout::Single || frames_ <= redraws_from; }
    bool hud_cards_on() const { return native_hud_cards(settings) && hud_layout(); }
    bool hud_map_on() const { return native_hud_map(settings) && hud_layout(); }

    // Which window classes the bridge claims (suppression and parts): when it changes, open windows must be redrawn.
    uint32_t claim_config() const {
        const bool suppress = native_ui_mode(settings) == NativeUiMode::Supported && std::getenv("EOS_UI_NO_SUPPRESS") == nullptr;
        return suppress ? native_ui_parts(settings.native_parts) | 0x80000000u : 0;
    }
    // A screen-0 window's text map is written only when the game draws it (a claimed one gets zeroes instead: suppress_text_map),
    // so a window open while its class is switched would stay empty (now original) or doubled (now native). The game's own request
    // (EU sub_020287C4: bit `screen` of the word at 0x020B0668 + 8) makes its next window pass (EU sub_02028848) rewrite the maps of
    // every open window of the screen, through the same claim. Screen 1 restores itself (sub_map_copy_begin).
    void redraw_claimed_windows() {
        runtime_->poke8(0x020B0670, runtime_->peek8(0x020B0670) | 1);
        eos::native_ui::set_redraw(true);
    }

    // Native game-window classes on (F1 > Debug), as the bridge's part mask.
    static uint32_t native_ui_parts(const NativeParts& p) {
        uint32_t m = 0;
        const std::pair<bool, uint32_t> bits[] = {
            {p.menus, Part::Menus}, {p.rich_menus, Part::RichMenus}, {p.advanced, Part::Advanced},
            {p.collection, Part::Collection}, {p.bag, Part::Bag}, {p.moves, Part::Moves}, {p.dialogue, Part::Dialogue},
            {p.portrait, Part::Portrait}, {p.textboxes, Part::TextBoxes}, {p.alert, Part::Alert}};
        for (const auto& [on, bit] : bits) if (on) m |= bit;
        return m;
    }
    // A native window class is drawn (supported mode, its part on): the bridge claims the same classes.
    bool ui_part(uint32_t bit) const { return native_ui_mode(settings) == NativeUiMode::Supported && (ui_parts_ & bit); }
    // Native world, supported mode: floors/backgrounds and sprites, each unless switched back in F1 > Debug.
    // (Observing follows the setting itself, so "show original" can switch back at once too.)
    void world_supported(ntr::Runtime& rt) {
        const bool on = settings.native_world == NativeWorldMode::Supported, draw = !settings.show_original;
        world_shadow_.supported(rt, on, draw && settings.native_parts.floors, draw && settings.native_parts.sprites);
    }

    // Scene layouts (scene_layout.hpp): the table is loaded on the first frame (EOS_SCENE_LAYOUTS=FILE, else the user's
    // scene_layouts.txt, else the built-in one); every frame the game's scene ids pick a row, which fixes the shown screen.
    void update_scene_layout() {
        if (!scene_table_loaded_) {
            scene_table_loaded_ = true;
            std::string text = eos::scene::builtin_table(), from = "built-in";
            std::filesystem::path p = std::getenv("EOS_SCENE_LAYOUTS") ? std::filesystem::path(std::getenv("EOS_SCENE_LAYOUTS")) : scene_layouts_path;
            std::error_code ec;
            if (!p.empty() && std::filesystem::exists(p, ec)) {
                std::ifstream f(p);
                text.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
                from = p.string();
            }
            std::vector<std::string> errors;
            scene_table_.parse(text, &errors);
            for (const auto& e : errors) std::fprintf(stderr, "scene layouts (%s): %s\n", from.c_str(), e.c_str());
            std::fprintf(stderr, "scene layouts: %zu rows (%s)\n", scene_table_.size(), from.c_str());
        }
        eos::scene::Key k;
        const uint32_t v = eos::scene::kScriptVars;
        k.map = int16_t(runtime_->peek16(v + 0x34));
        k.enter = int16_t(runtime_->peek16(v + 0x30));
        k.chapter = int(runtime_->peek8(v + 0xBC));
        k.step = int(runtime_->peek8(v + 0xBD));
        for (int i = 0; i < 36; i++) if (runtime_->overlay_loaded(i)) k.overlays |= uint64_t(1) << i;
        k.script = eos::screen_survey::script(*runtime_);
        const bool off = std::getenv("EOS_NO_SCENE_LAYOUTS") != nullptr || !settings.native_parts.scene_layouts || settings.show_original;
        const eos::scene::Row* row = off ? nullptr : scene_table_.find(k);
        if (std::getenv("EOS_SCENE_TRACE") && (!(k == scene_key_) || row != scene_row_))
            std::fprintf(stderr, "SCENE f=%llu %s -> %s\n", (unsigned long long)frames_, eos::scene::describe(k).c_str(),
                         row ? ("line " + std::to_string(row->line) + " " + row->note).c_str() : "automatic");
        if (k.script != scene_key_.script) talk_aside_ = false;  // (a talk box beside the stacked screens: until the cutscene ends)
        scene_key_ = k;
        scene_row_ = row;
        cfie::free_walking = k.script.rfind("request/3/", 0) == 0 || k.script.rfind("request/5/", 0) == 0;
        // (every ground map with display.fit_maps, user 2026-11-26; otherwise only the scene table's "fit" rows)
        scene_fit_ = !off && ((settings.fit_maps && (k.overlays >> 11 & 1)) || scene_table_.fits(k));
        cfie::scene_fit = scene_fit_;
        // A list whose boxes sit on the other screen (side_boxes: copied beside it) is shown on its own screen, whatever the
        // scene says: in the special episodes that screen is black, and the automatic choice showed the boxes' screen with
        // the list over them.
        const bool boxed_list = !off && native_ui_mode(settings) == NativeUiMode::Supported && settings.layout.layout == video::Layout::Single
            && native_ui_snapshot_ && !runtime_->overlay_loaded(29) && !native_ui_snapshot_->side_boxes().empty()
            && (native_ui_snapshot_->menu() || native_ui_snapshot_->list() || native_ui_snapshot_->advanced());
        const bool both = !boxed_list && row && row->show == eos::scene::Show::Both;
        if (!both && settings.layout.layout != video::Layout::Stacked) talk_aside_ = false;
        if (!talk_aside_) presenter_.set_scene_aside(-1);
        presenter_.set_scene_both(both);
        presenter_.set_forced_main(boxed_list ? (runtime_->engine_a_on_top() ? 0 : 1)
                                   : !row || row->show == eos::scene::Show::Auto || row->show == eos::scene::Show::Both ? -1
                                   : row->show == eos::scene::Show::Top ? 0 : 1);
        stacked_settled_ = stacked_width_.update(presenter_.stacked_full_width());
        presenter_.step_glide(1.0f / 60);  // (once per emulated frame: the glide looks the same in replays and screenshots)
    }

    // Settings > Game > Skip cutscenes already seen. A story scene is an acting scene (script request type 6,
    // "request/6/LEVEL/SCENE"); it runs until a request of another type than 9 (LoadStation). One that ran to that point is
    // recorded by name in seen_scenes.txt (data folder, all
    // saves; EOS_SEEN_SCENES=FILE for tests, which also allows it under an input script). While a recorded scene runs the game
    // runs unpaced and silent, ground mode runs its per-frame logic kSceneRepeat extra times a frame (eos_ground_repeat), and A is
    // pressed on every other frame while a dialogue box is shown. A window that takes input (menus, name entry, any window not
    // known to be display-only) stops that until it closes, so the player still chooses. Start watches the scene instead. The A
    // presses are ordinary input and the repeat count a recorded step (`sceneskip N`), so a replay repeats both exactly.
    void scene_skip(uint32_t& b, uint32_t player) {
        const char* env = std::getenv("EOS_SEEN_SCENES");
        const bool live = !restore_frame && (script.empty() || env);  // (a replay repeats the recorded `sceneskip` steps and presses)
        const std::filesystem::path path = env ? std::filesystem::path(env) : report::data_dir() / "seen_scenes.txt";
        if (!seen_loaded_) {
            seen_loaded_ = true;
            std::ifstream f(path);
            for (std::string line; std::getline(f, line);) if (!line.empty()) seen_scenes_.insert(line);
        }
        const std::string& s = scene_key_.script;
        // (a scene's first lines are supervision_LoadStation: the request then reads type 9 while the scene still runs)
        const std::string name = s.rfind("request/6/", 0) == 0 ? s.substr(s.rfind('/') + 1)
                                 : s.rfind("request/9/", 0) == 0 ? scene_now_ : std::string();
        if (name != scene_now_) {
            if (!scene_now_.empty() && live && seen_scenes_.insert(scene_now_).second) {
                std::error_code ec;
                std::filesystem::create_directories(path.parent_path(), ec);
                std::ofstream(path, std::ios::app) << scene_now_ << '\n';
            }
            scene_now_ = name;
            scene_watch_ = false;
            if (s.rfind("request/4/", 0) == 0 || s.rfind("request/5/", 0) == 0 || s == "none") scene_told_ = false;  // (once a chain)
        }
        bool fast = cfie::scene_repeat > 0, dialogue = false;
        if (live) {
            bool skip = settings.skip_seen_scenes && !name.empty() && !scene_watch_ && seen_scenes_.count(name);
            if (skip && (player & ntr::KeyStart) && script.empty()) {
                scene_watch_ = true, skip = false;
                ui::push_toast({"info", "Watching the scene", "It plays as usual.", std::chrono::seconds(2)});
            }
            bool menu = false;
            for (int i = 0; skip && i < 20; i++) {
                const uint32_t w = eos::native_ui::window_list + i * eos::native_ui::window_stride;
                if (!runtime_->peek8(w + 0xB6)) continue;
                const uint32_t fn = runtime_->peek32(w);
                switch (eos::native_ui::window_kind(fn)) {
                case eos::native_ui::Kind::Dialogue: dialogue |= runtime_->peek32(runtime_->peek32(w + 12) + 4) == 2; break;
                case eos::native_ui::Kind::Portrait: case eos::native_ui::Kind::Text: case eos::native_ui::Kind::Passive:
                case eos::native_ui::Kind::Alert: break;
                default:
                    if (fn == 0x022FF944) break;  // (the ov11 team-info box: display only; the same rule as eos_ground_repeat)
                    if (!menu && std::getenv("EOS_SCENE_TRACE") && scene_skip_)
                        std::fprintf(stderr, "SKIP f=%llu %s: window %d fn %08X waits for the player\n", (unsigned long long)frames_,
                                     name.c_str(), i, fn);
                    menu = true;
                }
            }
            fast = skip && !menu;
            const int repeat = fast ? kSceneRepeat : 0;
            if (repeat != cfie::scene_repeat) {
                cfie::scene_repeat = repeat;
                const std::string step = "sceneskip " + std::to_string(repeat);
                recorder.command(frames_ + 1, step);
                checkpoint_recorder_.command(frames_ + 1, step);
                if (compare_ || net_) compare_steps_.push_back(step);
            }
        }
        if (fast != scene_skip_) {
            scene_skip_ = fast;
            if (std::getenv("EOS_SCENE_TRACE"))
                std::fprintf(stderr, "SKIP f=%llu %s %s\n", (unsigned long long)frames_, name.c_str(), fast ? "on" : "off");
            if (audio_) SDL_ClearAudioStream(audio_);
            next_frame_ = std::chrono::steady_clock::now();  // (pace() starts again from now)
            emu_time_ = 0;
            if (fast && !scene_told_ && live) {
                scene_told_ = true;
                ui::push_toast({"info", "Skipping a scene you have seen", "Start: watch it (Settings > Game).", std::chrono::seconds(3)});
            }
        }
        if (live && fast && dialogue && frames_ % 2 == 0) b |= ntr::KeyA;
    }
    static constexpr int kSceneRepeat = 15;  // extra ground logic passes per frame while skipping (16 in all; 8 took 20% more frames)

    // Settings > Interface > Item details (item_info.hpp): while the bag list (or a shop/storage list) is drawn natively and its selected
    // row is the item whose short description the game read last, a panel with its details sits beside the list: to the right, else to
    // the left, where it covers no other native window and stays inside the window. Its font follows the list's (7.4 DS px rows).
    // The moves list's highlighted move (the row the game's arrow points at; its name, PP "n/m" and Ginseng "+n" read from the row) as
    // the details panel: numbers from the move table ([0x020AFFB0] + id * 26: power +0, type +2, category +3, PP +8, accuracy +0xA/+0xB
    // with the mode at +0xE as GetMoveActualAccuracy, hits +0xD, range text +0x15).
    std::string move_details(const eos::native_ui::Window& mv, const std::vector<std::string>& lines) {
        if (!mv.input_cursor.shown) return {};
        const auto runs = eos::native_ui::Snapshot::runs(mv);
        std::set<int> yset;
        for (const auto& r : runs) yset.insert(r.y);
        const std::vector<int> ys(yset.begin(), yset.end());
        size_t row = lines.size();
        for (size_t k = mv.row_line; k < ys.size() && k < lines.size(); ++k)
            if (std::abs(ys[k] - (mv.input_cursor.y - mv.y)) <= 6) { row = k; break; }
        if (row >= lines.size()) return {};
        const std::string& label = lines[row];
        eos::item_info::Move m;
        m.id = eos::item_info::move_by_name(label, item_text);
        if (m.id <= 0) return {};
        const uint32_t table = runtime_->peek32(0x020AFFB0);
        if (table < 0x02000000 || table >= 0x02400000) return {};
        const uint32_t e = table + uint32_t(m.id) * 26;
        m.power = int(runtime_->peek16(e)); m.type = int(runtime_->peek8(e + 2)); m.category = int(runtime_->peek8(e + 3));
        m.max_pp = int(runtime_->peek8(e + 8)); m.strikes = int(runtime_->peek8(e + 0xD)); m.range = int(runtime_->peek8(e + 0x15));
        const int a1 = int(runtime_->peek8(e + 0xA)), a2 = int(runtime_->peek8(e + 0xB)), mode = int(runtime_->peek8(e + 0xE));
        m.accuracy = mode == 0 ? a1 : mode == 0x63 ? (a1 == 0x7D ? a2 : a1 * a2 / 100) : 0;
        // (the row's "cur/max" PP, the last one in it; "+n" right after the name is a Ginseng boost)
        for (size_t at = label.rfind('/'); at != std::string::npos && at > 0 && at + 1 < label.size(); at = std::string::npos) {
            size_t b = at; while (b > 0 && std::isdigit((unsigned char)label[b - 1])) --b;
            if (b < at && std::isdigit((unsigned char)label[at + 1])) { m.pp = std::atoi(label.c_str() + b); m.max_pp = std::atoi(label.c_str() + at + 1); }
        }
        if (const size_t plus = label.find('+'); plus != std::string::npos && plus + 1 < label.size() && std::isdigit((unsigned char)label[plus + 1]))
            m.ginseng = std::atoi(label.c_str() + plus + 1);
        return eos::item_info::move_html(m, item_text);
    }

    void item_details(NativeUiMode mode, const ui::game_ui::Placement& l, const eos::native_ui::Window* lst, const ui::game_ui::Placement& cop,
                      const eos::native_ui::Window* cow, const ui::game_ui::Placement& adp, const eos::native_ui::Window* adw,
                      const ui::game_ui::Placement& mvp, const eos::native_ui::Window* mvw,
                      std::initializer_list<const ui::game_ui::Placement*> others,
                      const std::vector<ui::game_ui::Placement>& boxes) {
        ui::game_ui::Placement ip;
        std::string html;
        const eos::native_ui::Window* w = lst && l.valid ? lst : cow && cop.valid ? cow : adw && adp.valid ? adw : mvw && mvw->fn == 0x02030DDC && mvp.valid ? mvw : nullptr;
        const ui::game_ui::Placement& a = w == lst ? l : w == cow ? cop : w == adw ? adp : mvp;
        if (settings.item_info && mode == NativeUiMode::Supported && !settings.show_original && w && w->width > 0 && item_text.loaded()) {
            const auto lines = eos::native_ui::Snapshot::dialogue_lines(*w);
            // Items: the item whose short description the game read last, if the selected row shows its name. IQ skills (the advanced
            // menu, which shows no description): the skill whose name the selected row shows.
            const size_t row = w == adw ? size_t(w->row_line) + w->selected : 1 + size_t(w->selected);
            const std::string label = row < lines.size() ? lines[row] : std::string();
            if (w == mvw) {
                html = move_details(*mvw, lines);
            } else if (w == adw) {
                if (const int iq = eos::item_info::iq_skill(label, item_text); iq > 0) html = eos::item_info::iq_html(iq, item_text);
            } else {
                const auto info = eos::item_info::latest();
                std::string name = info.item > 0 ? eos::item_info::plain(item_text.raw(eos::item_info::kNameBase + uint32_t(info.item))) : "";
                while (!name.empty() && name.back() == ' ') name.pop_back();
                while (!name.empty() && name.front() == ' ') name.erase(name.begin());
                if (!name.empty() && label.find(name) != std::string::npos) html = eos::item_info::panel_html(info, item_text);
            }
            if (!html.empty()) {
                const float font = std::max(12.0f, 7.4f * a.w / float(w->width)), W = float(presenter_.layout_width()),
                            H = float(presenter_.layout_height()), gap = 14.0f;
                ip.w = std::max(a.w, font * 22.0f);
                ip.h = std::min(H - 8.0f, a.h);
                ip.y = std::clamp(a.y, 4.0f, std::max(4.0f, H - 4.0f - ip.h));
                ip.pad = font;  // (the panel's font size, px)
                const auto clear = [&](float x) {
                    if (x < 4.0f || x + ip.w > W - 4.0f) return false;
                    const auto hits = [&](const ui::game_ui::Placement& q) {
                        return q.valid && x < q.x + q.w && q.x < x + ip.w && ip.y < q.y + q.h && q.y < ip.y + ip.h;
                    };
                    // (the moves list's action menu may cover the panel: the panel stays put while it opens and closes)
                    for (const auto* q : others) if (q != &a && !(w == mvw && q == others.begin()[0]) && hits(*q)) return false;
                    for (const auto& q : boxes) if (hits(q)) return false;
                    return true;
                };
                // The menu columns put the game's one-line description box right of the list: the panel goes under it, in that column.
                for (const auto& q : boxes)
                    if (!ip.valid && q.valid && q.x >= a.x + a.w && q.y < a.y + a.h) {
                        const auto keep = ip;
                        ip.x = q.x, ip.w = q.w, ip.y = q.y + q.h + gap;
                        ip.h = std::min(H - 4.0f - ip.y, a.y + a.h - ip.y);  // (down to the list's bottom; taller for a long text)
                        if (ip.h >= font * 1.35f * 6.0f && clear(ip.x)) ip.valid = true;
                        else ip = keep;
                    }
                // Beside the list: as wide as the list, narrower where the window ends (down to about 14 letters a line).
                const float want = ip.w, least = font * 14.0f;
                if (!ip.valid) {
                    const float x = a.x + a.w + gap;
                    ip.w = std::min(want, W - 4.0f - x);
                    if (ip.w >= least && clear(x)) ip.x = x, ip.valid = true;
                }
                if (!ip.valid) {
                    ip.w = std::min(want, a.x - gap - 4.0f);
                    if (ip.w >= least && clear(a.x - gap - ip.w)) ip.x = a.x - gap - ip.w, ip.valid = true;
                }
                if (!ip.valid) html.clear();
            }
        }
        // The row moves a frame before the game reads the new item's description: the last panel stays meanwhile (no blink), up to
        // 10 frames while a list is still shown.
        if (ip.valid) item_last_ = ip, item_last_html_ = html, item_stale_ = 0;
        else if (w && item_last_.valid && settings.item_info && ++item_stale_ <= 10) ip = item_last_, html = item_last_html_;
        else item_last_.valid = false;
        ui::game_ui::set_item_info(ip, html);
    }
    ui::game_ui::Placement item_last_;
    std::string item_last_html_;
    int item_stale_ = 0;

    // Native panel placement. Shadow: beside the original two-row menu. Supported: where it was (the original is suppressed).
    // The original's rectangle on the window (the picture maps DS x -extra..256+extra, y 0..192, as in
    // under_window); the native copy is drawn beside it, to the right of it or else to its left.
    void place_native_ui() {
        ui::game_ui::Placement p;
        const auto* w = native_ui_snapshot_ ? native_ui_snapshot_->menu() : nullptr;
        // Guest screen 0 is engine A: physical top only while POWCNT1 bit 15 is set (the title/quiz screens swap it).
        // A window of the screen that single-screen play hides comes over the shown one when the scene's layout says so.
        // (`other=talk`: only the talk box and its portrait, e.g. the aura result line over the questionnaire's hidden help boxes)
        // A scene without a row (automatic) overlays too: its hidden screen's windows were lost otherwise, e.g. the save prompt
        // after the first night (M02A0113) on the black bottom screen while top-first play showed the black top one (user,
        // 2026-12-01). The scenes whose hidden windows must stay away (walking, dungeon, top menu) have `other=hide` rows.
        const bool overlay_hidden = !scene_row_ || scene_row_->other == eos::scene::Other::Overlay;
        const bool overlay_talk = scene_row_ && scene_row_->other == eos::scene::Other::Talk;
        const auto rect_for = [&](uint8_t guest, bool talk = false) {
            const bool top = runtime_->engine_a_on_top() == (guest == 0);
            // (a talk box while the camera moves in to one screen: laid out on that screen, not on the small picture it comes from)
            const auto of = [&](int screen) { return talk && !presenter_.scene_stacked() ? presenter_.target_rect_of_screen(screen) : presenter_.rect_of_screen(screen); };
            const auto* r = of(top ? 0 : 1);
            if (!r && (overlay_hidden || (talk && overlay_talk)) && presenter_.main_screen() >= 0) r = of(presenter_.main_screen());
            return r;
        };
        const auto* menu_rect = w ? rect_for(w->key.screen) : nullptr;
        const NativeUiMode ui_mode = native_ui_mode(settings);
        if (ui_mode != NativeUiMode::Off && (ui_mode == NativeUiMode::Shadow || ui_part(Part::Menus)) && w && !w->rows.empty() && w->width > 0 && w->height > 0 && menu_rect && menu_rect->h > 0) {
            const auto& view = *menu_rect;
            const float s = view.h / 192.0f, extra = (view.w / s - 256.0f) / 2.0f;
            p.valid = true; p.w = w->width * s; p.h = w->height * s; p.y = view.y + w->y * s;
            p.x = view.x + (w->x + extra) * s;
            if (ui_mode == NativeUiMode::Supported) {
                // The original window is suppressed (claimed_window), so the native panel takes its place exactly.
                // First flexible-layout test: 1.6x larger than the DS window, keeping its bottom-right corner.
                // The growth stops (down to 1.0 = the original rectangle) before the menu would cover another window of its screen.
                // (Checked where it ends up: a menu near the top is pushed down by the clamp below, onto the box under it.)
                float kGrow = 1.6f;
                // (A menu whose height cannot grow, e.g. a 4-row menu under a money box, still grows sideways: its text size follows
                // the width (game_ui), so it reads like the same menu with fewer rows.)
                const auto overlaps = [&](float g, float gv) {
                    const float gx = std::max(w->x - (g-1)*w->width, -extra), gy = std::max(w->y - (gv-1)*w->height, 0.0f), gw = w->width*g, gh = w->height*gv;
                    for (const auto& o : native_ui_snapshot_->windows)
                        if (&o != w && o.key.screen == w->key.screen && o.width > 0 && o.height > 0
                            && gx < o.x+o.width && o.x < gx+gw && gy < o.y+o.height && o.y < gy+gh) return true;
                    return false;
                };
                // (Never past the picture: a tall window such as Game Hints, 18 tiles of the screen's 24, would grow beyond it and be cut off.)
                kGrow = std::min(kGrow, std::max(1.0f, (192.0f - 8.0f) / float(w->height)));
                while (kGrow > 1.0f && overlaps(kGrow, kGrow)) kGrow = std::max(1.0f, kGrow - 0.1f);
                float kWide = std::min(1.6f, std::max(1.0f, (256.0f + 2*extra - 8.0f) / float(w->width)));
                while (kWide > kGrow && overlaps(kWide, kGrow)) kWide = std::max(kGrow, kWide - 0.1f);
                p.pad = 0; p.x -= (kWide - 1) * p.w; p.y -= (kGrow - 1) * p.h; p.w *= kWide; p.h *= kGrow;
                // stay on the menu's own screen, with room above and below for the panel's rim, which is drawn outside it (the title's
                // eight-entry "Other" menu lost its top rim)
                const float rim = view.h * 0.016f;
                p.x = std::max(p.x, view.x); p.y = std::max(p.y, view.y + rim);
                p.x = std::min(p.x, std::max(view.x, view.x + view.w - p.w)); p.y = std::min(p.y, std::max(view.y + rim, view.y + view.h - p.h - rim));
            } else {
                p.x += p.w + 12.0f;
                if (p.x + p.w > presenter_.layout_width()) p.x = std::max(0.0f, view.x + (w->x + extra) * s - p.w - 12.0f);
            }
        }
        ui::game_ui::PortraitView pv;
        const auto* pw = native_ui_snapshot_ && ui_part(Part::Portrait) ? native_ui_snapshot_->portrait() : nullptr;
        // The loading frame (state 2) already carries the new portrait's parameters: the port reads the picture from the ROM itself, so
        // it shows the new speaker at once (holding the previous one showed the old face under the new name tag for a frame).
        const auto* pchg = native_ui_snapshot_ && ui_part(Part::Portrait) ? native_ui_snapshot_->portrait_changing() : nullptr;
        if (!pw && pchg && pchg->state == 2) pw = pchg;
        if (pw && pw->key.screen == 1 && !sub_screen_) pw = nullptr;  // (screen-1 windows stay original then: not claimed)
        if (pchg && pchg->key.screen == 1 && !sub_screen_) pchg = nullptr;
        if (const auto* pr = pw ? rect_for(pw->key.screen,true) : nullptr; pr && pr->h > 0) {
            if (const auto key = portraits.resolve(pw->portrait,pw->expression,pw->portrait_try_flip,pw->portrait_allow_default)) {
                if (portraits_sent_.insert(*key).second)
                    if (const auto* rgba = portraits.rgba(*key)) ui::set_portrait_image(*key, rgba->data());
                const float s = pr->h / 192.0f, extra = (pr->w / s - 256.0f) / 2.0f;
                pv.valid = true; pv.key = *key;
                pv.place.w = pw->width * s; pv.place.h = pw->height * s; pv.place.y = pr->y + pw->y * s; pv.place.x = pr->x + (pw->x + extra) * s;
            }
        }
        // Closing frame (or a loading frame whose picture does not resolve) of the same portrait window: keep the previous picture
        // (the talk box stays where it is).
        if (!pv.valid && pchg && last_portrait_.valid && last_portrait_window_ == pchg->key) pv = last_portrait_;
        last_portrait_ = pv; last_portrait_window_ = pw ? pw->key : pchg ? pchg->key : eos::native_ui::Key{};
        ui::game_ui::Placement d;
        const auto* dlg = native_ui_snapshot_ && ui_part(Part::Dialogue) ? native_ui_snapshot_->dialogue() : nullptr;
        if (dlg && dlg->key.screen == 1 && !sub_screen_) dlg = nullptr;
        const auto* dlg_rect = dlg ? rect_for(dlg->key.screen,true) : nullptr;
        // (Settings > Interface > Talk box size: the text is re-wrapped to the box; over one screen the box keeps the game's size)
        const float size = std::clamp(settings.talk_size, 100, 150) / 100.0f, grow = 1.12f * size;
        const float win_w = float(presenter_.layout_width()), win_h = float(presenter_.layout_height());
        const bool framed = dlg_rect && dlg_rect->h > 0 && !dlg->frameless;
        eos::menu_layout::SideTalk talk_side;
        bool talk_held = false;
        if (presenter_.pair_stacked()) {
            talk_side = eos::menu_layout::side_talk(presenter_.stacked_full_width(), size, win_w, win_h);
            const bool black = presenter_.screen_blank(0) && presenter_.screen_blank(1);
            if (presenter_.scene_stacked()) {
                talk_held = eos::menu_layout::hold_talk(talk_aside_, talk_side.fits, framed, stacked_settled_, black);
                talk_aside_ = eos::menu_layout::keep_aside(talk_aside_, true, talk_side.fits, framed && stacked_settled_, black);
            } else {
                talk_aside_ = talk_side.fits;  // (the Stacked window layout: the room is kept all the time, nothing jumps)
            }
            presenter_.set_scene_aside(talk_aside_ ? talk_side.picture_x : -1);
            if (dlg) dlg_rect = rect_for(dlg->key.screen,true);
        }
        if (talk_held) pv.valid = false;
        if (!talk_held && dlg_rect && dlg_rect->h > 0) {
            // Talk box (the original is suppressed): anchored to the bottom (or top) of its screen's picture, a little larger than the DS box and
            // centred; with a portrait, the portrait becomes a cut-in at its left end (the pair is centred together).
            // (two screens stacked: beside the pair where there is room, else the normal box on its screen)
            auto view = *dlg_rect;
            const bool stacked = presenter_.scene_stacked() || settings.layout.layout == video::Layout::Stacked;
            if (stacked) {
                const auto f = eos::menu_layout::full_view({view.x, view.y, view.w, view.h}, win_w, win_h);
                view.x = f.x; view.y = f.y; view.w = f.w; view.h = f.h;
            }
            const float s = view.h / 192.0f, margin = std::max(12.0f, view.h * 0.055f);  // (room for the slanted layers)
            // (only the part of the picture inside the window: a wide picture can be cropped at the sides)
            const float vx = std::max(view.x, 0.0f), vw = std::min(view.x + view.w, float(presenter_.layout_width())) - vx;
            d.valid = true; d.h = dlg->height * s * grow;
            if (dlg->frameless) {  // narration without a frame: plain text at the game's own place (screen centre)
                const float extra = (view.w / s - 256.0f) / 2.0f;
                d.w = dlg->width * s; d.h = dlg->height * s; d.x = view.x + (dlg->x + extra) * s; d.y = view.y + dlg->y * s;
            } else if (talk_aside_ && presenter_.pair_stacked()) {
                const float slide = presenter_.scene_stacked() ? eos::menu_layout::slide_in(presenter_.stacked_rect().x, presenter_.stacked_rect().w,
                                                                                           talk_side.picture_x, presenter_.stacked_width()) : 0;
                d.x = talk_side.box.x + slide; d.y = talk_side.box.y; d.w = talk_side.box.w; d.h = talk_side.box.h; d.ds = talk_side.ds;
                if (pv.valid) {
                    pv.cutin = false;
                    pv.place.x = talk_side.face.x + slide; pv.place.y = talk_side.face.y; pv.place.w = talk_side.face.w; pv.place.h = talk_side.face.h;
                }
            } else if (!stacked || !(presenter_.screen_blank(0) && presenter_.screen_blank(1))) {
                const auto& own = *dlg_rect;  // (the game's own screen, also in a stacked pair: it hides what the DS box hid)
                bool named = false;  // (the colon icon after a speaker's name: game_ui puts the name in a tag above the box)
                for (const auto& icon : dlg->text.icons) named |= icon.index == 0x3C;
                const auto over = eos::menu_layout::talk_over({own.x, own.y, own.w, own.h}, dlg->x, dlg->y, dlg->width, dlg->height, pv.valid, named, size);
                d.x = over.box.x; d.y = over.box.y; d.w = over.box.w; d.h = over.box.h; d.ds = over.ds; d.slim = true;
                if (pv.valid) {
                    pv.cutin = true;
                    pv.place.x = over.face.x; pv.place.y = over.face.y; pv.place.w = over.face.w; pv.place.h = over.face.h;
                }
            } else {  // (stacked over black screens: centred at the bottom, as large as over one screen)
                const float cut = pv.valid ? d.h * 1.5f : 0.0f, reserve = cut * 0.95f;
                const float group = std::min(vw - 2 * margin, dlg->width * s * grow + reserve);
                d.slim = true;
                d.h *= ui::game_ui::kSlimTalk;
                d.x = vx + (vw - group) / 2 + reserve; d.w = group - reserve; d.y = win_h - win_h * 0.012f - d.h;
                if (pv.valid) {
                    const float slim_cut = d.h * 1.45f;
                    pv.cutin = true;
                    pv.place.w = pv.place.h = slim_cut; pv.place.x = d.x - slim_cut * 0.95f; pv.place.y = d.y + d.h - slim_cut;
                }
            }
        }
        // A menu over a bottom talk box (the questionnaire's answers, Yes/No) ends above it: the native talk box is larger than the
        // game's (Talk box size), so the menu at the game's place could reach into it.
        if (p.valid && d.valid && !dlg->frameless && d.y > p.y && p.y + p.h > d.y - 4)
            p.y = std::max(menu_rect->y, d.y - 4 - p.h);
        // A menu the game lines up with its talk box's right edge (the questionnaire's answers, Yes/No over a question) keeps that edge
        // on the native talk box (user, 2026-11-27: the answers moved about with their length): it grows to the left, and where the
        // picture ends it is narrower instead of moving right.
        if (p.valid && d.valid && !dlg->frameless && w && w->key.screen == dlg->key.screen && d.y > p.y
            && std::abs(int(w->x + w->width) - int(dlg->x + dlg->width)) <= 8) {
            const float right = d.x + d.w, left = std::max(menu_rect->x, 0.0f);
            p.x = std::max(left, right - p.w);
            p.w = right - p.x;
            p.y = std::max(menu_rect->y, d.y - 4 - p.h);
        }
        ui::game_ui::Placement l;
        const auto* lst = native_ui_snapshot_ && ui_part(Part::Bag) ? native_ui_snapshot_->list() : nullptr;
        const auto* lst_rect = lst ? rect_for(lst->key.screen) : nullptr;
        if (lst_rect && lst_rect->h > 0) {
            const auto& view = *lst_rect;
            const float s = view.h / 192.0f, extra = (view.w / s - 256.0f) / 2.0f;
            l.valid = true; l.w = lst->width * s; l.h = lst->height * s; l.y = view.y + lst->y * s; l.x = view.x + (lst->x + extra) * s;
        }
        std::vector<ui::game_ui::Placement> t;
        if (native_ui_snapshot_ && ui_part(Part::TextBoxes)) for (const auto* tb : native_ui_snapshot_->textboxes()) {
            ui::game_ui::Placement q;
            const auto* tb_rect = rect_for(tb->key.screen);
            if (tb_rect && tb_rect->h > 0) {
                const float s = tb_rect->h / 192.0f, extra = (tb_rect->w / s - 256.0f) / 2.0f;
                q.valid = true; q.w = tb->width * s; q.h = tb->height * s; q.y = tb_rect->y + tb->y * s; q.x = tb_rect->x + (tb->x + extra) * s;
            }
            t.push_back(q);
        }
        // Over stacked screens the talk box is much larger than the game's: its boxes under it (the footprint quiz's answers) move up.
        if (d.valid && d.slim && presenter_.pair_stacked()) {
            std::vector<eos::menu_layout::Box> under;
            for (const auto& q : t) if (q.valid) under.push_back({q.x, q.y, q.w, q.h});
            const float lift = eos::menu_layout::lift_above(under, {d.x, d.y, d.w, d.h}, d.h * 0.3f);
            for (auto& q : t) q.y -= lift;
        }
        ui::game_ui::Placement mvp;
        const auto* mvw = native_ui_snapshot_ && ui_part(Part::Moves) ? native_ui_snapshot_->moves() : nullptr;
        if (const auto* mr = mvw ? rect_for(mvw->key.screen) : nullptr; mr && mr->h > 0) {
            const float s = mr->h / 192.0f, extra = (mr->w / s - 256.0f) / 2.0f;
            mvp.valid = true; mvp.w = mvw->width * s; mvp.h = mvw->height * s; mvp.y = mr->y + mvw->y * s; mvp.x = mr->x + (mvw->x + extra) * s;
        }
        ui::game_ui::Placement cop;
        const auto* cow = native_ui_snapshot_ && ui_part(Part::Collection) ? native_ui_snapshot_->collection() : nullptr;
        if (const auto* cr = cow ? rect_for(cow->key.screen) : nullptr; cr && cr->h > 0) {
            const float s = cr->h / 192.0f, extra = (cr->w / s - 256.0f) / 2.0f;
            cop.valid = true; cop.w = cow->width * s; cop.h = cow->height * s; cop.y = cr->y + cow->y * s; cop.x = cr->x + (cow->x + extra) * s;
        }
        std::array<ui::game_ui::Placement, eos::native_ui::kRichPanels> rmp;
        const auto rmw = native_ui_snapshot_ && ui_part(Part::RichMenus) ? native_ui_snapshot_->rich_menus() : std::vector<const eos::native_ui::Window*>{};
        for (size_t k = 0; k < rmw.size(); ++k) if (const auto* rr = rect_for(rmw[k]->key.screen); rr && rr->h > 0) {
            const float s = rr->h / 192.0f, extra = (rr->w / s - 256.0f) / 2.0f;
            auto& q = rmp[k];
            q.valid = true; q.w = rmw[k]->width * s; q.h = rmw[k]->height * s; q.y = rr->y + rmw[k]->y * s; q.x = rr->x + (rmw[k]->x + extra) * s;
        }
        const bool any_rich = std::any_of(rmp.begin(), rmp.end(), [](const ui::game_ui::Placement& q) { return q.valid; });
        ui::game_ui::Placement adp;
        const auto* adw = native_ui_snapshot_ && ui_part(Part::Advanced) ? native_ui_snapshot_->advanced() : nullptr;
        if (const auto* ar = adw ? rect_for(adw->key.screen) : nullptr; ar && ar->h > 0) {
            const float s = ar->h / 192.0f, extra = (ar->w / s - 256.0f) / 2.0f;
            adp.valid = true; adp.w = adw->width * s; adp.h = adw->height * s; adp.y = ar->y + adw->y * s; adp.x = ar->x + (adw->x + extra) * s;
        }
        ui::game_ui::Placement alp;
        const auto* alw = native_ui_snapshot_ && ui_part(Part::Alert) ? native_ui_snapshot_->alert() : nullptr;
        if (const auto* ar = alw ? rect_for(alw->key.screen) : nullptr; ar && ar->h > 0) {
            const float s = ar->h / 192.0f, extra = (ar->w / s - 256.0f) / 2.0f;
            alp.valid = true; alp.w = alw->width * s; alp.h = alw->height * s; alp.y = ar->y + alw->y * s; alp.x = ar->x + (alw->x + extra) * s;
        }
        ui::game_ui::set_alert_placement(alp);
        // Custom menu layout (menu_layout.hpp): while a menu is open its screen's native windows are spread in columns over the
        // whole window (menus | list | boxes) over a dimmed picture. Not with a battle log or a name-entry keyboard (laid out as one
        // piece), not beside a talk box unless a list is open (a shop: the columns end above the talk box), and only where they
        // fit (else the game's places above stay).
        // The job lists (the guild's boards, the accepted jobs) and the Recycle Shop's item list show their details (the Job
        // Summary of the highlighted job; the item name, Trade Requirement and Info) on the other DS screen, which single-screen
        // play hides: copies go beside the list (user, 2026-12-04, 2026-12-07; arranged below, instead of the menu columns).
        // Presentation only. EOS_NO_JOB_SUMMARY=1 (testing): none.
        std::vector<const eos::native_ui::Window*> side;
        const eos::native_ui::Window* job = nullptr;
        const eos::native_ui::Window* side_list = nullptr;  // (the list they belong to: its screen's windows are arranged with them)
        if (ui_mode == NativeUiMode::Supported && !settings.show_original && settings.layout.layout == video::Layout::Single
            && ui_part(Part::TextBoxes) && native_ui_snapshot_ && !std::getenv("EOS_NO_JOB_SUMMARY")) {
            if (cow && cop.valid) { job = native_ui_snapshot_->job_summary(); if (job) side = {job}, side_list = cow; }
            if (side.empty() && !runtime_->overlay_loaded(29)) {
                if (lst && l.valid) side_list = lst;
                else if (adw && adp.valid) side_list = adw;
                else if (w && p.valid) side_list = w;
                else if (!rmw.empty() && rmp[0].valid) side_list = rmw[0];
                if (side_list) side = native_ui_snapshot_->side_boxes();
                // A team member's summary belongs to a team list: not beside the command menu alone (Chimecho's "Members / Info /
                // Cancel"), and not over the moves view, whose details panel stands where it would go.
                if (!side.empty() && side.front()->side_merged && ((!(lst && l.valid) && !(adw && adp.valid) && !(cow && cop.valid) && rmw.empty()) || (mvw && mvp.valid)))
                    side.clear();
            }
        }
        if (!side.empty() && (side.size() > ui::game_ui::kSideBoxes
                              || presenter_.rect_of_screen(runtime_->engine_a_on_top() == (side.front()->key.screen == 0) ? 0 : 1))) {
            side.clear(); job = nullptr;
        }
        // The dungeon menu (X; user, 2026-11-29): the character is in the middle of the screen, so the menu opens there: the menu in
        // the middle with the area name over it, the team info box at the bottom middle, the HUD (cards, map) left as always and the
        // mission tracker in the right column (team_update fills it). Matched by the game's places (menu at DS 16,16, team info box
        // 224x48, area name box 16 high) in a dungeon with nothing else open.
        bool dungeon_menu = false;
        tracker_box_ = {};
        {
            using eos::native_ui::Kind;
            const auto tbs = native_ui_snapshot_ && ui_part(Part::TextBoxes) ? native_ui_snapshot_->textboxes() : std::vector<const eos::native_ui::Window*>{};
            int info = -1, name = -1;
            for (size_t k = 0; k < tbs.size() && k < t.size(); ++k) {
                if (tbs[k]->width == 224 && tbs[k]->height == 48) info = int(k);
                else if (tbs[k]->height == 16) name = int(k);
            }
            const auto* mr = w ? rect_for(w->key.screen) : nullptr;
            // (the menu closes a frame before its boxes: that frame keeps the layout, so the boxes do not jump to the game's places)
            const bool x_menu = w && p.valid && w->kind == Kind::ParentMenu && w->x == 16 && w->y == 16;
            const auto* br = info >= 0 ? rect_for(tbs[size_t(info)]->key.screen) : nullptr;
            if (!x_menu && !w && br) mr = br;
            if (ui_mode == NativeUiMode::Supported && !settings.show_original && runtime_->overlay_loaded(29) && (x_menu || (!w && name >= 0)) && mr && mr->h > 0
                && info >= 0 && tbs.size() <= 2 && !l.valid && !mvp.valid
                && !cop.valid && !any_rich && !adp.valid && !alp.valid && !d.valid && !std::getenv("EOS_NO_DUNGEON_MENU_LAYOUT")) {
                dungeon_menu = true;
                const float W = float(presenter_.layout_width()), H = float(presenter_.layout_height());
                const float s = mr->h / 192.0f, m = H * 0.02f;
                const float left = std::max({hud_column_, hud_cards_box_.right(), hud_map_box_.right()}) + m;
                const float right = W - left;  // (the middle: between the HUD column and as much room on the right)
                const float cx = W / 2;
                auto& ib = t[size_t(info)];
                float iw = tbs[size_t(info)]->width * s, ih = tbs[size_t(info)]->height * s;
                if (iw > right - left) { ih *= (right - left) / iw; iw = right - left; }
                ib.w = iw; ib.h = ih; ib.x = std::clamp(cx - iw / 2, left, std::max(left, right - iw)); ib.y = mr->y + mr->h - m - ih;
                // (the area name box is not drawn: the tracker's header names the dungeon)
                if (name >= 0) t[size_t(name)].valid = false;
                if (x_menu) {
                    p.w = w->width * s; p.h = w->height * s;
                    const float top = mr->y + m, bottom = ib.y - 2 * m;
                    p.x = cx - p.w / 2; p.y = std::max(top, top + (bottom - top - p.h) / 2);
                    // (the tracker: right of the menu, about a quarter of the window wide, above the info box)
                    const float tw = std::min(W - (p.x + p.w) - 2 * m, std::max(left - 2 * m, W * 0.24f));
                    const float ty = hud_cards_box_.w > 0 ? hud_cards_box_.y : mr->y + m;
                    if (tw > 0) tracker_box_ = {W - m - tw, ty, tw, std::max(0.0f, ib.y - m - ty)};
                    last_tracker_box_ = tracker_box_;
                } else {
                    tracker_box_ = last_tracker_box_;  // (closing: the tracker goes with the boxes, a frame later than the menu)
                }
            }
        }
        // Other dungeon menus that open alone (Others, the team member's submenu, ...): in the middle too, scaled down to fit between
        // the HUD columns, so they never cover the cards or the map.
        if (!dungeon_menu && ui_mode == NativeUiMode::Supported && !settings.show_original && runtime_->overlay_loaded(29) && w && p.valid
            && !l.valid && !mvp.valid && !cop.valid && !any_rich && !adp.valid && !alp.valid && !d.valid && !pv.valid
            && std::none_of(t.begin(), t.end(), [](const ui::game_ui::Placement& q) { return q.valid; }) && hud_cards_box_.w > 0
            && !std::getenv("EOS_NO_DUNGEON_MENU_LAYOUT")) {
            const float W = float(presenter_.layout_width()), H = float(presenter_.layout_height()), m = H * 0.02f;
            const float left = std::max({hud_column_, hud_cards_box_.right(), hud_map_box_.right()}) + m;
            const float room_w = W - 2 * left, room_h = H - 2 * m;
            const auto* mr = rect_for(w->key.screen);
            if (room_w > 0 && mr && mr->h > 0 && w->width > 0 && w->height > 0) {
                const float s = mr->h / 192.0f;  // (the X menu's scale: the game's size on the picture, not the grown lone menu)
                const float k = std::min({1.0f, room_w / (w->width * s), room_h / (w->height * s)});
                p.w = w->width * s * k; p.h = w->height * s * k; p.pad = 0;
                p.x = W / 2 - p.w / 2; p.y = H / 2 - p.h / 2;
                dungeon_menu = true;  // (no columns for it either)
            }
        }
        bool backdrop = false;
        // (the dungeon moves list keeps the game's places: in columns it moved aside for its action menu and jumped back when that
        // closed, for the frames before Info opened)
        const bool keep_moves = mvw && mvw->fn == 0x02030DDC && mvp.valid && runtime_->overlay_loaded(29);
        // (and smaller, user 2026-11-29: the list, its help box and its action menu at 3/4 of the picture's scale; the list and the move
        // details panel beside it (item_details: as wide as the list or 22 letters, from the list's width) centred as a pair between
        // the HUD column and the window's right edge)
        if (keep_moves && ui_mode == NativeUiMode::Supported && !settings.show_original && mvw->width > 0) {
            constexpr float k = 0.75f;
            const float W = float(presenter_.layout_width()), m = float(presenter_.layout_height()) * 0.02f, gap = 14.0f;
            const float left = std::max({hud_column_, hud_cards_box_.right(), hud_map_box_.right()}) + m, right = W - m;
            const float mw = mvp.w * k, mh = mvp.h * k;
            const float font = std::max(12.0f, 7.4f * mw / float(mvw->width)), iw = settings.item_info ? std::max(mw, font * 22.0f) : 0.0f;
            const float total = mw + (iw > 0 ? gap + iw : 0.0f);
            mvp.x = std::clamp(W / 2 - total / 2, left, std::max(left, right - total));
            mvp.w = mw; mvp.h = mh; mvp.pad *= k;
            if (d.valid && !pv.valid) {  // (the help box under the list: smaller, centred, its bottom kept)
                const float bottom = d.y + d.h;
                d.w *= k; d.h *= k; d.x = W / 2 - d.w / 2; d.y = bottom - d.h;
            }
            if (p.valid) {  // (the action menu: over the details panel's left side, level with the list's top)
                p.w *= k; p.h *= k; p.pad *= k;
                p.x = std::min(mvp.x + mw + gap, W - m - p.w); p.y = mvp.y;
            }
        }
        if (side.empty() && !dungeon_menu && !keep_moves && ui_mode == NativeUiMode::Supported && settings.native_parts.menu_columns && !settings.show_original && !alp.valid
            && !std::getenv("EOS_NO_MENU_COLUMNS")) {
            struct Slot { const eos::native_ui::Window* w; ui::game_ui::Placement* pl; eos::menu_layout::Column c; };
            std::vector<Slot> slots;
            const auto add = [&](const eos::native_ui::Window* win, ui::game_ui::Placement* pl, eos::menu_layout::Column c) {
                if (!win || !pl->valid) return;
                for (const auto& o : slots) if (o.w == win) return;  // (a rich menu is also the menu)
                slots.push_back({win, pl, c});
            };
            using eos::menu_layout::Column;
            add(lst, &l, Column::List); add(mvw, &mvp, Column::List); add(cow, &cop, Column::List);
            for (size_t k = 0; k < rmw.size(); ++k) add(rmw[k], &rmp[k], Column::List);
            add(adw, &adp, Column::List);
            add(w, &p, Column::Menu);
            const auto tbs = native_ui_snapshot_ && ui_part(Part::TextBoxes) ? native_ui_snapshot_->textboxes() : std::vector<const eos::native_ui::Window*>{};
            bool keyboard = false;
            for (size_t k = 0; k < tbs.size() && k < t.size(); ++k) { keyboard |= tbs[k]->interactive; add(tbs[k], &t[k], Column::Info); }
            const bool list_open = std::any_of(slots.begin(), slots.end(), [](const Slot& o) { return o.c == Column::List; });
            // (a lone menu is a prompt of something else, e.g. the title's New Game menu a frame before its help box: game's place)
            const bool lone = slots.size() < 2 && !list_open && !menu_columns_;
            const bool talk = d.valid && !dlg->frameless;
            const auto* view = slots.empty() ? nullptr : rect_for(slots.front().w->key.screen);
            bool same = view != nullptr;
            for (const auto& o : slots) same = same && rect_for(o.w->key.screen) == view;
            const bool talk_top = talk && view && d.y < view->y + view->h / 2;
            if (std::getenv("EOS_MENU_COLUMNS_TRACE") && !lone && !(same && !keyboard && (!talk || (list_open && !talk_top))))
                std::fprintf(stderr, "MENUCOL f=%llu skip n=%zu same=%d keyboard=%d talk=%d list=%d talk_top=%d\n", (unsigned long long)frames_,
                             slots.size(), int(same), int(keyboard), int(talk), int(list_open), int(talk_top));
            if (!lone && same && !keyboard && (!talk || (list_open && !talk_top)) && !(d.valid && dlg->frameless)) {
                std::vector<eos::menu_layout::Item> items;
                for (const auto& o : slots) items.push_back({o.c, {float(o.w->x), float(o.w->y), float(o.w->width), float(o.w->height)}});
                float bottom = 0;
                if (talk) bottom = pv.valid && pv.cutin ? std::min(d.y, pv.place.y) : d.y;
                const auto r = eos::menu_layout::arrange(items, {view->x, view->y, view->w, view->h},
                                                         float(presenter_.layout_width()), float(presenter_.layout_height()), bottom,
                                                         menu_columns_);
                if (std::getenv("EOS_MENU_COLUMNS_TRACE")) {
                    std::fprintf(stderr, "MENUCOL f=%llu %s n=%zu talk=%d bottom=%.0f view=%.0f,%.0f,%.0fx%.0f scale=%.2f:",
                                 (unsigned long long)frames_, r.columns ? "columns" : "places", slots.size(), int(talk), bottom,
                                 view->x, view->y, view->w, view->h, r.scale);
                    for (const auto& o : slots) std::fprintf(stderr, " %s:%d,%d,%dx%d", eos::native_ui::kind_name(o.w->kind), o.w->x, o.w->y, o.w->width, o.w->height);
                    std::fputc('\n', stderr);
                }
                if (r.columns) {
                    for (size_t i = 0; i < slots.size(); ++i) {
                        auto& q = *slots[i].pl;
                        q.x = r.boxes[i].x; q.y = r.boxes[i].y; q.w = r.boxes[i].w; q.h = r.boxes[i].h; q.pad = 0;
                    }
                    backdrop = true;
                }
            }
        }
        // The team cards stay in view (user, 2026-11-29): windows opened over them (the dungeon's X menu, the moves list, ...) move right of
        // them or below them, pushing the windows they meet, when everything still fits (menu_layout::clear_of). The talk box,
        // portrait and battle log stay; where nothing fits, team_update moves the cards to a free place instead.
        if (hud_cards_box_.w > 0 || hud_map_box_.w > 0) {
            std::vector<ui::game_ui::Placement*> pls = {&p, &l, &mvp, &cop, &adp};
            for (auto& q : rmp) pls.push_back(&q);
            for (auto& q : t) pls.push_back(&q);
            if (!pv.valid) pls.push_back(&d);  // (a box without a speaker, e.g. the moves list's help, moves; a talk box with its portrait stays)
            const size_t movable_n = pls.size();
            ui::game_ui::Placement pvp = pv.valid ? pv.place : ui::game_ui::Placement{};
            pvp.valid = pv.valid;
            if (pv.valid) pls.push_back(&d);
            pls.push_back(&pvp); pls.push_back(&alp);
            std::vector<eos::menu_layout::Box> boxes;
            std::vector<bool> movable;
            for (size_t k = 0; k < pls.size(); ++k) {
                const auto& q = *pls[k];
                boxes.push_back(q.valid ? eos::menu_layout::Box{q.x, q.y, q.w, q.h} : eos::menu_layout::Box{});
                movable.push_back(k < movable_n);
            }
            const auto& c = hud_cards_box_;
            const float sh = float(presenter_.layout_height());
            if (c.w > 0 && eos::menu_layout::clear_of(boxes, movable, {c.x, c.y, c.w, c.h}, float(presenter_.layout_width()), sh, sh * 0.012f, sh * 0.01f))
                for (size_t k = 0; k < movable_n; ++k) if (pls[k]->valid) pls[k]->x = boxes[k].x, pls[k]->y = boxes[k].y, pls[k]->w = boxes[k].w, pls[k]->h = boxes[k].h;
            // (the map too, so it stays in view under menus: windows move right of it where they fit)
            const auto& mb = hud_map_box_;
            if (mb.w > 0 && eos::menu_layout::clear_of(boxes, movable, {mb.x, mb.y, mb.w, mb.h}, float(presenter_.layout_width()), sh, sh * 0.012f, sh * 0.01f))
                for (size_t k = 0; k < movable_n; ++k) if (pls[k]->valid) pls[k]->x = boxes[k].x, pls[k]->y = boxes[k].y, pls[k]->w = boxes[k].w, pls[k]->h = boxes[k].h;
        }
        // The list's screen keeps the game's relative places (list, hint box, the actions over it), scaled as a whole so that the
        // other screen's boxes (in their own places among themselves) fit at its right, clear of the HUD column and a talk box.
        std::array<ui::game_ui::SideBox, ui::game_ui::kSideBoxes> beside{};
        ui::game_ui::PortraitView side_pv;
        ui::game_ui::Placement side_panel;
        if (!side.empty()) {
            struct Slot { const eos::native_ui::Window* w; ui::game_ui::Placement* pl; };
            std::vector<Slot> slots;
            const auto add = [&](const eos::native_ui::Window* win, ui::game_ui::Placement* pl) {
                if (!win || !pl->valid || win->key.screen != side_list->key.screen) return;
                for (const auto& o : slots) if (o.w == win) return;  // (a rich menu is also the menu)
                slots.push_back({win, pl});
            };
            add(cow, &cop); add(lst, &l); add(mvw, &mvp); add(adw, &adp);
            for (size_t k = 0; k < rmw.size(); ++k) add(rmw[k], &rmp[k]);
            add(w, &p);
            const auto tbs = ui_part(Part::TextBoxes) ? native_ui_snapshot_->textboxes() : std::vector<const eos::native_ui::Window*>{};
            for (size_t k = 0; k < tbs.size() && k < t.size(); ++k) add(tbs[k], &t[k]);
            std::vector<eos::menu_layout::Box> ds;
            for (const auto& o : slots) ds.push_back({float(o.w->x), float(o.w->y), float(o.w->width), float(o.w->height)});
            const float W = float(presenter_.layout_width()), H = float(presenter_.layout_height());
            const float left = hud_cards_box_.w > 0 || hud_map_box_.w > 0 ? std::max({hud_column_, hud_cards_box_.right(), hud_map_box_.right()}) : 0.0f;
            float bottom = H;
            if (d.valid && !dlg->frameless && d.y > H / 2) bottom = pv.valid && pv.cutin ? std::min(d.y, pv.place.y) : d.y;
            float x0 = float(side.front()->x), y0 = float(side.front()->y), x1 = x0, y1 = y0;
            for (const auto* o : side)
                x0 = std::min(x0, float(o->x)), y0 = std::min(y0, float(o->y)), x1 = std::max(x1, float(o->x + o->width)), y1 = std::max(y1, float(o->y + o->height));
            const eos::native_ui::Window* face = nullptr;  // (a portrait on the boxes' screen belongs to them)
            for (const auto& o : native_ui_snapshot_->windows)
                if (!job && ui_part(Part::Portrait) && o.kind == eos::native_ui::Kind::Portrait && o.key.screen == side.front()->key.screen && o.portrait_asset_candidate) face = &o;
            const auto r = eos::menu_layout::beside_summary(ds, x1 - x0, y1 - y0, {left, 0, W - left, bottom}, H / 192.0f);
            if (r.ok) {
                for (size_t k = 0; k < slots.size(); ++k) {
                    auto& q = *slots[k].pl;
                    q.x = r.boxes[k].x; q.y = r.boxes[k].y; q.w = r.boxes[k].w; q.h = r.boxes[k].h; q.pad = 0; q.outside = true;
                }
                for (size_t k = 0; k < side.size(); ++k) {
                    const auto* o = side[k];
                    beside[k].place = {true, r.summary.x + (o->x - x0) * r.scale, r.summary.y + (o->y - y0) * r.scale, o->width * r.scale, o->height * r.scale, 0, true};
                    beside[k].window = std::shared_ptr<const eos::native_ui::Window>(native_ui_snapshot_, o);
                    beside[k].palette = native_ui_snapshot_->palette_of(*o);
                }
                if (side.front()->side_merged) side_panel = {true, r.summary.x, r.summary.y, r.summary.w, r.summary.h, 0, true};
                if (const auto key = face ? portraits.resolve(face->portrait, face->expression, face->portrait_try_flip, face->portrait_allow_default) : std::nullopt) {
                    if (portraits_sent_.insert(*key).second)
                        if (const auto* rgba = portraits.rgba(*key)) ui::set_portrait_image(*key, rgba->data());
                    side_pv.valid = true; side_pv.key = *key;
                    side_pv.place = {true, r.summary.x + (face->x - x0) * r.scale, r.summary.y + (face->y - y0) * r.scale, face->width * r.scale, face->height * r.scale, 0, false};
                }
                backdrop = true;
            }
        }
        if (std::getenv("EOS_JOB_SUMMARY_TRACE") && cow) {  // testing: each frame with a collection list: the summary beside it
            if (job && beside[0].place.valid)
                std::fprintf(stderr, "JOBSUM f=%llu shown glyphs=%zu at=%.0f,%.0f,%.0fx%.0f list=%.0f,%.0f,%.0fx%.0f\n", (unsigned long long)frames_,
                             job->text.glyphs.size(), beside[0].place.x, beside[0].place.y, beside[0].place.w, beside[0].place.h, cop.x, cop.y, cop.w, cop.h);
            else std::fprintf(stderr, "JOBSUM f=%llu none\n", (unsigned long long)frames_);
        }
        if (std::getenv("EOS_SIDE_BOXES_TRACE") && !job && beside[0].place.valid)  // testing: each frame with boxes beside a list
            std::fprintf(stderr, "SIDEBOX f=%llu shown boxes=%zu at=%.0f,%.0f\n", (unsigned long long)frames_, side.size(), beside[0].place.x, beside[0].place.y);
        ui::game_ui::set_side_boxes(beside, side_panel);
        ui::game_ui::set_side_portrait(side_pv);
        menu_columns_ = backdrop;
        // (no dimmed picture behind menus in a dungeon: the X menu has none, and switching between it and its submenus flashed)
        ui::game_ui::set_backdrop(backdrop && !runtime_->overlay_loaded(29));
        item_details(ui_mode, l, lst, cop, job ? nullptr : cow, adp, adw, mvp, mvw, {&p, &d, &mvp, &alp, &rmp[0], &rmp[1], &rmp[2], &adp}, t);  // (a job row may name an item)
        ui::game_ui::set_smooth_font(settings.game_font == GameFont::Smooth);
        ui::game_ui::set_menu_style(int(settings.menu_style));
        ui::game_ui::set_moves_placement(mvp);
        ui::game_ui::set_collection_placement(cop);
        ui::game_ui::set_rich_menu_placements(rmp);
        ui::game_ui::set_advanced_placement(adp);
        ui::game_ui::set_portrait(pv);
        ui::game_ui::set_placement(p,d,l,t);
        // Keep HUD collision in host pixels, including enlarged menus and the relocated dialogue/portrait cut-in.
        // These placements are produced on this same thread before team_update; no DOM or guest calls are needed.
        native_ui_bounds_.clear();
        const auto reserve = [&](const ui::game_ui::Placement& q, float rim = 0.0f) {
            if (q.valid) native_ui_bounds_.push_back({q.x-rim, q.y-rim, q.w+2*rim, q.h+2*rim});
        };
        reserve(p); reserve(d, d.valid ? d.h * 0.10f : 0.0f); reserve(l);
        reserve(mvp); reserve(cop); reserve(alp); reserve(adp);
        for (const auto& q : rmp) reserve(q);
        for (const auto& q : t) reserve(q);
        for (const auto& b : beside) reserve(b.place);
        // The game's windows the port draws itself (their guest rectangle is not where they show): under_window checks their
        // placement above instead, so a panel moved off the team cards no longer hides them.
        native_slots_ = 0;
        const auto drawn = [&](const eos::native_ui::Window* win, const ui::game_ui::Placement& q) {
            if (win && q.valid && win->key.slot < 32) native_slots_ |= 1u << win->key.slot;
        };
        drawn(w, p); drawn(dlg, d); drawn(lst, l); drawn(mvw, mvp); drawn(cow, cop); drawn(alw, alp); drawn(adw, adp);
        for (size_t k = 0; k < rmw.size(); ++k) drawn(rmw[k], rmp[k]);
        {
            const auto tbs = native_ui_snapshot_ && ui_part(Part::TextBoxes) ? native_ui_snapshot_->textboxes() : std::vector<const eos::native_ui::Window*>{};
            for (size_t k = 0; k < tbs.size() && k < t.size(); ++k) drawn(tbs[k], t[k]);
        }
        if (pv.valid) {
            auto portrait_bounds = pv.place;
            portrait_bounds.valid = true;
            reserve(portrait_bounds, pv.place.w * 0.15f); // tilted portrait corners/ring
        }
    }

    int shown_extra_ = -1;  // the wide_extra of the last frame shown (show_frame holds the first one after a change)
    bool show_frame(const ntr::Frame& frame) {
        if (title_dirty_) update_title();  // a change made last frame is now in effect
        ++frames_;
        waiting_frame_ = &frame;  // (what a wait inside net_check shows behind its window)
        net_check();
        waiting_frame_ = nullptr;
        if (runtime_->video().wide_extra != presenter_.wide_extra()) update_layout();  // (the layout follows what is in use)
        // Past the ground map's left/right edge the picture is black (Presenter::set_map_edges; at a side with a screen transition the
        // camera already stops at the edge: eos_ground_camera). The picture shows the previous frame's camera (the window drawn now
        // is committed at this VBlank; measured: the drawn edge is the previous frame's on every scrolling frame). EOS_NO_EDGE_FRAME
        // (testing): none.
        {
            static const bool none = std::getenv("EOS_NO_EDGE_FRAME") != nullptr;
            const cfie::MapEdges& e = shown_edges_;
            // (the physical screen showing the engine with the map's layers: engine A is the top one while POWCNT1 bit 15 is set)
            const int engine = ffcc_ground_layers[0] || !ffcc_ground_layers[1] ? 0 : 1;
            const int screen = runtime_->engine_a_on_top() == (engine == 0) ? 0 : 1;
            presenter_.set_map_edges(!none && ground_ && e.on && !shown_still_picture(), screen, float(e.left), float(e.right));
            if (std::getenv("EOS_EDGE_TRACE") && e.on) std::fprintf(stderr, "edge frame %llu left=%d right=%d\n", (unsigned long long)frames_, e.left, e.right);
            shown_edges_ = cfie::map_edges;
        }
        // A requested checkpoint picture must contain the game, not the loading dialog from the preceding replay frames.
        if (restore_progress_ && (frames_ >= restore_frame || screenshots.count(frames_))) {
            ui::close_all_documents();
            restore_progress_ = nullptr;
        }
        world_supported(*runtime_);
        world_shadow_.frame(*runtime_,frames_,native_world_mode(settings) == NativeWorldMode::Shadow);
        eos::observe::frame(*runtime_, frames_);
        if ((settings.native_ui != NativeUiMode::Off) != native_ui_enabled_) {
            native_ui_enabled_ = settings.native_ui != NativeUiMode::Off;
            eos::native_ui::lifecycle_reset(); native_ui_router_.cancel();
        }
        const bool glyph_trace = std::getenv("EOS_UI_GLYPH_TRACE") != nullptr || std::getenv("EOS_UI_DRAW_TRACE") != nullptr || eos::screen_survey::enabled();
        auto native_snapshot = (native_ui_enabled_ || glyph_trace) ? eos::native_ui::capture(*runtime_,frames_,&frame.presentation) : nullptr;
        if (eos::screen_survey::enabled()) eos::screen_survey::frame(*runtime_,frame,frames_,native_snapshot.get(),settings.layout);
        native_ui_snapshot_ = native_ui_enabled_ ? native_snapshot : nullptr;
        {   // Screens showing a Controls chart (window fn 0x02030204): the auto main screen does not switch to them.
            int charts = 0, on_screen[2] = {0, 0};
            if (native_snapshot)
                for (const auto& w : native_snapshot->windows) on_screen[w.key.screen & 1]++;
            if (native_snapshot && !settings.show_original)
                for (const auto& w : native_snapshot->windows)
                    // (in a dungeon the chart is a full-screen text box, 28x20 tiles, alone on its screen: the X menu puts
                    // its status boxes over it, which are shown)
                    if ((w.fn == 0x02030204 && w.width > 0 && w.height > 0) ||
                        (presenter_.dungeon() && w.fn == 0x0202FD50 && w.width >= 28 && w.height >= 20 && on_screen[w.key.screen & 1] == 1))
                        charts |= 1 << (runtime_->engine_a_on_top() == (w.key.screen == 0) ? 0 : 1);
            presenter_.set_chart_screens(charts);
            // Logged when a shown screen has a Controls chart (user: the game's charts are never shown); tests forbid it.
            bool shown = false;
            for (int i = 0; i < presenter_.view_count(); i++) {
                const auto& v = presenter_.view(i);
                if ((charts >> v.screen & 1) && v.opacity > 0.5f && v.rect.w > 0 && v.rect.h > 0) shown = true;
            }
            if (shown != chart_shown_) {
                chart_shown_ = shown;
                std::fprintf(stderr, "layout: Controls chart %s (frame %llu)\n", shown ? "shown" : "gone", (unsigned long long)frames_);
            }
        }
        ui::game_ui::publish(native_ui_snapshot_);
        if (native_ui_snapshot_ && ui_check_) for (const auto& issue : ui_checker_.frame(*native_ui_snapshot_))
            std::fprintf(stderr, "native check: FAIL frame %llu %s\n", (unsigned long long)frames_, issue.what.c_str());
        // (The model keeps capturing while "show original" is on, so switching back draws the windows already open.)
        ui::game_ui::set_diagnostic(native_ui_mode(settings) == NativeUiMode::Shadow);
        eos::native_ui::set_suppression(native_ui_mode(settings) == NativeUiMode::Supported && std::getenv("EOS_UI_NO_SUPPRESS") == nullptr /* debug: supported without suppression */);
        ui_parts_ = native_ui_parts(settings.native_parts);
        eos::native_ui::set_parts(ui_parts_);
        sub_screen_ = frames_ > subwindows_from && settings.native_parts.sub_screen;
        eos::native_ui::set_redraw(false);  // (a requested redraw lasts the one emulated frame after the request)
        if (const uint32_t claims = claim_config(); claims != claims_) {
            claims_ = claims;
            if (frames_ > redraws_from) redraw_claimed_windows();
        }
        update_scene_layout();
        place_native_ui();
        if (std::getenv("EOS_UI_INV_TRACE") && native_snapshot)
            for (const auto& w : native_snapshot->windows)
                if (w.kind == eos::native_ui::Kind::Inventory) {
                    std::fprintf(stderr, "inv f%llu slot%d state=%u sel=%u page=%u/%u visible=%u count=%u rect=%d,%d %dx%d glyphs=%zu icons=%zu unsupported=%d\n", (unsigned long long)frames_,
                                 w.key.slot, w.state, w.selected, w.page, w.pages, w.visible, w.count, w.x, w.y, w.width, w.height, w.text.glyphs.size(), w.text.icons.size(), w.text.unsupported);
                    for (const auto& l : eos::native_ui::Snapshot::dialogue_lines(w)) std::fprintf(stderr, "  | %s\n", l.c_str());
                    for (const auto& g : w.text.glyphs) if (g.x < 8) std::fprintf(stderr, "  y=%d\n", g.y);
                }
        if (std::getenv("EOS_UI_RESULT_TRACE") && native_snapshot)
            for (const auto& w : native_snapshot->windows)
                if ((w.kind == eos::native_ui::Kind::SimpleMenu || w.kind == eos::native_ui::Kind::ParentMenu) && w.has_cancel_result)
                    std::fprintf(stderr, "result f%llu slot%d state=%u sel=%u has=%d cancelled=%d chosen=%d cancel_value=%d map=%d/%d\n", (unsigned long long)frames_,
                                 w.key.slot, w.state, w.selected, w.has_result, w.cancelled, w.chosen_result, w.cancel_result, w.text_map != nullptr, w.text_map_current);
        while (restore_width_event_ < restore_widths.size() && restore_widths[restore_width_event_].first <= frames_)
            restore_extra_ = restore_widths[restore_width_event_++].second;
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(window_, &pw, &ph);
        const int auto_extra = restore_extra_ >= 0 ? restore_extra_ : window_extra(pw, ph);
        if (checkpoint_widths_.empty() || checkpoint_widths_.back().second != auto_extra)
            checkpoint_widths_.emplace_back(uint64_t(frames_), auto_extra);
        if (const auto r = resizes.find(frames_); r != resizes.end())  // (testing)
            main_thread::run([&] { SDL_SetWindowSize(window_, r->second.first, r->second.second); });
        for (int e = 0; e < 2; e++) {  // (show=both width: the art each engine's ground map has past the screen; kept briefly when not drawn)
            if (cfie::engine_room[e] >= 0) engine_room_[e] = cfie::engine_room[e], room_age_[e] = 0;
            else if (++room_age_[e] > 30) engine_room_[e] = -1;
            cfie::engine_room[e] = -1;
        }
        cfie::wide_extra = runtime_->video().wide_extra;
        cfie::view_extra = wanted_extra(true);
        cfie::reach_extra = ground_ ? wanted_extra(true, false) : 0;
        cfie::after_restore = frames_ > restore_frame;
        // Replaying a bug dump: the GPU draws nothing until two frames before the checkpoint (the next frame is the one this
        // decides), unless a screenshot is due (testing) or EOS_RESTORE_SHOW. The game's state does not depend on the drawing.
        {
            const bool due_shot = screenshots.lower_bound(frames_ + 1) != screenshots.end() && screenshots.lower_bound(frames_ + 1)->first <= frames_ + 3;
            runtime_->set_skip_render(restore_frame && frames_ + 3 < restore_frame && !due_shot && !std::getenv("EOS_RESTORE_SHOW"));
        }
        cfie::mirror_edges = frames_ > behaviour_from;
        cfie::wide_entrances = frames_ > entrances_from;
        cfie::wrap_floor = frames_ > wraps_from;
        cfie::picture_sheets = frames_ > sheets_from;
        cfie::screen_pictures = frames_ > screens_from;
        cfie::story_pictures = frames_ > pictures_from;
        cfie::early_reach = frames_ > reach_from;
        cfie::exit_clamp = frames_ > exits_from;
        cfie::native_wide = frames_ > nativewide_from;
        cfie::repeat_edges = frames_ > edges_from;
        cfie::wide_objects = frames_ > objects_from;
        cfie::wide_bubbles = frames_ > bubbles_from;
        cfie::wide_weather = frames_ > weather_from;
        if (std::getenv("EOS_CULL_TRACE") && frames_ > restore_frame) std::fprintf(stderr, "FRAME %llu\n", (unsigned long long)frames_);  // (frame marks for the ENT lines)
        eos::native_ui::set_sub_screen(sub_screen_);
        eos::native_ui::set_advanced_menus(frames_ > advanced_from);
        eos::native_ui::set_ghost_fix(frames_ > ghosts_from);
        eos::native_ui::set_more_menus(frames_ > menus_from);
        eos::native_ui::set_panel_menus(frames_ > panels_from);
        if (std::getenv("EOS_BG_TRACE") && frames_ > restore_frame && frames_ % 20 == 0) {  // testing: both engines' DISPCNT, BG control and scroll, blend
            for (int eng = 0; eng < 2; ++eng) {
                const uint32_t b = 0x04000000 + eng * 0x1000;
                std::fprintf(stderr, "BG f=%llu eng=%d dispcnt=%08x bldcnt=%04x bldalpha=%04x", (unsigned long long)frames_, eng, runtime_->peek32(b), runtime_->peek16(b + 0x50), runtime_->peek16(b + 0x52));
                for (int i = 0; i < 4; ++i)
                    std::fprintf(stderr, " | bg%d cnt=%04x h=%d v=%d", i, runtime_->peek16(b + 8 + 2 * i), int(runtime_->peek16(b + 0x10 + 4 * i) & 0x1FF), int(runtime_->peek16(b + 0x12 + 4 * i) & 0x1FF));
                std::fprintf(stderr, "\n");
            }
        }
        if (std::getenv("EOS_OAM_TRACE") && frames_ > restore_frame && frames_ % 30 == 0) {  // testing: OAM entries left of the screen (both engines)
            for (int eng = 0; eng < 2; ++eng)
                for (int i = 0; i < 128; ++i) {
                    const uint32_t a = 0x07000000 + eng * 0x400 + i * 8;
                    const uint32_t a0 = runtime_->peek16(a), a1 = runtime_->peek16(a + 2), a2 = runtime_->peek16(a + 4);
                    if ((a0 >> 8 & 3) == 2) continue;
                    const int x = int32_t(a1 << 23) >> 23, y = int32_t(a0 << 24) >> 24;
                    if (x < 0 && x > -128) std::fprintf(stderr, "OAM f=%llu eng=%d #%d x=%d y=%d a0=%04x a1=%04x a2=%04x\n", (unsigned long long)frames_, eng, i, x, y, a0, a1, a2);
                }
        }
        if (const char* oam = std::getenv("EOS_OAM_ALL"); oam && frames_ >= std::strtoull(oam, nullptr, 10) && (frames_ > restore_frame || std::strtoull(oam, nullptr, 10) > 1)) {  // testing: every shown engine A OAM entry, every frame from frame N (1: after a checkpoint)
            for (int i = 0; i < 128; ++i) {
                const uint32_t a = 0x07000000 + i * 8;
                const uint32_t a0 = runtime_->peek16(a), a1 = runtime_->peek16(a + 2), a2 = runtime_->peek16(a + 4);
                if ((a0 >> 8 & 3) != 2) std::fprintf(stderr, "OAMA %llu %d %04x %04x %04x\n", (unsigned long long)frames_, i, a0, a1, a2);
            }
        }
        if (log_touch && frames_ % 600 == 0) std::fprintf(stderr, "camera hook: %d calls, extra %d\n", cfie::camera_hook_calls, cfie::wide_extra);
        if (log_touch && frames_ % 300 == 0) {  // debugging: which overlays are loaded
            std::string o;
            for (int i = 0; i < 36; i++) if (runtime_->overlay_loaded(i)) o += " " + std::to_string(i);
            std::fprintf(stderr, "overlays at frame %llu:%s (map layer calls %d)\n", (unsigned long long)frames_, o.c_str(), cfie::map_layer_calls);
        }
        turn_update(presenter_.dungeon());
        if (frames_ % 6 == 0) {  // (EoS: overlay 29 is the dungeon)
            const bool dungeon = runtime_->overlay_loaded(29);
            if (dungeon != presenter_.dungeon()) std::fprintf(stderr, "layout: %s (frame %llu)\n", dungeon ? "dungeon" : "ground/menus", (unsigned long long)frames_);
            const bool was_dungeon = presenter_.dungeon();
            presenter_.set_dungeon(dungeon);
            team_update(dungeon);
            if (!title_seen_ && runtime_->overlay_loaded(0) && runtime_->overlay_loaded(1)) title_seen_ = true;  // (EoS: the title menu's overlays)
            // (EoS: overlay 11 is ground mode. The intro movie and the title demo, before the title menu, slide pictures in from
            // beyond the 4:3 edges: they stay 4:3.)
            bool ground = !dungeon && title_seen_ && runtime_->overlay_loaded(11);
            if (const char* at = std::getenv("EOS_GROUND_AT")) ground = !dungeon && frames_ >= std::strtoull(at, nullptr, 10);  // (testing: widen from this frame on)
            const bool ground_changed = ground != ground_;
            if (ground_changed) std::fprintf(stderr, "layout: %s (frame %llu)\n", ground ? "ground mode" : "not ground mode", (unsigned long long)frames_);
            ground_ = ground;
            if (frames_ % 30 == 0) achievements_tick(dungeon);
            if (!ground) ffcc_ground_layers[0] = ffcc_ground_layers[1] = 0, cfie::still_picture[0] = cfie::still_picture[1] = 0, cfie::map_edges = {};
            if (!dungeon) ffcc_map_layers = ffcc_wide_3d_sides = ffcc_wide_obj = 0;
            ffcc_ring_extra = dungeon ? cfie::kMaxDungeonExtra : cfie::kMaxWideExtra;
            settle_extra(dungeon != was_dungeon || ground_changed);
            if (settled_extra_ != runtime_->video().wide_extra) {  // (the picture's width follows what is on screen)
                sync_video();
                update_layout();
            } else if (dungeon != was_dungeon || ground_changed) {  // (the picture's width follows: the renderer is made again)
                sync_video();
                update_layout();
            }
            // (a wide ground map: 3D keeps its 4:3 place but may reach the sides, so a full-screen fade covers them too)
            // (the fade: from the width just asked for: the renderer takes it on at its next frame, and a fade drawn 4:3 then left the
            // sides bright; the sprite reach stays with the renderer's width, the game culls by it)
            if (!dungeon) ffcc_wide_3d_sides = ground && wanted_extra() > 0;
            if (!dungeon) ffcc_wide_obj = ground && frames_ > behaviour_from && !std::getenv("EOS_NO_GROUND_OBJ") ? std::clamp(runtime_->video().wide_extra, 0, cfie::kMaxWideObj) : 0;  // (sprites in the wide picture's sides are not culled at the DS edge)
        } else if (presenter_.dungeon() && (hud_cards_on() || hud_map_on() || minimap_native_)) {
            // (every frame: where the cards, map and tracker go follows the windows, which change every frame; a slower HUD showed
            // the last windows' layout for up to two frames when a menu opened or closed)
            team_update(true);
        }
        // Fades change every guest frame; the HUD's slower team/map refresh must not delay its brightness.
        const uint16_t live_brightness = uint16_t(runtime_->peek16(0x0400006C));
        const uint16_t brightness = frame.presentation.valid ? frame.presentation.brightness[0] : live_brightness;
        ui::set_team_brightness(brightness, frame.presentation.valid ? frame.presentation.white_level : 1.0f);
        if (const char* path = std::getenv("EOS_PRESENTATION_TRACE")) {
            if (!presentation_log_.is_open()) {
                presentation_log_.open(path);
                presentation_log_ << "frame,dungeon,ground,floor,main,sub,dialogue,portrait,cards,map,main_live,sub_live,valid,uniform_main,uniform_sub\n";
            }
            const uint16_t live_sub = uint16_t(runtime_->peek16(0x0400106C));
            const uint16_t sub = frame.presentation.valid ? frame.presentation.brightness[1] : live_sub;
            const auto& hud = ui::get_team_panel();
            const auto* dialogue = native_snapshot ? native_snapshot->dialogue() : nullptr;
            presentation_log_ << frames_ << ',' << runtime_->overlay_loaded(29) << ',' << ground_ << ','
                << hud.floor << ',' << brightness << ',' << sub << ',' << (dialogue ? int(dialogue->key.screen) : -1)
                << ',' << bool(native_snapshot && native_snapshot->portrait()) << ',' << (hud.count > 0 && !hud.hide_cards)
                << ',' << (hud.map && !hud.hide_map) << ',' << live_brightness << ',' << live_sub << ',' << frame.presentation.valid
                << ',' << frame.presentation.uniform[0] << ',' << frame.presentation.uniform[1] << '\n';
            if (const char* directory = std::getenv("EOS_PRESENTATION_SHOTS"); directory && frames_ > 4800 &&
                std::pair(brightness,sub) != presentation_brightness_ &&
                ((brightness & 31) == 8 || (brightness & 31) == 16 || (sub & 31) == 8 || (sub & 31) == 16)) {
                std::filesystem::create_directories(directory);
                screenshots.emplace(frames_, (std::filesystem::path(directory) / ("fade-" + std::to_string(frames_) + ".png")).string());
            }
            presentation_brightness_ = {brightness,sub};
        }
        // Passive census of the DS effects W3 must keep (docs/NATIVE_PRESENTATION_ROLLOUT.md): frame-end register state of both
        // engines, HBlank DMA/VCount IRQ (scanline splits), the dungeon darkness pass and weather. Reads only; display captures
        // clear themselves before the frame ends: count them with --fps-probe.
        if (const char* path = std::getenv("EOS_EFFECT_CENSUS")) {
            if (!effect_log_.is_open()) {
                effect_log_.open(path);
                effect_log_ << "frame,dungeon,ground,dispcnt_a,dispcnt_b,win_a,win_b,bldcnt_a,bldcnt_b,mosaic_a,mosaic_b,hdma,"
                               "vcount_irq,dark_room,dark_corridor,dark_flag,dark_alpha,weather,natural_weather\n";
            }
            const auto hex = [](uint32_t v) { char b[12]; std::snprintf(b, sizeof b, "%x", v); return std::string(b); };
            const auto mosaic = [&](uint32_t base) {  // BG0-3 control words; only the mosaic bit (6) of each is kept
                uint32_t m = 0;
                for (uint32_t i = 0; i < 4; ++i) m |= ((runtime_->peek16(base + 8 + 2 * i) >> 6) & 1) << i;
                return m;
            };
            uint32_t hdma = 0;  // ARM9 DMA channels enabled with HBlank start timing
            for (uint32_t i = 0; i < 4; ++i) {
                const uint32_t cnt = runtime_->peek32(0x040000B8 + 12 * i);
                hdma |= uint32_t((cnt >> 31) && ((cnt >> 27) & 7) == 2) << i;
            }
            const uint32_t draws[2] = {cfie::darkness_draws[0].load(std::memory_order_relaxed),
                                       cfie::darkness_draws[1].load(std::memory_order_relaxed)};
            int weather = -1, natural = -1;
            const bool dungeon = runtime_->overlay_loaded(29);
            if (dungeon) {
                const uint32_t d = runtime_->peek32(0x02354138);  // EU DUNGEON_PTR
                if (d >= 0x02000000 && d < 0x02400000) weather = int(runtime_->peek8(d + 0xCD38)), natural = int(runtime_->peek8(d + 0xCD39));
            }
            effect_log_ << frames_ << ',' << dungeon << ',' << ground_ << ',' << hex(runtime_->peek32(0x04000000)) << ','
                << hex(runtime_->peek32(0x04001000)) << ',' << hex(runtime_->peek32(0x04000048)) << ','
                << hex(runtime_->peek32(0x04001048)) << ',' << hex(runtime_->peek16(0x04000050)) << ','
                << hex(runtime_->peek16(0x04001050)) << ',' << mosaic(0x04000000) << ',' << mosaic(0x04001000) << ','
                << hdma << ',' << ((runtime_->peek32(0x04000210) >> 2) & 1) << ','
                << draws[0] - effect_darkness_[0] << ',' << draws[1] - effect_darkness_[1] << ',' << (dungeon ? runtime_->peek8(0x0235419C) : 0)
                << ',' << (dungeon ? runtime_->peek8(0x023541A0) : 0) << ',' << weather << ',' << natural << '\n';
            effect_darkness_[0] = draws[0];
            effect_darkness_[1] = draws[1];
        }
        if (exit_after_frames && frames_ >= exit_after_frames) return false;
        if (frame_time_ui) ui::advance_frame_time(kFrameSeconds);
        const bool drawn_cheap = cheap_;  // (what this frame's picture was drawn as)
        update_cheap();
        if (crash_at_frame && frames_ == crash_at_frame) *static_cast<volatile int*>(nullptr) = 1;  // (--crash-at-frame)
        if (abort_at_frame && frames_ == abort_at_frame) {
            std::fprintf(stderr, "fatal: test abort (--abort-at-frame)\n");
            std::abort();
        }
        if (report_at_frame && frames_ == report_at_frame) begin_report();  // (--report-at-frame)
        for (auto [it, end] = poke_at.equal_range(frames_); it != end; ++it) {
            runtime_->poke8(it->second.first, it->second.second);
            achievements_casual("debug");
        }
        for (auto [it, end] = acting_at.equal_range(frames_); it != end; ++it) acting_pending_.push_back(it->second);
        if (acting_script_pos_ > script.size()) acting_script_pos_ = 0;  // (the script was replaced)
        while (acting_script_pos_ < script.size() && script[acting_script_pos_].frame < frames_) ++acting_script_pos_;
        for (size_t i = acting_script_pos_; i < script.size() && script[i].frame == frames_; ++i)  // ("acting" steps of a replayed script or dump)
            if (!script[i].acting.empty()) acting_pending_.push_back(script[i].acting);
        if (!acting_pending_.empty() && !ground_ && acting_waiting_ != acting_pending_.front()) {  // (said once per request)
            acting_waiting_ = acting_pending_.front();
            std::fprintf(stderr, "acting: %s waits for ground mode (frame %llu)\n", acting_waiting_.c_str(), (unsigned long long)frames_);
        }
        if (!acting_pending_.empty() && queue_acting(acting_pending_.front())) {
            // Recorded at the frame it was applied (frames_, not +1: acting_at_replay() starts it at the same place of the
            // frame loop), so a bug dump or recording replays the jump and does not diverge from what the player saw.
            recorder.command(frames_, "acting " + acting_pending_.front());
            checkpoint_recorder_.command(frames_, "acting " + acting_pending_.front());
            acting_pending_.erase(acting_pending_.begin());
        }
        end_scene();
        for (auto [it, end] = set_at.equal_range(frames_); it != end; ++it) {
            const size_t eq = it->second.find('=');
            if (eq != std::string::npos && set_setting(settings, it->second.substr(0, eq), it->second.substr(eq + 1)))
                apply_settings();
            else
                std::fprintf(stderr, "--set-at-frame: cannot set %s\n", it->second.c_str());
        }
        for (auto [it, end] = resize_at.equal_range(frames_); it != end; ++it)
            main_thread::run([w = window_, size = it->second] { SDL_SetWindowSize(w, size.first, size.second); });
        if (skipping_) {
            // The company logos before the title cannot be skipped in the game: run through them unseen and
            // unheard at full speed. Stop at the title music, on any input, or after a safety limit.
            if (!cfie::events.title_bgm_started && !input_active_ && frames_ < kMaxLogoSkipFrames) {
                // The interface keeps being drawn while it is over the logos (the start screen, or its fade-out and the
                // hint after Play), every few frames: they are skipped at full speed, and its animations run on real time.
                const double now = frame_time_ui ? ui::frame_time() : seconds();
                if (ui::any_document_visible()) ui_visible_at_ = now;
                if (now - ui_visible_at_ < 3.0 && (frames_ & 3) == 0) {
                    presenter_.set_vsync(false);
                    present_ui_only();
                }
                log_frame(frame);
                return true;
            }
            skipping_ = false;
            next_frame_ = std::chrono::steady_clock::now();
        }
        // Loading a bug dump: the frames before the checkpoint are replayed unseen (presenting them cost about as much as running them);
        // a progress dialog is drawn every 16 frames. Screenshots asked for in that stretch (testing) are still taken.
        if (restore_frame && frames_ < restore_frame && screenshots.find(frames_) == screenshots.end() && script_shot_.empty()
            && !std::getenv("EOS_RESTORE_SHOW")) {
            if (!restore_progress_) {
                ui::close_all_documents();
                ui::push_document(std::make_unique<ui::Modal>(ui::Modal::Props{
                    .title = "Loading bug dump",
                    .bodyText = "Replaying the session to its checkpoint...",
                    .actions = {ui::ModalAction{.label = "Quit", .onPressed = [this](ui::Modal&) { quit_requested_ = true; }}},
                }));
                restore_progress_ = static_cast<ui::Modal*>(ui::top_document());
            }
            if ((frames_ & 15) == 0) {
                if (restore_progress_ && ui::top_document() == restore_progress_)
                    restore_progress_->set_body_text("Replaying the session to its checkpoint: frame " + std::to_string(frames_) + " of "
                                                     + std::to_string(restore_frame) + " (" + std::to_string(frames_ * 100 / restore_frame) + "%).");
                presenter_.set_vsync(false);
                present_ui_only();
            }
            if (quit_requested_) return false;
            log_frame(frame);
            return true;
        }
        dump_movie_frame(frame);
        presenter_.clear_picture();
        // Debugging: a screenshot asked for at this frame.
        const char* shot_path = nullptr;
        {
            const auto shot = screenshots.find(frames_);
            if (shot != screenshots.end()) shot_path = shot->second.c_str();
        }
        bool standalone_shot = false;
        if (screenshot_countdown_ > 0 && !ui::any_document_visible() && --screenshot_countdown_ == 0) {
            shot_path = standalone_shot_.c_str();
            standalone_shot = true;
        }
        if (!script_shot_.empty()) shot_path = script_shot_.c_str();  // (--ui-script: the frame that follows the step)
        const bool script_shot = !script_shot_.empty();
        bool report_shot = false;
        if (report_countdown_ > 0 && !ui::any_document_visible() && --report_countdown_ == 0) {
            shot_path = report_shot_.c_str();  // (the game itself, a few frames after the menu closed)
            report_shot = true;
        }
        // The first frame after the ground picture's width changed (a still picture ending, a resize) was drawn half for the old width:
        // the game's 3D (a fade) was set up for it, so the sides showed the scene unfaded for a frame. It is not shown: the previous
        // picture stays one frame longer. (Screenshots asked for at that frame are not taken.)
        if (frame.wide_extra != shown_extra_) {
            const bool hold = shown_extra_ >= 0 && ground_ && !report_shot && !standalone_shot && !script_shot;
            shown_extra_ = frame.wide_extra;
            if (hold) {
                if (std::getenv("EOS_HOLD_TRACE")) std::fprintf(stderr, "HOLD f=%llu extra=%d\n", (unsigned long long)frames_, frame.wide_extra);
                if (!unpaced) pace();
                log_frame(frame);
                return true;
            }
        }
        if (drawn_cheap && !shot_path && !report_shot && !standalone_shot) {
            skip_present(frame);
        } else if ((fast_forward_ || scene_skip_) && !shot_path) {
            // Speed-up: frames come faster than the display shows them; present at most 60 a second (on the frame timer, no vsync).
            const double now = seconds();
            if (frame_time_ui || now - ff_presented_ >= 1.0 / 60.0) {  // (testing: not by the machine's speed)
                ff_presented_ = now;
                presenter_.set_vsync(false);
                present_timed(&frame, nullptr, 0, 0, 0);
            }
        } else if (background_ || fast_forward_) {
            // Compositors throttle refresh callbacks for unfocused/covered windows. Keep a visible
            // background window animated once per DS frame, without waiting for those callbacks.
            // The frame timer below keeps emulation and audio at full speed.
            presenter_.set_vsync(false);
            present_timed(&frame, shot_path, 0, 0, 0);
        } else if (runtime_->video().display_rate) {
            present_display_rate(frame, shot_path);
        } else {
            presenter_.set_vsync(false);
            present_timed(&frame, shot_path, 0, 0, 0);
        }
        online_tick();
        ledger_tick();
        invasion_tick();
        if (++frames_since_save_ > 120) flush_save();
        if (script_shot) script_shot_.clear();
        if (report_shot) {
            // (display-rate presenting may show no frame for this emulated frame or name the file "-1": retry on the next one)
            std::error_code ec;
            const auto sized = [&](const std::filesystem::path& f) { return std::filesystem::is_regular_file(f, ec) && std::filesystem::file_size(f, ec) > 0; };
            std::filesystem::path main_shot(report_shot_), alt = main_shot;
            alt.replace_filename(main_shot.stem().string() + "-1" + main_shot.extension().string());
            if (!sized(main_shot) && sized(alt)) std::filesystem::rename(alt, main_shot, ec);
            if (sized(main_shot) || ++report_shot_tries_ > 120) finish_report();
            else report_countdown_ = 1;
        }
        if (standalone_shot) {
            const bool ok = !report::read_file(standalone_shot_).empty();
            ui::push_toast({ok ? "info" : "error", ok ? "Screenshot saved" : "Screenshot failed",
                            ok ? "Saved in the data folder:\nscreenshots/" + std::filesystem::path(standalone_shot_).filename().string()
                               : standalone_shot_,
                            std::chrono::seconds(8)});
        }
        pace_late_ms_ = 0;
        if (script_quit_ && frames_ >= script_quit_) return false;
        if (!unpaced && (background_ || fast_forward_ || !runtime_->video().display_rate)) pace();
        log_frame(frame);
        return true;
    }

    // Testing: between screenshots the picture is drawn at 1x without interpolation and the window is not composed (on a
    // machine without a GPU that composing is most of a run's time); `cheap_warmup` frames before a screenshot everything
    // is as asked for again. The window size, the picture's width and so the game itself do not change. Off unless
    // main() turned it on (cheap_between_shots), and never for frames the player or a measurement sees.
    void update_cheap() {
        const uint64_t next = frames_ + 1;
        bool want = cheap_between_shots && !compare_ && !report_countdown_ && !screenshot_countdown_;
        if (want) {
            const auto due = [&](uint64_t f) { return f <= next + cheap_warmup; };
            const auto shot = screenshots.lower_bound(next);
            if (shot != screenshots.end() && due(shot->first)) want = false;
            while (cheap_script_pos_ < script.size() && script[cheap_script_pos_].frame < next) ++cheap_script_pos_;
            for (size_t i = cheap_script_pos_; want && i < script.size() && due(script[i].frame); ++i)
                if (!script[i].shot.empty()) want = false;
        }
        if (want == cheap_) return;
        cheap_ = want;
        sync_video(true);
    }

    // A frame that is not shown: what presenting would have advanced is advanced all the same (the blank-screen watch
    // looks at every 6th present, and with display-rate 3D there are several presents to an emulated frame).
    void skip_present(const ntr::Frame& frame) {
        int presents = 1;
        if (settings.interpolate && settings.display_rate && settings.renderer != ntr::Renderer::Software) {
            const double period = 1.0 / display_hz(), frame_end = emu_time_ + kFrameSeconds;
            for (presents = 0; virtual_clock_ + period < frame_end; virtual_clock_ += period) presents++;
            emu_time_ = frame_end;
        }
        for (int i = 0; i < presents; i++) presenter_.track(&frame);
        // (the interface goes on: a popup that comes up now must be as old at the screenshot as in a run that draws everything)
        if (ui_ready_) {
            int w = 0, h = 0;
            SDL_GetWindowSizeInPixels(window_, &w, &h);
            ui::update();
            // (drawn now and then, into the buffer that is not shown: what the renderer makes on first use is otherwise made
            // later than in a full-quality run, and a menu came out a pixel row different)
            if (frames_ % 8 == 0) ui::host::render(w, h);
            else ui::host::layout(w, h);
        }
    }

    // Debugging (--dump-movie-frames, with the software renderer): the picture the DS shows for each frame of a cutscene,
    // its 256x128 part as raw RGB appended to <dir>/movieNNN.rgb, and the frame numbers in movieNNN.txt. The game decodes a
    // frame during one emulated frame and shows it in the next, so a change is dumped one frame later.
    void dump_movie_frame(const ntr::Frame& frame) {
        if (dump_movie_dir.empty() || !frame.top) return;
        const cfie::MovieState m = cfie::movie();
        if (dump_pending_) {
            dump_pending_ = false;
            char name[64];
            std::snprintf(name, sizeof name, "movie%03d", dump_id_);
            const std::filesystem::path base = std::filesystem::path(dump_movie_dir) / name;
            std::filesystem::create_directories(dump_movie_dir);
            if (FILE* f = std::fopen((base.string() + ".rgb").c_str(), "ab")) {
                std::vector<uint8_t> rgb(256 * 128 * 3);
                for (int y = 0; y < 128; y++)
                    for (int x = 0; x < 256; x++) {
                        const uint32_t p = frame.top[(y + 16) * 256 + x];
                        uint8_t* o = &rgb[(y * 256 + x) * 3];
                        o[0] = uint8_t(p >> 16), o[1] = uint8_t(p >> 8), o[2] = uint8_t(p);
                    }
                std::fwrite(rgb.data(), 1, rgb.size(), f);
                std::fclose(f);
            }
            if (FILE* f = std::fopen((base.string() + ".txt").c_str(), "a")) {
                std::fprintf(f, "%d\n", dump_frame_);
                std::fclose(f);
            }
        }
        if (m.playing && (m.id != dump_id_ || m.frame != dump_frame_)) {
            dump_id_ = m.id;
            dump_frame_ = m.frame;
            dump_pending_ = true;
        }
        if (!m.playing) dump_id_ = dump_frame_ = -1;
    }

    // Presents a picture; with --perf-log, times it (the k-th of the emulated frame).
    void present_timed(const ntr::Frame* f, const char* shot_path, int k, double interp_ms, double late_ms) {
        if (!perf_log.is_open()) {
            presenter_.present(f, settings.filter, shot_path);
            return;
        }
        const double t = seconds();
        presenter_.present(f, settings.filter, shot_path);
        perf_log.presented(frames_, k, (seconds() - t) * 1000.0, interp_ms, late_ms, presenter_.present_serial());
    }

    // The testing logs of an emulated frame, once it has been shown (--perf-log, --frame-hash).
    void log_frame(const ntr::Frame& frame) {
        if (perf_log.is_open()) {
            std::uint64_t serial;
            double ms;
            while (presenter_.poll_gpu_time(serial, ms)) perf_log.gpu(serial, ms);
            perf_log.emulated(frames_, frame.emu_ms, frame.interp_steps, pace_late_ms_);
        }
        const std::uint64_t picture = presenter_.take_picture_hash();
        hash_log.add(frames_, frame.state_hash, picture);
        if (const char* path = std::getenv("EOS_WORLD_CENTRE_TRACE")) {
            if (!centre_log_.is_open()) {
                centre_log_.open(path);
                centre_log_ << "frame,extra,valid,top,bottom\n";
            }
            std::uint64_t hashes[2] = {};
            const bool valid = presenter_.ds_centre_hashes(frame, hashes);
            centre_log_ << frames_ << ',' << frame.wide_extra << ',' << valid << ','
                        << std::hex << hashes[0] << ',' << hashes[1] << std::dec << '\n';
        }
        // Testing: EOS_HASH_REFERENCE=<hashes.txt of an earlier run> logs each frame whose state or picture differs from it and
        // saves the differing picture next to the reference file (find intermittent single-frame differences).
        if (const char* reference = std::getenv("EOS_HASH_REFERENCE")) {
            if (!hash_reference_loaded_) {
                hash_reference_loaded_ = true;
                std::ifstream in(reference);
                unsigned long long f, a, b;
                std::string line;
                while (std::getline(in, line))
                    if (std::sscanf(line.c_str(), "%llu %llx %llx", &f, &a, &b) == 3) hash_reference_[f] = {a, b};
            }
            const auto it = hash_reference_.find(frames_);
            if (it != hash_reference_.end() && (it->second.first != frame.state_hash || it->second.second != picture)) {
                const std::string path = std::string(reference) + ".differs-" + std::to_string(frames_) + ".png";
                std::fprintf(stderr, "hash-reference: frame %llu differs (state %s, picture %s), saved %s\n", (unsigned long long)frames_,
                             it->second.first == frame.state_hash ? "same" : "DIFFERENT", it->second.second == picture ? "same" : "DIFFERENT",
                             presenter_.save_kept_picture(path.c_str()) ? path.c_str() : "nothing");
            }
        }
    }

    void on_audio(const int16_t* samples, size_t frames) override {
        if (audio_stats) {  // (before anything can drop the samples)
            for (size_t i = 0; i < frames * 2; i++) {
                const double v = samples[i];
                audio_sum_ += v * v;
                audio_peak_ = std::max(audio_peak_, int(std::abs(int(samples[i]))));
            }
            audio_n_ += frames * 2;
            if (audio_n_ >= 96000) {  // about a second
                std::fprintf(stderr, "audio: frame %llu: rms %.0f peak %d\n", (unsigned long long)frames_.load(),
                             std::sqrt(audio_sum_ / double(audio_n_)), audio_peak_);
                audio_sum_ = 0, audio_n_ = 0, audio_peak_ = 0;
            }
        }
        if (!audio_ || skipping_ || scene_skip_ || restore_frame) return;
        if (fast_forward_ && settings.speedup == 0) return;  // (speed-up as fast as possible: no sound)
        // Keep latency bounded: drop audio if the queue grows past ~100 ms.
        if (SDL_GetAudioStreamQueued(audio_) > 48000 * 4 / 10) return;
        SDL_PutAudioStreamData(audio_, samples, int(frames * 4));
    }

    void on_save(const uint8_t* data, size_t size) override {
        save_.assign(data, data + size);
        save_dirty_ = true;
        ledger::on_save(save_);
        invasion::on_save();
        bounty::on_save();
    }
    // Kept beside the save (cfie.sav: cfie.wfc), so a save keeps its friend code in every instance.
    void on_wifi_settings(const uint8_t* data, size_t size) override {
        if (save_path_.empty() || read_only_save) return;
        std::ofstream f(std::filesystem::path(save_path_).replace_extension(".wfc"), std::ios::binary);
        f.write(reinterpret_cast<const char*>(data), std::streamsize(size));
    }

private:
    // Game thread: the events of the window, to the interface first and then to the game.
    bool pump_events() {
        script_tick();
        // (SDL_PeepEvents takes what the main thread has pumped; SDL_PollEvent would pump from this thread.)
        SDL_Event e;
        while (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0) {
            if (!handle_common_event(e)) return false;
            if (window_hotkey(e)) continue;
            if (runtime_ && (!ui::any_document_visible() || (ui::game_ui::pointer_captured() && e.type == SDL_EVENT_MOUSE_BUTTON_UP))) {
                if (ui::game_ui::pointer(e,pixel_ratio_)) continue;
            }
            ui::handle_event(e);
            if (ui::any_document_visible()) {  // the game doesn't see the keys, buttons or clicks meant for the interface
                input_hold_ = true;
                continue;
            }
            if (!runtime_) continue;
            switch (e.type) {
            case SDL_EVENT_KEY_DOWN:
                if (!e.key.repeat) {
                    for (int i = 0; i < input::kFirstAppAction; i++)
                        if (settings.controls.key[i] == e.key.scancode) presses_ |= kDsBits[i];
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
                const auto b = SDL_GamepadButton(e.gbutton.button);
                for (int i = 0; i < input::kFirstAppAction; i++)
                    if (settings.controls.pad[i] == input::PadInput::button(b)) presses_ |= kDsBits[i];
                break;
            }
            default: break;
            }
        }
        return after_events();
    }

    // What the interface asked for during the events, and its opening and closing.
    bool after_events() {
        if (quit_requested_) return false;
        if (screenshot_requested_) {
            screenshot_requested_ = false;
            ui::close_all_documents();
            const auto dir = report::data_dir() / "screenshots";
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            standalone_shot_ = (dir / ("screenshot-" + report::timestamp() + "-" + std::to_string(frames_) + ".png")).string();
            screenshot_countdown_ = 4;
        }
        if (report_requested_) {
            report_requested_ = false;
            ui::close_all_documents();
            begin_report();
        }
        if (settings_changed_) {
            settings_changed_ = false;
            apply_settings();
        }
        // The start screen shows a newer release itself; with it gone (or skipped), a note over the game.
        if (!update_noted_) {
            if (update::Available newer; update::available(newer)) {
                update_noted_ = true;
                if (!ui::is_prelaunch_open()) ui::push_toast({"info", "Update available", "Version " + newer.version + " is out. Open the menu and look under Settings, About.", std::chrono::seconds(10)});
            }
        }
        const bool ui_open = ui::any_document_visible();
        if (ui_was_open_ && !ui_open) resumed();
        if (ui_open) { native_ui_router_.cancel(); ui::game_ui::clear_actions(); }
        if (ui_open) input_hold_ = true;  // (the interface has the keys: the game gets nothing while it is open)
        ui_was_open_ = ui_open;
        return true;
    }

    // Alt+Enter: fullscreen, in the game, over the menus and on the start screen alike (F11 is polled with the game's input).
    bool window_hotkey(const SDL_Event& e) {
        if (e.type != SDL_EVENT_KEY_DOWN || e.key.repeat || (e.key.mod & SDL_KMOD_ALT) == 0) return false;
        if (e.key.key != SDLK_RETURN && e.key.key != SDLK_KP_ENTER) return false;
        toggle_fullscreen();
        input_hold_ = true;  // (the Enter that goes with it is not game input, nor a click on the interface)
        if (settings_dirty_ && !settings_path.empty()) save_settings(settings_path, settings);
        settings_dirty_ = false;
        return true;
    }

    // Events handled the same way whether or not the interface is open. Returns false to quit.
    bool handle_common_event(const SDL_Event& e) {
        switch (e.type) {
        case SDL_EVENT_QUIT: return false;
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (e.window.windowID == SDL_GetWindowID(window_)) {
                if (!ui_ready_) return false;
                ui::request_quit_confirm();
                break;
            }
            if (window2_ && e.window.windowID == SDL_GetWindowID(window2_)) {  // the second window was closed
                settings.layout.layout = video::Layout::Single;
                settings_dirty_ = true;
                title_dirty_ = true;
                update_layout();
            }
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            if (e.window.windowID == SDL_GetWindowID(window_)) main_focused_ = e.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
            else if (window2_ && e.window.windowID == SDL_GetWindowID(window2_)) second_focused_ = e.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
            else break;
            set_background(!main_focused_ && !second_focused_);
            break;
        case SDL_EVENT_WINDOW_MINIMIZED:
            if (e.window.windowID == SDL_GetWindowID(window_)) {
                main_focused_ = false;
                set_background(!second_focused_);
            }
            break;
        case SDL_EVENT_WINDOW_RESIZED:
            if (e.window.windowID == SDL_GetWindowID(window_) && !fullscreen_ &&
                !(SDL_GetWindowFlags(window_) & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED))) {
                int w = 0, h = 0;
                SDL_GetWindowSize(window_, &w, &h);
                if (w >= 400 && h >= 300 && w <= 16384 && h <= 16384) {
                    settings_dirty_ |= settings.window_width != w || settings.window_height != h;
                    settings.window_width = applied_window_width_ = w;
                    settings.window_height = applied_window_height_ = h;
                }
            }
            break;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            presenter_.surface_changed();
            update_layout();
            sync_video();
            break;
        case SDL_EVENT_GAMEPAD_ADDED:  // (the first gamepad is player 1's, the second player 2's: co-op)
            if (!gamepad_) gamepad_ = SDL_OpenGamepad(e.gdevice.which);
            else if (!gamepad2_ && SDL_GetGamepadID(gamepad_) != e.gdevice.which) gamepad2_ = SDL_OpenGamepad(e.gdevice.which);
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (gamepad_ && SDL_GetGamepadID(gamepad_) == e.gdevice.which) {
                SDL_CloseGamepad(gamepad_);
                gamepad_ = gamepad2_;  // (player 2's pad moves up)
                gamepad2_ = nullptr;
            } else if (gamepad2_ && SDL_GetGamepadID(gamepad2_) == e.gdevice.which) {
                SDL_CloseGamepad(gamepad2_);
                gamepad2_ = nullptr;
            }
            break;
        default: break;
        }
        return true;
    }

    void set_background(bool background) {
        if (background_ == background) return;
        background_ = background;
        // Neither presentation clock can reuse a deadline from the other pacing mode.
        next_frame_ = std::chrono::steady_clock::now();
        emu_time_ = next_present_ = last_refresh_ = 0;
        refresh_waited_ = false;
        std::fprintf(stderr, "presentation: %s (frame %llu)\n",
                     background ? "background, frame timer" : "foreground, display pacing",
                     (unsigned long long)frames_);
    }

    // The interface closed: what it changed that waits for that takes effect, and the settings are saved.
    void resumed() {
        if (checkpoint_recorder_.is_open()) checkpoint_settings_.push_back({uint64_t(frames_), settings, true});
        if (runtime_) {
            runtime_->set_fast_cart(settings.fast_loading);
            runtime_->set_cpu_speed(settings.cpu_speed);
        }
        if (settings_dirty_) {
            if (!settings_path.empty()) save_settings(settings_path, settings);
            settings_dirty_ = false;
        }
        input_hold_ = true;  // the button or key that closed it is not game input either
    }

    // --ui-script: one step per frame.
    void script_tick() {
        if (!ui::script::active()) return;
        ui::script::Hooks hooks;
        hooks.game_running = [this] { return runtime_ != nullptr; };
        hooks.frames = [this] { return uint64_t(frames_.load()); };
        hooks.set = [this](const std::string& kv) {
            const size_t eq = kv.find('=');
            if (eq == std::string::npos || !set_setting(settings, kv.substr(0, eq), kv.substr(eq + 1))) return false;
            apply_settings();
            return true;
        };
        hooks.resize = [this](int w, int h) { main_thread::run([win = window_, w, h] { SDL_SetWindowSize(win, w, h); }); };
        hooks.shot = [this](const std::string& path) { script_shot_ = path; };
        hooks.quit = [this] { quit_requested_ = true; };
        hooks.shot_dir = ui_shot_dir;
        ui::script::tick(hooks);
    }

    // The interface alone, over black (no game frame to show): a frame of the start screen.
    void present_ui_only() {
        const char* shot = script_shot_.empty() ? nullptr : script_shot_.c_str();
        presenter_.present(nullptr, settings.filter, shot);
        script_shot_.clear();
    }

    // Game thread: the interface over the window (Dusklight's UI, ported in src/ui), updated and drawn with every frame
    // that is shown.
    void draw_ui() {
        if (!ui_ready_) return;
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window_, &w, &h);
        ui::update();
        ui::host::render(w, h);
    }

    void init_ui() {
        if (!ui::host::init(window_)) {
            std::fprintf(stderr, "the menu is unavailable\n");
            return;
        }
        ui::App& a = ui::app();
        a.settings = &settings;
        a.bindings = &settings.controls;
        a.compute_available = presenter_.has_compute();
        a.settings_changed = [this] { settings_changed_ = true; };
        a.save_settings = [this] {
            if (!settings_path.empty()) save_settings(settings_path, settings);
            settings_dirty_ = false;
        };
        a.report_issue = [this](const std::string& text) { report_description_ = text; report_requested_ = true; };
        a.screenshot = [this] { screenshot_requested_ = true; };
        a.load_bug_dump = [this](const std::filesystem::path& state) {
            confirm_achievement_pause("Loading a bug dump", [this, state] { load_bug_dump(state); });
        };
        a.ds_compare = [this] { compare_requested_ = true; };
        a.ds_compare_open = [this] { return compare_ != nullptr; };
        a.save_spots = [] {
            std::vector<ui::SaveSpot> out;
            std::error_code ec;
            for (const auto& root : {report::data_dir() / "save_spots", std::filesystem::path("scenarios")}) {
                for (std::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
                    const auto& p = it->path();
                    if (!it->is_regular_file(ec) || p.extension() != ".sav" || p.string().find("/results/") != std::string::npos) continue;
                    auto label = std::filesystem::relative(p, root, ec).replace_extension().generic_string();
                    for (const char* tail : {"/start/game", "/game"})
                        if (label.size() > std::strlen(tail) && label.compare(label.size() - std::strlen(tail), std::string::npos, tail) == 0)
                            label.resize(label.size() - std::strlen(tail));
                    out.push_back({root.filename().string() + ": " + label, p});
                }
            }
            std::sort(out.begin(), out.end(), [](const auto& x, const auto& y) { return x.label < y.label; });
            return out;
        };
        const auto spot_loader = [this](const ui::SaveSpot& spot, const std::string& story_spec) {
            const auto exe = proc::self_exe();
            if (exe.empty() || rom_path.empty()) { show_error("Load save spot failed", "The program or ROM path is unknown."); return; }
            std::error_code ec;
            const auto run = report::data_dir() / "spot_run";
            std::filesystem::create_directories(run, ec);
            const auto copy = run / "game.sav";
            std::filesystem::copy_file(spot.path, copy, std::filesystem::copy_options::overwrite_existing, ec);
            std::filesystem::remove(run / "game.wfc", ec);
            const auto wfc = std::filesystem::path(spot.path).replace_extension(".wfc");
            if (std::filesystem::exists(wfc, ec)) std::filesystem::copy_file(wfc, run / "game.wfc", std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) { show_error("Load save spot failed", "Could not copy " + spot.path.string() + ": " + ec.message()); return; }
            std::vector<std::string> args{rom_path.string(), "--save-file", copy.string(), "--auto-continue"};
            if (!story_spec.empty()) args.insert(args.end(), {"--story-point", story_spec});
            if (data_dir_given) args.insert(args.end(), {"--data-dir", data_dir.string()});
            if (!proc::respawn(exe, args)) { show_error("Load save spot failed", "Could not start " + exe.string() + "."); return; }
            quit_requested_ = true;
        };
        a.load_save_spot = [this, spot_loader](const ui::SaveSpot& spot, const std::string& story_spec) {
            if (story_spec.empty()) spot_loader(spot, story_spec);
            else confirm_achievement_pause("A story jump", [spot_loader, spot, story_spec] { spot_loader(spot, story_spec); });
        };
        a.save_current_as_spot = [this]() -> std::string {
            if (!runtime_ || save_path_.empty() || !std::filesystem::exists(save_path_)) return {};
            constexpr uint32_t v = 0x022AB9EC;
            const std::string name = "ch" + std::to_string(runtime_->peek8(v + 0xBC)) + "." + std::to_string(runtime_->peek8(v + 0xBD)) +
                                     "-map" + std::to_string(int16_t(runtime_->peek16(v + 0x34))) + "-" + report::timestamp();
            std::error_code ec;
            const auto dir = report::data_dir() / "save_spots";
            std::filesystem::create_directories(dir, ec);
            std::filesystem::copy_file(save_path_, dir / (name + ".sav"), ec);
            return ec ? std::string() : name;
        };
        a.story_state = [this] {
            if (!runtime_) return std::string("no game");
            constexpr uint32_t v = 0x022AB9EC;
            return "chapter " + std::to_string(runtime_->peek8(v + 0xBC)) + "." + std::to_string(runtime_->peek8(v + 0xBD)) +
                   ", map " + std::to_string(int16_t(runtime_->peek16(v + 0x34)));
        };
        a.story_jump = [this](const std::string& spec) { confirm_achievement_pause("A story jump", [this, spec] { story_jump(spec); }); };
        a.quit = [this] { quit_requested_ = true; };
        a.net_allowed = net_allowed;
        a.hero_name = [this] {
            std::string name;  // (the game's bytes, read as Latin-1)
            if (!runtime_ || !title_seen_) return name;
            constexpr uint32_t kHeroName = 0x022AB9EC + 0x107;  // (as read_achievement_state)
            for (uint32_t i = 0; i < 10; ++i) {
                const auto c = static_cast<unsigned char>(runtime_->peek8(kHeroName + i));
                if (!c) break;
                if (c < 0x80) name += char(c);
                else name += char(0xc0 | c >> 6), name += char(0x80 | (c & 0x3f));
            }
            return name;
        };
        a.coop_start = [this](bool hosting) {
            const auto exe = proc::self_exe();
            std::vector<std::string> args = restart_args();
            // (--data-dir and --save-file as now, so that it is the same game)
            if (!save_path_.empty()) args.insert(args.end(), {"--save-file", save_path_.string()});
            if (hosting) args.insert(args.end(), {"--coop-host", std::to_string(kCoopPort)});
            else args.insert(args.end(), {"--coop-join", settings.coop_join});
            if (settings.coop_seamless) args.push_back("--seamless");
            args.push_back("--coop-from-menu");
            if (exe.empty() || !proc::respawn(exe, args)) show_error("Co-op did not start", "Could not start the program again.");
            else quit_requested_ = true;
        };
        a.data_dir = data_dir;
        a.toolchain_dir = toolchain_dir;
        a.status = status;
        a.game_running = [this] { return runtime_ != nullptr; };
        a.start_game = [this] { game_built(); };
        install_room_hooks();
        if (!ui::initialize()) {
            std::fprintf(stderr, "the menu is unavailable\n");
            ui::host::shutdown();
            return;
        }
        ui_ready_ = true;
        ui::push_document(std::make_unique<ui::Overlay>(), true, true);
        ui::push_document(std::make_unique<ui::game_ui::Diagnostic>(), true, true);
        ui::push_document(std::make_unique<ui::MenuBar>(), false);
        if (show_prelaunch) ui::push_document(std::make_unique<ui::Prelaunch>());
    }

    // Debug > Story: queues a story jump (after the player agreed to pause achievements in a release build).
    void story_jump(const std::string& spec) {
        acting_pending_.push_back("story:" + spec);
        // (it waits for free walking or Continue: on a dungeon floor that is only after the floor is left)
        ui::push_toast({"info", "Story jump queued",
                        !presenter_.dungeon() ? "It happens when you close this window and walk freely (or at Continue)."
                                              : "You are in a dungeon: the jump waits until you are back in town or the guild. "
                                                "To start a chapter now, load a save made outside a dungeon (Save spots tab).",
                        std::chrono::seconds(presenter_.dungeon() ? 12 : 5)});
    }

    // A build from the start screen finished: the game can start.
    void game_built() {
        if (runtime_) return;
        const bool first_setup = status.state == setup::State::Missing;
        status = setup::check(data_dir);
        ui::app().status = status;
        if (status.state == setup::State::Ready) start_requested_ = true;
        if (first_setup && status.state == setup::State::Ready) settings.preset_chosen = settings.greeting_shown = false;  // (the Welcome presets show once the game is up)
        load_icon();
    }

public:
    // Game thread, once the game is set up: the icon a DS shows for it (from the ROM setup keeps) becomes the windows' icon
    // and, on Windows, the exe's own (app_icon.hpp).
    void load_icon() {
        if (icon_ || status.state != setup::State::Ready) return;
        icon_ = app_icon::from_rom(status.rom);
        if (!icon_) return;
        main_thread::run([this] {
            app_icon::apply_to_window(window_, *icon_);
            if (window2_) app_icon::apply_to_window(window2_, *icon_);
        });
#ifdef _WIN32
        if (patch_exe_icon && !exe_icon_thread_.joinable()) {
            exe_icon_thread_ = std::thread([icon = *icon_] {
                std::string error;
                if (!app_icon::patch_exe(icon, error)) std::fprintf(stderr, "the exe's icon was not changed: %s\n", error.c_str());
            });
        }
#endif
    }

public:
    // Game thread: the start screen alone, with no game behind it yet (the ROM is chosen and the game built here). True
    // when a game can start, false when the player quits. `loaded`: the game is there already (a ROM on the command line);
    // only an online room is waited for.
    bool run_start_screen(const std::filesystem::path& startup_rom = {}, bool loaded = false) {
        start_requested_ = false;
        presenter_.set_vsync(true);
        if (!startup_rom.empty() && ui_ready_) ui::rom_setup::use_rom(startup_rom.string());
        while (!quit_requested_ && !start_requested_) {
            script_tick();
            SDL_Event e;
            while (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0) {
                if (!handle_common_event(e)) quit_requested_ = true;
                if (window_hotkey(e)) continue;
                ui::handle_event(e);
            }
            if (!after_events()) break;
            present_ui_only();
            if (unpaced) SDL_Delay(8);
            online_play_tick();
            if (std::exchange(online_leave_wanted_, false)) play_.leave();  // (no session here yet)
            // A room ticket: the game starts and connect_coop takes the room (a join or an accepted friend on this screen).
            if (play_.visit() && !play_.over() && (loaded || status.state == setup::State::Ready)) start_requested_ = true;
        }
        return start_requested_ && !quit_requested_;
    }

    // One frame of the interface with no game running. False: the window was closed.
    bool ui_frame() {
        script_tick();
        SDL_Event e;
        while (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) > 0) {
            if (!handle_common_event(e)) quit_requested_ = true;
            if (window_hotkey(e)) continue;
            ui::handle_event(e);
        }
        if (!after_events()) return false;
        present_ui_only();
        if (unpaced) SDL_Delay(8);
        online_play_tick();
        return !quit_requested_;
    }

    // A message that is waited for (not in unattended runs).
    void tell(const std::string& title, const std::string& message) {
        if (!ui_ready_ || unpaced) return;
        bool closed = false;
        const auto close = [&closed](ui::Modal& m) { closed = true, m.pop(); };
        ui::push_document(std::make_unique<ui::Modal>(ui::Modal::Props{
            .title = title,
            .bodyText = message,
            .actions = {ui::ModalAction{.label = "OK", .onPressed = close, .id = "coop-ok"}},
            .onDismiss = close,
        }));
        presenter_.set_vsync(true);
        while (!closed && ui_frame()) {}
    }

    // This program again without co-op (the start screen); this one then ends.
    void back_to_start() {
        std::vector<std::string> args = restart_args();
        const auto exe = proc::self_exe();
        if (!exe.empty()) proc::respawn(exe, args);
    }

    std::vector<std::string> restart_args() const {
        std::vector<std::string> args;
        if (explicit_rom) args.push_back(rom_path.string());
        if (data_dir_given) args.insert(args.end(), {"--data-dir", data_dir.string()});
        return args;
    }

    bool quit_requested() const { return quit_requested_; }

    // The start screen with a message on it (the game could not be started).
    void show_error(const std::string& title, const std::string& message) {
        if (!ui_ready_) return;
        if (!ui::is_prelaunch_open()) ui::push_document(std::make_unique<ui::Prelaunch>());
        ui::push_document(std::make_unique<ui::Modal>(ui::Modal::Props{
            .title = title,
            .bodyText = message,
            .actions = {ui::ModalAction{.label = "Close", .onPressed = [](ui::Modal& modal) { modal.pop(); }}},
            .onDismiss = [](ui::Modal& modal) { modal.pop(); },
            .variant = "danger",
            .icon = "error",
        }));
    }

private:
    // F1 > Load dump: a report's checkpoint is rebuilt by replay from boot in a fresh process (see begin_report), so this program
    // starts itself again with --load-bug-state (any build: --ignore-bug-state-version; the ROM and RAM/clock checks still apply)
    // and quits. Unsaved progress of the current session is lost (the menu says so).
    void load_bug_dump(const std::filesystem::path& state) {
        const auto exe = proc::self_exe();
        if (exe.empty() || rom_path.empty()) { show_error("Load dump failed", "The program or ROM path is unknown."); return; }
        std::vector<std::string> args{rom_path.string(), "--load-bug-state", state.string(), "--ignore-bug-state-version"};
        if (data_dir_given) args.insert(args.end(), {"--data-dir", data_dir.string()});
        // A dump without behaviours.txt (before 2026-11-01) was recorded with the ground behaviours on from boot (as tools/eos_dump_run.sh).
        std::error_code ec;
        if (!std::filesystem::exists(state.parent_path() / "behaviours.txt", ec)) {
#ifdef _WIN32
            _putenv_s("EOS_REPLAY_NEW", "1");
#else
            setenv("EOS_REPLAY_NEW", "1", 1);
#endif
        }
        if (!proc::respawn(exe, args)) { show_error("Load dump failed", "Could not start " + exe.string() + "."); return; }
        quit_requested_ = true;
    }
    // Native fibers cannot be restored from a melonDS RAM snapshot. A checkpoint keeps the boot save,
    // input history and settings timeline instead, rebuilding the fibers by replay in a fresh process.
    void begin_report() {
        if (!runtime_ || report_countdown_) return;
        const auto root = report::data_dir() / "reports";
        report_stamp_ = "bug-" + report::timestamp() + "-" + std::to_string(frames_);
        report_dir_ = root / report_stamp_;
        std::error_code ec;
        if (!std::filesystem::create_directories(report_dir_, ec)) {
            show_error("Bug dump failed", "Could not create the report folder: " + ec.message());
            return;
        }
        report_shot_ = (report_dir_ / "screenshot.png").string();
        report_shot_tries_ = 0;
        report_countdown_ = 4;
    }

    uint64_t checkpoint_hash() { return runtime_->state_hash(); }

    // The files that rebuild this frame by replay from boot (--load-bug-state): a bug dump's, and the DS window's start.
    // The settings files are written into `dir` as they are made (and also added to `files`).
    bool checkpoint_files(const std::filesystem::path& dir, std::vector<report::File>& files) {
        checkpoint_recorder_.flush();
        const auto add = [&](std::string name, std::string text) { files.push_back({std::move(name), report::bytes(text)}); };
        files.push_back({"initial.sav", checkpoint_save_});
        files.push_back({"initial.wfc", checkpoint_wifi_});
        if (!checkpoint_invasion_.empty()) files.push_back({"initial.sav.invasion", checkpoint_invasion_});  // (a quicksave's invaders)
        if (!checkpoint_bounty_.empty()) files.push_back({"initial.sav.bounty", checkpoint_bounty_});
        files.push_back({"inputs.txt", report::read_file(checkpoint_input_)});
        bool ok = checkpoint_recorder_.good() && !files.back().data.empty();
        std::ostringstream manifest;
        manifest << "SKYPC_REPLAY_STATE_1\n" << report::version() << "\n" << checkpoint_rom_ << ' '
                 << uint64_t(frames_) << ' ' << checkpoint_hash() << ' ' << checkpoint_settings_.size() << '\n';
        add("state.sky", manifest.str());
        std::ostringstream timeline;
        for (size_t i = 0; i < checkpoint_settings_.size(); ++i) {
            const auto path = dir / ("settings-" + std::to_string(i) + ".ini");
            Settings shared = checkpoint_settings_[i].value;
            shared.online_enabled = false, shared.online_server.clear();  // (dumps are passed around)
            shared.net_enabled = false, shared.net_server.clear(), shared.net_audience.clear(), shared.net_relay.clear();
            ok = save_settings(path, shared) && ok;
            files.push_back({path.filename().string(), report::read_file(path)});
            timeline << checkpoint_settings_[i].frame << ' ' << checkpoint_settings_[i].kind << '\n';
        }
        add("timeline.txt", timeline.str());
        add("behaviours.txt", std::to_string(behaviour_from) + "\nentrances " + std::to_string(entrances_from) + "\nwraps " + std::to_string(wraps_from)
            + "\nsubwindows " + std::to_string(subwindows_from) + "\nsheets " + std::to_string(sheets_from)
            + "\nscreens " + std::to_string(screens_from) + "\npictures " + std::to_string(pictures_from) + "\nreach " + std::to_string(reach_from) + "\nexits " + std::to_string(exits_from) + "\nadvanced " + std::to_string(advanced_from) + "\nredraws " + std::to_string(redraws_from)
            + "\nnativewide " + std::to_string(nativewide_from) + "\nedges " + std::to_string(edges_from) + "\nobjects " + std::to_string(objects_from) + "\nbubbles " + std::to_string(bubbles_from) + "\nweather " + std::to_string(weather_from) + "\nghosts " + std::to_string(ghosts_from) + "\nmenus " + std::to_string(menus_from) + "\npanels " + std::to_string(panels_from) + "\n");
        std::ostringstream widths;
        for (const auto& [frame, extra] : checkpoint_widths_) widths << frame << ' ' << extra << '\n';
        add("widths.txt", widths.str());
        return ok;
    }
    static bool write_files(const std::filesystem::path& dir, const std::vector<report::File>& files) {
        bool ok = true;
        for (const auto& f : files) {
            std::ofstream out(dir / f.name, std::ios::binary);
            out.write(reinterpret_cast<const char*>(f.data.data()), std::streamsize(f.data.size()));
            out.close();
            ok = bool(out) && ok;
        }
        return ok;
    }

    void finish_report() {
        std::vector<report::File> files;
        const auto add = [&](std::string name, std::string text) { files.push_back({std::move(name), report::bytes(text)}); };
        files.push_back({"screenshot.png", report::read_file(report_shot_)});
        bool ok = checkpoint_files(report_dir_, files) && !files[0].data.empty();
        add("description.txt", report_description_ + "\n");
        add("system.txt", report::redact(report::system_info()));
        add("skypc.log", report::redact(report::read_lines(report::log_path(), 80, 600)));
        add("README.txt", "Load this checkpoint with the same SkyPC build and your own matching ROM:\n"
            "skypc <your-rom.nds> --load-bug-state <this-folder>/state.sky\n\n"
            "Loading replays the session from boot to rebuild native execution stacks. It can take time.\n"
            "The game pauses at the captured frame and checks emulated RAM and the clock before resuming.\n"
            "The original save is never written while loading a report. No ROM is included.\n"
            "This report includes cartridge save and console profile data; review it before sharing.\n");
        ok = write_files(report_dir_, files) && ok;
        const auto zip = ok ? report::write_bundle(report_stamp_, files) : std::filesystem::path{};
        std::fprintf(stderr, "bug dump: %s (%s)\n", report_dir_.string().c_str(), ok ? "complete" : "FAILED");
        if (!ok || zip.empty()) {
            show_error("Bug dump failed", "Some report files could not be saved. Check free space and permissions in " + report_dir_.string());
        } else {
            ui::push_toast({"info", "Bug dump saved", "Saved in the data folder:\nreports/" + zip.filename().string(), std::chrono::seconds(12)});
        }
    }

    // F1 > Debug > DS comparison window: opens it (a checkpoint of this frame in <data>/compare, and this program started again
    // on it with --follow-input) or closes it. Called at a frame boundary, before this frame's input is taken.
    void toggle_compare() {
        if (compare_) {
            compare_.reset();
            ui::push_toast({"info", "DS window closed", "", std::chrono::seconds(2)});
            return;
        }
        if (!runtime_) return;
        const auto exe = proc::self_exe();
        if (exe.empty() || rom_path.empty()) { show_error("DS window failed", "The program or ROM path is unknown."); return; }
        if (!checkpoint_recorder_.is_open()) { show_error("DS window failed", "This session keeps no input history."); return; }
        const auto dir = report::data_dir() / "compare";
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
        std::vector<report::File> files;
        bool ok = checkpoint_files(dir, files);
        ok = write_files(dir, files) && ok;
        if (!ok) { show_error("DS window failed", "Could not write the checkpoint to " + dir.string() + "."); return; }
        std::vector<std::string> args{rom_path.string(), "--load-bug-state", (dir / "state.sky").string(), "--follow-input",
                                      "--window-size", "1024x384"};
        if (data_dir_given) args.insert(args.end(), {"--data-dir", data_dir.string()});
        if (const char* extra = std::getenv("EOS_DS_COMPARE_ARGS")) {  // (testing: e.g. "--shots DIR FROM TO STEP" for the DS window)
            std::istringstream words(extra);
            for (std::string w; words >> w;) args.push_back(w);
        }
        auto leader = std::make_unique<ds_compare::Leader>();
        std::string error;
        if (!leader->start(exe, args, error)) { show_error("DS window failed", "Could not start " + exe.string() + ": " + error); return; }
        compare_ = std::move(leader);
        compare_steps_.clear();
        std::fprintf(stderr, "ds view: started at frame %llu\n", (unsigned long long)frames_);
        ui::push_toast({"info", "DS window", "It replays this session from the start, then plays along with your input.",
                        std::chrono::seconds(5)});
    }

    // --follow-input (the DS window): the leader's input for the next frame, waited for (the leader paces this process).
    bool follow_frame() {
        ds_compare::Input in;
        for (;;) {
            const int got = follower_.take(frames_ + 1, in, 50);
            if (got > 0) break;
            if (got < 0) {
                std::fprintf(stderr, "ds view: the other window is gone\n");
                return false;
            }
            if (!pump_events()) return false;
        }
        apply_remote(in);
        return true;
    }

    // Input another process made for this frame (the DS window's leader, the co-op host).
    void apply_remote(const ds_compare::Input& in) {
        for (const std::string& step : in.steps) {  // (the cheats, as script_input does them)
            if (step == "stairs") cfie::request_stairs = true;
            else if (step.rfind("levelup ", 0) == 0) cfie::request_levels = std::clamp(std::atoi(step.c_str() + 8), 0, 100);
            else if (step == "skipfloors") cfie::request_skip = true;
            else if (step == "faint") cfie::request_faint = true;
            else if (step.rfind("sceneskip ", 0) == 0) cfie::scene_repeat = std::clamp(std::atoi(step.c_str() + 10), 0, kSceneRepeat);  // (a peer's)
            else if (step.rfind("explore ", 0) == 0) cfie::auto_explore = step[8] == '1';
            else if (step == "warp") cfie::request_warp = true;
            else if (step.size() == 7 + 2 * coop::kCharacter && step.rfind("char ", 0) == 0) {
                std::vector<uint8_t> entry(coop::kCharacter);
                for (size_t i = 0; i < entry.size(); ++i) entry[i] = uint8_t(std::strtoul(step.substr(7 + 2 * i, 2).c_str(), nullptr, 16));
                coop::set_character(step[5] - '0', entry);
            }
            else if (step.rfind("move ", 0) == 0) cfie::request_move = std::atoi(step.c_str() + 5);
            else if (step.rfind("pass ", 0) == 0) cfie::coop_request_pass = std::atoi(step.c_str() + 5) + 1;
            else if (step.rfind("gpad ", 0) == 0 && step.size() >= 8 && step[5] >= '1' && step[5] <= '3')
                cfie::coop_ground_pad[step[5] - '0'] = uint32_t(std::atoi(step.c_str() + 7));
            else if (step.rfind("ready ", 0) == 0 && step.size() >= 9) ready_banner(unsigned(std::atoi(step.c_str() + 6)), unsigned(std::atoi(step.c_str() + 8)));
            else if (step.rfind("invade ", 0) == 0) invade(step.substr(7));
            else if (step.rfind("bounty ", 0) == 0) wanted(step.substr(7));
        }
        cfie::stick = {in.ax, in.ay};
        cfie::analog_movement = cfie::AnalogMovement(in.analog);
        runtime_->set_buttons(in.held, in.pressed);
        if (in.touching) runtime_->touch(in.x, in.y);
        else runtime_->release_touch();
        presses_ = 0;
        input_active_ = in.held != 0 || in.touching;
    }

    // This machine's own controller, as a co-op guest sends it: keys, the first gamepad, script steps (no touch yet).
    netplay::Pad local_pad() {
        const input::Bindings& c = settings.controls;
        const bool* k = SDL_GetKeyboardState(nullptr);
        const float dead = c.deadzone / 100.0f;
        netplay::Pad p;
        if (script.empty() && !ui::any_document_visible()) {
            for (int i = 0; i < input::kFirstAppAction; i++)
                if ((c.key[i] != SDL_SCANCODE_UNKNOWN && k[c.key[i]]) || input::pad_held(gamepad_, c.pad[i], dead)) p.held |= kDsBits[i];
            if (c.stick_moves && gamepad_) {
                const float x = SDL_GetGamepadAxis(gamepad_, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
                const float y = SDL_GetGamepadAxis(gamepad_, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
                if (x * x + y * y > dead * dead) p.ax = x, p.ay = y;
            }
            p.pressed = presses_;
        }
        const uint64_t f = frames_ + 1;
        for (const ScriptStep& s : script) {
            if (s.frame > f) break;
            if (!s.shot.empty()) screenshots.emplace(s.frame, s.shot);
            if (s.player != 1 || f >= s.frame + s.frames) continue;
            p.held |= s.buttons;
            p.pressed |= s.taps;
        }
        p.pressed |= p.held & ~net_held_;
        net_held_ = p.held;
        presses_ = 0;
        return p;
    }

    // Co-op guest: sends this player's pad, then plays what the host's router made of everybody's.
    bool net_frame() {
        netplay::Frame f;
        // (an online story that is over or was left: online_end_, set between frames)
        if (!online_end_.empty() || !net_->next_frame(local_pad(), f, [this] { return session_idle(); })) {
            if (run_phase_ == Run::On && !quit_requested_) {  // (seamless: the game goes on)
                run_alone("the one who started it is gone");
                update_input();
                return true;
            }
            if (!online_end_.empty()) net_over_ = online_end_;
            else if (online_story_ && online_leave_wanted_) net_over_ = "You left the game.";
            else if (!net_->error().empty()) net_over_ = netui::clean_text(net_->error(), 240), net_end_ = net_->end();  // (the host's words)
            else net_over_ = online_story_ && play_.over() ? "The connection to the game was lost." : "The host ended the game.";
            std::fprintf(stderr, "coop: the session is over (%s)\n", net_over_.c_str());
            return false;
        }
        if (f.number != frames_ + 1 - net_base_) {
            std::fprintf(stderr, "coop: expected frame %llu, got %llu\n", (unsigned long long)(frames_ + 1 - net_base_), (unsigned long long)f.number);
            return false;
        }
        const netplay::Pad& p = f.input;
        f.number += net_base_;
        recorder.add(f.number, p.held, p.pressed, p.touching, p.x, p.y, p.ax, p.ay);
        checkpoint_recorder_.add(f.number, p.held, p.pressed, p.touching, p.x, p.y, p.ax, p.ay);
        apply_remote({f.number, p.held, p.pressed, p.touching, p.x, p.y, p.ax, p.ay, p.analog, f.steps});
        return true;
    }

    static constexpr const char* kSeamless = "seamless";

    // Seamless play, once per frame: tells the others where this player is and takes in where they are. Message:
    // 'P', free, u16 species, u16 map, u16 held, i32 x, i32 y (little-endian).
    static int index_of(int slot, int me) { return slot < me ? slot + 1 : slot; }  // town: the others are 1-3

    // Everything the others send. 'P' presence; 'V' u16 dungeon: a vote; 'A' join + character: its answer; 'K' the
    // package of a run (see start_run); 'N' a datagram of the run's lockstep.
    void seamless_dispatch() {
        netplay::Mail mail;
        const int me = seamless_->slot();
        while (seamless_->poll(mail)) {
            const std::vector<uint8_t>& d = mail.data;
            if (d.empty() || mail.from == me || mail.from < 0 || mail.from > 3 || !coop::peer::mail_ok(d)) continue;
            if (d[0] == 'N') {
                if (run_mail_.size() < 4096) run_mail_.emplace_back(mail.from, netplay::Bytes(d.begin() + 1, d.end()));
                continue;
            }
            if (d[0] == 'C') {  // a turn's choice
                coop::turns::receive(netplay::Bytes(d.begin() + 1, d.end()));
                if (run_index_ == 0)  // (from one joiner: on to the others)
                    for (int i = 0; i < run_joiners_; ++i)
                        if (run_slots_[i] != mail.from) seamless_->mail(run_slots_[i], d);
                continue;
            }
            if (d[0] == 'V' && d.size() == 4) {
                if (d[3] && tail_ != Tail::None && mail.from == run_starter_ && run_phase_ == Run::None) {
                    join_on(mail.from);  // (the same company goes on: no question)
                    continue;
                }
                if (asking_ || run_phase_ != Run::None)  // (busy: nobody waits for this player)
                    seamless_->mail(mail.from, {'A', 0});
                else
                    vote_from_ = mail.from, vote_dungeon_ = d[1] | d[2] << 8, vote_since_ = frames_;
                continue;
            }
            if (d[0] == 'A' && d.size() >= 2) {
                answers_[mail.from] = std::vector<uint8_t>(d.begin() + 1, d.end());
                continue;
            }
            if (d[0] == 'K') {
                if (run_phase_ == Run::Waiting && mail.from == run_starter_) run_package_.assign(d.begin() + 1, d.end());
                continue;
            }
            if (d.size() != 16 || d[0] != 'P') continue;
            const auto u16 = [&](int at) { return uint32_t(d[at] | d[at + 1] << 8); };
            const auto u32 = [&](int at) { return u16(at) | u16(at + 2) << 16; };
            coop::set_other(index_of(mail.from, me), {d[1] != 0, int(u16(4)), int32_t(u32(8)), int32_t(u32(12)), u16(6), u16(2)});
            seamless_seen_[mail.from] = frames_;
        }
    }

    // The game's picture, standing still, under the window that asks or waits.
    void present_waiting() {
        presenter_.set_vsync(false);
        presenter_.present(waiting_frame_, settings.filter, script_shot_.empty() ? nullptr : script_shot_.c_str());
        script_shot_.clear();
    }

    // Keeps the window alive while the others are waited for (the game stands still). False: given up.
    bool wait_for_others(const std::function<bool()>& done, int seconds, const std::string& title, const std::string& body,
                         const char* give_up_label = "Cancel", bool* gave_up = nullptr) {
        bool cancelled = false;
        ui::Modal* box = nullptr;
        if (ui_ready_) {
            const auto give_up = [&cancelled](ui::Modal& m) { cancelled = true, m.pop(); };
            auto modal = std::make_unique<ui::Modal>(ui::Modal::Props{
                .title = title,
                .bodyText = body,
                .actions = {ui::ModalAction{.label = give_up_label, .onPressed = give_up, .id = "seamless-cancel"}},
                .onDismiss = give_up,
            });
            box = modal.get();
            ui::push_document(std::move(modal));
        }
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
        bool ok = false;
        while (!(ok = done()) && !cancelled && std::chrono::steady_clock::now() < until && pump_events()) {
            online_play_tick();
            if (seamless_) seamless_dispatch();
            present_waiting();
            SDL_Delay(10);
        }
        if (box && !cancelled) box->pop();
        if (gave_up) *gave_up = cancelled;
        return ok;
    }

    netplay::Session::Carrier carrier() {
        const bool starting = run_index_ == 0;
        return {
            [this, starting](std::uint64_t peer, const netplay::Bytes& d) {
                if (!seamless_) return;
                netplay::Bytes m{'N'};
                m.insert(m.end(), d.begin(), d.end());
                seamless_->mail(starting ? run_slots_[(peer - 1) & 3] : run_starter_, m);
            },
            [this, starting](std::uint64_t& peer, netplay::Bytes& d) {
                if (!seamless_) return false;
                seamless_dispatch();
                while (!run_mail_.empty()) {
                    const int from = run_mail_.front().first;
                    d = std::move(run_mail_.front().second);
                    run_mail_.pop_front();
                    peer = 0;
                    if (!starting) return from == run_starter_;
                    for (int k = 0; k < run_joiners_; ++k)
                        if (run_slots_[k] == from) peer = uint64_t(k + 1);
                    if (peer) return true;
                }
                return false;
            }};
    }

    // The settings a run needs, the same in every game; run_end() takes them back.
    void run_settings(const std::string& require) {
        run_saved_ = settings;
        if (!require.empty()) apply_emulation_settings(settings, require);
        settings.coop = true;
        settings.coop_players = 1 + run_joiners_;
        coop::run::set_players(1 + run_joiners_);
        settings.layout.layout = video::Layout::Single;
        apply_settings();
        restore_extra_ = window_extra(1280, 720);
    }

    void run_end(const char* why) {
        if (net_) {
            if (!net_->hosting()) keep_result(net_->slot());
            net_.reset();
        }
        if (coop::turns::active() && run_index_ > 0) keep_result(run_index_);
        coop::turns::stop();
        coop::run::cancel();
        if (run_index_ > 0 && run_phase_ != Run::Waiting) {
            go_home_at_ = frames_ + 60;  // (its game was taken to the dungeon)
            int dungeon = 0;
            run_story_dungeon_ = coop::run::cleared(dungeon) && coop::run::ran_for_story() && run_visit_ ? dungeon : -1;
        }
        if (run_saved_) {
            settings = *run_saved_;
            run_saved_.reset();
            apply_settings();
        }
        restore_extra_ = -1;
        cfie::coop_view = 0;
        if (run_index_ > 0) ach_paused_ = run_ach_, unpaced = run_unpaced_;
        for (int k = 1; k < 4; ++k) coop::set_character(k, {});
        if (run_index_ == 0) {  // a story dungeon cleared: the same company may go straight on (a boss behind a scene)
            int dungeon = 0;
            if (coop::run::cleared(dungeon) && coop::run::ran_for_story()) {
                group_.assign(run_slots_, run_slots_ + run_joiners_);
                free_frames_ = 0;
            }
        }
        run_phase_ = Run::None, run_index_ = -1, run_joiners_ = 0, run_mail_.clear(), run_package_.clear(), net_base_ = 0;
        std::fprintf(stderr, "seamless: run over (%s, frame %llu)\n", why, (unsigned long long)frames_);
    }

    // The player whose game goes into a dungeon asks the others, then packages the dungeon for those who join.
    void ask_to_join(int dungeon) {
        const unsigned present = seamless_->present();
        const int me = seamless_->slot();
        if (!(present & ~(1u << me))) return;
        for (auto& a : answers_) a.clear();
        unsigned asked = present & ~(1u << me);
        const bool going_on = !group_.empty();
        if (going_on) {
            asked = 0;
            for (const int s : group_) asked |= present & 1u << s;
            group_.clear();
            if (!asked) return;
        }
        for (int s = 0; s < 4; ++s)
            if (asked >> s & 1) seamless_->mail(s, {'V', uint8_t(dungeon), uint8_t(dungeon >> 8), uint8_t(going_on)});
        const auto all = [this, asked] {
            for (int s = 0; s < 4; ++s)
                if ((asked >> s & 1) && answers_[s].empty()) return false;
            return true;
        };
        bool alone = false;
        asking_ = true;
        if (vote_from_ >= 0) seamless_->mail(vote_from_, {'A', 0}), vote_from_ = -1;
        wait_for_others(all, 40, "Asking the others", "Waiting for them to join your dungeon or stay.", "Go now", &alone);
        asking_ = false;
        run_joiners_ = 0;
        for (int s = 0; s < 4; ++s)
            if (s != me && !answers_[s].empty() && answers_[s][0] && run_joiners_ < 3) run_slots_[run_joiners_++] = s;
        std::fprintf(stderr, "seamless: %d join dungeon %d\n", run_joiners_, dungeon);
        if (!run_joiners_) return;
        run_index_ = 0, run_starter_ = me;
        for (int k = 0; k < run_joiners_; ++k) {
            const std::vector<uint8_t> own(answers_[run_slots_[k]].begin() + 1, answers_[run_slots_[k]].end());
            coop::set_character(k + 1, coop::character_ok(own) ? own : std::vector<uint8_t>{});
        }
        run_settings({});
        std::random_device random;
        const char* fixed = std::getenv("EOS_TEST_RUN_SEED");  // (testing: the same floors every time)
        coop::run::arm_start(fixed ? uint32_t(std::strtoul(fixed, nullptr, 0)) : (random() & 0xFFFFFF) | 1);
        run_phase_ = Run::Packaging;
    }

    // A vote another player began: Join or Stay, once this player is free.
    void answer_vote() {
        const bool timed_out = frames_ > vote_since_ + 30 * 60;
        uint64_t ground = 0;
        const bool free = coop::own_walker(ground).free && ground != seamless_ground_;
        if (!free && !timed_out && !std::getenv("EOS_SEAMLESS_VOTE")) return;
        const int from = vote_from_, dungeon = vote_dungeon_;
        vote_from_ = -1;
        bool join = false;
        if (const char* v = std::getenv("EOS_SEAMLESS_VOTE")) {
            join = std::strcmp(v, "join") == 0;
        } else if (free) {
            bool decided = false;
            if (ui_ready_) {
                auto modal = std::make_unique<ui::Modal>(ui::Modal::Props{
                    .title = "Join the dungeon?",
                    .bodyText = "Player " + std::to_string(from + 1) + " is going to a dungeon.",
                    .actions = {ui::ModalAction{.label = "Join", .onPressed = [&](ui::Modal& m) { join = decided = true, m.pop(); }, .id = "seamless-join"},
                                ui::ModalAction{.label = "Stay", .onPressed = [&](ui::Modal& m) { decided = true, m.pop(); }, .id = "seamless-stay"}},
                    .onDismiss = [&](ui::Modal& m) { decided = true, m.pop(); },
                });
                ui::Modal* box = modal.get();
                ui::push_document(std::move(modal));
                const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
                for (int turns = 0; !decided && std::chrono::steady_clock::now() < until && pump_events(); ++turns) {
                    online_play_tick();
                    seamless_dispatch();
                    if (const char* shot = std::getenv("EOS_SEAMLESS_SHOT")) {  // (testing: a picture, then Enter)
                        if (turns == 100) script_shot_ = shot;
                        if (turns == 130 || turns == 140) {
                            SDL_Event key{};
                            key.type = turns == 130 ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
                            key.key.windowID = SDL_GetWindowID(window_);
                            key.key.key = SDLK_RETURN, key.key.scancode = SDL_SCANCODE_RETURN, key.key.down = turns == 130;
                            SDL_PushEvent(&key);
                        }
                    }
                    present_waiting();
                    SDL_Delay(10);
                }
                if (!decided) box->pop();
            }
        }
        std::vector<uint8_t> answer{'A', uint8_t(join)};
        if (join) {
            character_kept_.clear();
            keep_character();
            const std::vector<uint8_t> own = character_to_bring();
            answer.insert(answer.end(), own.begin(), own.end());
            run_phase_ = Run::Waiting, run_starter_ = from, run_since_ = frames_, run_package_.clear(), run_mail_.clear();
        }
        std::fprintf(stderr, "seamless: %s dungeon %d of player %d\n", join ? "joining" : "staying out of", dungeon, from + 1);
        seamless_->mail(from, answer);
    }

    // The package message: u8 players, u8 yours, 3 characters (zeroes: none), u16 length + settings line, the game state.
    void send_package(const std::vector<uint8_t>& state) {
        const std::string require = settings_line();
        play_.before_big_send();
        for (int k = 0; k < run_joiners_; ++k) {
            std::vector<uint8_t> m{'K', uint8_t(1 + run_joiners_), uint8_t(k + 1)};
            for (int c = 0; c < 3; ++c) {
                std::vector<uint8_t> own(coop::kCharacter, 0);
                if (c < run_joiners_ && answers_[run_slots_[c]].size() == 1 + coop::kCharacter)
                    own.assign(answers_[run_slots_[c]].begin() + 1, answers_[run_slots_[c]].end());
                m.insert(m.end(), own.begin(), own.end());
            }
            m.push_back(uint8_t(require.size())), m.push_back(uint8_t(require.size() >> 8));
            m.insert(m.end(), require.begin(), require.end());
            m.insert(m.end(), state.begin(), state.end());
            seamless_->mail(run_slots_[k], m);
        }
    }

    void take_up_package(bool walk_in) {
        const std::optional<coop::peer::Package> m = coop::peer::parse_package(run_package_);
        run_package_.clear();
        if (!m) return run_end("a package that does not fit");
        run_joiners_ = m->players - 1, run_index_ = m->yours;
        for (int c = 0; c < 3; ++c)
            coop::set_character(c + 1, coop::character_ok(m->characters[c]) ? m->characters[c] : std::vector<uint8_t>{});
        run_settings(m->settings);
        if (tail_ == Tail::None) {  // (script variables: where this player stands)
            run_map_ = int16_t(runtime_->peek16(0x022AB9EC + 0x34));
            run_place_ = int16_t(runtime_->peek16(0x022AB9EC + 0x36));
        }
        uint8_t scenario[4];
        for (int i = 0; i < 4; ++i) scenario[i] = uint8_t(runtime_->peek8(0x022AB9EC + 0xBA + i));
        const std::vector<uint8_t>& state = m->state;
        run_story_step_ = coop::run::story_step(state, scenario);
        if (std::getenv("EOS_SEAMLESS_ELSEWHERE")) run_story_step_ = -1;  // (testing: as if at another point of the story)
        run_visit_ = coop::run::story_visit(state, run_theirs_);
        run_story_dungeon_ = -1;
        run_ach_ = ach_paused_, run_unpaced_ = unpaced;
        ach_paused_ = true;
        if (!coop::run::join(state, walk_in)) return run_end("a package that does not fit");
        tail_ = Tail::None, go_home_at_ = 0;
        run_phase_ = Run::Arriving;
    }

    // The others are gone while the dungeon is on: it stays this player's to finish (own controls for everyone), and
    // ends as any run does. Before the first floor there is nothing to finish: the run is called off.
    void run_alone(const char* why) {
        if (run_phase_ != Run::On && !coop::run::running()) return run_end(why);
        if (net_) {
            if (!net_->hosting()) keep_result(net_->slot());
            net_.reset();
        }
        if (coop::turns::active() && run_index_ > 0) keep_result(run_index_);
        coop::turns::stop();  // (every turn is chosen here from now on)
        net_base_ = 0;
        if (run_index_ > 0) unpaced = run_unpaced_;
        run_phase_ = Run::On;
        std::fprintf(stderr, "seamless: alone in the dungeon (%s)\n", why);
        ui::push_toast({"warning", "The others are gone", "The dungeon is yours to finish.", std::chrono::seconds(8)});
    }

    // After a run the joiner's game has no story to continue with: it is sent back to the map it was on (as end_scene
    // does after a single scene).
    void go_home() {
        if (!go_home_at_ || frames_ < go_home_at_ || !ground_) return;
        const uint32_t gs = runtime_->peek32(0x02325834);
        if (gs < 0x02000000 || gs >= 0x02400000 || runtime_->peek32(gs + 0x10C)) return;
        const auto poke16 = [this](uint32_t at, int v) {
            runtime_->poke8(at, uint32_t(v) & 0xFF), runtime_->poke8(at + 1, uint32_t(v) >> 8 & 0xFF);
        };
        poke16(0x022AB9EC + 0x34, run_map_), poke16(0x022AB9EC + 0x36, run_place_);
        go_home_at_ = 0;
        if (run_story_dungeon_ >= 0) {
            // The scenes after a story dungeon play for everyone who was there, with their own party: the game's story
            // router takes it from "back from the dungeon" (as queue_story's Back). If this was this player's next story
            // step too, their story goes on; if not, it is only watched, and their own state is put back afterwards.
            if (run_story_step_ >= 0) {
                runtime_->poke8(0x022AB9EC + 0xBD, uint32_t(run_story_step_));  // (the scenes before are behind)
                tail_ = Tail::Own;
            } else {
                coop::run::keep_home();
                for (int i = 0; i < 4; ++i) runtime_->poke8(0x022AB9EC + 0xBA + i, run_theirs_[i]);
                tail_ = Tail::Watching;
            }
            tail_since_ = frames_, free_frames_ = 0;
            poke16(0x022AB9EC + 0x62, run_story_dungeon_);
            runtime_->poke8(0x022AB9EC + 0x11C, (runtime_->peek8(0x022AB9EC + 0x11C) & ~0xC8u) | 8);
            poke16(gs + 0x110, 60), runtime_->poke8(gs + 0x11D, 0);  // EVENT_DIVIDE
            runtime_->poke8(gs + 0x10C, 2);
            std::fprintf(stderr, "seamless: %s (dungeon %d, frame %llu)\n",
                         tail_ == Tail::Own ? "the story goes on" : "watching their story", run_story_dungeon_, (unsigned long long)frames_);
            run_story_dungeon_ = -1;
            return;
        }
        poke16(gs + 0x110, -1), poke16(gs + 0x112, run_map_);  // Enter(-1)
        runtime_->poke8(gs + 0x10C, 3);
        std::fprintf(stderr, "seamless: home to map %d (frame %llu)\n", run_map_, (unsigned long long)frames_);
    }

    // The scenes after a run are over when the player walks again.
    void follow_story() {
        uint64_t ground = 0;
        const coop::Walker w = coop::own_walker(ground);
        const bool walking = w.free && ground != story_ground_;
        story_ground_ = ground;
        free_frames_ = walking ? free_frames_ + 1 : 0;
        if (free_frames_ < 120) return;
        if (!group_.empty()) group_.clear();  // (the starter's chain of scenes ended without another dungeon)
        if (tail_ == Tail::None || run_phase_ != Run::None || frames_ < tail_since_ + 300) return;
        if (tail_ == Tail::Watching) {
            coop::run::restore_home();
            save_dirty_ = false;  // (a save offered in their story is not this player's)
            go_home_at_ = frames_ + 30, run_story_dungeon_ = -1;
        }
        tail_ = Tail::None;
        std::fprintf(stderr, "seamless: the scenes are over (frame %llu)\n", (unsigned long long)frames_);
    }

    // Straight on with the same company: say yes and wait for the package.
    void join_on(int from) {
        std::vector<uint8_t> answer{'A', 1};
        character_kept_.clear();
        keep_character();
        const std::vector<uint8_t> own = character_to_bring();
        answer.insert(answer.end(), own.begin(), own.end());
        run_phase_ = Run::Waiting, run_starter_ = from, run_since_ = frames_, run_package_.clear(), run_mail_.clear();
        std::fprintf(stderr, "seamless: going on with player %d\n", from + 1);
        seamless_->mail(from, answer);
    }

    // The choices made here go to the others in the run.
    void send_turns() {
        std::vector<uint8_t> message;
        while (coop::turns::take_outgoing(message)) {
            message.insert(message.begin(), 'C');
            if (run_index_ == 0) {
                for (int i = 0; i < run_joiners_; ++i) seamless_->mail(run_slots_[i], message);
            } else {
                seamless_->mail(run_starter_, message);
            }
        }
    }

    void run_tick() {
        go_home();
        if (run_phase_ == Run::On && coop::run::take_over()) run_end("the dungeon ended");
        if (!seamless_) return;
        follow_story();
        int dungeon = -1;
        if (coop::run::take_request(dungeon)) {
            if (tail_ != Tail::None) {
                // This game is going on into the next dungeon by itself, as the starter's will: wait for theirs.
                wait_for_others([this] { return !run_package_.empty() || !(seamless_->present() >> run_starter_ & 1); }, 600,
                                "Waiting for the others", "They go on into the next dungeon too.", "Go alone");
                if (!seamless_) return;
                if (!run_package_.empty()) take_up_package(false);
                else if (run_phase_ == Run::Waiting) run_end("they did not come along");
            } else if (run_phase_ == Run::None) {
                ask_to_join(dungeon);
            }
        }
        if (!seamless_) return;
        if (vote_from_ >= 0 && run_phase_ == Run::None) answer_vote();
        if (run_phase_ == Run::Waiting) {
            // (going on: this game may still be in a scene that leads to the dungeon by itself; only take it there if not)
            if (!run_package_.empty() && (tail_ == Tail::None || free_frames_ >= 60)) take_up_package(true);
            else if (frames_ > run_since_ + 90 * 60 || !(seamless_->present() >> run_starter_ & 1)) run_end("it did not start");
        }
        std::vector<uint8_t> state;
        if (run_phase_ == Run::Packaging && coop::run::take_package(state)) {
            send_package(state);
            run_phase_ = Run::Arriving;
        }
        // Everyone is in step from the making of the first floor on: how long it takes is the same everywhere, but not what
        // each player pressed meanwhile.
        if (run_phase_ == Run::Arriving && coop::run::in_floor()) {
            // Not in step frame by frame: each game runs at its own pace and the turns are exchanged (coop::turns).
            unsigned elsewhere = 0;
            for (int i = 0; i <= run_joiners_; ++i)
                if (i != run_index_) elsewhere |= 1u << i;
            coop::turns::start(run_index_, elsewhere);
            cfie::coop_view = run_index_;
            run_phase_ = Run::On;
            std::fprintf(stderr, "seamless: in step from frame %llu (player %d of %d)\n", (unsigned long long)frames_, run_index_ + 1, run_joiners_ + 1);
        }
        if (coop::turns::active()) {
            send_turns();
            if (run_index_ > 0 && frames_ % 30 == 0) keep_result(run_index_);
        }
        if (run_phase_ == Run::Arriving && coop::run::take_over()) run_end("the dungeon ended");
    }

    void seamless_tick() {
        seamless_dispatch();
        const int me = seamless_->slot();
        run_tick();
        if (!seamless_) return;
        const unsigned present = seamless_->present();
        for (int slot = 0; slot < 4; ++slot)
            if (slot != me && (!(present >> slot & 1) || frames_ > seamless_seen_[slot] + 600)) coop::set_other(index_of(slot, me), {});
        if (present != seamless_present_) {
            if (seamless_present_)
                ui::push_toast({"info", present > seamless_present_ ? "A player joined" : "A player left", "", std::chrono::seconds(4)});
            std::fprintf(stderr, "seamless: players %x\n", present);
            seamless_present_ = present;
        }
        if (coop::turns::active()) {
            if (run_index_ > 0 && !(present >> run_starter_ & 1)) {
                run_alone("the one who started it is gone");
            } else if (run_index_ == 0) {
                unsigned here = 0;
                for (int i = 0; i < run_joiners_; ++i)
                    if (present >> run_slots_[i] & 1) here |= 1u << (i + 1);
                coop::turns::present(here);
            }
        }
        if (!seamless_->error().empty()) {
            if (run_phase_ != Run::None) run_alone("the connection is gone");
            std::fprintf(stderr, "seamless: the session is over (%s)\n", seamless_->error().c_str());
            ui::push_toast({"warning", "Seamless play ended", netui::toast_text(seamless_->error()), std::chrono::seconds(8)});  // (the other side's words)
            for (int k = 1; k < 4; ++k) coop::set_other(k, {});
            const bool ended = seamless_->end() == netplay::End::HostEnded;
            seamless_.reset();  // (the game goes on alone)
            if (online_visit_) {
                // Said goodbye: the visit is over. Gone silent: the link's files stay, so that it can be taken up again.
                if (ended) play_.leave();
                else play_.drop();
                online_visit_ = 0;
            }
            return;
        }
        if (frames_ % 3) return;
        uint64_t ground = 0;
        coop::Walker w = coop::own_walker(ground);
        if (ground == seamless_ground_) w.free = false;  // (no ground frames: a dungeon, a movie)
        seamless_ground_ = ground;
        std::vector<uint8_t> d{'P', uint8_t(w.free)};
        const auto u16 = [&d](uint32_t v) { d.push_back(uint8_t(v)), d.push_back(uint8_t(v >> 8)); };
        u16(w.species), u16(uint32_t(w.map)), u16(w.held);
        u16(uint32_t(w.x)), u16(uint32_t(w.x) >> 16), u16(uint32_t(w.y)), u16(uint32_t(w.y) >> 16);
        seamless_->mail(netplay::kEveryone, d);
    }

    // Co-op: the state both sides should have after this frame.
    void net_check() {
        // (testing: "Leave the game" pressed while frames are flowing, so it is picked up between two of them)
        static const char* const leave_at = online_test_env("EOS_ONLINE_TEST_LEAVE");
        if (leave_at && !online_test_acted_ && frames_ >= std::strtoull(leave_at, nullptr, 10)) online_test_acted_ = online_leave_wanted_ = true;
        online_play_tick();
        online_session_tick();
        if (seamless_) seamless_tick();
        else if (run_phase_ != Run::None || go_home_at_) run_tick();
        if (frames_ % 600 == 599) bring_home(), keep_character();
        // Testing: as if the player saved some time after progress was taken in.
        if (home_applied_ && frames_ == home_applied_ + 200 && std::getenv("EOS_TEST_SAVE_AFTER_HOME")) save_dirty_ = true;
        if (!net_) return;
        if (!net_->hosting() && frames_ % 30 == 0) keep_result(net_->slot());
        const uint64_t at_frame = frames_ - net_base_;
        net_->done(at_frame, at_frame % netplay::Session::kHashEvery == 0 ? net_hash() : 0);
        if (const uint64_t at = net_->desync(); at && !net_desync_) {
            net_desync_ = true;
            std::fprintf(stderr, "coop: DESYNC at frame %llu\n", (unsigned long long)at);
            ui::push_toast({"warning", "Co-op: the two games are no longer the same", "", std::chrono::seconds(10)});
        }
        if ((frames_ - net_base_) % 600 == 0)
            std::fprintf(stderr, "coop: frame %llu state %016llx\n", (unsigned long long)(frames_ - net_base_), (unsigned long long)net_hash());
    }

    // What both games must agree on. Not all of memory: the two cameras look at different places (cfie::coop_view), so
    // what only draws differs. Taken: the random generators, the story variables, and in a dungeon every monster (all of
    // it but its place on the screen) and where it stands. A difference in the game soon shows in one of these.
    uint64_t net_hash() const {
        std::vector<uint8_t> state;
        const auto take = [&](uint32_t address, uint32_t size) {
            for (uint32_t i = 0; i < size; ++i) state.push_back(uint8_t(runtime_->peek8(address + i)));
        };
        const auto in_ram = [](uint32_t p) { return p >= 0x02000000 && p < 0x02400000; };
        for (int i = 0; i < 8; ++i) state.push_back(uint8_t((frames_ - net_base_) >> (8 * i)));
        take(0x020AF7CC, 2);      // PRNG_SEQUENCE_NUM
        take(0x022AB9EC, 0x400);  // the script variables
        const uint32_t d = runtime_->overlay_loaded(29) ? runtime_->peek32(0x02354138) : 0;  // DUNGEON_PTR
        if (in_ram(d)) {
            take(0x02354170, 0x28);  // DUNGEON_PRNG_STATE and its secondary values
            for (uint32_t i = 0; i < 20; ++i) {  // dungeon::monsters, without monster::pixel_pos (+0x182)
                const uint32_t m = d + 0x7F4 + i * 0x240;
                take(m, 0x182);
                take(m + 0x186, 0x240 - 0x186);
            }
            for (uint32_t i = 0; i < 20; ++i) {  // the team's and the others' entities, up to the animation (+0x2C)
                const uint32_t e = runtime_->peek32(d + 0x12B28 + 4 * i);
                if (in_ram(e)) take(e, 0x2C);
            }
        }
        // Debugging a mismatch: each compared state into that folder, to compare the two games' byte by byte.
        if (const char* to = std::getenv("EOS_HASH_DUMP"))
            std::ofstream(std::string(to) + "/hash." + std::to_string(frames_ - net_base_), std::ios::binary)
                .write(reinterpret_cast<const char*>(state.data()), std::streamsize(state.size()));
        return ntr::hash64(state.data(), state.size());
    }

public:
    int coop_port = 0;                        // --coop-host, --coop-join
    std::string coop_address;
    bool coop_seamless = false;               // --seamless: own games, the others only visit (docs/COOP.md)
    bool coop_from_menu = false;              // started by the Co-op window: giving up goes back to the start screen
    bool explicit_rom = false;                // the ROM was named on the command line

    bool has_online_room() const { return play_.visit() != 0 && !play_.over(); }  // (a failed one is none)

    std::string settings_line() const {
        std::string line = "language=" + std::to_string(int(settings.language));
        for (const auto& [key, value] : emulation_settings(settings)) line += " " + key + "=" + value;
        return line;
    }

    // Story together: what both games must have, and nothing of it goes into the player's settings file.
    void story_settings(ntr::RuntimeOptions& options, int players) {
        settings.coop = true;
        if (players) settings.coop_players = std::clamp(players, 2, 4);
        settings.layout.layout = video::Layout::Single;
        settings.online_enabled = false;  // (invasions and bounties would change one side's game only)
        options.same_console = true;
        settings_path.clear();  // (the session forces some settings, and a guest takes the host's)
    }

    // Connects to the others before the game is made, the interface showing how it stands: by address (--coop-host,
    // --coop-join) or in the online room the player has a ticket for (online_play.hpp; a guest then plays as the host
    // does, story together or seamless). False: no session (given up or failed): the program ends, or starts again
    // without co-op.
    bool connect_coop(const std::vector<uint8_t>& rom, ntr::RuntimeOptions& options) {
        const auto settings_line = [this] { return this->settings_line(); };
        const std::string id = report::version() + " " + ntr::crc32_hex(ntr::crc32(rom));
        const bool online = has_online_room();
        const bool hosting = online ? play_.hosting() : coop_port != 0;
        bool seamless = online ? settings.coop_seamless : coop_seamless;
        const std::uint64_t visit = play_.visit();  // (the room this connects to: another one means it is gone)
        if (online && hosting && !seamless) {
            // Nobody beyond the listing's places can come, so those are not waited for.
            const int listed = netapp::snapshot().own_listing_slots;
            story_settings(options, listed > 0 ? std::min(listed + 1, std::clamp(settings.coop_players, 2, 4)) : 0);
            apply_settings();
        }
        const std::string require = settings_line();
        const int guests = seamless ? 0 : std::clamp(settings.coop_players, 2, 4) - 1;
        const std::string others = guests == 1 ? "player 2" : std::to_string(guests) + " players";
        const std::string waiting = hosting ? "Waiting for " + others : "Joining";
        bool cancelled = false;
        ui::Modal* box = nullptr;
        if (ui_ready_ && !(online && hosting && seamless)) {  // (a seamless host waits for nobody)
            const auto give_up = [&cancelled](ui::Modal& m) { cancelled = true, m.pop(); };
            auto modal = std::make_unique<ui::Modal>(ui::Modal::Props{
                .title = waiting,
                .bodyText = online    ? (hosting ? "The others join your open game." : "Connecting to the host's game.")
                            : hosting ? "The others join with this computer's address and port " + std::to_string(coop_port) + " (UDP)."
                                      : "Looking for the host at " + coop_address + ".",
                .actions = {ui::ModalAction{.label = "Cancel", .onPressed = give_up, .id = "coop-cancel"}},
                .onDismiss = give_up,
            });
            box = modal.get();
            ui::push_document(std::move(modal));
        }
        const auto idle = [this, &cancelled, online, visit] {
            const bool more = ui_frame();
            if (std::exchange(online_leave_wanted_, false)) cancelled = true;
            return more && !cancelled && !play_.over() && !(online && play_.visit() != visit);
        };
        std::string error;
        std::unique_ptr<netplay::Session> session;
        idle();  // (the window shows first)
        const netplay::Start start = seamless ? netplay::Start{kSeamless, {}, {}} : netplay::Start{require, options.save_data, options.wifi_settings};
        if (hosting) {
            if (online) {
                session = netplay::Session::host(play_.carrier(), id, start, 600, error, idle, guests);
            } else {
                std::fprintf(stderr, "coop: waiting for %s on UDP port %d\n", others.c_str(), coop_port);
                session = netplay::Session::host(uint16_t(coop_port), id, start, 600, error, idle, guests);
            }
        } else {
            const std::vector<uint8_t> own = !online && seamless ? std::vector<uint8_t>{} : character_to_bring();
            session = online ? netplay::Session::join(play_.carrier(), id, 60, error, idle, own)
                             : netplay::Session::join(coop_address, id, 60, error, idle, own);
            if (session && online) {
                seamless = session->start().require == kSeamless;  // (as the host plays)
                if (!seamless) {
                    story_settings(options, 0);
                    apply_settings();
                }
            }
            if (session && (session->start().require == kSeamless) != seamless) {
                error = seamless ? "that game is online co-op, not seamless" : "that game is seamless play";
                session.reset();
            }
            if (session && !seamless) {
                apply_emulation_settings(settings, session->start().require);
                if (session->start().require != settings_line()) {
                    error = "cannot use the host's settings\n  host: " + session->start().require + "\n  here: " + settings_line();
                    session.reset();
                }
            }
            if (session && !seamless) {
                options.save_data = session->start().save;
                options.wifi_settings = session->start().console;
                read_only_save = true;  // (it is the host's game)
            }
        }
        if (box && !cancelled) box->pop();
        if (!session) {
            if (online && (play_.over() || play_.visit() != visit)) error = "the connection did not come about";
            std::fprintf(stderr, "coop: %s\n", cancelled ? "cancelled" : error.c_str());
            if (online && play_.visit() == visit) play_.leave();
            if (!cancelled) tell("Co-op did not start", error);
            if ((coop_from_menu || (online && !online_test_role())) && !quit_requested_) back_to_start();
            return false;
        }
        std::fprintf(stderr, "coop: connected\n");
        if (online) {
            online_visit_ = visit;
            online_story_ = !seamless;
            // A shared story takes nobody once it has begun: off the list, or people would ask and wait for nothing.
            if (hosting && !seamless) netapp::post(skyonline::Command::remove_listing());
            if (!online_test_role()) coop_from_menu = true;  // (when it ends: back to the start screen)
        }
        if (seamless) {
            run_game_ = id;
            seamless_ = std::move(session);
            cfie::seamless = true;
            return true;
        }
        start_netplay(std::move(session));
        return true;
    }

    // ---- online play (online_play.hpp; docs/COOP.md "Online") ----

    // Testing: EOS_ONLINE_TEST=host|join makes a run do by itself what the player does in the Online window: register,
    // open a game, or ask to join the first one listed (from frame EOS_ONLINE_TEST_AT on). Never set in normal play.
    // EOS_ONLINE_TEST_LEAVE=frame: the player leaves the game then; EOS_ONLINE_TEST_KICK=frame: the host removes a
    // player. All of it exists only in test builds (EOS_ONLINE_TEST_HOOKS, game/CMakeLists.txt).
    static const char* online_test_env([[maybe_unused]] const char* name) {
#ifdef EOS_ONLINE_TEST_HOOKS
        return std::getenv(name);
#else
        return nullptr;
#endif
    }
    static const char* online_test_role() {
        static const char* const role = online_test_env("EOS_ONLINE_TEST");
        return role;
    }
    // Such a run of a story-together game waits for its room before the game is made.
    bool online_test_waits() const { return online_test_role() && !settings.coop_seamless && !online_test_env("EOS_ONLINE_TEST_AT"); }

    void online_test_step(skyonline::Service& service) {
        static const char* const at = online_test_env("EOS_ONLINE_TEST_AT");
        static const char* const kick_at = online_test_env("EOS_ONLINE_TEST_KICK");
        const auto due = [this](const char* frame) { return frame && !online_test_acted_ && frames_ >= std::strtoull(frame, nullptr, 10); };
        if (due(kick_at))
            for (const skyonline::MemberInfo& m : play_.members())
                if (m.slot != 0) {
                    online_test_acted_ = true;
                    play_.kick(m.slot);
                    break;
                }
        const uint64_t now = SDL_GetTicks();
        if (now < online_test_next_) return;
        online_test_next_ = now + 500;
        const bool host = std::string_view(online_test_role()) == "host";
        const skyonline::Snapshot s = service.snapshot();
        if (!s.last_error.empty()) std::fprintf(stderr, "online test: %s\n", s.last_error.c_str());
        if (s.state == skyonline::ServiceState::NeedsAccount) {
            netapp::post(skyonline::Command::registration(host ? "Hosting" : "Joining"));
            online_test_next_ = now + 2000;  // (the server's rate limit per address)
            return;
        }
        if (s.state != skyonline::ServiceState::Online || (at && frames_ < std::strtoull(at, nullptr, 10))) return;
        if (play_.visit() || online_test_acted_) return;  // (left or removed on purpose: not asked for again)
        if (host && s.own_listing_id.empty()) {
            skyonline::ListingSpec spec;
            spec.slots = settings.coop_seamless ? 3 : std::clamp(settings.coop_players, 2, 4) - 1;
            spec.build = netapp::build_id();
            spec.rom = netapp::rom_id();
            netapp::post(skyonline::Command::publish_listing(spec));
            online_test_next_ = now + 3000;
        } else if (!host) {
            if (std::any_of(s.outgoing_joins.begin(), s.outgoing_joins.end(),
                            [](const skyonline::OutgoingJoin& j) { return j.state == skyonline::OutgoingJoin::State::Waiting; }))
                return;
            if (!s.listings.empty() && online_test_listed_) {
                netapp::post(skyonline::Command::join_listing(s.listings.front().id));
                online_test_listed_ = false;
            } else {
                netapp::post(skyonline::Command::refresh_listings());
                online_test_listed_ = true;
            }
            online_test_next_ = now + 1500;
        }
    }

    // Every frame, also while something is waited for: the relay link and what it says, and what friends see. Never ends a
    // netplay session (that is online_session_tick's, between frames).
    void online_play_tick() {
        const std::shared_ptr<skyonline::Service> service = netapp::service();
        play_.tick(service, settings.net_relay, netapp::data_dir());
        for (const online_play::Note& n : play_.take_notes()) online_note(n.title, n.text, n.bad);
        if (!service) return;
        // A story that runs takes nobody: a shared one whatever the setting says by now, one played alone in that mode.
        const bool closed = runtime_ != nullptr && !seamless_ && (!settings.coop_seamless || (online_story_ && online_visit_));
        service->set_closed(closed);
        if (online_test_role()) online_test_step(*service);
        const uint64_t now = SDL_GetTicks();
        if (now < online_status_next_) return;
        online_status_next_ = now + 500;
        const bool eu = netapp::rom_id().rfind("eu-", 0) == 0;  // (the only ROM whose memory is read here)
        int dungeon = -1;
        if (eu && runtime_ && runtime_->overlay_loaded(29)) {
            const uint32_t d = runtime_->peek32(0x02354138);  // DUNGEON_PTR
            if (d >= 0x02000000 && d < 0x02400000 && runtime_->peek8(d + 0x749)) dungeon = int(runtime_->peek8(d + 0x748));
        }
        const skyonline::Snapshot snap = service->snapshot();
        // Listed but taking nobody (the story was started without waiting for guests): off the list.
        if (closed && !snap.own_listing_id.empty()) netapp::post(skyonline::Command::remove_listing());
        const bool open = online_play::can_join(!snap.own_listing_id.empty(), snap.own_listing_free, play_.guest(), settings.coop_seamless,
                                                runtime_ != nullptr, coop_port || !coop_address.empty());
        service->set_status(online_play::presence_of(eu, runtime_ && ground_, dungeon, open));
    }

    void online_note(const std::string& title, const std::string& message, bool bad) {
        std::fprintf(stderr, "online: %s%s%s\n", title.c_str(), online_test_role() ? ": " : "", online_test_role() ? message.c_str() : "");
        if (!ui_ready_) return;
        ui::push_toast({bad ? "warning" : "info", title, netui::toast_text(message), std::chrono::seconds(6)});  // (tags: others' words)
    }

    // The netplay session's waits: given up when its online connection has ended for good or the player leaves. The wait
    // is inside the session: it is only ended between frames (online_session_tick).
    bool session_idle() {
        if (online_story_) {
            online_play_tick();
            if (online_leave_wanted_ || !online_end_.empty() || play_.visit() != online_visit_ || play_.over()) return false;
        }
        return pump_events();
    }

    // Between frames of a running game, and the only place where a session is ended for the online side ("Leave", a
    // visit that is over): the netplay session of the current visit (seamless play; a story shared from the start screen
    // is connect_coop's).
    void online_session_tick() {
        const bool leave = std::exchange(online_leave_wanted_, false);
        if (online_story_ && online_visit_) return story_session_tick(leave);
        if (leave) return online_leave();
        const uint64_t visit = play_.visit();
        if (online_visit_ && (visit != online_visit_ || play_.over())) end_online_session();
        if (!visit) return;
        if (play_.over()) return play_.drop();  // (the link has dealt with its files)
        if (coop_port || !coop_address.empty()) {
            online_note("Online play", "This game is already in a co-op session by address.", true);
            return play_.leave();
        }
        const std::string id = report::version() + " " + ntr::crc32_hex(checkpoint_rom_);
        if (visit != online_visit_) {
            online_visit_ = visit;
            online_story_ = false;
            if (seamless_ || net_) {
                online_note("Online play", "Already playing together.", true);
                return online_leave();
            }
            std::string error;
            if (play_.hosting()) {
                if (!settings.coop_seamless) {
                    online_note("Online play", "To play your story together, open your game from the start screen.", true);
                    return online_leave();
                }
                seamless_joined(netplay::Session::host(play_.carrier(), id, netplay::Start{kSeamless, {}, {}}, 0, error, {}, 0), id);
            } else {
                joining_ = netplay::Session::joining(play_.carrier(), id);
                joining_since_ = SDL_GetTicks();
            }
        }
        if (!joining_) return;
        if (joining_->joined()) {
            if (joining_->start().require != kSeamless) {
                online_note("Cannot join", "That game shares the host's story: join it from the start screen.", true);
                return online_leave();
            }
            seamless_joined(std::move(joining_), id);
        } else if (!joining_->error().empty() || SDL_GetTicks() - joining_since_ > 60000) {
            online_note("Cannot join", joining_->error().empty() ? "The host does not answer." : joining_->error(), true);
            online_leave();
        }
    }

    // A shared story ends with its visit: a guest's game is the host's save, so it ends (net_frame); the host plays on
    // alone. A guest whose link is over plays what has already arrived, and ends when there is nothing left to wait for
    // (session_idle): a host that finishes closes its room with the last frames still on their way through.
    void story_session_tick(bool leave) {
        const bool current = play_.visit() == online_visit_;
        if (net_ && !net_->hosting()) {
            if (leave) online_end_ = "You left the game.";
            return;
        }
        if (!leave && current && !play_.over()) return;
        net_.reset();  // (the goodbye, while the link is there)
        if (leave) play_.leave();
        else if (current) play_.drop();  // (the link has dealt with its files)
        online_story_ = false;
        online_visit_ = 0;
        std::fprintf(stderr, "coop: the shared game is over\n");
        ui::push_toast({"info", "Co-op is over", "You play on alone.", std::chrono::seconds(6)});
    }

    void seamless_joined(std::unique_ptr<netplay::Session> session, const std::string& id) {
        if (!session) return online_leave();
        run_game_ = id;
        seamless_ = std::move(session);
        seamless_present_ = 0;
        cfie::seamless = true;
        std::fprintf(stderr, "coop: connected\n");
    }

    // The seamless session of a visit that is over or was left ends; the game goes on alone.
    void end_online_session() {
        joining_.reset();
        online_visit_ = 0;
        if (!seamless_) return;
        if (run_phase_ != Run::None) run_alone("the connection is gone");
        for (int k = 1; k < 4; ++k) coop::set_other(k, {});
        seamless_.reset();
        std::fprintf(stderr, "seamless: the online game is over\n");
    }

    // The player ends it ("Leave"): the goodbye goes through the link before the link goes.
    void online_leave() {
        end_online_session();
        play_.leave();
    }

    // At the end of the program's game: the session's goodbye, then the room's.
    void close_online() {
        joining_.reset();
        // A shared story that ended because the other side went silent: no goodbye to the room, the link's files stay (so
        // that a reconnect can take the visit up again).
        if (online_story_ && net_end_ == netplay::End::HostSilent) play_.drop();
        if (online_visit_) seamless_.reset(), net_.reset();
        online_visit_ = 0;
        play_.shutdown();
    }

    void install_room_hooks() {
        netapp::RoomHooks hooks;
        hooks.members = [this] {
            std::vector<netapp::Member> out;
            for (const skyonline::MemberInfo& m : play_.members()) out.push_back({int(m.slot), m.tag});
            return out;
        };
        hooks.kick = [this](int slot) { play_.kick(uint8_t(slot)); };
        hooks.leave = [this] { online_leave_wanted_ = true; };  // (from inside the window: carried out between frames)
        netapp::set_room_hooks(std::move(hooks));
    }

    std::filesystem::path character_path() const { return std::filesystem::path(save_path_) += ".coopchar"; }
    // Playing alone: who this player's hero is now, for joining someone's co-op with it (docs/COOP.md "Own characters").
    // Guest: what the dungeons make of the character brought along, kept beside the own save with what was brought and
    // the items earned: [entry now][entry as brought][items, 6 bytes each]. Written whenever it changes, so leaving or
    // losing the connection keeps what there was.
    std::filesystem::path result_path() const { return std::filesystem::path(save_path_) += ".coopresult"; }
    struct Home {
        std::vector<uint8_t> now, brought, items;
    };
    Home read_result() const {
        std::ifstream in(result_path(), std::ios::binary);
        const std::vector<uint8_t> all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Home h;
        if (all.size() < 2 * coop::kCharacter || (all.size() - 2 * coop::kCharacter) % 6 != 0) return h;
        h.now.assign(all.begin(), all.begin() + coop::kCharacter);
        h.brought.assign(all.begin() + coop::kCharacter, all.begin() + 2 * coop::kCharacter);
        h.items.assign(all.begin() + 2 * coop::kCharacter, all.end());
        if (!coop::peer::progress_ok(h.now, h.brought, h.items)) return {};
        return h;
    }
    void write_result(const Home& h) const {
        std::vector<uint8_t> all = h.now;
        all.insert(all.end(), h.brought.begin(), h.brought.end());
        all.insert(all.end(), h.items.begin(), h.items.end());
        const std::filesystem::path part = std::filesystem::path(result_path()) += ".part";
        std::ofstream out(part, std::ios::binary);
        out.write(reinterpret_cast<const char*>(all.data()), std::streamsize(all.size()));
        out.close();
        std::error_code ec;
        if (out) std::filesystem::rename(part, result_path(), ec);
    }
    // Joining: the character to bring. Progress not yet taken into the own game comes along (and stays recorded).
    std::vector<uint8_t> character_to_bring() {
        std::vector<uint8_t> own;
        if (save_path_.empty()) return own;
        std::ifstream in(character_path(), std::ios::binary);
        own.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (!coop::character_ok(own)) return {};
        home_ = {{}, own, {}};
        home_refused_told_ = false;
        const Home before = read_result();
        if (!before.now.empty() && std::equal(own.begin() + 0xC, own.begin() + 0xE, before.brought.begin() + 0xC) &&
            std::equal(own.begin() + 0x5E, own.end(), before.brought.begin() + 0x5E)) {
            home_ = {{}, before.brought, before.items};
            own = before.now;
        }
        std::fprintf(stderr, "coop: bringing your own character (species %u, level %u)\n", unsigned(own[0xC] | own[0xD] << 8), unsigned(own[2]));
        return own;
    }
    void keep_result(int slot) {
        const coop::Progress& p = coop::progress(slot);
        if (p.revision == home_kept_ || p.entry.size() != coop::kCharacter || home_.brought.empty() || save_path_.empty()) return;
        home_kept_ = p.revision;  // (looked at once, kept or not)
        Home h{p.entry, home_.brought, home_.items};
        h.items.insert(h.items.end(), p.items.begin(), p.items.end());
        // (it grew out of the host's game: what is not a possible character or bag is not taken into this player's save)
        if (!coop::peer::progress_ok(h.now, h.brought, h.items)) {
            std::fprintf(stderr, "coop: progress with impossible values is not kept\n");
            if (!std::exchange(home_refused_told_, true))
                ui::push_toast({"warning", "Co-op: your character's progress has impossible values and is not kept.", "", std::chrono::seconds(8)});
            return;
        }
        home_stale_ = true;  // (something this game has not taken in yet)
        write_result(h);
        std::fprintf(stderr, "coop: kept your character's progress (level %u, %zu items)\n", unsigned(p.entry[2]), h.items.size() / 6);
    }
    // The save was written after progress was taken in: it is the game's now. Items that found no room stay recorded.
    void home_saved() {
        if (!home_applied_ || home_stale_ || frames_ < home_applied_ + 120 || runtime_->peek32(0x02354138)) return;
        home_applied_ = 0;
        Home h = read_result();
        if (h.now.empty()) return;
        h.brought = h.now;
        h.items = coop::undelivered();
        home_given_ = h.items.size();
        std::error_code ec;
        if (h.items.empty()) std::filesystem::remove(result_path(), ec);
        else write_result(h);
    }
    // Alone again: the hero gets the experience, level and stats from co-op, and the partner is raised to the same level.
    // Values only ever rise, so doing it again (the game was not saved in between) changes nothing more.
    void bring_home() {
        if (net_ || read_only_save || save_path_.empty() || runtime_->peek32(0x02354138) || tail_ == Tail::Watching) return;
        if (go_home_at_ || coop::run::borrowed()) return;  // (this player's own state is about to be put back)
        const Home home = read_result();
        if (home.now.empty() || (home_applied_ && !home_stale_)) return;
        const std::vector<uint8_t>&now = home.now, &brought = home.brought;
        const uint32_t table = runtime_->peek32(0x020B138C);
        if (table < 0x02000000 || table >= 0x02400000) return;
        const auto byte = [&](uint32_t at) { return runtime_->peek8(at) & 0xFFu; };
        const auto half = [&](uint32_t at) { return byte(at) | byte(at + 1) << 8; };
        const auto poke16 = [&](uint32_t at, uint32_t v) { runtime_->poke8(at, v & 0xFF), runtime_->poke8(at + 1, (v >> 8) & 0xFF); };
        const auto of = [](const std::vector<uint8_t>& e, size_t at) { return uint32_t(e[at] | e[at + 1] << 8); };
        const uint32_t exp_now = of(now, 0x18) | of(now, 0x1A) << 16, exp_brought = of(brought, 0x18) | of(brought, 0x1A) << 16;
        // The hero (stored member 0) must be the one that was brought: species, name, and no less experienced.
        const uint32_t exp = runtime_->peek32(table + 0x10);
        if (!(byte(table) & 1) || half(table + 4) != of(brought, 0xC) || exp < exp_brought) return;
        for (uint32_t i = 0; i < 10; ++i) {
            if (byte(table + 0x3A + i) != brought[0x5E + i]) return;
            if (!brought[0x5E + i]) break;
        }
        const uint32_t roster = runtime_->peek32(table + 0x984C);
        // Raises stored member `index` and its place in the active team. `stats`: HP, then the four.
        const auto raise = [&](uint32_t index, uint32_t level, uint32_t total, uint32_t iq, const int (&stats)[5]) {
            const uint32_t m = table + index * 0x44;
            const auto put = [&](uint32_t lv, uint32_t iq_at, uint32_t hp, uint32_t four, uint32_t exp_at) {
                runtime_->poke8(lv, std::max(byte(lv), level));
                poke16(iq_at, std::max(half(iq_at), iq));
                poke16(hp, std::max(half(hp), uint32_t(std::min(stats[0], 999))));
                for (uint32_t i = 0; i < 4; ++i)
                    runtime_->poke8(four + i, std::max(byte(four + i), uint32_t(std::min(stats[i + 1], 255))));
                poke16(exp_at, total & 0xFFFF), poke16(exp_at + 2, total >> 16);
            };
            put(m + 1, m + 8, m + 0xA, m + 0xC, m + 0x10);
            for (uint32_t i = 0; i < 4 && roster >= 0x02000000 && roster < 0x02400000; ++i) {
                const uint32_t e = roster + i * uint32_t(coop::kCharacter);
                if ((byte(e) & 1) && half(e + 8) == index) put(e + 2, e + 6, e + 0x10, e + 0x12, e + 0x18);
            }
        };
        const int hero[5] = {int(of(now, 0x10)), now[0x12], now[0x13], now[0x14], now[0x15]};
        const bool gained = exp < exp_now;
        if (gained) raise(0, now[2], exp_now, of(now, 6), hero);
        // Moves: taken over if the hero still knows what it knew when it left.
        bool same = true, changed = false;
        for (uint32_t i = 0; i < 4; ++i) {
            const uint32_t g = table + 0x22 + 6 * i;
            const size_t at = 0x1C + 8 * i;
            const uint32_t has = (byte(g) & 1) ? half(g + 2) : 0, left = (brought[at] & 1) ? of(brought, at + 4) : 0,
                           got = (now[at] & 1) ? of(now, at + 4) : 0;
            same &= has == left || (!home_moves_.empty() && has == ((home_moves_[at] & 1) ? of(home_moves_, at + 4) : 0));
            changed |= has != got;
        }
        for (uint32_t i = 0; same && changed && i < 4; ++i) {
            const uint32_t g = table + 0x22 + 6 * i;
            const size_t at = 0x1C + 8 * i;
            runtime_->poke8(g, now[at]), poke16(g + 2, of(now, at + 4)), runtime_->poke8(g + 4, now[at + 7]);
            for (uint32_t r = 0; r < 4 && roster >= 0x02000000 && roster < 0x02400000; ++r) {
                const uint32_t e = roster + r * uint32_t(coop::kCharacter);
                if ((byte(e) & 1) && half(e + 8) == 0)
                    for (uint32_t k = 0; k < 8; ++k) runtime_->poke8(e + 0x1C + 8 * i + k, now[at + k]);
            }
        }
        const uint32_t m = table + 0x44;  // the partner (stored member 1)
        const int species = int(half(m + 4)), level = int(byte(m + 1));
        if (gained && (byte(m) & 1) && level < now[2]) {
            int stats[5] = {int(half(m + 0xA)), int(byte(m + 0xC)), int(byte(m + 0xD)), int(byte(m + 0xE)), int(byte(m + 0xF))};
            levels.add_gains(species, level, now[2], stats);
            if (const int total = levels.total_exp(species, now[2]); total >= 0) raise(1, now[2], uint32_t(total), half(m + 8), stats);
        }
        std::vector<uint8_t> pending = coop::undelivered();
        if (home_given_ < home.items.size()) pending.insert(pending.end(), home.items.begin() + home_given_, home.items.end());
        coop::deliver(pending);
        home_given_ = home.items.size(), home_moves_ = now;
        home_applied_ = frames_, home_stale_ = false;
        if (!gained && !(same && changed) && home.items.empty()) return;
        std::fprintf(stderr, "coop: brought home: hero level %u exp %u, partner level %u%s, %zu items\n", unsigned(byte(table + 1)),
                     unsigned(runtime_->peek32(table + 0x10)), unsigned(byte(table + 0x44 + 1)), same && changed ? ", new moves" : "",
                     home.items.size() / 6);
        ui::push_toast({"info", "Co-op: your team has what it earned in your friend's game. Save to keep it.", "", std::chrono::seconds(8)});
    }
    void keep_character() {
        if (net_ || read_only_save || save_path_.empty()) return;
        const uint32_t table = runtime_->peek32(0x020B138C);  // TEAM_MEMBER_TABLE_PTR
        if (table < 0x02000000 || table >= 0x02400000) return;
        const uint32_t roster = runtime_->peek32(table + 0x984C);
        if (roster < 0x02000000 || roster >= 0x02400000) return;
        for (int i = 0; i < 4; ++i) {
            const uint32_t at = roster + uint32_t(i) * uint32_t(coop::kCharacter);
            std::vector<uint8_t> entry(coop::kCharacter);
            for (size_t k = 0; k < entry.size(); ++k) entry[k] = uint8_t(runtime_->peek8(at + uint32_t(k)));
            if (!coop::character_ok(entry) || entry[8] || entry[9]) continue;  // (member 0: the hero)
            if (entry == character_kept_) return;
            if (std::ofstream out(character_path(), std::ios::binary); out.write(reinterpret_cast<const char*>(entry.data()), std::streamsize(entry.size())))
                character_kept_ = entry;
            return;
        }
    }

    // After the game: why a guest's session ended, if the player did not end it.
    void coop_over() {
        if (net_over_.empty() || quit_requested_) return;
        tell("Co-op ended", net_over_);
        if (coop_from_menu && !quit_requested_) back_to_start();
    }

    // Co-op netplay: every peer gets the same width from the game (a 16:9 picture, unless a shape is chosen).
    void start_netplay(std::unique_ptr<netplay::Session> session) {
        net_ = std::move(session);
        net_end_ = netplay::End::None;
        cfie::coop_view = net_->slot();  // (each sees their own Pokemon)
        for (int k = 1; k < 4; ++k) {  // (host) the guests' own characters go to every game with the first frame
            const std::vector<uint8_t> own = net_->character(k);
            if (!coop::character_ok(own)) continue;
            std::string step = "char " + std::to_string(k) + " ";
            for (const uint8_t v : own) step += "0123456789abcdef"[v >> 4], step += "0123456789abcdef"[v & 15];
            std::fprintf(stderr, "coop: player %d brings species %u\n", k + 1, unsigned(own[0xC] | own[0xD] << 8));
            coop::set_character(k, own);
            compare_steps_.push_back(step);
        }
        restore_extra_ = window_extra(1280, 720);
        if (!net_->hosting()) unpaced = true;  // (the host's frames set the pace)
        if (!net_->hosting()) ach_paused_ = true;  // (it is the host's save: the guest earns nothing from it)
    }

private:

public:
    void start_checkpoint(const std::vector<uint8_t>& rom, const ntr::RuntimeOptions& options) {
        checkpoint_rom_ = ntr::crc32(rom);
        checkpoint_save_ = options.save_data;
        checkpoint_wifi_ = options.wifi_settings;
        if (!save_path_.empty()) {
            std::filesystem::path beside = save_path_;
            beside += ".invasion";
            std::ifstream in(beside, std::ios::binary);
            checkpoint_invasion_.assign(std::istreambuf_iterator<char>(in), {});
            std::filesystem::path wanted = save_path_;
            wanted += ".bounty";
            std::ifstream bounties(wanted, std::ios::binary);
            checkpoint_bounty_.assign(std::istreambuf_iterator<char>(bounties), {});
        }
        checkpoint_settings_.push_back({0, settings});
        const auto dir = report::data_dir() / "sessions";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        checkpoint_input_ = dir / ("inputs-" + report::timestamp() + "-" + std::to_string(SDL_GetTicksNS()) + ".txt");
        if (!checkpoint_recorder_.open(checkpoint_input_))
            std::fprintf(stderr, "bug checkpoints unavailable: cannot record input\n");
    }

private:
    // Puts edited settings into effect as they are changed (the game is running behind the menu).
    void apply_settings() {
        settings_dirty_ = true;
        configure_online();  // (switched off: nothing more is sent from now on)
        if (checkpoint_recorder_.is_open()) checkpoint_settings_.push_back({uint64_t(frames_), settings});
        // A setting that changes the emulation, changed during a recording: the replay drifts from here.
        if (recorder.is_open()) {
            const auto now = emulation_settings(settings);
            for (const auto& [key, value] : now)
                if (emulation_last_[key] != value)
                    recorder.warning(frames_ + 1, key + " changed to " + value + ": the replay drifts after this frame");
            emulation_last_ = now;
        }
        if (settings.fullscreen != fullscreen_) set_fullscreen(settings.fullscreen);
        if (!fullscreen_ && (settings.window_width != applied_window_width_ ||
                             settings.window_height != applied_window_height_)) {
            main_thread::run([&] {
                SDL_RestoreWindow(window_);
                SDL_SetWindowSize(window_, settings.window_width, settings.window_height);
                SDL_SyncWindow(window_);
                // A tiling compositor can keep its own size without sending a resize event.
                SDL_GetWindowSize(window_, &settings.window_width, &settings.window_height);
            });
            applied_window_width_ = settings.window_width;
            applied_window_height_ = settings.window_height;
        }
        ui::apply_scale();
        update_layout();
        sync_video();
        if (audio_) SDL_SetAudioStreamGain(audio_, settings.volume / 100.0f);
        speed_audio();
        cfie::fast_saving = settings.fast_saving;
        cfie::dungeon_speed = settings.dungeon_speed;
        cfie::text_speed = settings.text_speed;
        apply_qol(settings);
        title_dirty_ = true;
    }

    // The bindable app actions (pressed once).
    void app_action(input::Action a) {
        video::LayoutSettings& layout = settings.layout;
        switch (a) {
        case input::Action::Fullscreen: toggle_fullscreen(); return;
        case input::Action::ShowControls:
            settings.controls_overlay = !settings.controls_overlay;
            if (checkpoint_recorder_.is_open()) checkpoint_settings_.push_back({uint64_t(frames_), settings, 2});
            settings_dirty_ = true;
            return;
        case input::Action::ShowOriginal:  // (debugging: native rendering vs the game's own, at once)
            settings.show_original = !settings.show_original;
            apply_settings();
            ui::push_toast({"info", settings.show_original ? "Original rendering" : "Native rendering",
                            settings.show_original ? "Everything is drawn by the game itself. F1 > Debug has the parts."
                                                   : "The native parts chosen in F1 > Debug are drawn by the port.",
                            std::chrono::seconds(2)});
            return;
        case input::Action::CycleView: {
            const View v = next_view(view_mode(settings));
            set_view_mode(settings, v);
            apply_settings();
            const SDL_Scancode key = settings.controls.key[int(input::Action::CycleView)];
            ui::push_toast({"info", std::string("View: ") + view_label(v),
                            (key != SDL_SCANCODE_UNKNOWN ? input::key_label(key) : std::string("The view key")) + " switches DS / 16:9 / 21:9.",
                            std::chrono::seconds(2)});
            return;
        }
        case input::Action::SpeedUp: {
            fast_forward_ = !fast_forward_;
            speed_audio();
            next_frame_ = std::chrono::steady_clock::now();  // (pace() starts again from now)
            emu_time_ = 0;
            const std::string amount = settings.speedup ? std::to_string(settings.speedup) + "x" : std::string("as fast as possible");
            ui::push_toast({"info", fast_forward_ ? "Speed-up on" : "Speed-up off",
                            fast_forward_ ? "The game runs " + amount + " (Settings > Game > Speed-up)." : "Back to the DS's speed.",
                            std::chrono::seconds(2)});
            return;
        }
        case input::Action::DungeonSpeed: {  // (a setting: recorded, so a replay repeats it)
            if ((restore_frame || !script.empty()) && !mix_real_input) return;
            settings.dungeon_speed = settings.dungeon_speed % 4 + 1;
            apply_settings();
            ui::push_toast({"info", "Dungeon speed " + std::to_string(settings.dungeon_speed) + "x",
                            "Walking, messages and animations in dungeons (Settings > Game > Dungeon speed).",
                            std::chrono::seconds(2)});
            return;
        }
        case input::Action::UseMove1:
        case input::Action::UseMove2:
        case input::Action::UseMove3:
        case input::Action::UseMove4: {  // (recorded as script steps, so a replay repeats them)
            if ((restore_frame || !script.empty()) && !mix_real_input) return;
            if (!runtime_->overlay_loaded(29)) return;
            const int n = int(a) - int(input::Action::UseMove1) + 1;
            const std::string step = "move " + std::to_string(n);
            cfie::request_move = n;
            recorder.command(frames_ + 1, step);
            checkpoint_recorder_.command(frames_ + 1, step);
            if (compare_ || net_) compare_steps_.push_back(step);
            return;
        }
        case input::Action::AutoExplore: {  // (recorded as script steps, so a replay repeats them)
            if ((restore_frame || !script.empty()) && !mix_real_input) return;
            if (!runtime_->overlay_loaded(29)) {
                ui::push_toast({"info", "Auto-explore", "Only in a dungeon.", std::chrono::seconds(2)});
                return;
            }
            set_explore(!cfie::auto_explore);
            if (cfie::auto_explore)
                ui::push_toast({"info", "Auto-explore", "The leader explores the floor. Any button but B stops it.", std::chrono::seconds(2)});
            return;
        }
        case input::Action::WarpStairs:
        case input::Action::LevelUp:
        case input::Action::SkipFloors: {  // (cheats: recorded as script steps, so a replay repeats them)
            const char* title = a == input::Action::WarpStairs ? "Onto the stairs" : a == input::Action::LevelUp ? "Team +5 levels" : "Skip floors";
            if ((restore_frame || !script.empty()) && !mix_real_input) return;  // (a replay's own steps do this)
            if (net_ || seamless_) {
                ui::push_toast({"info", title, "Cheats are off in online play.", std::chrono::seconds(2)});
                return;
            }
            if (!runtime_->overlay_loaded(29)) {
                ui::push_toast({"info", title, "Only in a dungeon.", std::chrono::seconds(2)});
                return;
            }
            if (!dev_build() && !ach_paused_ && !ach_pause_agreed_) {  // (release: ask first; the key is pressed again by the answer)
                confirm_achievement_pause(std::string("The cheat \"") + title + "\"", [this, a] { app_action(a); });
                return;
            }
            const std::string step = a == input::Action::WarpStairs ? "stairs" : a == input::Action::LevelUp ? "levelup 5" : "skipfloors";
            if (a == input::Action::WarpStairs) cfie::request_stairs = true;
            else if (a == input::Action::LevelUp) cfie::request_levels = 5;
            else cfie::request_skip = true;
            achievements_casual("cheats");
            recorder.command(frames_ + 1, step);
            checkpoint_recorder_.command(frames_ + 1, step);
            if (compare_ || net_) compare_steps_.push_back(step);
            ui::push_toast({"info", title, "When the game waits for your next move.", std::chrono::seconds(2)});
            return;
        }
        case input::Action::ShowHotkeys: ui::open_hotkeys(); return;
        // (fixed keys until 0.5.5: Shift+F10, Shift+F4, F5-F9 by default)
        case input::Action::CycleLayout: layout.layout = video::Layout((int(layout.layout) + 1) % 5); break;
        case input::Action::SideScreenPosition:
            if (layout.layout != video::Layout::MainSide) return;
            layout.side_align = video::Align((int(layout.side_align) + 1) % 3);
            break;
        case input::Action::CycleRenderer:
            settings.renderer = kComputeRenderer ? ntr::Renderer((int(settings.renderer) + 1) % 3)
                                : settings.renderer == ntr::Renderer::Software ? ntr::Renderer::OpenGL : ntr::Renderer::Software;
            break;
        case input::Action::ResolutionDown:  // (stepping past 1x or 16x returns to matching the window)
        case input::Action::ResolutionUp: {
            const int scale = runtime_->video().scale;
            if (a == input::Action::ResolutionDown) settings.scale = settings.scale == 0 ? std::max(1, scale - 1) : settings.scale - 1;
            else settings.scale = settings.scale == 0 ? std::min(16, scale + 1) : (settings.scale + 1) % 17;
            break;
        }
        case input::Action::CycleFilter: settings.filter = video::Filter((int(settings.filter) + 1) % 3); break;
        case input::Action::CycleFrameRate:  // 3D at 30 fps, 60 fps, the display's refresh rate
            settings.display_rate = settings.interpolate && !settings.display_rate;
            settings.interpolate = !settings.interpolate || settings.display_rate;
            break;
        case input::Action::SwapScreens:
            layout.swap = !layout.swap;
            ui::push_toast({"info", layout.swap ? "Showing the bottom screen" : "Showing the top screen", "Press the same key again to switch back.", std::chrono::seconds(3)});
            break;
        case input::Action::OtherScreen:
            if (layout.layout != video::Layout::Single) return;
            layout.second_screen = !layout.second_screen;
            ui::push_toast({"info", layout.second_screen ? "Small second screen on" : "Small second screen off", "Press the same key again to switch it back.", std::chrono::seconds(3)});
            break;
        default: return;
        }
        settings_dirty_ = true;
        update_layout();
        sync_video();
        title_dirty_ = true;
    }


    // Asks the runtime for new renderer settings when the settings or the window size call for them.
    // The picture's extra width on each side: from the preset, or (Auto) from the window's shape, for a layout where the
    // main screen has the whole window.
    // native: as wide as native floors draw (the game's own reach, cfie::view_extra, is always this one, so how the picture is drawn
    // does not change the game).
    int wanted_extra() const { return wanted_extra(native_wide_floors()); }
    // The width the renderer is given: a new wanted width once it has held for kWidthSettle frames. A scene starting on the
    // last map asked for one width and two frames later its own map (a "fit" row) another: the picture changed size twice
    // in its fade-in (guild entrance, 100 then 72 px at 21:9; user: "a 1 frame glitch after the guild door cutscene").
    // Entering or leaving a dungeon or ground mode takes the new width at once.
    static constexpr uint64_t kWidthSettle = 6;
    int settled_extra_ = -1, pending_extra_ = -1;
    uint64_t pending_since_ = 0;
    void settle_extra(bool at_once) {
        const int want = wanted_extra();
        if (want != pending_extra_) pending_extra_ = want, pending_since_ = frames_;
        if (settled_extra_ < 0 || at_once || frames_ - pending_since_ >= kWidthSettle) settled_extra_ = want;
    }
    // (`pictures` false: as if no still picture were shown, the width the next map gets)
    int wanted_extra(bool native, bool pictures = true) const {
        if (const char* force = std::getenv("EOS_FORCE_EXTRA"); force && settings.aspect == Aspect::Auto && !restore_frame) {  // testing: a fixed width in any layout, from the frame EOS_GROUND_AT (0 = always)
            const char* at = std::getenv("EOS_GROUND_AT");
            if (const char* dip = std::getenv("EOS_WIDE_DIP")) {
                unsigned long long a = 0, b = 0;
                if (std::sscanf(dip, "%llu:%llu", &a, &b) == 2 && frames_ >= a && frames_ < b) return 0;
            }
            return !at || frames_ >= std::strtoull(at, nullptr, 10) ? std::atoi(force) : 0;
        }
        const bool fixed = settings.aspect != Aspect::Auto;
        if (!fixed && (!window_ || settings.layout.layout != video::Layout::Single)) return 0;
        if (const char* dip = std::getenv("EOS_WIDE_DIP")) {  // testing: "from:to": 4:3 for those frames, wide otherwise
            unsigned long long a = 0, b = 0;
            if (std::sscanf(dip, "%llu:%llu", &a, &b) == 2 && frames_ >= a && frames_ < b) return 0;
        } else if (!ground_ && !dungeon_wide() && !std::getenv("EOS_NO_GROUND_GATE")) return 0;  // (only ground maps and dungeon floors are drawn by the code that fills a wide picture; the rest stays 4:3, with the blurred bars)
        int extra = 0;
        if (fixed) {
            extra = aspect_extra(settings.aspect);
        } else {
            int pw = 0, ph = 0;
            SDL_GetWindowSizeInPixels(window_, &pw, &ph);
            extra = restore_extra_ >= 0 ? restore_extra_ : window_extra(pw, ph);
        }
        // No wider than the ground tilemap holds, nor than the map in view has room for (a narrow room would show blank sides).
        // (a dungeon floor: as wide as its ring buffer holds; with native floors any width, drawn from the whole floor map)
        // (a ground map: as wide as the 64-column tilemap holds; with native floors any width, drawn from the map's chunks)
        if (!ground_) return std::min(extra, native ? cfie::kMaxNativeExtra : cfie::kMaxDungeonExtra);
        if (pictures && shown_still_picture()) return 0;  // (a strip of separate pictures: the sides would show the next one)
        if (presenter_.scene_stacked()) {
            // show=both, stacked: each screen gets half the window's height, so its picture can be as wide as a slot of half the
            // window (or of the chosen shape), no wider than the art both screens' maps have past their sides (the narrower one).
            int slot = 0;
            if (fixed) slot = 128 + 2 * aspect_extra(settings.aspect);  // (two of the shape's screens stacked: twice its width over height)
            else {
                int pw = 0, ph = 0;
                SDL_GetWindowSizeInPixels(window_, &pw, &ph);
                slot = window_extra(pw, ph / 2);
            }
            const int room = std::min(std::max(engine_room_[0], 0), std::max(engine_room_[1], 0));
            return std::min({slot, room, native ? cfie::kMaxNativeExtra : cfie::kMaxWideExtra});
        }
        extra = std::min({extra, native ? cfie::kMaxNativeExtra : cfie::kMaxWideExtra, cfie::map_extra_limit});
        if (scene_fit_) extra = std::min(extra, cfie::scene_room_extra);  // (scene_layouts.txt "fit": the view is the map's own width)
        return extra;
    }
    // A still picture on the screen shown (cfie::still_picture of its engine; the single layout's main screen, else the main/first one).
    bool shown_still_picture() const {
        if (!runtime_) return false;
        int screen = presenter_.forced_main();
        if (screen < 0) screen = presenter_.main_screen();
        if (screen < 0) screen = settings.layout.swap ? 1 : 0;
        const int engine = runtime_->engine_a_on_top() == (screen == 0) ? 0 : 1;
        return cfie::still_picture[engine] != 0;
    }
    // Native floors (W1) can be wider than the hardware map: Snapshot::unwrapped. Past the hardware reach (ffcc_ring_extra) the
    // compositor blanks a map layer the native provider did not supply (a fallback frame), instead of showing it repeat.
    bool native_wide_floors() const {
        return settings.native_world == NativeWorldMode::Supported && settings.native_parts.floors && !settings.show_original
            && runtime_ && runtime_->video().renderer == ntr::Renderer::OpenGL && !std::getenv("EOS_NO_NATIVE_WIDE");
    }
    // A dungeon floor is drawn wide (eos_dungeon_floor_draw); EOS_NO_DUNGEON_WIDE keeps dungeons 4:3.
    bool dungeon_wide() const { return presenter_.dungeon() && !std::getenv("EOS_NO_DUNGEON_WIDE"); }

    // `cheap_switch`: the call only starts or ends cheap drawing (update_cheap).
    void sync_video(bool cheap_switch = false) {
        if (!runtime_) return;  // (no game yet)
        ntr::VideoSettings v = wanted_video();
        // (the internal resolution follows the screens only when something calls this, so it can be a step behind them:
        // switching between cheap and full drawing keeps the one a run at full quality has, not the screens' of that moment)
        if (cheap_switch) v.scale = full_scale_;
        else full_scale_ = v.scale;
        if (cheap_) v.scale = 1, v.interpolate = v.display_rate = false;  // (between screenshots: see update_cheap)
        if (v.renderer == sent_video_.renderer && v.scale == sent_video_.scale &&
            v.better_polygons == sent_video_.better_polygons && v.hires_coordinates == sent_video_.hires_coordinates &&
            v.stable_textures == sent_video_.stable_textures && v.texture_smoothing == sent_video_.texture_smoothing &&
            v.interpolate == sent_video_.interpolate && v.display_rate == sent_video_.display_rate &&
            v.wide_extra == sent_video_.wide_extra && v.hud_edges == sent_video_.hud_edges &&
            v.hud_scale == sent_video_.hud_scale)
            return;
        runtime_->set_video(v);
        sent_video_ = v;
        title_dirty_ = true;
    }

    // The title shows the video settings in use (a change applies at the end of the frame that made it).
    void update_title() {
        title_dirty_ = false;
        if (!runtime_) return;
        const video::LayoutSettings& layout = settings.layout;
        const ntr::VideoSettings v = runtime_->video();
        std::string t = std::string(kTitle) + "  |  " + video::layout_name(layout.layout);
        if (layout.layout == video::Layout::Single)
            t += std::string(layout.swap ? " (bottom" : " (top") + (layout.second_screen ? " + other)" : ")");
        else if (layout.layout == video::Layout::MainSide)
            t += std::string(layout.swap ? " (bottom main" : " (top main") + ", side at " +
                 video::align_name(layout.side_align) + ")";
        else if (layout.swap)
            t += " (swapped)";
        t += std::string(", ") + ntr::renderer_name(v.renderer);
        if (v.renderer != ntr::Renderer::Software)
            t += " " + std::to_string(v.scale) + "x" + (settings.scale ? "" : " (auto)");
        t += std::string(", ") + video::filter_name(settings.filter) + " filter";
        if (v.display_rate)
            t += ", 3D at " + std::to_string(int(std::lround(settings.pacing == Pacing::Variable ? rate_hz() : display_hz()))) +
                 (settings.pacing == Pacing::Variable ? " Hz (variable refresh)" : " Hz");
        else
            t += v.interpolate ? ", 60 fps 3D" : ", 30 fps 3D";
        t += "  |  F1 menu";
        if (follow_input) t = std::string(kTitle) + "  |  DS view: the original game, following the other window";
        main_thread::run([w = window_, t] { SDL_SetWindowTitle(w, t.c_str()); }, false);
    }

public:
    // Borderless fullscreen: a borderless window over the whole display, so the display mode never changes and
    // switching away is seamless.
    void set_fullscreen(bool on) {
        settings.fullscreen = on;
        if (on == fullscreen_) return;
        bool ok = true;
        main_thread::run([&] {
#ifdef _WIN32
            // With flip-model presentation the window exactly covers the display, and Windows shows it directly
            // (independent flip) with seamless alt-tab. Without it (GL swap), a window exactly covering the monitor gets
            // promoted to exclusive-style presentation by the driver and alt-tab blanks the screen for seconds; one pixel
            // taller avoids that, and the shell still treats it as fullscreen. See docs/ARCHITECTURE.md section 5.5.
            // Each step is synced so the border is gone before positioning.
            if (on) {
                SDL_GetWindowPosition(window_, &windowed_.x, &windowed_.y);
                SDL_GetWindowSize(window_, &windowed_.w, &windowed_.h);
                windowed_maximized_ = SDL_GetWindowFlags(window_) & SDL_WINDOW_MAXIMIZED;
                SDL_Rect d;
                if (!SDL_GetDisplayBounds(SDL_GetDisplayForWindow(window_), &d)) {
                    ok = false;
                    return;
                }
                if (windowed_maximized_) SDL_RestoreWindow(window_);
                SDL_SetWindowBordered(window_, false);
                SDL_SyncWindow(window_);
                SDL_SetWindowPosition(window_, d.x, d.y);
                SDL_SetWindowSize(window_, d.w, presenter_.flip_model() ? d.h : d.h + 1);
                SDL_SyncWindow(window_);
                SDL_RaiseWindow(window_);
                std::printf("fullscreen: display %d (%d x %d at %d,%d), window %d x %d, %s\n",
                            int(SDL_GetDisplayForWindow(window_)), d.w, d.h, d.x, d.y, d.w,
                            presenter_.flip_model() ? d.h : d.h + 1,
                            presenter_.flip_model() ? "flip model" : "OpenGL swap (one pixel taller)");
            } else {
                SDL_SetWindowBordered(window_, true);
                SDL_SyncWindow(window_);
                SDL_SetWindowSize(window_, windowed_.w, windowed_.h);
                SDL_SetWindowPosition(window_, windowed_.x, windowed_.y);
                if (windowed_maximized_) SDL_MaximizeWindow(window_);
                SDL_SyncWindow(window_);
            }
#else
            SDL_SetWindowFullscreenMode(window_, nullptr);  // no display mode = borderless desktop fullscreen
            SDL_SetWindowFullscreen(window_, on);
            SDL_SyncWindow(window_);
#endif
        });
        if (!ok) return;
        fullscreen_ = on;
        update_layout();
    }

private:
    void toggle_fullscreen() {
        set_fullscreen(!fullscreen_);
        settings_dirty_ = true;
    }

    // The second window is open in the Windows layout only.
    void sync_second_window() {
        const bool wanted = settings.layout.layout == video::Layout::Windows;
        if (wanted && !window2_) {
            main_thread::run([this] {
                int x = 0, y = 0, w = 0, h = 0;
                SDL_GetWindowPosition(window_, &x, &y);
                SDL_GetWindowSize(window_, &w, &h);
                const bool top_main = !settings.layout.swap;  // the other screen: the bottom one, or the top one
                const int top_w = (kScreenW + 2 * wanted_extra()) * 3;  // (the widened top screen)
                window2_ = SDL_CreateWindow(kTitle, top_main ? kScreenW * 3 : top_w, kScreenH * 3,
                                            SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
                if (!window2_) return;
                SDL_SetWindowPosition(window2_, x + w + 8, y);
                SDL_SetWindowTitle(window2_, (std::string(kTitle) + "  |  second screen").c_str());
                if (icon_) app_icon::apply_to_window(window2_, *icon_);
            });
            if (window2_) presenter_.open_second(window2_, allow_flip_model);
        } else if (!wanted && window2_) {
            presenter_.close_second();
            SDL_Window* w = window2_;
            window2_ = nullptr;
            second_focused_ = false;
            set_background(!main_focused_);
            main_thread::run([w] { SDL_DestroyWindow(w); });
        }
    }

    void update_layout() {
        sync_second_window();
        int w = 0, h = 0, pw = 0, ph = 0;
        SDL_GetWindowSize(window_, &w, &h);
        SDL_GetWindowSizeInPixels(window_, &pw, &ph);
        // (the runtime's choice: the software and compute renderers stay 4:3)
        const int extra = runtime_ ? runtime_->video().wide_extra : 0;
        if (extra != presenter_.wide_extra())
            std::fprintf(stderr, "layout: picture is %d px wider on each side (frame %llu)\n", extra, (unsigned long long)frames_);
        presenter_.set_wide(extra, runtime_ && runtime_->video().wide_2d);
        cfie::aspect = extra ? uint16_t(((256 + 2 * extra) * 4096 + 96) / 192) : uint16_t(0x1555);
        presenter_.layout(pw, ph, settings.layout);
        pixel_ratio_ = w > 0 ? float(pw) / w : 1.0f;
        if (std::getenv("EOS_HUD_TRACE")) {
            const auto& r = presenter_.main_rect();
            std::fprintf(stderr, "HUD layout: logical=%dx%d pixels=%dx%d ratio=%.3f display_scale=%.3f fullscreen=%d picture=%.0f,%.0f %.0fx%.0f\n",
                w, h, pw, ph, pixel_ratio_, SDL_GetWindowDisplayScale(window_),
                bool(SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN), r.x, r.y, r.w, r.h);
        }
        if (window2_) {
            SDL_GetWindowSize(window2_, &w, &h);
            SDL_GetWindowSizeInPixels(window2_, &pw, &ph);
            presenter_.layout_second(pw, ph, settings.layout);
            pixel_ratio2_ = w > 0 ? float(pw) / w : 1.0f;
        }
    }

    void update_input() {
        if (ui::any_document_visible()) input_hold_ = true;  // (the interface has the keys: the game gets nothing)
        const input::Bindings& c = settings.controls;
        const bool* k = SDL_GetKeyboardState(nullptr);
        const float dead = c.deadzone / 100.0f;
        bool down[input::kActionCount];
        // (an app action bound with Shift fires only with Shift held, one without only without it: F10 and Shift+F10 are two
        // actions; DS buttons are held either way)
        const bool shift = k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT];
        for (int i = 0; i < input::kActionCount; i++) {
            const SDL_Scancode key = c.key[i];
            const bool shift_key = key == SDL_SCANCODE_LSHIFT || key == SDL_SCANCODE_RSHIFT;
            const bool key_down = key != SDL_SCANCODE_UNKNOWN && k[key] &&
                                  (i < input::kFirstAppAction || shift_key || c.shift[i] == shift);
            down[i] = key_down || input::pad_held(gamepad_, c.pad[i], dead);
        }
        // A replay is the only input the game gets: the real keyboard, mouse and gamepad are ignored (--mix-real-input).
        const bool exclusive = (restore_frame || !script.empty()) && !mix_real_input;
        if (exclusive)
            for (int i = 0; i < input::kFirstAppAction; i++) down[i] = false;
        if (recorder.is_open() && k[SDL_SCANCODE_F12] != mark_down_) {
            mark_down_ = k[SDL_SCANCODE_F12];
            if (mark_down_) {
                recorder.mark(frames_ + 1);
                ui::push_toast({"info", "Marked", "Frame " + std::to_string(frames_ + 1) + " is marked in the recording.", std::chrono::seconds(3)});
            }
        }

        uint32_t b = 0;
        for (int i = 0; i < input::kFirstAppAction; i++)
            if (down[i]) b |= kDsBits[i];
        // The gamepad's menu chord (R + Start, ui/input.cpp) is the interface's: the game must not read its R (talk with partner)
        // in the frames before the menu opens (issue #3).
        if (gamepad_ && !exclusive) {
            const bool r_held = SDL_GetGamepadButton(gamepad_, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) ||
                                SDL_GetGamepadAxis(gamepad_, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) >= 16384;
            if (menu_chord_.update(SDL_GetGamepadButton(gamepad_, SDL_GAMEPAD_BUTTON_START), r_held)) b &= ~(ntr::KeyR | ntr::KeyStart);
        }
        // The left stick: the D-pad direction nearest its own (one of eight), and for analog movement its direction
        // and how far it is pushed past the deadzone.
        float lx = 0, ly = 0;
        if (gamepad_ && c.stick_moves && !exclusive) {
            lx = SDL_GetGamepadAxis(gamepad_, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
            ly = SDL_GetGamepadAxis(gamepad_, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
        }
        script_stick(lx, ly);
        cfie::Stick stick;
        if (const float length = std::hypot(lx, ly); length > dead) {
            const float diagonal = 0.38268343f * length;  // sin(22.5 degrees)
            if (lx < -diagonal) b |= ntr::KeyLeft;
            if (lx > diagonal) b |= ntr::KeyRight;
            if (ly < -diagonal) b |= ntr::KeyUp;
            if (ly > diagonal) b |= ntr::KeyDown;
            const float pushed = std::min((length - dead) / (1 - dead), 1.0f);
            if (c.analog_movement != cfie::AnalogMovement::Off) stick = {lx / length * pushed, ly / length * pushed};
        }

        // App actions fire when pressed (not while held, and not while input is on hold around the menu).
        for (int i = input::kFirstAppAction; i < input::kActionCount; i++) {
            if (down[i] && !app_down_[i] && !input_hold_) app_action(input::Action(i));
            app_down_[i] = down[i];
        }
        if (const int note = cfie::cheat_note.exchange(0, std::memory_order_relaxed)) {  // (what a cheat did, eos_leader_cheats)
            static const char* const kNotes[] = {"", "Boss fight: beat it to go on (Page Up levels the team).", "On to the last floor.",
                                                 "Dungeon finished.", "The stairs could not be reached."};
            if (note > 0 && note < int(std::size(kNotes))) ui::push_toast({"info", "Cheat", kNotes[note], std::chrono::seconds(3)});
        }
        if (const int note = cfie::explore_note.exchange(0, std::memory_order_relaxed)) {  // (why Auto-explore stopped)
            static const char* const kNotes[] = {"", "An enemy is in sight.", "HP is low.", "At the stairs.",
                                                 "Nothing more to explore."};
            if (note > 0 && note < int(std::size(kNotes))) ui::push_toast({"info", "Auto-explore stopped", kNotes[note], std::chrono::seconds(3)});
        }
        if (const int tc = cfie::team_control_note.exchange(0, std::memory_order_relaxed))
            ui::push_toast({"info", tc == 2 ? "Team control: manual" : "Team control: automatic",
                            tc == 2 ? "You play every team member's turn. Start on the leader's turn switches back."
                                    : "Your partners act on their own again.",
                            std::chrono::seconds(3)});

        // Mouse on the bottom screen (wherever the layout puts it, picture-in-picture included) = stylus.
        float mx, my, sx = 0, sy = 0;
        const SDL_MouseButtonFlags mb = SDL_GetMouseState(&mx, &my);  // (relative to the window the mouse is in)
        if (!(mb & SDL_BUTTON_LMASK)) ui::game_ui::release_pointer();
        const bool in_second = window2_ && SDL_GetMouseFocus() == window2_;
        bool touching = !exclusive && (mb & SDL_BUTTON_LMASK) &&
                        (in_second ? presenter_.screen_at_second(mx * pixel_ratio2_, my * pixel_ratio2_, &sx, &sy)
                                   : presenter_.screen_at(mx * pixel_ratio_, my * pixel_ratio_, &sx, &sy)) == 1;
        // Gamepad stylus: the right stick (or a script's `rstick`) moves a cursor over the bottom screen, the right trigger
        // touches. The mouse wins while it is touching; the cursor hides after five idle seconds.
        {
            float rx = 0, ry = 0;
            bool scripted = false;
            const uint64_t f = frames_ + 1;
            for (const ScriptStep& s : script) {
                if (s.frame > f) break;
                if (s.rstick && f < s.frame + s.frames) rx = s.rstick_x / 100.0f, ry = s.rstick_y / 100.0f, scripted = true;
            }
            const bool pad = gamepad_ && !exclusive;
            if (!scripted && pad) {
                rx = SDL_GetGamepadAxis(gamepad_, SDL_GAMEPAD_AXIS_RIGHTX) / 32767.0f;
                ry = SDL_GetGamepadAxis(gamepad_, SDL_GAMEPAD_AXIS_RIGHTY) / 32767.0f;
            }
            bool pad_touch = false;
            if (c.pad_stylus && !input_hold_) {
                if (const float len = std::hypot(rx, ry); len > dead) {
                    const float pushed = std::min((len - dead) / (1 - dead), 1.0f);
                    const float speed = 1.0f + 4.0f * pushed * pushed;  // DS pixels per frame
                    stylus_x_ = std::clamp(stylus_x_ + rx / len * speed, 0.0f, float(kScreenW - 1));
                    stylus_y_ = std::clamp(stylus_y_ + ry / len * speed, 0.0f, float(kScreenH - 1));
                    stylus_idle_ = 0;
                    stylus_on_ = true;
                }
                if (pad && SDL_GetGamepadAxis(gamepad_, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 16000) {
                    pad_touch = true;
                    stylus_idle_ = 0;
                    stylus_on_ = true;
                }
            }
            if (touching || (mb & SDL_BUTTON_LMASK)) stylus_on_ = false;  // (the mouse is in use)
            if (stylus_on_ && ++stylus_idle_ > 300) stylus_on_ = false;
            if (pad_touch && !touching) touching = true, sx = stylus_x_, sy = stylus_y_;
            presenter_.set_stylus(stylus_on_ && c.pad_stylus, stylus_x_, stylus_y_, pad_touch);
        }
        if (!exclusive && (mb & SDL_BUTTON_LMASK)) b |= 1u << 31;  // (only for the hold below: any click)

        // Around the menu, input is ignored until everything is let go.
        if (input_hold_) {
            if (b == 0) input_hold_ = false;
            b = 0;
            touching = false;
            presses_ = 0;
            stick = {};
        }
        script_analog(stick);
        cfie::stick = stick;
        cfie::analog_movement = c.analog_movement;
        b &= ~(1u << 31);
        if (exclusive) presses_ = 0;
        script_input(b, touching, sx, sy);
        if (auto_continue_) {
            // (in play: a town, or a dungeon for a save made in one - its A would attack every 40 frames, user 2026-11-27)
            if (ground_ || presenter_.dungeon()) auto_continue_ = false;
            else if (frames_ >= 1000 && frames_ % 40 < 3) b |= ntr::KeyA;
        }
        // Settings > Game > Skip the intro: the opening movie (level T02A, scenes 01-04; the title is T02A05) ends on Start, so
        // Start is pressed every second while it plays. Live play only: a recording already has these presses.
        const uint32_t player = b;  // (Start here: watch a seen scene instead of skipping it)
        // Auto-explore: any DS button of the player's but B (which only moves messages on) stops it (a replay has the recorded
        // `explore 0`).
        if (cfie::auto_explore && (player & ~uint32_t(ntr::KeyB)) && (!exclusive || mix_real_input)) {
            set_explore(false);
            ui::push_toast({"info", "Auto-explore stopped", "", std::chrono::seconds(2)});
        }
        // Auto-explore's step: that D-pad direction for one frame. (A replay gets the same step on the same frame, and its
        // recording holds the same press: pressing it again changes nothing.)
        if (const int dir = cfie::explore_dir.exchange(-1, std::memory_order_relaxed); dir >= 0 && dir < 8) {
            static const uint32_t kPad[8] = {ntr::KeyDown, ntr::KeyDown | ntr::KeyRight, ntr::KeyRight, ntr::KeyUp | ntr::KeyRight,
                                             ntr::KeyUp, ntr::KeyUp | ntr::KeyLeft, ntr::KeyLeft, ntr::KeyDown | ntr::KeyLeft};
            b |= kPad[dir];
        }
        // (live play only, so a recording replays exactly; EOS_TEST_LIVE=1 lets a scenario test check it under its script)
        if (settings.skip_intro && (script.empty() || std::getenv("EOS_TEST_LIVE")) && !restore_frame && is_intro_script(scene_key_.script) && frames_ % 60 < 2)
            b |= ntr::KeyStart;
        scene_skip(b, player);
        touch_action(b, touching, sx, sy);
        if (!exclusive && ui::game_ui::pointer_captured()) touching = false;
        const auto native_action = ui::game_ui::take_action();
        if (native_ui_snapshot_) {
            if (native_action && !exclusive && !input_hold_ && !ui::any_document_visible())
                native_ui_router_.request(*native_ui_snapshot_,*native_action);
            auto sample = native_ui_router_.resolve(*native_ui_snapshot_,{b,presses_,touching,stick.x,stick.y},
                ui::any_document_visible(),input_hold_,exclusive);
            b = sample.held; presses_ = sample.pressed; touching = sample.touch;
            stick.x = sample.ax; stick.y = sample.ay; cfie::stick = stick;
        } else native_ui_router_.cancel();
        coop_route(b, touching, stick, exclusive, dead);
        const int tx = std::clamp(int(sx), 0, kScreenW - 1), ty = std::clamp(int(sy), 0, kScreenH - 1);
        recorder.add(frames_ + 1, b, presses_, touching, tx, ty, stick.x, stick.y);
        checkpoint_recorder_.add(frames_ + 1, b, presses_, touching, tx, ty, stick.x, stick.y);
        if (net_) {  // (co-op host: the guest plays what this game gets)
            net_->send({frames_ + 1 - net_base_,
                        {b, presses_, touching, int16_t(tx), int16_t(ty), stick.x, stick.y, uint8_t(c.analog_movement)},
                        compare_steps_});
            if (!compare_) compare_steps_.clear();
        }
        if (compare_) {  // (the DS window gets the same input for the same frame; its cheats first)
            for (const std::string& step : compare_steps_) compare_->send("C " + std::to_string(frames_ + 1) + " " + step + "\n");
            compare_steps_.clear();
            compare_->send(ds_compare::format({frames_ + 1, b, presses_, touching, tx, ty, stick.x, stick.y, int(c.analog_movement), {}}));
        }
        runtime_->set_buttons(b, presses_);
        controls_update(b | presses_, touching, tx, ty, stick);
        presses_ = 0;
        if (log_touch && ((mb & SDL_BUTTON_LMASK) ? frames_ % 10 == 0 : frames_ % 300 == 0))
            std::fprintf(stderr, "mouse: %.0f,%.0f px %.2f (frame %llu) screen_hit=%d\n", mx, my, pixel_ratio_, (unsigned long long)frames_, int(touching));
        if (log_touch && touching && frames_ % 10 == 0) std::fprintf(stderr, "touch: %d,%d (frame %llu)\n", tx, ty, (unsigned long long)frames_);
        if (touching)
            runtime_->touch(tx, ty);
        else
            runtime_->release_touch();
        input_active_ = b != 0 || touching;
    }

    // The controls overlay (ui::ControlsView): the buttons the game gets this frame, each lit for at least 6 frames so a tap shows.
    void controls_update(uint32_t buttons, bool touching, int tx, int ty, cfie::Stick stick) {
        ui::ControlsView v;
        v.shown = settings.controls_overlay;
        if (v.shown) {
            const input::Bindings& c = settings.controls;
            const SDL_GamepadType type = gamepad_ ? SDL_GetGamepadType(gamepad_) : SDL_GAMEPAD_TYPE_UNKNOWN;
            for (int i = 0; i < ui::kDsButtons; i++) {
                if (buttons & kDsBits[i]) controls_lit_[i] = 6;
                else if (controls_lit_[i] > 0) controls_lit_[i]--;
                v.down[i] = controls_lit_[i] > 0;
                if (c.key[i] != SDL_SCANCODE_UNKNOWN) v.key[i] = input::key_label(c.key[i]);
                if (gamepad_ && c.pad[i].kind != input::PadInput::Kind::None) v.pad[i] = input::pad_label(c.pad[i], type);
            }
            const SDL_Scancode toggle = c.key[int(input::Action::ShowControls)];
            if (toggle != SDL_SCANCODE_UNKNOWN) v.toggle = input::key_label(toggle);
            v.touching = touching, v.tx = tx, v.ty = ty;
            v.stick_x = stick.x, v.stick_y = stick.y;
            v.replay = !script.empty();
            v.frame = frames_ + 1;
            v.sw = float(presenter_.layout_width()), v.sh = float(presenter_.layout_height());
        }
        if (v.shown || controls_shown_) ui::set_controls_view(v);
        controls_shown_ = v.shown;
    }

    // Touch actions (gamepad-only play, GOALS.md): scenes the game lets the player do only by touch get a button. While the scene
    // matches, holding A touches the spot (DS bottom-screen px), as a stylus would; the touch is recorded like a real one, so
    // replays repeat it. Live input only (a script's A is taken as recorded; EOS_TOUCH_ACTIONS=1 applies it in scripts too).
    struct TouchAction { int chapter, step, map, x, y; const char* hint; };
    static constexpr TouchAction kTouchActions[] = {
        // The aura reading (questionnaire): "press your fingertip gently on the Bow" and hold it until the reading ends.
        {1, 0, 316, 128, 96, "Hold A to press the bow (or touch it)."},
    };
    void touch_action(uint32_t b, bool& touching, float& sx, float& sy) {
        static const bool in_scripts = std::getenv("EOS_TOUCH_ACTIONS") != nullptr;
        const TouchAction* hit = nullptr;
        for (const auto& t : kTouchActions)
            if (scene_key_.chapter == t.chapter && scene_key_.step == t.step && scene_key_.map == t.map) hit = &t;
        if (hit && !touch_hinted_.count(hit) && !restore_progress_) {  // (the hint once a session: the scene ids flicker during the reading)
            touch_hinted_.insert(hit);
            ui::push_toast({"info", "Touch", hit->hint, std::chrono::seconds(8)});
        }
        if (!hit || touching || !(b & ntr::KeyA) || (!script.empty() && !in_scripts)) return;
        touching = true, sx = float(hit->x), sy = float(hit->y);
    }

    // The left stick from --input-script steps active in the next emulated frame, if any (replacing the real one).
    void script_stick(float& x, float& y) const {
        const uint64_t f = frames_ + 1;
        for (const ScriptStep& s : script) {
            if (s.frame > f) break;
            if (s.player == 1 && s.stick && f < s.frame + s.frames) x = s.stick_x / 100.0f, y = s.stick_y / 100.0f;
        }
    }

    // The stick as the game gets it, from --input-script `analog` steps active in the next emulated frame (what a recording
    // holds: after the deadzone, so the replay's own deadzone does not matter).
    void script_analog(cfie::Stick& stick) const {
        const uint64_t f = frames_ + 1;
        for (const ScriptStep& s : script) {
            if (s.frame > f) break;
            if (s.analog && f < s.frame + s.frames) stick = {s.analog_x, s.analog_y};
        }
    }

    // Co-op (coop.hpp): player 2's controller, the second gamepad (unless a replay owns the input) and the script's `p2` steps.
    // Returns false when there is no player 2 (no second gamepad, no p2 steps): then player 1 plays both members.
    bool coop_player(int who, uint32_t& held, uint32_t& pressed, cfie::Stick& stick, bool exclusive, float dead) {  // who: 1-3
        const input::Bindings& c = settings.controls;
        bool present = false;
        held = pressed = 0;
        stick = {};
        float lx = 0, ly = 0;
        if (net_) {  // (co-op host: player 2 is the guest)
            netplay::Pad p;
            if (!net_->guest_pad(who, p, [this] { return session_idle(); })) {
                if (!(net_left_ & 1u << who)) {
                    net_left_ |= 1u << who;
                    const std::string name = "Player " + std::to_string(who + 1);
                    std::fprintf(stderr, "coop: player %d left\n", who + 1);
                    ui::push_toast({"info", name + " left", "You play on; their Pokémon no longer takes orders.", std::chrono::seconds(6)});
                }
                return false;
            }
            held = p.held;
            pressed = p.pressed;
            stick = {p.ax, p.ay};
            return true;
        }
        if (who == 1 && gamepad2_ && !exclusive) {
            present = true;
            for (int i = 0; i < input::kFirstAppAction; i++)
                if (input::pad_held(gamepad2_, c.pad[i], dead)) held |= kDsBits[i];
            if (c.stick_moves) {
                lx = SDL_GetGamepadAxis(gamepad2_, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
                ly = SDL_GetGamepadAxis(gamepad2_, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
            }
        }
        const uint64_t f = frames_ + 1;
        for (const ScriptStep& s : script)  // (a script with this player in it has them from the start, as a connected gamepad)
            if (s.player == who + 1) { present = true; break; }
        for (const ScriptStep& s : script) {
            if (s.frame > f) break;
            if (s.player != who + 1) continue;
            if (f >= s.frame + s.frames) continue;
            held |= s.buttons;
            pressed |= s.taps;
            if (s.stick) lx = s.stick_x / 100.0f, ly = s.stick_y / 100.0f;
        }
        if (const float length = std::hypot(lx, ly); length > dead) {
            const float diagonal = 0.38268343f * length;  // (as player 1's stick, update_input)
            if (lx < -diagonal) held |= ntr::KeyLeft;
            if (lx > diagonal) held |= ntr::KeyRight;
            if (ly < -diagonal) held |= ntr::KeyUp;
            if (ly > diagonal) held |= ntr::KeyDown;
            const float pushed = std::min((length - dead) / (1 - dead), 1.0f);
            if (c.analog_movement != cfie::AnalogMovement::Off) stick = {lx / length * pushed, ly / length * pushed};
        }
        pressed |= held & ~coop_held_[who];
        coop_held_[who] = held;
        return present;
    }

    // Co-op input router: in a dungeon, on the turns of another player's team member (cfie::coop_acting_slot, from the game's
    // own input loop) the game gets that player's controller instead of player 1's. Runs before the recorder, so a recording
    // (and a bug dump) holds what the game got and replays without the others.
    // Online, a dungeon begins with a ready check: nothing reaches the game until every player has pressed A (player 1's
    // Start begins without waiting). The guests are told with `ready MASK NEEDED` commands. True: input was held back.
    bool ready_check(uint32_t& b, bool& touching, cfie::Stick& stick, const uint32_t (&pressed)[4], const bool (&present)[4]) {
        if (!net_ || seamless_) return false;  // (seamless runs: the vote before the dungeon is the check)
        const uint32_t mine = presses_ | (b & ~ready_held_);  // what player 1 newly pressed
        ready_held_ = b;
        if (const unsigned n = cfie::coop_dungeons.load(std::memory_order_relaxed); n != ready_seen_) {
            ready_seen_ = n;
            ready_ = !std::getenv("EOS_COOP_NO_READY");
            ready_mask_ = 0;
            ready_told_ = ~0u;
        }
        if (!ready_) return false;
        unsigned needed = 1;
        for (int who = 1; who < cfie::coop_players; ++who)
            if (present[who]) needed |= 1u << who;
        if (mine & ntr::KeyA) ready_mask_ |= 1;
        for (int who = 1; who < cfie::coop_players; ++who)
            if (pressed[who] & ntr::KeyA) ready_mask_ |= 1u << who;
        if (mine & ntr::KeyStart) ready_mask_ = needed;
        ready_ = (ready_mask_ & needed) != needed;
        const unsigned state = (ready_mask_ & needed) | needed << 4;
        if (state != ready_told_ || frames_ % 300 == 0) {
            ready_told_ = state;
            compare_steps_.push_back("ready " + std::to_string(ready_mask_ & needed) + " " + std::to_string(needed));
            ready_banner(ready_mask_ & needed, needed);
        }
        b = 0;
        presses_ = 0;
        touching = false;
        stick = {};
        cfie::stick = stick;
        return true;
    }
    void ready_banner(unsigned mask, unsigned needed) {
        int have = 0, of = 0;
        for (unsigned i = 0; i < 4; ++i) have += int(mask >> i & 1), of += int(needed >> i & 1);
        auto& queued = ui::get_toasts();  // (an older count goes at once instead of being waited out)
        for (size_t i = queued.size(); i-- > 1;)
            if (queued[i].type == "coop-ready") queued.erase(queued.begin() + std::ptrdiff_t(i));
        if (!queued.empty() && queued.front().type == "coop-ready") queued.front().duration = {};
        if (have == of) {
            std::fprintf(stderr, "coop: all ready (frame %llu)\n", (unsigned long long)frames_);
            ui::push_toast({"coop-ready", "Everyone is ready", "", std::chrono::seconds(2)});
            return;
        }
        std::fprintf(stderr, "coop: ready check %d of %d (frame %llu)\n", have, of, (unsigned long long)frames_);
        const bool mine = mask >> std::max(net_ ? net_->slot() : 0, 0) & 1;
        ui::push_toast({"coop-ready", mine ? "Waiting for the others" : "Ready for the dungeon? Press A",
                        std::to_string(have) + " of " + std::to_string(of) + " ready", std::chrono::seconds(5)});
    }

    void coop_route(uint32_t& b, bool& touching, cfie::Stick& stick, bool exclusive, float dead) {
        uint32_t held[4] = {}, pressed[4] = {};
        cfie::Stick sticks[4];
        bool present[4] = {};
        for (int who = 1; who < cfie::coop_players; ++who)  // (every guest's pad is taken every frame)
            present[who] = coop_player(who, held[who], pressed[who], sticks[who], exclusive, dead);
        if (!presenter_.dungeon())  // in town each guest walks their own Pokemon: its pad goes to the game when it changes
            for (int who = 1; who < cfie::coop_players; ++who) {
                const uint32_t v = present[who] ? held[who] & 0xF2 : 0;
                if (cfie::coop && v != cfie::coop_ground_pad[who].load(std::memory_order_relaxed)) {
                    cfie::coop_ground_pad[who] = v;
                    record_step("gpad " + std::to_string(who) + " " + std::to_string(v));
                }
            }
        {  // Someone else's Pokemon recruited one: that player answers the questions, this game waits (shown while it lasts).
            static int shown = 0;
            const int who = coop::turns::recruiting_player();
            if (who != shown && who > 0)
                ui::push_toast({"info", "Player " + std::to_string(who) + " is recruiting a Pokemon", "Please wait until they are done.", std::chrono::seconds(30)});
            shown = who;
        }
        // Turn sync, another game's turn: only what closes messages (movement is read by more than one road in the game).
        if (presenter_.dungeon() && !coop::turns::asking() &&
            coop::turns::elsewhere(cfie::coop_acting_slot.load(std::memory_order_relaxed))) {
            // A and B close messages; while the game is waiting for the turn itself they would act on it.
            const unsigned loops = coop::turns::loops();
            message_frames_ = loops == turn_loops_ ? message_frames_ + 1 : 0;
            turn_loops_ = loops;
            const uint32_t allowed = message_frames_ >= 10 ? ntr::KeyA | ntr::KeyB : 0;
            b &= allowed;
            presses_ &= allowed;
            if (const int dir = coop::turns::walking(); dir >= 0) {  // their step, taken by pressing it here
                static const uint32_t kPad[8] = {ntr::KeyDown, ntr::KeyDown | ntr::KeyRight, ntr::KeyRight, ntr::KeyUp | ntr::KeyRight,
                                                 ntr::KeyUp, ntr::KeyUp | ntr::KeyLeft, ntr::KeyLeft, ntr::KeyDown | ntr::KeyLeft};
                b = presses_ = kPad[dir];
            }
            touching = false;
            stick = {};
            cfie::stick = stick;
            return;
        }
        if (ready_check(b, touching, stick, pressed, present)) return;
        if (!cfie::coop || !(present[1] || present[2] || present[3]) || !presenter_.dungeon() || input_hold_) return;
        const int slot = cfie::coop_acting_slot.load(std::memory_order_relaxed);
        if (slot < 0 || slot >= cfie::coop_players) return;
        // Free roam (COOP.md step 2c): with no enemy in view, the acting player passes when it presses nothing while another
        // holds a direction, so the others walk without waiting. Recorded as `pass N` (the replay has no other players).
        constexpr uint32_t kDirs = ntr::KeyUp | ntr::KeyDown | ntr::KeyLeft | ntr::KeyRight;
        const uint32_t mine = slot ? held[slot] | pressed[slot] : b | presses_;
        uint32_t other = slot ? b : 0;
        for (int who = 1; who < cfie::coop_players; ++who)
            if (who != slot) other |= held[who];
        if (const char* t = std::getenv("EOS_COOP_TRACE"); t && std::atoi(t) >= 2 && frames_ % 60 == 0)
            std::fprintf(stderr, "coop-route: frame %llu slot %d mine %x other %x enemy %d request %d go %d,%d->%d,%d\n", (unsigned long long)frames_, slot,
                         mine, other, int(cfie::coop_enemy_in_view.load()), cfie::coop_request_pass.load(), cfie::leader_x.load(), cfie::leader_y.load(), cfie::stairs_x.load(), cfie::stairs_y.load());
        if (!mine && (other & kDirs) && !cfie::coop_enemy_in_view.load(std::memory_order_relaxed) &&
            !cfie::coop_request_pass.load(std::memory_order_relaxed)) {
            const std::string step = "pass " + std::to_string(slot);
            cfie::coop_request_pass = slot + 1;
            recorder.command(frames_ + 1, step);
            checkpoint_recorder_.command(frames_ + 1, step);
            if (compare_ || net_) compare_steps_.push_back(step);
        }
        if (!slot || !present[slot]) return;  // (a player who left: player 1 chooses for their Pokemon)
        b = held[slot];
        presses_ = pressed[slot];
        touching = false;
        stick = sticks[slot];
        cfie::stick = stick;
    }

    // Adds the --input-script steps active in the next emulated frame (frames_ + 1), the one this input is for.
    void script_input(uint32_t& b, bool& touching, float& sx, float& sy) {
        const uint64_t f = frames_ + 1;
        for (const ScriptStep& s : script) {
            if (s.frame > f) break;
            if (s.player != 1) continue;  // (player 2's steps: coop_route)
            if (s.quit && !script_quit_) script_quit_ = s.frame;
            if (s.warp && s.frame == f) cfie::request_warp = true, record_step("warp");
            if (s.stairs && s.frame == f) cfie::request_stairs = true, record_step("stairs");
            if (s.levels && s.frame == f) cfie::request_levels = s.levels, record_step("levelup " + std::to_string(s.levels));
            if (s.scene_skip >= 0 && s.frame == f) cfie::scene_repeat = s.scene_skip;
            if (s.explore >= 0 && s.frame == f) cfie::auto_explore = s.explore != 0;
            if (s.skip && s.frame == f) cfie::request_skip = true, record_step("skipfloors");
            if (s.faint && s.frame == f) cfie::request_faint = true, achievements_casual("debug"), record_step("faint");
            if (s.move && s.frame == f) cfie::request_move = s.move, record_step("move " + std::to_string(s.move));
            if (s.pass && s.frame == f) cfie::coop_request_pass = s.pass;
            if (!s.invade.empty() && s.frame == f) invade(s.invade);
            if (!s.bounty.empty() && s.frame == f) wanted(s.bounty);
            if (s.go) {
                const bool active = f >= s.frame && f < s.frame + s.frames;
                cfie::track_stairs = active;
                if (active) b |= steer_to_stairs();
            }
            if (!s.shot.empty()) screenshots.emplace(s.frame, s.shot);
            if (f >= s.frame + s.frames) continue;
            b |= s.buttons;
            presses_ |= s.taps;
            if (s.touch_x >= 0) {
                touching = true;
                sx = float(s.touch_x);
                sy = float(s.touch_y);
            }
        }
    }

    // A command that changes the game goes on the timeline, so that a recording of this run repeats it.
    void record_step(const std::string& step) {
        recorder.command(frames_ + 1, step);
        checkpoint_recorder_.command(frames_ + 1, step);
        if (compare_ || net_) compare_steps_.push_back(step);
    }

    // Another player's team is to be wanted ("TOKEN ITEM TEAM"): recorded like `invade`.
    void wanted(const std::string& what) {
        const size_t space = what.find(' ');
        if (space == std::string::npos) return;
        const size_t second = what.find(' ', space + 1);
        if (second == std::string::npos) return;
        bounty::request(what.substr(0, space), uint16_t(std::atoi(what.c_str() + space + 1)), what.substr(second + 1));
        const std::string step = "bounty " + what;
        recorder.command(frames_ + 1, step);
        checkpoint_recorder_.command(frames_ + 1, step);
        if (compare_ || net_) compare_steps_.push_back(step);
    }

    // Another player's team is to appear ("TOKEN REWARD TEAM"): recorded as a script step, so that replays need no server.
    void invade(const std::string& what) {
        const size_t space = what.find(' ');
        if (space == std::string::npos) return;
        const size_t second = what.find(' ', space + 1);
        if (second == std::string::npos) return;
        invasion::request(what.substr(0, space), uint16_t(std::atoi(what.c_str() + space + 1)), what.substr(second + 1));
        const std::string step = "invade " + what;
        recorder.command(frames_ + 1, step);
        checkpoint_recorder_.command(frames_ + 1, step);
        if (compare_ || net_) compare_steps_.push_back(step);
    }

    // Auto-explore on/off, recorded as a script step (a replay repeats it; the stops in the game are the same then).
    void set_explore(bool on) {
        cfie::auto_explore = on;
        const std::string step = on ? "explore 1" : "explore 0";
        recorder.command(frames_ + 1, step);
        checkpoint_recorder_.command(frames_ + 1, step);
        if (compare_ || net_) compare_steps_.push_back(step);
    }

    // Testing (script `go`): the D-pad button that takes the dungeon leader a step toward the stairs: the larger gap first, the other
    // axis when the leader has not moved for a while (a wall).
    uint32_t steer_to_stairs() {
        const int lx = cfie::leader_x, ly = cfie::leader_y, sx = cfie::stairs_x, sy = cfie::stairs_y;
        if (lx < 0 || sx < 0) return 0;
        if (lx != go_last_x_ || ly != go_last_y_) go_last_x_ = lx, go_last_y_ = ly, go_still_ = 0;
        else go_still_++;
        const int dx = sx - lx, dy = sy - ly;
        if (!dx && !dy) return 0;
        bool horizontal = dx != 0 && (dy == 0 || std::abs(dx) >= std::abs(dy));
        if (go_still_ > 40 && dx != 0 && dy != 0) horizontal = (go_still_ / 40) % 2 == 0 ? horizontal : !horizontal;
        if (horizontal) return dx > 0 ? ntr::KeyRight : ntr::KeyLeft;
        return dy > 0 ? ntr::KeyDown : ntr::KeyUp;
    }
    int go_last_x_ = -1, go_last_y_ = -1, go_still_ = 0;

    // The display's refresh rate (with --unpaced, the virtual display's).
    double display_hz() const {
        if (unpaced) return virtual_display_hz;
        const float hz = presenter_.refresh_rate();
        return hz > 1 ? hz : 60.0;
    }

    static double seconds() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // 3D at the display's refresh rate. This emulated frame is on screen for one DS frame from emu_time_, and each
    // display refresh in that time gets a frame with the 3D blended for the moment it is shown. Waiting for the
    // refreshes paces the emulation. With --unpaced, a virtual display (virtual_display_hz) stands in for the real
    // one, so runs are repeatable; a screenshot then saves every frame shown for that emulated frame (name, name-1,
    // name-2, ...).
    void present_display_rate(const ntr::Frame& frame, const char* shot_path) {
        if (settings.pacing == Pacing::Variable && !unpaced) return present_variable_rate(frame, shot_path);
        presenter_.set_tearing(false);
        const double period = 1.0 / display_hz();
        presenter_.set_vsync(!unpaced);
        if (!unpaced && seconds() > emu_time_ + 0.1) {  // started, paused or fell behind
            if (perf && emu_time_ > 0)
                std::fprintf(stderr, "perf: frame %llu: %.1f ms behind, resynced\n", (unsigned long long)frames_,
                             (seconds() - emu_time_) * 1000.0);
            emu_time_ = seconds();
        }
        const double frame_end = emu_time_ + kFrameSeconds;
        for (int k = 0;; k++) {
            if (!unpaced && !refresh_waited_) {
                presenter_.wait_for_refresh();  // (a plain GL swap waits for the refresh itself)
                refresh_waited_ = true;
                note_refresh(seconds(), period);
            }
            const double shown = (unpaced ? virtual_clock_ : last_refresh_) + period;  // when a frame drawn now shows
            if (shown >= frame_end) break;  // that refresh belongs to the next emulated frame
            const double between_from = seconds();
            const unsigned between = runtime_->render_between((shown - emu_time_) / kFrameSeconds);
            const double interp_ms = (seconds() - between_from) * 1000.0;
            ntr::Frame f = frame;
            if (between) f.gl_texture = between;
            std::string path;
            if (shot_path) {
                path = shot_path;
                if (k > 0) {
                    const size_t dot = path.rfind('.');
                    path.insert(dot == std::string::npos ? path.size() : dot, "-" + std::to_string(k));
                }
            }
            present_timed(&f, shot_path ? path.c_str() : nullptr, k, interp_ms, refresh_late_ms_);
            if (unpaced)
                virtual_clock_ += period;
            else if (presenter_.flip_model())
                refresh_waited_ = false;
            else
                note_refresh(seconds(), period);  // the swap returned at the refresh
        }
        emu_time_ = frame_end;
    }

    // Variable refresh rate: no refreshes to wait for. Frames are presented at once, on a timer, rate_hz() times a second
    // (tearing allowed, so a G-Sync or FreeSync display refreshes when the frame arrives), each with the 3D blended for
    // the moment it is presented. A frame shows the instant it is ready: the lowest delay there is.
    void present_variable_rate(const ntr::Frame& frame, const char* shot_path) {
        const double period = 1.0 / rate_hz();
        presenter_.set_vsync(false);
        presenter_.set_tearing(presenter_.tearing_supported());
        if (seconds() > emu_time_ + 0.1) {  // started, paused or fell behind
            if (perf && emu_time_ > 0)
                std::fprintf(stderr, "perf: frame %llu: %.1f ms behind, resynced\n", (unsigned long long)frames_,
                             (seconds() - emu_time_) * 1000.0);
            emu_time_ = next_present_ = seconds();
        }
        const double frame_end = emu_time_ + kFrameSeconds;
        for (int k = 0; next_present_ < frame_end; k++) {
            wait_until(next_present_);
            const double now = seconds();
            if (perf && now > next_present_ + 0.5 * period)
                std::fprintf(stderr, "perf: frame %llu: presented %.1f ms late\n", (unsigned long long)frames_,
                             (now - next_present_) * 1000.0);
            const unsigned between = runtime_->render_between(std::clamp((now - emu_time_) / kFrameSeconds, 0.0, 1.0));
            const double interp_ms = (seconds() - now) * 1000.0;
            ntr::Frame f = frame;
            if (between) f.gl_texture = between;
            std::string path;
            if (shot_path) {
                path = shot_path;
                if (k > 0) {
                    const size_t dot = path.rfind('.');
                    path.insert(dot == std::string::npos ? path.size() : dot, "-" + std::to_string(k));
                }
            }
            present_timed(&f, shot_path ? path.c_str() : nullptr, k, interp_ms, std::max(0.0, now - next_present_) * 1000.0);
            if (perf) note_presents(now);
            next_present_ += period;
            if (next_present_ < seconds() - 0.05) next_present_ = seconds();  // fell behind: resync
        }
        emu_time_ = frame_end;
    }

    // --perf: the presents per second with variable refresh, every two seconds.
    void note_presents(double now) {
        if (now - present_count_from_ >= 2.0) {
            if (present_count_from_ > 0)
                std::fprintf(stderr, "perf: frame %llu: %.1f presents per second (variable refresh)\n", (unsigned long long)frames_,
                             present_count_ / (now - present_count_from_));
            present_count_from_ = now;
            present_count_ = 0;
        }
        present_count_++;
    }

    // The frames per second presented with variable refresh: the limit, or a little under the display's refresh rate. At
    // or above the panel's top rate a frame can arrive while the panel is still drawing the last one, and then it tears
    // (the usual advice for G-Sync and FreeSync is a limit 3 fps under the refresh rate).
    double rate_hz() const {
        if (settings.rate_cap > 0) return settings.rate_cap;
        const double hz = display_hz();
        return hz - std::max(3.0, hz * 0.02);
    }

    // Sleeps until `t` (seconds()), spinning for the last half millisecond.
    static void wait_until(double t) {
        for (;;) {
            const double left = t - seconds();
            if (left <= 0) return;
            if (left > 0.0015)
                SDL_DelayPrecise(Uint64((left - 0.0005) * 1e9));
            else
                std::this_thread::yield();
        }
    }

    // A display refresh at `t`. With --perf, a refresh that came more than a refresh late (a frame shown twice, or
    // a hitch) is logged.
    void note_refresh(double t, double period) {
        refresh_late_ms_ = last_refresh_ > 0 ? std::max(0.0, t - last_refresh_ - period) * 1000.0 : 0;
        if (perf && last_refresh_ > 0 && t - last_refresh_ > 1.5 * period)
            std::fprintf(stderr, "perf: frame %llu: %.1f ms between refreshes (%.1f ms expected)\n",
                         (unsigned long long)frames_, (t - last_refresh_) * 1000.0, period * 1000.0);
        last_refresh_ = t;
    }

    // Speed-up: the sound plays as much faster as the game (higher too); none at "as fast as possible" (on_audio drops it).
    void speed_audio() {
        if (!audio_) return;
        const float ratio = fast_forward_ && settings.speedup > 1 ? float(settings.speedup) : 1.0f;
        SDL_SetAudioStreamFrequencyRatio(audio_, ratio);
        if (fast_forward_ && settings.speedup == 0) SDL_ClearAudioStream(audio_);
    }

    void pace() {
        using clock = std::chrono::steady_clock;
        if (scene_skip_ || (fast_forward_ && settings.speedup == 0)) return;  // (speed-up as fast as possible, a seen scene)
        const double period = fast_forward_ ? kFrameSeconds / settings.speedup : kFrameSeconds;
        next_frame_ += std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(period));
        auto now = clock::now();
        if (perf && !fast_forward_ && now > next_frame_ + std::chrono::duration<double>(kFrameSeconds / 2))
            std::fprintf(stderr, "perf: frame %llu: %.1f ms late\n", (unsigned long long)frames_,
                         std::chrono::duration<double>(now - next_frame_).count() * 1000.0);
        pace_late_ms_ = std::max(0.0, std::chrono::duration<double>(now - next_frame_).count()) * 1000.0;
        if (next_frame_ < now - std::chrono::milliseconds(100)) next_frame_ = now;  // fell behind: resync
        while (clock::now() < next_frame_) {
            auto left = next_frame_ - clock::now();
            if (left > std::chrono::milliseconds(2))
                SDL_Delay(1);
            else
                std::this_thread::yield();
        }
    }

    // The online service (online.hpp): told the settings and the team's name now and then. Runs that are not the player
    // playing (scripts, UI scripts, replays, dumps, the DS comparison follower, read-only saves) never send.
    void online_tick() {
        if (online_may_send_ < 0) {
            static const bool live_test = std::getenv("EOS_ONLINE_LIVE") != nullptr;  // (testing: a scripted run counts as play)
            const bool played = script.empty() && !restore_frame && !follow_input && !scripted_ui;
            online_may_send_ = (played || live_test) && !read_only_save;
            ledger::on_commit([this](const ledger::State& s) {
                configure_online();  // (with the team's name as it is now)
                online::committed(s);
            });
            configure_online();
        } else if (frames_ % 30 == 0) {
            configure_online();
        }
    }
    void configure_online() {
        online::Config config;
        config.enabled = online_may_send_ > 0 && settings.online_enabled;  // (not before the first frame)
        config.server = settings.online_server;
        config.share_team = settings.online_share_team;
        config.invasions = settings.online_invasions;
        config.bounties = settings.online_bounties;
        config.data_dir = data_dir;
        config.save_path = save_path_;
        if (runtime_ && ledger_playing_ > 60) {  // (TEAM_NAME, EU)
            for (uint32_t i = 0; i < 10; ++i)
                if (const char c = char(runtime_->peek8(0x022AC258 + i)); c) config.team_name += c;
                else break;
        }
        online::configure(config);
    }

    // Other players' teams (invasion.hpp): the run is followed once a frame, and what happened is told.
    void invasion_tick() {
        if (!runtime_) return;
        const ledger::Mem mem{[this](uint32_t a) { return runtime_->peek8(a); }, [this](uint32_t a) { return runtime_->peek16(a); },
                              [this](uint32_t a) { return runtime_->peek32(a); }};
        invasion::tick(mem, presenter_.dungeon(), ground_);
        if (online_may_send_ > 0 && settings.online_enabled) invade_online(mem);  // (never in a replay)
        for (const std::string& line : online::take_news())
            ui::push_toast({"info", line, "News of your shared team.", std::chrono::seconds(5)});
        for (const invasion::Event& e : bounty::take_events()) bounty_news(e);
        for (const invasion::Event& e : invasion::take_events()) {
            if (e.type == invasion::Event::Spawned) director_.arrived(e.token);
            if (e.type == invasion::Event::Won || e.type == invasion::Event::Lost) online::result(e.token, e.type == invasion::Event::Won);
            if (e.type == invasion::Event::RewardGiven) reward_toast(e);
            if (e.type != invasion::Event::Spawned) continue;
            std::string name;  // (the game's bytes, read as Latin-1)
            for (const char ch : e.team_name)
                if (const auto c = static_cast<unsigned char>(ch); c < 0x80) name += ch;
                else name += char(0xc0 | c >> 6), name += char(0x80 | (c & 0x3f));
            ui::push_toast({"info", "Team " + name + " has appeared!", "Another explorer's team is on this floor.",
                            std::chrono::seconds(5)});
        }
    }

    // A game's bytes read as Latin-1, for the host's own text.
    static std::string latin1(const std::string& bytes) {
        std::string out;
        for (const char ch : bytes)
            if (const auto c = static_cast<unsigned char>(ch); c < 0x80) out += ch;
            else out += char(0xc0 | c >> 6), out += char(0x80 | (c & 0x3f));
        return out;
    }

    void reward_toast(const invasion::Event& e) {
        const std::string item = item_text.loaded() ? eos::item_info::plain(item_text.raw(eos::item_info::kNameBase + e.item)) : "an item";
        ui::push_toast({"info", (e.lost ? "Reward lost: " : "Reward: ") + item,
                        e.lost      ? "Your bag is full and there was no room to put it down."
                        : e.at_feet ? "Your bag is full: it lies at your feet."
                                    : "It is in your bag.",
                        std::chrono::seconds(5)});
    }

    // What happened to a wanted team (bounty.hpp).
    void bounty_news(const invasion::Event& e) {
        if (e.type == invasion::Event::Won || e.type == invasion::Event::Lost) online::result(e.token, e.type == invasion::Event::Won);
        if (e.type == invasion::Event::RewardGiven) reward_toast(e);
        if (e.type == invasion::Event::Spawned)
            ui::push_toast({"info", "Wanted team " + latin1(e.team_name) + " is here!", "Beat every member to finish the job.",
                            std::chrono::seconds(5)});
    }

    // Wanted teams from the server (bounty_director.hpp): kept beside the save, and in town one is put on a job.
    void wanted_online(const ledger::Mem& mem) {
        std::vector<std::string> lines;
        for (const online::Candidate& c : online::take_bounties()) lines.push_back(c.token + " " + std::to_string(c.reward) + " " + c.team);
        bounty_director_.offer(lines);
        if (settings.online_bounties && !cfie::coop && ledger_attached_) {
            // (testing: a save in a dungeon has no board; bounty.hpp makes the job)
            static const bool testing = std::getenv("EOS_TEST_BOUNTY_JOB") != nullptr;
            bool town = testing, board_takes = false, letter_open = false;
            if (!testing && ground_ && ledger_playing_ > 60) {
                town = true;
                const uint32_t jobs = mem.r32(0x020B13BC);  // (the game's job lists, EU; the outlaw board, the cafe's slot)
                if (jobs >= 0x02000000 && jobs < 0x02400000) {
                    const auto job = [&](uint32_t at) {
                        return bounty::Job{uint8_t(mem.r8(at)), uint8_t(mem.r8(at + 1)), uint8_t(mem.r8(at + 2)), uint8_t(mem.r8(at + 4)),
                                           uint8_t(mem.r8(at + 5)), int32_t(mem.r32(at + 8)), uint16_t(mem.r16(at + 0xE)),
                                           uint16_t(mem.r16(at + 0x10)), uint16_t(mem.r16(at + 0x12))};
                    };
                    std::array<bounty::Job, 8> board;
                    for (uint32_t i = 0; i < board.size(); ++i) board[i] = job(jobs + 0x200 + 32 * i);
                    board_takes = !bounty::state().made_today &&
                                  bounty::choose(board, [&](uint8_t dungeon) { return invasion::cleared(mem, dungeon); }).has_value();
                    const bounty::Job letter = job(jobs + 0x300);
                    letter_open = bounty::open_letter(letter) &&
                                  std::none_of(bounty::state().list.begin(), bounty::state().list.end(),
                                               [&](const bounty::Bounty& b) { return letter.same(b.job); });
                }
            }
            const auto takes = [&](const std::string& team) {
                if (testing || board_takes) return true;
                const auto t = letter_open ? invasion::parse(team) : std::nullopt;
                return t && t->members.size() >= 3;
            };
            if (const auto what = bounty_director_.next(town, takes)) wanted(*what);
        }
        bounty::set_ready(bounty_director_.ready());
    }

    // The online side of invasions (invasion_director.hpp): shares the team at a run's first floor, holds the team the
    // server names, and now and then asks for it to appear.
    void invade_online(const ledger::Mem& mem) {
        invasion::Director::Seen seen;
        seen.run = ledger::run_id();
        const uint32_t d = presenter_.dungeon() && !ground_ ? mem.r32(0x02354138) : 0;  // (DUNGEON_PTR, EU)
        if (d >= 0x02000000 && d < 0x02400000 && mem.r8(d + 0x749)) {
            seen.dungeon = true;
            seen.floor = int(mem.r8(d + 0x748) << 8 | mem.r8(d + 0x749));
            seen.cleared = invasion::cleared(mem, uint8_t(mem.r8(d + 0x748)));
        }
        seen.coop = cfie::coop;
        const auto ask = director_.entry(seen, settings.online_share_team, settings.online_invasions, [&]() -> std::optional<std::string> {
            if (const auto team = invasion::read_own_team(mem)) return invasion::encode(*team);
            return std::nullopt;
        }, settings.online_bounties);
        if (ask) online::entered_dungeon(ask->run, ask->team, ask->candidates, ask->bounties ? bounty_director_.wanted() : 0);
        wanted_online(mem);
        if (auto c = online::take_candidate()) director_.offer(std::move(*c));
        static std::mt19937 random{std::random_device{}()};  // (the host's own: the outcome is on the input timeline)
        if (const auto what = director_.roll(seen, settings.online_invasions, settings.online_invasion_rate, uint32_t(random())))
            invade(*what);
    }

    // The item ledger (ledger.hpp): attached to the save the game starts with (and again on a return to the title menu, by
    // the save as it is then); looks at the items once a frame, a while after ground or dungeon mode is up (the save is read
    // into the game's memory by then).
    void ledger_tick() {
        if (!runtime_) return;
        const bool playing = title_seen_ && (ground_ || presenter_.dungeon());
        if (!ledger_attached_) {
            std::vector<uint8_t> save = save_;
            if (save.empty() && !save_path_.empty()) {
                std::ifstream in(save_path_, std::ios::binary);
                save.assign(std::istreambuf_iterator<char>(in), {});
            }
            ledger::attach(save_path_, save, read_only_save);
            invasion::attach(save_path_, save, read_only_save);
            bounty::attach(save_path_, save, read_only_save);
            bounty_director_ = {};
            bounty_director_.offer(bounty::ready());
            ledger_attached_ = true;
        }
        if (!playing) {
            if (ledger_playing_ > 60 && runtime_->overlay_loaded(1)) ledger_attached_ = false;  // (back at the title menu)
            if (!ledger_attached_) ledger_playing_ = 0;
            return;
        }
        if (++ledger_playing_ <= 60) return;
        const ledger::Mem mem{[this](uint32_t a) { return runtime_->peek8(a); }, [this](uint32_t a) { return runtime_->peek16(a); },
                              [this](uint32_t a) { return runtime_->peek32(a); }};
        int slot = -1;  // (the town menus' overlays share one address: which is in)
        for (uint32_t id = 13; id <= 28 && slot < 0; ++id)  // (12 is empty)
            if (runtime_->overlay_loaded(id)) slot = int(id);
        ledger::tick(mem, frames_, presenter_.dungeon(), ground_, slot);
    }

    void flush_save() {
        frames_since_save_ = 0;
        if (!save_dirty_ || save_path_.empty() || read_only_save || coop::run::borrowed()) return;
        std::error_code ec;  // (a bare file name has no folder to make)
        if (save_path_.has_parent_path()) std::filesystem::create_directories(save_path_.parent_path(), ec);
        std::ofstream f(save_path_, std::ios::binary);
        f.write(reinterpret_cast<const char*>(save_.data()), std::streamsize(save_.size()));
        save_dirty_ = false;
        f.close();
        home_saved();
        ledger::flushed(save_);
        invasion::flushed(save_);
        bounty::flushed(save_);
    }

    invasion::Director director_;
    bounty::Director bounty_director_;
    SDL_Window* window_ = nullptr;
    video::Presenter presenter_;
    float pixel_ratio_ = 1;  // window pixels per window coordinate (high-DPI displays)
    SDL_Window* window2_ = nullptr;  // the second screen's window (Windows layout)
    float pixel_ratio2_ = 1;
    bool fullscreen_ = false;
    int applied_window_width_ = 1280, applied_window_height_ = 720;
    SDL_Rect windowed_{};    // the window's place before going fullscreen
    bool windowed_maximized_ = false;
    bool settings_dirty_ = false;  // changed since settings.ini was written
    static constexpr int kCoopPort = 47600;  // the Co-op window's host listens here without a relay
    netplay::End net_end_ = netplay::End::None;  // ... as netplay saw it (the text may be the host's words: never compared)
    std::string net_over_;                   // why a guest's session ended
    uint32_t net_left_ = 0;                  // the guests the host has said left (a bit each)
    coop::TurnTracker turn_tracker_;         // the co-op turn pill (coop_turn.hpp)
    std::string turn_names_[4];              // the Pokemon's nicknames by team slot (turn pill)
    uint64_t turn_names_at_ = 0;
    std::string turn_names_trace_;
    ntr::VideoSettings sent_video_;
    bool title_dirty_ = false;
    SDL_AudioStream* audio_ = nullptr;
    SDL_Gamepad* gamepad_ = nullptr;
    SDL_Gamepad* gamepad2_ = nullptr;  // co-op: player 2's gamepad (the second one connected)
    std::vector<uint8_t> character_kept_;  // what keep_character last wrote
    unsigned ready_seen_ = 0, ready_mask_ = 0, ready_told_ = 0;  // the ready check (host)
    bool ready_ = false;                                          // it is running
    uint32_t ready_held_ = 0;
    Home home_;                            // guest: what was brought into this session
    unsigned home_kept_ = 0;               // guest: the progress revision last written
    uint64_t home_applied_ = 0;            // alone: the frame progress was taken into this game (0: not yet)
    bool home_stale_ = false;              // newer progress than what was taken in
    bool home_refused_told_ = false;       // the player has heard that progress was refused
    size_t home_given_ = 0;                // bytes of recorded items already on their way to the bag
    std::vector<uint8_t> home_moves_;      // the character last taken in (its moves count as this game's)
    uint32_t coop_held_[4] = {};       // co-op: the other players' DS buttons last frame (their presses are the new ones)
    ntr::Runtime* runtime_ = nullptr;
    std::chrono::steady_clock::time_point next_frame_;
    double emu_time_ = 0;          // display-rate 3D: when the current emulated frame went on screen (seconds)
    double virtual_clock_ = 0;     // display-rate 3D with --unpaced: the virtual display's time
    int dump_id_ = -1, dump_frame_ = -1;  // --dump-movie-frames: the cutscene frame last seen
    bool dump_pending_ = false;
    bool refresh_waited_ = false;  // display-rate 3D: waited for a refresh not yet drawn for
    double last_refresh_ = 0;      // display-rate 3D: when that refresh was (seconds)
    double present_count_from_ = 0;  // --perf: when the count of presents started
    int present_count_ = 0;
    double next_present_ = 0;      // variable refresh: when the next frame is to be presented (seconds)
    std::filesystem::path save_path_;
    std::vector<uint8_t> save_;
    bool ledger_attached_ = false;
    uint64_t ledger_playing_ = 0;  // frames in ground or dungeon mode since the ledger was attached
    bool save_dirty_ = false;
    int frames_since_save_ = 0;
    std::atomic<uint64_t> frames_{0};  // (the main thread reads it for --perf)

    bool background_ = false, main_focused_ = true, second_focused_ = false;
    bool skipping_ = false;
    std::set<std::string> seen_scenes_;  // scene_skip(): acting scenes seen to their end (seen_scenes.txt)
    bool seen_loaded_ = false, scene_watch_ = false, scene_told_ = false;
    std::string scene_now_;     // the acting scene running now ("" if none)
    bool scene_skip_ = false;   // a seen scene runs unpaced and silent now (Settings > Game > Skip cutscenes already seen)
    bool fast_forward_ = false;  // the "Speed-up" key: settings.speedup times as fast (not a setting: the game's state is the same)
    double ff_presented_ = 0;    // when speed-up last presented a frame
    bool input_active_ = false;
    bool native_ui_enabled_ = false;
    uint32_t ui_parts_ = Part::All;  // native game-window classes on (F1 > Debug)
    bool sub_screen_ = true;
    eos::scene::Table scene_table_;
    bool scene_table_loaded_ = false;
    eos::scene::Key scene_key_;
    bool scene_fit_ = false;  // a "fit" row matches the scene (scene_layouts.txt)
    const bool ui_check_ = std::getenv("EOS_UI_CHECK") != nullptr;  // testing: native_ui_check (the scenario runner sets it)
    eos::native_ui::Checker ui_checker_;
    bool talk_aside_ = false;  // a stacked cutscene pair moved left for the talk box (menu_layout::side_talk)
    eos::menu_layout::Settled stacked_width_;
    bool stacked_settled_ = false;
    const eos::scene::Row* scene_row_ = nullptr;  // (points into scene_table_, loaded once)         // screen-1 talk boxes claimed (and so drawn) this frame
    bool minimap_native_ = false;    // the game's map layer holds blanks (the port draws the map)
    uint32_t claims_ = 0;            // claim_config() last frame
    std::shared_ptr<const eos::native_ui::Snapshot> native_ui_snapshot_;
    eos::native_ui::Router native_ui_router_;
    bool input_hold_ = false;
    bool app_down_[input::kActionCount] = {};  // app action inputs held last frame
    uint32_t presses_ = 0;  // DS buttons that went down (input events) since the last update_input
    uint8_t controls_lit_[input::kFirstAppAction] = {};  // controls overlay: frames each button stays lit
    bool controls_shown_ = false;

    // DS buttons, in the order of input::Action.
    static constexpr uint32_t kDsBits[] = {ntr::KeyA,  ntr::KeyB,  ntr::KeyX,     ntr::KeyY,      ntr::KeyL,    ntr::KeyR,
                                           ntr::KeyStart, ntr::KeySelect, ntr::KeyUp, ntr::KeyDown, ntr::KeyLeft,
                                           ntr::KeyRight};
    static_assert(std::size(kDsBits) == input::kFirstAppAction);
    uint64_t script_quit_ = 0;                 // the frame a script's quit step ends the run (0 = none)
    int report_shot_tries_ = 0;
    int report_countdown_ = 0;                 // frames until the screenshot for a problem report
    std::string report_shot_, report_stamp_, report_description_;
    std::filesystem::path report_dir_, checkpoint_input_;
    std::vector<uint8_t> checkpoint_save_, checkpoint_wifi_, checkpoint_invasion_, checkpoint_bounty_;
    uint32_t checkpoint_rom_ = 0;
    input_script::Recorder checkpoint_recorder_;
    std::vector<CheckpointSettings> checkpoint_settings_;
    std::vector<std::pair<uint64_t, int>> checkpoint_widths_;
    bool screenshot_requested_ = false;
    int screenshot_countdown_ = 0;
    std::string standalone_shot_;
    bool ui_ready_ = false;                    // the interface is up
    double ui_visible_at_ = -100;              // when something of it last was showing (seconds())
    bool ui_was_open_ = false;                 // something of it was showing last frame
    bool quit_requested_ = false;              // Quit, in the start screen or the menu
    bool report_requested_ = false;            // Report an issue
    bool settings_changed_ = false;            // the interface changed a setting
    bool update_noted_ = false;                // the newer release was announced over the game
    bool start_requested_ = false;             // the game was built: start it
    std::string script_shot_;                  // --ui-script: save the next frame shown here
    std::atomic<bool> done_{false};            // the game thread has finished (the main thread may close the window)
    static constexpr uint64_t kMaxLogoSkipFrames = 900;  // the logos end around frame 564

public:
    uint64_t restore_frame = 0, restore_hash = 0;
    ui::Modal* restore_progress_ = nullptr;  // the "Loading bug dump" dialog while the frames before the checkpoint are replayed
    // The ground behaviours that change guest memory (mirrored map edges, the sprite margin) are on after this frame: 0 in a
    // normal session; in a bug-dump replay the frame they came on in the recorded session (behaviours.txt; a dump without it
    // was recorded before them or in a replay that turned them on at its checkpoint). A dump made in a restored session
    // stores the same frame, so its replay matches too.
    uint64_t behaviour_from = 0;
    // The same for the cutscene entrances from past the wide edge (cfie::wide_entrances; behaviours.txt "entrances N", newer dumps).
    uint64_t entrances_from = 0;
    // The same for wrapping ground maps drawn left of their first chunk (cfie::wrap_floor; behaviours.txt "wraps N").
    uint64_t wraps_from = 0;
    // The same for native screen-1 talk boxes (eos::native_ui::set_sub_screen; behaviours.txt "subwindows N").
    uint64_t subwindows_from = 0;
    // The same for the picture-sheet maps kept 4:3 (cfie::picture_sheets; behaviours.txt "sheets N").
    uint64_t sheets_from = 0;
    // One-screen ground art stays 4:3 (cfie::screen_pictures; behaviours.txt "screens N").
    uint64_t screens_from = 0;
    // Single story pictures stay 4:3 (cfie::story_pictures; behaviours.txt "pictures N").
    uint64_t pictures_from = 0;
    // Ground map windows drawn for the coming width at once (cfie::early_reach; behaviours.txt "reach N").
    uint64_t reach_from = 0;
    // At a side of a ground map with a screen transition the camera stops at the map's edge (cfie::exit_clamp; behaviours.txt "exits N").
    uint64_t exits_from = 0;
    // The same for native advanced menus (eos::native_ui::set_advanced_menus; behaviours.txt "advanced N").
    uint64_t advanced_from = 0;
    // The same for the redraws when native parts are switched while shown (redraw_claimed_windows, restore_minimap_layer;
    // behaviours.txt "redraws N").
    uint64_t redraws_from = 0;
    // Dungeon darkness and monsters shown as far as the picture (cfie::native_wide; behaviours.txt "nativewide N").
    uint64_t nativewide_from = 0;
    // Past a ground map's left/right edge its outer wall repeats instead of the map mirrored (cfie::repeat_edges; behaviours.txt "edges N").
    uint64_t edges_from = 0;
    // Simple objects (shadows, dungeon floor items) drawn as far as monsters are displayed (cfie::wide_objects; behaviours.txt "objects N").
    uint64_t objects_from = 0;
    // Ground bubbles wrap past the wide picture's edges (cfie::wide_bubbles; behaviours.txt "bubbles N").
    uint64_t bubbles_from = 0;
    // 3D weather tiled across the wide dungeon picture (cfie::wide_weather; behaviours.txt "weather N").
    uint64_t weather_from = 0;
    // The map list rectangle of a window that was drawn by the game and is native again (eos::native_ui::set_ghost_fix; behaviours.txt
    // "ghosts N"): it writes the guest's window-map list, so a dump from before it replays without.
    uint64_t ghosts_from = 0;
    // Team selection menus and partial menus native, a native list kept while it is reprinted (eos::native_ui::set_more_menus;
    // behaviours.txt "menus N"): each changes which window maps the guest gets.
    uint64_t menus_from = 0;
    // Options menus and the Sky Jukebox windows native (eos::native_ui::set_panel_menus; behaviours.txt "panels N"): as "menus".
    uint64_t panels_from = 0;
    cfie::MapEdges shown_edges_;  // (the previous frame's map edges: what this frame's picture shows)
    bool verify_state_only = false, restore_ok = false, restore_was_unpaced = false;
    std::vector<CheckpointSettings> restore_settings;
    size_t restore_event_ = 0, restore_width_event_ = 0;
    int restore_extra_ = -1;
    int engine_room_[2] = {-1, -1}, room_age_[2] = {0, 0};  // cfie::engine_room as last drawn (show=both width)
    std::vector<std::pair<uint64_t, int>> restore_widths;
    Settings settings;
    std::filesystem::path settings_path;
    std::filesystem::path scene_layouts_path;  // the user's scene_layouts.txt (replaces the built-in table if it exists)
    uint64_t exit_after_frames = 0;  // 0 = run until the window closes
    uint64_t crash_at_frame = 0, abort_at_frame = 0, report_at_frame = 0;  // testing the crash dialog and the report
    std::map<uint64_t, std::string> screenshots;  // debugging: save the window at these frames
    std::ofstream effect_log_;      // EOS_EFFECT_CENSUS
    std::ofstream centre_log_;      // EOS_WORLD_CENTRE_TRACE (passive 1x completed GL texture readback)
    uint32_t effect_darkness_[2]{};
    std::ofstream presentation_log_;
    std::pair<uint16_t,uint16_t> presentation_brightness_{};
    std::map<uint64_t, std::pair<int, int>> resizes;  // testing: resize the window at these frames (--resize-at-frame)
    std::vector<ScriptStep> script;  // testing: scripted input, in frame order
    size_t acting_script_pos_ = 0;   // first script step not before the current frame (for "acting" steps)
    std::string dump_movie_dir;      // debugging: --dump-movie-frames
    PerfLog perf_log;  // testing: --perf-log
    HashLog hash_log;  // testing: --frame-hash
    bool hash_reference_loaded_ = false;
    std::map<uint64_t, std::pair<uint64_t, uint64_t>> hash_reference_;  // testing: EOS_HASH_REFERENCE
    double pace_late_ms_ = 0, refresh_late_ms_ = 0;
    input_script::Recorder recorder;  // testing: --record-input (writes nothing unless opened)
    bool mix_real_input = false;      // testing: --mix-real-input: a replay also gets the real keyboard, mouse and gamepad
    bool mix_after_restore = false;   // --mix-real-input with --load-bug-state: from the checkpoint on (the replay up to it stays exact)
    std::map<std::string, std::string> emulation_last_;  // emulation_settings() as the recording last saw them
    bool mark_down_ = false;          // F12 (marks the recording) was down last frame
    bool read_only_save = false;     // testing: the game may save, but nothing is written to disk
    bool scripted_ui = false;        // testing: --ui-script drives the menus
    bool net_allowed = false;        // the online service may run (ui/online_app.hpp)
    int online_may_send_ = -1;       // decided at the first frame (-1: not yet)
    bool unpaced = false;            // testing: run as fast as possible
    bool cheap_between_shots = false;  // testing: draw cheaply except around screenshots (update_cheap)
    bool frame_time_ui = false;        // testing: popups and animations run on emulated frames (ui::advance_frame_time)
    uint64_t cheap_warmup = kCheapWarmup;
    bool cheap_ = false;
    int full_scale_ = 1;  // the internal resolution of the last sync_video, without cheap drawing
    size_t cheap_script_pos_ = 0;
    bool show_prelaunch = false;     // the start screen is shown over the window
    std::filesystem::path data_dir, toolchain_dir, ui_shot_dir;
    bool data_dir_given = false;      // --data-dir (passed on when the program starts itself again)
    std::filesystem::path rom_path;   // the ROM the game was loaded from (for F1 > Load dump)
    // Debugging: the DS comparison window (ds_compare.hpp). This process leads (compare_: the follower process), or with
    // --follow-input it is the DS window and follows (follower_: the leader's input).
    std::unique_ptr<ds_compare::Leader> compare_;
    bool compare_requested_ = false;          // F1 > Debug: open or close it at the next frame boundary
    uint64_t compare_at_frame = 0;            // --ds-compare / --ds-compare-at-frame
    std::vector<std::string> compare_steps_;  // cheats for the next frame, sent before its input
    bool follow_input = false;
    ds_compare::Follower follower_;
    // Co-op netplay (netplay_session.hpp): null when playing alone.
    std::unique_ptr<netplay::Session> net_;
    std::unique_ptr<netplay::Session> seamless_;  // seamless play: presence and messages, no shared game
    online_play::Play play_;                      // the online room (online_play.hpp)
    std::unique_ptr<netplay::Session> joining_;   // seamless: joining an online host while the game runs
    uint64_t online_visit_ = 0;                   // the play_ visit the session belongs to (0: none)
    std::string online_end_;                      // why a shared story's guest game is to end (net_frame)
    bool online_story_ = false;                   // ... and it shares the host's story
    bool online_leave_wanted_ = false;
    uint64_t joining_since_ = 0, online_status_next_ = 0, online_test_next_ = 0;
    bool online_test_listed_ = false, online_test_acted_ = false;
    uint64_t seamless_seen_[4] = {}, seamless_ground_ = 0;
    unsigned seamless_present_ = 0;
    // A shared dungeon run (coop_run.cpp): the player who starts it is run player 0, joiners 1-3.
    enum class Run { None, Waiting, Packaging, Arriving, On } run_phase_ = Run::None;
    int run_index_ = -1, run_joiners_ = 0, run_slots_[3] = {}, run_starter_ = 0, vote_from_ = -1, vote_dungeon_ = 0;
    uint64_t vote_since_ = 0, run_since_ = 0, net_base_ = 0;
    bool run_ach_ = false, run_unpaced_ = false;
    int run_map_ = 0, run_place_ = 0, run_story_dungeon_ = -1;
    int run_story_step_ = -1;
    const ntr::Frame* waiting_frame_ = nullptr;
    unsigned turn_loops_ = 0, message_frames_ = 0;  // (turn sync, another game's turn)
    // After a story run: this player's own story went on, or the starter's is being watched.
    enum class Tail { None, Own, Watching } tail_ = Tail::None;
    bool run_visit_ = false;
    uint8_t run_theirs_[4] = {};
    uint64_t tail_since_ = 0, story_ground_ = 0;
    int free_frames_ = 0;
    std::vector<int> group_;  // (starter) who was along in the story dungeon just cleared
    bool asking_ = false;
    uint64_t go_home_at_ = 0;
    std::vector<uint8_t> answers_[4], run_package_;
    std::deque<std::pair<int, netplay::Bytes>> run_mail_;
    std::optional<Settings> run_saved_;
    std::string run_game_;
    uint32_t net_held_ = 0;
    bool net_desync_ = false;
    std::optional<app_icon::Icon> icon_;  // the game's icon, once it is set up
    std::thread exe_icon_thread_;
    bool patch_exe_icon = false;          // write it into skypc.exe (not in tests: --data-dir, nor with --no-exe-icon)
    setup::Status status;
    // --acting-at-frame: start a story scene ("acting") the way the script opcode ExecuteActing does (GroundSupervision
    // ExecuteActing, EU ov11 0x022F7CF4 = NA ov11_022F7354): request type 6 in the ground state (GROUND_STATE_PTRS EU
    // 0x02325834: +0x10C type, +0x112 level, +0x114 the scene's 8-character name, +0x11C/+0x11D the opcode's last two
    // arguments, 0 as in the game's own cutscene-save resume) and, as the opcode does, the next level (NA ov11_02324E80
    // + 0xA = EU 0x023259CA). Waits (false) for free walking (accepted request +0xF4 = 3, Enter; nothing pending): queued
    // during Continue's common routine the scene is overridden by it. The dispatcher (EU 0x022F800C) loads the scene's
    // level (map and actors) itself. Testing only: story variables and the top screen stay as they were (the walking
    // Controls chart), and a scene that waits on a top-screen fade or on actors of the real story stalls on black.
    // The id of a story routine of the game's common-routine table (EU ov11 0x0231D208, {u16 id, u16 type, char* name}) by name
    // or decimal number; -1 when unknown.
    int common_routine_id(const std::string& want) {
        constexpr uint32_t kRoutines = 0x0231D208, kCount = 701;
        int id = std::isdigit(static_cast<unsigned char>(want.empty() ? 'x' : want[0])) ? std::atoi(want.c_str()) : -1;
        for (uint32_t i = 0; i < kCount && id < 0; ++i) {
            const uint32_t name = runtime_->peek32(kRoutines + i * 8 + 4);
            if (name < 0x02000000 || name >= 0x02400000) break;
            std::string n;
            for (uint32_t k = 0; k < 40; ++k) {
                const char ch = char(runtime_->peek8(name + k));
                if (!ch) break;
                n += ch;
            }
            if (n == want) id = int(runtime_->peek16(kRoutines + i * 8));
        }
        return id;
    }
    // Free walking on a ground map: no request pending (+0x10C, +0xF0) and the last accepted one (+0xF4) is Enter (3), or a
    // station (4: ExecuteStationCommon, which story routines end with, e.g. the crew room on a chapter's first morning) whose
    // script is over (+0xEC 0).
    bool free_walking(uint32_t gs) const {
        const uint32_t accepted = runtime_->peek32(gs + 0xF4);
        return !runtime_->peek32(gs + 0x10C) && !runtime_->peek32(gs + 0xF0) &&
               (accepted == 3 || (accepted == 4 && !runtime_->peek32(gs + 0xEC)));
    }
    // Achievements (achievements.hpp), every 30 frames from the frame loop: the save state the rules read, from guest memory
    // (EU addresses, pmdsky-debug). Only read in ground or dungeon mode, after the title menu: a save is loaded then.
    eos::ach::State read_achievement_state(bool dungeon) const {
        eos::ach::State st;
        constexpr uint32_t kVars = 0x022AB9EC;         // SCRIPT_VARS_VALUES
        constexpr uint32_t kAdventureLogPtr = 0x020B0894, kRankPoints = 0x022AC258 + 0xC, kRankUpTable = 0x020A30C8;
        const uint32_t log = runtime_->peek32(kAdventureLogPtr);
        if (!title_seen_ || !(ground_ || dungeon) || log < 0x02000000 || log >= 0x02400000) return st;
        for (uint32_t i = 0; i < 32; ++i) st.conquest[i] = uint8_t(runtime_->peek8(kVars + 0x1F7 + i));
        st.episodes = uint8_t(runtime_->peek8(kVars + 0x18E));
        static constexpr uint32_t kLogOffsets[] = {0x10, 0x18, 0x1C, 0x24, 0x2C, 0x30, 0x34, 0x3C, 0x28, 0x38};  // (LogField order)
        static_assert(std::size(kLogOffsets) == size_t(eos::ach::LogField::Count));
        for (size_t i = 0; i < std::size(kLogOffsets); ++i) st.log[i] = runtime_->peek32(log + kLogOffsets[i]);
        for (uint32_t i = 0; i < 4; ++i) st.feats[i] = runtime_->peek32(log + i * 4);              // completion_flags
        for (uint32_t i = 0; i < 44; ++i) st.item_kinds += std::popcount(runtime_->peek32(log + 0x1B0 + i * 4));    // items_acquired_flags
        for (uint32_t i = 0; i < 17; ++i) st.moves_flagged += std::popcount(runtime_->peek32(log + 0x16C + i * 4)); // moves_learned_flags
        if (const uint32_t bag = runtime_->peek32(0x020AFF70); bag >= 0x02000000 && bag < 0x02400000)  // (BAG_ITEMS_PTR_MIRROR)
            st.money = runtime_->peek32(bag + 0x1394), st.bank = runtime_->peek32(bag + 0x13A0);       // (main bag's money, Duskull Bank)
        const auto name = [&](uint32_t at) {
            std::string n;
            for (uint32_t i = 0; i < 10; ++i)
                if (const char ch = char(runtime_->peek8(at + i)); ch) n += ch; else break;
            return n;
        };
        const std::string hero = name(kVars + 0x107), partner = name(kVars + 0x111), team = name(0x022AC258);
        st.same_names = !hero.empty() && hero == partner;
        uint64_t h = 1469598103934665603ull;  // (FNV-1a of the three names: which save this is)
        for (const char ch : team + '/' + hero + '/' + partner) h = (h ^ uint8_t(ch)) * 1099511628211ull;
        char id[17];
        std::snprintf(id, sizeof id, "%016llx", (unsigned long long)h);
        st.save_id = id;
        st.rank_points = runtime_->peek32(kRankPoints);
        st.guildmaster_open = runtime_->peek8(kVars + 0x18F + 22 / 8) >> (22 % 8) & 1;  // (PERFORMANCE_PROGRESS_LIST, flag 22)
        for (uint32_t r = 0; r < 13; ++r) st.rank_thresholds[r] = runtime_->peek32(kRankUpTable + r * 16 + 4);
        st.valid = true;
        return st;
    }
    // A cheat, a debug jump or a replay: RecompLauncher is told (its unlocks from now count as Casual). A release build also
    // pauses its own unlocks until the program is started again; a development build (any build that is not exactly a release
    // tag; EOS_ACH_RELEASE=1 tests the release behaviour) keeps unlocking, so cheats and story jumps can be used to test them.
    static bool dev_build() {
        static const bool dev = FFCC_GIT_REV[0] != 0 && !std::getenv("EOS_ACH_RELEASE");
        return dev;
    }
    void achievements_casual(const char* reason) {
        if (!ach_casual_.insert(reason).second) return;
        std::fprintf(stderr, "achievement: casual from now (%s, frame %llu)\n", reason, (unsigned long long)frames_);
        rl::casual(reason);
        if (!dev_build() && !ach_paused_) {
            ach_paused_ = true;
            std::fprintf(stderr, "achievement: paused until the next start (release build, frame %llu)\n", (unsigned long long)frames_);
            if (std::strcmp(reason, "replay") != 0)
                ui::push_toast({"info", "Achievements paused", "A cheat or debug jump was used. Achievements unlock again after a restart.",
                                std::chrono::seconds(5)});
        }
    }
    void achievements_tick(bool dungeon) {
        if (!runtime_) return;
        auto& tracker = eos::ach::tracker();
        if (!ach_loaded_) {
            ach_loaded_ = true;
            tracker.load(report::data_dir() / "achievements.txt");
            if (std::getenv("EOS_TEST_WONDER_MAIL_AGREE")) cfie::wonder_mail_choice = 2;  // testing: no question, the password screen opens
        }
        rl::poll();
        // Wonder Mail S (eos_wonder_mail): the save it was used with, or the next one loaded (passwords are typed at the title
        // menu), gets no more achievements, in every build -- only after the player agreed: the password screen's prompt opens
        // a warning first, and without "Use Wonder Mail S" a typed password is refused. Testing: EOS_TEST_WONDER_MAIL_PROMPT_AT=F
        // fetches the prompt at frame F, EOS_TEST_WONDER_MAIL_AT=F converts a password (both in ground mode); EOS_TEST_WONDER_MAIL_AGREE
        // answers the warning "Use Wonder Mail S" beforehand (scripted presses reach the game only, not the port's own dialogs).
        if (const char* at = std::getenv("EOS_TEST_WONDER_MAIL_PROMPT_AT"); at && !ach_wm_prompt_tested_ && frames_ >= std::strtoull(at, nullptr, 10))
            ach_wm_prompt_tested_ = true, cfie::test_wonder_mail = 1;
        else if (const char* at2 = std::getenv("EOS_TEST_WONDER_MAIL_AT"); at2 && !ach_wm_tested_ && frames_ >= std::strtoull(at2, nullptr, 10))
            ach_wm_tested_ = true, cfie::test_wonder_mail = 2;
        if (const int p = cfie::wonder_mail_prompts.load(std::memory_order_relaxed); p != ach_wm_prompts_) {
            ach_wm_prompts_ = p;
            if (cfie::wonder_mail_choice.load() != 2 && !ach_wm_asking_) {
                ach_wm_asking_ = true;
                std::fprintf(stderr, "achievement: asking before Wonder Mail S (frame %llu)\n", (unsigned long long)frames_);
                ui::push_document(std::make_unique<ui::Modal>(ui::Modal::Props{
                    .title = "Wonder Mail S turns achievements off",
                    .bodyText = "If you use a Wonder Mail S password, this save gets no more achievements, for good. "
                                "The achievements you already have stay. Keep achievements and the game will not take a password.",
                    .actions = {ui::ModalAction{.label = "Keep achievements", .onPressed = [this](ui::Modal& m) {
                                    cfie::wonder_mail_choice = 1, ach_wm_asking_ = false;
                                    std::fprintf(stderr, "achievement: player keeps achievements (no Wonder Mail S)\n");
                                    m.pop();
                                }, .id = "ach-keep"},
                                ui::ModalAction{.label = "Use Wonder Mail S", .onPressed = [this](ui::Modal& m) {
                                    cfie::wonder_mail_choice = 2, ach_wm_asking_ = false;
                                    std::fprintf(stderr, "achievement: player agreed to Wonder Mail S\n");
                                    m.pop();
                                }, .id = "ach-use-wonder-mail"}},
                    .onDismiss = [this](ui::Modal& m) { cfie::wonder_mail_choice = 1, ach_wm_asking_ = false; m.pop(); },
                    .icon = "question-mark",
                }));
            }
        }
        if (const int r = cfie::wonder_mail_refused.load(std::memory_order_relaxed); r != ach_wm_refused_) {
            ach_wm_refused_ = r;
            std::fprintf(stderr, "achievement: wonder mail password refused (achievements kept, frame %llu)\n", (unsigned long long)frames_);
            ui::push_toast({"info", "Password not used", "You chose to keep achievements. To use Wonder Mail S, leave this screen and open it again.",
                            std::chrono::seconds(6)});
        }
        if (const int wm = cfie::wonder_mail_uses.load(std::memory_order_relaxed); wm != ach_wm_seen_) {
            ach_wm_seen_ = wm, ach_wm_pending_ = true;
            std::fprintf(stderr, "achievement: wonder mail used (frame %llu)\n", (unsigned long long)frames_);
            rl::casual("wonder_mail");
        }
        static const bool live_test = std::getenv("EOS_ACH_LIVE") != nullptr;  // (testing: a scenario's script counts as live play)
        if (restore_frame || (!script.empty() && !live_test)) achievements_casual("replay");  // (a dump, a recording or a test script plays)
        if (runtime_->overlay_loaded(0) && runtime_->overlay_loaded(1)) {  // (the title menu: whatever is loaded next is a save)
            if (!ach_at_title_) tracker.update({}, 0);
            ach_at_title_ = true;
            return;
        }
        const eos::ach::State st = read_achievement_state(dungeon);
        if (!st.valid) return;
        if (ach_at_title_) {
            ach_at_title_ = false;
            ach_sent_.clear();
            rl::save_loaded(frames_);
            std::fprintf(stderr, "achievement: save loaded (frame %llu, save %s)\n", (unsigned long long)frames_, st.save_id.c_str());
            if (tracker.save_blocked(st.save_id) && !ach_wm_pending_) {
                std::fprintf(stderr, "achievement: off for this save (wonder mail used before)\n");
                ui::push_toast({"info", "Achievements are off for this save", "Wonder Mail S was used with it.", std::chrono::seconds(4)});
            }
        }
        if (ach_wm_pending_) {
            ach_wm_pending_ = false;
            tracker.block_save(st.save_id);
            std::fprintf(stderr, "achievement: off for this save (wonder mail, save %s, frame %llu)\n", st.save_id.c_str(), (unsigned long long)frames_);
            ui::push_toast({"info", "Achievements are off for this save", "Wonder Mail S was used. Achievements you already have stay.",
                            std::chrono::seconds(5)});
        }
        if (std::getenv("EOS_ACH_TRACE")) {
            std::string c;
            for (int id = 0; id < 256; ++id) if (st.conquest[size_t(id) / 8] >> (id % 8) & 1) c += " " + std::to_string(id);
            std::fprintf(stderr, "achievement state f=%llu rank %d (%u pts, gm %d) episodes %02x log @%08x", (unsigned long long)frames_,
                         eos::ach::rank_of(st), st.rank_points, int(st.guildmaster_open), st.episodes, runtime_->peek32(0x020B0894));
            for (const uint32_t v : st.log) std::fprintf(stderr, " %u", v);
            std::fprintf(stderr, " bag @%08x", runtime_->peek32(0x020AFF70));
            std::fprintf(stderr, " feats %08x %08x %08x %08x items %d moves %d money %u bank %u same %d", st.feats[0], st.feats[1],
                         st.feats[2], st.feats[3], st.item_kinds, st.moves_flagged, st.money, st.bank, int(st.same_names));
            std::fprintf(stderr, " cleared:%s rank table", c.c_str());
            for (const uint32_t v : st.rank_thresholds) std::fprintf(stderr, " %u", v);
            std::fprintf(stderr, "\n");
        }
        const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        if (ach_paused_) return;
        const auto unlocked = tracker.update(st, now);
        for (const eos::ach::Def* d : unlocked)
            std::fprintf(stderr, "achievement: unlocked %s (frame %llu)\n", d->key.c_str(), (unsigned long long)frames_);
        if (!unlocked.empty() && settings.achievement_toasts && !rl::quiet()) {  // (several at once, e.g. an older save: one toast)
            std::string names;
            for (const eos::ach::Def* d : unlocked) names += (names.empty() ? "" : "\n") + d->title;
            ui::push_toast(unlocked.size() == 1
                               ? ui::Toast{"achievement", "Achievement unlocked", unlocked[0]->title + "\n" + unlocked[0]->description, std::chrono::seconds(5)}
                               : ui::Toast{"achievement", std::to_string(unlocked.size()) + " achievements unlocked", names, std::chrono::seconds(6)});
        }
        if (tracker.dirty()) tracker.save();
        if (rl::connected()) {
            for (const std::string& key : tracker.holding())  // (the launcher keeps its own unlocks: every held rule, once a session)
                if (ach_sent_.insert(key).second) {
                    rl::event(key, frames_);
                    std::fprintf(stderr, "achievement: sent %s to RecompLauncher (frame %llu)\n", key.c_str(), (unsigned long long)frames_);
                }
            const int chapter = runtime_->peek8(0x022AB9EC + 0xBC);
            rl::presence((chapter <= 1 ? std::string("Prologue") : "Chapter " + std::to_string(chapter - 1)) +
                         (dungeon ? ", exploring a dungeon" : ""));
        }
    }
    bool ach_loaded_ = false, ach_at_title_ = false, ach_paused_ = false, ach_wm_pending_ = false, ach_wm_tested_ = false;
    int ach_wm_seen_ = 0, ach_wm_prompts_ = 0, ach_wm_refused_ = 0;
    bool ach_wm_asking_ = false, ach_wm_prompt_tested_ = false, ach_pause_agreed_ = false;
    // A release build pauses achievements after cheats and debug jumps (achievements_casual): before the first of those the
    // player is asked. Runs `go` at once when nothing would be paused (a development build, already paused or agreed).
    void confirm_achievement_pause(const std::string& what, std::function<void()> go) {
        if (dev_build() || ach_paused_ || ach_pause_agreed_) { go(); return; }
        std::fprintf(stderr, "achievement: asking before %s (frame %llu)\n", what.c_str(), (unsigned long long)frames_);
        ui::push_document(std::make_unique<ui::Modal>(ui::Modal::Props{
            .title = "Achievements will pause",
            .bodyText = what + " pauses achievements until you start the game again. Achievements you already have stay.",
            .actions = {ui::ModalAction{.label = "Cancel", .onPressed = [](ui::Modal& m) { m.pop(); }, .id = "ach-cancel"},
                        ui::ModalAction{.label = "Continue", .onPressed = [this, go](ui::Modal& m) {
                            ach_pause_agreed_ = true;
                            std::fprintf(stderr, "achievement: player agreed to pause achievements\n");
                            m.pop();
                            go();
                        }, .id = "ach-continue"}},
            .onDismiss = [](ui::Modal& m) { m.pop(); },
            .icon = "question-mark",
        }));
    }
    std::set<std::string> ach_sent_, ach_casual_;  // events sent to RecompLauncher since the save was loaded; casual reasons sent

    // A ground level by name (the game's script_level table; names at 0x020A4CEC) or number (as a map= field of
    // scene_layouts.txt); -1 if there is none. `level` is upper-cased.
    int level_id(std::string level) const {
        constexpr uint32_t kLevelList = 0x020A5BD8, kLevels = 0x2470 / 12;
        for (char& ch : level) ch = char(std::toupper(static_cast<unsigned char>(ch)));
        if (!level.empty() && std::all_of(level.begin(), level.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            const int id = std::atoi(level.c_str());
            return id < int(kLevels) ? id : -1;
        }
        for (uint32_t i = 0; i < kLevels; ++i) {
            const uint32_t name = runtime_->peek32(kLevelList + i * 12 + 8);
            if (name < 0x02000000 || name >= 0x02400000) break;
            std::string n;
            for (uint32_t k = 0; k < 16; ++k) {
                const char ch = char(runtime_->peek8(name + k));
                if (!ch) break;
                n += ch;
            }
            if (n == level) return int(i);
        }
        return -1;
    }
    bool queue_acting(const std::string& spec) {
        constexpr uint32_t kGroundStatePtrs = 0x02325834;
        if (!ground_) return false;
        const uint32_t gs = runtime_->peek32(kGroundStatePtrs);
        if (gs < 0x02000000 || gs >= 0x02400000) return false;
        if (spec.rfind("story:", 0) == 0) return queue_story(spec.substr(6), gs);  // (before the id lookup below)
        if (spec.rfind("common/", 0) == 0) {  // common/NAME or common/ID: ExecuteCommon (type 2, +0x110 the routine id)
            // Replaces Continue's EVENT_DIVIDE (60), which picks the story routine in real play: started from free walking
            // a story routine runs its scenes on a black screen (MASTER_BRIGHT stays 0x8010).
            if (runtime_->peek32(gs + 0x10C) != 2 || runtime_->peek16(gs + 0x110) != 60) return false;
            const std::string want = spec.substr(7);
            const int id = common_routine_id(want);
            if (id < 0) {
                std::fprintf(stderr, "--acting-at-frame: unknown common routine: %s\n", spec.c_str());
                return true;
            }
            runtime_->poke8(gs + 0x110, uint32_t(id) & 0xFF);
            runtime_->poke8(gs + 0x111, uint32_t(id) >> 8);
            runtime_->poke8(gs + 0x11D, 0);
            runtime_->poke8(gs + 0x10C, 2);
            std::fprintf(stderr, "acting: frame %llu common routine %s (%d)\n", (unsigned long long)frames_, want.c_str(), id);
            return true;
        }
        if (spec.rfind("menu/", 0) == 0) {  // menu/OLD/NEW: every loaded script's message_Menu(OLD) opens menu NEW instead
            int from = -1, to = -1;
            if (std::sscanf(spec.c_str(), "menu/%d/%d", &from, &to) != 2) {
                std::fprintf(stderr, "--acting-at-frame: menu/OLD/NEW expected: %s\n", spec.c_str());
                return true;
            }
            constexpr uint32_t kMessageMenu = 157;  // script opcode; scripts are u16 words: opcode, menu id
            int found = 0;
            for (uint32_t a = 0x02000000; a < 0x02400000 - 4; a += 2)
                if (runtime_->peek16(a) == kMessageMenu && runtime_->peek16(a + 2) == uint32_t(from))
                    runtime_->poke8(a + 2, uint32_t(to) & 0xFF), runtime_->poke8(a + 3, uint32_t(to) >> 8), ++found;
            achievements_casual("debug");
            std::fprintf(stderr, "acting: frame %llu menu %d -> %d in %d places\n", (unsigned long long)frames_, from, to, found);
            return true;
        }
        if (spec.rfind("enter/", 0) == 0) {  // enter/LEVEL: walk into a ground map
            // A town reached by a story jump idles with accepted request 5 and no script: only "nothing pending, no script".
            if (runtime_->peek32(gs + 0x10C) || runtime_->peek32(gs + 0xF0) || runtime_->peek32(gs + 0xEC)) return false;
            const std::string want = spec.substr(6);
            const int id = level_id(want);
            if (id < 0) {
                std::fprintf(stderr, "--acting-at-frame: unknown level: %s\n", spec.c_str());
                return true;
            }
            constexpr uint32_t v = 0x022AB9EC;
            // As a town exit does (unionall GETOUT_NORMAL): set GROUND_ENTER and let EVENT_DIVIDE (common 60) enter it.
            runtime_->poke8(v + 0x30, uint32_t(id) & 0xFF), runtime_->poke8(v + 0x31, uint32_t(id) >> 8);
            runtime_->poke8(gs + 0x110, 60), runtime_->poke8(gs + 0x111, 0);
            runtime_->poke8(gs + 0x11D, 0);
            runtime_->poke8(gs + 0x10C, 2);
            achievements_casual("debug");
            std::fprintf(stderr, "acting: frame %llu enter level %s (%d)\n", (unsigned long long)frames_, want.c_str(), id);
            return true;
        }
        if (!free_walking(gs)) return false;
        const size_t slash = spec.find('/'), arg_at = spec.find('/', slash == std::string::npos ? slash : slash + 1);
        std::string level = spec.substr(0, slash), scene = slash == std::string::npos ? "" : spec.substr(slash + 1, arg_at - slash - 1);
        const int arg = arg_at == std::string::npos ? 0 : std::atoi(spec.c_str() + arg_at + 1);  // (LEVEL/SCENE/N: the opcode's third argument)
        for (char& ch : scene) ch = char(std::toupper(static_cast<unsigned char>(ch)));
        const int id = level_id(level);
        if (id < 0 || scene.empty() || scene.size() > 8) {
            std::fprintf(stderr, "--acting-at-frame: unknown level or bad scene: %s\n", spec.c_str());
            return true;
        }
        // A scene ends with a fade to black and normally the next scene or Enter lifts it: remember where the player was so that
        // end_scene() can send the game back there (Enter request) once the scene is over.
        scene_return_ = {int16_t(runtime_->peek16(0x022AB9EC + 0x34)), int16_t(runtime_->peek16(0x022AB9EC + 0x30)),
                         int16_t(runtime_->peek16(0x022AB9EC + 0x36)), true, false, frames_};
        constexpr uint32_t kNextLevel = 0x023259CA;
        runtime_->poke8(kNextLevel, uint32_t(id) & 0xFF);
        runtime_->poke8(kNextLevel + 1, uint32_t(id) >> 8);
        runtime_->poke8(gs + 0x112, uint32_t(id) & 0xFF);
        runtime_->poke8(gs + 0x113, uint32_t(id) >> 8);
        for (uint32_t k = 0; k < 8; ++k) runtime_->poke8(gs + 0x114 + k, k < scene.size() ? uint8_t(scene[k]) : 0);
        runtime_->poke8(gs + 0x11C, uint32_t(arg) & 0xFF);
        runtime_->poke8(gs + 0x11D, 0);
        runtime_->poke8(gs + 0x10C, 6);
        achievements_casual("debug");
        std::fprintf(stderr, "acting: frame %llu level %s (%d) scene %s\n", (unsigned long long)frames_, level.c_str(), id,
                     scene.c_str());
        return true;
    }
    // Story jump (F1 > Debug > Story, --story-point SPEC, --acting-at-frame F story:SPEC; story_jump.hpp). Sets the script
    // variables EVENT_DIVIDE (the story router Continue starts) reads - SCENARIO_SELECT 0, SCENARIO_MAIN chapter.step,
    // SCENARIO_MAIN_BIT_FLAG[3] (back from a dungeon) and DUNGEON_ENTER, the resume flags [6]/[7] cleared - and, from free
    // walking, requests EVENT_DIVIDE itself (ExecuteCommon 60). In Continue's own EVENT_DIVIDE request only the variables are
    // needed. Waits (false) for either. Story state beyond those variables (team, items, unlocked places) stays as it was.
    bool queue_story(const std::string& spec, uint32_t gs) {
        if (story_table_.points().empty()) {
            std::vector<std::string> errors;
            story_table_.parse(kStoryPoints, &errors);
            for (const auto& e : errors) std::fprintf(stderr, "story points: %s\n", e.c_str());
        }
        const bool continuing = runtime_->peek32(gs + 0x10C) == 2 && runtime_->peek16(gs + 0x110) == 60;
        const bool walking = free_walking(gs);
        if (std::getenv("EOS_STORY_TRACE") && frames_ % 300 == 0)
            std::fprintf(stderr, "story wait f=%llu 10C=%u F0=%u F4=%u 110=%u EC=%u\n", (unsigned long long)frames_, runtime_->peek32(gs + 0x10C),
                         runtime_->peek32(gs + 0xF0), runtime_->peek32(gs + 0xF4), runtime_->peek16(gs + 0x110), runtime_->peek32(gs + 0xEC));
        if (!continuing && !walking) return false;
        const eos::story::Point* p = story_table_.find(spec);
        if (!p) {
            std::fprintf(stderr, "story jump: no such story point: %s\n", spec.c_str());
            return true;
        }
        if (p->kind == eos::story::Kind::Scene) return queue_acting(p->level + "/" + p->routine);  // (waits for free walking; returns itself to the map after)
        int routine = -1;  // Routine rows: the common routine requested directly (not EVENT_DIVIDE)
        if (p->kind == eos::story::Kind::Routine && (routine = common_routine_id(p->routine)) < 0) {
            std::fprintf(stderr, "story jump: the game has no routine %s\n", p->routine.c_str());
            return true;
        }
        constexpr uint32_t v = 0x022AB9EC;  // EU SCRIPT_VARS_VALUES
        runtime_->poke8(v + 0xBA, 0), runtime_->poke8(v + 0xBB, 0);
        runtime_->poke8(v + 0xBC, uint32_t(p->chapter)), runtime_->poke8(v + 0xBD, uint32_t(p->step));
        uint32_t flags = runtime_->peek8(v + 0x11C) & ~0xC8u;  // bits 3, 6, 7
        if (p->kind == eos::story::Kind::Back) {
            flags |= 8;
            if (p->dungeon >= 0) runtime_->poke8(v + 0x62, uint32_t(p->dungeon)), runtime_->poke8(v + 0x63, 0);
        }
        runtime_->poke8(v + 0x11C, flags);
        if (walking || routine >= 0) {
            const uint32_t id = routine >= 0 ? uint32_t(routine) : 60;  // 60 = EVENT_DIVIDE
            runtime_->poke8(gs + 0x110, id & 0xFF), runtime_->poke8(gs + 0x111, id >> 8);
            runtime_->poke8(gs + 0x11D, 0);
            runtime_->poke8(gs + 0x10C, 2);
        }
        achievements_casual("debug");
        std::fprintf(stderr, "story jump: frame %llu %s (%s)\n", (unsigned long long)frames_,
                     eos::story::Table::label(*p).c_str(), continuing ? "at Continue" : "from free walking");
        return true;
    }
    // After a single scene (--acting-at-frame LEVEL/SCENE, Debug > Story > scene): back to the map the player was on.
    struct SceneReturn {
        int16_t map = 0, enter = 0, place = 0;
        bool armed = false, seen_running = false;
        uint64_t since = 0;
    } scene_return_;
    void end_scene() {
        if (!scene_return_.armed || !ground_ || frames_ < scene_return_.since + 20) return;
        const uint32_t gs = runtime_->peek32(0x02325834);
        if (std::getenv("EOS_SCENE_TRACE") && frames_ % 100 == 0 && gs >= 0x02000000 && gs < 0x02400000)
            std::fprintf(stderr, "scene state f=%llu 10C=%u F0=%u F4=%u 110=%u 112=%u bright=%04x\n", (unsigned long long)frames_,
                         runtime_->peek32(gs + 0x10C), runtime_->peek32(gs + 0xF0), runtime_->peek32(gs + 0xF4), runtime_->peek16(gs + 0x110),
                         runtime_->peek16(gs + 0x112), runtime_->peek16(0x0400006C));
        if (gs < 0x02000000 || gs >= 0x02400000) return;
        // gs+0xEC is 1 while the scene's script runs (found by diffing the state during and after a scene) and the accepted
        // request (+0xF4) stays 6 after it ended: nothing then continues the story, so the player would be left on black.
        if (runtime_->peek32(gs + 0xEC)) { scene_return_.seen_running = true; return; }
        if (!scene_return_.seen_running || runtime_->peek32(gs + 0x10C) || runtime_->peek32(gs + 0xF4) != 6) return;
        constexpr uint32_t v = 0x022AB9EC;
        runtime_->poke8(v + 0x34, uint32_t(scene_return_.map) & 0xFF), runtime_->poke8(v + 0x35, uint32_t(scene_return_.map) >> 8 & 0xFF);
        runtime_->poke8(v + 0x30, uint32_t(scene_return_.enter) & 0xFF), runtime_->poke8(v + 0x31, uint32_t(scene_return_.enter) >> 8 & 0xFF);
        runtime_->poke8(v + 0x36, uint32_t(scene_return_.place) & 0xFF), runtime_->poke8(v + 0x37, uint32_t(scene_return_.place) >> 8 & 0xFF);
        runtime_->poke8(gs + 0x110, 0xFF), runtime_->poke8(gs + 0x111, 0xFF);  // Enter(-1)
        runtime_->poke8(gs + 0x112, uint32_t(scene_return_.map) & 0xFF), runtime_->poke8(gs + 0x113, uint32_t(scene_return_.map) >> 8 & 0xFF);
        runtime_->poke8(gs + 0x10C, 3);
        scene_return_.armed = false;
        std::fprintf(stderr, "scene over: frame %llu back to map %d\n", (unsigned long long)frames_, int(scene_return_.map));
    }
    eos::story::Table story_table_;
    bool auto_continue_ = false;  // --auto-continue (Debug > Save spots): A every 40 frames until ground or dungeon mode
    std::multimap<uint64_t, std::pair<uint32_t, uint32_t>> poke_at;  // debugging: --poke-at-frame: guest byte writes
    std::multimap<uint64_t, std::string> set_at;           // debugging: --set-at-frame: "key=value" settings
    std::multimap<uint64_t, std::string> acting_at;        // debugging: --acting-at-frame: "LEVEL/SCENE" story scenes to start
    std::vector<std::string> acting_pending_;              // (waiting for ground mode to take a request)
    std::string acting_waiting_;                           // the request last logged as waiting for ground mode
    input::MenuChordFilter menu_chord_;                    // R + Start on the gamepad: the interface's, not the game's
    bool chart_shown_ = false;                             // a Controls chart is on a shown screen (logged on change)
    std::multimap<uint64_t, std::pair<int, int>> resize_at;  // debugging: --resize-at-frame: window sizes
    bool title_seen_ = false;  // the title menu has been up: the intro movie is over
    bool ground_ = false;  // overlay 11 (ground mode) is loaded
    eos::LevelTable levels;  // loaded from the ROM before the game starts
    eos::world::Shadow world_shadow_;
    eos::PortraitTable portraits;  // likewise (FONT/kaomado.kao)
    eos::item_info::Strings item_text;  // the game's messages (MESSAGE/text_?.str) for the item details panel
    std::set<eos::PortraitKey> portraits_sent_;  // resolved portrait assets already sent to the UI
    ui::game_ui::PortraitView last_portrait_;     // the portrait shown last frame and its window (kept through a loading/closing frame)
    eos::native_ui::Key last_portrait_window_{};
    eos::TeamMember team_[4];
    int team_count_ = 0;
    bool map_shown_ = false;       // the game's dungeon map has something to show (eos::read_minimap)
    std::vector<overlay::Box> native_ui_bounds_; // current native windows in window pixels (N3 placement)
    uint32_t native_slots_ = 0;                  // window list slots drawn natively this frame (bit = slot)
    overlay::Box hud_map_box_;                   // the map with its floor tab last frame (window pixels; w 0 = none shown)
    float hud_column_ = 0;                       // the HUD's left column, from the window's left edge (last frame)
    overlay::Box tracker_box_;                   // the dungeon menu's mission tracker (x, y, w, max h; w 0 = not shown)
    overlay::Box last_tracker_box_;              // where it was while the menu was last open
    overlay::Box hud_cards_box_;                 // the team cards' box last frame (window pixels; w 0 = none shown)
    bool menu_columns_ = false; // last frame's native windows were spread in columns (menu_layout.hpp)
    std::set<const TouchAction*> touch_hinted_; // touch actions whose hint was shown (touch_action)
    eos::FloorExtent floor_extent_;  // the floor's rooms and corridors (tiles), what the map shows
    bool floor_extent_known_ = false;
    int extent_floor_ = 0;           // the floor the extent was read on
    uint32_t hud_calls_seen_ = 0;  // cfie::hud_calls at the last team_update
    uint32_t icon_calls_seen_ = 0;  // cfie::leader_icon_calls at the last team_update
    float stylus_x_ = 128, stylus_y_ = 96;  // the gamepad stylus (DS pixels on the bottom screen)
    int stylus_idle_ = 0;
    bool stylus_on_ = false;
    bool log_touch = false;  // debugging: --log-touch: print the stylus position the game gets
    bool audio_stats = false;  // debugging: --audio-stats: log the emulated audio's level once a second
    double audio_sum_ = 0;
    size_t audio_n_ = 0;
    int audio_peak_ = 0;
    bool allow_flip_model = true;    // Windows: present through DXGI when possible
    double virtual_display_hz = 144; // testing: with --unpaced, the refresh rate display-rate 3D assumes
    bool perf = false;               // --perf: log hitches in frame pacing
};

// The per-user data folder SDL_GetPrefPath("SkyPC", "ExplorersOfSky") gives, worked out without making it.
std::filesystem::path usual_data_dir() {
#ifdef _WIN32
    if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata)
        return std::filesystem::path(appdata) / "SkyPC" / "ExplorersOfSky";
#else
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) return std::filesystem::path(xdg) / "SkyPC" / "ExplorersOfSky";
    if (const char* home = std::getenv("HOME"); home && *home)
        return std::filesystem::path(home) / ".local" / "share" / "SkyPC" / "ExplorersOfSky";
#endif
    return {};
}

// RecompLauncher's data folder ({data}, RECOMPLAUNCHER_DATA) starts empty: the first time, the saves and settings of the
// folder SkyPC used before (portable or per-user) are copied in, so a player updating through the launcher keeps them.
// Copied, not moved: SkyPC started outside the launcher still finds its own. The game itself is not copied: the launcher
// runs the setup step again after every update, which builds it here.
void adopt_earlier_data(const std::filesystem::path& data_dir, const std::filesystem::path& portable_base) {
    std::error_code ec;
    if (std::filesystem::exists(data_dir / "saves", ec)) return;
    std::filesystem::path old;
    if (!portable_base.empty() && std::filesystem::exists(portable_base / "portable.txt", ec)) old = portable_base / "data";
    else old = usual_data_dir();
    if (old.empty() || std::filesystem::equivalent(old, data_dir, ec)) return;
    if (std::filesystem::is_directory(old / "saves", ec)) {
        std::filesystem::copy(old / "saves", data_dir / "saves", std::filesystem::copy_options::recursive, ec);
        std::fprintf(stderr, "saves copied from %s%s\n", (old / "saves").string().c_str(), ec ? (": " + ec.message()).c_str() : "");
    }
    if (std::filesystem::exists(old / "settings.ini", ec) && !std::filesystem::exists(data_dir / "settings.ini", ec))
        std::filesystem::copy_file(old / "settings.ini", data_dir / "settings.ini", ec);
}

// Reads the ROM and loads the recompiled game for it. False, with `error` set, if either cannot be used.
// Each release keeps its own save (cfie.sav, cfip.sav), so playing one never replaces the other's: `save_path` is changed
// to the release's, unless it was chosen with --save-file (`per_release_save` is false).
bool load_game(const std::filesystem::path& rom_path, const std::filesystem::path& module_path,
               std::filesystem::path& save_path, bool per_release_save, ntr::RuntimeOptions& options,
               std::vector<uint8_t>& rom, GameModule& module, std::string& error) {
    rom = read_file(rom_path);
    if (rom.empty()) {
        error = "cannot read " + rom_path.string();
        return false;
    }
    const ntr::Sha1Digest digest = ntr::sha1(rom);
    const ntr::KnownRom* known = ntr::find_known_rom(digest);
    if (!known || !known->supported) {
        error = rom_path.string() + " is not a supported dump (need the USA release, sha1 1df23d5a..., or the European, 18f7004f...)";
        return false;
    }
    if (!cfie::select_release(known->game_code)) {
        error = std::string("no hooks for the release ") + known->game_code;
        return false;
    }
    netapp::set_rom(known->game_code, ntr::to_hex(digest));  // (what the party finder says is being played)
    if (per_release_save && !save_path.empty()) {
        std::string stem = known->game_code;
        for (char& c : stem) c = char(std::tolower(static_cast<unsigned char>(c)));
        save_path.replace_filename(stem + ".sav");
    }
    if (!save_path.empty() && std::filesystem::exists(save_path)) options.save_data = read_file(save_path);
    const auto wifi_path = std::filesystem::path(save_path).replace_extension(".wfc");
    if (!save_path.empty() && std::filesystem::exists(wifi_path)) options.wifi_settings = read_file(wifi_path);
    return module.load(module_path, error);
}

// The DS firmware's number for a language (0 Japanese, 1 English, 2 French, 3 German, 4 Italian, 5 Spanish).
uint8_t firmware_language(GameLanguage l) {
    switch (l) {
        case GameLanguage::French: return 2;
        case GameLanguage::German: return 3;
        case GameLanguage::Spanish: return 5;
        default: return 1;
    }
}

bool parse_renderer(const std::string& s, ntr::Renderer& r) {
    if (s == "software" || s == "soft") r = ntr::Renderer::Software;
    else if (s == "opengl" || s == "gl") r = ntr::Renderer::OpenGL;
    else if (s == "compute") r = kComputeRenderer ? ntr::Renderer::Compute : ntr::Renderer::OpenGL;  // (switched off)
    else return false;
    return true;
}

bool parse_layout(const std::string& s, video::Layout& l) {
    if (s == "single") l = video::Layout::Single;
    else if (s == "main-side") l = video::Layout::MainSide;
    else if (s == "stacked") l = video::Layout::Stacked;
    else if (s == "side") l = video::Layout::SideBySide;
    else if (s == "windows") l = video::Layout::Windows;
    else return false;
    return true;
}

bool parse_align(const std::string& s, video::Align& a) {
    if (s == "top") a = video::Align::Top;
    else if (s == "middle") a = video::Align::Middle;
    else if (s == "bottom") a = video::Align::Bottom;
    else return false;
    return true;
}

bool parse_aspect(const std::string& s, Aspect& a) {
    if (s == "4:3") a = Aspect::Original;
    else if (s == "16:9") a = Aspect::W16x9;
    else if (s == "16:10") a = Aspect::W16x10;
    else if (s == "21:9") a = Aspect::W21x9;
    else if (s == "32:9") a = Aspect::W32x9;
    else if (s == "auto") a = Aspect::Auto;
    else return false;
    return true;
}

bool parse_texture_smoothing(const std::string& s, ntr::TextureSmoothing& t) {
    if (s == "off") t = ntr::TextureSmoothing::Off;
    else if (s == "smooth") t = ntr::TextureSmoothing::Smooth;
    else if (s == "sharp") t = ntr::TextureSmoothing::Sharp;
    else return false;
    return true;
}

bool parse_sprite_smoothing(const std::string& s, int& t) {
    if (s == "off") t = 0;
    else if (s == "sharp") t = 1;
    else if (s == "pixel-art") t = 2;
    else return false;
    return true;
}

bool parse_filter(const std::string& s, video::Filter& f) {
    if (s == "nearest") f = video::Filter::Nearest;
    else if (s == "linear") f = video::Filter::Linear;
    else if (s == "sharp") f = video::Filter::Sharp;
    else return false;
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    report::attach_parent_console();
    if (argc >= 2 && std::strcmp(argv[1], "--crash-dialog") == 0) return crash_report::run_dialog();
    // A ROM on the command line is used as it is (testing, development); without one the game set up from the
    // player's ROM is run (src/setup.hpp), after the setup wizard if it is needed.
    const bool explicit_rom = argc >= 2 && argv[1][0] != '-';
    const int first_option = explicit_rom ? 2 : 1;
    std::filesystem::path data_dir, save_path, settings_path;
    bool data_dir_given = false;
    {
        // --data-dir <folder> (testing) keeps everything in that folder; RecompLauncher's RECOMPLAUNCHER_DATA ({data},
        // the same place on every system, so its cloud saves move between Windows and Linux) comes next and wins over
        // portable.txt, which keeps it in a data folder beside the program; otherwise the usual per-user folder.
        const char* base_path = SDL_GetBasePath();
        // (an AppImage runs from a read-only mount: "next to the program" is next to the .AppImage file)
        std::string appimage_dir;
        if (const char* appimage = std::getenv("APPIMAGE")) appimage_dir = std::filesystem::path(appimage).parent_path().string();
        const char* base = appimage_dir.empty() ? base_path : appimage_dir.c_str();
        std::error_code ec;
        std::filesystem::path given;
        for (int i = first_option; i + 1 < argc; i++)
            if (std::strcmp(argv[i], "--data-dir") == 0) given = argv[i + 1];
        data_dir_given = !given.empty();
        if (!given.empty()) {
            data_dir = given;
            std::filesystem::create_directories(data_dir, ec);
        } else if (const char* launcher_data = std::getenv("RECOMPLAUNCHER_DATA"); launcher_data && *launcher_data) {
            data_dir = launcher_data;
            std::filesystem::create_directories(data_dir, ec);
            adopt_earlier_data(data_dir, base ? std::filesystem::path(base) : std::filesystem::path{});
        } else if (base &&std::filesystem::exists(std::filesystem::path(base) / "portable.txt", ec)) {
            data_dir = std::filesystem::path(base) / "data";
            std::filesystem::create_directories(data_dir, ec);
        } else if (char* pref = SDL_GetPrefPath("SkyPC", "ExplorersOfSky")) {
            data_dir = pref;
            SDL_free(pref);
        }
        if (!data_dir.empty()) {
            save_path = data_dir / "saves" / "cfie.sav";
            settings_path = data_dir / "settings.ini";
        }
    }
    // Runs for testing (scripted, unpaced, with their own settings) neither keep a log nor show the crash dialog.
    bool testing = std::getenv("FFCC_NO_CRASH_DIALOG") != nullptr;
    for (int i = first_option; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--no-settings" || a == "--input-script" || a == "--ui-script" || a == "--unpaced" ||
            a == "--exit-after-frames" || a == "--follow-input" || a == "--help" || a == "-h" || a.rfind("--online-fake", 0) == 0)
            testing = true;
    }
    report::set_data_dir(data_dir);
    if (!testing) report::start_log();
    crash_report::install(testing || data_dir.empty() ? std::filesystem::path{} : data_dir / "crashes", !testing);
    if (argc >= 2 && (std::strcmp(argv[1], "--help") == 0 || std::strcmp(argv[1], "-h") == 0)) {
        std::fprintf(stderr,
                     "usage: %s [your Explorers of Sky (Europe) dump.nds] [options]\n"
                     "Without a dump, the game set up from your ROM runs (the start screen asks for the ROM the first time).\n"
                     "Settings are kept in settings.ini (F1 or R+Start opens the menu); these options override them:\n"
                     "screens:\n"
                     "  --layout single|main-side|stacked|side   (default single)\n"
                     "  --side-align top|middle|bottom       main-side: the side screen's position (default bottom)\n"
                     "  --fullscreen                         start in (borderless) fullscreen; F11 toggles\n"
                     "  --window-size <w>x<h>                the window's starting size (testing other resolutions: with\n"
                     "                                       SDL_VIDEO_DRIVER=offscreen it is exactly that, in pixels)\n"
                     "  --swap-screens                       bottom screen as the main/first one\n"
                     "  --no-second-screen                   single layout: hide the picture-in-picture\n"
                     "video:\n"
                     "  --renderer software|opengl           (default opengl; compute is off)\n"
                     "  --scale auto|1..16                   internal resolution for opengl/compute (default auto)\n"
                     "  --filter nearest|linear|sharp        scaling to the window (default linear)\n"
                     "  --better-polygons                    opengl: better quad splitting\n"
                     "  --stable-textures                    keep warping ground textures on the surface (differs from the DS)\n"
                     "  --sprite-smoothing off|sharp|pixel-art  smooth native sprites at high resolution (needs native world = supported)\n"
                     "  --texture-smoothing off|smooth|sharp filter the game's textures (OpenGL renderer; differs from the DS)\n"
                     "  --no-interpolate                     3D at the game's 30 fps (default: interpolated to 60)\n"
                     "  --display-rate                       3D interpolated to the display's refresh rate (vsync)\n"
                     "  --no-display-rate                    3D interpolated to 60 fps\n"
                     "  --aspect 4:3|16:9|16:10|21:9|32:9    a wider picture with more of the world to the sides (opengl)\n"
                     "  --widescreen / --no-widescreen       same as --aspect 16:9 / 4:3\n"
                     "  --set-at-frame <n> <key>=<value>     debugging: change a setting (settings.ini key) at frame n\n"
                     "  --resize-at-frame <n> <w>x<h>        debugging: resize the window at frame n\n"
                     "  --pacing vsync|variable              display-rate 3D: in step with the display, or timed by us for G-Sync / FreeSync\n"
                     "  --rate-cap <fps>                     variable refresh: the frames per second to present (default: the display's rate)\n"
                     "  --hud-edges                          wider than 4:3: the HUD at the edges of the picture\n"
                     "  --hud-scale 50..200                  the HUD's size in percent (opengl)\n"
                     "other:\n"
                     "  --no-skip-logos (also keeps the intro) --trace-calls --trace-threads --trace-files --net-log --perf --fps-probe --gx-probe --gx-check\n"
                     "  --profile-functions <file> --dump-at-frame <n> --dump-ram-at-frame <n> <file> --gx-dump-at-frame <n> --exit-after-frames <n>\n"
                     "  --screenshot-at-frame <n> <file.png>\n"
                     "  --resize-at-frame <n> <w>x<h>         resize the window then (testing a resize while playing)\n"
                     "  --no-flip-model                      Windows: present with a plain OpenGL swap\n"
                     "game:\n"
                     "  --no-fast-loading                    cartridge reads at the card's speed\n"
                     "  --cpu-speed 1|2|4                    the ARM9 at this many times the DS's clock (default 4)\n"
                     "  --analog-movement off|single-player|multiplayer   the stick's direction and speed (default single-player)\n"
                     "  --language english|french|german|spanish   the language the game plays in (German: Europe only)\n"
                     "  --update-check-as <version>          check GitHub for a release newer than this version (even in a test run)\n"
                     "start screen and setup:\n"
                     "  --prelaunch                          show the start screen even with a ROM on the command line\n"
                     "  --first-run                          offer the Welcome presets again\n"
                     "  --setup-rom <file>                   the start screen starts with this ROM\n"
                     "  --setup-only                         set up from --setup-rom without a window, then exit\n"
                     "  --toolchain <dir>                    the compiler to build the game with (default: next to the program)\n"
                     "  --data-dir <folder>                  keep the settings, the save and the game in this folder\n"
                     "testing:\n"
                     "  --input-script <file>                scripted input, screenshots and exit (see src/input_script.hpp)\n"
                     "  --record-input <file>                write the input of every frame as an input script (F12 marks a frame)\n"
                     "  --perf-log <file.csv>                a row per emulated frame and per picture shown: emulation, present, GPU\n"
                     "                                       and interpolation times in ms (see docs/TESTING.md)\n"
                     "  --perf-from-frame <n>                leave the rows before frame n out of --perf-log\n"
                     "  --frame-hash <file>                  per frame: a hash of the emulated memory and of the picture (find where\n"
                     "                                       two runs start to differ)\n"
                     "  --shots <dir> <from> <to> <step>     screenshots of every <step>th frame from <from> to <to>\n"
                     "  --mix-real-input                     a replay also gets the real keyboard, mouse and gamepad\n"
                     "  --ignore-require                     replay a recording made with other emulation settings anyway\n"
                     "  --game-module <file>                 the recompiled game (default: cfie_game next to the program)\n"
                     "  --crash-at-frame <n>               crash (access violation) at frame n, to see the crash dialog\n"
                     "  --abort-at-frame <n>                 abort at frame n, likewise\n"
                     "  --load-bug-state <state.sky>         reconstruct a captured bug checkpoint (read-only save)\n"
                     "  --ds-compare                         debugging: open the DS comparison window at once (F1 > Debug)\n"
                     "  --ds-compare-at-frame <n>            ... at frame n\n"
                     "  --follow-input                       with --load-bug-state: be the DS comparison window (input from stdin)\n"
                     "  --coop-host <udp port>               two-player co-op: wait for a player, who plays this save\n"
                     "  --coop-join <address:port>           join one (same version, ROM and settings)\n"
                     "  --ignore-bug-state-version          debug a report in a modified build; memory check still required\n"
                     "  --verify-bug-state                   exit after verifying the restored memory\n"
                     "  --report-at-frame <n>                make a problem report at frame n, as the menu's Bug dump does\n"
                     "  --ui-script <file>                   drive the start screen and the menu (see src/ui/ui_script.hpp)\n"
                     "  --ui-shots <folder>                  where the script's screenshots go (default: here)\n"
                     "  --online-fake[=upgrade|rejected|guest]  the Online window with made-up data (no server, nothing written)\n"
                     "  --save-file <file>                   use this save file instead of the usual one\n"
                     "  --read-only-save                     never write the save file\n"
                     "  --no-settings                        ignore settings.ini (neither read nor written)\n"
                     "  --no-exe-icon                        do not write the game's icon into skypc.exe (Windows)\n"
                     "  --unpaced                            run as fast as possible\n"
                     "  --full-quality                       unpaced screenshot runs: draw every frame fully (default: only near shots)\n"
                     "  --log-sounds                         log the id of every sound effect the game starts\n"
                     "  --log-movies                         log each cutscene frame the game decodes\n"
                     "  --force-movie <n>                    every cutscene is movie n instead\n"
                     "  --dump-movie-frames <dir>            write the picture of each cutscene frame as raw RGB (software renderer)\n"
                     "  --display-hz <n>                     unpaced display-rate 3D: assume an n Hz display (144)\n",
                     argv[0]);
        return 2;
    }
    std::filesystem::path rom_path = explicit_rom ? std::filesystem::path(argv[1]) : std::filesystem::path();

    // Testing options that decide which files are used come first: the other options override settings.ini.
    bool read_only_save = false, unpaced = false, per_release_save = true;
    for (int i = first_option; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--no-settings") settings_path.clear();
        else if (a == "--save-file" && i + 1 < argc) {
            save_path = argv[i + 1];
            per_release_save = false;
        }
        else if (a == "--read-only-save") read_only_save = true;
        else if (a == "--unpaced") unpaced = true;
        else if (a.rfind("--online-fake", 0) == 0) {
            // testing: the Online window shows a canned snapshot (ui/online_app.hpp); nothing is sent or written
            netapp::set_fake(a == "--online-fake=upgrade"    ? netapp::Fake::Upgrade
                             : a == "--online-fake=rejected" ? netapp::Fake::Rejected
                             : a == "--online-fake=guest"    ? netapp::Fake::Guest
                                                             : netapp::Fake::Full);
            settings_path.clear();
        }
    }
    Settings settings;
    if (!settings_path.empty()) load_settings(settings_path, settings);

    ntr::RuntimeOptions options;
    uint64_t exit_after_frames = 0, crash_at_frame = 0, abort_at_frame = 0, report_at_frame = 0;
    std::multimap<uint64_t, std::string> set_at;
    std::multimap<uint64_t, std::pair<uint32_t, uint32_t>> poke_at;
    std::multimap<uint64_t, std::string> acting_at;
    bool auto_continue = false;  // --auto-continue
    std::multimap<uint64_t, std::pair<int, int>> resize_at;
    bool log_touch = false;
    bool audio_stats = false;
    bool allow_flip_model = true;
    std::filesystem::path game_module_path = GameModule::default_path();
    bool module_given = false, setup_only = false;
    std::filesystem::path setup_rom, toolchain_dir, ui_script_path, ui_shot_dir = ".";
    bool force_prelaunch = false, first_run = false, no_exe_icon = false;
    std::string update_check_as;  // testing: --update-check-as <version>
    double virtual_display_hz = 144;
    std::map<uint64_t, std::string> screenshots;
    std::map<uint64_t, std::pair<int, int>> resizes;
    std::vector<ScriptStep> script;
    input_script::Script script_file;
    bool mix_real_input = false, mix_after_restore = false, ignore_require = false;
    std::filesystem::path perf_log_path, frame_hash_path;
    uint64_t perf_from_frame = 0;
    std::string dump_movie_dir;
    std::filesystem::path record_path, bug_state_path;
    uint64_t restore_frame = 0, restore_hash = 0, behaviour_from = 0, entrances_from = 0, wraps_from = 0, subwindows_from = 0, sheets_from = 0, screens_from = 0, pictures_from = 0, reach_from = 0, exits_from = 0, advanced_from = 0, redraws_from = 0, nativewide_from = 0, edges_from = 0, objects_from = 0, bubbles_from = 0, weather_from = 0, ghosts_from = 0, menus_from = 0, panels_from = 0;
    uint32_t restore_rom = 0;
    bool verify_state_only = false, ignore_bug_state_version = false;
    bool follow_input = false;  // --follow-input
    int coop_port = 0;          // --coop-host
    int coop_players = 0;       // --coop-players (0: the setting)
    std::string coop_address;   // --coop-join
    bool host_coop_from_menu = false;
    bool seamless = false;      // --seamless: with --coop-host/--coop-join
    uint64_t ds_compare_at = 0;
    bool full_quality = false;  // --full-quality
    std::vector<CheckpointSettings> restore_settings;
    std::vector<std::pair<uint64_t, int>> restore_widths;
    for (int i = first_option; i < argc; i++) {
        const std::string a = argv[i];
        const bool has_value = i + 1 < argc;
        if (a == "--load-bug-state" && has_value)
            bug_state_path = argv[++i];
        else if (a == "--follow-input")
            follow_input = true;
        else if (a == "--coop-host" && i + 1 < argc)
            coop_port = std::atoi(argv[++i]);
        else if (a == "--coop-players" && i + 1 < argc)
            coop_players = std::atoi(argv[++i]);
        else if (a == "--coop-join" && i + 1 < argc)
            coop_address = argv[++i];
        else if (a == "--coop-from-menu")  // (the Co-op window's restart)
            host_coop_from_menu = true;
        else if (a == "--seamless")
            seamless = true;
        else if (a == "--ds-compare")
            ds_compare_at = 1;
        else if (a == "--ds-compare-at-frame" && has_value)
            ds_compare_at = std::max<uint64_t>(1, std::strtoull(argv[++i], nullptr, 10));
        else if (a == "--verify-bug-state") verify_state_only = true;
        else if (a == "--ignore-bug-state-version") ignore_bug_state_version = true;
        else if (a == "--trace-calls")
            options.trace_calls = true;
        else if (a == "--trace-threads")
            options.trace_threads = true;
        else if (a == "--no-flip-model")
            allow_flip_model = false;
        else if (a == "--no-skip-logos")
            settings.skip_logos = false, settings.skip_intro = false;  // (the whole boot as on the DS: logos and the intro movie)
        else if (a == "--perf")
            options.perf = true;
        else if (a == "--fps-probe")
            options.fps_probe = true;
        else if (a == "--gx-probe")
            options.gx_probe = true;
        else if (a == "--gx-check")
            options.gx_check = true;
        else if (a == "--gx-dump-at-frame" && has_value)
            options.gx_dump_at_frame = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--trace-files")
            options.trace_files = true;
        else if (a == "--net-log")
            options.net_log = true;
        else if (a == "--no-fast-loading")
            settings.fast_loading = false;
        else if (a == "--cpu-speed" && has_value) {
            const int n = std::atoi(argv[++i]);
            settings.cpu_speed = n >= 4 ? 4 : n >= 2 ? 2 : 1;
        }
        else if (a == "--analog-movement" && has_value) {
            const std::string v = argv[++i];
            if (v == "off") settings.controls.analog_movement = cfie::AnalogMovement::Off;
            else if (v == "single-player") settings.controls.analog_movement = cfie::AnalogMovement::SinglePlayer;
            else if (v == "multiplayer") settings.controls.analog_movement = cfie::AnalogMovement::Multiplayer;
            else {
                std::fprintf(stderr, "--analog-movement: off, single-player or multiplayer\n");
                return 2;
            }
        }
        else if (a == "--language" && has_value) {
            if (!set_setting(settings, "game.language", argv[++i])) {
                std::fprintf(stderr, "--language: english, french, german or spanish\n");
                return 2;
            }
        }
        else if (a == "--profile-functions" && has_value)
            options.profile_path = argv[++i];
        else if (a == "--dump-at-frame" && has_value)
            options.dump_at_frame = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--dump-ram-at-frame" && i + 2 < argc) {
            options.ram_dumps.emplace_back(std::strtoull(argv[i + 1], nullptr, 10), argv[i + 2]);
            i += 2;
        }
        else if (a == "--exit-after-frames" && has_value)
            exit_after_frames = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--crash-at-frame" && has_value)
            crash_at_frame = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--abort-at-frame" && has_value)
            abort_at_frame = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--report-at-frame" && has_value)
            report_at_frame = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--display-hz" && has_value)
            virtual_display_hz = std::clamp(std::atof(argv[++i]), 30.0, 1000.0);
        else if (a == "--renderer" && has_value && parse_renderer(argv[i + 1], settings.renderer))
            ++i;
        else if (a == "--scale" && has_value) {
            const std::string v = argv[++i];
            settings.scale = v == "auto" ? 0 : std::clamp(std::atoi(v.c_str()), 1, 16);
        } else if (a == "--filter" && has_value && parse_filter(argv[i + 1], settings.filter))
            ++i;
        else if (a == "--screenshot-at-frame" && i + 2 < argc) {
            const uint64_t f = std::strtoull(argv[++i], nullptr, 10);
            screenshots[f] = argv[++i];
        } else if (a == "--resize-at-frame" && i + 2 < argc) {
            const uint64_t f = std::strtoull(argv[++i], nullptr, 10);
            int w = 0, h = 0;
            if (std::sscanf(argv[++i], "%dx%d", &w, &h) == 2 && w > 0 && h > 0) resizes[f] = {w, h};
        } else if (a == "--input-script" && has_value) {
            std::string error;
            if (!input_script::load(argv[++i], script_file, error)) {
                std::fprintf(stderr, "%s\n", error.c_str());
                return 2;
            }
            script = script_file.steps;
        } else if (a == "--perf-log" && has_value) {
            perf_log_path = argv[++i];
        } else if (a == "--perf-from-frame" && has_value) {
            perf_from_frame = std::strtoull(argv[++i], nullptr, 10);
        } else if (a == "--frame-hash" && has_value) {
            frame_hash_path = argv[++i];
            options.frame_hash = true;
        } else if (a == "--shots" && i + 4 < argc) {
            // A screenshot of every <step>th frame from <from> to <to>, in a folder: frame_000120.png, ...
            const std::filesystem::path dir = argv[++i];
            const uint64_t from = std::strtoull(argv[++i], nullptr, 10), to = std::strtoull(argv[++i], nullptr, 10);
            const uint64_t step = std::max<uint64_t>(std::strtoull(argv[++i], nullptr, 10), 1);
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            for (uint64_t f = std::max<uint64_t>(from, 1); f <= to; f += step) {
                char name[32];
                std::snprintf(name, sizeof name, "frame_%06llu.png", (unsigned long long)f);
                screenshots[f] = (dir / name).string();
            }
        } else if (a == "--mix-real-input") {
            mix_real_input = true;
        } else if (a == "--ignore-require") {
            ignore_require = true;
        } else if (a == "--record-input" && has_value) {
            record_path = argv[++i];
        } else if (a == "--game-module" && has_value) {
            game_module_path = argv[++i];
            module_given = true;
        } else if (a == "--update-check-as" && has_value) {
            update_check_as = argv[++i];
        } else if (a == "--prelaunch") {
            force_prelaunch = true;
        } else if (a == "--first-run") {
            first_run = true;
        } else if (a == "--no-exe-icon") {
            no_exe_icon = true;
        } else if (a == "--achievement-list" && has_value) {  // writes RecompLauncher's events list for achievements.txt (tools/recomp-achievements.json)
            std::ofstream out(argv[++i], std::ios::binary | std::ios::trunc);
            out << eos::ach::events_list_json(eos::ach::builtin(), "skypc", ">=0.6.5");
            return out ? 0 : 1;
        } else if (a == "--setup-only") {
            setup_only = true;
        } else if (a == "--ui-script" && has_value) {
            ui_script_path = argv[++i];
        } else if (a == "--ui-shots" && has_value) {
            ui_shot_dir = argv[++i];
            std::error_code ignored;
            std::filesystem::create_directories(ui_shot_dir, ignored);
        } else if (a == "--data-dir" && has_value) {
            ++i;  // (read above)
        } else if (a == "--setup-rom" && has_value) {
            setup_rom = argv[++i];
        } else if (a == "--toolchain" && has_value) {
            toolchain_dir = argv[++i];
        } else if (a == "--save-file" && has_value)
            ++i;
        else if (a == "--full-quality")
            full_quality = true;
        else if (a == "--no-settings" || a == "--read-only-save" || a == "--unpaced" || a.rfind("--online-fake", 0) == 0)
            ;
        else if (a == "--log-sounds")
            cfie::log_sounds = true;
        else if (a == "--log-movies")
            cfie::log_movies = true;
        else if (a == "--force-movie" && has_value)
            cfie::force_movie = std::atoi(argv[++i]);
        else if (a == "--dump-movie-frames" && has_value)
            dump_movie_dir = argv[++i];
        else if (a == "--set-at-frame" && i + 2 < argc) {
            const uint64_t f = std::strtoull(argv[++i], nullptr, 10);
            set_at.emplace(f, argv[++i]);
        } else if (a == "--auto-continue") {  // press A by itself from the first menus until the game is in ground mode (Continue)
            auto_continue = true;
        } else if (a == "--story-point" && has_value) {  // <spec>: jump to a story point (story_jump.hpp) as soon as the game allows
            acting_at.emplace(1, std::string("story:") + argv[++i]);
        } else if (a == "--acting-at-frame" && i + 2 < argc) {  // <frame> <LEVEL/SCENE>: start a story scene (testing)
            const uint64_t f = std::strtoull(argv[++i], nullptr, 10);
            acting_at.emplace(f, argv[++i]);
        } else if (a == "--poke-at-frame" && i + 3 < argc) {  // <frame> <hex addr> <value>: write one guest byte
            const uint64_t f = std::strtoull(argv[++i], nullptr, 10);
            const uint32_t addr = uint32_t(std::strtoul(argv[++i], nullptr, 16));
            poke_at.emplace(f, std::make_pair(addr, uint32_t(std::strtoul(argv[++i], nullptr, 0))));
        } else if (a == "--resize-at-frame" && i + 2 < argc) {
            const uint64_t f = std::strtoull(argv[++i], nullptr, 10);
            int w = 0, h = 0;
            if (std::sscanf(argv[++i], "%dx%d", &w, &h) != 2 || w < 1 || h < 1) {
                std::fprintf(stderr, "--resize-at-frame: <w>x<h>\n");
                return 2;
            }
            resize_at.emplace(f, std::make_pair(w, h));
        } else if (a == "--layout" && has_value && parse_layout(argv[i + 1], settings.layout.layout))
            ++i;
        else if (a == "--side-align" && has_value && parse_align(argv[i + 1], settings.layout.side_align))
            ++i;
        else if (a == "--fullscreen")
            settings.fullscreen = true;
        else if (a == "--window-size" && has_value && std::sscanf(argv[i + 1], "%dx%d", &g_window_w, &g_window_h) == 2 &&
                 g_window_w > 0 && g_window_h > 0)
            i++;
        else if (a == "--swap-screens")
            settings.layout.swap = true;
        else if (a == "--audio-stats")
            audio_stats = true;
        else if (a == "--log-touch")
            log_touch = true;
        else if (a == "--no-swap-screens")
            settings.layout.swap = false;
        else if (a == "--no-second-screen")
            settings.layout.second_screen = false;
        else if (a == "--better-polygons")
            settings.better_polygons = true;
        else if (a == "--stable-textures")
            settings.stable_textures = true;
        else if (a == "--texture-smoothing" && has_value && parse_texture_smoothing(argv[i + 1], settings.texture_smoothing))
            ++i;
        else if (a == "--sprite-smoothing" && has_value && parse_sprite_smoothing(argv[i + 1], settings.sprite_smoothing))
            ++i;
        else if (a == "--no-hires-coordinates")
            settings.hires_coordinates = false;
        else if (a == "--interpolate")
            settings.interpolate = true;
        else if (a == "--widescreen")
            settings.aspect = Aspect::W16x9;
        else if (a == "--no-widescreen")
            settings.aspect = Aspect::Original;
        else if (a == "--aspect" && has_value && parse_aspect(argv[i + 1], settings.aspect))
            ++i;
        else if (a == "--hud-edges")
            settings.hud_edges = true;
        else if (a == "--hud-scale" && i + 1 < argc)
            settings.hud_scale = std::clamp(std::atoi(argv[++i]), 50, 200);
        else if (a == "--no-interpolate")
            settings.interpolate = false;
        else if (a == "--display-rate")
            settings.interpolate = settings.display_rate = true;
        else if (a == "--pacing" && has_value && (std::string(argv[i + 1]) == "vsync" || std::string(argv[i + 1]) == "variable"))
            settings.pacing = std::string(argv[++i]) == "variable" ? Pacing::Variable : Pacing::Vsync;
        else if (a == "--rate-cap" && has_value)
            settings.rate_cap = std::max(30, std::atoi(argv[++i]));
        else if (a == "--no-display-rate")
            settings.display_rate = false;
        else
            std::fprintf(stderr, "ignoring unknown or incomplete option %s\n", a.c_str());
    }

    if (!bug_state_path.empty()) {
        std::ifstream in(bug_state_path);
        std::string magic, version;
        std::getline(in, magic);
        std::getline(in, version);
        size_t count = 0;
        if (magic != "SKYPC_REPLAY_STATE_1" || (!ignore_bug_state_version && version != report::version()) ||
            !(in >> restore_rom >> restore_frame >> restore_hash >> count) || !restore_frame || !count || count > 10000) {
            std::fprintf(stderr, "invalid bug checkpoint or incompatible SkyPC build\n");
            return 2;
        }
        if (version != report::version())
            std::fprintf(stderr, "bug state: build differs (%s -> %s); RAM/clock verification still required\n",
                         version.c_str(), report::version().c_str());
        const auto dir = bug_state_path.parent_path();
        std::ifstream timeline(dir / "timeline.txt");
        for (size_t i = 0; i < count; ++i) {
            uint64_t frame;
            int kind;
            Settings value;
            if (!(timeline >> frame >> kind) || kind < 0 || kind > 2 || (i == 0 && frame != 0) ||
                (i && frame < restore_settings.back().frame) || frame > restore_frame ||
                !load_settings(dir / ("settings-" + std::to_string(i) + ".ini"), value)) {
                std::fprintf(stderr, "invalid bug checkpoint settings timeline\n");
                return 2;
            }
            restore_settings.push_back({frame, value, kind});
        }
        std::ifstream widths(dir / "widths.txt");
        uint64_t width_frame;
        int extra;
        while (widths >> width_frame >> extra) {
            if (!width_frame || width_frame > restore_frame || extra < 0 || extra > 256 ||
                (!restore_widths.empty() && width_frame <= restore_widths.back().first)) {
                std::fprintf(stderr, "invalid bug checkpoint width timeline\n");
                return 2;
            }
            restore_widths.emplace_back(width_frame, extra);
        }
        if (restore_widths.empty() || restore_widths.front().first != 1 || !widths.eof()) {
            std::fprintf(stderr, "missing or invalid bug checkpoint width timeline\n");
            return 2;
        }
        settings = restore_settings.front().value;
        restore_settings.erase(restore_settings.begin());
        settings.suppress_preset = true;
        settings_path.clear();
        save_path = dir / "initial.sav";
        if (!std::filesystem::is_regular_file(save_path) || !std::filesystem::is_regular_file(dir / "initial.wfc")) {
            std::fprintf(stderr, "bug checkpoint is missing its boot save or console profile\n");
            return 2;
        }
        per_release_save = false;
        read_only_save = true;
        std::string error;
        if (!input_script::load(dir / "inputs.txt", script_file, error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 2;
        }
        script = script_file.steps;
        mix_after_restore = mix_real_input;
        mix_real_input = false;
        {   // (testing a restored scene: settings given for frames before the checkpoint apply as soon as it is restored)
            std::multimap<uint64_t, std::string> restored;
            for (auto& [f, value] : set_at) restored.emplace(std::max<uint64_t>(f, restore_frame + 1), value);
            set_at.swap(restored);
        }
        poke_at.erase(poke_at.begin(), poke_at.upper_bound(restore_frame));  // (testing pokes after the checkpoint stay)
        acting_at.clear();
        behaviour_from = entrances_from = wraps_from = subwindows_from = sheets_from = screens_from = pictures_from = reach_from = exits_from = advanced_from = redraws_from = nativewide_from = edges_from = objects_from = bubbles_from = weather_from = ghosts_from = menus_from = panels_from = restore_frame;
        if (std::ifstream behaviours(dir / "behaviours.txt"); behaviours) {
            std::string key;
            bool ok = behaviours >> behaviour_from && behaviour_from <= restore_frame;
            while (ok && behaviours >> key)  // (later behaviours: "<name> <frame>"; a dump without one was recorded before it)
                ok = (key == "entrances" && behaviours >> entrances_from && entrances_from <= restore_frame)
                    || (key == "wraps" && behaviours >> wraps_from && wraps_from <= restore_frame)
                    || (key == "subwindows" && behaviours >> subwindows_from && subwindows_from <= restore_frame)
                    || (key == "sheets" && behaviours >> sheets_from && sheets_from <= restore_frame)
                    || (key == "screens" && behaviours >> screens_from && screens_from <= restore_frame)
                    || (key == "pictures" && behaviours >> pictures_from && pictures_from <= restore_frame)
                    || (key == "reach" && behaviours >> reach_from && reach_from <= restore_frame)
                    || (key == "exits" && behaviours >> exits_from && exits_from <= restore_frame)
                    || (key == "advanced" && behaviours >> advanced_from && advanced_from <= restore_frame)
                    || (key == "redraws" && behaviours >> redraws_from && redraws_from <= restore_frame)
                    || (key == "nativewide" && behaviours >> nativewide_from && nativewide_from <= restore_frame)
                    || (key == "edges" && behaviours >> edges_from && edges_from <= restore_frame)
                    || (key == "objects" && behaviours >> objects_from && objects_from <= restore_frame)
                    || (key == "bubbles" && behaviours >> bubbles_from && bubbles_from <= restore_frame)
                    || (key == "weather" && behaviours >> weather_from && weather_from <= restore_frame)
                    || (key == "ghosts" && behaviours >> ghosts_from && ghosts_from <= restore_frame)
                    || (key == "menus" && behaviours >> menus_from && menus_from <= restore_frame)
                    || (key == "panels" && behaviours >> panels_from && panels_from <= restore_frame);
            if (!ok || !behaviours.eof()) {
                std::fprintf(stderr, "invalid bug checkpoint behaviours.txt\n");
                return 2;
            }
        }
        if (const char* from = std::getenv("EOS_REPLAY_NEW")) behaviour_from = std::strtoull(from, nullptr, 10);  // (testing: 1 = from boot, N = after frame N)
        std::fprintf(stderr, "bug state: reconstructing %llu frames (ground behaviours after frame %llu)\n", (unsigned long long)restore_frame,
                     (unsigned long long)behaviour_from);
    } else if (const char* from = std::getenv("EOS_BEHAVIOURS_FROM")) {  // testing: every keyed guest change off until frame N (off-mode gate vs old builds)
        behaviour_from = entrances_from = wraps_from = subwindows_from = sheets_from = screens_from = pictures_from = reach_from = exits_from = advanced_from = redraws_from = nativewide_from = edges_from = objects_from = bubbles_from = weather_from = ghosts_from = menus_from = panels_from =
            std::strtoull(from, nullptr, 10);
    }

    if (follow_input) {  // the DS comparison window (ds_compare.hpp): the session's checkpoint, shown as on the DS, muted
        if (bug_state_path.empty()) {
            std::fprintf(stderr, "--follow-input needs --load-bug-state\n");
            return 2;
        }
        follower_view(settings);
        for (CheckpointSettings& c : restore_settings) follower_view(c.value);
        SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");
    }

    // Windows: the game's icon goes into this exe (app_icon.hpp), except in tests (--data-dir) and with --no-exe-icon.
    const bool patch_exe_icon = !data_dir_given && !no_exe_icon && !explicit_rom;
#ifdef _WIN32
    if (patch_exe_icon) app_icon::clean_up_exe();
#endif

    // RecompLauncher's achievement channel (rl_channel.hpp): only when the launcher started us (RL_SESSION), not for setup.
    if (!setup_only && rl::connect("skypc", std::string(FFCC_VERSION).substr(0, std::string(FFCC_VERSION).find('-'))))
        std::fprintf(stderr, "achievement: connected to RecompLauncher\n");

    // Which game runs: the ROM on the command line as it is, or the game set up from the player's ROM -- which the start
    // screen sets up, in the window, when there is none or it is out of date.
    setup::Status status;
    if (!explicit_rom) {
        if (data_dir.empty()) {
            std::fprintf(stderr, "no folder to keep the game in\n");
            return 1;
        }
        status = setup::check(data_dir);
        if (setup_only) {
            // No window: setup from the command line (testing, and RecompLauncher's "prepare" step).
            setup::Request request{data_dir, setup_rom, toolchain_dir};
            setup::Callbacks callbacks;
            // "progress <0..1> <step>" on standard output, one line each: what RecompLauncher's "prepare" step reads.
            callbacks.progress = [](float f, const std::string& step) {
                std::printf("progress %.2f %s\n", f, step.c_str());
                std::fflush(stdout);
            };
            const setup::Result result = setup::run(request, callbacks);
            if (!result.ok) std::fprintf(stderr, "setup failed: %s\n", result.error.c_str());
            return result.ok ? 0 : 1;
        }
    }
    if (!ui_script_path.empty()) {
        std::string error;
        if (!ui::script::load(ui_script_path, error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 2;
        }
        ui::set_file_dialog_enabled(false);  // (the script chooses files itself)
    }
    // A run without settings of its own (testing) does not offer the Welcome presets, unless asked to.
    if (first_run) settings.preset_chosen = settings.greeting_shown = false;
    else if (testing) settings.suppress_preset = true;  // (not saved: the real settings.ini keeps its own answer)

    struct Game {
        SdlHost& host;
        std::filesystem::path& save_path;
        bool per_release_save;
        bool fullscreen;
        ntr::RuntimeOptions& options;
        std::vector<uint8_t> rom;
        GameModule module;
        bool loaded = false;
        bool restoring = false;
        uint32_t expected_rom = 0;
        bool explicit_rom = false, module_given = false;
        std::filesystem::path rom_path, module_path;
        std::filesystem::path startup_rom;
        int rc = 1;
        std::string graphics_error;  // init_graphics failed (no OpenGL 3.3): shown to the player once the thread is done
    };
    SdlHost host;
    Game game{host, save_path, per_release_save, settings.fullscreen, options};
    game.restoring = !bug_state_path.empty();
    game.expected_rom = restore_rom;
    game.explicit_rom = explicit_rom;
    game.module_given = module_given;
    game.rom_path = rom_path;
    game.module_path = game_module_path;
    game.startup_rom = setup_rom;
    if (explicit_rom) {
        // (Before the window: a ROM that cannot be used is reported at once.)
        std::string error;
        if (!load_game(rom_path, game_module_path, save_path, per_release_save, options, game.rom, game.module, error)) {
            std::fprintf(stderr, "%s\n", error.c_str());
            return 1;
        }
        game.loaded = true;
        host.rom_path = rom_path;
    }

    host.restore_frame = restore_frame;
    host.restore_hash = restore_hash;
    host.behaviour_from = behaviour_from;
    host.entrances_from = entrances_from;
    host.wraps_from = wraps_from;
    host.subwindows_from = subwindows_from;
    host.sheets_from = sheets_from;
    host.screens_from = screens_from;
    host.pictures_from = pictures_from;
    host.reach_from = reach_from;
    host.exits_from = exits_from;
    host.advanced_from = advanced_from;
    host.redraws_from = redraws_from;
    host.nativewide_from = nativewide_from;
    host.edges_from = edges_from;
    host.objects_from = objects_from;
    host.bubbles_from = bubbles_from;
    host.weather_from = weather_from;
    host.ghosts_from = ghosts_from;
    host.menus_from = menus_from;
    host.panels_from = panels_from;
    host.restore_settings = std::move(restore_settings);
    host.restore_widths = std::move(restore_widths);
    host.verify_state_only = verify_state_only;
    host.restore_was_unpaced = unpaced || follow_input;  // (the DS window is paced by the input it is sent)
    host.follow_input = follow_input;
    host.compare_at_frame = ds_compare_at;
    if (follow_input) host.follower_.start();
    host.settings = settings;
    host.settings_path = settings_path;
    if (!settings_path.empty()) host.scene_layouts_path = settings_path.parent_path() / "scene_layouts.txt";
    host.exit_after_frames = exit_after_frames;
    host.crash_at_frame = crash_at_frame;
    host.abort_at_frame = abort_at_frame;
    host.report_at_frame = report_at_frame;
    host.screenshots = screenshots;
    host.resizes = resizes;
    host.script = std::move(script);
    host.mix_real_input = mix_real_input;
    host.mix_after_restore = mix_after_restore;
    if (!perf_log_path.empty() && !host.perf_log.open(perf_log_path, perf_from_frame)) {
        std::fprintf(stderr, "cannot write %s\n", perf_log_path.string().c_str());
        return 2;
    }
    if (!frame_hash_path.empty() && !host.hash_log.open(frame_hash_path)) {
        std::fprintf(stderr, "cannot write %s\n", frame_hash_path.string().c_str());
        return 2;
    }
    host.test_logs(!frame_hash_path.empty(), !perf_log_path.empty());
    if (!ignore_require) {
        // A recording is replayed with the settings it was made with, or not at all.
        std::string mismatch;
        if (!input_script::check_require(script_file, emulation_settings(host.settings), mismatch)) {
            std::fprintf(stderr, "the recording was made with other settings: %s (--ignore-require replays it anyway)\n",
                         mismatch.c_str());
            return 2;
        }
    }
    for (const std::string& w : script_file.warnings)
        std::fprintf(stderr, "recording warning: %s\n", w.c_str());
    if (!record_path.empty()) {
        if (!host.recorder.open(record_path)) {
            std::fprintf(stderr, "cannot write %s\n", record_path.string().c_str());
            return 2;
        }
        host.emulation_last_ = emulation_settings(host.settings);
        std::string require = "require";
        for (const auto& [key, value] : host.emulation_last_) require += " " + key + "=" + value;
        host.recorder.comment("rev " + report::version());
        if (!save_path.empty() && std::filesystem::exists(save_path)) {
            const auto save = read_file(save_path);
            host.recorder.comment("save " + save_path.filename().string() + " " + std::to_string(save.size()) +
                                  " bytes, crc32 " + ntr::crc32_hex(ntr::crc32(save)));
        }
        host.recorder.comment(require);
    }
    host.read_only_save = read_only_save;
    host.scripted_ui = !ui_script_path.empty();
    // The online service (ui/online_app.hpp) only in the player's own play: not in a replay or an input-script run, not in
    // a second window of the same game and not when the save is only read.
    host.net_allowed = bug_state_path.empty() && !follow_input && !read_only_save && host.script.empty();
    if (SdlHost::online_test_role()) host.net_allowed = true;  // (testing: the two-game online runs are scripted)
    host.dump_movie_dir = dump_movie_dir;
    host.unpaced = !bug_state_path.empty() || unpaced;
    if (coop_port || !coop_address.empty()) {
        // Co-op netplay (docs/COOP.md step 4): both play the host's save with the same settings; the window opens and
        // waits for the other player before the game is made (SdlHost::connect_coop).
        if (!bug_state_path.empty()) {
            std::fprintf(stderr, "--coop-host / --coop-join do not go with a bug dump\n");
            return 2;
        }
        if (!seamless) {
            host.settings.coop = true;
            if (coop_players) host.settings.coop_players = std::clamp(coop_players, 2, 4);
            host.settings.layout.layout = video::Layout::Single;
            host.settings.online_enabled = false;  // (invasions and bounties would change one side's game only)
            options.same_console = true;
            // (the session forces some settings, and a guest takes the host's: none of it goes into the player's settings file)
            host.settings_path.clear();
        }
        host.coop_seamless = seamless;
        host.coop_port = coop_port, host.coop_address = coop_address;
    }
    {
        // Only unattended runs: unpaced, with screenshots scheduled or a script that ends by itself (--exit-after-frames:
        // a test that only reads the log). Anything that measures or records the whole
        // run's pictures or timing, a paced run, a --ui-script (its sleeps are wall-clock and the interface only advances
        // when drawn) and a bug-dump replay keep full quality, as does --full-quality.
        const bool shots = !screenshots.empty() ||
                           std::any_of(host.script.begin(), host.script.end(), [](const ScriptStep& s) { return !s.shot.empty(); });
        const bool scripted = !host.script.empty() && exit_after_frames;
        // (not with --ui-script: it waits in real time, and the start screen runs no frames)
        host.frame_time_ui = unpaced && (shots || scripted) && ui_script_path.empty();
        host.cheap_between_shots = unpaced && (shots || scripted) && !full_quality && bug_state_path.empty() && !follow_input && !ds_compare_at &&
                                   perf_log_path.empty() && frame_hash_path.empty() && !options.perf && !options.fps_probe &&
                                   dump_movie_dir.empty() && ui_script_path.empty() && record_path.empty() && !report_at_frame &&
                                   !std::getenv("EOS_SCREEN_SURVEY") && !std::getenv("EOS_PRESENTATION_SHOTS");
        if (const char* n = std::getenv("EOS_CHEAP_WARMUP")) host.cheap_warmup = std::strtoull(n, nullptr, 10);
        if (host.cheap_between_shots)
            std::fprintf(stderr, "testing: cheap drawing between screenshots (full %llu frames before each; --full-quality: all of it)\n",
                         (unsigned long long)host.cheap_warmup);
    }
    host.virtual_display_hz = virtual_display_hz;
    host.perf = options.perf;
    host.set_at = set_at;
    host.poke_at = poke_at;
    host.acting_at = acting_at;
    host.auto_continue_ = auto_continue;
    host.resize_at = resize_at;
    host.log_touch = log_touch;
    host.audio_stats = audio_stats;
    host.allow_flip_model = allow_flip_model;
    host.data_dir = data_dir;
    host.data_dir_given = data_dir_given;
    host.toolchain_dir = toolchain_dir;
    host.status = status;
    host.patch_exe_icon = patch_exe_icon;
    host.ui_shot_dir = ui_shot_dir;
    // Started by RecompLauncher (docs/PUBLISHING.md): it has set the game up already (its "prepare" step), shows its own
    // start page, installs updates itself and has Big Picture mode for a controller and a TV.
    const char* launcher_env = std::getenv("RECOMPLAUNCHER");
    const char* launcher_mode = std::getenv("RECOMPLAUNCHER_MODE");
    const bool from_launcher = launcher_env && std::string_view(launcher_env) == "1";
    const bool big_picture = from_launcher && launcher_mode && std::string_view(launcher_mode) == "bigpicture";
    ui::app().from_launcher = from_launcher;
    // The start screen is shown on every launch (Dusklight's prelaunch), unless the settings skip it (or RecompLauncher
    // started us) and a game is ready to run, or a ROM was given on the command line.
    const bool skip_start = host.settings.skip_prelaunch || from_launcher;
    host.coop_from_menu = host_coop_from_menu;
    host.explicit_rom = explicit_rom;
    host.show_prelaunch = force_prelaunch ||
                          (!explicit_rom && !coop_port && coop_address.empty() && !(skip_start && status.state == setup::State::Ready));
    // A newer release on GitHub (Settings -> Interface turns this off); test runs never look, nor does a launcher's copy.
    if (!update_check_as.empty()) update::start(update_check_as);
    else if (!testing && !from_launcher && host.settings.check_updates) update::start(report::version());
    game.fullscreen = host.settings.fullscreen || big_picture;
    host.settings.fullscreen = false;  // the window starts windowed; set_fullscreen below records the state
    if (!host.open_window()) return 1;

    // The game runs on a thread of its own (see SdlHost::open_window); this one keeps the window's events flowing.
    // The stack is made generous: the main thread's is what the game was written against.
    const auto run_game = [](void* p) -> int {
        Game& g = *static_cast<Game*>(p);
        SdlHost& host = g.host;
        if (host.init_graphics(g.save_path)) {
            host.load_icon();
            if (g.fullscreen) host.set_fullscreen(true);
            g.rc = 0;
            bool quit = false;
            // Until a game is loaded: the start screen, where the ROM is chosen and the game built when need be.
            while (!g.loaded && !quit) {
                if (host.status.state == setup::State::Ready) {
                    std::string error;
                    if (load_game(host.status.rom, g.module_given ? g.module_path : host.status.module, g.save_path,
                                  g.per_release_save, g.options, g.rom, g.module, error)) {
                        host.use_save_path(g.save_path);
                        host.rom_path = host.status.rom;
                        g.loaded = true;
                        break;
                    }
                    std::fprintf(stderr, "%s\n", error.c_str());
                    host.show_error("The game could not be started", error);
                }
                if (!host.run_start_screen(g.startup_rom)) quit = true;
                g.startup_rom.clear();
            }
            if (g.loaded && !quit && g.restoring && ntr::crc32(g.rom) != g.expected_rom) {
                std::fprintf(stderr, "bug checkpoint ROM does not match\n");
                quit = true;
                g.rc = 2;
            }
            if (g.loaded && !quit && host.online_test_waits() && !host.run_start_screen({}, true)) quit = true;
            // (by address, or a room ticket from the start screen)
            if (g.loaded && !quit && (host.coop_port || !host.coop_address.empty() || host.has_online_room()) && !host.connect_coop(g.rom, g.options)) {
                quit = true;
                g.rc = 1;
            }
            if (g.loaded && !quit) {
                g.options.video = host.wanted_video();  // the GL context is current: melonDS's GL renderers can start
                g.options.fast_cart = host.settings.fast_loading;
                g.options.cpu_speed = host.settings.cpu_speed;
                g.options.console_name = "SkyPC";  // (other players would see it)
                g.options.language = firmware_language(host.settings.language);
                cfie::fast_saving = host.settings.fast_saving;
                cfie::dungeon_speed = host.settings.dungeon_speed;
                cfie::text_speed = host.settings.text_speed;
                apply_qol(host.settings);

                host.levels.load(g.rom);
                host.portraits.load(g.rom);
                {
                    const GameLanguage l = host.settings.language;
                    host.item_text.load(g.rom, l == GameLanguage::French ? 'f' : l == GameLanguage::German ? 'g' : l == GameLanguage::Spanish ? 's' : 'e');
                }
                host.start_checkpoint(g.rom, g.options);
                auto runtime = ntr::Runtime::create(std::move(g.rom), g.module.code(), host, std::move(g.options));
                host.attach(runtime.get());
                g.rc = runtime->run();
                if (g.restoring && !host.restore_ok) g.rc = 2;
                host.close_online();  // (the goodbyes, while the game is still there)
                host.detach();
                runtime.reset();  // writes the exit reports (interpreter coverage, function profile); frees the GL renderer
                host.coop_over();
            }
            host.shutdown_graphics();
        } else {
            g.graphics_error = SDL_GetError();
        }
        host.finish();
        return 0;
    };
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_ENTRY_FUNCTION_POINTER, reinterpret_cast<void*>(+run_game));
    SDL_SetPointerProperty(props, SDL_PROP_THREAD_CREATE_USERDATA_POINTER, &game);
    SDL_SetNumberProperty(props, SDL_PROP_THREAD_CREATE_STACKSIZE_NUMBER, 16 << 20);
    SDL_SetStringProperty(props, SDL_PROP_THREAD_CREATE_NAME_STRING, "game");
    SDL_Thread* thread = SDL_CreateThreadWithProperties(props);
    SDL_DestroyProperties(props);
    if (!thread) {
        std::fprintf(stderr, "cannot start the game thread: %s\n", SDL_GetError());
        return 1;
    }
    host.pump_until_done();
    SDL_WaitThread(thread, nullptr);
    // (A release build has no console: without this a PC with no OpenGL 3.3 driver closed the window without a word. Not in
    // scripted runs (tests), where nothing would close the box.)
    if (!game.graphics_error.empty() && !ui::script::active())
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "SkyPC cannot start",
            ("The graphics could not be started. SkyPC needs a graphics driver with OpenGL 3.3 or newer; install or update the "
             "driver of your graphics card.\n\n" + game.graphics_error).c_str(), nullptr);
    if (ui::script::timed_out()) return 3;
    return game.rc;
}
