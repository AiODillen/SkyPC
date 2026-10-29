// Adapted from Dusklight (CC0), src/dusk/ui/overlay.cpp
#include "overlay.hpp"

#include "app.hpp"
#include "host.hpp"
#include "ui.hpp"

#include "../input.hpp"

#include <SDL3/SDL_gamepad.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace ui {
namespace {

const Rml::String kDocumentSource = R"RML(
<rml>
<head>
    <link type="text/rcss" href="res/rml/theme.rcss" />
    <link type="text/rcss" href="res/rml/global.rcss" />
    <link type="text/rcss" href="res/rml/overlay.rcss" />
</head>
<body>
</body>
</rml>
)RML";

constexpr auto kMenuNotificationDuration = std::chrono::milliseconds(2500);

Rml::Element* create_toast(Rml::Element* parent, const Toast& toast) {
    auto* elem = append(parent, "toast");
    if (!toast.type.empty()) {
        elem->SetClass(toast.type, true);
    }
    {
        auto* heading = append(elem, "heading");
        if (toast.title.starts_with("<")) {
            heading->SetInnerRML(toast.title);
        } else {
            append_text(append(heading, "toast-title"), toast.title);
        }
        if (toast.type == "warning") {
            auto* icon = append(heading, "icon");
            icon->SetClass("warning", true);
        }
    }
    {
        auto* message = append(elem, "message");
        if (toast.content.starts_with("<")) {
            message->SetInnerRML(toast.content);
        } else {
            append_text(append(message, "toast-message-text"), toast.content);
        }
    }
    {
        auto* progress = append(elem, "progress");
        progress->SetAttribute("value", 1.f);
    }
    return elem;
}

// "Press F1 or (gamepad) R + Start to open menu", or the gamepad button chosen for "Open menu".
Rml::Element* create_menu_notification(Rml::Element* parent) {
    auto* elem = append(parent, "toast");
    elem->SetClass("menu-notification", true);

    Rml::String padButton = "R + Start";
    if (const auto* bindings = app().bindings) {
        const auto& pad = bindings->pad[int(::input::Action::OpenMenu)];
        if (pad.kind != ::input::PadInput::Kind::None) {
            padButton = ::input::pad_label(pad, SDL_GAMEPAD_TYPE_STANDARD);
        }
    }

    auto* message = append(elem, "message");
    auto* row = append(message, "row");
    auto* prefix = append(row, "notification-prefix");
    append_text(prefix, "Press ");
    append_text(append(prefix, "b"), "F1");
    append_text(prefix, " or");
    auto* icon = append(row, "icon");
    icon->SetClass("controller", true);
    append_text(append(append(row, "notification-button"), "b"), padButton);
    append_text(append(row, "notification-action"), "to open menu");

    return elem;
}

void remove_element(Rml::Element*& elem) noexcept {
    if (elem == nullptr) {
        return;
    }
    if (auto* parent = elem->GetParentNode()) {
        parent->RemoveChild(elem);
    }
    elem = nullptr;
}

}  // namespace

// The column: 20% of the picture's width, or less, the picture's left side plus 7 DS pixels, when that is at least 12% wide (the
// game's windows start 16 pixels in and their frames 8, so the overlays then stay clear of them). The cards are sized by the column's
// width and the picture's height; the map (224 x 128, the game's) fills the column's width, at most 30% of the picture's height.
TeamLayout team_layout(const TeamPanelView& view) noexcept {
    TeamLayout l;
    if (view.w <= 0 || view.h <= 0) return l;
    const float s = view.h / 192.0f, side = std::max(0.0f, (view.w - 256.0f * s) / 2.0f);
    const float beside = side + 7.0f * s, column = beside >= view.w * 0.12f ? std::min(view.w * 0.20f, beside) : view.w * 0.20f;
    const float margin = view.h * 0.015f, width = column - margin;
    l.font = std::min(view.h * 0.021f, width / 11.5f);
    l.card_h = l.font * 3.55f;
    l.gap = l.font * 0.35f;
    const int n = std::clamp(view.count, 0, 4);
    l.cards = {view.x + margin, view.y + margin, width, n * l.card_h + std::max(n - 1, 0) * l.gap};
    const float pad = l.map_pad = l.font * 0.3f;
    const float cw = std::max(view.map_crop[2], 1.0f), ch = std::max(view.map_crop[3], 1.0f);
    float inner_w = width - 2 * pad, inner_h = inner_w * ch / cw;
    if (inner_h > view.h * 0.30f - 2 * pad) {
        inner_h = view.h * 0.30f - 2 * pad;
        inner_w = inner_h * cw / ch;
    }
    const float bottom = view.y + view.h - margin, scale = inner_w / cw;
    if (view.map) {
        l.map = {view.x + margin, bottom - inner_h - 2 * pad, inner_w + 2 * pad, inner_h + 2 * pad};
        l.map_image = {-view.map_crop[0] * scale, -view.map_crop[1] * scale, kMinimapW * scale, kMinimapH * scale};
    }
    const float floor_h = l.font * 1.15f * 1.6f;  // (one line of 1.15em text, padding and frame)
    l.floor = {view.x + margin, (view.map ? l.map.y - l.gap : bottom) - floor_h, l.font * 4.5f, floor_h};
    return l;
}

