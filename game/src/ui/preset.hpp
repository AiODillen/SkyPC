// Adapted from Dusklight (CC0), src/dusk/ui/preset.hpp
#pragma once
#include "component.hpp"
#include "window.hpp"

#include <memory>
#include <vector>

namespace ui {

// The first-start greeting: thanks for playing, and how to report a bug (F1 > Bug dump, attach the .zip to a GitHub
// issue). Closing it marks it shown and offers the Welcome presets if they are still to be answered.
std::unique_ptr<Document> make_greeting();

class PresetWindow : public WindowSmall {
public:
    PresetWindow();

    bool focus() override;

protected:
    bool handle_nav_command(Rml::Event& event, NavCommand cmd) override;

private:
    std::vector<std::unique_ptr<Component>> mButtons;
};

}  // namespace ui
