#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0
"""
Generate Drivers/BSP/LCD/lcdfont.h (1-bit column-major 6x12, 8x16, and 12x24
printable ASCII bitmap fonts) from NotoSansCJK.ttc (Noto Sans Mono CJK SC Regular,
SIL Open Font License 1.1) via libfreetype.

Bit layout (matches lcd_show_char() and lcd_get_font12() in Drivers/BSP/LCD/lcd.c):
  - 95 printable ASCII glyphs: ' ' (0x20) .. '~' (0x7E)
  - Column-major: column c in [0 .. width-1], vertical bytes_per_col = (height + 7) // 8
  - Byte index: c * bytes_per_col + (row // 8)
  - Bit mask:   0x80 >> (row & 7)  (MSB = top pixel of each 8-row vertical slice)

Usage:
    /opt/homebrew/bin/python3 scripts/gen_ascii_font.py
"""

import ctypes
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_H = os.path.join(ROOT, "Drivers", "BSP", "LCD", "lcdfont.h")

FREETYPE_LIB = os.environ.get("C3M1_FREETYPE_LIB", "/opt/homebrew/lib/libfreetype.dylib")
FONT_TTC = os.environ.get("C3M1_FONT_TTC", os.path.expanduser("~/Library/Fonts/NotoSansCJK.ttc"))
FONT_FACE_INDEX = int(os.environ.get("C3M1_MONO_FACE_INDEX", "32"))  # Noto Sans Mono CJK SC Regular

FT_LOAD_RENDER = 1 << 2
FT_LOAD_MONOCHROME = 1 << 12
FT_LOAD_TARGET_MONO = (2 & 15) << 16

# (symbol_name, width, height, ft_pixel_size, baseline_row)
# Baselines match Core/Inc/c3m1_cjk_font.h (12px -> baseline 10, 16px -> baseline 13).
FONT_SPECS = [
    ("asc2_1206", 6, 12, 11, 10),
    ("asc2_1608", 8, 16, 14, 13),
    ("asc2_2412", 12, 24, 21, 20),
]


class FT_Vector(ctypes.Structure):
    _fields_ = [("x", ctypes.c_long), ("y", ctypes.c_long)]


class FT_Glyph_Metrics(ctypes.Structure):
    _fields_ = [
        ("width", ctypes.c_long),
        ("height", ctypes.c_long),
        ("horiBearingX", ctypes.c_long),
        ("horiBearingY", ctypes.c_long),
        ("horiAdvance", ctypes.c_long),
        ("vertBearingX", ctypes.c_long),
        ("vertBearingY", ctypes.c_long),
        ("vertAdvance", ctypes.c_long),
    ]


class FT_Bitmap(ctypes.Structure):
    _fields_ = [
        ("rows", ctypes.c_uint),
        ("width", ctypes.c_uint),
        ("pitch", ctypes.c_int),
        ("buffer", ctypes.POINTER(ctypes.c_ubyte)),
        ("num_grays", ctypes.c_ushort),
        ("pixel_mode", ctypes.c_ubyte),
        ("palette_mode", ctypes.c_ubyte),
        ("palette", ctypes.c_void_p),
    ]


class FT_GlyphSlotRec(ctypes.Structure):
    _fields_ = [
        ("library", ctypes.c_void_p),
        ("face", ctypes.c_void_p),
        ("next", ctypes.c_void_p),
        ("glyph_index", ctypes.c_uint),
        ("generic_data", ctypes.c_void_p),
        ("generic_finalizer", ctypes.c_void_p),
        ("metrics", FT_Glyph_Metrics),
        ("linearHoriAdvance", ctypes.c_long),
        ("linearVertAdvance", ctypes.c_long),
        ("advance", FT_Vector),
        ("format", ctypes.c_uint),
        ("bitmap", FT_Bitmap),
        ("bitmap_left", ctypes.c_int),
        ("bitmap_top", ctypes.c_int),
    ]


class FT_FaceRec(ctypes.Structure):
    _fields_ = [
        ("num_faces", ctypes.c_long),
        ("face_index", ctypes.c_long),
        ("face_flags", ctypes.c_long),
        ("style_flags", ctypes.c_long),
        ("num_glyphs", ctypes.c_long),
        ("family_name", ctypes.c_char_p),
        ("style_name", ctypes.c_char_p),
        ("num_fixed_sizes", ctypes.c_int),
        ("available_sizes", ctypes.c_void_p),
        ("num_charmaps", ctypes.c_int),
        ("charmaps", ctypes.c_void_p),
        ("generic_data", ctypes.c_void_p),
        ("generic_finalizer", ctypes.c_void_p),
        ("bbox_xmin", ctypes.c_long),
        ("bbox_ymin", ctypes.c_long),
        ("bbox_xmax", ctypes.c_long),
        ("bbox_ymax", ctypes.c_long),
        ("units_per_EM", ctypes.c_ushort),
        ("ascender", ctypes.c_short),
        ("descender", ctypes.c_short),
        ("height", ctypes.c_short),
        ("max_advance_width", ctypes.c_short),
        ("max_advance_height", ctypes.c_short),
        ("underline_position", ctypes.c_short),
        ("underline_thickness", ctypes.c_short),
        ("glyph", ctypes.POINTER(FT_GlyphSlotRec)),
    ]


