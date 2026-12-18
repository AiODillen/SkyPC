// Adapted from Dusklight (CC0), src/dusk/ui/settings.cpp: the same window, tabs, rows and help panes, with this game's
// settings. A row's value is shown on the left, its choices or its help on the right; a row that does not apply right
// now is disabled, not hidden.
#include "settings_window.hpp"
#include "story_jump.hpp"
namespace {
const char kStoryPoints[] =
#include "story_points.inc"
    ;
// The Debug > Story selection (chapter, scene), shared with Debug > Save spots ("load and go to it").
const eos::story::Table& story_table() {
    static const eos::story::Table table = [] {
        eos::story::Table t;
        t.parse(kStoryPoints);
        return t;
    }();
    return table;
}
const std::vector<int>& story_chapters() {
    static const std::vector<int> chapters = story_table().chapters();
    return chapters;
}
int story_chapter_index = 0, story_entry_index = 0;
std::string story_selected_spec() {
    if (story_chapter_index < 0 || story_chapter_index >= int(story_chapters().size())) return {};
    const auto list = story_table().of_chapter(story_chapters()[story_chapter_index]);
    return story_entry_index >= 0 && story_entry_index < int(list.size()) ? eos::story::Table::spec(*list[story_entry_index]) : std::string();
}
}  // namespace

#include "app.hpp"
#include "bool_button.hpp"
#include "controls_window.hpp"
#include "hud_arrange.hpp"
#include "host.hpp"
#include "modal.hpp"
#include "number_button.hpp"
#include "online_window.hpp"
#include "pane.hpp"
#include "slider.hpp"
#include "rom_setup.hpp"
#include "string_button.hpp"
#include "ui.hpp"

#include "../http.hpp"
#include "../online.hpp"
#include "../report.hpp"
#include "../settings.hpp"
#include "../setup.hpp"
#include "../update_check.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <type_traits>
#include <utility>

namespace fs = std::filesystem;

