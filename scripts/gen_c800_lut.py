#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0
"""
Generate a reproducible, parametric CineStill 800T / Kodak Vision3 500T-inspired
tungsten cinema 3D LUT (.cube + C3M1 9x9x9 .c3f) tuned for C3M1's OV7725 + v0.2.6 pipeline.

Note: This is a procedural stylistic approximation inspired by CineStill 800T film aesthetics
and tailored to C3M1's sensor response, NOT a measured densitometric 1:1 film stock reproduction.

Outputs an SD-card & Optical-RX-safe LUT under luts/ (4-char header "C800" -> 0:LUTS/C800.c3f):
  - c800.{cube,c3f} ("C800")

Design principles (CineStill 800T tungsten cinema film + OV7725 night-safety):
  1. Anchored clean pure blacks (0,0,0 -> 0,0,0) with grounded cinematic shadow toe
     (caps deep-shadow gain <= 1.08x so OV7725 high-ISO night shots stay clean) and
     silky warm-ivory highlight roll-off.
  2. Signature CineStill 800T color science (C2-continuous HSL):
     - Fiery glowing crimson-vermilion neon reds (+5.5 deg, sat 1.14x) & warm amber lamps
     - Warm-light & skin-tone protection mask (faces and neon lights stay luminous & warm)
     - Fluorescent cyan-teal greens (+24 deg toward cool cinema teal)
     - Electric steel-blue / tungsten-cyan dusk & night skies (sat 1.10x)
  3. Classic CineStill 800T split-toning:
     - Cool electric teal-blue shadows & midtones (strictly 0 at pure black y=0)
     - Warm tungsten-ivory highlight glow (255 -> 255,255,249)

Usage:
  python3 scripts/gen_c800_lut.py
  python3 scripts/gen_c800_lut.py --out-dir luts --size 33
"""
import argparse
import math
import os
import subprocess
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
FW_ROOT = os.path.dirname(SCRIPT_DIR)


def clamp01(x: float) -> float:
    return 0.0 if x < 0.0 else (1.0 if x > 1.0 else x)


def smoothstep(edge0: float, edge1: float, x: float) -> float:
    t = clamp01((x - edge0) / (edge1 - edge0))
    return t * t * (3.0 - 2.0 * t)


def rgb_to_hsl(r: float, g: float, b: float):
    mx = max(r, g, b)
    mn = min(r, g, b)
    l = 0.5 * (mx + mn)
    d = mx - mn
    if d < 1e-7:
        return 0.0, 0.0, l
    s = d / (1.0 - abs(2.0 * l - 1.0) + 1e-9)
    if mx == r:
        h = ((g - b) / d) % 6.0
    elif mx == g:
        h = (b - r) / d + 2.0
    else:
        h = (r - g) / d + 4.0
    return (h * 60.0) % 360.0, clamp01(s), l


def hsl_to_rgb(h: float, s: float, l: float):
    h = h % 360.0
    c = (1.0 - abs(2.0 * l - 1.0)) * s
    x = c * (1.0 - abs((h / 60.0) % 2.0 - 1.0))
    m = l - 0.5 * c
    if h < 60.0:
        r1, g1, b1 = c, x, 0.0
    elif h < 120.0:
        r1, g1, b1 = x, c, 0.0
    elif h < 180.0:
        r1, g1, b1 = 0.0, c, x
    elif h < 240.0:
        r1, g1, b1 = 0.0, x, c
    elif h < 300.0:
        r1, g1, b1 = x, 0.0, c
    else:
        r1, g1, b1 = c, 0.0, x
    return clamp01(r1 + m), clamp01(g1 + m), clamp01(b1 + m)


def hue_bell(h: float, center: float, sigma: float) -> float:
    dh = ((h - center + 180.0) % 360.0) - 180.0
    return math.exp(-0.5 * (dh / sigma) ** 2)


