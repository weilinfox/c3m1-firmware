#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0
"""
Generate Drivers/BSP/LCD/lcdfont.h (1-bit column-major 6x12, 8x16, and 12x24
printable ASCII 0x20..0x7E glyph tables) from Ark Pixel Font v2026.09.01
monospaced BDF files (SIL Open Font License 1.1, Copyright (c) 2021, TakWolf).

Bit layout (matches lcd_show_char() and lcd_get_font12() in Drivers/BSP/LCD/lcd.c):
  - Column-major, left-to-right (col = 0..w-1)
  - Within each column, top-to-bottom in bytes (byte = row >> 3),
    MSB = top pixel (bit 7 - (row & 7))
  - Total byte count per glyph: w * ((h + 7) // 8)
      * asc2_1206: 6 * 2 = 12 bytes (95 * 12 = 1140 B)
      * asc2_1608: 8 * 2 = 16 bytes (95 * 16 = 1520 B)
      * asc2_2412: 12 * 3 = 36 bytes (95 * 36 = 3420 B, exact 2x upscale of 6x12)
"""

from __future__ import annotations

import argparse
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT_H = ROOT / "Drivers" / "BSP" / "LCD" / "lcdfont.h"

DEFAULT_BDF_12 = "ark-pixel-12px-monospaced-latin.bdf"
DEFAULT_BDF_16 = "ark-pixel-16px-monospaced-latin.bdf"


def parse_bdf_ascii(path: pathlib.Path, cw: int, ch: int, y_shift: int = 0) -> dict[int, list[list[int]]]:
    """Parse ASCII 0x20..0x7E from a BDF file into ch x cw 0/1 pixel grids."""
    font_asc: int | None = None
    fbbox: tuple[int, int, int, int] | None = None
    raw: dict[int, tuple[tuple[int, int, int, int], list[str]]] = {}

    in_char = False
    enc: int | None = None
    bbx: tuple[int, int, int, int] | None = None
    in_bmp = False
    rows: list[str] = []

    with path.open("r", encoding="utf-8", errors="ignore") as f:
        for line in f:
            s = line.strip()
            if s.startswith("FONTBOUNDINGBOX "):
                parts = s.split()
                fbbox = (int(parts[1]), int(parts[2]), int(parts[3]), int(parts[4]))
            elif s.startswith("FONT_ASCENT "):
                font_asc = int(s.split()[1])
            elif s.startswith("STARTCHAR "):
                in_char = True
                enc = None
                bbx = None
                in_bmp = False
                rows = []
            elif in_char and s.startswith("ENCODING "):
                enc = int(s.split()[1])
            elif in_char and s.startswith("BBX "):
                parts = s.split()
                bbx = (int(parts[1]), int(parts[2]), int(parts[3]), int(parts[4]))
            elif in_char and s == "BITMAP":
                in_bmp = True
            elif in_char and s == "ENDCHAR":
                if enc is not None and 0x20 <= enc <= 0x7E and bbx is not None:
                    raw[enc] = (bbx, list(rows))
                in_char = False
            elif in_bmp:
                rows.append(s)

    if font_asc is None:
        if fbbox is None:
            raise RuntimeError(f"Missing FONT_ASCENT and FONTBOUNDINGBOX in {path}")
        font_asc = fbbox[1] + fbbox[3]

    missing = [cp for cp in range(0x20, 0x7F) if cp not in raw]
    if missing:
        raise RuntimeError(f"Missing ASCII codepoints in {path}: {missing[:10]}")

    out: dict[int, list[list[int]]] = {}
    clipped = 0
    for cp in range(0x20, 0x7F):
        grid = [[0] * cw for _ in range(ch)]
        (w, h, xoff, yoff), rhex = raw[cp]
        top_row = font_asc - (yoff + h) + y_shift
        left_col = max(0, min(cw - w, xoff))
        for r in range(min(h, len(rhex))):
            val = int(rhex[r], 16)
            nb = len(rhex[r]) * 4
            for col in range(w):
                if (val >> (nb - 1 - col)) & 1:
                    dr = top_row + r
                    dc = left_col + col
                    if 0 <= dr < ch and 0 <= dc < cw:
                        grid[dr][dc] = 1
                    else:
                        clipped += 1
        out[cp] = grid

    if clipped != 0:
        raise RuntimeError(f"{path.name}: {clipped} clipped pixel(s) in {cw}x{ch} (y_shift={y_shift})")
    return out


def upscale_2x(grid: list[list[int]]) -> list[list[int]]:
    """Exact 2x nearest-neighbor integer upscale (6x12 -> 12x24)."""
    out: list[list[int]] = []
    for row in grid:
        doubled = [px for px in row for _ in (0, 1)]
        out.append(list(doubled))
        out.append(list(doubled))
    return out


def pack_col_major(grid: list[list[int]], cw: int, ch: int) -> bytes:
    """Pack ch x cw 0/1 grid into column-major MSB-top bytes for lcd_show_char()."""
    bpc = (ch + 7) // 8
    out = bytearray(cw * bpc)
    for col in range(cw):
        for r in range(ch):
            if grid[r][col]:
                out[col * bpc + (r >> 3)] |= (0x80 >> (r & 7))
    return bytes(out)


