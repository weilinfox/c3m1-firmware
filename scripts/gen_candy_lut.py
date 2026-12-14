#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0
"""
Generate the CANDY pastel 3D LUT tuned for C3M1's sRGB SOOC pipeline,
exporting both a standard 33x33x33 .cube and a C3M1 9x9x9 .c3f.

Usage:
  python3 scripts/gen_candy_lut.py
  python3 scripts/gen_candy_lut.py --out-dir luts --preview img1.jpg img2.jpg --preview-out compare.png
"""
import argparse
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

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


def _candy_core(r: float, g: float, b: float, v2: bool = False):
    """
    Smooth, C2-continuous Candy Pastel color grading in sRGB [0, 1]:
      - v1 (CANDY): original airy high-key macaron pastel with rosy midtones & cool aqua shadows
      - v2 (CANDY 2): adds C2 skin-tone hue/split-tone protection and softer neutral split-toning
    """
    y_in = 0.2126 * r + 0.7152 * g + 0.0722 * b
    shadow_lift = (0.022 if v2 else 0.024) * ((1.0 - y_in) ** 2.5)
    mid_lift = (0.044 if v2 else 0.046) * math.sin(math.pi * (y_in ** 0.72)) * (1.0 - 0.35 * smoothstep(0.65, 0.96, y_in))
    y_out = clamp01(y_in + shadow_lift + mid_lift)
    if y_in > 1e-5:
        gain = y_out / y_in
        gain_c = min(gain, 1.32)
        add_milk = y_out - y_in * gain_c
        r = clamp01(r * gain_c + add_milk)
        g = clamp01(g * gain_c + add_milk)
        b = clamp01(b * gain_c + add_milk)
    else:
        r = g = b = y_out

    h, s, l = rgb_to_hsl(r, g, b)

    sat_w = smoothstep(0.04, 0.24, s)
    luma_w = smoothstep(0.05, 0.18, l) * (1.0 - smoothstep(0.86, 0.99, l))
    w = sat_w * luma_w

    if v2:
        skin_w = hue_bell(h, 24.0, 22.0) * smoothstep(0.08, 0.20, s) * (1.0 - smoothstep(0.50, 0.72, s))
        dh = (
            -4.5 * hue_bell(h, 355.0, 18.0)
            + 1.5 * hue_bell(h, 26.0, 20.0)
            + 2.5 * hue_bell(h, 58.0, 22.0)
            + 19.0 * hue_bell(h, 118.0, 32.0)
            - 16.0 * hue_bell(h, 222.0, 34.0)
            + 12.0 * hue_bell(h, 285.0, 30.0)
        )
    else:
        skin_w = 0.0
        dh = (
            -6.5 * hue_bell(h, 0.0, 26.0)
            - 6.0 * hue_bell(h, 28.0, 24.0)
            + 2.5 * hue_bell(h, 58.0, 22.0)
            + 19.0 * hue_bell(h, 118.0, 32.0)
            - 16.0 * hue_bell(h, 222.0, 34.0)
            + 12.0 * hue_bell(h, 285.0, 30.0)
        )
    h2 = (h + dh * w) % 360.0

    dl = (
        +0.022 * hue_bell(h, 0.0, 28.0)
        + 0.036 * hue_bell(h, 28.0, 26.0)
        + 0.024 * hue_bell(h, 58.0, 24.0)
        + 0.025 * hue_bell(h, 125.0, 34.0)
        + 0.042 * hue_bell(h, 210.0, 36.0)
        + 0.030 * hue_bell(h, 310.0, 34.0)
    )
    l2 = clamp01(l + dl * w)

    sat_mul = (
        0.92 * hue_bell(h, 0.0, 28.0)
        + 0.94 * hue_bell(h, 30.0, 26.0)
        + 0.94 * hue_bell(h, 60.0, 24.0)
        + 0.85 * hue_bell(h, 120.0, 34.0)
        + 1.12 * hue_bell(h, 205.0, 36.0)
        + 1.08 * hue_bell(h, 315.0, 36.0)
    )
    bell_sum = (
        hue_bell(h, 0.0, 28.0)
        + hue_bell(h, 30.0, 26.0)
        + hue_bell(h, 60.0, 24.0)
        + hue_bell(h, 120.0, 34.0)
        + hue_bell(h, 205.0, 36.0)
        + hue_bell(h, 315.0, 36.0)
    )
    hue_sat_scale = (sat_mul + max(0.0, 1.0 - bell_sum)) / max(1.0, bell_sum)
    vib_scale = 1.0 + 0.15 * (1.0 - s) * smoothstep(0.02, 0.20, s) - 0.14 * smoothstep(0.60, 1.0, s)
    s2 = clamp01(s * (1.0 + (hue_sat_scale * vib_scale - 1.0) * smoothstep(0.02, 0.15, s)))

    r, g, b = hsl_to_rgb(h2, s2, l2)

    y2 = 0.2126 * r + 0.7152 * g + 0.0722 * b
    split_guard = (1.0 - 0.85 * skin_w) if v2 else 1.0
    sh_w = smoothstep(0.0, 0.08, y2) * (1.0 - smoothstep(0.18, 0.48, y2)) * split_guard
    mid_w = smoothstep(0.22, 0.48, y2) * (1.0 - smoothstep(0.74, 0.96, y2)) * split_guard
    hi_w = smoothstep(0.62, 0.80, y2) * (1.0 - smoothstep(0.86, 1.0, y2))

    if v2:
        r += -0.010 * sh_w + 0.010 * mid_w + 0.008 * hi_w
        g += +0.004 * sh_w - 0.004 * mid_w + 0.004 * hi_w
        b += +0.016 * sh_w + 0.005 * mid_w + 0.001 * hi_w
    else:
        r += -0.016 * sh_w + 0.017 * mid_w + 0.008 * hi_w
        g += +0.006 * sh_w - 0.010 * mid_w + 0.003 * hi_w
        b += +0.025 * sh_w + 0.010 * mid_w + 0.003 * hi_w

    return clamp01(r), clamp01(g), clamp01(b)


