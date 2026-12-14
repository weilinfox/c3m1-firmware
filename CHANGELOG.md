# Changelog

> **Language**: **English** | [中文](./CHANGELOG_cn.md)

All notable changes to `c3m1-firmware` are documented in this file.

## [Unreleased]

## [v0.2.8] - 2026-12-14

See [docs/releases/v0.2.8.md](./docs/releases/v0.2.8.md) for detailed release notes.

### Added
- **Bootloader Rescue Mode Dial `.c3fw` Firmware Selector (`bootloader/Src/bl_update.{h,c}`, `bootloader/Src/bl_main.c`)**:
  - Scans up to 8 `.c3fw` firmware packages under `/CAYE_FW/` (`BL_FW_NAME_MAX = 64`), allowing shutter-dial browsing (`[DIAL] SELECT`), manual flashing (`[SHOT] FLASH`, preserving `.c3fw` files on SD with `rename_done = 0` for effortless dual-firmware switching), `[4X] RESCAN`, and `[ASA] BOOT APP`;
  - Strictly preserves `C3BL ABI 2.0` (`+0 B` `BL_RAM`), illuminates the Rescue UI before waiting for `4X` key release, and guards manual `SHOT` flashing with RTT `screen_dirty` safety.
- **Stock Factory Firmware Repacked as `C3BL ABI 2.0` App (`c3m1-factory-patch/{c3bl_factory_hooks.s,pack_c3bl_app.py,c3m1_factory_app.{c3fw,hex,bin},README*.md}`)**:
  - Relocated `C3M1_patched_dng_tear_orient.hex` (`Flash +0x10400`, `SRAM +0x1600`) into a flashable `C3BL ABI 2.0` App (`/CAYE_FW/c3m1_factory_app.c3fw`) that coexists with `/CAYE_FW/c3m1_app.c3fw` on the SD card;
  - Bridges stock shutter counter reads/increments to C3BL's multi-slot wear-leveled counter (`WEAR-LVL` / `STOCK`) and adds live-view long-press `4X ≥ 1.5 s` soft-reboot into C3BL Rescue Mode to switch back to C3M1 firmware in-camera.
- **Commercial Build Logo Exclusion & FOSSA Compliance (`Core/Src/boot_anim.c`, `Makefile`, `.github/workflows/{ci,release}.yml`, `README*.md`)**:
  - Added `C3M1_BOOT_LOGO=0/1` build flag (CI-verified zero symbol leakage of reserved `白玉楼制作所` boot branding when `C3M1_BOOT_LOGO=0`);
  - Added the passing FOSSA license scan badge to `README.md` and `README_cn.md`.

### Changed
- **Dual-Licensing & Full Third-Party Compliance Cleanup (`LICENSE*`, `NOTICE`, `c3m1-factory-patch/LICENSE`, `Drivers/BSP/*`, `Drivers/SYSTEM/*`, `Middlewares/Third_Party/FatFs/src/diskio.c`, `Core/Src/sdio.c`, `FATFS/Target/bsp_driver_sd.c`)**:
  - Independently rewrote legacy BSP and system drivers (`lcd`, `key`, `exti`, `stmflash`, `delay`, `sccb`, `ov7725`, `sys.h`) and replaced legacy `st-bsd-restricted` ST FatFs middleware glue with a clean FatFs R0.15a `diskio.c` (with SD hot-swap robustness);
  - Dual-licensed all original and independently rewritten firmware source code under **`PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0`**, isolating `c3m1-factory-patch/` under `CC-BY-NC-SA-4.0` and bundling all required license/notice texts in CI and Release archives (FOSSA license scan passing).
- **Ark Pixel 12/16 Embedded ASCII Bitmap Font (`Drivers/BSP/LCD/lcdfont.h`, `scripts/gen_ascii_font.py`, `NOTICE`, `README*.md`)**:
  - Switched embedded `6×12`, `8×16`, and `2×` `12×24` ASCII bitmap tables to hand-crafted **Ark Pixel Font `v2026.09.01`** (`OFL-1.1`, `8 px` / `10 px` cap heights, `0` clipped pixels, pure-Python BDF generator) for crisp CJK+ASCII menu and HUD legibility.

## [v0.2.7] - 2026-12-14

See [docs/releases/v0.2.7.md](./docs/releases/v0.2.7.md) for detailed release notes.

### Added
- **In-Camera Per-Body Dark-Frame Black-Level Calibration (`Core/Inc/c3m1_cfg.h`, `Core/Src/c3m1_cfg.c`, `Core/Src/main.c`, `Core/Src/menu.c`, `Core/Inc/c3m1_i18n.h`, `Core/Src/c3m1_i18n.c`, `Core/Inc/c3m1_cjk_font.h`, `Drivers/BSP/OV7725/ov7725*`)**:
  - Replaced legacy single-unit 36 MHz black-level tables with a universal 12 MHz uncalibrated fallback (`TGT_* = 0x80`, symmetric 4-channel `1×: 16 ADU → ≥16×: 0 ADU`);
  - Added `CAMERA SETTINGS > DARK CALIBRATION` (4-language UI + regenerated `447`-glyph CJK font) that measures 4 gain anchors (`[1×, 4×, 16×, 31×]`, `settle = 8` frames, light-leak guard, actual dark frames counted into `ShutterCount`) and persists an independent 44-byte strict-8.3 per-body file `0:CAYE_CFG/BL<6HEX>.BIN` keyed by 24-bit CRC-32 of the STM32 96-bit UID (`.TMP` atomic write/recovery, zero `c3m1.cfg` schema change, `FORMAT SD` preservation, automatic `TGT = 0x80` isolation inside `opt_rx_run_modal`, cross-body verified on two units).
- **ISO-Scaled DNG `NoiseProfile` (`0xC761`) (`Core/Src/c3m1_dng.c`)**:
  - Replaced fixed ISO-100 noise pairs with pure-integer IEEE-754 binary64 encoding (`f64_rat_bits`, 0 soft-float) scaling dynamically with `exif->iso` (`S = 8.85e-4·(ISO/100)`, `O = 1.00e-6·(ISO/100)²`).
- **Calibrated `C3M1 4mm F2.1` Lens Preset & Bundled Film-Inspired 3D LUTs (`Core/Src/c3m1_cfg.c`, `luts/{p400,p400_plus,g200,g200_v,c800}.{c3f,cube}`, `scripts/gen_{p400,g200,c800}_lut.py`)**:
  - Populated `C3M1 4mm F2.1` calibration (`distort = -0.100`, `vignette = +1.30`);
  - Added parametric film-inspired 3D LUTs (`P400 / P400Plus`, `G200 / G200V`, `C800` tungsten cinema) and GitHub Pages bilingual online optical flasher & LUT catalog (`tools/c3m1_optical_tx.html`).

### Improved
- **Expanded Optical Center Range to `±120 px` (`Core/Inc/c3m1_cfg.h`, `Core/Inc/c3m1_dng.h`, `Core/Inc/c3m1_jpeg.h`, `Core/Src/c3m1_dng.c`, `Core/Src/c3m1_jpeg.c`, `Core/Src/c3m1_opt_rx.c`, `Core/Src/menu.c`, `Core/Src/playback.c`)**:
  - Expanded `LENS PROFILES > OPTICAL CENTER` from `±64 px` to `±120 px` (`step = 2 px`, exact 1:1 `240 px` menu ruler, zero `c3m1.cfg` schema change, `+0 B` `.bss`), synchronized with `|kr1| <= 0.160 (4/25)`, `super16` 3-row edge safety margin (`0` ring overwrites across all 4 quadrants), and DNG playback limits (`k0 <= 6.0`, `crop_w <= 343`, `cy_q16` ULP margin).
- **Full-Pipeline White-Point Normalization & High-Signal Vignette Headroom (`Core/Src/main.c`, `Core/Src/c3m1_jpeg.c`, `Core/Src/playback.c`)**:
  - Unified `4064 / (4064 - BL_c)` white-point normalization across live viewfinder LUT, DNG thumbnails, Color/B&W JPEG, DNG playback, 1X/4X AE/ETTR metering, and AWB; aligned per-frame HDR `unstep` and removed premature `4064` vignette pre-clamping on thumbnails, playback, and unwarped Color JPEG.

### Fixed
- **OV7725 Datasheet-Compliant Single 12 MHz Clock & Register Cleanup (`Drivers/BSP/OV7725/ov7725*`, `Core/Src/main.c`, `Core/Inc/c3m1_jpeg.h`, `tools/c3m1_optical_tx.html`, `docs/sensor_clock_review.md`, `docs/ov7725_experiments*.md`)**:
  - Migrated OV7725 to single datasheet-compliant 12 MHz internal clock / 6 MHz PCLK (`COM4=0x41`, `CLKRC=0x81`, `COM2=0x00`, `7,653 lines/s`, 15.0 fps) and preserved OV7725 v1.2 Table 6 reset defaults (`CLKRC[7]`, `COM4[0]`, `COM5`, `COM13[1:0]`, `DSP_Ctrl3[4]`, `AWB_Ctrl0[5]`), completely eliminating overclock-induced vertical striping and dark-band ghosting across sensor batches;
  - Rescaled all 15 shutter LUT entries, P-curve, AWB daylight sky guard (`aec <= 8`), slow-shutter/wake/HDR/JSR timeouts, `C3M1_OV7725_UNSTEP_MAX_AEC = 350U`, and optical TX default frame rate (`5 FPS`).

## [v0.2.6] - 2026-12-05

See [docs/releases/v0.2.6.md](./docs/releases/v0.2.6.md) for detailed release notes.

### Added
- **Three Built-In Color 3D LUT Modes (`CANDY` / `CANDY 2` / `CLEAR`) & Bundled LUTs (`Core/Inc/c3m1_lut_candy.h`, `Core/Inc/c3m1_cfg.h`, `Core/Src/c3m1_lut.c`, `Core/Src/menu.c`, `Core/Src/main.c`, `Core/Src/c3m1_dng.c`, `Core/Src/playback.c`, `Core/Src/c3m1_i18n.c`, `Core/Inc/c3m1_cjk_font.h`, `luts/{candy,candy_2,clear_s}.{c3f,cube}`, `scripts/gen_{candy,clear_s}_lut.py`)**:
  - Upgraded built-in **`CANDY`** (`糖果色` / `キャンディ`, `CND`, `C3M1 Candy`) to skin-protected v2 (`luts/candy_2.c3f`, preserving healthy skin hue and softening neutral split-tone) while keeping classic original v1 (`luts/candy.c3f`) built in as **`CANDY 2`** (`糖果色 2` / `キャンディ 2`, `CND2`, `C3M1 Candy 2`);
  - Added built-in **`CLEAR`** (`清透` / `クリア`, `CLR`, `C3M1 Clear`, `luts/clear_s.c3f`) airy translucent `Clear-S` 3D LUT with regenerated 4-language CJK bitmap font (`16px=445` glyphs, `0 overlaps`);
  - Unified built-in 3D LUT dispatch (`C3M1_COLOR_IS_BUILTIN_LUT`, `c3m1_lut_load_builtin_for_mode`, `c3m1_lut_get_builtin_table`) across live `16×32×16` viewfinder, SOOC JPEG, DNG 1.4 embedded looks, `4X` playback, and SD-less operation (`COLOR → CANDY → CANDY 2 → CLEAR → B&W → B&W HC → B&W RED`, `c3m1.cfg` `0..6` backward-compatible, `TOP_HUD_W` widened to `124 px`).

### Improved
- **Planckian Neutral-Corridor AWB & Daylight CCM Refinement (`Core/Src/main.c`, `Core/Src/c3m1_jpeg.c`)**:
  - Added pure-integer Planckian neutral-corridor pixel filtering (`awb_pixel_is_neutral`, rejecting blue sky, green foliage/desks, magenta casts, and saturated yellow/orange/red with a `B/G >= 2/9` blue floor while keeping `2500K–9000K` grays), smooth `[6.25%, 12.5%]` Q4 blending into unbiased full-frame Gray-World (eliminating threshold hunting and normalizing 1X/4X sampling), bright outdoor daylight sky-CCT compression (`AEC <= 25`, `ISO 100–125`), and adaptive 50%/25% IIR tracking;
  - Refined Daylight `5600K` JPEG CCM (`G[-54, 384, -74]`, `B[-18, -110, 384]`, row sums strictly `256`) to reduce subtle pink pull on skin tones and true reds without affecting Tungsten CCM or B&W paths.
