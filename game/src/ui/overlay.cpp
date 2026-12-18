// Adapted from Dusklight (CC0), src/dusk/ui/overlay.cpp
#include "overlay.hpp"

#include "app.hpp"
#include "host.hpp"
#include "ui.hpp"
#include "game_brightness.hpp"

#include "../coop_turn.hpp"
#include "../input.hpp"

#include <SDL3/SDL_gamepad.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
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

overlay::Layout team_layout(const TeamPanelView& view) noexcept {
    overlay::Input in;
    in.screen = {view.sx, view.sy, view.sw, view.sh};
    in.picture = {view.x, view.y, view.w, view.h};
    in.cards = view.count;
    in.card_scale = view.card_scale;
    in.map_scale = view.map_scale;
    for (int i = 0; i < 2; i++) in.cards_at[i] = view.cards_at[i], in.map_at[i] = view.map_at[i];
    in.floor = view.floor > 0;
    in.map = view.map;
    in.map_aspect = std::max(view.map_crop[2], 1.0f) / std::max(view.map_crop[3], 1.0f);
    in.turn = view.turn.players;
    return overlay::layout(in);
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
        if (view.count <= 0 && view.turn.players < 2) {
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
        mTeamMapLeader = append(view, "div");
        mTeamMapLeader->SetClass("map-leader", true);
        mTracker = append(mTeamPanel, "div");
        mTracker->SetClass("tracker", true);
        mWheel = append(mTeamPanel, "div");
        mWheel->SetClass("move-wheel", true);
        mTurn = append(mTeamPanel, "div");
        mTurn->SetClass("turn-pill", true);
    }
    if ((view.count <= 0 && view.turn.players < 2) || view.h <= 0 || (any_document_visible() && !hud_arranging())) {
        mTeamPanel->SetProperty("display", "none");
        return;
    }
    mTeamPanel->SetProperty("display", "block");
    mTeamPanel->SetClass("smooth", view.smooth_font);
    // Preserve the game's low-HP/empty-belly frame warning, with the guest's own blink phase.
    // Removing the override restores the current theme rather than baking its normal colour into code.
    const char* warning = view.warning == 1 ? "#ff5b52" : view.warning == 3 ? "#ffbc52" : nullptr;
    const auto warn = [&](Rml::Element* e) {
        if (warning) e->SetProperty("border-color", warning);
        else e->RemoveProperty("border-color");
    };
    for (auto& c : mTeamCards) warn(c.root);
    warn(mTeamFloor); warn(mTeamMap);
    const auto px = [](float v) { return std::to_string(std::lround(v)) + "px"; };
    // The children are absolutely positioned. A filter on their otherwise zero-size parent would clip them all.
    mTeamPanel->SetProperty("width", px(view.sw));
    mTeamPanel->SetProperty("height", px(view.sh));
    apply_game_brightness(mTeamPanel, GameBrightness::from_register(view.brightness, view.brightness_white_level));
    const overlay::Layout l = team_layout(view);
    const float card_h = l.card_h, gap = l.gap, font = l.font;
    mTeamPanel->SetProperty("font-size", px(font));
    auto place = [&](Rml::Element* e, const overlay::Box& b, bool show, const char* display, bool sized) {
        e->SetProperty("display", show ? display : "none");
        if (!show) return;
        e->SetProperty("left", px(b.x));
        e->SetProperty("top", px(b.y));
        if (sized) {
            e->SetProperty("width", px(b.w));
            e->SetProperty("height", px(b.h));
        }
    };
    place(mTeamCardsBox, l.cards, view.cards_shown && !view.hide_cards, "block", false);
    mTeamCardsBox->SetProperty("width", px(l.cards.w));
    place(mTeamMap, l.map, view.map && !view.hide_map, "block", true);
    mTeamMap->SetProperty("padding", px(l.pad));
    // The whole map image, placed so that the floor's part (map_crop) fills the map's inside, which clips the rest.
    const float scale = (l.map.w - 2 * l.pad) / std::max(view.map_crop[2], 1.0f);
    place(mTeamMapImage, {-view.map_crop[0] * scale, -view.map_crop[1] * scale, kMinimapW * scale, kMinimapH * scale}, view.map, "block", true);
    // The leader icon blinks as the game's: 8 frames shown, 8 hidden.
    const bool icon = view.map && view.leader_x >= 0 && view.leader_visible;
    place(mTeamMapLeader, {(view.leader_x - view.map_crop[0]) * scale, (view.leader_y - view.map_crop[1]) * scale, 4 * scale, 4 * scale}, icon, "block", true);
    if (icon) {
        mTeamMapLeader->SetProperty("border-width", px(std::max(scale, 1.0f)));
        mTeamMapLeader->SetProperty("border-radius", px(std::max(scale, 1.0f)));
    }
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
        if (m.portrait != c.portrait_key) {
            c.portrait_key = m.portrait;
            if (get_portrait_image(m.portrait)) {
                c.portrait->SetProperty("decorator", "image(" + portrait_source(m.portrait) + " contain)");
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
    // The co-op turn pill: a headline (whose turn it is) and a chip per player, in the player's colour, with the number and the state in
    // words (colour is never the only cue). Nothing here asks the game anything: the state is derived in coop_turn.cpp.
    {
        const TeamPanelView::Turn& t = view.turn;
        const bool show = t.players >= 2 && !t.hide && l.turn.w > 0;
        place(mTurn, l.turn, show, "block", true);
        if (show) {
            using coop::TurnKind;
            mTurn->SetProperty("font-size", px(l.turn_font));
            const TurnKind kind = static_cast<TurnKind>(t.kind);
            if (t.seat >= 0 && kind != TurnKind::Resolving && kind != TurnKind::FreeRoam) mTurn->SetProperty("border-color", coop::seat_colour(t.seat));
            else mTurn->RemoveProperty("border-color");
            const size_t keep = t.players >= 4 ? 6 : t.players == 3 ? 8 : 10;  // (nickname letters a chip has room for)
            const bool quiet = kind == TurnKind::FreeRoam || kind == TurnKind::Resolving;
            std::string rml = std::string("<div class='turn-head") + (kind == TurnKind::YourTurn ? " yours" : quiet ? " quiet" : "") + "'>" +
                              escape(t.headline) + "</div><div class='turn-chips'>";
            static const char* const kChip[] = {"none", "done", "choosing", "waiting", "idle", "free", "away"};
            for (int i = 0; i < t.players && i < 4; ++i) {
                const int chip = std::clamp(t.chip[i], 0, 6);
                const std::string colour = coop::seat_colour(i);
                rml += std::string("<div class='turn-chip ") + kChip[chip] + (i == view.turn.seat && t.mine && !quiet ? " mine" : "") + "'" +
                       (chip == int(coop::Chip::Choosing) ? " style='border-color:" + colour + "'" : "") + "><div class='chip-num' style='background-color:" +
                       colour + "'>" + std::to_string(i + 1) + "</div><div class='chip-name'>" + escape(t.name[i].substr(0, keep)) +
                       "</div><div class='chip-state'>" + coop::chip_word(static_cast<coop::Chip>(chip)) + "</div></div>";
            }
            rml += "</div>";
            if (rml != mTurnRml) { mTurnRml = rml; mTurn->SetInnerRML(rml); }
        }
    }
    // The mission tracker (dungeon menu only): the dungeon and floor, then each goal with where it is.
    place(mTracker, {view.tracker_x, view.tracker_y, view.tracker_w, 0}, view.tracker_w > 0, "block", false);
    if (view.tracker_w > 0) {
        mTracker->SetProperty("width", px(view.tracker_w));
        if (view.tracker_h > 0) mTracker->SetProperty("max-height", px(view.tracker_h));
        else mTracker->RemoveProperty("max-height");
        std::string rml = "<div class='tr-head'><div class='tr-title'>" + escape(view.tracker_title) + "</div><div class='tr-floor'>"
                          + escape(view.tracker_floor) + "</div></div><div class='tr-label'>Objectives</div>";
        static const char* const kState[] = {"info", "goal", "here", "done"};
        for (const auto& ln : view.tracker_lines)
            rml += std::string("<div class='tr-line ") + kState[std::clamp(ln.state, 0, 3)] + "'><div class='tr-mark'/><div class='tr-text'><div class='tr-goal'>"
                   + escape(ln.goal) + "</div>" + (ln.where.empty() ? "" : "<div class='tr-where'>" + escape(ln.where) + "</div>") + "</div></div>";
        if (rml != mTrackerRml) { mTrackerRml = rml; mTracker->SetInnerRML(rml); }
    }
    // The move wheel: the DS buttons as a diamond (X top, Y left, A right, B bottom), each with the move it uses, centred above the
    // leader's head; with only L + A (the set move) a single chip.
    mWheel->SetProperty("display", view.wheel ? "block" : "none");
    if (view.wheel) {
        static const char* const kButton[4] = {"A", "B", "X", "Y"};
        static const char* const kPlace[4] = {"right", "bottom", "top", "left"};
        std::string rml;
        for (int i = 0; i < (view.wheel_four ? 4 : 1); ++i) {
            const auto& m = view.wheel_moves[i];
            std::string cls = std::string("wheel-chip ") + (view.wheel_four ? kPlace[i] : "single") + (m.name.empty() ? " empty" : m.usable ? "" : " spent");
            rml += "<div class='" + cls + "'><div class='wheel-button'>" + kButton[i] + "</div><div class='wheel-text'><div class='wheel-name'>"
                   + (m.name.empty() ? std::string(view.wheel_four ? "-" : "No set move") : escape(m.name)) + "</div>";
            if (!m.name.empty()) rml += "<div class='wheel-pp'>PP " + std::to_string(m.pp) + "/" + std::to_string(m.max_pp) + "</div>";
            rml += "</div></div>";
        }
        if (rml != mWheelRml) { mWheelRml = rml; mWheel->SetInnerRML(rml); }
        mWheel->SetProperty("left", px(view.wheel_x));
        mWheel->SetProperty("top", px(view.wheel_y));
    }
    const std::string floor = (view.floor_up ? "" : "B") + std::to_string(view.floor) + "F";
    const float floor_w = font * 1.15f * (0.62f * float(floor.size()) + 1.4f);  // (the text, padding and frame)
    overlay::Box floor_box = l.floor;
    if (l.floor_right) floor_box.x = l.floor.right() - floor_w;  // (a map placed at the right: the tab ends with it)
    place(mTeamFloor, floor_box, view.floor > 0 && !view.hide_map, "block", false);
    mTeamFloor->SetProperty("width", px(floor_w));
    if (view.floor > 0) set_text_content(mTeamFloor, floor);
}

// Short names for long keys, so a button keeps its size ("Right Shift" -> "RShift").
std::string short_key(const std::string& k) {
    static const std::pair<const char*, const char*> kShort[] = {
        {"Return", "Enter"}, {"Right Shift", "RShift"}, {"Left Shift", "LShift"}, {"Right Ctrl", "RCtrl"},
        {"Left Ctrl", "LCtrl"}, {"Right Alt", "RAlt"}, {"Left Alt", "LAlt"}, {"Backspace", "Bksp"},
        {"Keypad Enter", "KP Ent"}, {"Left GUI", "LMeta"}, {"Right GUI", "RMeta"},
    };
    for (const auto& [from, to] : kShort)
        if (k == from) return to;
    return k;
}

// The controls overlay at the top right of the window (clear of the game's message box at the bottom): the DS buttons laid out as on the DS (L and R on top, the D-pad left,
// Select/Start in the middle, X/Y/A/B as a diamond right), each with its key and gamepad input, lit while the game gets it; under them
// the touch and the stick. For testing: what to press, and what the game saw.
void Overlay::update_controls() {
    const ControlsView view = get_controls_view();
    if (mControls == nullptr) {
        if (!view.shown) {
            return;
        }
        mControls = append(mDocument, "div");
        mControls->SetClass("controls-panel", true);
        // input::Action order: A B X Y L R Start Select Up Down Left Right.
        static const char* const kNames[kDsButtons] = {"A", "B", "X", "Y", "L", "R", "Start", "Select", "Up", "Down", "Left", "Right"};
        const auto button = [&](Rml::Element* parent, int i, const char* cls) {
            ControlsButton& b = mControlsButtons[i];
            b.root = append(parent, "div");
            b.root->SetClass("ctl-btn", true);
            b.root->SetClass(cls, true);
            append_text_element(b.root, "div", kNames[i])->SetClass("ctl-name", true);
            b.key = append(b.root, "div");
            b.key->SetClass("ctl-key", true);
            b.pad = append(b.root, "div");
            b.pad->SetClass("ctl-pad", true);
        };
        const auto row = [&](Rml::Element* parent) {
            auto* r = append(parent, "div");
            r->SetClass("ctl-row", true);
            return r;
        };
        const auto gap = [&](Rml::Element* parent) { append(parent, "div")->SetClass("ctl-gap", true); };
        auto* shoulders = row(mControls);
        shoulders->SetClass("ctl-shoulders", true);
        button(shoulders, 4, "wide");
        button(shoulders, 5, "wide");
        auto* body = row(mControls);
        body->SetClass("ctl-body", true);
        auto* dpad = append(body, "div");
        dpad->SetClass("ctl-cross", true);
        auto* r = row(dpad);
        gap(r), button(r, 8, "small"), gap(r);
        r = row(dpad);
        button(r, 10, "small"), gap(r), button(r, 11, "small");
        r = row(dpad);
        gap(r), button(r, 9, "small"), gap(r);
        auto* middle = append(body, "div");
        middle->SetClass("ctl-middle", true);
        button(middle, 7, "wide");
        button(middle, 6, "wide");
        auto* face = append(body, "div");
        face->SetClass("ctl-cross", true);
        r = row(face);
        gap(r), button(r, 2, "small"), gap(r);
        r = row(face);
        button(r, 3, "small"), gap(r), button(r, 0, "small");
        r = row(face);
        gap(r), button(r, 1, "small"), gap(r);
        mControlsTouch = append(mControls, "div");
        mControlsTouch->SetClass("ctl-status", true);
        mControlsFooter = append(mControls, "div");
        mControlsFooter->SetClass("ctl-footer", true);
    }
    if (!view.shown || view.sh <= 0) {
        mControls->SetProperty("display", "none");
        return;
    }
    const auto px = [](float v) { return std::to_string(std::lround(v)) + "px"; };
    const float font = std::clamp(view.sh * 0.021f, 11.0f, 30.0f);
    mControls->SetProperty("display", "block");
    mControls->SetProperty("font-size", px(font));
    mControls->SetProperty("right", px(font));
    mControls->SetProperty("top", px(font));
    bool any_pad = false;
    for (int i = 0; i < kDsButtons; i++) any_pad |= !view.pad[i].empty();
    for (int i = 0; i < kDsButtons; i++) {
        ControlsButton& b = mControlsButtons[i];
        b.root->SetClass("down", view.down[i]);
        b.root->SetClass("unbound", view.key[i].empty() && view.pad[i].empty());
        set_text_content(b.key, view.key[i].empty() ? "-" : short_key(view.key[i]));
        b.pad->SetProperty("display", any_pad ? "block" : "none");
        if (any_pad) set_text_content(b.pad, view.pad[i].empty() ? "-" : view.pad[i]);
    }
    std::string status = view.touching ? "Touch " + std::to_string(view.tx) + ", " + std::to_string(view.ty) : "Touch -";
    if (view.stick_x != 0 || view.stick_y != 0) {
        char s[48];
        std::snprintf(s, sizeof s, "   Stick %+.2f, %+.2f", view.stick_x, view.stick_y);
        status += s;
    }
    mControlsTouch->SetClass("down", view.touching);
    set_text_content(mControlsTouch, status);
    std::string footer = (view.replay ? "Replay  |  frame " : "Frame ") + std::to_string(view.frame);
    if (!view.toggle.empty()) footer += "  |  " + view.toggle + " hides";
    set_text_content(mControlsFooter, footer);
}

void Overlay::update() {
    Document::update();
    if (mDocument == nullptr) {
        return;
    }
    update_team_panel();
    update_controls();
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