def candy_transform(r: float, g: float, b: float):
    return _candy_core(r, g, b, v2=False)


def candy2_transform(r: float, g: float, b: float):
    return _candy_core(r, g, b, v2=True)


def write_cube(path: str, size: int, title: str, transform=candy_transform):
    with open(path, "w", encoding="utf-8") as f:
        f.write(f'TITLE "{title}"\n')
        f.write(f"# Generated for C3M1 -- {title} Pastel Color\n")
        f.write(f"LUT_3D_SIZE {size}\n")
        f.write("DOMAIN_MIN 0.0 0.0 0.0\n")
        f.write("DOMAIN_MAX 1.0 1.0 1.0\n")
        for bi in range(size):
            b = bi / (size - 1)
            for gi in range(size):
                g = gi / (size - 1)
                for ri in range(size):
                    r = ri / (size - 1)
                    ro, go, bo = transform(r, g, b)
                    f.write(f"{ro:.6f} {go:.6f} {bo:.6f}\n")


def load_c3f(path: str) -> bytes:
    raw = open(path, "rb").read()
    assert raw[:4] == b"C3F1" and len(raw) == 2224
    return raw[32 : 32 + 2187]


def apply_c3f_tetra_rgb(lut: bytes, rgb: bytes, strength: float = 1.0) -> bytes:
    """Bit-exact replica of C3M1's 9x9x9 integer differential Sakamoto tetrahedral LUT."""
    k_frac = [0] * 256
    for v in range(256):
        t = (v << 3) + ((v + 16) >> 5)
        i = 7 if t >= 2048 else (t >> 8)
        k_frac[v] = t - (i << 8)
    out = bytearray(len(rgb))
    for p in range(0, len(rgb), 3):
        rv, gv, bv = rgb[p], rgb[p + 1], rgb[p + 2]
        base = (((bv >> 5) * 9 + (gv >> 5)) * 9 + (rv >> 5)) * 3
        c111 = base + 273
        dr, dg, db = k_frac[rv], k_frac[gv], k_frac[bv]
        if dr >= dg:
            if dg >= db:
                va, vb, d_hi, d_mid, d_lo = base + 3, base + 30, dr, dg, db
            elif dr >= db:
                va, vb, d_hi, d_mid, d_lo = base + 3, base + 246, dr, db, dg
            else:
                va, vb, d_hi, d_mid, d_lo = base + 243, base + 246, db, dr, dg
        else:
            if db >= dg:
                va, vb, d_hi, d_mid, d_lo = base + 243, base + 270, db, dg, dr
            elif db >= dr:
                va, vb, d_hi, d_mid, d_lo = base + 27, base + 270, dg, db, dr
            else:
                va, vb, d_hi, d_mid, d_lo = base + 27, base + 30, dg, dr, db
        for ch in range(3):
            c0 = lut[base + ch]
            a0 = lut[va + ch]
            b0 = lut[vb + ch]
            d0 = lut[c111 + ch]
            lv = c0 + ((d_hi * (a0 - c0) + d_mid * (b0 - a0) + d_lo * (d0 - b0) + 128) >> 8)
            if strength < 0.999:
                orig = rgb[p + ch]
                lv = int(round(orig * (1.0 - strength) + lv * strength))
            out[p + ch] = lv
    return bytes(out)