Overlay::Overlay() : Document(kDocumentSource, true, DocumentScope::Overlay) {
    listen(mDocument, Rml::EventId::Transitionend, [this](Rml::Event& event) {
        if (event.GetTargetElement() == mCurrentToast) {
            if (get_toasts().empty() ||
                clock::now() >= mCurrentToastStartTime + get_toasts().front().duration)
            {
                mCurrentToast->SetPseudoClass("done", true);
            }
        } else if (mMenuNotification != nullptr && event.GetTargetElement() == mMenuNotification &&
                   !mMenuNotification->HasAttribute("open"))
        {
            mMenuNotification->SetPseudoClass("done", true);
        }
    });
}

void Overlay::show() {
    if (mDocument != nullptr) {
        mDocument->Show(Rml::ModalFlag::None, Rml::FocusFlag::None, Rml::ScrollFlag::None);
    }
}

// The dungeon overlays, in a column at the left of the main picture (team_layout): at the top a card per member in the look of the
// game's own windows (a dark panel with a blue frame): the portrait in its white frame, the nickname (the hero's in blue and the
// partner's in yellow, as in the game's messages), "Lv.", an HP bar with the numbers, and a thin experience bar. At the bottom the
// game's map (not drawn in the DS picture while this is on: eos_minimap_entry) with the floor over it, which replaces the game's
// HUD line (eos_dungeon_hud). All from the game's memory and data; the colours and shapes are in overlay.rcss.
void Overlay::update_team_panel() {
    const TeamPanelView& view = get_team_panel();
    if (mTeamPanel == nullptr) {
        if (view.count <= 0) {
            return;
        }
        mTeamPanel = append(mDocument, "div");
        mTeamPanel->SetClass("team-panel", true);
        mTeamCardsBox = append(mTeamPanel, "div");
        mTeamCardsBox->SetClass("team-cards", true);
        for (TeamCard& c : mTeamCards) {
            c.root = append(mTeamCardsBox, "div");
            c.root->SetClass("team-card", true);
            c.portrait = append(c.root, "div");
            c.portrait->SetClass("card-portrait", true);
            auto* body = append(c.root, "div");
            body->SetClass("card-body", true);
            auto* top = append(body, "div");
            top->SetClass("card-top", true);
            c.name = append(top, "div");
            c.name->SetClass("card-name", true);
            c.level = append(top, "div");
            c.level->SetClass("card-level", true);
            auto* row = append(body, "div");
            row->SetClass("card-hp-row", true);
            auto* label = append(row, "div");
            label->SetClass("card-hp-label", true);
            set_text_content(label, "HP");
            auto* hp = append(row, "div");
            hp->SetClass("bar", true);
            c.hp_fill = append(hp, "div");
            c.hp_fill->SetClass("fill", true);
            c.hp_text = append(row, "div");
            c.hp_text->SetClass("card-hp", true);
            c.xp_bar = append(body, "div");
            c.xp_bar->SetClass("bar", true);
            c.xp_bar->SetClass("xp", true);
            c.xp_fill = append(c.xp_bar, "div");
            c.xp_fill->SetClass("fill", true);
        }
        mTeamFloor = append(mTeamPanel, "div");
        mTeamFloor->SetClass("team-floor", true);
        mTeamMap = append(mTeamPanel, "div");
        mTeamMap->SetClass("team-map", true);
        auto* view = append(mTeamMap, "div");
        view->SetClass("map-view", true);
        mTeamMapImage = append(view, "div");
        mTeamMapImage->SetClass("map-image", true);
        mTeamMapImage->SetProperty("decorator", std::string("image(") + minimap_source() + " fill)");
    }
    if (view.count <= 0 || view.h <= 0) {
        mTeamPanel->SetProperty("display", "none");
        return;
    }
    mTeamPanel->SetProperty("display", "block");
    const auto px = [](float v) { return std::to_string(std::lround(v)) + "px"; };
    const TeamLayout l = team_layout(view);
    const float card_h = l.card_h, gap = l.gap, font = l.font;
    mTeamPanel->SetProperty("font-size", px(font));
    auto place = [&](Rml::Element* e, const TeamPanelBox& b, bool show, const char* display, bool sized) {
        e->SetProperty("display", show ? display : "none");
        if (!show) return;
        e->SetProperty("left", px(b.x));
        e->SetProperty("top", px(b.y));
        if (sized) {
            e->SetProperty("width", px(b.w));
            e->SetProperty("height", px(b.h));
        }
    };
    place(mTeamCardsBox, l.cards, !view.hide_cards, "block", false);
    mTeamCardsBox->SetProperty("width", px(l.cards.w));
    place(mTeamMap, l.map, view.map && !view.hide_map, "block", true);
    mTeamMap->SetProperty("padding", px(l.map_pad));
    place(mTeamMapImage, l.map_image, view.map, "block", true);
    for (int i = 0; i < 4; i++) {
        TeamCard& c = mTeamCards[i];
        if (i >= view.count) {
            c.root->SetProperty("display", "none");
            continue;
        }
        const TeamCardView& m = view.cards[i];
        c.root->SetProperty("display", "flex");
        c.root->SetProperty("height", px(card_h));
        c.root->SetProperty("margin-bottom", i + 1 < view.count ? px(gap) : "0px");
        c.portrait->SetProperty("width", px(card_h - font * 0.9f));
        c.portrait->SetProperty("height", px(card_h - font * 0.9f));
        if (m.species != c.species) {
            c.species = m.species;
            if (get_portrait_image(m.species)) {
                c.portrait->SetProperty("decorator", "image(" + portrait_source(m.species) + " contain)");
            } else {
                c.portrait->RemoveProperty("decorator");
            }
        }
        c.root->SetClass("hero", i == 0);
        c.root->SetClass("partner", i == 1);
        set_text_content(c.name, m.name);
        set_text_content(c.level, "Lv. " + std::to_string(m.level));
        set_text_content(c.hp_text, std::to_string(m.hp) + "/" + std::to_string(m.max_hp));
        const float f = m.max_hp > 0 ? std::clamp(float(m.hp) / float(m.max_hp), 0.0f, 1.0f) : 0.0f;
        c.hp_fill->SetProperty("width", std::to_string(std::lround(f * 100)) + "%");
        c.hp_fill->SetClass("high", f > 0.5f);
        c.hp_fill->SetClass("mid", f <= 0.5f && f > 0.25f);
        c.hp_fill->SetClass("low", f <= 0.25f);
        c.xp_bar->SetProperty("visibility", m.xp >= 0 ? "visible" : "hidden");
        if (m.xp >= 0) {
            c.xp_fill->SetProperty("width", std::to_string(std::lround(std::clamp(m.xp, 0.0f, 1.0f) * 100)) + "%");
        }
    }
    const std::string floor = (view.floor_up ? "" : "B") + std::to_string(view.floor) + "F";
    place(mTeamFloor, l.floor, view.floor > 0 && !view.hide_map, "block", false);
    mTeamFloor->SetProperty("width", px(font * 1.15f * (0.62f * float(floor.size()) + 1.4f)));  // (the text, padding and frame)
    if (view.floor > 0) set_text_content(mTeamFloor, floor);
}

