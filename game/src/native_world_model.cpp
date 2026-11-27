#include "native_world_model.hpp"
#include <algorithm>
#include <cstring>

namespace eos::world {
std::shared_ptr<const Snapshot> Model::capture(const Read& read, const Palette& ext, const ntr::BgLayerView& v,
                                             uint64_t epoch, uint64_t frame, int y0, int y1) {
    const auto reject = [&](const char* why) -> std::shared_ptr<const Snapshot> { reason_ = why; return {}; };
    if (y0 < 0 || y1 > 192 || y0 >= y1 || !v.enabled || !v.stable || v.rows != y1 || (y0 == 0 && y1 == 192 && v.segments != 1))
        return reject("inactive/incomplete layer");
    if (v.engine < 0 || v.engine > 1 || v.layer < 0 || v.layer > 3 || v.type < 0 || v.type > 1 || (v.bgcnt & 0x40))
        return reject("native source requires text tiles without mosaic");
    const int width = (v.bgcnt & 0x4000) ? 512 : 256, height = (v.bgcnt & 0x8000) ? 512 : 256;
    const bool eight = v.bgcnt & 0x80, extended = eight && (v.dispcnt & (1u << 30));
    if (extended && v.engine) return reject("engine B extended palette reader unavailable");
    if (v.width != width || v.height != height || v.type != int(eight) || v.tile_base >= 0x100000 || v.map_base >= 0x100000 ||
        v.palette_offset != (extended ? 1 + 16*(v.layer + (v.layer<2 && (v.bgcnt&0x2000) ? 2 : 0)) : 0)) return reject("inconsistent BG format/bases/palette slot");
    const int scroll_x = v.scroll[2*y0], scroll_y = v.scroll[2*y0+1] - y0;
    if (scroll_x < -512 || scroll_x > 511 || scroll_y < -512 || scroll_y > 511)
        return reject("text scroll outside hardware range");
    for (int y = y0; y < y1; ++y)
        if (v.scroll[2*y] != scroll_x || v.scroll[2*y+1] != scroll_y + y)
            return reject("scanline scroll/effect outside pilot contract");
    auto s = std::make_shared<Snapshot>();
    s->source = v; s->epoch = epoch; s->frame = frame; s->eight_bit = eight; s->extended = extended;
    s->scroll_x = scroll_x; s->scroll_y = scroll_y;
    const auto vram = [&](uint32_t offset, uint8_t* out, size_t n) {
        // Engine A BG address space wraps at 512 KiB, including global character/screen bases.
        if (v.vram && v.vram_size && !(v.vram_size & (v.vram_size - 1))) {  // (the compositor's copy: see BgLayerView::vram)
            while (n) {
                const auto at = offset & (v.vram_size - 1);
                const auto take = std::min(n, size_t(v.vram_size - at));
                std::memcpy(out, v.vram + at, take);
                offset += uint32_t(take); out += take; n -= take;
            }
            return true;
        }
        while (n) {
            const auto take = std::min(n, size_t(0x80000 - (offset & 0x7FFFF)));
            if (!read((v.engine ? 0x06200000 : 0x06000000) + (offset & 0x7FFFF), out, take)) return false;
            offset += uint32_t(take); out += take; n -= take;
        }
        return true;
    };
    std::vector<uint8_t> raw(eight ? 65536 : 32768), map(size_t(width * height / 32));
    if (!vram(v.tile_base, raw.data(), raw.size()) || !vram(v.map_base, map.data(), map.size()))
        return reject("unreadable committed tile/map data");
    for (int t = 0; t < 1024; ++t) for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) {
        const int p = t * 64 + y * 8 + x;
        const uint8_t b = raw[eight ? p : p / 2];
        s->tiles[((t / 32) * 8 + y) * 256 + (t % 32) * 8 + x] = eight ? b : uint8_t((b >> ((p & 1) * 4)) & 15);
    }
    s->map.resize(size_t(width * height / 64));
    for (int y = 0; y < height / 8; ++y) for (int x = 0; x < width / 8; ++x) {
        const int block = x / 32 + (y / 32) * (width / 256);
        const int p = block * 2048 + ((y % 32) * 32 + x % 32) * 2;
        s->map[y * (width / 8) + x] = uint16_t(map[p] | (map[p+1] << 8));
    }
    if (extended) {
        for (unsigned i = 0; i < 4096; ++i) s->palette[i] = ext((v.layer + (v.layer<2 && (v.bgcnt&0x2000) ? 2 : 0)) * 8192 + i * 2);
    } else {
        uint8_t p[512];
        if (!read(0x05000000 + v.engine * 0x400, p, sizeof p)) return reject("unreadable committed palette");
        for (unsigned i = 0; i < 256; ++i) s->palette[i] = uint16_t(p[2*i] | p[2*i+1] << 8);
    }
    const bool same_epoch = last_ && last_->epoch == epoch;
    s->tiles_generation = same_epoch ? last_->tiles_generation + (last_->tiles != s->tiles) : 1;
    s->palette_generation = same_epoch ? last_->palette_generation + (last_->palette != s->palette) : 1;
    const bool map_same = same_epoch && last_->map == s->map && last_->source.width == width && last_->source.height == height;
    s->map_generation = same_epoch ? last_->map_generation + !map_same : 1;
    reason_.clear(); last_ = s;
    return s;
}

std::array<uint8_t, 4> pixel(const Snapshot& s, int x, int y) {
    x = (x % s.source.width + s.source.width) % s.source.width;
    y = (y % s.source.height + s.source.height) % s.source.height;
    const uint16_t e = s.map[(y / 8) * (s.source.width / 8) + x / 8];
    const int t = e & 1023, px = (x & 7) ^ ((e & 0x400) ? 7 : 0), py = (y & 7) ^ ((e & 0x800) ? 7 : 0);
    const int i = s.tiles[((t / 32) * 8 + py) * 256 + (t % 32) * 8 + px];
    const int pal = s.eight_bit ? (s.extended ? (e >> 12) * 256 : 0) : (e >> 12) * 16;
    const uint16_t c = s.palette[pal + i];
    const auto channel = [](int v) { return uint8_t((v * 255 + 31) / 63); };
    return {channel((c & 31) * 2), channel(((c >> 5) & 31) * 2 + (c >> 15)), channel(((c >> 10) & 31) * 2), uint8_t(i ? 255 : 0)};
}
std::vector<uint8_t> raster(const Snapshot& s, bool viewport) {
    const int w = viewport ? 256 : s.source.width, h = viewport ? 192 : s.source.height;
    std::vector<uint8_t> out(size_t(w * h * 4));
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        const auto p = pixel(s, x + (viewport ? s.scroll_x : 0), y + (viewport ? s.scroll_y : 0));
        std::copy(p.begin(), p.end(), out.begin() + (y*w+x)*4);
    }
    return out;
}
}
