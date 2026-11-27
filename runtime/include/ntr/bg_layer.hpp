#pragma once
#include <array>
#include <cstdint>
#include <functional>

namespace ntr {
// Read-only, pre-compositor GL layer evidence. Texture is borrowed until the next guest frame/context change.
// Coordinates are source-layer pixels: row zero is DS/map y=0, regardless of GL's window origin.
// Encoding: RGBA8; the compositor consumes RGB as byte >> 2 (six-bit colour), with byte alpha for transparency.
enum class BgLayerEncoding { SixBitRgbAlpha };
struct BgLayerView {
    BgLayerEncoding encoding = BgLayerEncoding::SixBitRgbAlpha;
    unsigned texture = 0;
    uint64_t serial = 0;
    int engine = 0, layer = 0, width = 0, height = 0;
    int type = -1, palette_offset = 0;
    uint32_t tile_base = 0, map_base = 0, dispcnt = 0, bgcnt = 0;
    bool enabled = false, complete = false, stable = false;
    int rows = 0, segments = 0;
    std::array<int32_t, 384> scroll{}; // x, y for each output row (y includes the output row)
    // The engine's BG VRAM as the compositor last uploaded it (borrowed, valid during the request; null: not known yet). Live guest
    // VRAM can be ahead of it: a section is composited before the writes since the last scanline are uploaded.
    const uint8_t* vram = nullptr;
    uint32_t vram_size = 0;
};
// Called on the rendering thread for the current segment, before composition. No guest calls allowed.
// The borrowed result must survive this composition; returning {} keeps the original source.
struct BgLayerRequest { BgLayerView source; int y0 = 0, y1 = 0; };
struct BgLayerReplacement {
    unsigned texture = 0;
    uint64_t serial = 0;
    int engine = -1, layer = -1, width = 0, height = 0;
    BgLayerEncoding encoding = BgLayerEncoding::SixBitRgbAlpha;
    // Unwrapped (wider than the hardware map): texture column 0 is source x `origin_x` and x does not repeat, so a wide
    // picture can show more than the 512-pixel hardware map holds. Text-mode layers with one x scroll for all rows only.
    bool unwrapped = false;
    int origin_x = 0;
};
using BgLayerProvider = std::function<BgLayerReplacement(const BgLayerRequest&)>;
inline bool valid_replacement(const BgLayerRequest& q, const BgLayerReplacement& r) {
    return r.encoding == q.source.encoding && r.texture && r.texture != q.source.texture && r.serial == q.source.serial &&
        r.engine == q.source.engine && r.layer == q.source.layer &&
        (r.unwrapped ? r.width > 0 && r.width <= 4096 && q.source.type >= 0 && q.source.type < 2 : r.width == q.source.width) &&
        r.height == q.source.height;
}
}
