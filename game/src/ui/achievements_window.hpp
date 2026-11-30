// Adapted from Dusklight (CC0), src/dusk/ui/achievements.hpp: F1 > Achievements, one tab per category.
#pragma once

#include "window.hpp"

#include "../achievements.hpp"

#include <vector>

namespace ui {

class AchievementsWindow : public Window {
public:
    AchievementsWindow();
    void update() override;

private:
    void update_total();
    std::vector<eos::ach::Entry> mSnapshot;
    Rml::Element* mTotalEl = nullptr;
};

}  // namespace ui