- **Viewfinder 3D LUT Vignette Hot-Loop Optimization (`Core/Src/main.c`)**:
  - Optimized the `1X` viewfinder demosaic hot loop when both 3D LUT and radial vignetting are active, recovering live-view framerate.

### Fixed
- **Diagonal Focus Peaking Sawtooth & Post-v0.2.5 Audit Fixes (`Core/Src/main.c`, `Core/Src/menu.c`, `Core/Src/c3m1_dng.c`, `Core/Src/playback.c`, `scripts/gen_cjk_font.py`)**:
  - Eliminated `1×2` vertical brick sawtooth on diagonal edges in `1X` and `4X` live-view focus peaking via vertical NMS and sub-row diagonal alignment with zero FPS cost on flat regions;
  - Fixed `v0.2.5` audit items: `CANDY` vs `SD LUT` state guard, strict optical `.c3f` header/CRC validation, unlinking partial HDR/AEB files on write failure, and expanded `gen_cjk_font.py` layout assertions to all 7 color styles.

## [v0.2.5] - 2026-12-04

See [docs/releases/v0.2.5.md](./docs/releases/v0.2.5.md) for detailed release notes.

### Added
- **Non-destructive DNG 1.4 embedded looks & in-camera `4X` playback filter support (`Core/Inc/c3m1_dng.h`, `Core/Src/c3m1_dng.c`, `Core/Inc/c3m1_lut.h`, `Core/Src/c3m1_lut.c`, `Core/Src/playback.c`, `Core/Src/main.c`)**:
  - Appends standard DNG 1.4 look metadata into a 4-byte-aligned tail appendix after the RAW strip (both single-frame and 12/14/16-bit HDR DNGs; `0 B` extra on plain `COLOR`; fixed `2,048 B` header worst-case `1,956 B`; `0` soft-float via pure-integer IEEE-754 `wr_f32_rat_le()` + piecewise Q12 sRGB OETF; `+0 B` `.bss`): `ProfileName (0xC6F8)`, 33-point monotonic `ProfileToneCurve (0xC6FC)`, `ProfileLookTableDims (0xC725)` (`[12,2,1]` Mono / `[12,4,4]` Color 3D with inverted tone curve), `ProfileLookTableData (0xC726)`, `ProfileLookTableEncoding (0xC7A4 = 1 sRGB)`, and self-contained `DNGPrivateData (0xC634, "CAYE C3M1\0C3PL")` carrying exact `(wr, wg, wb, tone[256])` or `lut[2187] + strength_idx`;
  - Updated `playback.c` to parse `0xC634 (C3PL)` (with legacy `0x010E` fallback) and render embedded Mono 1D and Color 3D looks across `4X` zoom (warped/unwarped, 8-bit/16-bit HDR, with Color 3D LUT applied after `HIGH ISO NR`) and `1X`/`INFO` RAW fallback even if `/LUTS/*.c3f` is later changed or deleted, lazily borrowing idle `s_lut.lut` (`+0 B` `.bss`, auto-restored on exit).
- **Built-in `CANDY` (`糖果色`) 3D LUT mode & `ink_bw`-upgraded `B&W HC` (`Core/Inc/c3m1_lut_candy.h`, `Core/Src/c3m1_jpeg.c`, `Core/Src/c3m1_lut.c`, `Core/Src/main.c`, `Core/Src/menu.c`, `Core/Src/c3m1_i18n.c`, `Core/Inc/c3m1_cjk_font.h`, `luts/ink_bw.c3f`)**:
  - Promoted `luts/candy.c3f` into Flash-resident `C3M1_COLOR_CANDY` (`COLOR → CANDY → B&W → B&W HC → B&W RED`, `2,187 B` `.rodata`, `0 B` `.bss`, works without SD card, live `16×32×16` VF preview with `CND` badge, honors `LUT STRENGTH`, 4-language CJK font updated);
  - Added high-contrast dedicated monochrome LUT `luts/ink_bw.c3f` (`292 B`, `(112, 138, 6)` linear weights, deep black crush `0..41→0`, `~2.19×` midtone punch, crisp white snap `220..255→255`) and upgraded built-in `B&W HC` (`高反差黑白`) to match it across live viewfinder, SOOC grayscale JPEG, DNG thumbnails, embedded DNG looks, and `4X` playback.
- **C3OPT v1 wireless optical firmware/LUT receiver & optical time sync (`Core/Inc/c3m1_opt_rx.h`, `Core/Src/c3m1_opt_rx.c`, `tools/c3m1_optical_tx.html`, `Core/Src/menu.c`)**:
  - Added browser-based optical transmitter (`tools/c3m1_optical_tx.html`) and camera-side `C3OPT v1` receiver (dual-layer RS FEC, streaming ARM Thumb-2 BCJ + LZMA1 `d=16KB` compression, decimated VF fresh-corner tracking, `FOC:cur/pk` focus meter, selective stripe retransmit, instant leading-edge short-press `ASA` exit), launched by long-pulling the film lever inside `CAMERA SETTINGS > PC LINK` (renamed from `SWD PC LINK`);
  - Added 4 Hz 3-frame-verified Optical Time Sync (`C3OPT_TYPE_TIME = 2`) launched by long-pulling the film lever inside Boot `SET DATE/TIME` UI (`< 1 s` clock sync).
- **Hidden offline CMOS TRNG 256-bit Base64 PSK QR generator (`Core/Inc/c3m1_trng_qr.h`, `Core/Src/c3m1_trng_qr.c`, `Core/Src/menu.c`)**:
  - Added offline CMOS dark-noise hardware TRNG accessible from `CAMERA INFO` with 4-tier entropy ladder, health checks, SHA-256 conditioning, and a low-glare muted-cyan (`0x238E`) + black QR card tuned to prevent phone AE bloom.
- **Dedicated Monochrome `.c3f` (`grid=1`) SD LUT profile & skip-CCM grayscale pipeline (`Core/Inc/c3m1_lut.h`, `Core/Src/c3m1_lut.c`, `Core/Inc/c3m1_jpeg.h`, `Core/Src/c3m1_jpeg.c`, `Core/Src/main.c`, `scripts/cube_to_c3f.py`, `luts/silver.c3f`)**:
  - Extended the unified `.c3f` format (`version=1`) with a compact `292 B` Dedicated Monochrome profile (`grid_size=1`, `flags=0x01`, LE `uint16_t` linear RGB filter weights `(wr, wg, wb)` summing strictly to `256` + `256 B` 1D sRGB tone curve + `4 B` IEEE CRC-32), coexisting seamlessly with `2,224 B` `9×9×9` 3D LUTs under `0:/LUTS/` with zero config schema changes (`v24` unchanged);
  - Routed active Dedicated Mono LUTs directly through the zero-CCM grayscale pipeline (`jpeg_encode_bayer_vga_gray()` single-channel Grayscale JPEG, `c3m1_color_bw_cam12_to_y8_w()`, `c3m1_color_hdr_to_bw_y8_w()`), with `LUT STRENGTH` smoothly blending both filter weights (toward neutral `64/174/18`) and the 256-entry tone curve (toward identity), and strictly neutral RGB565 (`y5 * 0x0841U`) gamma-2.0 live-view baking;
  - Extended `scripts/cube_to_c3f.py` with `--mono` parametric generation (`--filter`, `--weights`, `--curve`, `--contrast`, `--gamma`, `--black`, `--white`), monochrome `.cube` extraction (`--mono in.cube out.c3f`), and unified `--verify`, plus bundled Orange `#21` silver-gelatin sample `luts/silver.c3f`.

### Fixed & Hardened
- **Full codebase audit fixes, build determinism & `C3BL ABI 2.0` Bootloader hardening (`d4334dd`, `1ee2b21`, `59c1d72`, `ae6596f`)**:
  - Resolved 9 verified bugs and IQ drift issues (`F-1..F-9`);
  - Enabled deterministic builds, single OV7725 init, heap guard, CRC/DNG/menu deduplication, dead Alientek BSP removal, bare-metal delay hardening, and automated CI CJK font coverage verification;
  - Hardened Bootloader (`bootloader/`) while preserving full `C3BL ABI 2.0` compatibility: 16-entry nibble CRC-32, atomic SWD `put` swap, and LCD/ADC/SDIO robustness improvements.

## [v0.2.4] - 2026-12-03

See [docs/releases/v0.2.4.md](./docs/releases/v0.2.4.md) for detailed release notes.

### Added
- **SD-card external 3D LUT (`.c3f`) engine & two-level `COLOR MODE` submenu (`Core/Inc/c3m1_lut.h`, `Core/Src/c3m1_lut.c`, `Core/Src/menu.c`, `scripts/cube_to_c3f.py`)**:
  - Upgraded `COLOR MODE` into a two-level submenu (`COLOR STYLE`, `SD LUT`, `LUT STRENGTH`: `100% / 75% / 50% / 25%`), dynamically scanning up to 16 `.c3f` files in alphabetical order from `0:/LUTS/` with zero built-in Flash LUTs;
  - Defined fixed `2,224 B` `.c3f` v1 binary format (`32 B` `"C3F1"` header + `9×9×9×3` RGB8 LUT + `4 B` IEEE CRC-32) with `scripts/cube_to_c3f.py` converter and bundled sample pastel LUT `luts/candy.c3f` / `luts/candy.cube` (`scripts/gen_candy_lut.py`);
  - Applied full 3D grading to SOOC JPEG (warped & unwarped) and DNG/HDR embedded `160×120` thumbnails while keeping DNG Bayer RAW lossless and untouched.
- **Toggleable zero-SRAM-cost `16×32×16` real-time 3D live-view LUT & `CAPTURE ASSISTANTS > LUT PREVIEW` (`Core/Src/c3m1_lut.c`, `Core/Src/main.c`, `Core/Src/menu.c`, `Core/Src/c3m1_i18n.c`, `Core/Inc/c3m1_cjk_font.h`)**:
  - Lazily pre-bakes a `16(R)×32(G)×16(B)` LE RGB565 3D LUT (`16,384 B`, fusing `1.75×` live-view chroma boost + `9×9×9` tetrahedral LUT + strength) into the idle tail of `s_bayer_strip` (`C3M1_VF_LUT3D_OFFSET = 11,840 B`, `0 B` extra `.bss`, auto-invalidated on any non-VF scratch borrow or JPEG encode), running single-`LDRH` lookup with `2×2` Bayer ordered dithering across all 6 viewfinder demosaic paths (`1X raw/AA/warp/vig`, `4X`) and `camera_show_latched_preview()`;
  - Added 4-language `CAPTURE ASSISTANTS > LUT PREVIEW` (`ON` / `OFF`, persisted as `lut_vf_mode` in `c3m1.cfg` schema `v24`, `80 B`, lossless migration from `v10–v23`) and color-coded top-left `LUT` HUD badge (cyan when live preview is `ON`, white when `OFF`).

### Changed
- **Optimized `9×9×9` tetrahedral 3D LUT interpolation (`Core/Src/c3m1_lut.c`, `Core/Src/c3m1_jpeg.c`)**:
  - Replaced convex sum with bit-exact differential Sakamoto (`9 MULs/px`, zero `clamp`), shift-only cell indexing (`v >> 5`), `512 B` Flash `k_lut_frac[256]`, and 16-pixel planar row batching (`c3m1_lut_apply_rgb8_planar()`) with hoisted strength selection; hardened 8-byte `FIL` alignment in `s_bayer_strip` scratch staging.

## [v0.2.3] - 2026-12-03

See [docs/releases/v0.2.3.md](./docs/releases/v0.2.3.md) for detailed release notes.

