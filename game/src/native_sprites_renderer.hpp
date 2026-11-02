#pragma once
#include <cstdint>
#include <vector>
namespace eos::sprites {
struct AtlasImage {int index=0,width=0,height=0;std::vector<uint8_t> rgba;};
// Render-thread-owned native atlas. Source is borrowed only during draw; unowned slots are copied on the GPU.
class Atlas {
public:
    unsigned draw(unsigned original,const std::vector<AtlasImage>&);
    std::vector<uint8_t> read(unsigned texture,int width,int height); // diagnostic only
    void shutdown();
private:
    unsigned texture_=0,framebuffer_=0;
    void* context_=nullptr;
};
}
