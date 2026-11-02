#pragma once
#include <array>
#include <cstdint>

namespace ntr {
// Read-only, pre-compositor GL layer evidence. Texture is borrowed until the next guest frame/context change.
// Coordinates are source-layer pixels: row zero is DS/map y=0, regardless of GL's window origin.
// Encoding: RGBA8; the compositor consumes RGB as byte >> 2 (six-bit colour), with byte alpha for transparency.
struct BgLayerView {
    unsigned texture = 0;
    uint64_t serial = 0;
    int engine = 0, layer = 0, width = 0, height = 0;
    int type = -1, palette_offset = 0;
    uint32_t tile_base = 0, map_base = 0, dispcnt = 0, bgcnt = 0;
    bool enabled = false, complete = false, stable = false;
    int rows = 0, segments = 0;
    std::array<int32_t, 384> scroll{}; // x, y for each output row (y includes the output row)
};
}