### Added
- **4-language camera menu (`ENGLISH` / `简体中文` / `繁體中文` `zh-HK` / `日本語`) & 2-bit anti-aliased CJK renderer (`Core/Inc/c3m1_i18n.h`, `Core/Src/c3m1_i18n.c`, `Core/Inc/c3m1_ui_text.h`, `Core/Src/c3m1_ui_text.c`, `Core/Inc/c3m1_cjk_font.h`, `scripts/gen_cjk_font.py`)**:
  - Localized all 7 menu pages, 45 menu items, option values, parameter ruler popups, confirmation/format dialogs, `CAMERA INFO`, and `SET DATE/TIME` UI with terminology traced to official Leica M11/Q3/SL3, Sony (CN/HK/JP), and Pentax K-3 manuals (using authentic Hong Kong Traditional Chinese `zh-HK` vocabulary and glyph forms);
  - Added `CAMERA SETTINGS > LANGUAGE` (first item, self-named natively so users can always recover from any language, instant full-page redraw on toggle, persisted in `c3m1.cfg` schema v23);
  - Built an App-resident deduplicated 2-bit anti-aliased `16×16` / `12×12` subset font (`426` 16px + `184` 12px glyphs, `35.5 KB` Flash, `0 B` `.bss`) rasterized from `Noto Sans CJK SC / HK / JP` Regular faces with explicit regional variant overrides and a zero-float, zero-heap UTF-8 renderer (strict overlong/surrogate validation & LCD edge clipping) — zero Bootloader ABI changes.
- **`P / A / S / M` exposure modes with per-mode persisted settings, HUD badge & EXIF (`Core/Inc/c3m1_cfg.h`, `Core/Src/c3m1_cfg.c`, `Core/Src/main.c`, `Core/Src/menu.c`, `Core/Src/c3m1_dng.c`, `Core/Src/c3m1_jpeg.c`)**:
  - Added `EXPOSURE MODE` (`P` / `A` / `S` / `M`, default **`A`** preserving full native shutter-dial `0..15` + `ASA` control): `P` locks 4-segment anti-flicker Program AE + Auto ISO and turns the top dial into a direct `±1/3 EV` exposure-compensation wheel with a `250 ms` EV toast; `S` locks manual shutter (`0..14`) + Auto ISO; `M` locks manual shutter + manual ISO (`100..1600`) with live `±EV` metering;
  - Independently remembers per-mode `EV COMP`, `A`/`M` ISO, and `A`/`S`/`M` shutter speed in `c3m1.cfg`, displays a color-coded top-left `P/A/S/M` badge, and writes standard EXIF `ExposureProgram (0x8822)` to DNG and JPEG.
- **Leica M11-style two-level menu & persistent `SHUTTER DIAL` (`MARKED` / `RELATIVE`) mode (`Core/Src/menu.c`, `Core/Src/main.c`, `Core/Src/c3m1_cfg.c`)**:
  - Reorganized the flat menu into a 15-row Main Menu + 6 structured submenus (`HDR SETTINGS`, `ISO SETTINGS`, `LENS PROFILES`, `CAPTURE ASSISTANTS`, `CUSTOMIZE CONTROL`, `CAMERA SETTINGS`) with `ASA` short-press back / long-press exit-from-anywhere and refined camera terminology;
  - Added `CUSTOMIZE CONTROL > SHUTTER DIAL` (`MARKED` follows physical dial silkscreen; `RELATIVE` steps `±1` as a command dial with cyan `S:`/`SA:` HUD indicator and remembered shutter position across menu, playback, clock, and sleep).
- **Decoupled per-body `OPTICAL CENTER` (`CENTER X / Y`) calibration (`Core/Src/menu.c`, `Core/Src/c3m1_cfg.c`, `Core/Src/c3m1_dng.c`, `Core/Src/c3m1_jpeg.c`, `Core/Src/main.c`, `Core/Src/playback.c`)**:
  - Added dual-axis `-64..+64` VGA px optical center calibration (`LENS PROFILES > OPTICAL CENTER`, preserved across `LENS PROFILE` switches) with fixed `m0 = 400 px` radial vignetting reference decoupled from optical center, applied consistently across DNG 1.4 `OpcodeList3`, SOOC JPEG, embedded thumbnails, 1X live view, and playback.

### Changed
- **Configuration schema `v23` (`64 B`, `Core/Inc/c3m1_cfg.h`, `Core/Src/c3m1_cfg.c`)**:
  - Extended `c3m1.cfg` from `48 B` (`v19`) to `64 B` (`v23`) carrying `lens_cx_off`/`lens_cy_off` (`v20`), `shutter_dial`/`rel_dial_pos` (`v21`), `exp_mode`/`man_iso_idx`/`s_dial_pos`/`m_dial_pos`/`mode_ev_comp[4]` (`v22`), and `language` (`v23`), with automatic lossless migration from `v10–v22` (`40/44/48/52/60 B`).
- **Documentation (`docs/ov7725_experiments*.md`, `README*.md`, `docs/architecture*.md`)**:
  - Documented OV7725 optical IR-cut / NIR leakage and lens-swap color notes; updated EN/CN README and architecture docs for the 4-language menu, `P/A/S/M` exposure modes, two-level menu, `SHUTTER DIAL` relative mode, `OPTICAL CENTER`, and schema `v23`.

## [v0.2.2] - 2026-12-02

See [docs/releases/v0.2.2.md](./docs/releases/v0.2.2.md) for detailed release notes.

### Added
- **Dual-illuminant DNG 1.4 color calibration & WB-interpolated Q8 CCM (`Core/Src/c3m1_dng.c`, `Core/Src/c3m1_jpeg.c`, `Core/Src/playback.c`, `Core/Src/main.c`)**:
  - Calibrated the OV7725 sensor against a Datacolor SpyderCheckr 24 target under tungsten (`3200K`) and daylight (`5600K`) using a Sony A7R5 custom-WB reference, upgrading both single-frame and 16-bit HDR DNGs to true dual-illuminant DNG 1.4 (`ColorMatrix1` StdA `17` + `ColorMatrix2` D65 `21`, lowering DNG `ΔE2000` from `5.55/6.36` to `3.02/3.34`);
  - Replaced the fixed linear CCM with a per-frame WB-interpolated Q8 CCM (`3200K ↔ 5600K`, exact row sums `256`) across VGA JPEG, DNG embedded thumbnails, HDR previews, and all DNG LCD playback renderers (removing the legacy `384/-92/-36` playback matrix), cutting live-shot SOOC JPEG 18-color `ΔE2000` by `-37%` at `5600K` (`6.79 → 4.30`) and `-47%` at `3200K` (`9.40 → 5.01`) with neutral 18% gray (`max Δ = 2.1–2.2 / 255`);
  - Recalibrated the `c3m1_wb_gains_to_kelvin()` LUT (`r_tbl[16]`), manual WB presets (`3200K: 214/667`, `5500K: 290/444`, `6500K: 311/402`), and boot WB seed `(290, 444)`.
- **OV7725 fast-shutter (`< 1/65 s`) incomplete-reset 1D inverse compensation (`Drivers/BSP/OV7725/ov7725.c`, `Core/Src/c3m1_dng.c`, `Core/Src/c3m1_jpeg.c`, `Core/Src/main.c`)**:
  - Added measured 1D inverse compensation for OV7725 incomplete-reset fast-shutter exposure (`AEC < 350`, `< 1/65 s`), eliminating the bright-scene yellow-green band across DNG, SOOC JPEG, live view, and AWB while remaining bit-exact identity for `>= 1/65 s`.
- **High-ISO (`800–1600`) steady-state black levels & ISO-aware CCM chroma-noise damping (`Core/Src/c3m1_jpeg.c`, `Core/Src/playback.c`)**:
  - Aligned `c3m1_black_level_grbg12()` at `ISO 800` (`[37, 37, 39, 37]`) and `ISO 1600` (`[50, 54, 58, 50]`) to steady-state dark-frame pedestals while preserving bit-exact `ISO 100` (`[25, 23, 23, 25]`) and `ISO 3200` (`[95, 96, 75, 76]`) and strict monotonicity across `gain_x = 1..31`;
  - Added `c3m1_ccm_from_wb_iso()` high-ISO CCM damping (`ISO <= 400: 100%`, `ISO 800: 91%`, `ISO 1600: 73%`, `ISO 3200: 58%`, exact row sums `256`) across SOOC JPEG and DNG playback, reducing `ISO 1600` low-light shadow blue haze (`B-G`: `+30.2 → +5.9..+11.5`, `-62%` to `-80%`) and shadow chroma noise (`σ(B-G)`: `-44%` to `-55%`, `σ(R-G)`: `-70%`).

### Changed
- **Q=96 YCbCr 4:2:2 Super Fine JPEG & major encoding speedup (`Core/Src/c3m1_jpeg.c`, `Core/Src/c3m1_jdec.c`)**:
  - Upgraded default SOOC JPEG quality to **Q=96 YCbCr 4:2:2 Super Fine** and added `16×8` fast DMA playback decoding;
  - Cut JPEG save time by `~600 ms+` via a `16×16` super-tile warp cache (`46-row` ring + tail `warp_tile_t`), 4 KB direct sRGB LUT, sliding HA5/mm, 3-pass sampler, compact symmetric H5+V3 chroma NR, high-ISO USM skip, bit-exact single-guard Huffman writer, and fused FDCT/Huffman; raised the App minimum stack guard to `8 KB`.
- **Documentation (`docs/ov7725_experiments*.md`, `README*.md`, `docs/architecture*.md`)**:
  - Recorded Experiment 8.4 (thermal vs `VDD` drift verification) and Experiment 9 / Section 9.4 (SpyderCheckr 24 dual-illuminant calibration and ISO 800–1600 black-level / CCM verification); updated README and architecture docs for Q=96 4:2:2 JPEG.

## [v0.2.1] - 2026-12-01

See [docs/releases/v0.2.1.md](./docs/releases/v0.2.1.md) for detailed release notes.

### Breaking Changes
- **Incompatible with `v0.2.0` Bootloader (`C3BL ABI 1.0` → `2.0`)**:
  - Upgraded `C3M1_BL_ABI_MAJOR` from `1` to `2` and updated the SRAM partition map (`BL_RAM` expanded from `3,040 B` to `5,600 B` at `0x20000000..0x200015DF` to host the single system-wide `_SEGGER_RTT` control block + 3 KB rings; `BL_MBOX` moved `0x20000BE0 → 0x200015E0`; `APP_RAM` moved `0x20000C00 → 0x20001600`, `58.5 KB`);
  - **`v0.2.1` App (`.c3fw`) CANNOT be installed via SD card over a `v0.2.0` Bootloader** (the `v0.2.0` Bootloader will safely reject it with `BL ABI TOO OLD` before erasing Flash). Users upgrading from `v0.2.0` (or `v0.1.x`) must flash **`c3m1_full_v0.2.1.hex` once via SWD** (preserves the `0x08070000` shutter counter).

### Added
- **Shared Bootloader/App SEGGER RTT transport & Bootloader Rescue Mode RTT (`C3BL ABI 2.0`)**:
  - Moved the single `_SEGGER_RTT` control block (`0x20000044`) and zero-stdio `ls` / `get` / `put` file-transfer engine into the Bootloader and exported 9 RTT service pointers via `C3BL` (`rtt_init`, `rtt_has_data`, `rtt_read`, `rtt_flush_rx`, `rtt_write_nonblock`, `rtt_write_blocking`, `rtt_cmd_ls`, `rtt_cmd_get`, `rtt_cmd_put`), removing the duplicate RTT block and ~325 lines of duplicate file-transfer code from the App (`-3.0 KB` App Flash, `+584 B` App stack headroom to `12.4 KB`);
  - Enabled SEGGER RTT directly inside Bootloader Rescue Mode (`4X` held at power-on or `APP CRC INVALID`), supporting `ping`, `help`, `status`, `ls`, `get`, `put`, `flash`, and `boot` over ST-Link SWD even when the App is missing or corrupted;
  - Added `push-fw --flash`, `flash`, and `boot` subcommands to `scripts/c3m1_swd.py` (`39.2 KB/s` upload + in-place verified flash + automatic jump to App; `81.0 KB/s` App `get` verified on hardware);
  - Hardened Bootloader→App handoff and RTT edge cases after multi-model audit: idempotent `c3m1_rtt_init()`, unconditional `f_mount(NULL)` teardown on mount failure and before App jump, 300 B `ls` line buffer with guaranteed `\n`, 8-byte `FILINFO` alignment, strict `get`/`put` path/trailing-slash/`_swd.tmp` guards, `ERR TOO_LONG` overflow handling, and pre-`HAL_Init()` App `C3BL` ABI verification.

