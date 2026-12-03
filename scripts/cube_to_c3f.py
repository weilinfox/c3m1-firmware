#!/usr/bin/env python3
"""
Convert a standard .cube 3D LUT (DaVinci Resolve / Lightroom / Photoshop, any grid size)
into a C3M1 SD-card external LUT (.c3f v1, 9x9x9 RGB8, 2224 bytes, CRC-32 protected).

Usage:
    python3 scripts/cube_to_c3f.py input.cube output.c3f [--name "KODAK 2383"]
    python3 scripts/cube_to_c3f.py --identity identity.c3f [--name "IDENTITY"]
    python3 scripts/cube_to_c3f.py --verify output.c3f

Copy generated .c3f files to /LUTS/ on your C3M1 SD card (filenames <= 15 ASCII chars, e.g. kodak2383.c3f).
"""

import argparse
import os
import struct
import sys
import zlib

C3F_MAGIC = b"C3F1"
C3F_VERSION = 1
C3F_GRID = 9
C3F_DATA_BYTES = C3F_GRID * C3F_GRID * C3F_GRID * 3
C3F_FILE_SIZE = 32 + C3F_DATA_BYTES + 1 + 4  # 2224 B


def clamp01(x: float) -> float:
    return 0.0 if x < 0.0 else (1.0 if x > 1.0 else x)


def parse_cube(path: str):
    title = ""
    size = 0
    domain_min = [0.0, 0.0, 0.0]
    domain_max = [1.0, 1.0, 1.0]
    data = []

    with open(path, "r", encoding="utf-8", errors="ignore") as f:
        for raw in f:
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            parts = line.split()
            kw = parts[0].upper()
            if kw == "TITLE":
                title = line[5:].strip().strip('"').strip("'")
            elif kw == "LUT_3D_SIZE":
                size = int(parts[1])
            elif kw == "LUT_1D_SIZE":
                raise ValueError("1D .cube LUTs are not supported directly; export a 3D .cube LUT.")
            elif kw == "DOMAIN_MIN":
                domain_min = [float(parts[1]), float(parts[2]), float(parts[3])]
            elif kw == "DOMAIN_MAX":
                domain_max = [float(parts[1]), float(parts[2]), float(parts[3])]
            else:
                try:
                    r, g, b = float(parts[0]), float(parts[1]), float(parts[2])
                    data.append((r, g, b))
                except (ValueError, IndexError):
                    continue

    if size < 2:
        raise ValueError(f"Invalid or missing LUT_3D_SIZE in {path}")
    expected = size * size * size
    if len(data) != expected:
        raise ValueError(f"Expected {expected} RGB triplets for {size}^3 LUT, got {len(data)}")
    return title, size, domain_min, domain_max, data


def sample_trilinear(data, n: int, r: float, g: float, b: float):
    fr = clamp01(r) * (n - 1)
    fg = clamp01(g) * (n - 1)
    fb = clamp01(b) * (n - 1)
    r0 = min(int(fr), n - 2)
    g0 = min(int(fg), n - 2)
    b0 = min(int(fb), n - 2)
    dr, dg, db = fr - r0, fg - g0, fb - b0

    def at(ri, gi, bi):
        return data[(bi * n + gi) * n + ri]

    c000 = at(r0,     g0,     b0)
    c100 = at(r0 + 1, g0,     b0)
    c010 = at(r0,     g0 + 1, b0)
    c110 = at(r0 + 1, g0 + 1, b0)
    c001 = at(r0,     g0,     b0 + 1)
    c101 = at(r0 + 1, g0,     b0 + 1)
    c011 = at(r0,     g0 + 1, b0 + 1)
    c111 = at(r0 + 1, g0 + 1, b0 + 1)

    out = []
    for ch in range(3):
        c00 = c000[ch] * (1.0 - dr) + c100[ch] * dr
        c10 = c010[ch] * (1.0 - dr) + c110[ch] * dr
        c01 = c001[ch] * (1.0 - dr) + c101[ch] * dr
        c11 = c011[ch] * (1.0 - dr) + c111[ch] * dr
        c0 = c00 * (1.0 - dg) + c10 * dg
        c1 = c01 * (1.0 - dg) + c11 * dg
        out.append(clamp01(c0 * (1.0 - db) + c1 * db))
    return tuple(out)


