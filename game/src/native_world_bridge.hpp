#pragma once
#include "native_world_renderer.hpp"
#include "native_sprites_bridge.hpp"
#include "ntr/runtime.hpp"
#include <fstream>

namespace eos::world {
class Shadow {
public:
    void frame(ntr::Runtime&, uint64_t frame, bool enabled);
    void reset();
    // Supported mode. Its passive observation stays on while a part is switched back to the original (F1 > Debug), so the part
    // can come back at once (the floor's descriptors are only seen when it loads).
    void supported(ntr::Runtime&, bool on, bool floors, bool sprites);
    ntr::BgLayerReplacement provide(ntr::Runtime&, const ntr::BgLayerRequest&);
    void shutdown() { eos::sprites::shutdown(); renderer_.shutdown(); for(auto& engine:visible_) for(auto& r:engine) r.shutdown(); reset(); }
private:
    Renderer visible_[2][4];
    std::vector<uint16_t> projected_maps_[2][4];
    uint64_t projected_generations_[2][4]{};
    Model models_[2][4];
    uint64_t provided_ = 0;
    std::string fallback_[2][4];
    Model model_;
    Renderer renderer_;
    uint64_t epoch_ = 0, scene_ = 0;
    bool active_ = false, supported_ = false, sprites_ = false;
    std::string reason_, directory_;
    std::ofstream log_;
};
}