### Fixed
- **Deep-sleep SWD flashing reliability (`Makefile` / `BUILD.md`)**: Updated `make flash-stlink` and `make flash-app-stlink` OpenOCD sequences to attach at `50 kHz` before `reset halt`, then ramp to `1000 kHz` for programming, eliminating attach failures when the camera is in `500 kHz` deep sleep.

## [v0.2.0] - 2026-12-01

See [docs/releases/v0.2.0.md](./docs/releases/v0.2.0.md) for detailed release notes.

### Added
- **Dual-partition Bootloader + App architecture & card-based `.c3fw` self-updater (`0x08000000` / `0x08010000`)**:
  - Split STM32F103ZET6 512 KB Flash into a `64 KB` Bootloader (`0x08000000`, `50.0 KB` used) with a fixed `C3BL` service jump table at `0x08000200` (sharing FatFs, 24 MHz 4-bit SDIO DMA2, ST7789V3 LCD, and font routines) and a `384 KB` updatable App (`0x08010000`, `181.8 KB` used) with a `C3AP` CRC-32 metadata header at `0x08010200`, strictly preserving the `0x08070000` persistent `ShutterCount` sector;
  - Added automatic SD card firmware update from `/CAYE_FW/c3m1_app.c3fw` with pre-flash battery guard (`>= 3.45V`), full IEEE CRC-32 validation prior to erase, post-write flash verification, automatic `.c3fw.done` rename on success, and `4X`-hold boot rescue mode (`ASA` returns to App);
  - Added unified `Makefile` + `scripts/c3m1_pack_fw.py` generating `c3m1_full.{hex,bin}`, `c3m1_app.{hex,bin,c3fw}`, and `c3m1_bootloader.hex` with zero viewfinder performance regression (`1X 76 ms / 4X 94 ms`).
- **Bidirectional SWD RTT file upload & one-command firmware push (`put` / `push-fw`)**:
  - Added flow-controlled RTT upload in `c3m1_rtt.c` (`1024 B` Down ring, `512 B` chunks, `_swd.tmp` atomic rename + end-to-end IEEE CRC-32) and `scripts/c3m1_swd.py put` / `push-fw` subcommands (`37.9 KB/s` measured on hardware; deploys `.c3fw` directly into `/CAYE_FW/c3m1_app.c3fw` without removing the SD card);
  - Hardened upload path validation, `f_close` error handling, `_swd.tmp` self-unlink protection, and error-path RX ring flushing (4-model audit PASS).
- **Bilingual English-default documentation**:
  - Translated all 26 documentation files (README, BUILD, CHANGELOG, architecture, experiments, milestones, and release notes) to English by default while archiving full Chinese versions as `*_cn.md` with top-of-page language switchers.

### Changed
- **Major SOOC JPEG sharpness, highlight handling, and color-accuracy overhaul (`Core/Src/c3m1_jpeg.c`)**:
  - Upgraded the `INCAM DISTORT = ON` warp path from coarse 2-px bilinear / diamond-G resampling to **white-balanced Hamilton-Adams edge-directed 5×5 Green-guided constant-hue resampling** (`s_wb_lut[4][256]` unclipped WB LUT + `median4` color-difference + local 2×2 `[min, max]` chroma overshoot clamping), recovering full optical resolution in both Color and B&W (especially `B&W RED`);
  - Added **ISO-adaptive cored 3×3 Gaussian luma capture sharpening (USM)** (`s_usm_bot_y[640]` border cache, noise coring deadzone, shadow protection, and `±22` halo clamping) across Color and B&W paths, and kept full 5×5 demosaicing acuity across all ISOs (`100–3200`) with refined detail-preserving high-ISO luma NR;
  - Added **chromaticity-preserving highlight roll-off + 2-channel clipped highlight desaturation** and recalibrated the linear OV7725 CCM (`[312,-84,28; -28,324,-40; -16,-48,320]/256`, exact row sums `256`), eliminating cyan/blue-green catchlight halos and blue-iris color casts under warm tungsten WB; verified across 160 host ASan + UBSan mode combinations (`0 OOB, 0 UB`).

### Fixed
- **Fixed signed left-shift UB in warped color MCU stepping**: Replaced negative-value `<< 8` shifts in `jpeg_encode_bayer_vga_color` edge-increment calculation under extreme positive pincushion distortion (`+100`) with exact arithmetic scaling (`* 2185L >> 7`).

## [v0.1.18] - 2026-11-29

See [docs/releases/v0.1.18.md](./docs/releases/v0.1.18.md) for detailed release notes.

### Added
- **Card-free SWD photo export & PC link mode (`SWD PC LINK` + `scripts/c3m1_swd.py`)**:
  - Added a zero-external-dependency, zero-hardware-mod SEGGER RTT over ST-Link SWD transport layer (`Core/Inc/c3m1_rtt.h` / `Core/Src/c3m1_rtt.c`, static buffer only `2,248 B` `.bss`);
  - Added a dedicated modal screen **`SWD PC LINK`** as the second-to-last menu item (above `EXIT MENU`) displaying live clock, battery, SD status, and transfer progress bar (press `ASA` to exit anytime; zero overhead during normal live view; on-screen warning `NO 3.3V WIRE!`);
  - Added companion zero-dependency host Python 3 CLI `scripts/c3m1_swd.py` supporting `status` / `ls` / `get` / `pull` (`--range` / `-r` / `--match` / `--skip-existing` batch pull + per-file CRC-32 verification); measured sustained throughput `74.1–75.9 KB/s` on hardware, with `10` files (`2.21 MB`) passing CRC-32 100%.
- **Per-frame render time in `DEBUG INFO`**: Top debug overlay now displays the 1-second moving average frame render time (`xxF xxxms`) alongside FPS for observing viewfinder headroom against VSYNC on hardware.

### Changed
- **Major `1X / 4X` viewfinder hot-path speedup (`1X` full-load `86 ms → 76 ms`, `4X` `103 ms → 94 ms`)**:
  - Added 100% bit-exact **4-pixel SWAR flat-region fast-skip** to `vf_apply_focus_peaking()` (exploiting the always-zero top 2 bits of 6-bit `G6 ∈ [0..63]` to test 4 pixels per word without borrow/carry, delegating edge words to `vf_peak_slow4()`); hardware `DWT->CYCCNT` measured `1X` peaking dropping from `10.82 ms` to **`4.84 ms`** (`-55%`);
  - Hardened low-register Thumb-2 hot loops: `fifo_read_r_320()` (APB2 write-buffer interleaved packing, `7.96 ms`), `raw_demosaic_320_to_ring_vig_color()` (premultiplied `7·g_q8` / `-3·g_q8` zero-overflow MLA pipeline), `raw_demosaic_320_sampled()` split with `vf_accumulate_row_stats()` (eliminating `155` stack spills), and `vf_warp_row_1x()` 4-step binary search across a single row + paired Thumb-2 loop;
  - Under full hardware load (`6mm F1.6` `-0.072 / +1.15` + `INCAM DISTORT=ON` + `ANTI-ALIASING=ON` + peaking/histogram/grid all ON), `1X` drops to **`76 ms`** (`DWT` `75.73 ms`, leaving **`~13 ms`** margin below the `88.89 ms` 4-VSYNC step and locking steady at `9–10 fps`), `4X` drops to **`94 ms`** (`8–9 fps`), with zero `.bss` growth.
- **Switched GitHub Actions CI / Release to `macos-latest` Arm GNU Toolchain**: Updated `.github/workflows/ci.yml` and `release.yml` to `macos-latest` + `brew install --cask gcc-arm-embedded` (Arm GNU Toolchain 15.3 matching local hardware testing) and `shasum -a 256`, eliminating codegen differences between CI and local builds.
- **Completed hardware verification logs & milestone archive**: Logged the `v0.1.17` overnight `6.22 h` `500 kHz / 20 Hz` deep-sleep measurement, outdoor `CDI01268`–`01272` (`ISO 320..3200`) high-ISO white-balance acceptance test, and archived `docs/milestones/v0.1.x.md`.

### Fixed
- **Calibrated `1X / 4X` focus-peaking thresholds and line crispness**: Replaced thresholds with a 64 B Flash sub-linear 6-bit `G6` noise-compensation LUT (`1X: 11..18 / 15..22`, `4X: 6..11 / 7..12`), fixing faint `1X` peaking and nearly invisible `4X` peaking; in `1X` anti-aliasing mode, only vertical-edge NMS hits are mirrored to `y1`, keeping vertical hairlines continuous while horizontal edges stay sharp 1-px lines.

## [v0.1.17] - 2026-11-29

See [docs/releases/v0.1.17.md](./docs/releases/v0.1.17.md) for detailed release notes.

### Added
- **Temporary auto-shutter lock (`AUTO SHT LOCK`)**: Added a non-persistent `AUTO SHT LOCK` toggle above `HDR MERGE` in the menu (default `OFF`, not saved to `c3m1.cfg`); when enabled, `camera_effective_dial_pos()` locks all capture and viewfinder paths to `AUTO` shutter and ignores the physical shutter dial (dial navigation in menus and playback remains active), showing `SA:` in cyan on the bottom bar.
- **Added `C3M1 4mm F2.1` lens preset & widened right menu column**: Renamed the stock lens preset to `C3M1 6mm F1.6` and added `C3M1 4mm F2.1` (`4mm / F2.1 / dist=0 / vig=0`, `36mm` eq., compatible with existing `schema v19` cards); widened `menu_draw_row()` right-aligned value width limit from `100 px` to `160 px`.
- **Solderless flashing-cable photo guide & power-on/off wiring instructions (`BUILD.md`)**: Added a complete solderless MicroUSB breakout + Dupont + ST-Link V2 wiring guide (with C3M1 hardware photos), clarifying 4-wire `SW4`-off power vs. 3-wire `SW4`-on back-power-safe wiring, plus direct flashing steps for prebuilt GitHub Release binaries.

### Changed
- **Preserve in-RAM config when inserting a blank card or formatting in-camera**: Inserting a blank/corrupt-config SD card at runtime or running `FORMAT SD` now preserves and writes back the active in-RAM `g_cfg` instead of resetting to defaults.

### Fixed
- **Eliminated yellow-green cast at high ISO (`ISO 1600 / 3200`) in low light and fast shutters**:
  - Based on steady-state total-darkness and warm-light recalibration, upgraded the 12-bit dynamic black level to a **4-channel `GRBG` piecewise model `c3m1_black_level_grbg12()`** (`ISO 100 → [25,23,23,25]`, `ISO 800 → [35,36,34,35]`, `ISO 1600 → [47,51,46,47]`, `ISO 3200 → [95,96,75,76]`), correcting `ISO 1600` over-subtraction and canceling the ~`+20 ADU` full-frame even-row (`G0/R`) vs. odd-row (`B/G1`) pedestal split at `ISO 3200` (`GAIN=0xFF`), unified across viewfinder LUTs, AWB/AE, DNG `0xC61A`/thumbnails, JPEG 3×3/5×5/distortion resampling, HDR, and 1X/4X playback.
  - Upgraded `AUTO WB` to **unbiased signed Gray-World accumulation**: removed the `rl/gl/bl >= 8` per-pixel floor that caused noise-selection bias under weak warm-light blue signal at high ISO, accumulating raw 12-bit values over all non-clipped pixels with a single signed black-level subtraction at end of frame (auto-holding on total dark frames); widened the warm-light blue-gain cap to `1152 (4.50×)` (playback parser ceiling raised to `1536`) and added a `g_exposure_dirty_frames == 0U && g_ae_settle_frames == 0U` guard against dial-switch and AE gain-step transients.

