#pragma once
#include "native_sprites.hpp"
#include "ntr/sprite_layer.hpp"
#include <set>
#include <atomic>
namespace eos::sprites {
extern std::atomic<int> smoothing;  // 0 off (nearest), 1 sharp, 2 pixel-art (EPX corners + sharp blend)
struct NativeSprite {
    uint64_t group=0;
    unsigned fragment=0;
    int original=-1,x=0,y=0,width=0,height=0;
    float rank=0;
    bool owned_palette=false;
    Attributes attributes{};
    std::array<int16_t,4> affine{};
    std::vector<uint8_t> rgba;
};
struct NativeScene {
    int extra=0;
    std::vector<NativeSprite> sprites;
    std::vector<int> suppress;
};
// Native geometry uses dynamic vertex data/atlas, without OAM slots or packed coordinates.
class Pass {
public:
    bool prepare(const NativeScene&);
    void draw(const NativeScene&);
    void shutdown();
private:
    unsigned program_=0,vao_=0,buffer_=0,texture_=0;
    void* context_=nullptr;
    const NativeScene* prepared_=nullptr;
    int vertices_=0;
};
NativeScene build_scene(Journal&,const ntr::SpriteLayerRequest&,const std::array<Attributes,256>&,const std::set<uint32_t>& neutral_palettes={});
}
