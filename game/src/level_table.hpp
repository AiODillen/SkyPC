// The monsters' level-up experience tables, read at run time from the player's own ROM (BALANCE/m_level.bin: a pack of
// SIR0 files, each a PKDPX-compressed array of 100 level_up_entry records). Nothing from it is stored in the repo.
#pragma once

#include <cstdint>
#include <map>
#include <vector>

namespace eos {

class LevelTable {
public:
    // Takes the ROM image; keeps only m_level.bin. False if the file is not there.
    bool load(const std::vector<uint8_t>& rom);
    bool loaded() const { return !file_.empty(); }
    // Total experience needed to reach `level` (1-100) for the monster species `id` (the game's monster id), or -1.
    int total_exp(int species, int level);
    // Adds what levels `from`+1 to `to` give to stats = {HP, attack, special attack, defense, special defense}.
    void add_gains(int species, int from, int to, int (&stats)[5]);

private:
    const std::vector<uint32_t>* table(int species);
    std::vector<uint8_t> file_;
    std::map<int, std::vector<uint32_t>> cache_;
    std::map<int, std::vector<uint8_t>> entries_;  // the whole level_up_entry records
};

// Decompresses a PKDPX block (the compression of the game's data files); empty on bad data. Exposed for tests.
std::vector<uint8_t> px_decompress(const uint8_t* data, size_t size);
// The same for an "AT4PX" block (the portraits' compression); empty on bad data.
std::vector<uint8_t> at4px_decompress(const uint8_t* data, size_t size);

}  // namespace eos