def pack_c3f(lut_bytes: bytes, display_name: str, flags: int = 0) -> bytes:
    assert len(lut_bytes) == C3F_DATA_BYTES
    clean = "".join(c for c in display_name if 0x20 <= ord(c) <= 0x7E).strip()[:15]
    name_raw = clean.encode("ascii").ljust(16, b"\x00")
    hdr = struct.pack("<4sBBBB16s8s", C3F_MAGIC, C3F_VERSION, C3F_GRID, flags, 0, name_raw, b"\x00" * 8)
    body = hdr + lut_bytes + b"\x00"
    crc = zlib.crc32(body) & 0xFFFFFFFF
    blob = body + struct.pack("<I", crc)
    assert len(blob) == C3F_FILE_SIZE
    return blob


def verify_c3f(path: str):
    blob = open(path, "rb").read()
    if len(blob) != C3F_FILE_SIZE:
        raise ValueError(f"Bad file size {len(blob)} (expected {C3F_FILE_SIZE})")
    magic, ver, grid, flags, res0, name_raw, _ = struct.unpack("<4sBBBB16s8s", blob[:32])
    crc_file = struct.unpack("<I", blob[-4:])[0]
    crc_calc = zlib.crc32(blob[:-4]) & 0xFFFFFFFF
    if magic != C3F_MAGIC or ver != C3F_VERSION or grid != C3F_GRID:
        raise ValueError(f"Bad header: magic={magic!r} ver={ver} grid={grid}")
    if crc_file != crc_calc:
        raise ValueError(f"CRC mismatch: file=0x{crc_file:08X} calc=0x{crc_calc:08X}")
    name = name_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace")
    print(f"[OK] {path}: C3F v{ver} {grid}x{grid}x{grid} | name='{name}' | flags=0x{flags:02X} | CRC32=0x{crc_file:08X} ({len(blob)} B)")


def main():
    ap = argparse.ArgumentParser(description="Convert .cube 3D LUT to C3M1 .c3f (9x9x9 RGB8)")
    ap.add_argument("inputs", nargs="*", help="[input.cube] output.c3f")
    ap.add_argument("--name", default="", help="Display name shown in camera menu (<= 15 ASCII chars)")
    ap.add_argument("--identity", action="store_true", help="Generate a neutral 9x9x9 identity .c3f")
    ap.add_argument("--verify", action="store_true", help="Verify an existing .c3f file")
    args = ap.parse_args()

    if args.verify:
        if len(args.inputs) != 1:
            ap.error("--verify expects 1 .c3f file")
        verify_c3f(args.inputs[0])
        return

    if args.identity:
        if len(args.inputs) != 1:
            ap.error("--identity expects 1 output .c3f path")
        out_path = args.inputs[0]
        buf = bytearray()
        for bi in range(C3F_GRID):
            for gi in range(C3F_GRID):
                for ri in range(C3F_GRID):
                    buf.append(int(round(ri * 255.0 / (C3F_GRID - 1))))
                    buf.append(int(round(gi * 255.0 / (C3F_GRID - 1))))
                    buf.append(int(round(bi * 255.0 / (C3F_GRID - 1))))
        name = args.name or "IDENTITY"
        blob = pack_c3f(bytes(buf), name)
        with open(out_path, "wb") as f:
            f.write(blob)
        verify_c3f(out_path)
        return

    if len(args.inputs) != 2:
        ap.error("Expected: input.cube output.c3f")
    in_path, out_path = args.inputs
    title, size, dmin, dmax, data = parse_cube(in_path)
    span = [max(dmax[i] - dmin[i], 1e-6) for i in range(3)]

    buf = bytearray()
    is_mono = True
    for bi in range(C3F_GRID):
        bf = (bi / (C3F_GRID - 1) - dmin[2]) / span[2]
        for gi in range(C3F_GRID):
            gf = (gi / (C3F_GRID - 1) - dmin[1]) / span[1]
            for ri in range(C3F_GRID):
                rf = (ri / (C3F_GRID - 1) - dmin[0]) / span[0]
                or_, og_, ob_ = sample_trilinear(data, size, rf, gf, bf)
                r8 = int(round(or_ * 255.0))
                g8 = int(round(og_ * 255.0))
                b8 = int(round(ob_ * 255.0))
                if max(abs(r8 - g8), abs(g8 - b8)) > 2:
                    is_mono = False
                buf.extend((r8, g8, b8))

    stem = os.path.splitext(os.path.basename(out_path))[0]
    name = args.name or title or stem
    flags = 0x01 if is_mono else 0x00
    blob = pack_c3f(bytes(buf), name, flags)
    with open(out_path, "wb") as f:
        f.write(blob)
    if len(os.path.basename(out_path)) > 15:
        print(f"[WARN] Filename '{os.path.basename(out_path)}' > 15 chars; shorten before copying to SD /LUTS/!", file=sys.stderr)
    verify_c3f(out_path)


if __name__ == "__main__":
    main()
