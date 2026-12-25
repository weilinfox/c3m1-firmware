#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0
"""
Generate Core/Inc/c3m1_cjk_font.h (2-bit anti-aliased 16x16 & 12x12 CJK/Kana subset font)
from Core/Src/c3m1_i18n.c using NotoSansCJK.ttc (SC / HK / JP Regular faces) via libfreetype.

Usage:
    /opt/homebrew/bin/python3 scripts/gen_cjk_font.py
"""

import ctypes
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
I18N_C = os.path.join(ROOT, "Core", "Src", "c3m1_i18n.c")
OUT_H = os.path.join(ROOT, "Core", "Inc", "c3m1_cjk_font.h")

FREETYPE_LIB = os.environ.get("C3M1_FREETYPE_LIB", "/opt/homebrew/lib/libfreetype.dylib")
FONT_TTC = os.environ.get("C3M1_FONT_TTC", os.path.expanduser("~/Library/Fonts/NotoSansCJK.ttc"))

# Verified face indices inside NotoSansCJK.ttc:
#   27 = Noto Sans CJK SC Regular
#   29 = Noto Sans CJK HK Regular
#   25 = Noto Sans CJK JP Regular
VARIANT_FACES = {
    0: ("SC", 27),
    1: ("HK", 29),
    2: ("JP", 25),
}

FT_LOAD_RENDER = 1 << 2
FT_LOAD_TARGET_NORMAL = 0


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


def parse_i18n_strings(path):
    """Return dict: str_id -> [en, zh_cn, zh_hk, ja], plus native language names."""
    src = open(path, encoding="utf-8").read()
    table = {}
    for m in re.finditer(
        r"\[(STR_[A-Z0-9_]+)\]\s*=\s*\{\s*\"([^\"]*)\"\s*,\s*\"([^\"]*)\"\s*,\s*\"([^\"]*)\"\s*,\s*\"([^\"]*)\"\s*\}",
        src,
    ):
        table[m.group(1)] = [m.group(2), m.group(3), m.group(4), m.group(5)]
    natives = re.findall(
        r"\"([^\"]+)\"",
        src.split("s_lang_native[C3M1_LANG_COUNT]")[1].split("};")[0],
    )
    return table, natives


def rasterize_glyph_2bpp(ft, face, cp, size):
    """Render codepoint into size x size 2-bit-per-pixel packed bytes (MSB-first, 4 px/byte)."""
    # Slight pixel-size tuning so Noto Sans CJK fills 16x16 / 12x12 cleanly without clipping
    px_size = 14 if size == 16 else 11
    baseline = 13 if size == 16 else 10
    assert ft.FT_Set_Pixel_Sizes(face, 0, px_size) == 0
    gidx = ft.FT_Get_Char_Index(face, ctypes.c_ulong(cp))
    assert gidx != 0, f"Missing glyph U+{cp:04X} ({chr(cp)})"
    assert ft.FT_Load_Glyph(face, gidx, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) == 0

    slot = face.contents.glyph.contents
    bm = slot.bitmap
    w, h = bm.width, bm.rows
    pitch = abs(bm.pitch)

    canvas = [[0] * size for _ in range(size)]
    # Horizontally center based on bitmap width / bearing, vertically place on baseline
    adv = max(slot.advance.x >> 6, w)
    ox = slot.bitmap_left + (size - adv) // 2
    if ox + w > size:
        ox = size - w
    if ox < 0:
        ox = 0
    oy = baseline - slot.bitmap_top
    if oy + h > size:
        oy = size - h
    if oy < 0:
        oy = 0

    for ry in range(h):
        dy = oy + ry
        if 0 <= dy < size:
            for rx in range(w):
                dx = ox + rx
                if 0 <= dx < size:
                    v = bm.buffer[ry * pitch + rx]
                    # 4-level quantization with slight gamma boost for dark-background legibility
                    if v >= 180:
                        q = 3
                    elif v >= 100:
                        q = 2
                    elif v >= 42:
                        q = 1
                    else:
                        q = 0
                    canvas[dy][dx] = q

    out = bytearray()
    for ry in range(size):
        for rx in range(0, size, 4):
            b = (
                (canvas[ry][rx] << 6)
                | (canvas[ry][rx + 1] << 4)
                | (canvas[ry][rx + 2] << 2)
                | canvas[ry][rx + 3]
            )
            out.append(b)
    return bytes(out), canvas


