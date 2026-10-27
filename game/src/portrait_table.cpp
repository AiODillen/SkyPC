#include "portrait_table.hpp"

#include <cstring>

#include "level_table.hpp"
#include "ntr/rom.hpp"

namespace eos {

namespace {

uint32_t rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }

constexpr size_t kEntriesPerMonster = 40, kPaletteBytes = 48;

}  // namespace

bool PortraitTable::load(const std::vector<uint8_t>& rom) {
    file_.clear();
    cache_.clear();
    try {
        const ntr::Rom r = ntr::Rom::from_bytes(rom);
        const auto f = r.find_file("FONT/kaomado.kao");
        if (!f) return false;
        const auto bytes = r.fat_file(f->id);
        file_.assign(bytes.begin(), bytes.end());
    } catch (const std::exception&) {
        file_.clear();
        return false;
    }
    return !file_.empty();
}

const std::vector<uint8_t>* PortraitTable::rgba(int species) {
    if (auto it = cache_.find(species); it != cache_.end()) return it->second.empty() ? nullptr : &it->second;
    std::vector<uint8_t>& out = cache_[species];
    if (species < 1 || size_t(species + 1) * kEntriesPerMonster * 4 > file_.size()) return nullptr;
    const size_t ptr = rd32(&file_[size_t(species) * kEntriesPerMonster * 4]);  // slot 0: the normal expression
    if (ptr == 0 || ptr + kPaletteBytes + 0x12 > file_.size()) return nullptr;
    const uint8_t* pal = &file_[ptr];
    const std::vector<uint8_t> tiles = at4px_decompress(pal + kPaletteBytes, file_.size() - ptr - kPaletteBytes);
    if (tiles.size() < 25 * 32) return nullptr;
    out.assign(size_t(kPortraitSize) * kPortraitSize * 4, 255);
    for (int tile = 0; tile < 25; tile++) {
        const int tx = tile % 5, ty = tile / 5;
        for (int y = 0; y < 8; y++) {
            for (int x = 0; x < 8; x++) {
                const uint8_t v = tiles[size_t(tile) * 32 + size_t(y) * 4 + size_t(x) / 2];
                const int c = (x % 2 == 0) ? (v & 15) : (v >> 4);
                uint8_t* px = &out[(size_t(ty * 8 + y) * kPortraitSize + size_t(tx * 8 + x)) * 4];
                px[0] = pal[c * 3], px[1] = pal[c * 3 + 1], px[2] = pal[c * 3 + 2];
            }
        }
    }
    return &out;
}

}  // namespace eos
