#include "level_table.hpp"

#include <algorithm>
#include <cstring>

#include "ntr/rom.hpp"

namespace eos {

namespace {

uint32_t rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }

// What each of the nine control flags of a PX block stands for: four nibbles, each the low nibble of the byte plus an offset
// (flag 0 is "all four equal", the others near-equal patterns). Taken from the game's own decompressor (DecompressAtNormal,
// arm9 0x0201F5CC; its jump table runs in the opposite order, flag 8 -> first case). An earlier table here had flags 2-4 wrong:
// portraits decoded with it show noise.
constexpr int kPatterns[9][4] = {{0, 0, 0, 0},    {0, 1, 1, 1},   {0, -1, 0, 0},  {0, 0, -1, 0}, {0, 0, 0, -1},
                                 {0, -1, -1, -1}, {0, 1, 0, 0},   {0, 0, 1, 0},   {0, 0, 0, 1}};

// The PX decoder core: `flags` are the nine control bytes, the commands start at b[pos], `want` bytes are produced.
std::vector<uint8_t> px_core(const uint8_t* b, size_t size, size_t pos, size_t end, size_t want) {
    std::vector<uint8_t> out;
    const uint8_t* flags = b + 7;
    if (want == 0 || want > (1u << 20) || end > size) return out;
    while (out.size() < want && pos < end) {
        const uint8_t cmd = b[pos++];
        for (int bit = 7; bit >= 0 && out.size() < want && pos < end; bit--) {
            if ((cmd >> bit) & 1) {
                out.push_back(b[pos++]);
                continue;
            }
            const uint8_t x = b[pos++];
            const int hi = x >> 4, lo = x & 15;
            int idx = -1;
            for (int i = 0; i < 9; i++)
                if (flags[i] == hi) {
                    idx = i;
                    break;
                }
            if (idx >= 0) {
                int n[4];
                for (int i = 0; i < 4; i++) n[i] = (lo + kPatterns[idx][i]) & 15;
                out.push_back(uint8_t(n[0] << 4 | n[1]));
                out.push_back(uint8_t(n[2] << 4 | n[3]));
            } else {
                if (pos >= end) return {};
                const int back = ((lo << 8) | b[pos++]) - 0x1000;  // negative: how far back to copy from
                for (int i = 0; i < hi + 3; i++) {
                    if (out.size() < size_t(-back)) return {};
                    out.push_back(out[out.size() - size_t(-back)]);
                }
            }
        }
    }
    if (out.size() < want) return {};
    return out;
}

}  // namespace

std::vector<uint8_t> px_decompress(const uint8_t* b, size_t size) {
    if (size < 0x14 || std::memcmp(b, "PKDPX", 5) != 0) return {};
    return px_core(b, size, 0x14, size, rd32(b + 0x10));
}

// "AT4PX" (the portraits): magic, u16 compressed size at 5, flags at 7, u16 decompressed size at 0x10, data from 0x12.
std::vector<uint8_t> at4px_decompress(const uint8_t* b, size_t size) {
    if (size < 0x12 || std::memcmp(b, "AT4PX", 5) != 0) return {};
    const size_t clen = size_t(b[5]) | size_t(b[6]) << 8, want = size_t(b[0x10]) | size_t(b[0x11]) << 8;
    return px_core(b, size, 0x12, std::min(clen, size), want);
}

bool LevelTable::load(const std::vector<uint8_t>& rom) {
    file_.clear();
    cache_.clear();
    entries_.clear();
    try {
        const ntr::Rom r = ntr::Rom::from_bytes(rom);
        const auto f = r.find_file("BALANCE/m_level.bin");
        if (!f) return false;
        const auto bytes = r.fat_file(f->id);
        file_.assign(bytes.begin(), bytes.end());
    } catch (const std::exception&) {
        file_.clear();
        return false;
    }
    return !file_.empty();
}

const std::vector<uint32_t>* LevelTable::table(int species) {
    if (auto it = cache_.find(species); it != cache_.end()) return it->second.empty() ? nullptr : &it->second;
    std::vector<uint32_t>& t = cache_[species];
    const int index = species % 600 - 1;  // as the game does (GetLvlUpEntry)
    if (file_.size() < 8 || index < 0 || size_t(index) >= rd32(file_.data() + 4)) return nullptr;
    const size_t entry = 8 + 8 * size_t(index);
    if (entry + 8 > file_.size()) return nullptr;
    const size_t off = rd32(&file_[entry]), len = rd32(&file_[entry + 4]);
    if (len < 0x20 || off + len > file_.size()) return nullptr;
    const uint8_t* sir0 = &file_[off];
    if (std::memcmp(sir0, "SIR0", 4) != 0) return nullptr;
    const size_t content = rd32(sir0 + 4);  // where the SIR0 file's data starts
    if (content >= len) return nullptr;
    const std::vector<uint8_t> raw = px_decompress(sir0 + content, len - content);
    if (raw.size() < 1200) return nullptr;
    entries_[species] = raw;
    for (int level = 0; level < 100; level++) t.push_back(rd32(&raw[12 * level]));  // total_exp of each level_up_entry
    return &t;
}

int LevelTable::total_exp(int species, int level) {
    if (level < 1 || level > 100) return -1;
    const std::vector<uint32_t>* t = table(species);
    return t ? int((*t)[level - 1]) : -1;
}

void LevelTable::add_gains(int species, int from, int to, int (&stats)[5]) {
    if (!table(species)) return;
    const std::vector<uint8_t>& raw = entries_[species];
    for (int level = std::max(from, 1) + 1; level <= std::min(to, 100); level++) {  // {exp, u16 hp, u8 atk, spa, def, spd}
        const uint8_t* e = &raw[12 * size_t(level - 1)];
        stats[0] += e[4] | e[5] << 8;
        for (int i = 1; i < 5; i++) stats[i] += e[5 + i];
    }
}

}  // namespace eos