## [v0.1.16] - 2026-11-28

See [docs/releases/v0.1.16.md](./docs/releases/v0.1.16.md) for detailed release notes.

### Added
- **Modal power watchdog (boot clock / menu / playback) & degraded menu for missing/corrupt SD cards**: `c3m1_power_service_modal()` covers both boot clock-setup pages, main menu and all sub-dialogs, photo playback, and delete confirmation dialogs, automatically enforcing `< 3.20V` forced low-battery sleep and `AUTO SLEEP` screen-off (waking from sleep during boot clock setup preserves ticking time without clobbering with stale snapshots). Removed the restriction blocking menu entry without a mounted SD card: when a card is inserted but unformatted/corrupt, users can enter the menu and run `FORMAT SD` (auto-reinitializing SDIO first) to recover the card; when no card is present, users can still view `SYSTEM INFO`, toggle `COUNTER FMT`, and adjust settings temporarily (`RAM ONLY` notice, never touching FatFs).
- **Two-stage ultra-low-power sleep (auto-stepping down to 500 kHz / 20 Hz deep sleep after 5 min) & full SD power-down in sleep**: After persisting config on sleep entry, firmware immediately unmounts FatFs, sends `CMD0` to put the SD card in lowest-power Idle, and calls `MX_SDIO_SD_DeInit()` (gating `SDIO`/`DMA2` clocks and setting SDIO pins to `ANALOG` for zero leakage), disabling all SD hot-plug polling during sleep and running a single `sd_try_mount()` on wake to refresh card state and save the clock. Also parks OV7725 data/`VSYNC`/dial pins to `ANALOG`, shuts down the OV7725 6× PLL (`COM4=0x01`), and gates `FSMC`/`DMA1`/`ADC1`/`USART1`/`AFIO` plus `GPIOA/B/C/E/G` clocks. The first **5 minutes** run at `1 MHz (HSI/8)` with the smooth breathing LED; after 5 minutes it transitions flicker-free into **`500 kHz (HSI/16)` + `20 Hz` (`0 ppm`) deep sleep** (single 50 ms blink every 4 s, `1.25%` duty cycle, saving an additional ~15–25 mA at the battery over the earlier 8 MHz / 4 kHz breathing sleep, while checking light-load battery every 60 s and silently transitioning to double-blink low-battery sleep if `< 3.30V`).
- **4-bit SDIO upgraded to `DMA2_Channel4` + `HWFC` disabled at `24.0 MHz` (`4b6d48c`; standalone on-screen stress benchmark archived at `ea5c62c` / `5ea5156`)**: Resolved polling failures and STM32F103 ES0340 §2.8.1 `HWFC` errata failures at 18 MHz, worked around the STM32F1 `HAL_DMA_IRQHandler` bug leaving `DMA_CCR_EN=1` (causing hardware to ignore half-duplex write direction changes), used equal-preemption `SDIO_IRQn (1,0)` / `DMA2_Channel4_5_IRQn (1,1)` priorities to prevent `CMD12` re-entrancy hangs, and added final-block `DCRCFAIL`/`DATAEND` latch precedence, `RXACT` timeout error handling, 512 B unaligned bounce transfers, and `FORMAT SD` error-state sync. `MX_SDIO_SD_Init()` automatically steps down **`24 MHz (0x01) → 18 MHz (0x02) → 12 MHz (0x04) → 9 MHz (0x06)`** using dual multi-block DMA reads + FNV-1a verification, and `SYSTEM INFO` displays an `SD BUS` line showing active bus speed and fallback status. Verified 100% PASS across all tiers and multi-round hot-plugging on three cards (SanDisk Ultra 16GB SDHC, Lexar GOLD 128GB UHS-II microSD in adapter, Fanxiang K520 128GB UHS-II): 24 MHz vs. 9 MHz delivers **+45%~+55%** faster raw reads, **+34%~+46%** faster FatFs reads, and **+19%~+25%** faster FatFs writes (limited by 3.3V Default Speed and 4 KB short-write commit latency to `~1.2–1.4 MB/s` sustained—already below Class 4 speed, so existing reputable C4/C6 cards suffice, any entry-level C10/U1/A1 card saturates the bus, and U3/V30/UHS-II cards add no speed).
- **Production UART debug-log compile gate (`C3M1_DEBUG_LOG`)**: Added `DEBUG_LOG ?= 0` to `Makefile` (disables UART TX and `printf` by default, saving `~6.6 KB` Flash plus `huart1`/newlib buffers and eliminating blocking stalls; pass `make DEBUG_LOG=1` anytime to restore).

### Changed
- **Viewfinder hot-path, streaming LCD draws, and full-screen translucent freeze preview**: Unrolled `raw_demosaic_1x1_to_buf` 2× for **0-byte stack frame / 0 register spills** (`-418 B` Flash); refactored `vf_chroma_vig_pack_rgb565` to single-register `g_q8` eliminating inner-loop spills; upgraded `lcd_show_char` and `lcd_draw_rectangle` to windowed streaming FSMC writes and fixed bottom-edge clipping at `y0 + size == 240`; split `ov7725_camera_refresh` into three `noinline` helpers (`vf_render_1x_aa / 1x_raw / 4x`); upgraded shutter freeze-frame to full-screen `320×240` + 50% translucent `SAVE` bottom bar and 3×3 grid; widened top HUD to `104 px` so long remaining-shot counts on large cards never clip `BW/BW+/BWR`.
- **HDR / JPEG / playback throughput and UX optimizations**: Upgraded HDR Pass 1 to `4,096 B` sector-aligned writes with `256 B` carry into Pass 2 (`165 × 4,096 B` zero half-sector writes) + free horizontal AA + Pass 2 batch-reading `5–8` row pairs via idle `scratch`; removed `/ 15L` division in JPEG encoder, switched vignetting to 4-px stepping and single-row `cb_row/cr_row` (`-224 B` stack); added 4-row strip DMA fast path to grayscale `640×480` JPEG 1X playback; sorted playback scan by `(date_packed, num, variant)` and pruned old directories in descending date order; added 5× fast-turn acceleration for wide-range menu parameters (aperture/distortion/vignetting), skipped SD writes when confirming unchanged values, and unified long-press `ASA` exit everywhere; placed `FILINFO` and `c3m1_cfg` `FIL` at the top of `work_buf` / `s_work_buf` (cutting playback/config stack by `572–616 B`); deduplicated `c3m1_dng.c` static tables and `c3m1_wb_gains_to_kelvin()`.

### Fixed
- **Eliminated warm-light / `3200K` cyan highlight blotches and `B&W RED` highlight under-capping**: Unified single-frame JPEG, viewfinder LUTs, and 4X DNG playback to normalize white point once per frame by `min(wb_r, 256, wb_b)` (zero hot-loop division, bit-identical at `5500K/6500K`), ensuring clipped highlights reach pure white `RGB=(255,255,255)`.
- **Fixed `H16` `BaselineExposure` clipping, bracket shutter timing, and legacy DNG playback consistency**: Widened `BaselineExposure` clamp from `±5.00 EV` to `±7.00 EV` and anchored `H16` `ref_white` to middle-frame `ratio_q8[1]`; disabled first-frame `CLKRC` switching in slow-shutter HDR/AEB and fixed manual `0 EV` sub-frame EXIF; propagated VSYNC timeouts across HDR/AEB/JSR and slow-shutter paths; committed shutter count only after single-shot write + `f_close` succeed, unlinking partial files on failure; forced SD remount after waking from low-battery→normal sleep recovery to prevent stale card state; symmetrized focus-peaking vertical thresholds; added B&W tone and 16-bit HDR mapping support to legacy thumbnail-less DNG 1X/INFO playback.

## [v0.1.15] - 2026-11-28

See [docs/releases/v0.1.15.md](./docs/releases/v0.1.15.md) for detailed release notes.

### Added
- **End-to-end in-camera black-and-white film modes (`COLOR MODE`, `schema v19` reuses the last 1 B keeping 48 B total, 0 B `.bss` growth)**: Added `COLOR MODE` (`COLOR / B&W / B&W HI / B&W RED`) as menu item #1 (shifting `FILE FORMAT` to #3). Viewfinder uses a 64-level strictly neutral RGB565 film S-curve LUT (zero green cast, keeping color focus peaking and background AWB/AE, showing `BW/BW+/BWR` at top-left); straight-out-of-camera JPEGs skip color CCM, mix linear channels with positive weights, and encode standard single-channel grayscale Baseline JPEG (`SOF0 Nf=1`, with grain-preserving mild luma NR before the S-curve); DNGs retain 100% lossless color Bayer RAW while writing the IFD0 `0x010E` tone tag and B&W embedded thumbnail, and 1X/4X playback automatically restores per-file B&W tone and single-channel high-ISO NR.
- **Internal Flash shutter-counter page (`0x08070000`) wear leveling & `COUNTER FMT` menu toggle**: Supports hot switching between stock single-slot (`STOCK`) and 1,022-slot sequential append (`WEAR-LVL`, identified by trailing `"C3WL"` magic, >10M-shot endurance, writing `slot[0]` before magic on page wrap to prevent power-loss count loss); `STOCK → WEAR-LVL` upgrades in-place with zero erase and `WEAR-LVL → STOCK` restores 100% stock single-slot layout. Removed `g_flashbuf[1024]` from `stmflash.c` saving **`2,048 B` `.bss`**, added full `HAL_FLASH_*` return checking, immediate read-back verification, and `0xFFFF` empty-slot sentinel guarding; `SYSTEM INFO` displays the active format and used slots.
- **60 Hz clock ticking in low-battery sleep & automatic `≥ 25%` recovery to normal sleep**: Low-battery sleep now runs on 8 MHz HSI + 60 Hz `TIM6` (`+10 ppm`) driving double-blink LED pulses while keeping the software clock advancing (SD hot-plug checks are deferred until normal sleep); every 3 s it runs a `~1.1 ms` PLL-free 8 MHz HSI ADC check (`adc_battery_sample_hsi8_mv()`), and after 2 consecutive readings (6 s) at **`≥ 25%`** light-load SoC it transitions seamlessly with screen off and zero recursion back into normal breathing-LED sleep (covering all 3 entries: boot, active, and wake).

### Changed
- **Piecewise empirical recalibration of light-load sleep battery curve (Experiment 5 expanded to 24 steady active→sleep pairs)**: Measurements confirmed `+50 mV` sag delta at high SoC (`≥ 3.91V`) and low SoC (`≤ 3.45V`), narrowing steadily to `+30 mV` across the mid-discharge plateau (`3.50–3.84V`); upgraded `adc_mv_to_percent_light()` from a fixed `50 mV` subtraction to an 11-point piecewise light-load curve (`3300 / 3430 / 3530 / 3580 / 3620 / 3660 / 3710 / 3770 / 3850 / 3960 / 4050 mV`), eliminating the `-3%~-5%` low jump in mid-range sleep peeks with full-range error `≤ ±1%` (median `0%`).
- **Translucent bottom bars in live view & full-screen playback, removed top divider, full-height 3×3 grid**: Upgraded the live-view bottom bar (`y = 220..239`) and full-screen playback (`1X` `CLEAN`/`CLIP`, `4X` `ZOOM`, across both DNG 18-bit RGB666 and JPEG RGB565 paths) to full-screen `320×240` with an inline **50% translucent dark bar** (removed top horizontal divider, extended 1X anti-aliasing over the bottom 20 px, brightened playback hint text to light silver `0xD69A` for legibility, reused `s_osd_bar_buf` for **0 B `.bss` growth and peak stack strictly `< 6 KB`**); extended `3×3` vertical grid lines down to `y = 239` drawn beneath the bottom bar for natural translucent blending.
- **Calibrated vignetting for stock `6mm F1.6` lens preset (Experiment 7)**: Based on paper-diffused flat-field calibration across the full focus throw and composed `WarpRectilinear (-0.072)` verification, updated `6mm F1.6` `.vignette` from `0` to **`23` (`+1.15`)**.
- **Fused 64-level vignetting in 1X live view (reclaiming `1,568 B` `.bss`)**: Algebraically fused vignetting gain directly into `vf_chroma_vig_pack_rgb565` (single-cycle `MUL` + `USAT ASR`) and pre-S-curve B&W scaling, removing the second-pass `vf_apply_vig_row_be/le` stage and `1.5 KB` vignetting LUT; verified on hardware that 1X live view with `LENS VIG = +1.15` recovers from `8 fps` back to **`9–10 fps`** while improving vignetting smoothness from 16 to 64 levels.

