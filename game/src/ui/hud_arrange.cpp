#include "hud_arrange.hpp"

#include "app.hpp"
#include "sound.hpp"
#include "ui.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>

namespace ui {
namespace {

const Rml::String kDocumentSource = R"RML(
<rml>
<head>
    <link type="text/rcss" href="res/rml/theme.rcss" />
    <style>
        body {
            width: 100%;
            height: 100%;
            margin: 0;
            padding: 0;
            z-index: 10;
            font-family: var(--font-family-body);
            color: #ffffff;
        }
        .hud-help {
            position: absolute;
            left: 0;
            right: 0;
            top: 16dp;
            text-align: center;
            pointer-events: none;
        }
        .hud-help span {
            display: inline-block;
            padding: 6dp 14dp;
            font-size: var(--font-size-xl);
            background-color: rgba(13, 42, 32, 88%);
            border: 2dp #e8f6d2;
        }
        .hud-box {
            position: absolute;
            box-sizing: border-box;
            border: 3dp #b8f0a0;
            background-color: rgba(120, 220, 120, 14%);
        }
        .hud-box.selected {
            border-color: #f0ff70;
            background-color: rgba(220, 255, 120, 22%);
        }
        .hud-label {
            position: absolute;
            left: 4dp;
            top: -26dp;
            font-size: var(--font-size-xl);
            color: #f0ff70;
            pointer-events: none;
        }
        .hud-grip {
            position: absolute;
            right: -10dp;
            bottom: -10dp;
            width: 18dp;
            height: 18dp;
            background-color: #f0ff70;
            border: 2dp #03110b;
        }
    </style>
</head>
<body>
</body>
</rml>
)RML";

std::atomic<bool> sArranging{false};

Settings& cfg() { return *app().settings; }
int* at_of(int panel) { return panel == 0 ? cfg().hud_cards_at : cfg().hud_map_at; }
int& size_of(int panel) { return panel == 0 ? cfg().team_size : cfg().minimap_size; }
std::string px(float v) { return std::to_string(std::lround(v)) + "px"; }
constexpr float kOutset = 4;  // (the outline lies just outside the panel, so the panel's own frame stays visible)

}  // namespace

bool hud_arranging() noexcept { return sArranging.load(std::memory_order_relaxed); }

