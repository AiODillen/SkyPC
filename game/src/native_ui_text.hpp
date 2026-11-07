#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace eos::native_ui {
using Read = std::function<bool(uint32_t, uint8_t*, std::size_t)>;
bool stack_colour(const Read& read,uint32_t stack,uint8_t& colour); // EU main RAM or the game's 16 KiB DTCM task stacks.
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
    uint32_t ordinal=0;
    uint32_t requested_code=0;
    int32_t x=0,y=0,advance=0;
    uint8_t colour=0;
    std::shared_ptr<const GlyphAsset> asset;
};
struct IconAsset {
    uint8_t width=0,height=0;
    std::vector<uint8_t> pixels; // Linear palette indices; includes zero writes, not a transparency mask.
};
struct IconAtom {
    uint32_t ordinal=0,index=0;
    int32_t x=0,y=0,advance=0;
    std::shared_ptr<const IconAsset> asset;
};
// Horizontal separator of the alert box (EU 02026034, US sub_02025D50): `colour` at y, shadow colour 0x13 at y+1.
struct RuleAtom {
    uint32_t ordinal=0;
    int32_t x=0,y=0,width=0;
    uint8_t colour=0;
};
struct TextPage {
    std::vector<GlyphAtom> glyphs; // Completed DrawChar calls since last observed clear, in drawing order.
    std::vector<IconAtom> icons; // Ordinals preserve ordering across both producer types.
    std::vector<RuleAtom> rules; // alert box group separators
    bool from_clear=false, unsupported=false;
    size_t column_glyphs=0, column_icons=0; // glyphs/icons drawn before a column left of all earlier text began (0: none; Model::record_glyph)
    // DS pixels scrolled up since the last glyph (Model::scroll): a talk box scrolls its finished page out of the top after the key
    // press, row by row, before the next page prints; the glyphs left are the page's tail (game_ui slides the whole page instead).
    int scrolled=0;
    // Observation only: other raster/icon producers and visibility still need ownership verification.
};
class IconAtlas {
public:
    std::shared_ptr<const IconAsset> lookup(const Read& read,uint32_t index);
    void reset() {assets_.clear();}
private:
    std::map<std::vector<uint8_t>,std::shared_ptr<const IconAsset>> assets_;
};
class GlyphAtlas {
public:
    std::shared_ptr<const GlyphAsset> lookup(const Read& read,uint32_t requested);
    void reset() { assets_.clear(); }
private:
    std::map<std::array<uint8_t,31>,std::shared_ptr<const GlyphAsset>> assets_;
};
}