def collect_needed_chars(table, natives):
    """Collect (variant, cp) needed for 16px and 12px sizes."""
    need16 = set()
    need12 = set()

    # Native language names are rendered at 16px in ALL languages (use their own regional variant)
    native_var = [None, 0, 1, 2]
    for lang_idx, s in enumerate(natives):
        v = native_var[lang_idx]
        if v is None:
            continue
        for ch in s:
            if ord(ch) >= 0x80:
                need16.add((v, ord(ch)))

    for sid, vals in table.items():
        is_12 = (
            sid.startswith("STR_HINT_")
            or sid.startswith("STR_FT_")
            or sid.endswith("_SUB")
        )
        both_12_and_16 = sid in (
            "STR_VAL_OFF",
            "STR_VAL_CNT_STOCK",
            "STR_VAL_CNT_WL",
        )
        targets = (need16, need12) if both_12_and_16 else ((need12,) if is_12 else (need16,))
        for target in targets:
            for lang_idx, var in ((1, 0), (2, 1), (3, 2)):
                for ch in vals[lang_idx]:
                    if ord(ch) >= 0x80:
                        target.add((var, ord(ch)))
    return need16, need12


def build_dedup_table(ft, faces, needed, size):
    """Build sorted list of (key, bytes): store primary needed variant as fallback (var=0),
    and emit explicit var=1/2 override only when another needed variant differs."""
    by_cp = {}
    for var, cp in needed:
        by_cp.setdefault(cp, set()).add(var)

    entries = []
    previews = {}
    for cp in sorted(by_cp.keys()):
        vars_needed = sorted(by_cp[cp])
        primary_var = vars_needed[0]
        base_bmp, base_cv = rasterize_glyph_2bpp(ft, faces[primary_var], cp, size)
        entries.append((cp, base_bmp))  # default slot (key = cp)
        if size == 16 and chr(cp) in ("體", "設", "選", "鏡", "直"):
            previews[(primary_var, chr(cp))] = base_cv
        for var in vars_needed[1:]:
            vbmp, vcv = rasterize_glyph_2bpp(ft, faces[var], cp, size)
            if vbmp != base_bmp:
                entries.append(((var << 24) | cp, vbmp))
                if size == 16 and chr(cp) in ("體", "設", "選", "鏡", "直"):
                    previews[(var, chr(cp))] = vcv
    entries.sort(key=lambda x: x[0])
    return entries, previews


def text_px(s, size):
    aw = 6 if size == 12 else 8
    cw = 12 if size == 12 else 16
    return sum(aw if ord(c) < 0x80 else cw for c in s)


