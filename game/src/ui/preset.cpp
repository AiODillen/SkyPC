// Adapted from Dusklight (CC0), src/dusk/ui/preset.cpp. Two presets, as Dusklight has: one that matches the DS, and
// one with the enhancements (the recommended one, focused first).
#include "preset.hpp"

#include "app.hpp"
#include "button.hpp"
#include "modal.hpp"
#include "ui.hpp"

#include "../report.hpp"
#include "../settings.hpp"

namespace ui {
namespace {

// Under RecompLauncher the aspect ratio is the player's View on the game's page there: a preset leaves it alone.
void set_preset_aspect(Settings& s, Aspect a) {
    if (!app().from_launcher) s.aspect = a;
}

void applyPresetOriginal() {
    auto& s = *app().settings;
    s.renderer = ntr::Renderer::Software;
    s.interpolate = false;
    s.display_rate = false;
    set_preset_aspect(s, Aspect::Original);
    s.hud_edges = false;
    s.filter = video::Filter::Sharp;
    s.scale = 1;
    s.better_polygons = false;
    s.texture_smoothing = ntr::TextureSmoothing::Off;
    s.stable_textures = false;
}

void applyPresetEnhanced() {
    auto& s = *app().settings;
    s.renderer = ntr::Renderer::OpenGL;
    s.scale = 0;
    s.interpolate = true;
    set_preset_aspect(s, Aspect::W16x9);
    s.hud_edges = true;
    s.filter = video::Filter::Linear;
    s.display_rate = true;
    s.stable_textures = true;
    s.texture_smoothing = ntr::TextureSmoothing::Smooth;
}

void close_greeting(Modal& m) {
    auto& s = *app().settings;
    s.greeting_shown = true;
    if (app().save_settings) {
        app().save_settings();
    }
    m.pop();
    if (preset_pending(s)) {
        push_document(std::make_unique<PresetWindow>());
    }
}

}  // namespace

std::unique_ptr<Document> make_greeting() {
    const std::string issues = std::string(report::kRepositoryUrl) + "/issues";
    std::string body =
        "SkyPC is a fan-made PC port of Pok\u00e9mon Mystery Dungeon: Explorers of Sky. It is still in development, so you may "
        "run into bugs.<br/><br/>"
        "If something goes wrong, please make a <b>bug dump</b> right when it happens: press <b>F1</b> (on a gamepad "
        "<b>R + Start</b>), choose <b>Bug dump</b> and describe what you saw. It is saved as a .zip in the <b>reports</b> "
        "folder of the data folder (Settings &gt; Game files &gt; Open data folder) and holds a screenshot, your description "
        "and a checkpoint we can replay to see the bug ourselves.<br/><br/>"
        "Then open an issue on GitHub and attach the .zip:<br/>" + escape(issues) + "<br/><br/>"
        "Thank you for playing, and for helping make SkyPC better!";
    std::vector<ModalAction> actions{
        ModalAction{.label = "Let's play!", .onPressed = [](Modal& m) { close_greeting(m); }},
    };
    if (*report::kRepositoryUrl) {
        actions.push_back(ModalAction{.label = "Open GitHub issues", .onPressed = [issues](Modal&) {
            play_sound(kSoundClick);
            open_link(issues);
        }});
    }
    return std::make_unique<Modal>(Modal::Props{
        .title = "Thanks for playing!",
        .bodyRml = body,
        .actions = std::move(actions),
        .onDismiss = [](Modal& m) { close_greeting(m); },
        .icon = "celebration",
    });
}

PresetWindow::PresetWindow() : WindowSmall("modal") {
    auto* header = append(mDialog, "modal-header");

    auto* title = append(header, "modal-title");
    append_text(title, "Welcome");

    auto* headIcon = append(header, "icon");
    headIcon->SetClass("celebration", true);

    auto* intro = append(mDialog, "modal-body");
    append_text(intro,
        "Choose a preset to get started. You can change any setting later from the Settings menu.");

    auto* grid = append(mDialog, "preset-grid");

    struct PresetInfo {
        const char* name;
        const char* desc;
        void (*apply)();
    };

    static constexpr PresetInfo kPresets[] = {
        {
            "Original",
            "Plays like the DS: the exact software renderer, 4:3 and 30 frames per second. "
            "Good for simple nostalgia!",
            applyPresetOriginal,
        },
        {
            "Enhanced",
            "Smooth motion at your display's refresh rate, a widescreen picture, smoothed textures and a sharper image "
            "(some of these are experimental). Our recommended way to play!",
            applyPresetEnhanced,
        },
    };

    for (const auto& preset : kPresets) {
        auto* col = append(grid, "preset-option");

        auto btn = std::make_unique<Button>(col, Rml::String(preset.name));
        btn->on_nav_command([this, apply = preset.apply](Rml::Event&, NavCommand cmd) {
            if (cmd == NavCommand::Confirm) {
                apply();
                app().settings->preset_chosen = true;
                if (app().settings_changed) {
                    app().settings_changed();
                }
                if (app().save_settings) {
                    app().save_settings();
                }
                hide(true);
                play_sound(kSoundClick);
                return true;
            }
            return false;
        });
        mButtons.push_back(std::move(btn));

        auto* desc = append(col, "preset-description");
        append_text(desc, preset.desc);
    }
}

bool PresetWindow::focus() {
    if (!mButtons.empty()) {
        return mButtons.back()->focus();
    }
    return false;
}

bool PresetWindow::handle_nav_command(Rml::Event& event, NavCommand cmd) {
    if (cmd == NavCommand::Cancel || cmd == NavCommand::Menu) {
        return true;
    }
    int direction = 0;
    if (cmd == NavCommand::Left) {
        direction = -1;
    } else if (cmd == NavCommand::Right) {
        direction = 1;
    } else {
        return false;
    }
    auto* target = event.GetTargetElement();
    for (int i = 0; i < static_cast<int>(mButtons.size()); ++i) {
        if (mButtons[i]->contains(target)) {
            const int next = i + direction;
            if (next >= 0 && next < static_cast<int>(mButtons.size())) {
                if (mButtons[next]->focus()) {
                    play_sound(kSoundItemFocus);
                    return true;
                }
            }
            return false;
        }
    }
    return false;
}

}  // namespace ui
