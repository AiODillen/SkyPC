// The monsters' portraits (the 40 x 40 faces of the game's dialogue boxes), read at run time from the player's own ROM:
// FONT/kaomado.kao, a table of 40 pointers per monster id (slot 0 is the normal expression) to a 16-colour palette
// and an AT4PX-compressed 4-bit image of 5 x 5 tiles. Nothing from it is stored in the repo.
#pragma once

#include <cstdint>
#include <map>
#include <vector>

namespace eos {

constexpr int kPortraitSize = 40;

class PortraitTable {
public:
    // Takes the ROM image; keeps only kaomado.kao. False if the file is not there.
    bool load(const std::vector<uint8_t>& rom);
    bool loaded() const { return !file_.empty(); }
    // The normal portrait of the monster id as 40 x 40 RGBA bytes (opaque), or nullptr when it has none.
    const std::vector<uint8_t>* rgba(int species);

private:
    std::vector<uint8_t> file_;
    std::map<int, std::vector<uint8_t>> cache_;
};

}  // namespace eos