## [v0.1.14] - 2026-11-27

See [docs/releases/v0.1.14.md](./docs/releases/v0.1.14.md) for detailed release notes.

### Added
- **Unified anti-aliasing pipeline (`schema v18`, 48 B lossless migration, `ANTI-ALIASING` default `ON`)**: Enabled U1 50/50 inter-row blending across both `INCAM DISTORT = OFF / ON` paths in 1X live view and shutter freeze preview (focus peaking overlaid only on `y0` to keep 1-px crispness); upgraded DNG `160×120` IFD0 thumbnails to full-area `4×4` linear-light box downsampling; upgraded standard VGA JPEG encoding to a `20`-row sliding strip + Malvar-He-Cutler 5×5 gradient-corrected demosaic, markedly reducing diagonal zippering and red/blue color fringing.
- **3-tier ISO-adaptive high-ISO noise reduction for straight-out-of-camera JPEGs (`HIGH ISO NR` default `ON`, 0 B `.bss` growth)**: Covers both distortion ON and OFF paths in pure integer math (zero division, zero soft-float): 100% bypassed (byte-identical) when `ISO ≤ 200` (100/125/160/200) or disabled; mild chroma joint-bilateral only at `ISO 250–320`; keeps Malvar 5×5 demosaic at `ISO 400–640` with 8-bit gamma-domain hot/cold pixel rejection + LUT chroma/shadow-boosted luma bilateral + fused DCT AC soft-shrinkage; switches to smooth 3×3 bilinear at `ISO 800–3200` with progressive ISO scaling.
- **In-camera high-ISO NR for DNG playback (controlled by `HIGH ISO NR` and DNG EXIF `ISO`, never modifies DNG on disk)**: Reuses the tail of shared `scratch` for 3×3 joint-bilateral filtering on `1X` thumbnails and 8-bit hot-pixel rejection + 2×2 5-tap chroma joint-bilateral + 3-tap shadow-boosted luma bilateral on `4X` 1:1 zoom (covering distortion/non-distortion and 8-bit/16-bit HDR), keeping 18-bit RGB666 + 2×2 dithered DMA1 output throughout.

### Changed
- **Steady `9–10 fps` across all 1X live-view combinations & playback hot-path speedups**: Rewrote `vf_avg_row_be()` with Thumb-2 `LDRD/STRD` 8-pixel unrolling (~2.99 ms per 110 rows), added a 3rd `scratch` slot `peak_g[2]` for zero-`memcpy` in-place DMA of `y0`, and optimized `vf_warp_row_1x()` with 11-node horizontal symmetry and a zero-spill 4-px loop (`-648 B` Flash, ~`4 ms` saved); verified all 4 combinations of `INCAM DISTORT (ON/OFF) × ANTI-ALIASING (ON/OFF)` hold **`9–10 fps`** (`4X` holds `8 fps`). Inlined `cam12→sRGB8`, packed `pb_chroma_row_t` contiguously, fused single-cycle `__SSAT`/`__USAT` RGB666 dithering, and restored 16-row batched SD reads for 8-bit distorted DNG 4X playback.
- **Raised linker script minimum stack floor**: Increased `_Min_Stack_Size` in `STM32F103ZETX_FLASH.ld` from `0x1000` (4 KB) to `0x1800` (6 KB), with measured peak stack across all JPEG and playback paths strictly within the 6 KB limit.

## [v0.1.13] - 2026-11-27

See [docs/releases/v0.1.13.md](./docs/releases/v0.1.13.md) for detailed release notes.

### Added
- **End-to-end in-camera lens correction & `LENS PROFILE` presets (`schema v16/v17`, 48 B lossless migration)**: Added `LENS PROFILE` (`UNKNOWN` / `6mm F1.6`, auto-filling parameters and writing EXIF `LensModel`) and `INCAM DISTORT` toggle (default `OFF`, writing only DNG `OpcodeList3`; when `ON`, drives 1X live view, shutter freeze preview, single-pass bilinear VGA JPEG resampling, and DNG/HDR embedded thumbnails). DNG `4X` playback parses `FixVignetteRadial` + `WarpRectilinear` directly from each file's own SubIFD `OpcodeList3 (0xC74E)` in pure integer math, rendering distortion and vignetting live on both 8-bit and 16-bit HDR DNGs via a 35-row horizontally cropped ring buffer.
- **Runtime `DRIVE MODE` (`SINGLE / BURST / AEB 3F`)**: Supports hold-to-shoot continuous burst and countdown-free 3-frame `0EV / -2EV / +2EV` standalone exposure bracketing.

### Changed
- **Tier-1 performance optimizations across viewfinder, SD saving, playback, and Flash/stack**:
  - Kept strict non-concurrent AL422B frame locking (`g_vsync_state == 2`) while accelerating pure-software hot loops (16-segment radial vignetting LUT, little-endian `vf_ring` + `-O3` hoisted row pointers in `vf_warp_row_1x`, 4-byte-aligned `s_raw_row_buf[648]` + 4× unrolled `fifo_read_bytes` + 32-bit `raw_demosaic_1x1_to_buf` for 4X, disabled blocking 1 Hz UART prints by default), achieving steady **`1X 9–10 fps / 4X 8 fps`** with non-zero vignetting and zero color corruption;
  - Compiled VGA JPEG encoder at `-O2` with natural-order Q16 reciprocal quantization tables (zero division) + `__builtin_clz` + full inlining; split DNG Pass 1 on `4,096 B` boundaries and borrowed `s_bayer_strip` in Pass 2 for `30,720 B` batched writes (bringing single `DNG+JPG` capture from `5–6 s` down to a steady **`5 s`**);
  - Upgraded playback with `c3m1_jdec` `-O2` + `2048 B` `inbuf` + inline `stream_getc` fast path, `320×8` strip DMA for 640×480 JPEGs, batched DNG 1X/INFO/4X reads + 18-bit RGB666 DMA1 double buffering, and single-pass `f_opendir/f_readdir` JSR folder scanning;
  - Removed unused `asc2_3216` (`-6 KB` Flash), eliminated `__aeabi_d*/f*` soft-float libraries with pure-integer IEEE-754 encoding/decoding, localized `hsram1` (`-72 B .bss`), and moved HDR `FIL tf[3]` to the tail of `scratch` (`-1,776 B` peak stack).
- **Low-lag shutter & battery curve alignment**: Switched `KEYSHOT` to leading-edge instant trigger with mid-render early exit, displaying the exact latched freeze-frame before writing SD; aligned active `0%` battery to `3.25V` (`3.25–4.00V`) with a uniform `+50 mV` sleep light-load offset (`3.30–4.05V`).

### Fixed
- **Eliminated intermittent blue color corruption from AL422B read-while-write**: Cross-checked `AL422B.pdf` and board schematics to confirm `/RE` tied to GND, 128 B internal buffer, and `C34 = 1 µF` hardware constraints; disabling RWW and restoring strict `g_vsync_state == 2` frame locking eliminated color glitches 100%.
- **Full hardening from four-model cross-code audit**: Fixed clock restore on `BOOT CLOCK = OFF` and SD hot-plug, pure read-only `c3m1_cfg_load` + low-battery write lock, `c3m1_jdec` `DRI/RSTm` and intermediate IDCT overflow guards, `SD_DATATIMEOUT = 2000 ms` + `HAL_GetTick()` timeouts, atomic VSYNC state machine with `SENSOR TIMEOUT!` recovery, on-demand `TIM6` start/stop, TX-only `USART1` preventing floating RX interrupts, `448 KB` Flash boundary protection in linker script, and 4X distortion ring-buffer lookahead eviction + malformed external DNG bounds checks.

## [v0.1.12] - 2026-11-27

See [docs/releases/v0.1.12.md](./docs/releases/v0.1.12.md) for detailed release notes.

### Added
- **True 16-bit 4-frame in-camera HDR (`16B 4F`) & `DEL HDR BRK`**: Added `16B 4F` to `HDR MERGE` (`-3/-1/+1/+3 EV`, 64× total span, measured dynamic range `14.13–14.60 EV`); added menu option `DEL HDR BRK` (default `OFF`) to automatically delete `_0.._3` bracket source frames once HDR / JSR+HDR capture and merging complete.
- **`JSR BURST` tripod super-resolution burst & grouped playback support**: Added runtime `JSR BURST` (`OFF / 7F / 14F / 30F`, non-persistent), orthogonally composable with `HDR MERGE` and archived under `CDIxxxxx_7/_14/_30/`, prompting after light frames to capture a matched dark frame `CDIyyyyy_dark.dng`; playback collapses each JSR folder into a single entry with a magenta type badge, `INFO` light/dark/size summary, and `DELETE JSR SET?` whole-set deletion.
- **Lens focal-length / aperture EXIF & DNG 1.4 `OpcodeList3` lens correction (`schema v15`, 44 B lossless migration from v10–v14)**: Added `LENS FOCAL` (`OFF`, 39 nominal stops from `4mm~500mm`, default `6mm`, writing EXIF `0x920A` + official `9×` `0xA405`), `LENS APERTURE` (`F0~F32.0` in `0.1` steps, default `F0`, always writing EXIF `0x829D` including `F0 → 0/1`), `LENS DIST` (`-0.200~+0.200` in `0.002` steps, writing standard `OpcodeList3 (0xC74E)` `WarpRectilinear` with 4:3 maximum inscribed borderless `maxfov` scaling, stock C3M1 sweet spot `-0.072`), and `LENS VIG` (`0~+2.50` in `0.05` steps, writing `FixVignetteRadial` and linearly compensating straight-out-of-camera JPEGs and DNG thumbnails); playback `INFO` displays aperture and actual/equivalent focal length.
- **Active / light-sleep dual battery curves**: Calibrated active (`3.20–4.00V`) and sleep-peek light-load (`3.30–4.05V`) curves from 9 measured voltage-delta pairs, eliminating percentage and color jumps between active mode and sleep peek.

### Changed
- **Expanded experiment documentation**: Added Experiments 3–6 (HDR dynamic range, LCD tearing, dual battery curves, lens distortion calibration & `maxfov` comparison) to `docs/ov7725_experiments.md` with explicit `[Measured]` / `[Script Stats]` / `[Estimated/Theoretical]` provenance tags.

## [v0.1.11] - 2026-11-26

See [docs/releases/v0.1.11.md](./docs/releases/v0.1.11.md) for detailed release notes.

