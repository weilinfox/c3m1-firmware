#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0
"""
C3M1 v0.2.0 Firmware Packer & Intel HEX Merger (zero third-party dependencies).

Responsibilities:
  1. Patch the embedded 128-byte C3AP header at offset 0x0200 in app.bin with exact
     4-byte-aligned image_size and IEEE CRC-32 (computed with image_crc32 field = 0).
  2. Emit patched app.bin, app.hex (at 0x08010000), and SD-card upgrade package
     c3m1_app.c3fw (64-byte C3FW header + patched app.bin).
  3. Merge bootloader.bin (at 0x08000000, <= 64 KB) + patched app.bin (at 0x08010000,
     <= 384 KB) into c3m1_full.hex and c3m1_full.bin (strictly < 0x08070000 so
     0x08070000 ShutterCount is NEVER touched).
"""

import argparse
import pathlib
import struct
import sys
import zlib

FLASH_BL_BASE  = 0x08000000
FLASH_BL_MAX   = 0x00010000  # 64 KB
FLASH_APP_BASE = 0x08010000
FLASH_APP_MAX  = 0x00060000  # 384 KB (hard stop before 0x08070000)

APP_HDR_OFF    = 0x0200
APP_HDR_SIZE   = 128
APP_HDR_MAGIC  = 0x50413343  # "C3AP"
FW_PKG_MAGIC   = 0x57463343  # "C3FW"
FW_PKG_VER     = 1


def write_ihex(segments, out_path: pathlib.Path) -> None:
    """Write a list of (base_addr, bytes) segments as standard 32-bit Intel HEX."""
    lines = []
    cur_upper = None
    for base_addr, data in sorted(segments, key=lambda x: x[0]):
        pos = 0
        n = len(data)
        while pos < n:
            addr = base_addr + pos
            upper = (addr >> 16) & 0xFFFF
            if upper != cur_upper:
                # Extended Linear Address record (type 04)
                rec = bytes([0x02, 0x00, 0x00, 0x04, (upper >> 8) & 0xFF, upper & 0xFF])
                ck = (-sum(rec)) & 0xFF
                lines.append(":" + rec.hex().upper() + f"{ck:02X}")
                cur_upper = upper
            chunk_len = min(16, n - pos, 0x10000 - (addr & 0xFFFF))
            chunk = data[pos : pos + chunk_len]
            rec = bytes([chunk_len, (addr >> 8) & 0xFF, addr & 0xFF, 0x00]) + chunk
            ck = (-sum(rec)) & 0xFF
            lines.append(":" + rec.hex().upper() + f"{ck:02X}")
            pos += chunk_len
    lines.append(":00000001FF")
    out_path.write_text("\n".join(lines) + "\n", encoding="ascii")


