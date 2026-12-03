#!/usr/bin/env python3
"""
Convert a standard .cube 3D LUT or generate a C3M1 SD-card external LUT (.c3f):
  - v1 (2,224 B): 9x9x9 RGB8 3D LUT for color grading (and toned/creative monochrome)
  - v2 (  292 B): Dedicated Monochrome (skips color CCM + custom linear RGB weights + 256-entry 1D tone curve)

Usage:
    # Convert a color 3D .cube to v1 .c3f (2224 B):
    python3 scripts/cube_to_c3f.py input.cube output.c3f [--name "CANDY"]

    # Extract a v2 Dedicated Monochrome .c3f (292 B) from a monochrome .cube:
    python3 scripts/cube_to_c3f.py --mono bw_input.cube output.c3f [--name "MONO"]

    # Generate a parametric v2 Dedicated Monochrome .c3f (292 B):
    python3 scripts/cube_to_c3f.py --mono output.c3f --filter orange --curve filmic --name "SILVER"
    python3 scripts/cube_to_c3f.py --mono output.c3f --weights 146,107,3 --contrast 1.25 --name "STREET"

    # Generate an identity v1 .c3f or verify any v1/v2 .c3f:
    python3 scripts/cube_to_c3f.py --identity identity.c3f [--name "IDENTITY"]
    python3 scripts/cube_to_c3f.py --verify output.c3f

Copy generated .c3f files to /LUTS/ on your C3M1 SD card (filenames <= 15 ASCII chars, e.g. silver.c3f).
"""

import argparse
import math
import os
import struct
import sys
import zlib

C3F_MAGIC = b"C3F1"
C3F_VERSION = 1
C3F_VERSION_MONO = 2
C3F_GRID = 9
C3F_MONO_GRID = 1
C3F_DATA_BYTES = C3F_GRID * C3F_GRID * C3F_GRID * 3  # 2187 B
C3F_MONO_BYTES = 256
C3F_FILE_SIZE = 32 + C3F_DATA_BYTES + 1 + 4          # 2224 B
C3F_MONO_FILE_SIZE = 32 + C3F_MONO_BYTES + 4         # 292 B

C3F_FLAG_MONO = 0x01
C3F_FLAG_MONO_DEDIC = 0x02

# Built-in optical filter weight presets (linear RGB, summing strictly to 256)
MONO_FILTER_PRESETS = {
    "neutral":    (64,  174, 18),  # G-heavy high-SNR panchromatic (matches C3M1 built-in B&W)
    "yellow":     (115, 138, 3),   # Yellow #8: mild sky darkening, natural skin
    "orange":     (146, 107, 3),   # Orange #21: classic street / architecture / bright skin
    "red":        (168, 80,  8),   # Red #25A: dramatic dark skies & foliage contrast
    "green":      (44,  196, 16),  # Green #11: lush foliage separation, classic portrait skin
    "blue":       (16,  80,  160), # Blue #47: atmospheric haze / antique orthochromatic look
    "green-pure": (0,   256, 0),   # Pure green channel: maximum OV7725 SNR
}


def clamp01(x: float) -> float:
    return 0.0 if x < 0.0 else (1.0 if x > 1.0 else x)


def srgb_to_lin(u: float) -> float:
    u = clamp01(u)
    return u / 12.92 if u <= 0.04045 else ((u + 0.055) / 1.055) ** 2.4


def normalize_weights_256(wr: float, wg: float, wb: float):
    if not (math.isfinite(wr) and math.isfinite(wg) and math.isfinite(wb)):
        raise ValueError("RGB weights must be finite numbers")
    if wr < 0.0 or wg < 0.0 or wb < 0.0:
        raise ValueError("RGB weights must be non-negative (skip-CCM mono requires positive weights)")
    total = wr + wg + wb
    if total <= 1e-9:
        raise ValueError("RGB weights sum must be > 0")
    raw = [wr * 256.0 / total, wg * 256.0 / total, wb * 256.0 / total]
    ints = [int(math.floor(v)) for v in raw]
    rem = 256 - sum(ints)
    # Largest-remainder distribution guarantees exact sum == 256 and each in [0, 256]
    order = sorted(range(3), key=lambda i: (raw[i] - ints[i]), reverse=True)
    for idx in order[:rem]:
        ints[idx] += 1
    assert sum(ints) == 256 and all(0 <= v <= 256 for v in ints)
    return ints[0], ints[1], ints[2]