def preview_str(grids: dict[int, list[list[int]]], ch: int, text: str) -> str:
    lines = []
    for r in range(ch):
        lines.append(" ".join("".join("#" if px else "." for px in grids[ord(c)][r]) for c in text))
    return "\n".join(lines)


def write_header(
    out_path: pathlib.Path,
    g12: dict[int, list[list[int]]],
    g16: dict[int, list[list[int]]],
    g24: dict[int, list[list[int]]],
) -> None:
    tables = [
        ("asc2_1206", 6, 12, g12),
        ("asc2_1608", 8, 16, g16),
        ("asc2_2412", 12, 24, g24),
    ]
    total_bytes = sum(95 * cw * ((ch + 7) // 8) for _, cw, ch, _ in tables)

    with out_path.open("w", encoding="utf-8", newline="\n") as f:
        f.write("/* SPDX-License-Identifier: OFL-1.1 */\n")
        f.write("/**\n")
        f.write(" * @file        lcdfont.h\n")
        f.write(" * @brief       1-bit column-major ASCII bitmap font tables (6x12, 8x16, 12x24).\n")
        f.write(" *\n")
        f.write(" * Auto-generated by scripts/gen_ascii_font.py from Ark Pixel Font v2026.09.01\n")
        f.write(" * (ark-pixel-12px-monospaced-latin.bdf, ark-pixel-16px-monospaced-latin.bdf;\n")
        f.write(" *  12x24 is an exact 2x integer upscale of 6x12).\n")
        f.write(" *\n")
        f.write(" * Ark Pixel Font: Copyright (c) 2021, TakWolf (https://takwolf.com).\n")
        f.write(" * Licensed under the SIL Open Font License, Version 1.1 (see LICENSE-OFL).\n")
        f.write(" *\n")
        f.write(" * Encoding: printable ASCII 0x20..0x7E (95 glyphs), column-major left-to-right,\n")
        f.write(" * top-to-bottom within each column, MSB = top pixel of each 8-pixel vertical slice.\n")
        f.write(" */\n\n")
        f.write("#ifndef __LCDFONT_H\n")
        f.write("#define __LCDFONT_H\n\n")
        f.write("#include <stdint.h>\n\n")

        for name, cw, ch, grids in tables:
            stride = cw * ((ch + 7) // 8)
            f.write(f"static const uint8_t {name}[95][{stride}] = {{\n")
            for cp in range(0x20, 0x7F):
                packed = pack_col_major(grids[cp], cw, ch)
                hex_str = ", ".join(f"0x{b:02X}" for b in packed)
                ch_repr = chr(cp)
                if ch_repr == "\\":
                    ch_comment = "backslash"
                elif ch_repr == "*":
                    ch_comment = "asterisk"
                else:
                    ch_comment = f"'{ch_repr}'"
                f.write(f"    {{ {hex_str} }}, /* 0x{cp:02X} {ch_comment} */\n")
            f.write("};\n\n")

        f.write("#endif /* __LCDFONT_H */\n")

    print(f"[ascii-font] Wrote {out_path} from Ark Pixel v2026.09.01 (6x12, 8x16, 2x 12x24; {total_bytes} B total)")


def main() -> int:
    ap = argparse.ArgumentParser(description="Generate Drivers/BSP/LCD/lcdfont.h from Ark Pixel monospaced BDFs")
    ap.add_argument("--bdf-dir", type=pathlib.Path, required=True, help="Directory containing Ark Pixel 12px/16px BDF files")
    ap.add_argument("--bdf12", default=DEFAULT_BDF_12, help=f"12px BDF filename (default: {DEFAULT_BDF_12})")
    ap.add_argument("--bdf16", default=DEFAULT_BDF_16, help=f"16px BDF filename (default: {DEFAULT_BDF_16})")
    ap.add_argument("--out", type=pathlib.Path, default=OUT_H, help=f"Output header path (default: {OUT_H})")
    ap.add_argument("--preview", default="", help="Optional ASCII preview string")
    args = ap.parse_args()

    p12 = args.bdf_dir / args.bdf12
    p16 = args.bdf_dir / args.bdf16
    if not p12.is_file() or not p16.is_file():
        print(f"[ascii-font] ERROR: BDF not found: {p12} / {p16}", file=sys.stderr)
        return 1

    g12 = parse_bdf_ascii(p12, 6, 12, y_shift=0)
    g16 = parse_bdf_ascii(p16, 8, 16, y_shift=0)
    g24 = {cp: upscale_2x(g12[cp]) for cp in range(0x20, 0x7F)}

    if args.preview:
        print("=== 6x12 ===")
        print(preview_str(g12, 12, args.preview))
        print("=== 8x16 ===")
        print(preview_str(g16, 16, args.preview))

    write_header(args.out, g12, g16, g24)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
