#!/usr/bin/env python3
# SPDX-License-Identifier: CC-BY-NC-SA-4.0
"""
Pack C3M1_patched_dng_tear_orient.hex into a flashable C3BL ABI 2.0 App
(c3m1_factory_app.c3fw + .hex + .bin) with:
  1. Rigid Flash relocation +0x10400 (0x08010400..0x0801ED13, 1024 B VTOR aligned)
     and SRAM relocation +0x1600 (0x20001600..0x20003658), leaving BL_RAM
     (0x20000000..0x200015DF) and C3M1_BL_MBOX (0x200015E0..0x200015FF) intact.
  2. Native C3BL ABI 2.0 multi-slot wear-leveled shutter counter support
     (auto-compatible with both 1022-slot WL and stock single-slot 0x08070000),
     via SysTick forwarding + stmflash_read/write bridging.
  3. In-app long-press KEY4X (PF3 >= 1.5 s in live view) soft-reboot into
     C3BL Rescue Mode via C3M1_MBOX_CMD_RESCUE (in addition to hardware 4X-on-boot).
"""

import argparse
import hashlib
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
DEFAULT_IN = SCRIPT_DIR / "C3M1_patched_dng_tear_orient.hex"
HOOKS_ASM  = SCRIPT_DIR / "c3bl_factory_hooks.s"

# C3BL ABI 2.0 constants (shared/c3m1_bl_api.h)
FLASH_ORIG_BASE = 0x08000000
FLASH_APP_BASE  = 0x08010000
FLASH_APP_MAX   = 0x00060000  # 384 KB hard cap before 0x08070000
APP_HDR_OFF     = 0x0200
APP_HDR_SIZE    = 128
APP_HDR_MAGIC   = 0x50413343  # "C3AP"
APP_HDR_VER     = 1
FW_PKG_MAGIC    = 0x57463343  # "C3FW"
FW_PKG_VER      = 1
MIN_BL_ABI_MAJ  = 2
MIN_BL_ABI_MIN  = 0

ENTRY_STUB_OFF  = 0x0280
FACTORY_OFF     = 0x0400
FLASH_DELTA     = (FLASH_APP_BASE + FACTORY_OFF) - FLASH_ORIG_BASE  # +0x10400
SRAM_DELTA      = 0x1600      # 0x20000000 -> 0x20001600 (C3M1_SRAM_APP_BASE)
HOOK_BSS_EXTRA  = 0x10        # 16 bytes at 0x20003648..0x20003657
HOOKS_BASE_ADDR = FLASH_APP_BASE + 0xED20  # 0x0801ED20

# Factory binary structural bounds (verified on C3M1_patched_dng_tear_orient.bin)
ORIG_SIZE       = 0xE914      # 59,668 bytes
FONT_START      = 0x82C8
FONT_END        = 0xE75C
ORIG_SRAM_END   = 0x20002048
ORIG_MSP        = 0x20010000

EXPECTED_FLASH_RELOCS = 153
EXPECTED_SRAM_RELOCS  = 132

# Known non-LDR absolute Flash pointer tables inside the factory binary
FLASH_TABLE_OFFSETS = (
    set(range(0x0004, 0x0130, 4))        # Vector table (non-zero entries)
    | set(range(0x0390C, 0x03958, 4))    # Switch jump table #1 (19 entries)
    | set(range(0x07BB0, 0x07C08, 4))    # Switch jump table #2 (22 entries)
    | set(range(0x0E814, 0x0E828, 4))    # SD_Driver struct (5 function ptrs)
    | {0x0E85C, 0x0E860, 0x0E910}        # .init_array, .fini_array, dng_lock_trampoline
)

# Known .data SRAM pointers (initialized globals)
DATA_SRAM_OFFSETS = {0x0E878, 0x0E87C, 0x0E880, 0x0E8C0}

# Symbols holding _ebss and _end that must be extended by +HOOK_BSS_EXTRA
BSS_END_OFFSETS = {0x01BA4, 0x01A0C}