def parse_weights_arg(spec: str):
    parts = [p.strip() for p in spec.split(",")]
    if len(parts) != 3:
        raise ValueError(f"--weights expects 3 comma-separated numbers 'R,G,B', got '{spec}'")
    return normalize_weights_256(float(parts[0]), float(parts[1]), float(parts[2]))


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


def build_parametric_tone_curve(curve_preset: str, contrast: float, gamma: float, black, white: float) -> bytes:
    """Build a smooth 256-entry sRGB8 -> sRGB8 tone curve."""
    # Preset base S-curve parameters (strength, shadow_toe, hi_rolloff, black_lift)
    presets = {
        "flat":    (0.00, 0.00, 0.00, 0.0),
        "classic": (0.28, 0.03, 0.04, 0.0),
        "filmic":  (0.42, 0.04, 0.07, 4.0),  # Soft lifted silver-gelatin toe + smooth highlight shoulder
        "hc":      (0.85, 0.08, 0.05, 0.0),  # Punchy street high-contrast B&W
    }
    s_amt, toe_cut, hi_soft, lift = presets[curve_preset]
    black_val = lift if black is None else float(black)
    if not (math.isfinite(contrast) and math.isfinite(gamma) and math.isfinite(black_val) and math.isfinite(white)):
        raise ValueError("--contrast, --gamma, --black, and --white must be finite numbers")
    if contrast <= 0.0:
        raise ValueError(f"--contrast must be > 0, got {contrast}")
    if gamma <= 0.0:
        raise ValueError(f"--gamma must be > 0, got {gamma}")
    if not (0.0 <= black_val < white <= 255.0):
        raise ValueError(f"Expected 0 <= --black < --white <= 255, got black={black_val}, white={white}")

    out = bytearray(256)
    for i in range(256):
        x = i / 255.0
        # Optional shadow toe compression before S-curve
        if toe_cut > 0.0:
            x = clamp01((x - toe_cut * 0.5) / (1.0 - toe_cut * 0.5))
        # Midtone gamma
        if abs(gamma - 1.0) > 1e-6:
            x = clamp01(x) ** (1.0 / gamma)
        # Smooth logistic S-curve around 0.5
        if s_amt > 1e-6:
            k = 1.0 + s_amt * 5.0
            lo = 1.0 / (1.0 + math.exp(0.5 * k))
            hi = 1.0 / (1.0 + math.exp(-0.5 * k))
            y_s = (1.0 / (1.0 + math.exp(-k * (x - 0.5))) - lo) / (hi - lo)
            x = clamp01(y_s)
        # Gentle concave highlight rolloff shoulder (softens bright highlights while preserving exact white point)
        if hi_soft > 0.0 and x > 0.72:
            t = (x - 0.72) / 0.28
            x = 0.72 + 0.28 * ((t - hi_soft * t * t) / (1.0 - hi_soft))
        # Extra contrast multiplier around 0.5
        if abs(contrast - 1.0) > 1e-6:
            x = clamp01((x - 0.5) * contrast + 0.5)
        # Map into [black_val, white]
        v = black_val + x * (white - black_val)
        out[i] = max(0, min(255, int(round(v))))
    return bytes(out)


def extract_mono_from_cube(data, size: int, dmin, dmax):
    """Extract a 256-entry 1D tone curve + estimated linear RGB weights from a monochrome .cube."""
    span = [max(dmax[i] - dmin[i], 1e-6) for i in range(3)]

    def eval_srgb(r: float, g: float, b: float) -> float:
        rf = (r - dmin[0]) / span[0]
        gf = (g - dmin[1]) / span[1]
        bf = (b - dmin[2]) / span[2]
        or_, og_, ob_ = sample_trilinear(data, size, rf, gf, bf)
        return 0.299 * or_ + 0.587 * og_ + 0.114 * ob_

    # 1. Exact 256-entry tone curve along neutral gray diagonal (r == g == b)
    tone_f = [eval_srgb(i / 255.0, i / 255.0, i / 255.0) for i in range(256)]
    tone_bytes = bytes(max(0, min(255, int(round(v * 255.0)))) for v in tone_f)

    # 2. Invert neutral tone curve to recover pre-tone linear response on pure R/G/B patches
    def invert_tone(y_target: float) -> float:
        best_i = 0
        best_err = 1e9
        for idx, tv in enumerate(tone_f):
            err = abs(tv - y_target)
            if err < best_err:
                best_err = err
                best_i = idx
        return srgb_to_lin(best_i / 255.0)

    w_acc = [0.0, 0.0, 0.0]
    for level in (0.5, 0.75):
        lin_ref = srgb_to_lin(level)
        if lin_ref <= 1e-6:
            continue
        yr = invert_tone(eval_srgb(level, 0.0, 0.0))
        yg = invert_tone(eval_srgb(0.0, level, 0.0))
        yb = invert_tone(eval_srgb(0.0, 0.0, level))
        w_acc[0] += yr / lin_ref
        w_acc[1] += yg / lin_ref
        w_acc[2] += yb / lin_ref

    if sum(w_acc) > 1e-4:
        wr, wg, wb = normalize_weights_256(w_acc[0], w_acc[1], w_acc[2])
    else:
        wr, wg, wb = MONO_FILTER_PRESETS["neutral"]
    return tone_bytes, (wr, wg, wb)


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