def verify_layout(table, natives):
    """Verify pixel budgets for headers, rows, popups, and footers across all 4 languages."""
    lang_names = ["EN", "zh-CN", "zh-HK", "ja"]
    # 1. Page headers: title @ x=8 (16px) vs hint right-aligned @ x=314 (12px)
    titles = [
        "STR_TITLE_MAIN", "STR_TITLE_HDR", "STR_TITLE_COLOR", "STR_TITLE_ISO", "STR_TITLE_LENS",
        "STR_TITLE_ASSIST", "STR_TITLE_CONTROL", "STR_TITLE_CAMERA",
    ]
    min_hdr_gap = 999
    for l in range(4):
        hw = text_px(table["STR_HINT_NAV"][l], 12)
        hx = 314 - hw
        for t in titles:
            tw = text_px(table[t][l], 16)
            gap = hx - (8 + tw)
            min_hdr_gap = min(min_hdr_gap, gap)
            assert gap >= 8, f"Header overlap [{lang_names[l]}] {t}='{table[t][l]}' ({tw}px) vs hint ({hw}px): gap={gap}"

    # 2. Item rows: label @ x=24 vs worst value right-aligned @ x=304
    item_max_val = {
        "STR_ITEM_EXP_MODE": ["M"],
        "STR_ITEM_COLOR_MODE": ["STR_VAL_COLOR", "STR_VAL_CANDY", "STR_VAL_CANDY2", "STR_VAL_CLEAR", "STR_VAL_BW", "STR_VAL_BW_HC", "STR_VAL_BW_RED"],
        "STR_ITEM_SD_LUT": ["STR_VAL_OFF", "STR_VAL_NONE", "WARM FILM 15CHR"],
        "STR_ITEM_LUT_STRENGTH": ["100%"],
        "STR_ITEM_DRIVE_MODE": ["STR_VAL_SINGLE", "STR_VAL_BURST", "STR_VAL_AEB_3F"],
        "STR_ITEM_SAVE_MODE": ["DNG+JPG"],
        "STR_ITEM_SHUTTER_DIAL": ["STR_VAL_DIAL_MARKED", "STR_VAL_DIAL_RELATIVE"],
        "STR_ITEM_HDR_MODE": ["STR_VAL_OFF", "16B 4F"],
        "STR_ITEM_JSR_MODE": ["STR_VAL_OFF", "30F"],
        "STR_ITEM_WB_MODE": ["STR_VAL_AUTO", "6500K"],
        "STR_ITEM_EV_COMP": ["-2.0EV"],
        "STR_ITEM_METER_MODE": ["STR_VAL_METER_STD", "STR_VAL_METER_CENTER", "STR_VAL_METER_HIGHLIGHT"],
        "STR_ITEM_MAX_ISO": ["3200"],
        "STR_ITEM_MIN_SHT": ["1/100"],
        "STR_ITEM_LENS_PROFILE": ["STR_VAL_CUSTOM", "C3M1 6mm F1.6"],
        "STR_ITEM_LENS_FOCAL": ["STR_VAL_OFF", "500mm"],
        "STR_ITEM_LENS_APERTURE": ["F32.0"],
        "STR_ITEM_LENS_DIST": ["-0.200"],
        "STR_ITEM_LENS_VIG": ["+2.50"],
        "STR_ITEM_LENS_CENTER": ["-64,-64"],
        "STR_ITEM_INCAM_DIST": ["STR_VAL_OFF", "STR_VAL_ON"],
        "STR_ITEM_HIGH_ISO_NR": ["STR_VAL_OFF", "STR_VAL_ON"],
        "STR_ITEM_ANTI_ALIAS": ["STR_VAL_OFF", "STR_VAL_ON"],
        "STR_ITEM_FLICKER": ["50HZ", "STR_VAL_OFF"],
        "STR_ITEM_FOCUS_AID":  ["STR_VAL_FOCUS_PEAKING", "STR_VAL_FOCUS_PRISM_S", "STR_VAL_FOCUS_PRISM_L", "STR_VAL_OFF"],
        "STR_ITEM_PEAK_COLOR": ["STR_VAL_PEAK_RED", "STR_VAL_PEAK_YELLOW", "STR_VAL_PEAK_WHITE", "STR_VAL_PEAK_BLUE"],
        "STR_ITEM_HISTOGRAM": ["STR_VAL_OFF", "STR_VAL_ON"],
        "STR_ITEM_GRID": ["STR_VAL_OFF", "STR_VAL_ON"],
        "STR_ITEM_LUT_PREVIEW": ["STR_VAL_OFF", "STR_VAL_ON"],
        "STR_ITEM_LANGUAGE": natives,
        "STR_ITEM_BAT_DISP": ["STR_VAL_BAT_VOLTAGE", "STR_VAL_BAT_PERCENT"],
        "STR_ITEM_FILM_LEVER": ["STR_VAL_OFF", "STR_VAL_ON"],
        "STR_ITEM_AUTO_SLEEP": ["STR_VAL_MIN_25", "STR_VAL_OFF"],
        "STR_ITEM_BOOT_CLOCK": ["STR_VAL_OFF", "STR_VAL_ON"],
        "STR_ITEM_PB_SKIP_BRK": ["STR_VAL_OFF", "STR_VAL_ON"],
        "STR_ITEM_DEL_HDR_BRK": ["STR_VAL_OFF", "STR_VAL_ON"],
        "STR_ITEM_FORMAT_SD": [">"],
        "STR_ITEM_CNT_FORMAT": ["STR_VAL_CNT_STOCK", "STR_VAL_CNT_WL"],
        "STR_ITEM_DEBUG_INFO": ["STR_VAL_OFF", "STR_VAL_ON"],
        "STR_ITEM_SD_INFO": [">"],
        "STR_ITEM_FW_UPDATE": [">"],
        "STR_ITEM_SWD_LINK": [">"],
        "STR_ITEM_SUB_HDR": ["H16x30 >", "16B 4F >", "OFF_ARROW"],
        "STR_ITEM_SUB_COLOR": ["COLOR_ARROW", "WARM FILM 15CHR >"],
        "STR_ITEM_SUB_ISO": [">"],
        "STR_ITEM_SUB_LENS": [">"],
        "STR_ITEM_SUB_ASSIST": [">"],
        "STR_ITEM_SUB_CONTROL": [">"],
        "STR_ITEM_SUB_CAMERA": [">"],
        "STR_ITEM_EXIT": ["STR_VAL_BACK"],
    }
    min_row_gap = 999
    for l in range(4):
        for item, vlist in item_max_val.items():
            lw = text_px(table[item][l], 16)
            for v in vlist:
                if v == "OFF_ARROW":
                    vs = table["STR_VAL_OFF"][l] + " >"
                elif v == "COLOR_ARROW":
                    vs = max((table[k][l] + " >" for k in ("STR_VAL_COLOR", "STR_VAL_CANDY", "STR_VAL_CANDY2", "STR_VAL_CLEAR", "STR_VAL_BW", "STR_VAL_BW_HC", "STR_VAL_BW_RED")),
                             key=lambda s: text_px(s, 16))
                else:
                    vs = table[v][l] if v in table else v
                vw = text_px(vs, 16)
                gap = (304 - vw) - (24 + lw)
                min_row_gap = min(min_row_gap, gap)
                assert gap >= 12, f"Row overlap [{lang_names[l]}] {item}='{table[item][l]}' ({lw}px) + '{vs}' ({vw}px): gap={gap}"

    # 3. Dialogs, popup hints, footers, confirm buttons, system info, center popup & clock UI
    for l in range(4):
        for sid in table:
            if sid.startswith("STR_DLG_") and sid.endswith("_TITLE"):
                w = text_px(table[sid][l], 16)
                assert w <= 264, f"Dialog title overflow [{lang_names[l]}] {sid}: {w}px > 264px"
            if sid.startswith("STR_DLG_") and sid.endswith("_SUB"):
                w = text_px(table[sid][l], 12)
                assert w <= 264, f"Dialog sub overflow [{lang_names[l]}] {sid}: {w}px > 264px"
            if sid.startswith("STR_HINT_"):
                w = text_px(table[sid][l], 12)
                assert w <= 276, f"Hint overflow [{lang_names[l]}] {sid}: {w}px > 276px"
            if sid.startswith("STR_FT_") or sid in ("STR_VAL_CNT_STOCK", "STR_VAL_CNT_WL"):
                w = text_px(table[sid][l], 12)
                assert w <= 108, f"Footer overflow [{lang_names[l]}] {sid}: {w}px > 108px"

        # Header hint cap (164px) & Clock/Info headers
        for h_sid in ("STR_HINT_NAV", "STR_HINT_INFO_BACK", "STR_HINT_CLK_HDR_NEXT", "STR_HINT_CLK_HDR_DONE"):
            hw = text_px(table[h_sid][l], 12)
            assert hw <= 164, f"Header hint overflow [{lang_names[l]}] {h_sid}: {hw}px > 164px"
        for t_sid, h_sid in (
            ("STR_ITEM_SD_INFO", "STR_HINT_INFO_BACK"),
            ("STR_CLK_SET_DATE", "STR_HINT_CLK_HDR_NEXT"),
            ("STR_CLK_SET_TIME", "STR_HINT_CLK_HDR_DONE"),
        ):
            gap = (314 - text_px(table[h_sid][l], 12)) - (8 + text_px(table[t_sid][l], 16))
            min_hdr_gap = min(min_hdr_gap, gap)
            assert gap >= 8, f"Header overlap [{lang_names[l]}] {t_sid} vs {h_sid}: gap={gap}"

        # Confirm NO / YES buttons (83px wide)
        for btn_sid in ("STR_VAL_NO", "STR_VAL_YES"):
            bw = text_px(table[btn_sid][l], 16)
            assert bw <= 83, f"Confirm button overflow [{lang_names[l]}] {btn_sid}: {bw}px > 83px"

        # Optical center axis labels (248px max)
        for ax_sid in ("STR_CTR_AXIS_X", "STR_CTR_AXIS_Y"):
            aw = text_px(f"> {table[ax_sid][l]}: -64 px", 16)
            assert aw <= 248, f"Center axis overflow [{lang_names[l]}] {ax_sid}: {aw}px > 248px"

        # CAMERA INFO worst-case composed lines (296px max)
        info_samples = [
            f"{table['STR_INFO_FS'][l]} {table['STR_INFO_UNFORMATTED'][l]}",
            f"{table['STR_INFO_SD_BUS'][l]} 24.0 MHz (FB) DMA2",
            f"{table['STR_INFO_SD_TOTAL'][l]} 128000 MB",
            f"{table['STR_INFO_SHUTTER'][l]} #65534 ({table['STR_VAL_CNT_WL'][l]} 1023)",
            f"{table['STR_INFO_BATTERY'][l]} 4.20V (100%)",
        ]
        for line in info_samples:
            iw = text_px(line, 16)
            assert iw <= 296, f"CAMERA INFO overflow [{lang_names[l]}] '{line}': {iw}px > 296px"

        # Clock UI box labels (59px min box) & context lines (320px)
        for clk_sid, max_bw in (
            ("STR_CLK_YEAR", 75), ("STR_CLK_MON", 59), ("STR_CLK_DAY", 59),
            ("STR_CLK_HOUR", 64), ("STR_CLK_MIN", 64), ("STR_CLK_SEC", 64),
        ):
            cw = text_px(table[clk_sid][l], 16)
            assert cw <= max_bw, f"Clock label overflow [{lang_names[l]}] {clk_sid}: {cw}px > {max_bw}px"

    print(f"[layout] ALL 4 languages verified: min_hdr_gap={min_hdr_gap}px, min_row_gap={min_row_gap}px, 0 overlaps")


