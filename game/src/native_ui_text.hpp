#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace eos::native_ui {
using Read = std::function<bool(uint32_t, uint8_t*, std::size_t)>;
// EU normal/small font records copied from ROM-loaded RAM. Raw guest character codes are not Unicode.
struct GlyphAsset {
    std::array<uint8_t,28> record{};
    uint8_t mode=0, height=0;
    bool shadow=false;
    uint16_t code() const { return uint16_t(record[0] | record[1]<<8); }
    uint8_t advance() const { return record[2]; }
    std::array<uint8_t,144> coverage() const; // 12x12, LSB first rows; rows beyond font height are zero
};
struct GlyphAtom {
    uint32_t requested_code=0;
    int32_t x=0,y=0,advance=0;
    uint8_t colour=0;
    std::shared_ptr<const GlyphAsset> asset;
};
struct TextPage {
    std::vector<GlyphAtom> glyphs; // Completed DrawChar calls since last observed clear, in drawing order.
    bool from_clear=false, unsupported=false;
    // Observation only: other raster/icon producers and visibility still need ownership verification.
};
class GlyphAtlas {
public:
    std::shared_ptr<const GlyphAsset> lookup(const Read& read,uint32_t requested);
    void reset() { assets_.clear(); }
private:
    std::map<std::array<uint8_t,31>,std::shared_ptr<const GlyphAsset>> assets_;
};
}