def parse_ihex(path: pathlib.Path) -> tuple[int, bytearray]:
    chunks: dict[int, bytes] = {}
    upper = 0
    saw_eof = False
    for lineno, line in enumerate(path.read_text(encoding="ascii").splitlines(), 1):
        line = line.strip()
        if not line:
            continue
        if not line.startswith(":"):
            raise ValueError(f"{path}:{lineno}: invalid Intel HEX line")
        raw = bytes.fromhex(line[1:])
        if len(raw) < 5 or len(raw) != raw[0] + 5 or (sum(raw) & 0xFF) != 0:
            raise ValueError(f"{path}:{lineno}: bad length or checksum")
        addr = (raw[1] << 8) | raw[2]
        rtype = raw[3]
        payload = raw[4:-1]
        if rtype == 0:
            chunks[upper + addr] = payload
        elif rtype == 1:
            saw_eof = True
            break
        elif rtype == 4:
            upper = int.from_bytes(payload, "big") << 16
        elif rtype == 5:
            pass
        else:
            raise ValueError(f"{path}:{lineno}: unsupported record type 0x{rtype:02X}")
    if not saw_eof or not chunks:
        raise ValueError(f"{path}: incomplete Intel HEX")
    base = min(chunks)
    end = max(a + len(p) for a, p in chunks.items())
    buf = bytearray(b"\xFF" * (end - base))
    for a, p in chunks.items():
        buf[a - base : a - base + len(p)] = p
    return base, buf


def write_ihex(path: pathlib.Path, base_addr: int, data: bytes) -> None:
    lines = []
    cur_upper = None
    pos = 0
    n = len(data)
    while pos < n:
        addr = base_addr + pos
        upper = (addr >> 16) & 0xFFFF
        if upper != cur_upper:
            rec = bytes([0x02, 0x00, 0x00, 0x04, (upper >> 8) & 0xFF, upper & 0xFF])
            lines.append(":" + rec.hex().upper() + f"{(-sum(rec)) & 0xFF:02X}")
            cur_upper = upper
        chunk_len = min(16, n - pos, 0x10000 - (addr & 0xFFFF))
        chunk = data[pos : pos + chunk_len]
        rec = bytes([chunk_len, (addr >> 8) & 0xFF, addr & 0xFF, 0x00]) + chunk
        lines.append(":" + rec.hex().upper() + f"{(-sum(rec)) & 0xFF:02X}")
        pos += chunk_len
    lines.append(":00000001FF")
    path.write_text("\n".join(lines) + "\n", encoding="ascii")


def encode_thumb2_bl(src_addr: int, dst_addr: int) -> bytes:
    """Encode ARM Thumb-2 32-bit BL instruction (little-endian two halfwords)."""
    dst_even = dst_addr & ~1
    imm = dst_even - (src_addr + 4)
    if (imm & 1) != 0 or not (-(1 << 24) <= imm < (1 << 24)):
        raise ValueError(f"BL target out of range: 0x{src_addr:08X} -> 0x{dst_addr:08X}")
    s = (imm >> 24) & 1
    i1 = (imm >> 23) & 1
    i2 = (imm >> 22) & 1
    imm10 = (imm >> 12) & 0x3FF
    imm11 = (imm >> 1) & 0x7FF
    j1 = (~(i1 ^ s)) & 1
    j2 = (~(i2 ^ s)) & 1
    hw1 = 0xF000 | (s << 10) | imm10
    hw2 = 0xD000 | (j1 << 13) | (1 << 12) | (j2 << 11) | imm11
    return struct.pack("<HH", hw1, hw2)