def write_header(entries16, entries12):
    total_bytes = len(entries16) * (4 + 64) + len(entries12) * (4 + 36)
    with open(OUT_H, "w", encoding="utf-8") as f:
        f.write("/* SPDX-License-Identifier: OFL-1.1 */\n")
        f.write("/* Auto-generated by scripts/gen_cjk_font.py from NotoSansCJK.ttc (SC/HK/JP Regular)\n")
        f.write(" * Copyright 2014-2021 Adobe / Google LLC (Noto Sans CJK).\n")
        f.write(" * Licensed under the SIL Open Font License 1.1 (OFL-1.1); see LICENSE-OFL. */\n")
        f.write("#ifndef C3M1_CJK_FONT_H_\n#define C3M1_CJK_FONT_H_\n\n")
        f.write("#ifndef C3M1_UI_TEXT_IMPL_\n")
        f.write("#error \"c3m1_cjk_font.h may only be included by Core/Src/c3m1_ui_text.c\"\n")
        f.write("#endif\n\n#include <stdint.h>\n\n")
        f.write(f"#define C3M1_CJK16_COUNT {len(entries16)}UL\n")
        f.write(f"#define C3M1_CJK12_COUNT {len(entries12)}UL\n\n")

        f.write("static const uint32_t s_cjk16_keys[C3M1_CJK16_COUNT] = {\n")
        for i, (k, _) in enumerate(entries16):
            sep = "," if i + 1 < len(entries16) else ""
            if i % 8 == 0:
                f.write("    ")
            f.write(f"0x{k:08X}UL{sep} ")
            if i % 8 == 7 or i + 1 == len(entries16):
                f.write("\n")
        f.write("};\n\n")

        f.write("static const uint8_t s_cjk16_bits[C3M1_CJK16_COUNT][64] = {\n")
        for k, bmp in entries16:
            var, cp = k >> 24, k & 0xFFFFFF
            hexes = ",".join(f"0x{b:02X}" for b in bmp)
            f.write(f"    {{ {hexes} }}, /* v{var} U+{cp:04X} {chr(cp)} */\n")
        f.write("};\n\n")

        f.write("static const uint32_t s_cjk12_keys[C3M1_CJK12_COUNT] = {\n")
        for i, (k, _) in enumerate(entries12):
            sep = "," if i + 1 < len(entries12) else ""
            if i % 8 == 0:
                f.write("    ")
            f.write(f"0x{k:08X}UL{sep} ")
            if i % 8 == 7 or i + 1 == len(entries12):
                f.write("\n")
        f.write("};\n\n")

        f.write("static const uint8_t s_cjk12_bits[C3M1_CJK12_COUNT][36] = {\n")
        for k, bmp in entries12:
            var, cp = k >> 24, k & 0xFFFFFF
            hexes = ",".join(f"0x{b:02X}" for b in bmp)
            f.write(f"    {{ {hexes} }}, /* v{var} U+{cp:04X} {chr(cp)} */\n")
        f.write("};\n\n#endif /* C3M1_CJK_FONT_H_ */\n")
    print(f"[font] Wrote {OUT_H}: 16px={len(entries16)} glyphs, 12px={len(entries12)} glyphs, total={total_bytes} B ({total_bytes/1024:.1f} KB)")