def pack_c3f_mono(tone_bytes: bytes, display_name: str, wr: int, wg: int, wb: int) -> bytes:
    assert len(tone_bytes) == C3F_MONO_BYTES
    assert (wr + wg + wb) == 256 and all(0 <= w <= 256 for w in (wr, wg, wb))
    clean = "".join(c for c in display_name if 0x20 <= ord(c) <= 0x7E).strip()[:15]
    name_raw = clean.encode("ascii").ljust(16, b"\x00")
    res = struct.pack("<HHH2s", wr, wg, wb, b"\x00\x00")
    flags = C3F_FLAG_MONO | C3F_FLAG_MONO_DEDIC
    hdr = struct.pack("<4sBBBB16s8s", C3F_MAGIC, C3F_VERSION_MONO, C3F_MONO_GRID, flags, 0, name_raw, res)
    body = hdr + tone_bytes
    crc = zlib.crc32(body) & 0xFFFFFFFF
    blob = body + struct.pack("<I", crc)
    assert len(blob) == C3F_MONO_FILE_SIZE
    return blob


def verify_c3f(path: str):
    blob = open(path, "rb").read()
    if len(blob) not in (C3F_FILE_SIZE, C3F_MONO_FILE_SIZE):
        raise ValueError(f"Bad file size {len(blob)} (expected {C3F_FILE_SIZE} for v1 or {C3F_MONO_FILE_SIZE} for v2 mono)")
    magic, ver, grid, flags, res0, name_raw, res8 = struct.unpack("<4sBBBB16s8s", blob[:32])
    crc_file = struct.unpack("<I", blob[-4:])[0]
    crc_calc = zlib.crc32(blob[:-4]) & 0xFFFFFFFF
    if magic != C3F_MAGIC:
        raise ValueError(f"Bad magic: {magic!r}")
    if crc_file != crc_calc:
        raise ValueError(f"CRC mismatch: file=0x{crc_file:08X} calc=0x{crc_calc:08X}")
    name = name_raw.split(b"\x00", 1)[0].decode("ascii", errors="replace")

    if len(blob) == C3F_FILE_SIZE:
        if ver != C3F_VERSION or grid != C3F_GRID or (flags & C3F_FLAG_MONO_DEDIC) != 0:
            raise ValueError(f"Bad v1 header: ver={ver} grid={grid} flags=0x{flags:02X}")
        print(f"[OK] {path}: C3F v{ver} {grid}x{grid}x{grid} | name='{name}' | flags=0x{flags:02X} | CRC32=0x{crc_file:08X} ({len(blob)} B)")
    else:
        wr, wg, wb, _ = struct.unpack("<HHH2s", res8)
        if ver != C3F_VERSION_MONO or grid != C3F_MONO_GRID or (flags & 0x03) != 0x03 or (wr + wg + wb) != 256:
            raise ValueError(f"Bad v2 mono header: ver={ver} grid={grid} flags=0x{flags:02X} weights=({wr},{wg},{wb})")
        print(
            f"[OK] {path}: C3F v{ver} MONO 1D-256 | weights=(R={wr},G={wg},B={wb}) | "
            f"name='{name}' | flags=0x{flags:02X} | CRC32=0x{crc_file:08X} ({len(blob)} B)"
        )


