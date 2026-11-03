#pragma once
#include <RmlUi/Core/Element.h>
#include <algorithm>
#include <cstdint>
#include <string>

namespace ui {
// Port-style wait/caret decorations use the immutable game frame, including while presenting interpolated frames.
// Application documents retain their ordinary wall-clock transitions and loading animations.
inline void apply_game_animations(Rml::Element* root, uint64_t frame) {
    Rml::ElementList elements;
    root->QuerySelectorAll(elements, ".dlg-more, .kb-sel, .kb-ibeam");
    const float caret = frame%60 <= 33 ? 1.0f : frame%60 < 36 ? (36-float(frame%60))/3 :
                        frame%60 <= 57 ? 0.0f : (float(frame%60)-57)/3;
    const float p = float(frame%66 <= 33 ? frame%66 : 66-frame%66)/33;
    const float ease = p < 0.5f ? 4*p*p*p : 1-4*(1-p)*(1-p)*(1-p);
    for (auto* element : elements) {
        const float opacity = element->IsClassSet("dlg-more") ? (frame%32 < 16 ? 1.0f : 0.0f) :
                              element->IsClassSet("kb-sel") ? 1-0.3f*ease : std::clamp(caret,0.0f,1.0f);
        element->SetProperty("opacity",std::to_string(opacity));
    }
    if (auto* arrow = root->GetElementById("native-dlg-next")) {
        const float t = float(frame%48 <= 24 ? frame%48 : 48-frame%48)/24;
        const float bob = 4*(t < 0.5f ? 2*t*t : 1-2*(1-t)*(1-t));
        arrow->SetProperty("transform","translateY("+std::to_string(bob)+"dp)");
    }
}
}