def read_bmp_rgb(path: str):
    data = open(path, "rb").read()
    pix_off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    top_down = h < 0
    h = abs(h)
    row_bytes = ((w * bpp + 31) // 32) * 4
    out = bytearray(w * h * 3)
    ch = bpp // 8
    for y in range(h):
        src_y = y if top_down else (h - 1 - y)
        base = pix_off + src_y * row_bytes
        dst = y * w * 3
        for x in range(w):
            p = base + x * ch
            out[dst + x * 3 + 0] = data[p + 2]
            out[dst + x * 3 + 1] = data[p + 1]
            out[dst + x * 3 + 2] = data[p + 0]
    return w, h, bytes(out)


def write_png(path: str, w: int, h: int, rgb_bytes: bytes):
    def chunk(tag, data):
        return (
            struct.pack(">I", len(data))
            + tag
            + data
            + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
        )

    raw = bytearray()
    stride = w * 3
    for y in range(h):
        raw.append(0)
        raw.extend(rgb_bytes[y * stride : (y + 1) * stride])
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(bytes(raw), 6))
        + chunk(b"IEND", b"")
    )
    with open(path, "wb") as f:
        f.write(png)


def decode_image_rgb(path: str, tmp_dir: str, idx: int):
    if path.lower().endswith(".bmp"):
        return read_bmp_rgb(path)
    sips = shutil.which("sips")
    if sips:
        bmp = os.path.join(tmp_dir, f"{idx}.bmp")
        subprocess.run(
            [sips, "-s", "format", "bmp", path, "--out", bmp],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=True,
        )
        return read_bmp_rgb(bmp)
    try:
        from PIL import Image
    except ImportError as exc:
        raise RuntimeError(
            "Preview decoding requires macOS 'sips', Pillow ('pip install pillow'), or 24-bit .bmp input."
        ) from exc
    im = Image.open(path).convert("RGB")
    return im.width, im.height, im.tobytes()


def render_preview(c3f_path: str, img_paths, out_png: str):
    lut = load_c3f(c3f_path)
    tiles = []
    with tempfile.TemporaryDirectory() as td:
        for idx, jp in enumerate(img_paths):
            w, h, rgb = decode_image_rgb(jp, td, idx)
            g75 = apply_c3f_tetra_rgb(lut, rgb, 0.75)
            g100 = apply_c3f_tetra_rgb(lut, rgb, 1.00)
            tiles.append((w, h, rgb, g75, g100))

    tw = max(t[0] for t in tiles)
    th = max(t[1] for t in tiles)
    pad = 6
    W = 3 * (tw + pad) + pad
    H = len(tiles) * (th + pad) + pad
    canvas = bytearray([20] * (W * H * 3))
    for r_idx, (w, h, t0, t75, t100) in enumerate(tiles):
        for c_idx, tile in enumerate((t0, t75, t100)):
            x0 = pad + c_idx * (tw + pad)
            y0 = pad + r_idx * (th + pad)
            for y in range(h):
                dst = ((y0 + y) * W + x0) * 3
                src = y * w * 3
                canvas[dst : dst + w * 3] = tile[src : src + w * 3]
    write_png(out_png, W, H, bytes(canvas))
    print(f"Wrote preview {out_png} ({W}x{H})")


def main():
    ap = argparse.ArgumentParser(description="Generate CANDY & CANDY 2 pastel 3D LUTs (.cube + .c3f)")
    ap.add_argument("--out-dir", default=os.path.join(FW_ROOT, "luts"), help="Output directory (default: luts/)")
    ap.add_argument("--size", type=int, default=33, help=".cube 3D grid size (default: 33)")
    ap.add_argument("--preview", nargs="*", default=[], help="Optional JPEG(s) to render 3-col (Orig/75%%/100%%) PNG")
    ap.add_argument("--preview-out", default="candy_preview.png", help="Preview PNG output path")
    args = ap.parse_args()

    os.makedirs(args.out_dir, exist_ok=True)
    conv = os.path.join(SCRIPT_DIR, "cube_to_c3f.py")

    for stem, title, fn in (
        ("candy", "CANDY", candy_transform),
        ("candy_2", "CANDY 2", candy2_transform),
    ):
        cube_path = os.path.join(args.out_dir, f"{stem}.cube")
        c3f_path = os.path.join(args.out_dir, f"{stem}.c3f")
        write_cube(cube_path, args.size, title, fn)
        print(f"Wrote {cube_path} ({args.size}^3)")
        subprocess.run([sys.executable, conv, cube_path, c3f_path, "--name", title], check=True)
        subprocess.run([sys.executable, conv, "--verify", c3f_path], check=True)

    if args.preview:
        render_preview(os.path.join(args.out_dir, "candy_2.c3f"), args.preview, args.preview_out)


if __name__ == "__main__":
    main()
