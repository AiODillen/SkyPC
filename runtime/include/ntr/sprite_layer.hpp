#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace ntr {
// Borrowed original atlas and immutable, current-segment metadata. No guest calls from providers.
struct SpriteInstance {
    int slot=0, index=0, x=0, y=0, width=0, height=0;
    std::array<uint16_t,3> attributes{};
};
struct SpriteAssets {
    std::vector<uint8_t> tiles;
    std::array<uint8_t,512> palette{};
    std::vector<uint8_t> ext_palette; // the 16 extended OBJ palettes (256 BGR555 colours each), as the renderer uploaded them
    uint64_t generation=0,palette_generation=0;
};
struct SpriteLayerRequest {
    unsigned texture=0;
    uint64_t serial=0;
    int engine=0, y0=0, y1=0, extra=0;
    uint32_t dispcnt=0;
    bool legacy_hud=false;
    std::vector<SpriteInstance> sprites;
    std::array<std::array<uint16_t,3>,128> oam{};
    std::shared_ptr<const SpriteAssets> assets;
    std::array<std::array<int16_t,4>,32> affine{};
};
struct SpritePosition { int index=0, x=0, y=0; };
struct SpriteLayerReplacement {
    unsigned texture=0;
    uint64_t serial=0;
    int engine=-1;
    std::vector<SpritePosition> positions;
    std::vector<int> suppress;
    // Current-pass draw on the existing OBJ target/depth buffer, after original sprites. No guest calls.
    std::function<void()> draw;
};
using SpriteLayerProvider=std::function<SpriteLayerReplacement(const SpriteLayerRequest&)>;
inline bool valid_replacement(const SpriteLayerRequest& q,const SpriteLayerReplacement& r) {
    if(r.serial!=q.serial || r.engine!=q.engine)return false;
    if(r.draw) {if(r.suppress.size()>128)return false;}
    else if(!r.suppress.empty())return false;
    if(!r.draw && (!r.texture || r.positions.empty()))return false;
    if(r.texture==q.texture || (!r.texture && !r.positions.empty()))return false;
    std::array<bool,128> seen{};
    for (const auto& p:r.positions) {
        if(p.index<0 || p.index>=int(q.sprites.size()) || seen[p.index] ||
           p.x < -32768 || p.x>32767 || p.y < -32768 || p.y>32767) return false;
        seen[p.index]=true;
    }
    for(int index:r.suppress){if(index<0 || index>=int(q.sprites.size()) || seen[index])return false;seen[index]=true;}
    return true;
}
}
