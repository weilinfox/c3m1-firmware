#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0
"""
Generate reproducible, parametric Kodak Gold 200-inspired 3D LUTs (.cube + C3M1 9x9x9 .c3f)
tuned for C3M1's OV7725 + v0.2.6 sRGB SOOC pipeline.

Note: These are procedural stylistic approximations inspired by Kodak Gold 200 film aesthetics
and tailored to C3M1's sensor response, NOT measured densitometric 1:1 film stock reproductions.

Outputs two SD-card & Optical-RX-safe variants under luts/ (<= 8-char [A-Za-z0-9_-]
header names and stems so Optical RX auto-naming 0:LUTS/<8chars>.c3f never collides):
  - g200.{cube,c3f}  ("G200") : Sunny classic Gold 200-style look (crisp warm whites, golden warmth)
  - g200v.{cube,c3f} ("G200V"): Vintage nostalgic Gold 200-style look (deeper amber + soft cream highlights)

Design principles:
  1. Anchored clean pure blacks (0,0,0 -> 0,0,0) with grounded consumer-film shadow depth
     (zero milky fog on high-ISO / night shots) and smooth warm-cream highlight roll-off.
  2. Signature Kodak Gold 200 color science (C2-continuous HSL sculpting):
     - Warm brick-tomato reds (+9 deg, lively saturation 1.05x)
     - Sun-kissed warm skin tones (protected against yellow-mud cast)
     - Rich golden-amber yellows (-8 deg toward amber gold)
     - Warm earthy olive foliage greens (-6.5 deg, opposite P400's cool sage green)
     - Soft retro cerulean-teal sky blues with highlight saturation roll-off
  3. Golden-amber midtone/highlight warmth tapering smoothly to neutral pure black (0 at black).

Usage:
  python3 scripts/gen_gold200_lut.py
  python3 scripts/gen_gold200_lut.py --out-dir luts --size 33 --variant both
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


def gold200_transform(r: float, g: float, b: float, variant: str = "classic"):
    """
    Smooth, C2-continuous Kodak Gold 200 transform in sRGB [0, 1].
      - variant='classic': Sunny classic Kodak Gold 200 (grounded shadows, vibrant golden mids,
                           luminous warm-cream highlights up to ~254)
      - variant='vintage': Nostalgic 90s Gold 200 (deeper warm amber cast, softer rolled-off
                           vintage print highlights ~248, more muted retro greens)
    """
    vintage = (variant == "vintage")

    # 1. Classic consumer film S-curve (anchored pure black at 0)
    y_in = 0.2126 * r + 0.7152 * g + 0.0722 * b

    if not vintage:
        toe_dip = -0.022 * math.sin(math.pi * smoothstep(0.0, 0.44, y_in))
        mid_pop = +0.012 * math.sin(math.pi * smoothstep(0.32, 0.84, y_in))
        shoulder = -0.014 * math.sin(math.pi * smoothstep(0.68, 1.0, y_in))
        white_cap = 0.992
    else:
        toe_dip = -0.030 * math.sin(math.pi * smoothstep(0.0, 0.42, y_in))
        mid_pop = +0.008 * math.sin(math.pi * smoothstep(0.28, 0.78, y_in))
        shoulder = -0.036 * math.sin(math.pi * smoothstep(0.56, 1.0, y_in))
        white_cap = 0.962

    y_out = clamp01((y_in + toe_dip + mid_pop + shoulder) * white_cap)

    if y_in > 1e-5:
        gain = y_out / y_in
        gain_c = min(gain, 1.15)
        r = clamp01(r * gain_c)
        g = clamp01(g * gain_c)
        b = clamp01(b * gain_c)
    else:
        r = g = b = 0.0

    # 2. Kodak Gold 200 hue-selective color science (HSL)
    h, s, l = rgb_to_hsl(r, g, b)

    sat_w = smoothstep(0.03, 0.18, s)
    luma_w = smoothstep(0.04, 0.16, l) * (1.0 - smoothstep(0.88, 0.99, l))
    w = sat_w * luma_w

    skin_w = hue_bell(h, 24.0, 22.0) * smoothstep(0.08, 0.22, s) * (1.0 - smoothstep(0.52, 0.76, s))

    dh = (
        +9.0 * hue_bell(h, 0.0, 20.0)     # Warm Kodak brick/tomato red
        + 2.0 * hue_bell(h, 24.0, 18.0)   # Healthy sun-kissed peach-gold skin
        - 8.0 * hue_bell(h, 58.0, 24.0)   # Rich amber-gold yellow
        - 6.5 * hue_bell(h, 114.0, 30.0)  # Warm earthy olive foliage green
        - 4.5 * hue_bell(h, 152.0, 26.0)  # Warmer vintage emerald
        - 4.5 * hue_bell(h, 215.0, 32.0)  # Retro cerulean-teal sky blue
        - 3.0 * hue_bell(h, 278.0, 26.0)  # Tame violet
    )
    h2 = (h + dh * w) % 360.0

    dl = (
        -0.014 * hue_bell(h, 0.0, 22.0)   # Dense Kodak reds
        + 0.012 * hue_bell(h, 24.0, 22.0) # Clean glowing skin
        + 0.006 * hue_bell(h, 54.0, 22.0) # Sunlit golden highlights
        - 0.022 * hue_bell(h, 116.0, 32.0)# Earthy grounded foliage density
        - 0.024 * hue_bell(h, 220.0, 32.0)# Deeper retro summer sky blue
    )
    l2 = clamp01(l + dl * w)

    v_green = 0.68 if vintage else 0.78
    centers = [
        (0.0,   24.0, 1.05 if not vintage else 1.02),
        (24.0,  22.0, 0.94 if not vintage else 0.90),
        (54.0,  24.0, 0.96 if not vintage else 0.90),
        (115.0, 30.0, v_green),
        (155.0, 26.0, 0.76 if not vintage else 0.68),
        (195.0, 28.0, 0.88 if not vintage else 0.84),
        (220.0, 30.0, 0.89 if not vintage else 0.85),
        (285.0, 32.0, 0.84),
    ]
    sat_num = 0.0
    bell_sum = 0.0
    for c_h, sig, mul in centers:
        bval = hue_bell(h, c_h, sig)
        sat_num += mul * bval
        bell_sum += bval
    hue_sat_scale = (sat_num + max(0.0, 1.0 - bell_sum)) / max(1.0, bell_sum)

    hi_sat_roll = 1.0 - (0.18 if vintage else 0.13) * smoothstep(0.76, 0.99, l2)
    knee_guard = 1.0 - 0.10 * smoothstep(0.70, 1.0, s)
    eff_scale = hue_sat_scale * hi_sat_roll * knee_guard
    s2 = clamp01(s * (1.0 + (eff_scale - 1.0) * smoothstep(0.02, 0.14, s)))

    r, g, b = hsl_to_rgb(h2, s2, l2)

    # 3. Kodak Gold warm amber midtone & cream highlight cast (0 at pure black)
    y2 = 0.2126 * r + 0.7152 * g + 0.0722 * b
    warm_guard = 1.0 - 0.40 * skin_w

    sh_w = smoothstep(0.05, 0.18, y2) * (1.0 - smoothstep(0.28, 0.52, y2)) * warm_guard
    mid_w = smoothstep(0.22, 0.48, y2) * (1.0 - smoothstep(0.72, 0.96, y2)) * warm_guard
    hi_w = smoothstep(0.56, 0.92, y2)

    if not vintage:
        r += +0.010 * sh_w + 0.015 * mid_w + 0.012 * hi_w
        g += +0.002 * sh_w + 0.006 * mid_w + 0.005 * hi_w
        b += -0.012 * sh_w - 0.022 * mid_w - 0.024 * hi_w
    else:
        r += +0.016 * sh_w + 0.022 * mid_w + 0.016 * hi_w
        g += +0.003 * sh_w + 0.009 * mid_w + 0.007 * hi_w
        b += -0.020 * sh_w - 0.036 * mid_w - 0.032 * hi_w

    return clamp01(r), clamp01(g), clamp01(b)


def write_cube(path: str, size: int, title: str, variant: str):
    with open(path, "w", encoding="utf-8") as f:
        f.write(f'TITLE "{title}"\n')
        f.write(f"# Generated for C3M1 -- Warm Negative 200 ({variant})\n")
        f.write(f"LUT_3D_SIZE {size}\n")
        f.write("DOMAIN_MIN 0.0 0.0 0.0\n")
        f.write("DOMAIN_MAX 1.0 1.0 1.0\n")
        for bi in range(size):
            b = bi / (size - 1)
            for gi in range(size):
                g = gi / (size - 1)
                for ri in range(size):
                    r = ri / (size - 1)
                    ro, go, bo = gold200_transform(r, g, b, variant=variant)
                    f.write(f"{ro:.6f} {go:.6f} {bo:.6f}\n")


def main():
    ap = argparse.ArgumentParser(description="Generate C3M1 Kodak Gold 200 3D LUTs (.cube + .c3f)")
    ap.add_argument("--out-dir", default=os.path.join(FW_ROOT, "luts"), help="Output directory (default: luts/)")
    ap.add_argument("--size", type=int, default=33, help=".cube 3D grid size (default: 33)")
    ap.add_argument("--variant", choices=["classic", "vintage", "both"], default="both")
    args = ap.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)
    conv = os.path.join(SCRIPT_DIR, "cube_to_c3f.py")
    variants = ["classic", "vintage"] if args.variant == "both" else [args.variant]

    for v in variants:
        # Keep header names <= 8 [A-Za-z0-9_-] chars so Optical RX (main.c:11903) saves
        # distinct 0:LUTS/G200.c3f and 0:LUTS/G200V.c3f without overwriting each other.
        stem = "g200" if v == "classic" else "g200v"
        disp = "G200" if v == "classic" else "G200V"
        cube_path = os.path.join(args.out_dir, f"{stem}.cube")
        c3f_path = os.path.join(args.out_dir, f"{stem}.c3f")

        write_cube(cube_path, args.size, disp, v)
        print(f"Wrote {cube_path} ({args.size}^3)")
        subprocess.run([sys.executable, conv, cube_path, c3f_path, "--name", disp], check=True)
        subprocess.run([sys.executable, conv, "--verify", c3f_path], check=True)


if __name__ == "__main__":
    main()
