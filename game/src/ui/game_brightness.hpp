#pragma once

#include <RmlUi/Core/Element.h>
#include <algorithm>
#include <cstdint>
#include <string>

namespace ui {
struct GameBrightness {
    float amount = 0;
    bool white = false;
    float white_level = 1.0f;
    static GameBrightness from_register(uint16_t value, float white_level = 1.0f) {
        const unsigned mode = value >> 14;
        return {mode == 1 || mode == 2 ? std::min(16, int(value & 31)) / 16.0f : 0.0f, mode == 1, white_level};
    }
};

// Transform premultiplied RGB while preserving coverage. Reducing opacity instead reveals the world through panels.
// Inverting before/after brightness implements the white fade: 1 - (1 - colour) * (1 - amount).
inline void apply_game_brightness(Rml::Element* element, GameBrightness brightness) {
    const float amount = std::clamp(brightness.amount, 0.0f, 1.0f);
    if (amount == 0) {
        element->RemoveProperty("filter");
        return;
    }
    if (!brightness.white) {
        element->SetProperty("filter", "brightness(" + std::to_string(1.0f - amount) + ")");
        return;
    }
    // invert(v) maps x to x*(1-2v)+v. These bounded parameters give colour*(1-amount)+white_level*amount.
    const float white = std::clamp(brightness.white_level, 0.75f, 1.0f);
    const float invert = 1.0f - amount*(1.0f-white);
    const float scale = (1.0f-amount)/(2.0f*invert-1.0f);
    element->SetProperty("filter", "invert(1) brightness(" + std::to_string(scale) + ") invert(" + std::to_string(invert) + ")");
}
} // namespace ui
