#pragma once
#include "ntr/bg_layer.hpp"
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace eos::world {
using Read = std::function<bool(uint32_t, uint8_t*, size_t)>;
using Palette = std::function<uint16_t(uint32_t)>;
struct Snapshot {
    uint64_t epoch = 0, frame = 0, tiles_generation = 0, palette_generation = 0, map_generation = 0;
    ntr::BgLayerView source; // texture is borrowed only for the immediate comparison; assets below are owned
    int scroll_x = 0, scroll_y = 0;
    bool eight_bit = false, extended = false;
    std::vector<uint16_t> map; // logical row-major 8x8 cells, independent of DS screen-block storage
    // Unwrapped (scene_project, a picture wider than the hardware map holds): `map` is map_cols x (source height / 8) cells whose
    // column 0 is source x origin_x; x does not repeat (ntr::BgLayerReplacement::unwrapped).
    bool unwrapped = false;
    int map_cols = 0, origin_x = 0;
    int map_width() const { return unwrapped ? map_cols * 8 : source.width; }
    std::array<uint8_t, 65536> tiles{}; // 1024 decoded index tiles in a 32x32 tile atlas
    std::array<uint16_t, 4096> palette{};
};
class Model {
public:
    // Rows [y0, y1) of the frame: one compositor segment (another register changed mid-frame); this layer's scroll must be
    // uniform within it.
    std::shared_ptr<const Snapshot> capture(const Read&, const Palette&, const ntr::BgLayerView&, uint64_t epoch, uint64_t frame,
                                            int y0 = 0, int y1 = 192);
    const std::string& reason() const { return reason_; }
    void reset() { last_.reset(); reason_.clear(); }
private:
    std::shared_ptr<const Snapshot> last_;
    std::string reason_;
};
// Independent CPU oracle, also used by synthetic tests. RGBA8 uses the pre-compositor's six-bit colour encoding.
std::array<uint8_t, 4> pixel(const Snapshot&, int x, int y);
std::vector<uint8_t> raster(const Snapshot&, bool viewport);
}