def c800_transform(r: float, g: float, b: float):
    """Smooth, C2-continuous CineStill 800T tungsten cinema transform in sRGB [0, 1]."""
    # 1. Punchy night-safe cinema S-curve (anchored pure black at 0)
    y_in = 0.2126 * r + 0.7152 * g + 0.0722 * b

    toe_dip = -0.024 * math.sin(math.pi * smoothstep(0.0, 0.42, y_in))
    mid_glow = +0.020 * math.sin(math.pi * smoothstep(0.32, 0.88, y_in))
    shoulder = -0.012 * math.sin(math.pi * smoothstep(0.72, 1.0, y_in))
    y_out = clamp01((y_in + toe_dip + mid_glow + shoulder) * 0.996)

    if y_in > 1e-5:
        gain = y_out / y_in
        gain_c = min(gain, 1.08)
        r = clamp01(r * gain_c)
        g = clamp01(g * gain_c)
        b = clamp01(b * gain_c)
    else:
        r = g = b = 0.0

    # 2. CineStill 800T hue-selective color science (HSL)
    h, s, l = rgb_to_hsl(r, g, b)

    sat_w = smoothstep(0.03, 0.18, s)
    luma_w = smoothstep(0.04, 0.16, l) * (1.0 - smoothstep(0.88, 0.99, l))
    w = sat_w * luma_w

    skin_w = hue_bell(h, 24.0, 22.0) * smoothstep(0.08, 0.22, s) * (1.0 - smoothstep(0.52, 0.74, s))
    warm_neon_w = hue_bell(h, 14.0, 34.0) * smoothstep(0.28, 0.55, s) * smoothstep(0.18, 0.45, l)
    warm_protect = min(1.0, max(skin_w * 0.82, warm_neon_w * 0.90))

    dh = (
        +5.5 * hue_bell(h, 0.0, 20.0)     # Fiery CineStill vermilion-crimson neon red
        + 1.5 * hue_bell(h, 24.0, 18.0)   # Clean warm skin
        - 6.5 * hue_bell(h, 54.0, 22.0)   # Sodium streetlamps & yellows -> tungsten amber
        + 24.0 * hue_bell(h, 115.0, 32.0) # Foliage & fluorescent greens -> cyan-teal
        + 14.0 * hue_bell(h, 155.0, 26.0) # Deep greens -> cinema teal
        - 5.0 * hue_bell(h, 218.0, 30.0)  # Sky / blue hour -> steel-cyan
        - 8.0 * hue_bell(h, 278.0, 26.0)  # Pull purple toward night cobalt
    )
    h2 = (h + dh * w) % 360.0

    dl = (
        +0.014 * hue_bell(h, 0.0, 22.0)   # Luminous neon reds
        + 0.020 * hue_bell(h, 26.0, 22.0) # Glowing tungsten lights & fair skin
        + 0.014 * hue_bell(h, 52.0, 20.0) # Glowing amber streetlamps
        - 0.012 * hue_bell(h, 125.0, 32.0)# Moody cinema teal foliage
        - 0.022 * hue_bell(h, 232.0, 30.0)# Deep electric night blue
    )
    l2 = clamp01(l + dl * w)

    centers = [
        (0.0,   24.0, 1.14),
        (24.0,  20.0, 0.96),
        (48.0,  22.0, 1.06),
        (115.0, 30.0, 0.90),
        (165.0, 26.0, 1.06),
        (205.0, 28.0, 1.10),
        (235.0, 28.0, 1.08),
        (295.0, 30.0, 0.92),
    ]
    sat_num = 0.0
    bell_sum = 0.0
    for c_h, sig, mul in centers:
        bval = hue_bell(h, c_h, sig)
        sat_num += mul * bval
        bell_sum += bval
    hue_sat_scale = (sat_num + max(0.0, 1.0 - bell_sum)) / max(1.0, bell_sum)

    hi_sat_roll = 1.0 - 0.12 * smoothstep(0.80, 0.99, l2)
    knee_guard = 1.0 - 0.08 * smoothstep(0.72, 1.0, s)
    eff_scale = hue_sat_scale * hi_sat_roll * knee_guard
    s2 = clamp01(s * (1.0 + (eff_scale - 1.0) * smoothstep(0.02, 0.14, s)))

    r, g, b = hsl_to_rgb(h2, s2, l2)

    # 3. CineStill 800T split-toning: cool teal-blue shadows/mids (0 at black) + warm ivory highlights
    y2 = 0.2126 * r + 0.7152 * g + 0.0722 * b
    cool_guard = 1.0 - warm_protect

    sh_w = smoothstep(0.03, 0.17, y2) * (1.0 - smoothstep(0.36, 0.68, y2)) * cool_guard
    mid_w = smoothstep(0.24, 0.50, y2) * (1.0 - smoothstep(0.70, 0.90, y2)) * cool_guard
    hi_w = smoothstep(0.64, 0.94, y2)

    r += -0.056 * sh_w - 0.032 * mid_w + 0.015 * hi_w
    g += +0.004 * sh_w + 0.002 * mid_w + 0.004 * hi_w
    b += +0.062 * sh_w + 0.042 * mid_w - 0.018 * hi_w

    return clamp01(r), clamp01(g), clamp01(b)


def write_cube(path: str, size: int, title: str):
    with open(path, "w", encoding="utf-8") as f:
        f.write(f'TITLE "{title}"\n')
        f.write("# Generated for C3M1 -- Tungsten Cinema 800T (C800)\n")
        f.write(f"LUT_3D_SIZE {size}\n")
        f.write("DOMAIN_MIN 0.0 0.0 0.0\n")
        f.write("DOMAIN_MAX 1.0 1.0 1.0\n")
        for bi in range(size):
            b = bi / (size - 1)
            for gi in range(size):
                g = gi / (size - 1)
                for ri in range(size):
                    r = ri / (size - 1)
                    ro, go, bo = c800_transform(r, g, b)
                    f.write(f"{ro:.6f} {go:.6f} {bo:.6f}\n")


def main():
    ap = argparse.ArgumentParser(description="Generate C3M1 CineStill 800T (C800) 3D LUT (.cube + .c3f)")
    ap.add_argument("--out-dir", default=os.path.join(FW_ROOT, "luts"), help="Output directory (default: luts/)")
    ap.add_argument("--size", type=int, default=33, help=".cube 3D grid size (default: 33)")
    args = ap.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)
    conv = os.path.join(SCRIPT_DIR, "cube_to_c3f.py")
    cube_path = os.path.join(args.out_dir, "c800.cube")
    c3f_path = os.path.join(args.out_dir, "c800.c3f")

    write_cube(cube_path, args.size, "C800")
    print(f"Wrote {cube_path} ({args.size}^3)")
    subprocess.run([sys.executable, conv, cube_path, c3f_path, "--name", "C800"], check=True)
    subprocess.run([sys.executable, conv, "--verify", c3f_path], check=True)


if __name__ == "__main__":
    main()
