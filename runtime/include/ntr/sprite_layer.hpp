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
    uint64_t generation=0;
};
struct SpriteLayerRequest {
    unsigned texture=0;
    uint64_t serial=0;
    int engine=0, y0=0, y1=0;
    uint32_t dispcnt=0;
    std::vector<SpriteInstance> sprites;
    std::shared_ptr<const SpriteAssets> assets;
    std::array<std::array<int16_t,4>,32> affine{};
};
struct SpritePosition { int index=0, x=0, y=0; };
struct SpriteLayerReplacement {
    unsigned texture=0;
    uint64_t serial=0;
    int engine=-1;
    std::vector<SpritePosition> positions;
};
using SpriteLayerProvider=std::function<SpriteLayerReplacement(const SpriteLayerRequest&)>;
inline bool valid_replacement(const SpriteLayerRequest& q,const SpriteLayerReplacement& r) {
    if (!r.texture || r.texture==q.texture || r.serial!=q.serial || r.engine!=q.engine || r.positions.empty()) return false;
    std::array<bool,128> seen{};
    for (const auto& p:r.positions) {
        if(p.index<0 || p.index>=int(q.sprites.size()) || seen[p.index] ||
           p.x < -32768 || p.x>32767 || p.y < -32768 || p.y>32767) return false;
        seen[p.index]=true;
    }
    return true;
}
}