### Added
- **In-camera 12-bit / 14-bit multi-frame streaming HDR merge (`HDR MERGE`)**: Added runtime `HDR MERGE` (`OFF / 12B 2F / 14B 3F`, default `OFF`, non-persistent) with a cancelable 3-second tripod self-timer, locking current ISO for pure shutter bracketing and saving both individual bracket frames `_0/_1[/_2].dng` and the merged `_hdr.dng`; shutter count increments by the actual number of exposed frames (`2F +2`, `3F +3`).
- **Complete DNG / JPEG EXIF exposure metadata & playback `INFO` display**: Unified `ExifIFD` writing (`ExposureTime`, `ISOSpeedRatings`, `ExposureBiasValue`, `DateTimeOriginal/Digitized`), with HDR sub-frames `_0/_1/_2` recording their actual bracket EV offset; added an `EXP` line to playback `INFO` showing shutter speed, ISO, EV bias, and WB color temperature.
- **Skip HDR bracket frames in playback (`PB SKIP BRK`, `schema v11`)**: Added persistent toggle below `BOOT CLOCK` (default `OFF`, lossless migration from `schema v10`); when enabled, playback skips `_0/_1/_2` whenever a sibling `_hdr` exists.
- **Top-left transparent remaining-shots / mode HUD & updated color pipeline**: Inline top-left overlay displays remaining shot capacity (capped at 5 digits `>99999`) and capture mode (`DNG / D+J / JPG / H12 / H14`), moving shutter count into `DEBUG INFO` (aligned `FPS:` / `SHT:` lines); upgraded Filmic S-Curve LUT, viewfinder saturation boost, and vivid OV7725 CCM.
- **`< 3.20V` forced low-battery sleep, loaded battery curve, and sleep Battery Peek**: Intercepted `< 3.20V` across boot, runtime, and sleep-wake with a 15 s prompt (`SWITCH OFF TO CHARGE`), blinking `LED1` twice every 3 s after screen-off to remind the user power is still on and showing 5 s light-load voltage on any top key press; calibrated percentage against C3M1's ~400 mA loaded curve (`3.20V (0%) ~ 4.00V (100%)`, yellow warning aligned to `3.52V ≈ 25%`); pressing any non-wake key (`SHOT / 4X / film lever`) in normal sleep peeks light-load voltage and percentage at bottom-right for `3 s` (`ASA` wakes immediately).

### Changed
- **Unified playback delete gesture**: Both 1X full-frame and 4X zoom views now trigger the delete confirmation dialog with a short flick of the film-advance lever.
- **Documentation updates**: Added TP4056 sleep-charging safety analysis, constant-ISO HDR bracketing & OV7725 timing notes, and 4-tier low-battery protection / loaded battery calibration details to `README.md` and `docs/architecture.md`.

### Fixed
- **Fixed `4X` zoom dial lockup and missed key presses**: Polled top buttons and BCD dial every 16 rows inside the viewfinder render loop (`~9–11 ms` period) and relaxed `DIAL_STALE_GAP_MS` to `250 ms`.
- **Fixed HDR hardware timing and color defects**: Fixed OV7725 510-line transition-frame overexposure on upward shutter steps, premature `DM_LN` dummy-line latching truncation, and unclipped WB highlights causing overexposed color casts and short histograms in HDR 1X/4X playback.
- **Fixed low-battery menu prompt and sleep-peek ghosting**: Menu bottom bar now shows red `LOW BAT` (instead of false `SD ERR`) when low battery blocks saving config; `lcd_sleep_enter()` clears GRAM black before `SLPIN` and Battery Peek waits 1 refresh before enabling backlight, eliminating stale viewfinder ghosting on the first peek.

## [v0.1.10] - 2026-11-26

See [docs/releases/v0.1.10.md](./docs/releases/v0.1.10.md) for detailed release notes.

### Added
- **3-state playback `1X` short-shutter cycle & Sony-style `INFO` screen**: Short-pressing shutter cycles through "Clean `1X` → `CLIP` highlight/shadow overlay → `INFO` details"; the `INFO` screen shows a `160×120` thumbnail with red/blue `CLIP` hatching at top-left, stacked `Y / R / G / B` 64-bin histograms on the right (with gridlines and edge clipping indicators), and folder/filename, format, EXIF/filesystem timestamp, resolution/bit-depth & WB Kelvin, file size, plus live highlight/shadow clip percentages and mean luminance below.
- **8-digit date subdirectories (`CAYE_CAM/YYYYMMDD/`) for saving & playback**: Captures automatically create and file into dated folders from the software clock (`DNG+JPG` pairs share one date); playback scans across date folders while remaining backward-compatible with legacy `CAYE_CAM/` root photos (800-photo index capacity, auto-pruning empty date folders on delete).

### Fixed
- **Eliminated 16-position BCD dial double-skips and out-of-order browsing in playback**: `key.c` switched to single-pin time-multiplexed pull-down sampling to eliminate voltage droop caused by `R10=10k` against four simultaneous `40k` internal pull-downs on high positions (`7/11/13/14/15`), with debounce upgraded to `55 ms` + `≥ 3` consecutive samples and post-render window reset.
- **Playback interaction & edge-case hardening**: Supported long-press events for exiting `1X` playback and canceling delete dialogs; partial `DNG+JPG` delete failures clear only the succeeded side and display `PARTIAL DELETE!`; validated EXIF `DateTime` digits strictly so FatFs timestamp fallback triggers reliably; fell back to `.jpg` if the `.dng` in a `DNG+JPG` pair is corrupt; increased boot-clock debounce margin to `90 ms`; raised linker `_Min_Stack_Size` to `0x1000`.

## [v0.1.9] - 2026-11-26

See [docs/releases/v0.1.9.md](./docs/releases/v0.1.9.md) for detailed release notes.

### Added
- **1X playback over/underexposure clipping overlay & quick exit from 4X via film lever**: 1X full-frame playback (new DNG thumbnails, legacy demosaiced DNGs, standalone JPEGs) marks highlight clipping (`RGB ≥ 250`) with 45° red hatching and crushed shadows (`RGB ≤ 4`) with blue hatching (hidden in 4X 1:1 zoom); flicking the film lever in 4X zoom exits playback directly back to live view.
- **Documented software clock architecture in `README.md`**: Explained build timestamp splash, 2-page boot clock setup, sleep timekeeping, and persisting time via long-press `ASA` sleep.

### Fixed
- **Preserved SD user config across firmware upgrades**: Removed strict `fw_major/minor/patch` mismatch rejection in `c3m1.cfg` loading—any file with matching `schema_ver` (`v10`), valid CRC-32, and valid field ranges retains user settings and saved timestamp.
- **Fixed occasional spontaneous year jump in boot clock setup**: `SET DATE (1/2)` now calls `key_init_state()` and runs 50 ms BCD dial debounce before latching the initial dial position.
- **Fixed slow-shutter `AUTO` preview brightness mismatch**: Added `GAIN` + digital LUT preview compensation when `MIN AUTO SHT` goes slower than `1/50s` (`auto_aec > 500`), eliminating dark-scene AE runaway and overexposed captures.
- **Hardened sleep wake, codecs, and SDIO edge cases**: Called `HAL_ResumeTick()` early on wake and detected card removal/swap during sleep; fixed `c3m1_jdec` Huffman Kraft bounds and non-`1×1` grayscale MCUs, DNG parser `uint32_t` overflow and `1×N` underflow, mini viewport box bounds on small images, `c3m1_jpeg` `io_err` short-circuiting, fast card-removal bailout in `sd_diskio`, and potential `sdio` infinite loops.

## [v0.1.8] - 2026-11-26

See [docs/releases/v0.1.8.md](./docs/releases/v0.1.8.md) for detailed release notes.

### Added
- **Software clock system & 2-page boot clock setup (`BOOT CLOCK`)**: Boot splash displays the full build timestamp (`YYYY-MM-DD HH:MM:SS`) after the version; added menu item `BOOT CLOCK` (`ON / OFF`, default `ON`) prompting on boot across two pages for YYYY-MM-DD and HH:MM:SS (dial adjusts value, shutter advances, `4X` goes back; seeds from build timestamp on first boot and from SD-persisted time thereafter; runs from build timestamp when `OFF`). Drives FatFs `get_fattime()`, DNG `DateTime`, and JPEG EXIF `APP1`, auto-persisting to SD on boot confirm, after capture, on sleep entry/exit, and on config save (continuing to tick per second during sleep).
- **Low-power breathing-LED sleep (`AUTO SLEEP`) & manual sleep**: Added menu item `AUTO SLEEP` (`5M / 10M / 15M / 20M / 25M / OFF`, default `10M`); sleep turns off backlight, puts ST7789 (`SLPIN`) and OV7725 (soft sleep) to sleep, disables `ADC1` and HSE/PLL dropping to 8 MHz HSI + `__WFI()`, and drives `LED1` with 100 Hz Gamma-2.0 PWM for a 3-second breathing cycle; short-pressing `ASA` wakes instantly and swallows the wake key.
- **Hardware power-tree documentation**: Documented in `README.md` and `docs/architecture.md` (§3.10) why the mainboard cannot perform true soft power-off and recommended sleep-before-switch-off usage.

### Changed
- **Remapped top-panel long-press gestures**: Long-press `4X` (≥ 600 ms) now opens the menu, and long-press `ASA` (≥ 600 ms) manually enters sleep while saving the current clock (convenient before flipping physical power switch `SW4` off).
- **Converged exposure compensation to exact `±2.0EV`**: Adjusted `EXP COMP` to `-2.0EV ~ +2.0EV` (13 stops in `1/3 EV` steps, wider `-2..0..+2` popup scale), matching OV7725's actual `+2.43 EV` highlight headroom above 18% middle gray.
- **Config schema upgraded to `schema v10` (40 B)**: Persists `auto_sleep`, `boot_clock`, and `saved_epoch`.

## [v0.1.7] - 2026-11-26

See [docs/releases/v0.1.7.md](./docs/releases/v0.1.7.md) for detailed release notes.

### Added
- **Full-screen uncropped 4:3 viewfinder (`320×240`) & inline translucent HUD**: Viewfinder covers all 480 RAW rows, compositing the bottom 20 px bar inline at 25% darkened translucency (zero flicker), with `4X` zoom and `GRID 3X3` horizontal lines re-centered accordingly.
- **Three metering modes (`METER MODE`) & center-metering reticle**: Added `METER MODE` (`STD / CENTER / ETTR`, `schema v7`) below `EXP COMP`; `CENTER` applies 6× center weighting (67% center share, removing global highlight pull-down clamp) and overlays 75%-bright white corner brackets + center cross; `ETTR` exposes to the right targeting the 98th highlight percentile.
- **Full-width 18-bit RGB666 playback & fast DNG zoom**: Switched playback to ST7789V3 `COLMOD=0x66` + 2×2 Bayer ordered dithering across full `320 px` width, added division-free 2× scaling for new DNG thumbnails, and switched DNG 1:1 zoom to a branchless fast 8-bit path.

### Fixed
- **Faster Program-AE convergence & `ETTR` highlight recovery**: Switched to event-driven 1-frame settle waits, `±2.0 EV`/step fast convergence for large errors, and clipped-pixel-ratio-accelerated `ETTR` pull-back.
- **Fixed manual-to-`AUTO` shutter overshoot (e.g. `1/8000s → AUTO`)**: Switching into `AUTO` shutter/ISO now maps current equivalent exposure seamlessly onto the P-curve and drains 2 dirty frames before AE steps, eliminating whiteout flashes and shutter overshoot.
- **Zero-warning builds**: Added `-Wl,--no-warn-rwx-segments` to silence GCC 15 RWX segment linker warnings, achieving 0 compiler warnings + 0 linker warnings.

## [v0.1.6] - 2026-11-25

See [docs/releases/v0.1.6.md](./docs/releases/v0.1.6.md) for detailed release notes.

### Added
- **In-camera photo playback & 1:1 zoom/pan**: Film-advance lever (`FILMKEY/PF10`) supports short flick to cock / long press ≥ 600 ms to enter playback (always opening on the latest photo, grouping matching `DNG+JPG` pairs, reusing the `11.3 KB` strip buffer for zero `.bss` growth). 1X supports wrap-around dial browsing, 65 ms fast display of embedded `160×120` DNG previews, automatic fallback for legacy preview-less DNGs and Baseline JPEGs (via built-in pure-integer streaming `c3m1_jdec`); `4X` enters 1:1 pixel zoom (direct full-res Bayer RAW decode for DNG, ROI-skipped decode for JPG, mini viewport box at top-right, dial up/down + `ASA` left + shutter right to pan, `4X` returns to 1X); short-pressing `ASA` in 1X opens a two-step delete dialog (deleting paired `.DNG` and `.JPG` together), and a short lever flick exits playback.
- **0.1 EV live exposure meter on bottom bar**: Computes integer `log2(eff_g / 46)` from per-frame linear luminance to display `-5.0EV ~ +3.0EV` deviation between ISO and WB (active in both manual M and auto modes, with white/yellow/red/cyan indicators).
- **±3 EV (1/3 EV step) exposure compensation (`EXP COMP`)**: Added `EXP COMP` (`-3.0EV ~ +3.0EV`, 19 steps) as menu item #3 with a mirrorless-style `-3..0..+3` popup scale (dial adjusts, `4X` resets to zero, shutter saves, `ASA` cancels) driving Q4 closed-loop software AE.
- **Debug info toggle (`DEBUG INFO`) & standalone FPS badge**: Added `DEBUG INFO` (`OFF / ON`, default `OFF`) between `FORMAT SD` and `SYSTEM INFO`, moving FPS off the bottom bar into a flicker-free inline `FPS: xx` badge above the histogram when enabled.
- **Config `schema v6`**: Keeps `0:CAYE_CFG/c3m1.cfg` at fixed 32 bytes while persisting `debug_info` and `ev_comp`.