HudArrange::HudArrange() : Document(kDocumentSource, false, DocumentScope::Window) {
    if (mDocument == nullptr) return;
    mHelpBar = append(mDocument, "div");
    mHelpBar->SetClass("hud-help", true);
    mHelp = append(mHelpBar, "span");
    set_text_content(mHelp, "Drag a panel to move it, its corner (or the wheel) to resize.  Arrows move, +/- resize, Tab next panel, "
                            "R resets.  Esc: done");
    static const char* const kNames[kPanels] = {"Team", "Map"};
    static const char* const kIds[kPanels] = {"hud-arrange-cards", "hud-arrange-map"};
    for (int i = 0; i < kPanels; i++) {
        Outline& o = mOutline[i];
        o.root = append(mDocument, "div");
        o.root->SetClass("hud-box", true);
        o.root->SetId(kIds[i]);
        o.label = append(o.root, "div");
        o.label->SetClass("hud-label", true);
        set_text_content(o.label, kNames[i]);
        o.grip = append(o.root, "div");
        o.grip->SetClass("hud-grip", true);
        o.grip->SetId(std::string(kIds[i]) + "-grip");
        listen(o.root, Rml::EventId::Mousedown, [this, i](Rml::Event& event) {
            if (event.GetParameter<int>("button", 0) != 0) return;
            mSelected = i;
            mDrag = i;
            mResize = event.GetTargetElement() == mOutline[i].grip;
            mStartX = event.GetParameter<float>("mouse_x", 0);
            mStartY = event.GetParameter<float>("mouse_y", 0);
            mStartBox = box_of(mLayout, i);
            mStartSize = size_of(i);
            event.StopPropagation();
        });
        listen(o.root, Rml::EventId::Mousescroll, [this, i](Rml::Event& event) {
            const float d = event.GetParameter<float>("wheel_delta_y", 0);
            if (d == 0) return;
            mSelected = i;
            resize(i, size_of(i) + (d < 0 ? 10 : -10), box_of(mLayout, i));
            event.StopPropagation();
        });
    }
    listen(Rml::EventId::Mousemove, [this](Rml::Event& event) {
        if (mDrag < 0) return;
        const float dx = event.GetParameter<float>("mouse_x", 0) - mStartX, dy = event.GetParameter<float>("mouse_y", 0) - mStartY;
        if (mResize) {
            // The larger of the two stretches, so dragging the corner along either side resizes; the top left stays put.
            const float r = std::max((mStartBox.w + dx) / std::max(mStartBox.w, 1.0f), (mStartBox.h + dy) / std::max(mStartBox.h, 1.0f));
            resize(mDrag, int(std::lround(mStartSize * r / 5.0f)) * 5, mStartBox);
        } else {
            move_to(mDrag, mStartBox.x + dx, mStartBox.y + dy, mStartBox);
        }
    });
    listen(Rml::EventId::Mouseup, [this](Rml::Event&) { mDrag = -1; });
    listen(Rml::EventId::Keydown, [this](Rml::Event& event) {
        const auto key = Rml::Input::KeyIdentifier(event.GetParameter<int>("key_identifier", Rml::Input::KI_UNKNOWN));
        const overlay::Box b = box_of(mLayout, mSelected);
        if (key == Rml::Input::KI_TAB) {
            mSelected = (mSelected + 1) % kPanels;
            play_sound(kSoundItemFocus);
        } else if (key == Rml::Input::KI_R) {  // back to the automatic column, at 100%
            for (int i = 0; i < kPanels; i++) at_of(i)[0] = at_of(i)[1] = -1, size_of(i) = 100;
            play_sound(kSoundItemChange);
        } else if (key == Rml::Input::KI_OEM_PLUS || key == Rml::Input::KI_ADD) {
            resize(mSelected, size_of(mSelected) + 10, b);
        } else if (key == Rml::Input::KI_OEM_MINUS || key == Rml::Input::KI_SUBTRACT) {
            resize(mSelected, size_of(mSelected) - 10, b);
        } else {
            return;
        }
        event.StopPropagation();
    });
}

HudArrange::~HudArrange() { sArranging = false; }

void HudArrange::show() {
    Document::show();
    sArranging = true;
}

void HudArrange::hide(bool close) {
    sArranging = false;
    Document::hide(close);
}

bool HudArrange::focus() {
    if (mDocument != nullptr) mDocument->Focus();
    return true;
}

// The layout as the overlay draws it from the current settings; outside a dungeon (no team) with placeholders: four cards, a
// floor tab and a map of the usual shape, so the panels can be arranged before entering one.
overlay::Layout HudArrange::layout() const {
    TeamPanelView v = get_team_panel();
    v.card_scale = cfg().team_size / 100.0f;
    v.map_scale = cfg().minimap_size / 100.0f;
    for (int i = 0; i < 2; i++) {
        v.cards_at[i] = cfg().hud_cards_at[0] < 0 ? -1.0f : cfg().hud_cards_at[i] / 1000.0f;
        v.map_at[i] = cfg().hud_map_at[0] < 0 ? -1.0f : cfg().hud_map_at[i] / 1000.0f;
    }
    if (v.count <= 0) {
        v.count = 4;
        v.map = true;
        v.map_crop[2] = 224, v.map_crop[3] = 128;
    }
    if (v.floor <= 0) v.floor = 1;
    if (!v.map) v.map = true;
    return team_layout(v);
}

overlay::Box HudArrange::box_of(const overlay::Layout& l, int panel) const { return panel == kCards ? l.cards : l.map_group; }