def check_coverage(table, natives, header_path):
    """Font-free CI check: verify layout budgets and that every needed non-ASCII glyph exists in c3m1_cjk_font.h."""
    verify_layout(table, natives)
    need16, need12 = collect_needed_chars(table, natives)
    src = open(header_path, encoding="utf-8").read()

    def parse_keys(arr_name):
        m = re.search(rf"{arr_name}\s*\[[^\]]*\]\s*=\s*\{{([^}}]*)\}};", src, re.S)
        assert m, f"Could not find {arr_name} in {header_path}"
        keys = [int(x, 16) for x in re.findall(r"0x([0-9A-Fa-f]+)UL", m.group(1))]
        assert keys == sorted(set(keys)), f"{arr_name} is not strictly sorted/unique (binary search will fail)"
        return keys

    keys16 = parse_keys("s_cjk16_keys")
    keys12 = parse_keys("s_cjk12_keys")
    cps16 = {k & 0xFFFFFF for k in keys16}
    cps12 = {k & 0xFFFFFF for k in keys12}

    miss16 = sorted({cp for _, cp in need16 if cp not in cps16})
    miss12 = sorted({cp for _, cp in need12 if cp not in cps12})
    if miss16 or miss12:
        if miss16:
            chars = " ".join(f"U+{cp:04X}({chr(cp)})" for cp in miss16)
            print(f"ERROR: Missing 16px glyphs in {header_path}: {chars}", file=sys.stderr)
        if miss12:
            chars = " ".join(f"U+{cp:04X}({chr(cp)})" for cp in miss12)
            print(f"ERROR: Missing 12px glyphs in {header_path}: {chars}", file=sys.stderr)
        sys.exit(1)

    print(
        f"[check] CJK font coverage OK: "
        f"16px={len({cp for _, cp in need16})}/{len(keys16)} glyphs, "
        f"12px={len({cp for _, cp in need12})}/{len(keys12)} glyphs"
    )