### Fixed
- **Fixed fast auto-shutter truncation on bottom bar**: Widened the shutter field to 10 chars (60 px) to display `SA:1/23000` / `SA:1/11500` cleanly and re-spaced the 320 px status bar.
- **Hardened SD hot-plug config protection**: Paused OV7725 FIFO writes before mounting hot-plugged cards to prevent interrupt interference with SDIO, and distinguished `CFG_LOAD_IO_ERR` (auto-retrying once after a delay and never overwriting a valid on-card config on I/O error).

## [v0.1.5] - 2026-11-25

See [docs/releases/v0.1.5.md](./docs/releases/v0.1.5.md) for detailed release notes.

### Added
- **Embedded DNG preview (`IFD0` + `SubIFD`)**: Writes a standard DNG 1.4 calibrated `160×120` sRGB thumbnail in `IFD0` (~57.6 KB, reusing the SD write buffer with zero extra RAM) while `SubIFD` holds the full-resolution `644×480` 8-bit auto-linearized Bayer RAW—compatible with macOS Finder previews, Adobe Camera Raw, and fast in-camera playback.
- **Pure-integer streaming VGA Baseline JPEG & simultaneous `DNG+JPG` (`FILE FORMAT`)**: Added a float-free strip JPEG encoder (`18×644 B` row strip, 3×3 bilinear demosaic + 12-bit linear black subtraction + 3×3 CCM + IJG integer DCT, outputting `640×480` YCbCr 4:2:0 Q90 JPEG); added `FILE FORMAT` (`DNG` / `DNG+JPG` / `JPG`, default `DNG`) as menu item #1, reusing AL422B `/RRST` so `DNG+JPG` outputs strictly the exact same frame.
- **White-balance presets (`WHITE BAL`) & live Kelvin readout on bottom bar**: Added `WHITE BAL` as menu item #2 (ordered by rising color temperature: `AUTO` / `3200K` tungsten / `5500K` standard film / `6500K` daylight, default `AUTO`), unified across live view, DNG `AsShotNeutral`, and JPEGs; added live WB Kelvin readout as the third bottom-bar field (white `A5500K` in auto, yellow `3200K`/`5500K`/`6500K` when fixed).
- **Extended auto-ISO ceiling to `3200` (`MAX AUTO ISO`)**: Added `3200` (OV7725 hardware max `31×` gain) and extended bottom-bar 1/3-stop auto-ISO readout up to `3200`.
- **Config `schema v4`**: Keeps `0:CAYE_CFG/c3m1.cfg` at fixed 32 bytes while persisting `save_mode` and `wb_mode`.

### Fixed
- **Unified OV7725 DNG and JPEG color pipeline**: Replaced the inverted stock DNG `ColorMatrix1` with a Bradford-adapted `D65` `ColorMatrix1` + dynamic `AsShotNeutral (0xC628)` matched strictly to the JPEG encoder's 3×3 CCM, aligning Adobe Camera Raw "As Shot" white balance and color closely with straight-out-of-camera JPEGs.

## [v0.1.4] - 2026-11-25

See [docs/releases/v0.1.4.md](./docs/releases/v0.1.4.md) for detailed release notes.

### Added
- **Always-on Sony-style 1px focus peaking (`PEAK COLOR`)**: Always active with menu color selection (`RED / YELLOW / WHITE / BLUE`) and swatch preview; uses horizontal 1px NMS thin lines + ISO-adaptive thresholds + `s_lut_g6` dual-row ping-pong zero-copy acceleration in both `1X` and `4X`.
- **Live 64-bin mini histogram (`HISTOGRAM`)**: Menu-toggleable `66×26 px` dark-backed inline histogram at bottom-right with quarter-scale ticks covering full `0..63` luma range, lighting red on the right edge when highlight clipping exceeds 2%.
- **Translucent rule-of-thirds grid (`GRID 3X3`)**: Menu-toggleable 50% translucent 1px rule-of-thirds lines in `1X` live view (auto-hidden in `4X` zoom).
- **Config `schema v2`**: Keeps `0:CAYE_CFG/c3m1.cfg` at fixed 32 bytes while persisting `peak_color`, `hist_en`, and `grid_en`.

## [v0.1.3] - 2026-11-25

See [docs/releases/v0.1.3.md](./docs/releases/v0.1.3.md) for detailed release notes.

### Added
- **English menu system (8 items)**: Long-press `ASA` ≥ 600 ms to enter (blocked when no SD card is present), wrap-around dial scrolling across `15↔0`, `SHOT` to toggle/confirm, `ASA` to go back; includes `MAX AUTO ISO`, `MIN AUTO SHT` (4-segment P-curve transitioning into slow shutter), `ANTI-FLICKER` (50/60Hz/OFF), `BATTERY DISP` (VOLT/PCT), `FILM LEVER` (ON/OFF), `FORMAT SD` (`FF_USE_MKFS=1` zero extra RAM in-camera formatting), and `SYSTEM INFO`, with version and Git short hash (`-dirty`) pinned to the menu footer.
- **Binary SD card config persistence (`0:CAYE_CFG/c3m1.cfg`)**: Fixed 32-byte binary layout with 6-layer validation on boot/hot-plug (length, magic, schema version, firmware version, CRC-32, and field bounds), persisting all menu items plus last-used ISO mode.
- **Hakugyokurou Studio 0.5 s boot splash**: Occupies only ~1 KB Flash / 0 B static RAM (logo © Hakugyokurou Studio; "白玉楼制作所" glyphs rendered from open-source Google Noto Sans CJK SC DemiLight / SIL OFL 1.1); second half overlaps SD/sensor init and displays full version + short hash.
- **Build-time version & Git short-hash injection**: `Makefile` auto-generates `build/fw_version.h`, and CI uses `fetch-depth: 0`.

### Changed
- Split [BUILD.md](./BUILD.md) and [README.md](./README.md), adding a dedicated menu reference and asset/font license notice to `README.md`.
- Removed all shutter-counter reset logic, matching stock monotonic counter behavior.

## [v0.1.2] - 2026-11-25

See [docs/releases/v0.1.2.md](./docs/releases/v0.1.2.md) for detailed release notes.

### Added
- **OV7725 on-chip 10-bit Gamma companding + 310 KB auto-linearized DNG**: Enabled `COM7=0x01 / DSP_Ctrl1=0x87 / DSP_Ctrl4=0x02`, switched to compact 8-bit packing with an embedded 12-bit-precision `LinearizationTable` (Tag `0xC618`, `0..4064`), halving file size from stock 618 KB (2× faster SD writes) while increasing shadow tonal resolution to 2.62×.
- **OV7725 hardware ABLC thermal-drift suppression & per-channel dynamic black level**: Enabled `COM13=0xE6` to eliminate `+120` LSB warm high-ISO magenta shadow haze, and dynamically wrote per-channel `GRBG BlackLevel` by active gain to eliminate green shadow casts on extreme exposure pushes.
- **Archived experiment report & analysis scripts**: Added `docs/ov7725_experiments.md`, `scripts/analyze_gamma_exp.py`, and `scripts/analyze_blc_exp.py`, plus notes on the Type-C shared single `5.1k` `CC1/CC2` resistor charging caveat.

## [v0.1.1] - 2026-11-25

See [docs/releases/v0.1.1.md](./docs/releases/v0.1.1.md) for detailed release notes.

### Added
- Added GitHub Actions CI build verification workflow (`.github/workflows/ci.yml`) on `main` pushes and PRs.
- Added tag-triggered build & Pre-release workflow (`.github/workflows/release.yml`) reading `docs/releases/<tag>.md` and attaching `.hex` / `.bin` artifacts with CI binary size and SHA-256 checksums.

### Changed
- Removed tracked binaries under `releases/v0.1.0/` from `main`; all future release artifacts are published via CI to GitHub Release Assets, with release notes archived under `docs/releases/`.

## [v0.1.0] - 2026-11-25

First end-to-end hardware-verified open-source baseline release; see [docs/releases/v0.1.0.md](./docs/releases/v0.1.0.md) for detailed release notes and flashing checksums.

### Added
- **Always-RAW mirrorless viewfinder**: OV7725 stays continuously in `644×480` 8-bit `GRBG` RAW (`COM4=0x81` / 18 MHz / 45 fps); `1.5 KB` SRAM LUT + `DMA1` double-buffered LCD refresh delivers **15F** live view across all 16 dial stops plus instant `4X` 1:1 focus zoom.
- **Zero-lag shutter & 50Hz anti-flicker P-curve AE**: Zero-lag capture for `1/8000 ~ 1/50` and `AUTO` (`1/23000 ~ 1/50s`, ISO `100 ~ 1600`), with VSYNC-atomic single-frame long exposures for `1/25 ~ 2s`.
- **Native SDXC support (FAT32 + exFAT up to 2 TB) & `/CAYE_CAM/` directory**: Upgraded to FatFs R0.15a, fixed STM32F1 HAL SD `S18R` handshake and 2 TB overflow; automatically creates `/CAYE_CAM/CDIxxxxx.dng`.
- **Safe SD hot-plug & `VREFINT`-calibrated battery voltage**: `SDIO_CLOCK_POWER_SAVE` + card-removal `DeInit` + 150 ms debounced remount; internal 1.20V reference calibrates tri-color `3.xxV` display and `<3.25V` low-battery write protection.
- **Film-style counter & open-drain `LED1` status feedback**: Cocking the film lever advances the next frame number; `PD9` open-drain output matches `VCC5.0` and eliminates faint LED glow in live view.

### Fixed
- Fixed AL422B FIFO wrap-around horizontal tearing when writing DNGs to slow SD cards.
- Fixed stock left-right mirrored output (`COM3=0x50` + `Orientation=3`) by switching to hardware upright `COM3=0xD0` + `Orientation=1` + `GRBG`.
- Eliminated intermittent 1–2-row color glitches caused by mid-frame `CLKRC` rewrites and `COM4=0xC1` / `COM2=0x03` ringing.

## [v0.0.1] - 2026-11-25

Finalized targeted binary-patch release for the stock firmware ([c3m1-factory-patch/README.md](./c3m1-factory-patch/README.md)), applying minimal hardware-verified binary patches to stock `C3M1生产烧录.hex`.

### Added
- Added 64 KB Flash backup dumped from a production board (bit-identical to the official production hex) along with self-contained binary patch scripts and outputs (`c3m1-factory-patch/`).
- Unified default date convention across patches and custom firmware baseline: FAT file date `2026-12-26`, embedded DNG `DateTime` `2026:08:17 00:00:00`.

### Fixed
- **Slow-SD DNG wrap-around tear fix** (`C3M1_patched_dng_tear.hex`): Waits for `ov_sta == 2` (locking `FIFO_WEN = 0`) before writing SD and Flash, verified on hardware to eliminate AL422B wrap-around seam tears completely.
- **DNG horizontal mirror fix** (`C3M1_patched_dng_tear_orient.hex`): Changed OV7725 RAW to hardware upright `COM3 = 0xD0` with matching DNG `Orientation = 1` and `CFAPattern = GRBG`; verified correct orientation and color on hardware.