def assemble_hooks(asm_path: pathlib.Path) -> tuple[bytes, bytes, dict[str, int]]:
    """Assemble c3bl_factory_hooks.s into (.entry_stub bytes, .hooks bytes, symbols)."""
    ld_script = f"""
SECTIONS {{
    .entry_stub 0x{FLASH_APP_BASE + ENTRY_STUB_OFF:08X} : {{ *(.entry_stub) }}
    .hooks      0x{HOOKS_BASE_ADDR:08X} : {{ *(.hooks) }}
}}
"""
    with tempfile.TemporaryDirectory() as tmp:
        tmp_p = pathlib.Path(tmp)
        obj = tmp_p / "hooks.o"
        elf = tmp_p / "hooks.elf"
        lds = tmp_p / "hooks.ld"
        stub_bin = tmp_p / "entry_stub.bin"
        hooks_bin = tmp_p / "hooks.bin"
        lds.write_text(ld_script, encoding="ascii")

        subprocess.run(
            ["arm-none-eabi-as", "-mcpu=cortex-m3", "-mthumb", str(asm_path), "-o", str(obj)],
            check=True,
        )
        subprocess.run(
            ["arm-none-eabi-ld", "-T", str(lds), str(obj), "-o", str(elf)],
            check=True,
        )
        subprocess.run(
            ["arm-none-eabi-objcopy", "-O", "binary", "-j", ".entry_stub", str(elf), str(stub_bin)],
            check=True,
        )
        subprocess.run(
            ["arm-none-eabi-objcopy", "-O", "binary", "-j", ".hooks", str(elf), str(hooks_bin)],
            check=True,
        )
        nm_out = subprocess.check_output(["arm-none-eabi-nm", str(elf)], text=True)
        syms: dict[str, int] = {}
        for line in nm_out.splitlines():
            parts = line.split()
            if len(parts) == 3:
                syms[parts[2]] = int(parts[0], 16)
        return stub_bin.read_bytes(), hooks_bin.read_bytes(), syms


def find_pcrel_ldr_targets(buf: bytes) -> set[int]:
    """Scan all 16-bit LDR and 32-bit LDR.W PC-relative literal pool target offsets."""
    n = len(buf)
    targets: set[int] = set()
    for start, end in ((0x01E0, 0x7EB0), (0xE900, n)):
        for off in range(start, end - 1, 2):
            hw = struct.unpack_from("<H", buf, off)[0]
            if (hw & 0xF800) == 0x4800:
                t = ((off + 4) & ~3) + (hw & 0xFF) * 4
                if t + 4 <= n:
                    targets.add(t)
            if off + 4 <= end and hw in (0xF8DF, 0xF85F):
                hw2 = struct.unpack_from("<H", buf, off + 2)[0]
                base = (off + 4) & ~3
                t = base + (hw2 & 0xFFF) if hw == 0xF8DF else base - (hw2 & 0xFFF)
                if 0 <= t <= n - 4:
                    targets.add(t)
    return targets


def patch_checked(buf: bytearray, off: int, expected: bytes, replacement: bytes, desc: str) -> None:
    actual = bytes(buf[off : off + len(expected)])
    if actual != expected:
        raise RuntimeError(
            f"Mismatch at factory +0x{off:05X} ({desc}): "
            f"expected {expected.hex(' ')}, got {actual.hex(' ')}"
        )
    buf[off : off + len(replacement)] = replacement
    print(f"  [HOOK] +0x{off:05X} (0x{FLASH_APP_BASE + FACTORY_OFF + off:08X}) {desc}")


def verify_c3bl_app(app_bin: bytes, pkg_bin: bytes) -> None:
    """Replicate Bootloader bl_verify_app_in_flash() and C3FW header validation."""
    if len(app_bin) < APP_HDR_OFF + APP_HDR_SIZE or len(app_bin) > FLASH_APP_MAX or (len(app_bin) & 3) != 0:
        raise AssertionError(f"Invalid App size {len(app_bin)}")

    msp, rst = struct.unpack_from("<II", app_bin, 0)
    assert 0x20001A00 <= msp <= 0x20010000 and (msp & 7) == 0, f"Bad MSP 0x{msp:08X}"
    assert (rst & 1) == 1 and (FLASH_APP_BASE + APP_HDR_OFF + APP_HDR_SIZE) <= rst < (FLASH_APP_BASE + FLASH_APP_MAX), (
        f"Bad Reset 0x{rst:08X}"
    )

    magic, hdr_ver, target_addr, img_sz, img_crc, min_maj, min_min = struct.unpack_from(
        "<IIIIIHH", app_bin, APP_HDR_OFF
    )
    assert magic == APP_HDR_MAGIC, f"Bad C3AP magic 0x{magic:08X}"
    assert hdr_ver == APP_HDR_VER, f"Bad C3AP hdr_ver {hdr_ver}"
    assert target_addr == FLASH_APP_BASE, f"Bad target_addr 0x{target_addr:08X}"
    assert img_sz == len(app_bin), f"image_size {img_sz} != {len(app_bin)}"
    assert min_maj == MIN_BL_ABI_MAJ and min_min == MIN_BL_ABI_MIN

    crc_off = APP_HDR_OFF + 0x10
    calc_crc = zlib.crc32(app_bin[:crc_off] + b"\x00\x00\x00\x00" + app_bin[crc_off + 4 :]) & 0xFFFFFFFF
    assert calc_crc == img_crc, f"C3AP CRC mismatch 0x{calc_crc:08X} != 0x{img_crc:08X}"

    # Verify C3FW package header
    assert len(pkg_bin) == 64 + len(app_bin)
    pmag, pver, paddr, psz, pcrc, pmaj, pmin = struct.unpack_from("<IIIIIHH", pkg_bin, 0)
    hdr_crc = struct.unpack_from("<I", pkg_bin, 60)[0]
    assert pmag == FW_PKG_MAGIC and pver == FW_PKG_VER and paddr == FLASH_APP_BASE
    assert psz == len(app_bin) and pmaj == MIN_BL_ABI_MAJ and pmin == MIN_BL_ABI_MIN
    assert (zlib.crc32(pkg_bin[:60]) & 0xFFFFFFFF) == hdr_crc
    assert (zlib.crc32(pkg_bin[64:]) & 0xFFFFFFFF) == pcrc

    # Verify relocated factory vector table alignment & Reset_Handler
    f_msp, f_rst = struct.unpack_from("<II", app_bin, FACTORY_OFF)
    assert f_msp == ORIG_MSP
    assert f_rst == (0x08001B61 + FLASH_DELTA)


