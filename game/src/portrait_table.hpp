// The monsters' portraits (the 40 x 40 faces of the game's dialogue boxes), read at run time from the player's own ROM:
// FONT/kaomado.kao, 20 interleaved normal/flipped expression pairs per monster id, pointing to a 16-colour palette
// and an AT4PX-compressed 4-bit image of 5 x 5 tiles. Nothing from it is stored in the repo.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace eos {

constexpr int kPortraitSize = 40;

// Resolved ROM asset and final pixel transform. Request/layout flags are deliberately not texture identities.
struct PortraitKey {
    int species = 0, expression = 0;
    bool asset_flip = false, hardware_flip = false;
    auto operator<=>(const PortraitKey&) const = default;
    uint32_t texture_id() const;
    static std::optional<PortraitKey> from_texture_id(uint32_t id);
};

class PortraitTable {
public:
    // Takes the ROM image; keeps only kaomado.kao. False if the file is not there.
    bool load(const std::vector<uint8_t>& rom);
    // Also used by synthetic format tests. Copies bytes and invalidates every cached result, including failures.
    bool load_kao(std::span<const uint8_t> bytes);
    bool loaded() const { return !file_.empty(); }
    // The normal portrait, with the game's species inheritance, as 40 x 40 opaque RGBA; nullptr when absent/invalid.
    const std::vector<uint8_t>* rgba(int species);
    // Same search order as EU LoadPortrait: requested expression across species, species-600, ...;
    // only then expression 0 if allowed. Never substitutes a different expression implicitly.
    std::optional<PortraitKey> resolve(int species, int expression, bool try_flip, bool allow_default) const;
    const std::vector<uint8_t>* rgba(const PortraitKey& key);

private:
    std::vector<uint8_t> file_;
    size_t table_end_ = 0;
    std::map<PortraitKey, std::vector<uint8_t>> cache_;
    std::optional<std::pair<size_t, size_t>> region(int species, int expression, bool flipped) const;
};

}  // namespace eos
