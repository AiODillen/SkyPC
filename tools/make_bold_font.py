#!/usr/bin/env python3
"""Make game/ui/res/fonts/Jersey10-Bold.ttf from Jersey10-Regular.ttf (both SIL OFL 1.1, no reserved font name).

Jersey 10 has no bold face and RmlUi does not embolden, so bold text (settings labels, the talk box name tag, toast titles) rendered
regular. This is the classic pixel-font bold: every outline is overlapped with a copy one font pixel (75 of 1400 units; stems are two
pixels) to the right and every advance grows by that pixel. Overlapping contours with the same direction fill as their union. Glyph
hinting programs are dropped (their point indices no longer fit). Developer tool, needs fontTools (pip install fonttools):
    python3 tools/make_bold_font.py
"""
from pathlib import Path

from fontTools.ttLib import TTFont

ROOT = Path(__file__).resolve().parent.parent
FONTS = ROOT / "game/ui/res/fonts"
PIXEL = 75


def main() -> None:
    font = TTFont(FONTS / "Jersey10-Regular.ttf")
    glyf, hmtx = font["glyf"], font["hmtx"]
    for name in font.getGlyphOrder():
        glyph = glyf[name]
        advance, lsb = hmtx[name]
        if glyph.numberOfContours > 0:
            coords, ends, flags = glyph.getCoordinates(glyf)
            shifted = coords.copy()
            shifted.translate((PIXEL, 0))
            joined = coords.copy()
            joined.extend(shifted)  # (GlyphCoordinates + adds point-wise)
            glyph.coordinates = joined
            glyph.endPtsOfContours = list(ends) + [e + len(coords) for e in ends]
            glyph.flags = bytearray(flags) + bytearray(flags)
            glyph.numberOfContours *= 2
            if hasattr(glyph, "program"):
                glyph.program.fromBytecode(b"")
            glyph.recalcBounds(glyf)
        elif glyph.isComposite() and hasattr(glyph, "program"):
            glyph.program.fromBytecode(b"")
        hmtx[name] = (advance + PIXEL if advance else 0, lsb)

    os2 = font["OS/2"]
    os2.usWeightClass = 700
    os2.fsSelection = (os2.fsSelection | 0x20) & ~0x40  # bold, not regular
    font["head"].macStyle |= 1
    for record in font["name"].names:
        text = record.toUnicode()
        replaced = {2: "Bold", 3: text.replace("Regular", "Bold"), 4: "Jersey 10 Bold", 6: "Jersey10-Bold"}.get(record.nameID)
        if replaced is not None:
            record.string = replaced
    font.save(FONTS / "Jersey10-Bold.ttf")


if __name__ == "__main__":
    main()