// Puts the panel's top left at (x, y) (window pixels; clamped to the area), for a panel of size's width and height.
void HudArrange::move_to(int panel, float x, float y, const overlay::Box& size) {
    float f[2];
    overlay::position_of(mLayout.area, size.w, size.h, x, y, f);
    at_of(panel)[0] = int(std::lround(f[0] * 1000)), at_of(panel)[1] = int(std::lround(f[1] * 1000));
}

// A new size (percent, 50-200), keeping the panel's top left where anchor's is (an automatic panel becomes placed there).
void HudArrange::resize(int panel, int size, const overlay::Box& anchor) {
    size = std::clamp(size, 50, 200);
    if (size == size_of(panel) && at_of(panel)[0] >= 0) return;
    size_of(panel) = size;
    move_to(panel, anchor.x, anchor.y, anchor);  // (placed first, so the new size is computed with the placed panel's cap)
    const overlay::Layout l = layout();
    move_to(panel, anchor.x, anchor.y, box_of(l, panel));
}

void HudArrange::update() {
    if (mDocument == nullptr) return;
    mLayout = layout();
    for (int i = 0; i < kPanels; i++) {
        Outline& o = mOutline[i];
        const overlay::Box b = box_of(mLayout, i);
        const bool show = b.w > 0 && b.h > 0;
        o.root->SetProperty("display", show ? "block" : "none");
        o.root->SetClass("selected", i == mSelected);
        if (!show) continue;
        o.root->SetProperty("left", px(b.x - kOutset));
        o.root->SetProperty("top", px(b.y - kOutset));
        o.root->SetProperty("width", px(b.w + 2 * kOutset));
        o.root->SetProperty("height", px(b.h + 2 * kOutset));
        // (the name above the outline, or under it when the panel is at the top edge)
        o.label->SetProperty("top", b.y - mLayout.area.y < 28 ? px(b.h + 2 * kOutset + 2) : "-26dp");
    }
    // The help at the top, or at the bottom while a panel is up there, else in the middle: it never covers what is being arranged.
    bool top_used = false, bottom_used = false;
    for (int i = 0; i < kPanels; i++) {
        const overlay::Box b = box_of(mLayout, i);
        top_used |= b.w > 0 && b.y < mLayout.area.y + 80;
        bottom_used |= b.w > 0 && b.bottom() > mLayout.area.bottom() - 80;
    }
    mHelpBar->SetProperty("top", !top_used ? "16dp" : bottom_used ? px(mLayout.area.y + mLayout.area.h / 2 - 20) : "auto");
    mHelpBar->SetProperty("bottom", top_used && !bottom_used ? "16dp" : "auto");
}

bool HudArrange::handle_nav_command(Rml::Event& event, NavCommand cmd) {
    const overlay::Box b = box_of(mLayout, mSelected);
    const float step = std::max(mLayout.area.w, mLayout.area.h) * 0.02f;
    switch (cmd) {
    case NavCommand::Up: move_to(mSelected, b.x, b.y - step, b); return true;
    case NavCommand::Down: move_to(mSelected, b.x, b.y + step, b); return true;
    case NavCommand::Left: move_to(mSelected, b.x - step, b.y, b); return true;
    case NavCommand::Right: move_to(mSelected, b.x + step, b.y, b); return true;
    case NavCommand::Next: resize(mSelected, size_of(mSelected) + 10, b); return true;
    case NavCommand::Previous: resize(mSelected, size_of(mSelected) - 10, b); return true;
    case NavCommand::Confirm:  // (a gamepad's A: the other panel)
        mSelected = (mSelected + 1) % kPanels;
        play_sound(kSoundItemFocus);
        return true;
    case NavCommand::Cancel:
    case NavCommand::Menu:
        finish();
        return true;
    default: return Document::handle_nav_command(event, cmd);
    }
}

void HudArrange::finish() {
    mDrag = -1;
    if (app().settings_changed) app().settings_changed();
    if (app().save_settings) app().save_settings();
    play_sound(kSoundWindowClose);
    pop();
}

}  // namespace ui
