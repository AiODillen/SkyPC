#include "portrait_table.hpp"

#include <algorithm>
#include <limits>

#include "level_table.hpp"
#include "ntr/rom.hpp"

namespace eos {

namespace {

uint32_t rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }
uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

constexpr size_t kEntriesPerMonster = 40, kPaletteBytes = 48;

}  // namespace

bool PortraitTable::load(const std::vector<uint8_t>& rom) {
    load_kao({});
    try {
        const ntr::Rom r = ntr::Rom::from_bytes(rom);
        const auto f = r.find_file("FONT/kaomado.kao");
        if (!f) return false;
        const auto bytes = r.fat_file(f->id);
        return load_kao(bytes);
    } catch (const std::exception&) {
        load_kao({});
        return false;
    }
}

uint32_t PortraitKey::texture_id() const {
    if (species < 1 || species > 32767 || expression < 0 || expression >= 20) return 0;
    return uint32_t(species) | (uint32_t(expression) << 16) | (uint32_t(asset_flip) << 21)
        | (uint32_t(hardware_flip) << 22);
}

std::optional<PortraitKey> PortraitKey::from_texture_id(uint32_t id) {
    PortraitKey key{int(id & 0xFFFF), int((id >> 16) & 31), bool(id & (1u << 21)), bool(id & (1u << 22))};
    if (!key.texture_id() || key.texture_id() != id) return {};
    return key;
}

bool PortraitTable::load_kao(std::span<const uint8_t> bytes) {
    file_.clear(); cache_.clear(); table_end_ = 0;
    // Species 0 is an unused 160-byte header. The first positive offset bounds the pointer table.
    if (bytes.size() < 164) return false;
    size_t end = bytes.size();
    for (size_t at = 160; at + 4 <= end; at += 4) {
        const uint32_t raw = rd32(bytes.data()+at);
        if (raw && raw <= uint32_t(std::numeric_limits<int32_t>::max())) {
            end = raw;
            break;
        }
    }
    if (end < 320 || end >= bytes.size() || end % (kEntriesPerMonster*4)) return false;
    file_.assign(bytes.begin(), bytes.end()); table_end_ = end;
    return true;
}

std::optional<std::pair<size_t, size_t>> PortraitTable::region(int species, int expression, bool flipped) const {
    if (species < 1 || species > 32767 || expression < 0 || expression >= 20) return {};
    const size_t entry = (size_t(species)*kEntriesPerMonster + size_t(expression)*2 + unsigned(flipped))*4;
    // The next signed offset is the end boundary, even if its asset is absent (negative).
    if (entry + 8 > table_end_) return {};
    const uint32_t start = rd32(file_.data()+entry), raw_end = rd32(file_.data()+entry+4);
    const uint32_t end = raw_end & 0x80000000u ? 0u-raw_end : raw_end;
    if (!start || start > uint32_t(std::numeric_limits<int32_t>::max()) || start < table_end_
        || end < start || end > file_.size() || end-start < kPaletteBytes+0x12) return {};
    return std::pair{size_t(start), size_t(end-start)};
}

std::optional<PortraitKey> PortraitTable::resolve(int species, int expression, bool try_flip, bool allow_default) const {
    if (species < 1 || species > 32767 || expression < 0 || expression >= 20) return {};
    for (int pass = 0; pass < (allow_default && expression != 0 ? 2 : 1); ++pass) {
        const int emotion = pass ? 0 : expression;
        for (int id = species; id > 0; id -= 600) {
            // A nonnegative flip pointer means the guest selects it, even if malformed: fail closed on decode.
            const size_t at = (size_t(id)*kEntriesPerMonster + size_t(emotion)*2+1)*4;
            if (at+4 > table_end_) continue;
            const bool has_flip = !(rd32(file_.data()+at) & 0x80000000u);
            const bool asset_flip = try_flip && has_flip;
            const uint32_t start = rd32(file_.data()+(asset_flip ? at : at-4));
            if (start && start <= uint32_t(std::numeric_limits<int32_t>::max()))
                return PortraitKey{id,emotion,asset_flip,try_flip && !has_flip};
        }
    }
    return {};
}

const std::vector<uint8_t>* PortraitTable::rgba(int species) {
    const auto key = resolve(species,0,false,false);
    return key ? rgba(*key) : nullptr;
}

const std::vector<uint8_t>* PortraitTable::rgba(const PortraitKey& key) {
    if (!key.texture_id()) return nullptr;
    const auto bounds = region(key.species,key.expression,key.asset_flip);
    if (!bounds) return nullptr;
    if (auto it = cache_.find(key); it != cache_.end()) return it->second.empty() ? nullptr : &it->second;
    std::vector<uint8_t>& out = cache_[key];
    const auto [ptr,length] = *bounds;
    const uint8_t* pal = &file_[ptr];
    const uint8_t* px = pal+kPaletteBytes;
    if (rd16(px+5) < 0x12 || rd16(px+5) > length-kPaletteBytes || rd16(px+0x10) != 800) return nullptr;
    const std::vector<uint8_t> tiles = at4px_decompress(pal + kPaletteBytes, length - kPaletteBytes);
    if (tiles.size() != 25 * 32) return nullptr;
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
    if (key.hardware_flip) {
        for (int y = 0; y < kPortraitSize; ++y)
            for (int x = 0; x < kPortraitSize/2; ++x)
                for (int c = 0; c < 4; ++c)
                    std::swap(out[(y*kPortraitSize+x)*4+c], out[(y*kPortraitSize+kPortraitSize-1-x)*4+c]);
    }
    return &out;
}

}  // namespace eos
