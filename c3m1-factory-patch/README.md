# C3M1 Stock Factory Firmware Binary Patches (Hardware-Verified & Closed)

> **Language**: **English** | [中文](./README_cn.md)

This directory contains minimal binary patches applied directly to the stock factory firmware `C3M1生产烧录.hex`, **leaving all stock UI, exposure, button, and lens behavior untouched**, to isolate, verify, and fix DNG frame tearing and horizontal mirroring on real hardware.

> **Hardware Verification Status: All Passed (Work in this directory is closed; all further feature development continues in the parent open-source firmware project `c3m1-firmware/`)**
> - **Stock Flash Backup Check**: The 64 KB backup `c3m1_board_backup.bin` dumped from a production board has **0 bytes of difference** compared to the official `C3M1生产烧录.hex` (`0x08000000..0x0800E8C4`, 59,588 B; identical SHA-256 `d7b56c0cad6433c6...`), with `0x0800E8C4..0x08010000` entirely `0xFF`.
> - **Step 1 (`C3M1_patched_dng_tear.hex`)**: Tested on the exact same slow SD card that previously reproduced the `CDI_456.DNG` tear — **misaligned split-frame tearing is completely eliminated**.
> - **Step 2 (`C3M1_patched_dng_tear_orient.hex`, recommended for daily stock-UI use)**: Hardware-verified — **horizontal mirroring is completely fixed, standard upright `Orientation=1` output works cleanly, and `CFAPattern=GRBG` colors are 100% accurate**.

## Directory Contents

### 1. Verified Release Artifacts & Backups
- `C3M1生产烧录.hex`: Unmodified official production firmware backup (patch input + one-command rollback)
- `c3m1_board_backup.bin`: 64 KB raw Flash dump read from a real camera via ST-Link (bit-for-bit identical to `C3M1生产烧录.hex`)
- `trampoline_dng_lock.s`: 20-byte Thumb-2 pre-capture frame-lock trampoline (injected at `0x0800E900`)
- `patch_dng_tear.py`: Standalone patch script (defaults to Step 1 tear-only build; pass `--fix-mirror` for the Step 2 final build; **neither modifies any SDIO logic**)
- **Step 1 (Verified): `C3M1_patched_dng_tear.hex` / `.bin`** — Pure DNG tear-fix build (modifies only a 4-byte call site + 20-byte trampoline)
- **Step 2 (Verified, Recommended Final): `C3M1_patched_dng_tear_orient.hex` / `.bin`** — Tear fix + hardware upright orientation fixing horizontal mirror (`COM3=0xD0` + `Orientation=1` + `CFAPattern=GRBG`; 10 bytes modified in body + 20-byte trampoline)

### 2. Archived (`archive/`, Not Applied): Experimental SDIO Stability Patches
> Note: The tearing seen in sample `CDI_456.DNG` was proven and hardware-verified to be an AL422B frame-lock timing race rather than SDIO write corruption. The earlier STM32F103 ES0340 / polling-IRQ-masking SDIO patches have therefore been moved to `archive/` and are **not applied to the verified release builds**.
- `archive/trampoline.s` / `archive/patch_factory_hex.py`: SDIO polling NVIC interrupt-masking trampoline and patch script
- `archive/C3M1_patched_sdio.hex` / `.bin`: Archived 9 MHz SDIO patch build
- `archive/C3M1_patched_sdio_slow6mhz.hex` / `.bin`: Archived 6 MHz downclocked SDIO patch build

---

## Final Patch Breakdown (`C3M1_patched_dng_tear_orient.hex`, Disassembly- & Hardware-Verified)

### Step 1: DNG Frame-Tearing Fix (Included in `C3M1_patched_dng_tear.hex`)

| Patch Item | Address | Original Instruction | Patched Value | Root Cause & Purpose |
| :--- | :--- | :--- | :--- | :--- |
| **1. Capture Entry Redirect** | `0x080016B6` | `bl 0x08000B98` (`ff f7 6f fa`) | `bl 0x0800E900` (`0d f0 23 f9`) | Wait for frame lock before entering `camera_save_dng()` |
| **2. Frame-Lock Trampoline** | `0x0800E900..13` | `0xFF` unused Flash (tail of Page 29) | Poll until `ov_sta (0x20001691) == 2`, then tail-call original `camera_save_dng()` via `bx 0x08000B99` | Ensures VSYNC ISR locks `FIFO_WEN (PB3)` to `0` (freezing one complete frame in the AL422B) before executing `f_open`, `f_write(592 B header)`, and `STMFLASH_Write()` (which stalls the CPU/IRQs for 20–40 ms), preventing slow SD cards from pushing the Flash erase into the `ov_sta == 1` window where frame 2 wraps around and overwrites the 384 KB AL422B FIFO |

