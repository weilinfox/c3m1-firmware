#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0
"""
Generate the Clear-S translucent/airy 3D LUT (inspired by Panasonic LUMIX Clear-S,
Standard-base sRGB) tuned for C3M1's sRGB SOOC pipeline, exporting both a standard
33x33x33 .cube and a C3M1 9x9x9 .c3f.

Usage:
  python3 scripts/gen_clear_s_lut.py
  python3 scripts/gen_clear_s_lut.py --out-dir luts --size 33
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


def clear_s_transform(r: float, g: float, b: float):
    """
    Smooth, C2-continuous Clear-S translucent/crystalline color grading in sRGB [0, 1]:
      1. Clean anchored blacks + crisp translucent upper-midtone clarity curve
         (zero milky fog; sparkling highlights on glass, water, sky, and fair skin)
      2. Hue-vs-Hue / Hue-vs-Sat / Hue-vs-Luma transparency sculpting:
         - Crystalline cyan-azure blues (sky, water, glass) with lifted clarity & pop
         - Fresh clean foliage greens (pulls muddy yellow-greens toward crisp leaf tones)
         - Reduced warm-yellow muddiness for bright, clean daylight air
         - Fair, translucent natural skin tones (protected against cool shadow/cyan pull)
      3. Whisper-light cool-crystal shadow/highlight clarity tint (zero magenta haze)
    """
    # 1. Crisp translucent tone curve: anchored pure black, mild shadow clarity, luminous upper-mids
    y_in = 0.2126 * r + 0.7152 * g + 0.0722 * b
    # Gentle S-shaped clarity: deepen deep shadows slightly (-0.014 around 0.14) while lifting
    # upper-midtones (+0.030 around 0.62) and protecting pure black (0) & pure white (1)
    toe_dip = -0.014 * math.sin(math.pi * smoothstep(0.0, 0.34, y_in)) * (1.0 - smoothstep(0.24, 0.42, y_in))
    air_lift = +0.032 * math.sin(math.pi * smoothstep(0.22, 0.98, y_in))
    y_out = clamp01(y_in + toe_dip + air_lift)
    if y_in > 1e-5:
        gain = y_out / y_in
        # Ratio-preserving scaling (zero additive milkiness so blacks stay crystal clean)
        gain_c = min(gain, 1.18)
        r = clamp01(r * gain_c)
        g = clamp01(g * gain_c)
        b = clamp01(b * gain_c)
    else:
        r = g = b = 0.0

    # 2. HSL transparency & hue sculpting
    h, s, l = rgb_to_hsl(r, g, b)

    sat_w = smoothstep(0.03, 0.20, s)
    luma_w = smoothstep(0.04, 0.16, l) * (1.0 - smoothstep(0.88, 0.99, l))
    w = sat_w * luma_w

    # Smooth C2 skin-tone protection mask (warm peach/tan Hue ~24 deg, moderate saturation)
    skin_w = hue_bell(h, 24.0, 22.0) * smoothstep(0.08, 0.20, s) * (1.0 - smoothstep(0.50, 0.72, s))

    dh = (
        -2.0 * hue_bell(h, 356.0, 18.0)   # Clean crisp red
        + 1.5 * hue_bell(h, 24.0, 20.0)   # Keep skin clean warm-peach (no pink pull)
        + 4.5 * hue_bell(h, 62.0, 22.0)   # Clean lemon-yellow (less muddy orange)
        + 11.0 * hue_bell(h, 112.0, 30.0) # Fresh crisp foliage green (cleans yellow-green)
        - 9.0 * hue_bell(h, 222.0, 34.0)  # Crystalline azure-aqua blue (sky, water, glass)
        - 6.0 * hue_bell(h, 275.0, 28.0)  # Pull muddy violet slightly toward clean cobalt/indigo
    )
    h2 = (h + dh * w) % 360.0

    dl = (
        +0.010 * hue_bell(h, 0.0, 24.0)
        + 0.028 * hue_bell(h, 26.0, 24.0) # Luminous fair skin
        + 0.022 * hue_bell(h, 58.0, 22.0) # Airy bright yellows
        + 0.018 * hue_bell(h, 125.0, 32.0)# Fresh translucent greens
        + 0.028 * hue_bell(h, 195.0, 30.0)# Sparkling cyan/water/glass
        + 0.030 * hue_bell(h, 222.0, 34.0)# Translucent bright sky blues
    )
    l2 = clamp01(l + dl * w)

    sat_mul = (
        0.98 * hue_bell(h, 0.0, 26.0)
        + 0.94 * hue_bell(h, 28.0, 24.0)  # Clean, non-oily skin saturation
        + 0.88 * hue_bell(h, 58.0, 22.0)  # De-muddy heavy yellows
        + 0.95 * hue_bell(h, 120.0, 32.0) # Fresh natural greens
        + 1.14 * hue_bell(h, 196.0, 28.0) # Crisp cyan/aqua clarity
        + 1.16 * hue_bell(h, 222.0, 34.0) # Signature Clear-S crystalline blue
        + 0.94 * hue_bell(h, 295.0, 32.0) # Keep purples clean, never garish
    )
    bell_sum = (
        hue_bell(h, 0.0, 26.0)
        + hue_bell(h, 28.0, 24.0)
        + hue_bell(h, 58.0, 22.0)
        + hue_bell(h, 120.0, 32.0)
        + hue_bell(h, 196.0, 28.0)
        + hue_bell(h, 222.0, 34.0)
        + hue_bell(h, 295.0, 32.0)
    )
    hue_sat_scale = (sat_mul + max(0.0, 1.0 - bell_sum)) / max(1.0, bell_sum)
    # Mild vibrance lift on low-sat cool/neutral hues, soft-knee guard on very high sat
    vib_scale = 1.0 + 0.09 * (1.0 - s) * smoothstep(0.02, 0.22, s) - 0.08 * smoothstep(0.68, 1.0, s)
    s2 = clamp01(s * (1.0 + (hue_sat_scale * vib_scale - 1.0) * smoothstep(0.02, 0.14, s)))

    r, g, b = hsl_to_rgb(h2, s2, l2)

    # 3. Ultra-clean crystalline atmospheric clarity tint (zero magenta haze, skin-protected)
    y2 = 0.2126 * r + 0.7152 * g + 0.0722 * b
    skin_guard = 1.0 - 0.85 * skin_w
    sh_w = smoothstep(0.02, 0.12, y2) * (1.0 - smoothstep(0.20, 0.46, y2)) * skin_guard
    mid_w = smoothstep(0.24, 0.48, y2) * (1.0 - smoothstep(0.72, 0.94, y2)) * skin_guard
    hi_w = smoothstep(0.64, 0.82, y2) * (1.0 - smoothstep(0.90, 0.99, y2))

    # Whisper of crystal-cool cyan in shadows/mids (cuts warm-yellow haze), pure sparkling whites
    r += -0.008 * sh_w - 0.002 * mid_w + 0.000 * hi_w
    g += +0.001 * sh_w + 0.001 * mid_w + 0.002 * hi_w
    b += +0.011 * sh_w + 0.004 * mid_w + 0.004 * hi_w

    return clamp01(r), clamp01(g), clamp01(b)


def write_cube(path: str, size: int, title: str):
    with open(path, "w", encoding="utf-8") as f:
        f.write(f'TITLE "{title}"\n')
        f.write("# Generated for C3M1 -- Clear-S Translucent Standard Color\n")
        f.write(f"LUT_3D_SIZE {size}\n")
        f.write("DOMAIN_MIN 0.0 0.0 0.0\n")
        f.write("DOMAIN_MAX 1.0 1.0 1.0\n")
        for bi in range(size):
            b = bi / (size - 1)
            for gi in range(size):
                g = gi / (size - 1)
                for ri in range(size):
                    r = ri / (size - 1)
                    ro, go, bo = clear_s_transform(r, g, b)
                    f.write(f"{ro:.6f} {go:.6f} {bo:.6f}\n")


def main():
    ap = argparse.ArgumentParser(description="Generate Clear-S translucent 3D LUT (.cube + .c3f)")
    ap.add_argument("--out-dir", default=os.path.join(FW_ROOT, "luts"), help="Output directory (default: luts/)")
    ap.add_argument("--size", type=int, default=33, help=".cube 3D grid size (default: 33)")
    args = ap.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)
    cube_path = os.path.join(args.out_dir, "clear_s.cube")
    c3f_path = os.path.join(args.out_dir, "clear_s.c3f")

    write_cube(cube_path, args.size, "Clear-S")
    print(f"Wrote {cube_path} ({args.size}^3)")

    conv = os.path.join(SCRIPT_DIR, "cube_to_c3f.py")
    subprocess.run([sys.executable, conv, cube_path, c3f_path, "--name", "Clear-S"], check=True)
    subprocess.run([sys.executable, conv, "--verify", c3f_path], check=True)


if __name__ == "__main__":
    main()
