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
        .bodyText = "Up to four players, one adventure. The host's save is played; in dungeons player 2 controls the partner, "
                    "players 3 and 4 the third and fourth team member (without one they watch). All need the same version of SkyPC and the same ROM. With a relay server, the guest joins with the "
                    "room code the host is shown; without one, with the host's address.",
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
    auto& players = pane.add_child<ControlledSelectButton>(ControlledSelectButton::Props{
        .key = "Players (when hosting)",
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