def main():
    table, natives = parse_i18n_strings(I18N_C)
    if "--check-coverage" in sys.argv[1:]:
        check_coverage(table, natives, OUT_H)
        return
    verify_layout(table, natives)

    ft = ctypes.CDLL(FREETYPE_LIB)
    ft.FT_Get_Char_Index.restype = ctypes.c_uint
    ft_lib = ctypes.c_void_p()
    assert ft.FT_Init_FreeType(ctypes.byref(ft_lib)) == 0

    faces = {}
    for var, (name, idx) in VARIANT_FACES.items():
        face = ctypes.POINTER(FT_FaceRec)()
        assert ft.FT_New_Face(ft_lib, FONT_TTC.encode(), idx, ctypes.byref(face)) == 0
        faces[var] = face

    need16, need12 = collect_needed_chars(table, natives)
    entries16, previews = build_dedup_table(ft, faces, need16, 16)
    entries12, _ = build_dedup_table(ft, faces, need12, 12)
    write_header(entries16, entries12)

    shades = " .+#"
    for (var, ch), cv in sorted(previews.items())[:4]:
        print(f"--- Preview {VARIANT_FACES[var][0]} '{ch}' (16x16 2bpp) ---")
        for row in cv:
            print("  " + "".join(shades[v] for v in row))

    for face in faces.values():
        ft.FT_Done_Face(face)
    ft.FT_Done_FreeType(ft_lib)


if __name__ == "__main__":
    main()