def main():
    ap = argparse.ArgumentParser(description="Convert .cube 3D LUT or generate C3M1 .c3f (v1 3D / v2 Dedicated Mono)")
    ap.add_argument("inputs", nargs="*", help="[input.cube] output.c3f")
    ap.add_argument("--name", default="", help="Display name shown in camera menu (<= 15 ASCII chars)")
    ap.add_argument("--identity", action="store_true", help="Generate a neutral 9x9x9 identity v1 .c3f")
    ap.add_argument("--verify", action="store_true", help="Verify an existing v1 or v2 .c3f file")
    ap.add_argument("--mono", action="store_true", help="Generate a v2 Dedicated Monochrome .c3f (292 B, skips CCM)")
    ap.add_argument("--filter", choices=sorted(MONO_FILTER_PRESETS.keys()), default=None,
                    help="Optical filter weight preset for --mono (default: neutral, or auto-estimated from .cube)")
    ap.add_argument("--weights", default="", help="Custom linear RGB weights 'R,G,B' for --mono (auto-normalized to sum 256)")
    ap.add_argument("--curve", choices=("flat", "classic", "filmic", "hc"), default=None,
                    help="Tone curve preset for parametric --mono (default: classic)")
    ap.add_argument("--contrast", type=float, default=None, help="Extra midtone contrast multiplier for parametric --mono (default: 1.0)")
    ap.add_argument("--gamma", type=float, default=None, help="Midtone gamma for parametric --mono (default: 1.0)")
    ap.add_argument("--black", type=float, default=None, help="Black point 0..254 for parametric --mono (default: preset lift / 0)")
    ap.add_argument("--white", type=float, default=None, help="White point 1..255 for parametric --mono (default: 255)")
    args = ap.parse_args()

    if args.verify:
        if len(args.inputs) != 1:
            ap.error("--verify expects 1 .c3f file")
        verify_c3f(args.inputs[0])
        return

    if args.mono:
        if len(args.inputs) == 1:
            out_path = args.inputs[0]
            if args.weights:
                wr, wg, wb = parse_weights_arg(args.weights)
            elif args.filter:
                wr, wg, wb = MONO_FILTER_PRESETS[args.filter]
            else:
                wr, wg, wb = MONO_FILTER_PRESETS["neutral"]
            tone = build_parametric_tone_curve(
                args.curve or "classic",
                1.0 if args.contrast is None else args.contrast,
                1.0 if args.gamma is None else args.gamma,
                args.black,
                255.0 if args.white is None else args.white,
            )
            stem = os.path.splitext(os.path.basename(out_path))[0]
            name = args.name or stem.upper()
        elif len(args.inputs) == 2:
            if any(v is not None for v in (args.curve, args.contrast, args.gamma, args.black, args.white)):
                ap.error("Parametric curve flags (--curve/--contrast/--gamma/--black/--white) cannot be combined with .cube extraction")
            in_path, out_path = args.inputs
            title, size, dmin, dmax, data = parse_cube(in_path)
            tone, est_w = extract_mono_from_cube(data, size, dmin, dmax)
            if args.weights:
                wr, wg, wb = parse_weights_arg(args.weights)
            elif args.filter:
                wr, wg, wb = MONO_FILTER_PRESETS[args.filter]
            else:
                wr, wg, wb = est_w
            stem = os.path.splitext(os.path.basename(out_path))[0]
            name = args.name or title or stem
        else:
            ap.error("--mono expects either 'output.c3f' (parametric) or 'input.cube output.c3f' (extract from .cube)")

        blob = pack_c3f_mono(tone, name, wr, wg, wb)
        with open(out_path, "wb") as f:
            f.write(blob)
        if len(os.path.basename(out_path)) > 15:
            print(f"[WARN] Filename '{os.path.basename(out_path)}' > 15 chars; shorten before copying to SD /LUTS/!", file=sys.stderr)
        verify_c3f(out_path)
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
                if (max(r8, g8, b8) - min(r8, g8, b8)) > 2:
                    is_mono = False
                buf.extend((r8, g8, b8))

    stem = os.path.splitext(os.path.basename(out_path))[0]
    name = args.name or title or stem
    flags = C3F_FLAG_MONO if is_mono else 0x00
    blob = pack_c3f(bytes(buf), name, flags)
    with open(out_path, "wb") as f:
        f.write(blob)
    if len(os.path.basename(out_path)) > 15:
        print(f"[WARN] Filename '{os.path.basename(out_path)}' > 15 chars; shorten before copying to SD /LUTS/!", file=sys.stderr)
    verify_c3f(out_path)


if __name__ == "__main__":
    main()
