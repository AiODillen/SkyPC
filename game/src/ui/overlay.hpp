// Adapted from Dusklight (CC0), src/dusk/ui/overlay.hpp. Only its toasts and the "open the menu" hint are kept (the
// FPS counter, shader progress, speedrun timer and mods list belong to Dusklight's own features).
#pragma once

#include "document.hpp"

#include <chrono>

namespace ui {

class Overlay : public Document {
public:
    Overlay();

    void show() override;
    void update() override;

protected:
    bool handle_nav_command(Rml::Event& event, NavCommand cmd) override;

private:
    void update_team_panel();
    void update_controls();

    Rml::Element* mTeamPanel = nullptr;  // the dungeon team panel (see TeamPanelView), made when first needed
    struct TeamCard {
        Rml::Element *root, *portrait, *name, *level, *hp_text, *hp_fill, *xp_bar, *xp_fill;
        eos::PortraitKey portrait_key; // The exact asset/transform the element shows now.
    } mTeamCards[4] = {};
    Rml::Element* mTeamCardsBox = nullptr;  // the cards, top left
    Rml::Element* mTeamFloor = nullptr;     // over the map: the dungeon floor ("B1F"), in place of the game's HUD line
    Rml::Element* mTeamMap = nullptr;       // the dungeon map, bottom left
    Rml::Element* mTeamMapImage = nullptr;  // the whole map image in it, moved and clipped to the floor's part
    Rml::Element* mTeamMapLeader = nullptr;  // the blinking leader icon over it (the game's own is a sprite, not in the image)
    Rml::Element* mWheel = nullptr;         // L held: the moves around the leader (TeamPanelView::wheel)
    std::string mWheelRml;
    Rml::Element* mTurn = nullptr;          // the co-op turn pill, top centre (TeamPanelView::turn)
    std::string mTurnRml;
    Rml::Element* mTracker = nullptr;       // the dungeon menu's mission tracker, right column (TeamPanelView::tracker_*)
    std::string mTrackerRml;                // what it shows now
    Rml::Element* mControls = nullptr;  // the controls overlay (see ControlsView), made when first shown
    struct ControlsButton {
        Rml::Element *root, *key, *pad;
    } mControlsButtons[kDsButtons] = {};
    Rml::Element *mControlsTouch = nullptr, *mControlsFooter = nullptr;
    Rml::Element* mCurrentToast = nullptr;
    Rml::Element* mMenuNotification = nullptr;
    clock::time_point mCurrentToastStartTime;
    clock::time_point mMenuNotificationStartTime;
};

}  // namespace ui