namespace ui {
namespace {

constexpr int kRateCaps[] = {0, 60, 90, 120, 144, 165, 240};  // the frame rate limits offered (0 = the display's)
constexpr int kScales[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 16};
constexpr int kUiScales[] = {0, 50, 75, 100, 125, 150, 175, 200};

Settings& cfg() {
    return *app().settings;
}

const Settings& defaults() {
    static const Settings instance;
    return instance;
}

// A setting by a function of the settings, so that the same code reads the current and the default value.
#define SETTING(field) [](auto& s) -> auto& { return s.field; }

// Applies the change (the program updates the video, the audio and so on).
void apply_live() {
    apply_scale();
    if (app().settings_changed) {
        app().settings_changed();
    }
}

// Applies the change and saves settings.ini, as Dusklight does for each change.
void commit() {
    apply_live();
    if (app().save_settings) {
        app().save_settings();
    }
}

std::string path_text(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

// Features that are still being proven (alpha): their row carries the warning icon and a note heads their help.
bool is_experimental(const Rml::String& key) {
    static const char* const kRows[] = {"Aspect ratio", "3D frame rate", "Frame pacing", "Frame rate limit",
                                        "Texture smoothing"};
    return std::find(std::begin(kRows), std::end(kRows), key) != std::end(kRows);
}

Rml::String with_note(const Rml::String& key, Rml::String help) {
    if (!is_experimental(key)) {
        return help;
    }
    return "<status-badge class=\"warning\">Experimental: works, but is less tested than the rest.</status-badge><br/>" + help;
}

SelectButton& mark(SelectButton& button, const Rml::String& key) {
    if (is_experimental(key)) {
        button.set_icon("warning");
    }
    return button;
}

template <typename Ref>
SelectButton& bool_row(Pane& leftPane, Pane& rightPane, Rml::String key, Ref ref, Rml::String helpText,
    std::function<bool()> isDisabled = {}) {
    helpText = with_note(key, std::move(helpText));
    auto& button = leftPane.add_child<BoolButton>(BoolButton::Props{
        .key = key,
        .getValue = [ref] { return bool(ref(cfg())); },
        .setValue =
            [ref](bool value) {
                if (value == bool(ref(cfg()))) {
                    return;
                }
                ref(cfg()) = value;
                commit();
            },
        .isDisabled = std::move(isDisabled),
        .isModified = [ref] { return bool(ref(cfg())) != bool(ref(defaults())); },
    });
    leftPane.register_control(button, rightPane, [helpText = std::move(helpText)](Pane& pane) {
        pane.clear();
        pane.add_rml(helpText);
    });
    return mark(button, key);
}

SelectButton& number_row(Pane& leftPane, Pane& rightPane, Rml::String key, std::function<int()> get,
    std::function<void(int)> set, std::function<bool()> isModified, Rml::String helpText, int min, int max,
    int step, Rml::String suffix = "%", std::function<bool()> isDisabled = {}) {
    helpText = with_note(key, std::move(helpText));
    auto getter = get;
    auto setter = [set, min, max](int value) { set(std::clamp(value, min, max)); };
    auto disabledFn = isDisabled;
    auto& button = leftPane.add_child<NumberButton>(NumberButton::Props{
        .key = key,
        .getValue = std::move(get),
        .setValue =
            [setter](int value) {
                setter(value);
                commit();
            },
        .isDisabled = std::move(isDisabled),
        .isModified = std::move(isModified),
        .min = min,
        .max = max,
        .step = step,
        .suffix = suffix,
    });
    leftPane.register_control(button, rightPane,
        [helpText = std::move(helpText), getter, setter, disabledFn, min, max, step, suffix](Pane& pane) {
            pane.clear();
            // A slider as well as the typed value: each value applies as it is dragged, the file is saved on release.
            pane.add_child<Slider>(Slider::Props{
                .min = min,
                .max = max,
                .step = step,
                .suffix = suffix,
                .getValue = getter,
                .setValue =
                    [setter](int value) {
                        setter(value);
                        apply_live();
                    },
                .commit = [] { commit(); },
                .isDisabled = disabledFn,
            });
            pane.add_rml(helpText);
        });
    return mark(button, key);
}

template <typename Ref>
SelectButton& number_row(Pane& leftPane, Pane& rightPane, Rml::String key, Ref ref, Rml::String helpText, int min,
    int max, int step, Rml::String suffix = "%", std::function<bool()> isDisabled = {}) {
    return number_row(
        leftPane, rightPane, std::move(key), [ref] { return int(ref(cfg())); },
        [ref](int value) { ref(cfg()) = value; }, [ref] { return ref(cfg()) != ref(defaults()); },
        std::move(helpText), min, max, step, std::move(suffix), std::move(isDisabled));
}

// A row with a list of choices on the right, the current one marked.
SelectButton& choice_row(Pane& leftPane, Pane& rightPane, Rml::String key, std::vector<Rml::String> labels,
    std::function<int()> get, std::function<void(int)> set, std::function<bool()> isModified, Rml::String helpText,
    std::function<bool()> isDisabled = {}) {
    helpText = with_note(key, std::move(helpText));
    auto& button = leftPane.add_select_button({
        .key = key,
        .getValue =
            [labels, get] {
                const int index = get();
                return index >= 0 && index < int(labels.size()) ? labels[index] : Rml::String{};
            },
        .isDisabled = isDisabled,
        .isModified = std::move(isModified),
    });
    leftPane.register_control(button, rightPane,
        [labels = std::move(labels), get = std::move(get), set = std::move(set), helpText = std::move(helpText)](
            Pane& pane) {
            for (int i = 0; i < int(labels.size()); ++i) {
                pane.add_button({
                                    .text = labels[i],
                                    .isSelected = [get, i] { return get() == i; },
                                })
                    .on_pressed([set, i] {
                        play_sound(kSoundItemChange);
                        set(i);
                        commit();
                    });
            }
            if (!helpText.empty()) {
                pane.add_rml("<br/>" + helpText);
            }
        });
    return mark(button, key);
}

// A choice among the values of an enum (or an int setting): `values` and `labels` line up.
template <typename Ref>
SelectButton& enum_row(Pane& leftPane, Pane& rightPane, Rml::String key, Ref ref, std::vector<int> values,
    std::vector<Rml::String> labels, Rml::String helpText, std::function<bool()> isDisabled = {}) {
    using T = std::remove_cvref_t<decltype(ref(std::declval<Settings&>()))>;
    const auto indexOf = [values](int value) {
        const auto it = std::find(values.begin(), values.end(), value);
        return it == values.end() ? 0 : int(it - values.begin());
    };
    return choice_row(
        leftPane, rightPane, std::move(key), std::move(labels), [ref, indexOf] { return indexOf(int(ref(cfg()))); },
        [ref, values](int index) { ref(cfg()) = static_cast<T>(values[index]); },
        [ref] { return ref(cfg()) != ref(defaults()); }, std::move(helpText), std::move(isDisabled));
}

bool renderer_is(ntr::Renderer renderer) {
    return cfg().renderer == renderer;
}

int frame_rate_of(const Settings& s) {
    return !s.interpolate ? 0 : s.display_rate ? 2 : 1;
}

int rate_cap_index(const Settings& s) {
    int best = 0;
    for (int i = 0; i < int(std::size(kRateCaps)); i++) {
        if (std::abs(kRateCaps[i] - s.rate_cap) < std::abs(kRateCaps[best] - s.rate_cap)) {
            best = i;
        }
    }
    return best;
}

std::string toolchain_text() {
    const auto toolchain = setup::find_toolchain(app().toolchain_dir);
    return toolchain.ok() ? path_text(toolchain.clang.parent_path()) : std::string("Not found");
}

// The software this program is made of (mirrors NOTICE.md).
struct Credit {
    const char* name;
    const char* use;
    const char* licence;
    const char* url;  // empty: no page to open
};
constexpr Credit kCredits[] = {
    {"melonDS", "The Nintendo DS hardware model: graphics, sound, wireless and the CPU fallback.",
     "GPL-3.0 (with blip-buf, dolphin, fatfs, libslirp and teakra)", "https://github.com/melonDS-emu/melonDS"},
    {"SDL3", "Window, input and audio.", "zlib", "https://libsdl.org"},
    {"RmlUi", "The menus.", "MIT", "https://github.com/mikke89/RmlUi"},
    {"FreeType", "Text in the menus.", "FreeType Licence", "https://freetype.org"},
    {"Dusklight", "The start screen and settings windows are adapted from its interface code.", "CC0",
     "https://github.com/TwilitRealm/dusklight"},
    {"LLVM", "Its compiler (clang and lld) builds the game on your PC from your ROM.",
     "Apache-2.0 with LLVM exceptions", "https://llvm.org"},
    {"Jersey 10", "The pixel font of the menus and game windows.", "SIL Open Font Licence 1.1",
     "https://github.com/scfried/soft-type-jersey"},
    {"Cinzel and Alegreya Sans", "Fallback letters in the menus.", "SIL Open Font Licence 1.1", "https://fonts.google.com"},
    {"Material Symbols", "The icons of the menus.", "Apache-2.0", "https://fonts.google.com/icons"},
};

// The online client's line (online.hpp), or what keeps it from starting.
Rml::String online_status() {
    if (!cfg().online_enabled) {
        const std::string s = online::status();
        return s.empty() ? "Off" : s;
    }
    if (!http::allowed(cfg().online_server)) return "Enter a server address (https)";
    const std::string s = online::status();
    return s == "Off" ? "Starts when a game is being played" : s;
}

// Where a release package keeps the licence texts (next to the program, or in the AppImage's share folder).
fs::path licences_dir() {
    const char* base = SDL_GetBasePath();
    if (!base) return {};
    std::error_code ec;
    for (const fs::path& d : {fs::path(base) / "licenses", fs::path(base) / ".." / "share" / "doc" / "skypc" / "licenses"}) {
        if (fs::is_directory(d, ec)) return fs::weakly_canonical(d, ec);
    }
    return {};
}

}  // namespace

SettingsWindow::SettingsWindow(bool prelaunch) : mPrelaunch(prelaunch) {
    if (prelaunch) {
        add_tab("Game files", [this](Rml::Element* content) {
            auto& leftPane = add_child<Pane>(content, Pane::Type::Controlled);
            auto& rightPane = add_child<Pane>(content, Pane::Type::Uncontrolled);

            const auto running = [] { return app().game_running && app().game_running(); };

            leftPane.register_control(
                leftPane
                    .add_select_button({
                        .key = "ROM",
                        .getValue =
                            [] {
                                const auto& status = app().status;
                                return status.have_rom_copy ? Rml::String(path_text(status.rom.filename())) :
                                                              Rml::String("(none)");
                            },
                        .isDisabled = [running] { return running() || rom_setup::busy(); },
                    })
                    .on_pressed([] { rom_setup::select_rom(); }),
                rightPane, [running](Pane& pane) {
                    Rml::String text = "The game is built from your own copy of Explorers of Sky (Europe). It has to "
                                       "be one of these exact dumps:";
                    for (const auto& expected : setup::expected_roms())
                        text += "<br/><br/><b>" + escape(expected.name) + "</b><br/>SHA-1 " + escape(expected.sha1) +
                                "<br/>CRC-32 " + escape(expected.crc32);
                    pane.add_rml(text);
                    if (running()) {
                        pane.add_rml("<br/><br/>The game is running: close the program to choose another ROM.");
                    }
                });
            leftPane.register_control(
                leftPane
                    .add_button(ControlledButton::Props{
                        .text = "Set up again",
                        .isDisabled =
                            [running] { return running() || !app().status.have_rom_copy || rom_setup::busy(); },
                    })
                    .on_pressed([] {
                        play_sound(kSoundItemChange);
                        rom_setup::rebuild(false);
                    }),
                rightPane, [running](Pane& pane) {
                    pane.add_rml("Builds the game again from the copy of your ROM that was kept. Needed when a new "
                                 "version of this program changes what is generated.");
                    if (running()) {
                        pane.add_rml("<br/><br/>The game is running: close the program first.");
                    }
                });
            leftPane.register_control(
                leftPane.add_select_button({
                    .key = "Data folder",
                    .getValue = [] { return Rml::String(path_text(app().data_dir)); },
                }),
                rightPane, [](Pane& pane) {
                    pane.add_text("The data folder is where the settings, saves, logs, reports and the built game are "
                                  "kept.");
                    pane.add_rml("<br/>" + escape(path_text(app().data_dir)));
                    pane.add_button("Open data folder").on_pressed([] {
                        play_sound(kSoundClick);
                        reveal_path(app().data_dir);
                    });
                });
            leftPane.register_control(
                leftPane.add_select_button({
                    .key = "Compiler",
                    .getValue = [] { return Rml::String(toolchain_text()); },
                }),
                rightPane, [](Pane& pane) {
                    pane.add_text("The compiler that builds the game from your ROM. It comes with this program.");
                    pane.add_rml("<br/>" + escape(toolchain_text()));
                });
        });
    }

    add_tab("Video", [this](Rml::Element* content) {
        auto& leftPane = add_child<Pane>(content, Pane::Type::Controlled);
        auto& rightPane = add_child<Pane>(content, Pane::Type::Uncontrolled);

        const auto notOpenGL = [] { return !renderer_is(ntr::Renderer::OpenGL); };

        leftPane.add_section("Display");
        bool_row(leftPane, rightPane, "Fullscreen", SETTING(fullscreen),
            "Borderless fullscreen at your desktop resolution. F11 switches it while playing.");
        {
            static constexpr std::pair<int, int> sizes[] = {
                {640, 360}, {1280, 720}, {1600, 900}, {1920, 1080}, {1920, 1200},
                {2560, 1440}, {2560, 1080}, {3440, 1440}, {3840, 2160}, {5120, 1440},
            };
            std::vector<Rml::String> labels;
            for (const auto& [w, h] : sizes) labels.push_back(std::format("{} x {}", w, h));
            labels.push_back("Custom");
            choice_row(leftPane, rightPane, "Resolution", labels,
                [] {
                    for (int i = 0; i < int(std::size(sizes)); ++i)
                        if (cfg().window_width == sizes[i].first && cfg().window_height == sizes[i].second)
                            return i;
                    return int(std::size(sizes));
                },
                [](int i) {
                    if (i < int(std::size(sizes))) {
                        cfg().window_width = sizes[i].first;
                        cfg().window_height = sizes[i].second;
                    }
                },
                [] { return cfg().window_width != defaults().window_width ||
                            cfg().window_height != defaults().window_height; },
                "Resizes the game window and saves its size for next time. You can also drag the window edges "
                "or enter a custom width and height. Your window manager may limit the size. "
                "Fullscreen uses your desktop resolution instead. "
                "On high-DPI displays these sizes are window coordinates; rendering follows the actual pixel size.",
                [] { return cfg().fullscreen; }).root()->SetId("window-resolution");
        }
        number_row(leftPane, rightPane, "Width", SETTING(window_width),
            "Custom window width. The picture and overlays adapt to the window's shape.",
            400, 16384, 1, "", [] { return cfg().fullscreen; });
        number_row(leftPane, rightPane, "Height", SETTING(window_height),
            "Custom window height. The picture and overlays adapt to the window's shape.",
            300, 16384, 1, "", [] { return cfg().fullscreen; });
        enum_row(
            leftPane, rightPane, "Aspect ratio", SETTING(aspect), {5, 0, 1, 2, 3, 4},
            {"Match the window", "4:3 (original)", "16:9 (widescreen)", "16:10", "21:9 (ultrawide)", "32:9 (super ultrawide)"},
            "A wider picture shows more of the world to the sides. Menus, dialogs and the title stay 4:3. Needs the "
            "OpenGL renderer.",
            notOpenGL);
        bool_row(leftPane, rightPane, "Keep the view inside maps", SETTING(fit_maps),
            "Town and story maps: the camera stops at the map's ends, and a map narrower than the wide picture is shown at "
            "its own width with the blurred bars beside it, so no black shows past the map. Off: the view follows the "
            "player past the ends (black there).",
            notOpenGL);

        leftPane.add_section("Graphics");
        enum_row(
            leftPane, rightPane, "Renderer", SETTING(renderer),
            kComputeRenderer ? std::vector<int>{0, 1, 2} : std::vector<int>{0, 1},
            kComputeRenderer ? std::vector<std::string>{"Software (exact, native)", "OpenGL (upscaled)", "Compute (upscaled, accurate)"}
                             : std::vector<std::string>{"Software (exact, native)", "OpenGL (upscaled)"},
            std::string("Software is the exact, native renderer. OpenGL draws upscaled and supports widescreen.") +
                (kComputeRenderer ? " Compute is upscaled and the most accurate (needs OpenGL 4.3)." : "") +
                (kComputeRenderer && !app().compute_available ? "<br/><br/>Compute is not available here: OpenGL is used instead." : ""));
        {
            std::vector<int> values(std::begin(kScales), std::end(kScales));
            std::vector<Rml::String> labels;
            for (const int v : kScales) {
                labels.push_back(v == 0 ? "Match the window" : std::format("{}x ({} x {})", v, 256 * v, 192 * v));
            }
            enum_row(
                leftPane, rightPane, "Internal resolution", SETTING(scale), values, labels,
                "Rendering detail, separate from the window resolution. Sizes show the original 4:3 picture; "
                "widescreen adds pixels at the sides. Higher settings need a stronger graphics card. "
                "Match the window adjusts automatically when you resize.",
                [] { return renderer_is(ntr::Renderer::Software); });
        }
        choice_row(
            leftPane, rightPane, "3D frame rate",
            {"30 fps (original)", "60 fps (interpolated)", "Display refresh rate (interpolated)"},
            [] { return frame_rate_of(cfg()); },
            [](int i) {
                cfg().interpolate = i != 0;
                cfg().display_rate = i == 2;
            },
            [] { return frame_rate_of(cfg()) != frame_rate_of(defaults()); },
            "The game draws its 3D at 30 fps. Interpolation shows blended images in between, for one frame (16 ms) "
            "of extra latency. The display's refresh rate (120, 144 Hz and up) needs the OpenGL or compute "
            "renderer and syncs frames to the display. F9 switches between the three.");
        enum_row(
            leftPane, rightPane, "Frame pacing", SETTING(pacing), {0, 1}, {"V-sync", "Variable refresh (VRR)"},
            "V-sync shows frames in step with the display. Variable refresh presents each one the moment it is "
            "ready, on a timer of its own, with the lowest delay. It is meant for a display with G-Sync or "
            "FreeSync on (fullscreen shows it best); on any other display it can tear.",
            [] { return frame_rate_of(cfg()) != 2 || renderer_is(ntr::Renderer::Software); });
        {
            std::vector<Rml::String> labels;
            for (const int v : kRateCaps) {
                labels.push_back(v == 0 ? "Just under the display's rate" : std::format("{} fps", v));
            }
            choice_row(
                leftPane, rightPane, "Frame rate limit", labels, [] { return rate_cap_index(cfg()); },
                [](int i) { cfg().rate_cap = kRateCaps[i]; },
                [] { return cfg().rate_cap != defaults().rate_cap; },
                "The most frames per second to present with variable refresh. Just under the display's rate keeps "
                "G-Sync or FreeSync from falling back to V-sync.",
                [] {
                    return frame_rate_of(cfg()) != 2 || renderer_is(ntr::Renderer::Software) ||
                           cfg().pacing != Pacing::Variable;
                });
        }
        enum_row(
            leftPane, rightPane, "Scaling filter", SETTING(filter), {0, 1, 2},
            {"Nearest (pixel edges)", "Linear (smooth)", "Sharp (crisp pixels)"},
            "How the picture is scaled to the window: nearest keeps hard pixel edges, linear is smooth, sharp keeps "
            "crisp pixels without shimmering.");
        bool_row(leftPane, rightPane, "Better polygons", SETTING(better_polygons),
            "Splits quads into triangles in a way that avoids visible seams on some surfaces. OpenGL renderer only.",
            notOpenGL);
        enum_row(
            leftPane, rightPane, "Texture smoothing", SETTING(texture_smoothing), {0, 1, 2},
            {"Off (blocky texels)", "Smooth", "Sharp (crisp texels)"},
            "The game's textures are drawn with nearest sampling, so upscaled they show their texels as blocks (this is "
            "separate from the scaling filter, which only scales the finished picture). Smooth blends neighbouring texels. "
            "Sharp keeps each texel crisp and blends only at the edges between them. Differs from the original console. "
            "OpenGL renderer only.",
            notOpenGL);
        enum_row(
            leftPane, rightPane, "Sprite smoothing", SETTING(sprite_smoothing), {0, 1, 2},
            {"Off (blocky pixels)", "Sharp", "Pixel-art (rounded corners)"},
            "Characters and objects drawn by the native world path are upscaled with nearest sampling, so at high "
            "resolution their pixels show as blocks. Sharp keeps each pixel crisp and blends only at the edges. "
            "Pixel-art also rounds stair-step corners (EPX) without adding colours. Needs Native world = Supported and the "
            "OpenGL renderer. Differs from the original console.",
            notOpenGL);
        if (kComputeRenderer)
            bool_row(leftPane, rightPane, "High-precision vertices", SETTING(hires_coordinates),
                "Keeps vertex positions at full precision instead of snapping them to the DS's pixel grid. Compute "
                "renderer only.",
                [] { return !renderer_is(ntr::Renderer::Compute); });
    });

    add_tab("Input", [this](Rml::Element* content) {
        auto& leftPane = add_child<Pane>(content, Pane::Type::Controlled);
        auto& rightPane = add_child<Pane>(content, Pane::Type::Uncontrolled);

        leftPane.add_section("Inputs");
        leftPane.register_control(
            leftPane.add_group_button({.text = "Configure Inputs"}).on_pressed([this] {
                push(std::make_unique<ControlsWindow>());
            }),
            rightPane, [](Pane& pane) {
                pane.clear();
                pane.add_text("Change the keys and gamepad buttons for the DS buttons and every hotkey.");
            });
        auto& hotkeys = leftPane.add_group_button({.text = "Hotkeys"});
        hotkeys.root()->SetId("open-hotkeys");
        leftPane.register_control(
            hotkeys.on_pressed([this] {
                push(std::make_unique<ControlsWindow>(ControlsWindow::Page::Hotkeys));
            }),
            rightPane, [](Pane& pane) {
                pane.clear();
                const SDL_Scancode key = cfg().controls.key[int(::input::Action::ShowHotkeys)];
                pane.add_text("Every hotkey with its key and what it does." +
                              (key != SDL_SCANCODE_UNKNOWN ? " " + ::input::binding_label(cfg().controls, ::input::Action::ShowHotkeys) +
                                                                 " opens it while you play."
                                                           : std::string()));
            });
        bool_row(leftPane, rightPane, "Left stick moves too", [](auto& s) -> auto& { return s.controls.stick_moves; },
            "The left stick also moves the character and steers the menus, like the D-pad.");
        number_row(
            leftPane, rightPane, "Stick deadzone", [](auto& s) -> auto& { return s.controls.deadzone; },
            "How far the stick has to be pushed before it counts. Raise it if the character drifts when you let go.",
            10, 80, 5, "%", [] { return !cfg().controls.stick_moves; });
    });

    add_tab("Game", [this](Rml::Element* content) {
        auto& leftPane = add_child<Pane>(content, Pane::Type::Controlled);
        auto& rightPane = add_child<Pane>(content, Pane::Type::Uncontrolled);

        leftPane.add_section("Audio");
        number_row(leftPane, rightPane, "Volume", SETTING(volume), "The game's sound volume.", 0, 100, 5);
        bool_row(leftPane, rightPane, "Menu sounds", SETTING(menu_sounds),
            "Plays the game's own sound effects in these menus. They play while the game is running.");

        leftPane.add_section("Game");
        enum_row(
            leftPane, rightPane, "Language", SETTING(language), {0, 1, 2, 3}, {"English", "French", "German", "Spanish"},
            "The language the game plays in. The USA release has English, French and Spanish; the European release "
            "also has German. A language the release lacks plays in English. Takes effect the next time the game "
            "starts.");
        bool_row(leftPane, rightPane, "Skip the company logos", SETTING(skip_logos),
            "Goes straight to the title screen when the game starts. Takes effect the next time the game starts.");
        bool_row(leftPane, rightPane, "Skip the intro", SETTING(skip_intro),
            "Skips the opening movie before the title screen (Start is pressed for you while it plays).");
        bool_row(leftPane, rightPane, "Skip cutscenes already seen", SETTING(skip_seen_scenes),
            "A story scene you have watched to the end before (in any save) runs as fast as possible without sound, its "
            "dialogue advanced for you. It slows down for any menu or question, so you still choose. Start: watch it.");
        choice_row(
            leftPane, rightPane, "CPU speed", {"DS (67 MHz)", "2x", "4x"},
            [] { return cfg().cpu_speed >= 4 ? 2 : cfg().cpu_speed >= 2 ? 1 : 0; },
            [](int i) { cfg().cpu_speed = 1 << i; },
            [] { return cfg().cpu_speed != defaults().cpu_speed; },
            "How fast the DS's main processor runs: the DS's own 67 MHz, or two or four times faster. Faster "
            "removes the hitches in busy scenes.");
        enum_row(leftPane, rightPane, "Speed-up", SETTING(speedup), {2, 3, 4, 8, 0},
            {"2x", "3x", "4x", "8x", "As fast as possible"},
            "How fast the game runs while the \"Speed-up\" key (default Tab) has it on. The sound plays faster too; as fast "
            "as possible has none. The screen is updated at most 60 times a second.");
        enum_row(leftPane, rightPane, "Dungeon speed", SETTING(dungeon_speed), {1, 2, 3, 4}, {"1x (DS)", "2x", "3x", "4x"},
            "Dungeons run faster without speeding up the music: walking, the pause after each message, the battle log, "
            "animations, floor title cards, fades and thrown items take 1/2, 1/3 or 1/4 of the time. The D key (Controls) "
            "switches it while playing.");
        enum_row(leftPane, rightPane, "Text speed", SETTING(text_speed), {1, 2, 3, 4, 5}, {"1x (DS)", "2x", "3x", "4x", "Instant"},
            "How fast talk and message text appears, everywhere in the game. Instant shows each page at once.");
        bool_row(leftPane, rightPane, "Fast saving", SETTING(fast_saving),
            "The game writes its save a little at a time, a few seconds at the DS's pace. Fast saving writes it at "
            "once.");
        leftPane.add_section("Fewer pauses");
        bool_row(leftPane, rightPane, "No dungeon tips", SETTING(no_tips),
            "The tutorial tip boxes shown in dungeons early in the game and for some items the first time are not shown.");
        bool_row(leftPane, rightPane, "Weather does not stop running", SETTING(weather_no_stop),
            "Damage from hail or a sandstorm no longer stops you when you run through a dungeon.");
        bool_row(leftPane, rightPane, "Short camera pauses", SETTING(short_camera_pauses),
            "The pause before the camera moves to another Pokemon (far-off pals, a partner's turn) lasts 12 frames instead of 60.");
        bool_row(leftPane, rightPane, "Fast Chimecho Assembly", SETTING(fast_chimecho),
            "Adding, removing or making a team member leader at Chimecho Assembly goes straight back to the list, "
            "without the extra talk and sound.");
        bool_row(leftPane, rightPane, "Appraise all boxes", SETTING(appraise_all),
            "Xatu's appraisal menu gets an \"Appraise all\" entry: every box in your bag is opened in one go, for 150 Poke each. "
            "Its lines are in English.");
        bool_row(leftPane, rightPane, "Exact move power and accuracy", SETTING(move_stats),
            "A move's description shows the exact power and accuracy after the stars (for example 88%).");
        leftPane.add_section("Gameplay options");
        bool_row(leftPane, rightPane, "Complete team control", SETTING(team_control),
            "In a dungeon, Start on the leader's turn switches to manual mode: you play every team member's turn yourself. "
            "Start again on the leader's turn switches back. Partners that swap places with you lose a turn, items given to "
            "another member cost that member a turn, and camera pauses are short. Sending members home, changing the leader and "
            "tactics are off in manual mode.");
        enum_row(leftPane, rightPane, "Exp. Share", SETTING(exp_share), {0, 25, 50, 100}, {"Off", "25%", "50%", "100%"},
            "When your team gains experience in a dungeon, every other recruited Pokemon gets this share of it too (not in "
            "special episodes or dungeons that reset levels or give no experience). They level up the next time they join a "
            "dungeon; until then their summary shows 0 Exp. to the next level.");
        bool_row(leftPane, rightPane, "Push allies", SETTING(push_allies),
            "Walking into a team member pushes it one tile on (or to the side), so it no longer blocks corridors. Hold B "
            "while walking into it to swap places as before. The message log line is in English.");
        bool_row(leftPane, rightPane, "Two players (co-op)", SETTING(coop),
            "In a dungeon a second player plays your partner with a second gamepad: the leader's turns take player 1's "
            "input, the partner's turns player 2's. Other team members act on their own. Without a second gamepad you play both. "
            "Turns work as in Complete team control (manual mode).");
        bool_row(leftPane, rightPane, "Hide partner while others are in town", SETTING(coop_hide_partner),
            "In co-op and seamless play, your partner is not drawn in town while other players are on the map, so you see "
            "only the players' own Pokemon. It stays in the game (scripts, scenes and following work as before) and shows "
            "again when you are alone, in a scene or in a menu. In a story played together the host's choice counts.");
        bool_row(leftPane, rightPane, "L + A/B/X/Y use moves", SETTING(move_combo),
            "In a dungeon, hold L and press A, B, X or Y to use the leader's move 1, 2, 3 or 4 (as the keys 1-4 do). This replaces the game's own L + A (use the set move) and L + B (message log); L + R still throws.");
        bool_row(leftPane, rightPane, "Partners set off hidden traps", SETTING(partner_traps),
            "Team members other than the leader set off traps nobody has found yet, as enemies do. A partner that falls "
            "through a pitfall is gone for the rest of the dungeon.");
        bool_row(leftPane, rightPane, "Pitfalls drop you a floor", SETTING(pitfall_tweak),
            "In dungeons that go up (towers, mountains), a pitfall sends you back to the floor below instead of on to the next one.");
        bool_row(leftPane, rightPane, "No one-room Monster Houses", SETTING(no_one_room_mh),
            "Floors that are one big room are no longer filled with a Monster House.");
        enum_row(leftPane, rightPane, "Starter", SETTING(starter),
            {0, 1, 4, 7, 25, 37, 133, 152, 155, 158, 258, 280, 283, 286, 328, 422, 425, 428, 438, 489},
            {"From the quiz", "Bulbasaur", "Charmander", "Squirtle", "Pikachu", "Vulpix", "Eevee", "Chikorita", "Cyndaquil",
             "Totodile", "Phanpy", "Treecko", "Torchic", "Mudkip", "Skitty", "Turtwig", "Chimchar", "Piplup", "Shinx", "Riolu"},
            "The Pokemon you become in a new game, instead of the one the personality quiz picks. Any of the starters, "
            "whichever you answer boy or girl. Set it before the quiz.");
        bool_row(leftPane, rightPane, "Partner may share your type", SETTING(same_type_partner),
            "The partner list in the personality quiz also offers Pokemon of your own type.");
    });

    add_tab("Interface", [this](Rml::Element* content) {
        auto& leftPane = add_child<Pane>(content, Pane::Type::Controlled);
        auto& rightPane = add_child<Pane>(content, Pane::Type::Uncontrolled);

        number_row(leftPane, rightPane, "Dungeon HUD size", SETTING(team_size),
            "Size of the dungeon HUD: the team cards (name, level, HP numbers and bars) and the floor above the map. In the automatic place, sizes shrink to fit the left "
            "20% of the window and keep the middle clear; cards placed with Arrange dungeon HUD may grow to 30% of the width.",
            50, 200, 25, "%", [] { return !cfg().team_overlay; }).root()->SetId("native-team-size");
        number_row(leftPane, rightPane, "Minimap size", SETTING(minimap_size),
            "Requested size of the dungeon minimap. Keeps the map's proportions and fits it in the bottom left, "
            "leaving space between the map and team cards.",
            50, 200, 25, "%", [] { return !cfg().team_overlay; }).root()->SetId("native-minimap-size");
        leftPane.register_control(
            leftPane.add_button(ControlledButton::Props{.text = "Arrange dungeon HUD",
                                                        .isDisabled = [] { return !cfg().team_overlay; }})
                .on_pressed([this] {
                    play_sound(kSoundClick);
                    push(std::make_unique<HudArrange>());
                }),
            rightPane, [](Pane& pane) {
                pane.add_rml("Move and resize the dungeon team cards and the map (with the floor) anywhere on the window: drag a "
                             "panel, drag its corner or use the wheel to resize. Keyboard and gamepad: arrows / D-pad move, +/- or "
                             "L/R resize, Tab or A picks the other panel. R puts both back in the left column. Esc or B: done. "
                             "Placed panels stay at the same edges at any window size.");
            })
            .root()->SetId("hud-arrange");

        enum_row(leftPane, rightPane, "Game text", SETTING(game_font), {int(GameFont::Pixel), int(GameFont::Smooth)},
            {"Pixel", "Smooth"},
            "The letters of the game's windows (talk boxes, menus, lists) and the dungeon team cards. Pixel: a pixel font "
            "in the manner of the game. Smooth: a plain, smooth font that reads more easily on large screens.")
            .root()->SetId("game-font");
        enum_row(leftPane, rightPane, "Menu style", SETTING(menu_style),
            {int(MenuStyle::Classic), int(MenuStyle::Soft), int(MenuStyle::Cards), int(MenuStyle::Rim), int(MenuStyle::Glass)},
            {"Classic", "Soft", "Cards", "Double rim", "Glass"},
            "The look of the game's menus, answer boxes and talk box. Classic: square panels with a slanted green bar. "
            "Soft: rounded panels and a green pill. Cards: each choice is a slanted card like the talk box. Double rim: "
            "rounded DS-style windows with a mint and a green rim and an arrow cursor. Glass: frosted, see-through panels.")
            .root()->SetId("menu-style");
        bool_row(leftPane, rightPane, "Item details", SETTING(item_info),
            "Beside the bag and shop lists, a panel shows the highlighted item's full description, its category and prices, "
            "and for a TM the move's type, power, accuracy and PP. Only in wide views where there is room, with the native "
            "game windows.");
        bool_row(leftPane, rightPane, "Achievement pop-ups", SETTING(achievement_toasts),
            "Shows a note at the top of the window when you unlock an achievement. The list is in the menu under "
            "Achievements. Started from RecompLauncher, the launcher shows its own note instead.");
        bool_row(leftPane, rightPane, "Turn indicator (co-op)", SETTING(turn_indicator),
            "In a dungeon with two or more players (co-op or seamless), a note at the top centre of the picture says whose "
            "turn it is: YOUR TURN, or who the game is waiting for, with a chip per player (done, choosing, waiting; each "
            "player has a colour and a number). It also says when everyone may walk freely or the moves are being shown. "
            "Only the picture changes; nothing is sent to the other players.");
        number_row(leftPane, rightPane, "Talk box size", SETTING(talk_size),
            "Size of the talk text beside stacked screens. Over one screen the box stays the size of the game's own, so the text barely grows.",
            100, 150, 10, "%").root()->SetId("talk-size");
        {
            std::vector<int> values(std::begin(kUiScales), std::end(kUiScales));
            std::vector<Rml::String> labels;
            for (const int v : kUiScales) {
                labels.push_back(v == 0 ? "Auto" : std::format("{}%", v));
            }
            enum_row(leftPane, rightPane, "UI scale", SETTING(ui_scale), values, labels,
                "Scales this interface relative to the display's DPI scale. Auto follows the display. Has no effect "
                "on the game's own screens.");
        }
        bool_row(leftPane, rightPane, "Skip the main menu at start", SETTING(skip_prelaunch),
            "Starts the game right away when it is set up, without the main menu. The menu is still available in "
            "the game: press F1 or R+Start.");
        bool_row(leftPane, rightPane, "Controls overlay", SETTING(controls_overlay),
            "Shows the DS buttons at the top right of the window with the key (and gamepad button) for each, lit "
            "while the game gets it, plus the touch position. The \"Show controls overlay\" key (default: the key left "
            "of 1) turns it on and off.");
    });

    add_tab("Online", [this](Rml::Element* content) {
        auto& leftPane = add_child<Pane>(content, Pane::Type::Controlled);
        auto& rightPane = add_child<Pane>(content, Pane::Type::Uncontrolled);
        const Rml::String what = "When on, your team name and the history of your items (which items you got, where, and what "
                                 "happened to them) are sent to the server above. With \"Share my team\", your dungeon team "
                                 "is sent too: the Pok\xc3\xa9mon, their nicknames, levels, stats, moves, IQ skills and held "
                                 "equipment. With \"Let other teams invade\", its numbers without any names are sent to find "
                                 "teams of similar strength, and not kept (\"Bounties\" does the same). No save file or game data is sent.";

        // (the account, friends and games need no running game, so this opens from the start screen's Settings too)
        auto& open = leftPane.add_button("Account, friends and games");
        open.root()->SetId("online-open");
        leftPane.register_control(open.on_pressed([this] {
            play_sound(kSoundClick);
            push(make_online_window());
        }),
            rightPane, [](Pane& pane) {
                pane.clear();
                pane.add_text("Opens your online account, friends and the games you can join or open. Also in the game under F1, Online.");
            });
        bool_row(leftPane, rightPane, "Online features", SETTING(online_enabled),
            "Off by default. While on, the data described on the left is sent after the game saves; switching it off stops "
            "that at once.")
            .root()
            ->SetId("online-enabled");
        auto& server = leftPane.add_child<StringButton>(StringButton::Props{
            .key = "Server address",
            .getValue = [] { return Rml::String(cfg().online_server); },
            .setValue =
                [](Rml::String value) {
                    while (!value.empty() && value.front() == ' ') value.erase(value.begin());
                    while (!value.empty() && value.back() == ' ') value.pop_back();
                    if (value != cfg().online_server && set_setting(cfg(), "online.server", value)) commit();
                },
            .isModified = [] { return !cfg().online_server.empty(); },
            .maxLength = 200,
        });
        server.root()->SetId("online-server");
        leftPane.register_control(server, rightPane, [](Pane& pane) {
            pane.clear();
            pane.add_text("The online service to use, for example https://online.example.org. https is required (plain http "
                          "only for this computer).");
        });
        leftPane.add_text(what);
        const auto off = [] { return !cfg().online_enabled; };
        bool_row(leftPane, rightPane, "Share my team", SETTING(online_share_team),
            "Off by default. Your team is sent when you enter a dungeon, and other players may meet it as invaders or find "
            "it wanted on their job boards. "
            "Switching this off takes it back from the server, at once or as soon as it can be reached with online "
            "features on. Switching online features off alone leaves it there.",
            off)
            .root()
            ->SetId("online-share-team");
        bool_row(leftPane, rightPane, "Let other teams invade", SETTING(online_invasions),
            "Off by default. Another player's team may appear as enemies in a dungeon you have cleared before, at most once "
            "per visit. Beating the whole team pays a reward; their own items cannot be taken. Starts with the next dungeon.",
            off)
            .root()
            ->SetId("online-invasions");
        enum_row(leftPane, rightPane, "Invasions", SETTING(online_invasion_rate), {0, 1, 2}, {"Rare", "Normal", "Often"},
            "How often another team appears: half as often as the server suggests, as often, or twice as often.",
            [] { return !cfg().online_enabled || !cfg().online_invasions; })
            .root()
            ->SetId("online-invasion-rate");
        bool_row(leftPane, rightPane, "Bounties", SETTING(online_bounties),
            "Off by default. Another player's team can turn up as the outlaw of a job on the Outlaw Notice Board, at most "
            "one a day, or take the places in a challenge letter (a team of three or four): every member must be beaten. "
            "Teams are fetched when you enter a dungeon.",
            off)
            .root()
            ->SetId("online-bounties");
        leftPane.register_control(leftPane.add_select_button({
                                      .key = "Status",
                                      .getValue = [] { return online_status(); },
                                  }),
            rightPane, [](Pane& pane) {
                pane.clear();
                pane.add_text(online_status());
            });
        auto& remove = leftPane.add_button("Delete my online data");
        remove.root()->SetId("settings-online-delete");
        leftPane.register_control(remove.on_pressed([this] {
            play_sound(kSoundClick);
            push(std::make_unique<Modal>(Modal::Props{
                .title = "Delete my online data",
                .bodyText = "Online features are switched off, and the server above is asked to delete your account there, "
                            "with its whole item history and your shared team. Your save is not touched.",
                .actions =
                    {
                        ModalAction{.label = "Cancel", .onPressed = [](Modal& m) { m.pop(); }},
                        ModalAction{.label = "Delete",
                                    .onPressed =
                                        [](Modal& m) {
                                            play_sound(kSoundClick);
                                            m.pop();
                                            cfg().online_enabled = false;
                                            commit();
                                            online::delete_data();
                                        },
                                    .id = "settings-online-delete-yes"},
                    },
                .onDismiss = [](Modal& m) { m.pop(); },
            }));
        }),
            rightPane, [](Pane& pane) {
                pane.clear();
                pane.add_text("Asks the server above to delete your account, item history and shared team.");
            });
    });

    add_tab("About", [this](Rml::Element* content) {
        auto& leftPane = add_child<Pane>(content, Pane::Type::Controlled);
        auto& rightPane = add_child<Pane>(content, Pane::Type::Uncontrolled);

        leftPane.add_section("This program");
        leftPane.register_control(
            leftPane.add_select_button({
                .key = "Version",
                .getValue = [] { return Rml::String(report::version()); },
            }),
            rightPane, [](Pane& pane) {
                pane.add_text("Pokémon Mystery Dungeon: Explorers of Sky, PC port.");
                pane.add_rml("<br/>Version " + escape(report::version()) +
                             "<br/><br/>This is an early alpha: things are missing and things break. Features marked "
                             "Experimental are the least tested.");
                if (update::Available newer; update::available(newer)) {
                    pane.add_rml("<br/><br/>Version " + escape(newer.version) + " is available.<br/>" +
                                 escape_lines(newer.notes));
                    pane.add_button("Open the release page").on_pressed([url = newer.url] {
                        play_sound(kSoundClick);
                        open_link(url);
                    });
                }
                if (*report::kRepositoryUrl) {
                    pane.add_button("Open the project page").on_pressed([] {
                        play_sound(kSoundClick);
                        open_link(report::kRepositoryUrl);
                    });
                }
            });
        leftPane.register_control(
            leftPane.add_select_button({
                .key = "Licence",
                .getValue = [] { return Rml::String("GPL-3.0"); },
            }),
            rightPane, [](Pane& pane) {
                pane.add_text("This program is free software under the GNU General Public License, version 3.");
                pane.add_rml("<br/>It contains no game code and no game data. The game is built on your PC from your "
                             "own copy of the ROM. Pokémon Mystery Dungeon: Explorers of Sky is a work of "
                             "Spike Chunsoft, Nintendo and The Pokémon Company. This project is not affiliated with or "
                             "endorsed by them.");
                if (const fs::path dir = licences_dir(); !dir.empty()) {
                    pane.add_button("Open the licence texts").on_pressed([dir] {
                        play_sound(kSoundClick);
                        reveal_path(dir);
                    });
                }
            });

        leftPane.add_section("Made with");
        for (const Credit& credit : kCredits) {
            leftPane.register_control(
                leftPane.add_select_button({
                    .key = credit.name,
                    .getValue = [] { return Rml::String(); },
                }),
                rightPane, [&credit](Pane& pane) {
                    pane.add_text(credit.use);
                    if (credit.licence[0]) pane.add_rml(std::string("<br/>Licence: ") + escape(credit.licence));
                    if (credit.url[0]) {
                        pane.add_button("Open the website").on_pressed([url = std::string(credit.url)] {
                            play_sound(kSoundClick);
                            open_link(url);
                        });
                    }
                });
        }
    });
}

DebugWindow::DebugWindow() {
    // Rows of one part: off draws the game's own graphics for it. Disabled while its native setting is not in effect.
    const auto ui_off = [] { return cfg().show_original || cfg().native_ui != NativeUiMode::Supported; };
    const auto hud_off = [] { return cfg().show_original || !cfg().team_overlay; };
    const auto world_off = [] { return cfg().show_original || cfg().native_world != NativeWorldMode::Supported; };
    const auto set_all = [](bool on) {
        NativeParts& p = cfg().native_parts;
        for (bool* b : {&p.menus, &p.rich_menus, &p.advanced, &p.collection, &p.bag, &p.moves, &p.dialogue, &p.portrait,
                        &p.textboxes, &p.alert, &p.sub_screen, &p.hud_cards, &p.hud_map, &p.floors, &p.sprites, &p.scene_layouts, &p.menu_columns})
            *b = on;
        commit();
    };

    add_tab("Story", [this](Rml::Element* content) {
        // Chapter select (story_jump.hpp): the game's own story is sent to a chapter's start, to where it returns from a story
        // dungeon, or to any one of its scene routines. The game must be walking freely (town, guild) or at Continue.
        // Only the story variables change; team, items and unlocked places stay as they are.
        auto& leftPane = add_child<Pane>(content, Pane::Type::Controlled);
        auto& rightPane = add_child<Pane>(content, Pane::Type::Uncontrolled);
        const eos::story::Table& table = story_table();
        const std::vector<int>& chapters = story_chapters();
        std::vector<Rml::String> chapter_labels;
        for (int c : chapters) chapter_labels.push_back(eos::story::Table::chapter_label(c) + "  (" + std::to_string(table.of_chapter(c).size()) + ")");
        const auto entries = [&table, &chapters] { return story_chapter_index < int(chapters.size()) ? table.of_chapter(chapters[story_chapter_index]) : std::vector<const eos::story::Point*>{}; };

        leftPane.add_section("Chapter select");
        choice_row(leftPane, rightPane, "Chapter", chapter_labels, [] { return story_chapter_index; },
            [](int i) { story_chapter_index = i; story_entry_index = 0; }, [] { return false; },
            "Main-story chapters, numbered as the game's chapter cards (the prologue is EVENT_M00, Chapter 1 EVENT_M01, Chapter 10 "
            "EVENT_M10 ...; [story N] is the number --story-point takes), special episodes, other stories and the title scenes; "
            "the number in round brackets is how many entries it has.")
            .root()->SetId("debug-story-chapter");
        // The entry list depends on the chapter: its buttons are built when the list is opened.
        auto& entry_button = leftPane.add_select_button({
            .key = "Scene",
            .getValue = [entries] {
                const auto list = entries();
                return story_entry_index < int(list.size()) ? eos::story::Table::label(*list[story_entry_index]) : Rml::String{};
            },
            .isModified = [] { return false; },
        });
        leftPane.register_control(entry_button, rightPane, [entries](Pane& pane) {
            const auto list = entries();
            for (int i = 0; i < int(list.size()); ++i)
                pane.add_button({.text = eos::story::Table::label(*list[i]), .isSelected = [i] { return story_entry_index == i; }})
                    .on_pressed([i] {
                        play_sound(kSoundItemChange);
                        story_entry_index = i;
                        commit();
                    });
            pane.add_rml("<br/>Start: the chapter's first scenes through the game's story router (as Continue does). Back from "
                         "dungeon: the scenes after clearing that dungeon. The other entries are single scene routines of the "
                         "chapter (EVENT_Mxx_*), started directly. Entries like M05A0102 (LEVEL) are single cutscenes played by themselves: when "
                         "one ends the game returns to where you were.");
        });
        mark(entry_button, "Scene").root()->SetId("debug-story-scene");
        leftPane.register_control(
            leftPane.add_button(ControlledButton::Props{
                .text = "Go to this point",
                .isDisabled = [] { return !app().story_jump || !app().game_running || !app().game_running(); },
            }).on_pressed([] {
                play_sound(kSoundItemChange);
                const std::string spec = story_selected_spec();
                if (!spec.empty()) app().story_jump(spec);
            }),
            rightPane, [](Pane& pane) {
                pane.add_rml("Applies as soon as the game is walking freely (no menu, scene or dungeon floor), so close this "
                             "window first: the jump happens when you leave it. On a dungeon floor it waits until you are back "
                             "in town or the guild; to start a chapter right away, use Save spots &gt; Load it and go to the "
                             "Story tab's point with a save made outside a dungeon. Command line: <code>--story-point 11</code>, "
                             "<code>--story-point r9:11</code> (back from dungeon 11), <code>--story-point x:EVENT_M10_03</code> "
                             "(one routine).");
                if (app().story_state) pane.add_rml("<br/><br/>Now: " + escape(app().story_state()));
            })
            .root()->SetId("debug-story-jump");
    });

    add_tab("Save spots", [this](Rml::Element* content) {
        // Saves to test from. Loading starts this program again on a COPY of the spot (the spot is never written), presses
        // Continue by itself and, if asked, goes to the story point chosen in the Story tab. Spots: any .sav in the data
        // folder's save_spots/ (the button below adds the running game's save) and scenarios/*/start/game.sav next to the program.
        auto& leftPane = add_child<Pane>(content, Pane::Type::Controlled);
        auto& rightPane = add_child<Pane>(content, Pane::Type::Uncontrolled);
        static int spot_index = 0;
        const auto spots = [] { return app().save_spots ? app().save_spots() : std::vector<SaveSpot>{}; };
        leftPane.add_section("Test from a save");
        auto& spot_button = leftPane.add_select_button({
            .key = "Save spot",
            .getValue = [spots] {
                const auto list = spots();
                return spot_index < int(list.size()) ? Rml::String(list[spot_index].label) : Rml::String("(none)");
            },
            .isModified = [] { return false; },
        });
        leftPane.register_control(spot_button, rightPane, [spots](Pane& pane) {
            const auto list = spots();
            for (int i = 0; i < int(list.size()); ++i)
                pane.add_button({.text = list[i].label, .isSelected = [i] { return spot_index == i; }}).on_pressed([i] {
                    play_sound(kSoundItemChange);
                    spot_index = i;
                    commit();
                });
            if (list.empty()) pane.add_rml("No save spots yet. Use \"Save the running game as a spot\" below, or copy .sav files into the save_spots folder of the data directory.");
        });
        mark(spot_button, "Save spot").root()->SetId("debug-spot");
        const auto can_load = [spots] { return app().load_save_spot && spot_index < int(spots().size()); };
        leftPane.register_control(
            leftPane.add_button(ControlledButton::Props{.text = "Load this save", .isDisabled = [can_load] { return !can_load(); }})
                .on_pressed([spots] {
                    play_sound(kSoundItemChange);
                    const auto list = spots();
                    if (spot_index < int(list.size())) app().load_save_spot(list[spot_index], "");
                }),
            rightPane, [](Pane& pane) {
                pane.add_rml("Restarts the program on a copy of the chosen save and presses Continue. The game is where the save was made.");
            })
            .root()->SetId("debug-spot-load");
        leftPane.register_control(
            leftPane.add_button(ControlledButton::Props{.text = "Load it and go to the Story tab's point", .isDisabled = [can_load] { return !can_load(); }})
                .on_pressed([spots] {
                    play_sound(kSoundItemChange);
                    const auto list = spots();
                    if (spot_index < int(list.size())) app().load_save_spot(list[spot_index], story_selected_spec());
                }),
            rightPane, [](Pane& pane) {
                pane.add_rml("Loads the save, then goes to the chapter and scene chosen in the Story tab (" +
                             escape(story_selected_spec().empty() ? std::string("none") : story_selected_spec()) + ").");
            })
            .root()->SetId("debug-spot-load-story");
        leftPane.add_section("Make a spot");
        leftPane.register_control(
            leftPane.add_button(ControlledButton::Props{
                .text = "Save the running game as a spot",
                .isDisabled = [] { return !app().save_current_as_spot || !app().game_running || !app().game_running(); },
            }).on_pressed([] {
                play_sound(kSoundItemChange);
                app().save_current_as_spot();
            }),
            rightPane, [](Pane& pane) {
                pane.add_rml("Copies the running game's current save file (what the game has saved so far: save in the game first) "
                             "into the save_spots folder, named after the chapter, the map and the time.");
            })
            .root()->SetId("debug-spot-make");
    });

    add_tab("Rendering", [this, set_all](Rml::Element* content) {
        auto& leftPane = add_child<Pane>(content, Pane::Type::Controlled);
        auto& rightPane = add_child<Pane>(content, Pane::Type::Uncontrolled);

        leftPane.add_section("Compare with the original");
        bool_row(leftPane, rightPane, "Show original rendering", SETTING(show_original),
            "Everything is drawn by the game itself, whatever is chosen below and in Settings: the quickest comparison. "
            "The \"Show original rendering\" key (default F4) switches it during play.")
            .root()->SetId("debug-show-original");
        choice_row(
            leftPane, rightPane, "View", {"DS screens side by side", "16:9 single screen", "21:9 single screen"},
            [] { const View v = view_mode(cfg()); return v == View::Other ? -1 : int(v); },
            [](int i) { set_view_mode(cfg(), View(i)); }, [] { return false; },
            "DS: both 4:3 screens next to each other, top screen left, as on the console. 16:9 / 21:9: one screen with the "
            "widescreen picture (ground maps and dungeons; menus and the title stay 4:3). The \"View\" key (default F10) "
            "cycles DS, 16:9, 21:9. Sets Layout and Aspect ratio; the single-screen layout comes back from DS.")
            .root()->SetId("debug-view");
        leftPane.register_control(
            leftPane.add_button(ControlledButton::Props{
                .text = "DS comparison window",
                .isSelected = [] { return app().ds_compare_open && app().ds_compare_open(); },
                .isDisabled = [] { return !app().ds_compare || !app().game_running || !app().game_running(); },
            }).on_pressed([] {
                play_sound(kSoundItemChange);
                app().ds_compare();
            }),
            rightPane, [](Pane& pane) {
                pane.add_rml("Opens (or closes) a second window with the original DS game next to this one: both screens side "
                             "by side at 4:3, drawn by the game itself, muted. It replays this session from the start (unseen), "
                             "then plays along with every input given here, frame by frame.<br/><br/>"
                             "This window's width changes some of the game's own code (camera, tile counts), so the two can "
                             "drift apart in places. The DS window never saves.");
            })
            .root()->SetId("debug-ds-compare");
        leftPane.add_section("Native rendering (master switches)");
        enum_row(leftPane, rightPane, "Native game windows", SETTING(native_ui), {0, 1, 2},
            {"Off (original)", "Shadow (beside original)", "Supported (replaces original)"},
            "Debugging. Supported (the default) draws the game's windows natively; Off draws the original windows, Shadow a "
            "diagnostic menu beside them. The window classes are in the Native parts tab.")
            .root()->SetId("debug-native-ui");
        enum_row(leftPane, rightPane, "Native world", SETTING(native_world), {0, 1, 2},
            {"Off (original)", "Shadow comparison", "Supported layers"},
            "Debugging. Supported (the default) draws floors, backgrounds and sprites natively (wider than the DS can); Off "
            "draws the original layers, Shadow compares without changing the picture. Floors and sprites are in the Native parts tab.")
            .root()->SetId("debug-native-world");
        bool_row(leftPane, rightPane, "Native dungeon HUD", SETTING(team_overlay),
            "Debugging. On (the default): team cards, floor and minimap in the left column; their sizes are in Settings > "
            "Interface. Off: the game's original HUD and map. Cards and map are in the Native parts tab.")
            .root()->SetId("debug-native-hud");
        leftPane.add_section("All parts at once");
        leftPane.register_control(
            leftPane.add_button(ControlledButton::Props{.text = "All native parts on"}).on_pressed([set_all] {
                play_sound(kSoundItemChange);
                set_all(true);
            }),
            rightPane, [](Pane& pane) { pane.add_rml("Turns every part in the Native parts tab on (the default)."); })
            .root()->SetId("debug-all-on");
        leftPane.register_control(
            leftPane.add_button(ControlledButton::Props{.text = "All native parts off"}).on_pressed([set_all] {
                play_sound(kSoundItemChange);
                set_all(false);
            }),
            rightPane, [](Pane& pane) {
                pane.add_rml("Turns every part in the Native parts tab off: then turn on just the one to look at.");
            })
            .root()->SetId("debug-all-off");
    });

    add_tab("Native parts", [this, ui_off, hud_off, world_off](Rml::Element* content) {
        auto& leftPane = add_child<Pane>(content, Pane::Type::Controlled);
        auto& rightPane = add_child<Pane>(content, Pane::Type::Uncontrolled);
        leftPane.add_section("Game windows");
        struct Row {
            const char* key;
            bool NativeParts::*part;
            const char* help;
            const char* id;
        };
        static const Row kRows[] = {
            {"Menus", &NativeParts::menus, "Plain one-page menus: title menu, Yes/No, quiz answers, the ground and dungeon menus, item actions.", "debug-ui-menus"},
            {"Menus with coloured names", &NativeParts::rich_menus, "Menus whose labels have colours or accented letters (the team list).", "debug-ui-rich"},
            {"Paged menus", &NativeParts::advanced, "Advanced menus: the partner list, IQ skills.", "debug-ui-advanced"},
            {"Shop and storage lists", &NativeParts::collection, "Collection menus: Kecleon goods and wares, Kangaskhan Storage lists.", "debug-ui-collection"},
            {"Bag", &NativeParts::bag, "The item list of the bag (overlay 10).", "debug-ui-bag"},
            {"Moves and amount boxes", &NativeParts::moves, "Advanced text boxes: the dungeon moves list, the bank's amount box.", "debug-ui-moves"},
            {"Talk box", &NativeParts::dialogue, "Dialogue and narration.", "debug-ui-dialogue"},
            {"Portraits", &NativeParts::portrait, "The speaker's portrait (with the talk box off it stays where the game puts it).", "debug-ui-portrait"},
            {"Text boxes", &NativeParts::textboxes, "Descriptions and Info boxes, the area name and team info boxes, the name-entry keyboard and field.", "debug-ui-textboxes"},
            {"Battle log", &NativeParts::alert, "The dungeon alert box / message log.", "debug-ui-alert"},
            {"Top-screen talk boxes", &NativeParts::sub_screen, "Talk boxes on the other screen (the questionnaire's aura reading) and their portraits.", "debug-ui-sub"},
        };
        for (const Row& r : kRows) {
            bool_row(leftPane, rightPane, r.key, [part = r.part](auto& s) -> auto& { return s.native_parts.*part; },
                Rml::String(r.help) + "<br/><br/>Off: the game draws it. Applies while Native game windows is Supported.", ui_off)
                .root()->SetId(r.id);
        }
        leftPane.add_section("Scenes and menus");
        bool_row(leftPane, rightPane, "Scene layouts", SETTING(native_parts.scene_layouts),
            "Single layout: in scenes that use both DS screens, a hand-made table picks the screen shown and draws the other "
            "screen's talk boxes and windows over it (built-in table, or scene_layouts.txt next to settings.ini).<br/><br/>"
            "Off: the automatic choice (a blank screen is hidden) and the other screen's windows are not shown.",
            [] { return cfg().show_original; }).root()->SetId("debug-scene-layouts");
        bool_row(leftPane, rightPane, "Menu columns", SETTING(native_parts.menu_columns),
            "While a menu is open, its windows are spread over the whole window in columns (menus, the list, the boxes "
            "with descriptions and info) over a dimmed picture.<br/><br/>Off: the windows stay at the game's own places.",
            ui_off).root()->SetId("debug-menu-columns");
        leftPane.add_section("Dungeon HUD");
        bool_row(leftPane, rightPane, "Team cards and floor", SETTING(native_parts.hud_cards),
            "The team cards and floor number in the left column. Off: the game's own line at the top (floor, level, HP).",
            hud_off).root()->SetId("debug-hud-cards");
        bool_row(leftPane, rightPane, "Minimap", SETTING(native_parts.hud_map),
            "The dungeon map in the bottom left. Off: the game's own map over the picture (the cells it has drawn come back "
            "at once).", hud_off).root()->SetId("debug-hud-map");
        leftPane.add_section("World");
        bool_row(leftPane, rightPane, "Floors and backgrounds", SETTING(native_parts.floors),
            "Dungeon floors and tile grids, supported ground backgrounds. Off: the DS background layers. Applies while "
            "Native world is Supported (OpenGL).", world_off).root()->SetId("debug-world-floors");
        bool_row(leftPane, rightPane, "Sprites", SETTING(native_parts.sprites),
            "Characters and objects (WAN sprites). Off: the DS sprites, with their 128-object limit. Applies while Native "
            "world is Supported (OpenGL).", world_off).root()->SetId("debug-world-sprites");
    });
}

void DebugWindow::hide(bool close) {
    if (app().save_settings) {
        app().save_settings();
    }
    Window::hide(close);
}

void SettingsWindow::update() {
    if (mPrelaunch && top_document() == this) {
        rom_setup::update_modals(*this);
    }

    Window::update();
}

void SettingsWindow::hide(bool close) {
    if (app().save_settings) {
        app().save_settings();
    }
    Window::hide(close);
}

}  // namespace ui
