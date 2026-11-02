#pragma once
#include "native_world_renderer.hpp"
#include "ntr/runtime.hpp"
#include <fstream>

namespace eos::world {
class Shadow {
public:
    void frame(ntr::Runtime&, uint64_t frame, bool enabled);
    void reset();
    void shutdown() { renderer_.shutdown(); reset(); }
private:
    Model model_;
    Renderer renderer_;
    uint64_t epoch_ = 0, scene_ = 0;
    bool active_ = false;
    std::string reason_, directory_;
    std::ofstream log_;
};
}