def main() -> int:
    ap = argparse.ArgumentParser(description="Pack C3M1 App .c3fw and merged full .hex")
    ap.add_argument("--bl-bin", required=True, type=pathlib.Path, help="Bootloader raw .bin")
    ap.add_argument("--app-bin", required=True, type=pathlib.Path, help="Raw linked App .bin")
    ap.add_argument("--out-app-bin", required=True, type=pathlib.Path, help="Patched App .bin")
    ap.add_argument("--out-app-hex", required=True, type=pathlib.Path, help="Patched App .hex")
    ap.add_argument("--out-c3fw", required=True, type=pathlib.Path, help="SD upgrade package .c3fw")
    ap.add_argument("--out-full-hex", required=True, type=pathlib.Path, help="Merged BL+App .hex")
    ap.add_argument("--out-full-bin", required=True, type=pathlib.Path, help="Merged BL+App .bin")
    args = ap.parse_args()

    bl_data = args.bl_bin.read_bytes()
    app_raw = bytearray(args.app_bin.read_bytes())

    if len(bl_data) == 0 or len(bl_data) > FLASH_BL_MAX:
        sys.exit(f"ERROR: Bootloader size {len(bl_data)} B exceeds 64 KB limit ({FLASH_BL_MAX} B)")
    if len(app_raw) < APP_HDR_OFF + APP_HDR_SIZE:
        sys.exit(f"ERROR: App binary too small ({len(app_raw)} B)")

    # Pad App to 4-byte boundary so halfword/word Flash verification is exact
    if (len(app_raw) & 3) != 0:
        app_raw.extend(b"\xFF" * (4 - (len(app_raw) & 3)))
    if len(app_raw) > FLASH_APP_MAX:
        sys.exit(f"ERROR: App size {len(app_raw)} B exceeds 384 KB limit ({FLASH_APP_MAX} B)")

    app_msp, app_rst = struct.unpack_from("<II", app_raw, 0)
    if app_msp < 0x20001A00 or app_msp > 0x20010000 or (app_msp & 7) != 0:
        sys.exit(f"ERROR: Invalid App initial MSP 0x{app_msp:08X}")
    if (app_rst & 1) == 0 or app_rst < (FLASH_APP_BASE + APP_HDR_OFF + APP_HDR_SIZE) or app_rst >= (FLASH_APP_BASE + FLASH_APP_MAX):
        sys.exit(f"ERROR: Invalid App Reset_Handler 0x{app_rst:08X}")

    magic, hdr_ver, target_addr, _, _, min_maj, min_min = struct.unpack_from("<IIIIIHH", app_raw, APP_HDR_OFF)
    if magic != APP_HDR_MAGIC:
        sys.exit(f"ERROR: Missing C3AP magic at 0x{APP_HDR_OFF:X}: got 0x{magic:08X}")
    if target_addr != FLASH_APP_BASE:
        sys.exit(f"ERROR: Unexpected App target_addr 0x{target_addr:08X} != 0x{FLASH_APP_BASE:08X}")

    fw_ver_bytes = bytes(app_raw[APP_HDR_OFF + 0x1C : APP_HDR_OFF + 0x2C])
    git_bytes    = bytes(app_raw[APP_HDR_OFF + 0x2C : APP_HDR_OFF + 0x3C])

    # Patch image_size and compute IEEE CRC-32 with image_crc32 field zeroed
    struct.pack_into("<II", app_raw, APP_HDR_OFF + 0x0C, len(app_raw), 0)
    app_crc = zlib.crc32(app_raw) & 0xFFFFFFFF
    struct.pack_into("<I", app_raw, APP_HDR_OFF + 0x10, app_crc)

    app_patched = bytes(app_raw)
    payload_crc = zlib.crc32(app_patched) & 0xFFFFFFFF

    # Build 64-byte C3FW SD upgrade header
    hdr_body = struct.pack(
        "<IIIIIHH16s16sI",
        FW_PKG_MAGIC,
        FW_PKG_VER,
        FLASH_APP_BASE,
        len(app_patched),
        payload_crc,
        min_maj,
        min_min,
        fw_ver_bytes,
        git_bytes,
        0,
    )
    assert len(hdr_body) == 60
    hdr_crc = zlib.crc32(hdr_body) & 0xFFFFFFFF
    pkg_hdr = hdr_body + struct.pack("<I", hdr_crc)
    assert len(pkg_hdr) == 64

    args.out_app_bin.write_bytes(app_patched)
    write_ihex([(FLASH_APP_BASE, app_patched)], args.out_app_hex)
    args.out_c3fw.write_bytes(pkg_hdr + app_patched)

    # Merged full image: BL at 0x08000000 + 0xFF gap + App at 0x08010000 (strictly < 0x08070000)
    write_ihex([(FLASH_BL_BASE, bl_data), (FLASH_APP_BASE, app_patched)], args.out_full_hex)
    full_bin = bl_data + (b"\xFF" * (FLASH_BL_MAX - len(bl_data))) + app_patched
    assert len(full_bin) <= FLASH_BL_MAX + FLASH_APP_MAX
    args.out_full_bin.write_bytes(full_bin)

    ver_str = fw_ver_bytes.split(b"\x00", 1)[0].decode("ascii", "replace")
    git_str = git_bytes.split(b"\x00", 1)[0].decode("ascii", "replace")
    print(
        f"[pack] BL={len(bl_data)} B ({len(bl_data)/1024:.1f} KB / 64 KB) | "
        f"App={len(app_patched)} B ({len(app_patched)/1024:.1f} KB / 384 KB) | "
        f"{ver_str} ({git_str}) | C3AP_CRC=0x{app_crc:08X} | PKG_CRC=0x{payload_crc:08X}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
