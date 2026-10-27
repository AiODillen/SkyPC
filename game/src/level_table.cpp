#include "level_table.hpp"

#include <algorithm>
#include <cstring>

#include "ntr/rom.hpp"

namespace eos {

namespace {

uint32_t rd32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24; }

// What each of the nine control flags of a PKDPX block stands for: four nibbles, each the low nibble of the byte plus an
// offset. Flag 0 is "all four equal"; the others are the near-equal patterns (worked out against the game's own output).
constexpr int kPatterns[9][4] = {{0, 0, 0, 0},   {0, 1, 1, 1},   {-1, -1, 0, 0}, {-1, -1, -1, 0}, {-1, -1, 0, -1},
                                 {0, -1, -1, -1}, {0, 1, 0, 0}, {0, 0, 1, 0},   {0, 0, 0, 1}};

}  // namespace

std::vector<uint8_t> px_decompress(const uint8_t* b, size_t size) {
    std::vector<uint8_t> out;
    if (size < 0x14 || std::memcmp(b, "PKDPX", 5) != 0) return out;
    const uint8_t* flags = b + 7;
    const size_t want = rd32(b + 0x10);
    if (want == 0 || want > (1u << 20)) return out;
    size_t pos = 0x14;
    while (out.size() < want && pos < size) {
        const uint8_t cmd = b[pos++];
        for (int bit = 7; bit >= 0 && out.size() < want && pos < size; bit--) {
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
                if (pos >= size) return {};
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

bool LevelTable::load(const std::vector<uint8_t>& rom) {
    file_.clear();
    cache_.clear();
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
    for (int level = 0; level < 100; level++) t.push_back(rd32(&raw[12 * level]));  // total_exp of each level_up_entry
    return &t;
}

int LevelTable::total_exp(int species, int level) {
    if (level < 1 || level > 100) return -1;
    const std::vector<uint32_t>* t = table(species);
    return t ? int((*t)[level - 1]) : -1;
}

}  // namespace eos
