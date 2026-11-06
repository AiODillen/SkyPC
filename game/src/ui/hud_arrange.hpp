// "Arrange dungeon HUD" (Settings > Interface): the player drags the team cards and the map (with its floor tab) anywhere on the
// window and resizes them. Outlines over the live HUD (or placeholders outside a dungeon); positions go to display.hud_cards_at /
// display.hud_map_at and sizes to display.team_size / display.minimap_size, applied live and saved when done.
#pragma once

#include "document.hpp"

#include "../overlay_layout.hpp"

namespace ui {

class HudArrange : public Document {
public:
    HudArrange();
    ~HudArrange() override;

    void show() override;
    void hide(bool close) override;
    void update() override;
    bool focus() override;

protected:
    bool handle_nav_command(Rml::Event& event, NavCommand cmd) override;

private:
    enum { kCards, kMap, kPanels };
    struct Outline {
        Rml::Element *root, *label, *grip;
    } mOutline[kPanels] = {};
    Rml::Element *mHelpBar = nullptr, *mHelp = nullptr;
    int mSelected = kCards;
    int mDrag = -1;        // the panel being dragged with the mouse, -1: none
    bool mResize = false;  // the drag started on the corner: resizing
    float mStartX = 0, mStartY = 0;
    overlay::Box mStartBox;
    int mStartSize = 100;
    overlay::Layout mLayout;  // as last drawn (the outlines' boxes)

    overlay::Layout layout() const;
    overlay::Box box_of(const overlay::Layout& l, int panel) const;
    void move_to(int panel, float x, float y, const overlay::Box& size);
    void resize(int panel, int size, const overlay::Box& anchor);
    void finish();
};

}  // namespace ui