### Step 2: DNG Horizontal Mirror & Hardware Upright Fix (Added in `C3M1_patched_dng_tear_orient.hex`)

Stock RAW initialization sets `COM3 (0x0C)` to `0x50` (horizontal mirror only, vertical flip off) and then sets `Orientation = 3` (180° rotation) in the DNG header to flip the upside-down image right-side up — which cancels the horizontal mirror and leaves the final image mirrored left-to-right. Two fixes are possible:
- **Metadata-only**: Keep sensor output unchanged and change DNG `Orientation` from `3` to `4` (vertical flip);
- **Hardware upright (adopted here)**: Set RAW-mode `COM3` to `0xD0` (`VFLIP=1, HMIRROR=1`), matching live preview, and update DNG `Orientation` to standard upright `1` and `CFAPattern` to `GRBG`.

| Patch Item | Address | Original Value / Instruction | Patched Value | Purpose |
| :--- | :--- | :--- | :--- | :--- |
| **3. Enable RAW VFLIP** | `0x08002632` | `movs r1, #0x50` (`50 21`) | `movs r1, #0xD0` (`d0 21`) | Matches RAW-mode `COM3` to live preview (`0x0800254E`): `VFLIP=1, HMIRROR=1` (native upright readout, eliminating left-right mirror) |
| **4. Upright DNG Orientation** | `0x080080C6` | `Orientation = 3` (`03 00 00 00`) | `Orientation = 1` (`01 00 00 00`) | Sensor now outputs an upright image; standard `Orientation = 1` has zero compatibility issues across viewers and RAW converters |
| **5. Sync Bayer Pattern** | `0x0800811A` | `CFAPattern = BGGR` (`02 01 01 00`) | `CFAPattern = GRBG` (`01 00 02 01`) | `VFLIP=1` reads 480 (even) rows in reverse order, flipping `BGGR` vertically into `GRBG` (colors verified normal on real hardware) |

> **Why choose "Hardware Upright" instead of simply changing `Orientation=4`?**
> - **Enables streaming in-camera JPEG**: STM32F103 only has 64 KB SRAM, so streaming VGA JPEG encoding directly from the AL422B cannot buffer a full frame to flip vertically. With `COM3=0xD0`, the sensor scans right-side up from the top-left corner, so both JPEG and DNG are natively `Orientation=1`, avoiding viewers/messaging apps that ignore EXIF flip tags.
> - **Zero quality or compute penalty**: Supporting `GRBG` in a 3×3 demosaic is just a 2-bit row/column parity constant with zero runtime cost; similarly, on-chip 1D Log/Gamma companding (`GAM1~15` + `LinearizationTable`) is a per-pixel scalar map completely independent of Bayer phase.

## Regenerating the Patches

```bash
cd c3m1-factory-patch

# Step 1: Pure DNG tear-fix build
python3 patch_dng_tear.py

# Step 2 (recommended final): Tear fix + horizontal mirror fix (hardware upright)
python3 patch_dng_tear.py --fix-mirror
```

## SWD Flashing & Rollback (Hardware-Verified Commands)

> **Safety & Wiring Reminders**:
> 1. `VBUS` on the mainboard MicroUSB port (`USB1`) connects directly to `VCC3.3` — **NEVER plug it into a 5V PC USB port!** Choose only one power source (either power OFF supplied by the debugger's `3.3V`, or power ON by battery with the debugger's `3.3V` disconnected).
> 2. **NEVER use an OTG MicroUSB cable**: OTG plugs short `Pin 4 (ID)` to `GND`, holding `NRST` permanently at 0V and preventing halt/Flash access. Use a standard 4-wire non-OTG cable (`VBUS=3.3V, D-=SWDIO, D+=SWCLK, GND=GND`, `NRST` disconnected) with `reset_config none` for reliable flashing.

```bash
cd c3m1-factory-patch

# Recommended: flash the final verified patch via ST-Link (tear + mirror fix; does not erase 0x08070000 shutter counter)
openocd -f interface/stlink.cfg -f target/stm32f1x.cfg \
  -c "reset_config none; program C3M1_patched_dng_tear_orient.hex verify reset exit"

# Or flash Step 1 tear-only build
openocd -f interface/stlink.cfg -f target/stm32f1x.cfg \
  -c "reset_config none; program C3M1_patched_dng_tear.hex verify reset exit"

# One-command rollback to unmodified stock factory firmware
openocd -f interface/stlink.cfg -f target/stm32f1x.cfg \
  -c "reset_config none; program C3M1生产烧录.hex verify reset exit"

# For CMSIS-DAP, replace `-f interface/stlink.cfg -f target/stm32f1x.cfg` with `-f ../dap.cfg`
```

