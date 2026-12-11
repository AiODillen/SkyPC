#include "coop_window.hpp"

#include "../settings.hpp"
#include "app.hpp"
#include "modal.hpp"
#include "select_button.hpp"
#include "string_button.hpp"

#include <string>

namespace ui {
namespace {

// A text row writing one settings.ini key at once.
void text_row(Pane& pane, const char* label, const char* key, const char* id, std::string Settings::* field) {
    auto& row = pane.add_child<StringButton>(StringButton::Props{
        .key = label,
        .getValue = [field] { return Rml::String(app().settings->*field); },
        .setValue =
            [key, field](Rml::String value) {
                while (!value.empty() && value.front() == ' ') value.erase(value.begin());
                while (!value.empty() && value.back() == ' ') value.pop_back();
                if (value != app().settings->*field && set_setting(*app().settings, key, value) && app().save_settings)
                    app().save_settings();
            },
        .maxLength = 200,
    });
    row.root()->SetId(id);
}

}  // namespace

std::unique_ptr<Document> make_coop_window() {
    auto window = std::make_unique<Modal>(Modal::Props{
        .title = "Co-op",
        .bodyText = "Seamless: everyone plays their own save and meets in town; going to a dungeon asks the others to join. "
                    "Story together: one game from the host's save. Up to four players with the same SkyPC and ROM. With a relay "
                    "server, join with the room code; without one, with the host's address.",
        .actions =
            {
                ModalAction{.label = "Host",
                            .onPressed = [](Modal& m) { m.pop(), app().coop_start(true); },
                            .id = "coop-host"},
                ModalAction{.label = "Join",
                            .onPressed = [](Modal& m) { m.pop(), app().coop_start(false); },
                            .isDisabled = [] { return app().settings->coop_join.empty(); },
                            .id = "coop-join"},
                ModalAction{.label = "Cancel", .onPressed = [](Modal& m) { m.pop(); }, .id = "coop-close"},
            },
        .onDismiss = [](Modal& m) { m.pop(); },
    });
    Pane& pane = window->content_pane();
    auto& mode = pane.add_child<ControlledSelectButton>(ControlledSelectButton::Props{
        .key = "Mode",
        .getValue = [] { return Rml::String(app().settings->coop_seamless ? "Seamless" : "Story together"); },
    });
    mode.on_pressed([] {
        app().settings->coop_seamless = !app().settings->coop_seamless;
        if (app().save_settings) app().save_settings();
    });
    mode.root()->SetId("coop-mode");
    auto& players = pane.add_child<ControlledSelectButton>(ControlledSelectButton::Props{
        .key = "Players (story together)",
        .getValue = [] { return Rml::String(std::to_string(app().settings->coop_players)); },
    });
    players.on_pressed([] {
        app().settings->coop_players = app().settings->coop_players >= 4 ? 2 : app().settings->coop_players + 1;
        if (app().save_settings) app().save_settings();
    });
    players.root()->SetId("coop-players");
    text_row(pane, "Relay server", "coop.relay", "coop-relay", &Settings::coop_relay);
    text_row(pane, "Join (address or code)", "coop.join", "coop-address", &Settings::coop_join);
    return window;
}

}  // namespace ui