void Overlay::update() {
    Document::update();
    if (mDocument == nullptr) {
        return;
    }
    update_team_panel();
    // Without transitions (tests) nothing would mark an element done; treat it as done once closed.
    const bool animated = host::animations_enabled();

    if (mMenuNotification != nullptr) {
        if (clock::now() >= mMenuNotificationStartTime + kMenuNotificationDuration) {
            if (!animated || mMenuNotification->IsPseudoClassSet("done") ||
                !mMenuNotification->IsPseudoClassSet("opened"))
            {
                remove_element(mMenuNotification);
            } else {
                mMenuNotification->RemoveAttribute("open");
            }
        } else {
            mMenuNotification->SetAttribute("open", "");
            mMenuNotification->SetPseudoClass("opened", true);
            mMenuNotification->SetPseudoClass("done", false);
        }
    }
    if (consume_menu_notification_request()) {
        if (mMenuNotification == nullptr) {
            mMenuNotification = create_menu_notification(mDocument);
        }
        mMenuNotificationStartTime = clock::now();
    }

    auto& toasts = get_toasts();
    if (mCurrentToast == nullptr) {
        if (!toasts.empty()) {
            const auto& toast = toasts.front();
            mCurrentToast = create_toast(mDocument, toast);
            mCurrentToastStartTime = clock::now();
        }
    } else if (!toasts.empty()) {
        const auto& toast = toasts.front();
        const float duration = std::chrono::duration<float>(toast.duration).count();
        const float elapsed =
            std::chrono::duration<float>(clock::now() - mCurrentToastStartTime).count();
        const float ratio = duration > 0.0f ? std::clamp(elapsed / duration, 0.0f, 1.0f) : 1.0f;
        const auto remaining = 1.f - ratio;
        if (auto* progress = mCurrentToast->QuerySelector("progress")) {
            progress->SetAttribute("value", remaining);
        }
        if (remaining == 0.f) {
            if (!animated || mCurrentToast->IsPseudoClassSet("done") ||
                // Fallback for large gaps in time where we never actually opened it
                !mCurrentToast->IsPseudoClassSet("opened"))
            {
                remove_element(mCurrentToast);
                toasts.pop_front();
            } else {
                mCurrentToast->RemoveAttribute("open");
            }
        } else {
            mCurrentToast->SetAttribute("open", "");
            mCurrentToast->SetPseudoClass("opened", true);
        }
    }
}

bool Overlay::handle_nav_command(Rml::Event&, NavCommand) {
    return false;
}

}  // namespace ui