---

## C3BL ABI 2.0 App Repack (`c3m1_factory_app.c3fw`)

`pack_c3bl_app.py` + `c3bl_factory_hooks.s` repack `C3M1_patched_dng_tear_orient.hex` into a flashable **C3BL ABI 2.0** App (`c3m1_factory_app.{c3fw,hex,bin}`, `59.5 KB / 384 KB`) that coexists with the C3M1 dual-partition Bootloader (`0x08000000..0x0800FFFF`):

- **Rigid Flash & SRAM Relocation**: Relocates all 153 Flash pointers by `+0x10400` (`0x08010400`, 1024 B VTOR aligned) and all 132 SRAM pointers by `+0x1600` (`0x20001600..0x20003658`), keeping `BL_RAM` (`0x20000000..0x200015DF`) and `C3M1_BL_MBOX` (`0x200015E0..0x200015FF`) completely intact.
- **Multi-Slot Wear-Leveled Shutter Counter**: Forwards `SysTick` to `C3M1_BL->systick_isr()` and bridges all 4 `0x08070000` shutter-counter accesses to `C3M1_BL->flash_counter_load()` / `flash_counter_save()`, preserving seamless switching with C3M1's 1,022-slot wear-leveled counter (and stock single-slot format).
- **In-Camera Return to C3BL Rescue Mode**: Holding **`4X` (PF3) ≥ 1.5 s** in live view writes `C3M1_MBOX_CMD_RESCUE` and soft-reboots into C3BL Rescue Mode (holding `4X` on power-on also works). Place both `c3m1_app.c3fw` and `c3m1_factory_app.c3fw` under `/CAYE_FW/`, then use the shutter dial + `SHOT` in C3BL Rescue Mode to switch freely on a single SD card.

```bash
python3 c3m1-factory-patch/pack_c3bl_app.py
```

---

## Appendix: Archived Experimental SDIO Patch Details (in `archive/`, Not Applied)

| Patch Item | Address | Original Instruction / Value | Patched Value | Design Goal |
| :--- | :--- | :--- | :--- | :--- |
| **1. Disable SDIO HW Flow Control** | `0x080018F6` | `mov.w r3, #0x4000` (`4f f4 80 43`) | `movs r3, #0; nop` (`00 23 00 bf`) | Work around STM32F103 erratum ES0340 |
| **2. Mask Peripheral IRQs During Polling I/O** | `0x08005C52`<br>`0x08005C76`<br>`0x0800E900..3F` | `bl 0x080042F4`<br>`bl 0x08004548` | Mask peripheral IRQs via `NVIC->ICER[0..1]` during read/write and save/restore `NVIC->ISER[0..1]` (keeping `SysTick`) | Prevent interrupts during polling FIFO transfers from causing SDIO FIFO underrun/overrun |
| **3. Extend Card-Ready Wait Timeout** | `0x08007468`<br>`0x0800749C` | `100,001` (`0x000186A1`) | `1,000,000` (`0x000F4240`) | Tolerate internal erase/program stalls on slower SD cards |
| **4. Optional Downclock (`slow6mhz`)** | `0x080018FC` | `movs r3, #6` (9 MHz) | `movs r3, #10` (6 MHz) | Reduced-clock control test |

---

## Disclaimer

- All binary patch analysis, authoring, disassembly verification, hardware backup, and flashing verification in this directory were performed by **Gemini 4 Neon**; human involvement was limited to taking test shots on the camera and inspecting the resulting images.
- Hardware test coverage is limited: **each patched firmware was verified with only ~5 test shots across 2 SD cards**, which cannot guarantee coverage of all hardware revisions, SD card models, or edge cases.
- **External users who flash or run any firmware or script in this directory assume all risks and consequences (including but not limited to failed flashes, data loss, or hardware damage).** Always back up your own stock firmware and double-check 3.3V SWD wiring before flashing.
- **If you do not trust AI-authored patches, do not use them** — stay on the stock factory firmware.

---

## License

All stock factory firmware dumps and binary patch artifacts in this directory (`c3m1-factory-patch/`) are separately licensed under **[Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International (CC BY-NC-SA 4.0)](https://creativecommons.org/licenses/by-nc-sa/4.0/)** — see [LICENSE](./LICENSE). The parent firmware repository outside this directory is dual-licensed under `PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0` (see [../LICENSE](../LICENSE)); commercial redistributors under `MulanPubL-2.0` must exclude this directory.