def rasterize_glyph_col_major(ft, face, codepoint, cw, ch, px_size, baseline):
    """Render one printable ASCII glyph into column-major MSB-first 1bpp bytes."""
    bytes_per_col = (ch + 7) // 8
    canvas = [[0] * cw for _ in range(ch)]

    if codepoint != 0x20:
        assert ft.FT_Set_Pixel_Sizes(face, 0, px_size) == 0
        gidx = ft.FT_Get_Char_Index(face, ctypes.c_ulong(codepoint))
        assert gidx != 0, f"Missing glyph U+{codepoint:04X}"
        assert ft.FT_Load_Glyph(face, gidx, FT_LOAD_RENDER | FT_LOAD_MONOCHROME | FT_LOAD_TARGET_MONO) == 0

        slot = face.contents.glyph.contents
        bm = slot.bitmap
        w, h, pitch = bm.width, bm.rows, abs(bm.pitch)
        assert w <= cw and h <= ch, (
            f"Glyph U+{codepoint:04X} ({chr(codepoint)}) bitmap {w}x{h} exceeds cell {cw}x{ch}"
        )

        adv = max(slot.advance.x >> 6, w)
        ox = slot.bitmap_left + (cw - adv) // 2
        if ox + w > cw:
            ox = cw - w
        if ox < 0:
            ox = 0
        oy = baseline - slot.bitmap_top
        if oy + h > ch:
            oy = ch - h
        if oy < 0:
            oy = 0

        lit = 0
        for r in range(h):
            for c in range(w):
                if bm.buffer[r * pitch + (c >> 3)] & (0x80 >> (c & 7)):
                    canvas[oy + r][ox + c] = 1
                    lit += 1
        assert lit > 0, f"Glyph U+{codepoint:04X} ({chr(codepoint)}) rendered empty at {cw}x{ch}"

    out = bytearray(cw * bytes_per_col)
    for col in range(cw):
        for row in range(ch):
            if canvas[row][col]:
                out[col * bytes_per_col + (row >> 3)] |= 0x80 >> (row & 7)
    return bytes(out)


def comment_label(codepoint):
    ch = chr(codepoint)
    if ch == "\\":
        return "backslash"
    if ch == "*":
        return "asterisk"
    if ch == "/":
        return "slash"
    return f"'{ch}'"


def main():
    ft = ctypes.CDLL(FREETYPE_LIB)
    ft.FT_Get_Char_Index.restype = ctypes.c_uint

    ft_lib = ctypes.c_void_p()
    assert ft.FT_Init_FreeType(ctypes.byref(ft_lib)) == 0

    face = ctypes.POINTER(FT_FaceRec)()
    assert ft.FT_New_Face(ft_lib, FONT_TTC.encode(), FONT_FACE_INDEX, ctypes.byref(face)) == 0

    family = face.contents.family_name.decode("utf-8", errors="replace")
    style = face.contents.style_name.decode("utf-8", errors="replace")
    if "Noto Sans Mono" not in family:
        print(f"ERROR: Unexpected font face {FONT_FACE_INDEX}: {family} {style}", file=sys.stderr)
        sys.exit(1)

    tables = []
    total_bytes = 0
    for name, cw, ch, px_size, baseline in FONT_SPECS:
        glyphs = []
        for cp in range(0x20, 0x7F):
            bmp = rasterize_glyph_col_major(ft, face, cp, cw, ch, px_size, baseline)
            glyphs.append((cp, bmp))
            total_bytes += len(bmp)
        assert len({bmp for _, bmp in glyphs}) == len(glyphs), f"Duplicate glyph bitmaps detected in {name}"
        tables.append((name, cw, ch, glyphs))

    with open(OUT_H, "w", encoding="utf-8", newline="\n") as f:
        f.write("/* SPDX-License-Identifier: OFL-1.1 */\n")
        f.write("/**\n")
        f.write(" * @file        lcdfont.h\n")
        f.write(" * @brief       Column-major 1bpp ASCII bitmap fonts (6x12, 8x16, 12x24).\n")
        f.write(" *\n")
        f.write(" * Auto-generated by scripts/gen_ascii_font.py from:\n")
        f.write(f" *   {family} ({style})\n")
        f.write(" * Copyright 2014-2021 Adobe / Google LLC (Noto Sans CJK).\n")
        f.write(" * Licensed under the SIL Open Font License 1.1 (OFL-1.1); see LICENSE-OFL.\n")
        f.write(" */\n\n")
        f.write("#ifndef C3M1_LCDFONT_H_\n")
        f.write("#define C3M1_LCDFONT_H_\n\n")
        f.write("#include <stdint.h>\n\n")

        for name, cw, ch, glyphs in tables:
            nbytes = len(glyphs[0][1])
            f.write(f"/* {cw}x{ch} ASCII (' ' .. '~', column-major, MSB = top pixel) */\n")
            f.write(f"static const uint8_t {name}[95][{nbytes}] = {{\n")
            for idx, (cp, bmp) in enumerate(glyphs):
                hexes = ", ".join(f"0x{b:02X}" for b in bmp)
                comma = "," if idx + 1 < len(glyphs) else ""
                f.write(f"    {{ {hexes} }}{comma} /* 0x{cp:02X} {comment_label(cp)} */\n")
            f.write("};\n\n")

        f.write("#endif /* C3M1_LCDFONT_H_ */\n")

    ft.FT_Done_Face(face)
    ft.FT_Done_FreeType(ft_lib)
    print(f"[ascii-font] Wrote {OUT_H} from '{family} {style}' ({total_bytes} B total)")


if __name__ == "__main__":
    main()