def main() -> int:
    ap = argparse.ArgumentParser(description="Repack patched C3M1 factory hex as a C3BL ABI 2.0 App")
    ap.add_argument("--in", dest="in_hex", type=pathlib.Path, default=DEFAULT_IN, help="Input factory .hex")
    ap.add_argument(
        "--out-prefix",
        type=pathlib.Path,
        default=SCRIPT_DIR / "c3m1_factory_app",
        help="Output path prefix (writes .c3fw, .hex, .bin)",
    )
    args = ap.parse_args()

    base, orig_buf = parse_ihex(args.in_hex)
    if base != FLASH_ORIG_BASE or len(orig_buf) != ORIG_SIZE:
        sys.exit(f"ERROR: Expected 0x{FLASH_ORIG_BASE:08X} ({ORIG_SIZE} B), got 0x{base:08X} ({len(orig_buf)} B)")

    in_sha = hashlib.sha256(orig_buf).hexdigest()[:16]
    print(f"Loaded {args.in_hex.name}: {len(orig_buf)} B (sha256={in_sha}...)")

    # 1. Assemble entry stub + runtime hooks
    stub_bytes, hooks_bytes, syms = assemble_hooks(HOOKS_ASM)
    assert len(stub_bytes) <= (FACTORY_OFF - ENTRY_STUB_OFF), f"Entry stub too large ({len(stub_bytes)} B)"
    print(
        f"Assembled hooks: .entry_stub={len(stub_bytes)} B @ 0x{syms['c3bl_entry_stub']:08X}, "
        f".hooks={len(hooks_bytes)} B @ 0x{HOOKS_BASE_ADDR:08X}"
    )

    # 2. Discover & relocate all Flash (+0x10400) and SRAM (+0x1600) pointers
    ldr_targets = find_pcrel_ldr_targets(bytes(orig_buf))
    reloc = bytearray(orig_buf)
    flash_relocs = 0
    sram_relocs = 0

    for off in range(0, ORIG_SIZE - 3, 4):
        if FONT_START <= off < FONT_END:
            continue
        w = struct.unpack_from("<I", orig_buf, off)[0]

        # Flash pointers in [0x08000000, 0x0800E914)
        if FLASH_ORIG_BASE <= w < (FLASH_ORIG_BASE + ORIG_SIZE):
            if off in FLASH_TABLE_OFFSETS or off in ldr_targets:
                struct.pack_into("<I", reloc, off, w + FLASH_DELTA)
                flash_relocs += 1
            else:
                raise RuntimeError(f"Unexpected Flash-range word at +0x{off:05X}: 0x{w:08X}")

        # SRAM pointers in [0x20000000, 0x20002048]
        elif 0x20000000 <= w <= ORIG_SRAM_END:
            if off in DATA_SRAM_OFFSETS or off in ldr_targets:
                new_w = w + SRAM_DELTA
                if off in BSS_END_OFFSETS:
                    assert w == ORIG_SRAM_END, f"Unexpected BSS end 0x{w:08X} at +0x{off:05X}"
                    new_w += HOOK_BSS_EXTRA
                struct.pack_into("<I", reloc, off, new_w)
                sram_relocs += 1
            else:
                # Only the 3 verified live Thumb instruction pairs ending in movs r0, #0 (0x2000)
                if off not in (0x01520, 0x03450, 0x0538C):
                    raise RuntimeError(f"Unexpected SRAM-range word at +0x{off:05X}: 0x{w:08X}")

    assert flash_relocs == EXPECTED_FLASH_RELOCS, f"Flash reloc count {flash_relocs} != {EXPECTED_FLASH_RELOCS}"
    assert sram_relocs == EXPECTED_SRAM_RELOCS, f"SRAM reloc count {sram_relocs} != {EXPECTED_SRAM_RELOCS}"
    print(f"Relocated {flash_relocs} Flash ptrs (+0x{FLASH_DELTA:X}) and {sram_relocs} SRAM ptrs (+0x{SRAM_DELTA:X})")

    # 3. Apply C3BL ABI 2.0 runtime hooks inside relocated factory image
    f_base = FLASH_APP_BASE + FACTORY_OFF

    # 3a. SysTick_Handler vector (index 15 = offset 0x3C) -> c3bl_systick_hook
    patch_checked(
        reloc,
        0x0003C,
        expected=struct.pack("<I", 0x08001985 + FLASH_DELTA),
        replacement=struct.pack("<I", syms["c3bl_systick_hook"] | 1),
        desc=f"SysTick_Handler -> c3bl_systick_hook (0x{syms['c3bl_systick_hook']:08X})",
    )

    # 3b. 0x08070000 shutter counter reads -> c3bl_shutter_read (C3M1_BL->flash_counter_load)
    patch_checked(
        reloc,
        0x00BA4,
        expected=bytes.fromhex("01 f0 80 ff"),  # bl 0x08002AA8
        replacement=encode_thumb2_bl(f_base + 0x00BA4, syms["c3bl_shutter_read"]),
        desc=f"camera_save_dng read -> c3bl_shutter_read (0x{syms['c3bl_shutter_read']:08X})",
    )
    patch_checked(
        reloc,
        0x012D6,
        expected=bytes.fromhex("01 f0 e7 fb"),  # bl 0x08002AA8
        replacement=encode_thumb2_bl(f_base + 0x012D6, syms["c3bl_shutter_read"]),
        desc=f"main init read -> c3bl_shutter_read (0x{syms['c3bl_shutter_read']:08X})",
    )

    # 3c. 0x08070000 shutter counter writes -> c3bl_shutter_write (C3M1_BL->flash_counter_save)
    patch_checked(
        reloc,
        0x00BE8,
        expected=bytes.fromhex("01 f0 8a ff"),  # bl 0x08002B00
        replacement=encode_thumb2_bl(f_base + 0x00BE8, syms["c3bl_shutter_write"]),
        desc=f"camera_save_dng write -> c3bl_shutter_write (0x{syms['c3bl_shutter_write']:08X})",
    )
    patch_checked(
        reloc,
        0x014C4,
        expected=bytes.fromhex("01 f0 1c fb"),  # bl 0x08002B00
        replacement=encode_thumb2_bl(f_base + 0x014C4, syms["c3bl_shutter_write"]),
        desc=f"main PA8 reset write -> c3bl_shutter_write (0x{syms['c3bl_shutter_write']:08X})",
    )

    # 3d. Main loop top HAL_GetTick() -> c3bl_main_loop_hook (72MHz sync + 4X hold >=1.5s Rescue reboot)
    patch_checked(
        reloc,
        0x014F2,
        expected=bytes.fromhex("01 f0 bf fb"),  # bl 0x08002C74
        replacement=encode_thumb2_bl(f_base + 0x014F2, syms["c3bl_main_loop_hook"]),
        desc=f"main loop HAL_GetTick -> c3bl_main_loop_hook (0x{syms['c3bl_main_loop_hook']:08X})",
    )

    # 4. Assemble complete App binary at 0x08010000
    hooks_off = HOOKS_BASE_ADDR - FLASH_APP_BASE
    assert FACTORY_OFF + len(reloc) <= hooks_off
    total_size = hooks_off + len(hooks_bytes)
    if (total_size & 3) != 0:
        total_size += 4 - (total_size & 3)

    app_raw = bytearray(b"\xFF" * total_size)

    # App vector table at 0x08010000: MSP & Reset point to entry stub, while vectors [2..75]
    # mirror the relocated factory table so NMI/HardFault remain valid before VTOR switches.
    struct.pack_into("<II", app_raw, 0x0000, ORIG_MSP, syms["c3bl_entry_stub"] | 1)
    app_raw[0x0008 : 0x0130] = reloc[0x0008 : 0x0130]

    # Place entry stub, relocated factory image, and runtime hooks
    app_raw[ENTRY_STUB_OFF : ENTRY_STUB_OFF + len(stub_bytes)] = stub_bytes
    app_raw[FACTORY_OFF : FACTORY_OFF + len(reloc)] = reloc
    app_raw[hooks_off : hooks_off + len(hooks_bytes)] = hooks_bytes

    # Build 128-byte C3AP header at 0x0200 (matches shared/c3m1_bl_api.h c3m1_app_hdr_t)
    fw_ver_bytes = b"factory-c3bl".ljust(16, b"\x00")
    git_bytes    = b"dng-wl-4x".ljust(16, b"\x00")
    btime_bytes  = b"C3M1 Factory+C3BL".ljust(24, b"\x00")
    c3ap_hdr = struct.pack(
        "<IIIIIHHBBBB16s16s24s11I",
        APP_HDR_MAGIC,
        APP_HDR_VER,
        FLASH_APP_BASE,
        len(app_raw),
        0,  # image_crc32 zeroed while computing CRC
        MIN_BL_ABI_MAJ,
        MIN_BL_ABI_MIN,
        0, 1, 0, 0,
        fw_ver_bytes,
        git_bytes,
        btime_bytes,
        *([0] * 11),
    )
    assert len(c3ap_hdr) == APP_HDR_SIZE
    app_raw[APP_HDR_OFF : APP_HDR_OFF + APP_HDR_SIZE] = c3ap_hdr

    app_crc = zlib.crc32(app_raw) & 0xFFFFFFFF
    struct.pack_into("<I", app_raw, APP_HDR_OFF + 0x10, app_crc)
    app_bytes = bytes(app_raw)

    # Build 64-byte C3FW SD upgrade header
    payload_crc = zlib.crc32(app_bytes) & 0xFFFFFFFF
    pkg_body = struct.pack(
        "<IIIIIHH16s16sI",
        FW_PKG_MAGIC,
        FW_PKG_VER,
        FLASH_APP_BASE,
        len(app_bytes),
        payload_crc,
        MIN_BL_ABI_MAJ,
        MIN_BL_ABI_MIN,
        fw_ver_bytes,
        git_bytes,
        0,
    )
    assert len(pkg_body) == 60
    pkg_hdr = pkg_body + struct.pack("<I", zlib.crc32(pkg_body) & 0xFFFFFFFF)
    pkg_bytes = pkg_hdr + app_bytes

    # 5. Built-in self-verification
    verify_c3bl_app(app_bytes, pkg_bytes)

    out_c3fw = args.out_prefix.with_suffix(".c3fw")
    out_hex  = args.out_prefix.with_suffix(".hex")
    out_bin  = args.out_prefix.with_suffix(".bin")

    out_c3fw.write_bytes(pkg_bytes)
    write_ihex(out_hex, FLASH_APP_BASE, app_bytes)
    out_bin.write_bytes(app_bytes)

    print(
        f"[OK] Packed C3BL ABI {MIN_BL_ABI_MAJ}.{MIN_BL_ABI_MIN} factory App: "
        f"{len(app_bytes)} B ({len(app_bytes)/1024:.2f} KB / 384 KB) | "
        f"end=0x{FLASH_APP_BASE + len(app_bytes):08X} | "
        f"C3AP_CRC=0x{app_crc:08X} | PKG_CRC=0x{payload_crc:08X}"
    )
    print(f"  -> {out_c3fw} ({len(pkg_bytes)} B)")
    print(f"  -> {out_hex} ({out_hex.stat().st_size} B)")
    print(f"  -> {out_bin} ({len(app_bytes)} B)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
