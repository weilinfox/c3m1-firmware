# Build & Flashing Guide (macOS / Linux)

> **Language**: **English** | [中文](./BUILD_cn.md)

This guide explains how to build and flash `c3m1-firmware` on macOS / Linux using command-line tools without STM32CubeIDE.

---

## 1. Install the Toolchain

- **macOS**:
  ```bash
  brew install --cask gcc-arm-embedded
  brew install openocd
  ```
- **Ubuntu / Debian**:
  ```bash
  sudo apt update
  sudo apt install gcc-arm-none-eabi libnewlib-arm-none-eabi make openocd
  ```

---

## 2. Build the Firmware

```bash
make -j
```

Build outputs are placed in `build/` (from `v0.2.0` onward, using a dual-partition Bootloader + App layout):
- `build/c3m1_full.hex` (**recommended for first-time full SWD flashing**; contains `0x08000000` Bootloader + `0x08010000` App and strictly leaves the `0x08070000` shutter-counter page untouched)
- `build/c3m1_full.bin` (combined raw binary)
- `build/c3m1_app.c3fw` (**tool-free SD card update package**; place at `/CAYE_FW/c3m1_app.c3fw` on the SD card and flash via the `FIRMWARE UPDATE` menu or by holding `4X` at power-on)
- `build/c3m1_app.hex` / `build/c3m1_bootloader.hex` (individual partition images; during development, use `make flash-app-stlink` to rapidly reflash only the App)
- `build/bootloader/c3m1_bootloader.{elf,map}` and `build/app/c3m1_app.{elf,map}` (with debug symbols and memory maps)
- `build/fw_version.h` (auto-generated)

### Automatic Version & Git Hash Injection
Before every build, `Makefile` automatically generates `build/fw_version.h` (with `cmp -s` change detection to avoid unnecessary rebuilds):
- `FW_VERSION_STR` / `FW_VER_MAJOR` / `FW_VER_MINOR` / `FW_VER_PATCH`: Parsed from `FW_VERSION` in `Makefile` (overridable via `make FW_VERSION=vX.Y.Z`); used on the boot splash screen, menu footer, `CAMERA INFO` (showing both Bootloader and App versions), `C3AP` / `C3FW` image headers, and written to the SD binary config `0:CAYE_CFG/c3m1.cfg` for firmware version tracking.
- `FW_GIT_HASH_STR`: Taken from `git rev-parse --short HEAD`; automatically appends `-dirty` when the working tree has uncommitted changes (e.g., `cf8b90d-dirty`), distinguishing release builds from local test builds.

To clean all build artifacts:
```bash
make clean
```

---

## 3. Panel Batch Fine-Tuning (Optional)

If a different batch of 2.0" ST7789V3 panels shows inverted colors or orientation issues, adjust the macros in `Drivers/BSP/LCD/lcd.h` and rebuild with `make -j` (no application code changes required):
- `LCD_ST7789_INVERSION`: `1` enables inversion (`0x21`, common for IPS panels) / `0` disables inversion (`0x20`)
- `LCD_ST7789_RGB_ORDER`: `0x00` (RGB) / `0x08` (BGR)
- To flip the viewfinder vertically by 180°, adjust the default scan direction in `lcd_display_dir(1)` inside `Drivers/BSP/LCD/lcd.c`.

---

## 4. SWD Flashing (Multiplexed MicroUSB Port)

> **Safety Warnings**:
> 1. `VBUS` on the mainboard MicroUSB port (`USB1`) is wired directly to **`VCC3.3`** — **NEVER plug it directly into a 5V PC USB port!** Connect only through a 3.3V SWD debugger such as ST-Link or CMSIS-DAP (pinout: `Pin1=3.3V, Pin2=SWDIO, Pin3=SWCLK, Pin4=NRST, Pin5=GND`; see below for powered-off vs. powered-on wiring).
> 2. **NEVER use an OTG MicroUSB cable**: MicroUSB `Pin4 (ID)` connects directly to STM32 `NRST` on the mainboard. OTG cables internally short `ID` to `GND`, permanently holding the MCU in reset so flashing fails (OpenOCD reports `Halt timed out` / `DHCSR=0x02010001`). Use a standard **4-wire non-OTG MicroUSB cable** (leaving `NRST` floating) together with `reset_config none` for reliable flashing.

### Recommended Cable & Wiring Example

We recommend a **non-OTG solderless MicroUSB screw-terminal cable + 4 male-to-female DuPont jumper wires** with an ST-Link V2 (or CMSIS-DAP) for repeatable solder-free connections:

- **Cable selection note**: On 5-pin green-terminal solderless MicroUSB cables, the 5th terminal (often labeled `S`) usually connects to the metal USB shell shield rather than the `ID` pin. Simply verify with a multimeter that **`ID` is floating (not shorted to `GND`)** inside the plug, and leave the `S` terminal unconnected.
- **4-Wire Pin Mapping** (connect only these 4 wires; never accidentally plug into `5.0V` on the ST-Link):

| MicroUSB Terminal Silkscreen | MicroUSB Pin | C3M1 Mainboard Signal | ST-Link V2 Pin | Photo Wire Color / Notes |
| :---: | :---: | :---: | :---: | :--- |
| **`+`** | `Pin 1 (VBUS)` | **`VCC3.3`** | **`3.3V`** | Red wire in photo; **connect ONLY when flashing powered OFF**; NEVER connect to `5.0V` |
| **`D-`** | `Pin 2 (D-)` | **`SWDIO`** | **`SWDIO`** | Brown wire in photo |
| **`D+`** | `Pin 3 (D+)` | **`SWCLK`** | **`SWCLK`** | Black wire in photo |
| **`-`** | `Pin 5 (GND)` | **`GND`** | **`GND`** | White wire in photo |
| `ID` / `S` | `Pin 4` / Shell | `NRST` / Shield | **NC (Floating)** | `NRST` is not needed when using `reset_config none` |

- **Wiring Difference: Power Switch `SW4` ON vs. OFF (Important)**:

| Camera Power Switch `SW4` State | Wiring | Notes & Precautions |
| :--- | :--- | :--- |
| **OFF (Recommended)** | **Connect 4 wires**: `+ (3.3V)`, `D- (SWDIO)`, `D+ (SWCLK)`, `- (GND)` | The ST-Link `3.3V` pin powers the board's `VCC3.3` rail (STM32) alone, avoiding dual-supply conflicts and sleep interference. Because the LCD backlight and camera sensor run off the battery boost rail `VCC5.0`, **a black screen while flashing powered off is completely normal** — simply unplug and power on afterward. |
| **ON (Battery Powered)** | **Connect ONLY 3 wires**: `D- (SWDIO)`, `D+ (SWCLK)`, `- (GND)` — **DISCONNECT the red `+ (3.3V)` wire** | Common aluminum-cased ST-Link V2 clones have a **3.3V LDO power output** on the `3.3V` pin. When powered on, the board's `AMS1117-3.3V` also drives `VCC3.3`; never parallel two 3.3V outputs or voltage mismatch can back-feed and overheat/damage the LDOs. Flashing while powered on lets the camera reset directly to a live screen.<br>(Exception: genuine ST-Link / J-Link probes with a high-impedance `VTref / TVCC` sense pin do not supply power and still require `VTref` connected when flashing powered on.) |

- **Power-Up & Connection Checklist**:
  1. After tightening the screw terminals, check with a multimeter before first use that `+` and `-` are not shorted, and double-check that the ST-Link end is plugged into **`3.3V`** rather than the adjacent `5.0V` pin.
  2. When flashing powered on, if the camera has entered low-power sleep, SWD may report `unable to connect to the target`; short-press `ASA` to wake the camera before running the flash command.

Reference photos (shot on a C3M1 running firmware `v0.1.16`):

**Completed harness (solderless MicroUSB terminal cable + DuPont jumpers + ST-Link V2):**

![Completed wiring harness](./docs/imgs/CDI01157.jpg)

**Close-up of the 5-pin solderless terminal and ST-Link V2 header (`S` left floating; shown with the 4-wire `- / D+ / D- / +` layout for powered-off flashing — disconnect the red `3.3V` wire when powered on by battery):**

![DuPont jumper close-up](./docs/imgs/CDI01160.jpg)

### Flashing Pre-Built GitHub Release Binaries (No Build Needed)
If you do not want to compile locally, download the release files (and `SHA256SUMS.txt` to verify integrity) directly from GitHub Releases:
- **First-time upgrade from legacy firmware (full SWD flash of Bootloader + App)**: Download `c3m1_full_vX.Y.Z.hex` and flash via OpenOCD + ST-Link (preserves the `0x08070000` shutter counter):
  ```bash
  shasum -a 256 -c SHA256SUMS.txt   # On Linux, use: sha256sum -c SHA256SUMS.txt
  openocd -f interface/stlink.cfg -f target/stm32f1x.cfg \
    -c "reset_config none; adapter speed 50; init; reset halt; adapter speed 1000; program c3m1_full_vX.Y.Z.hex verify reset exit"
  ```
- **Subsequent routine upgrades (cable-free SD card update)**: Download `c3m1_app_vX.Y.Z.c3fw`, rename it to `c3m1_app.c3fw`, place it at `/CAYE_FW/c3m1_app.c3fw` on the SD card, and run **`FIRMWARE UPDATE`** in the camera menu (or hold **`4X`** at power-on to enter the Bootloader rescue screen and press `SHOT`).
- **STM32CubeProgrammer / J-Flash**: Choose **SWD** interface and **Software system reset**, then program `c3m1_full_vX.Y.Z.hex` (or `c3m1_full_vX.Y.Z.bin` at start address `0x08000000`).

### Flashing with ST-Link V2 (Recommended After Building from Source)
```bash
make flash-stlink       # Flash full image (Bootloader + App, preserves shutter counter)
make flash-app-stlink   # Flash App partition only (0x08010000, fast dev iteration)
```
(Uses `interface/stlink.cfg`, `target/stm32f1x.cfg`, and `reset_config none`, automatically verifying and resetting to run.)

### Flashing with CMSIS-DAP / DAPLink
```bash
make flash
```
(Uses `dap.cfg` in the repository root.)

### Restoring Stock Factory Firmware
To revert to stock firmware, flash `软件部分/C3M1生产烧录.hex` from the original release package, or use the verified targeted binary patch in [c3m1-factory-patch/](./c3m1-factory-patch/README.md).

---

## 5. Connecting to a PC via ST-Link (SWD RTT CLI & Photo Pull)

Because neither `PA11/PA12` (hardware USB FS) nor `PA9/PA10` (USART1) is broken out on the stock PCB and the `USB1` MicroUSB port actually wires to `PA13/PA14 (SWD)`, the firmware includes a dedicated **`SWD PC LINK`** screen as the second-to-last menu item (right above `EXIT MENU`), powered by SEGGER RTT over SWD (no hardware mod, no reset). Opening it pauses live view, responds to PC commands with 1 ms latency, and displays live status and transfer progress bars on screen; press **`ASA`** anytime to exit back to the menu. Pair it with the zero-dependency Python CLI `scripts/c3m1_swd.py` and OpenOCD 0.12+ over your existing ST-Link V2:

> **Wiring & Steps**:
> 1. **Connect ONLY 3 wires (`SWDIO`, `SWCLK`, `GND`) and be sure to disconnect the red `3.3V` wire** on standard ST-Link V2 adapters to avoid paralleling two 3.3V LDOs while battery-powered;
> 2. Power on the camera, open the menu (long-press `4X`), scroll to the second-to-last item **`SWD PC LINK`**, and press `SHOT` to open the link screen (press **`ASA`** when done);
> 3. Run the commands below from the `c3m1-firmware/` directory on your PC.

> **Measured Throughput (ST-Link V2, default `1800 kHz` SWD + `1 ms` RTT polling, end-to-end IEEE CRC-32 verified)**:
> - Single `360 KB` (`368,768 B`) DNG: **`75.9 KB/s`** (~**`4.7 s`**);
> - Single `54–97 KB` in-camera JPEG: **`76–84 KB/s`** (~**`0.6–1.3 s`**);
> - Single-session batch `pull` of 10 files (5×DNG + 5×JPG, `2,213,812 B` total): **`74.1 KB/s`** average (~**`29 s`**), zero errors;
> - `put` / `push-fw` uploading a `181 KB` `.c3fw` update package to SD: **`37.9 KB/s`** (~**`4.7 s`**, 512 B chunked flow control + `_swd.tmp` atomic rename + IEEE CRC-32 check).

Common commands (run inside `c3m1-firmware/`):
```bash
# Query live camera status (firmware version/hash, battery, live FPS/render ms, gain, WB, black level, SD free space)
python3 scripts/c3m1_swd.py status

# Sync the PC's current clock to the camera in one command (auto-saved to SD config)
python3 scripts/c3m1_swd.py sync-time

# List SD card photo directory (defaults to /CAYE_CAM; also accepts / or /CAYE_CFG)
python3 scripts/c3m1_swd.py ls
python3 scripts/c3m1_swd.py ls /CAYE_CFG

# Pull a single DNG / JPEG or config file from the SD card (auto IEEE CRC-32 verified)
python3 scripts/c3m1_swd.py get /CAYE_CAM/20261129/CDI01268.dng
python3 scripts/c3m1_swd.py get /CAYE_CFG/c3m1.cfg

# Batch-pull a directory or shot-number range in one connection (supports -r recursive, --range, --match, --skip-existing)
python3 scripts/c3m1_swd.py pull /CAYE_CAM/20261129 ./photos --range 1268-1272
python3 scripts/c3m1_swd.py pull -r /CAYE_CAM ./photos --skip-existing

# Upload a file to the SD card, or push a .c3fw firmware package for reader-free FIRMWARE UPDATE upgrades
python3 scripts/c3m1_swd.py put ./local_file.bin /CAYE_FW/local_file.bin
python3 scripts/c3m1_swd.py push-fw build/c3m1_app.c3fw

# Bootloader Rescue Mode (hold 4X at power-on, or when App CRC is invalid):
# Push .c3fw and flash immediately, trigger SD flash, or boot the existing valid App
python3 scripts/c3m1_swd.py push-fw build/c3m1_app.c3fw --flash
python3 scripts/c3m1_swd.py flash
python3 scripts/c3m1_swd.py boot

# Subscribe to live 1 Hz viewfinder telemetry logs (Ctrl-C stops and disables streaming cleanly)
python3 scripts/c3m1_swd.py log

# Open an interactive shell (ping / status / time / ls / get / put / flash / boot / help)
python3 scripts/c3m1_swd.py shell
```

---

## 6. UART Debug Logging (Bodge-Wired Only, Disabled by Default)
- **Note**: The stock C3M1 PCB does not break out `USART1` (`PA9/PA10` are unconnected). For routine debugging and live telemetry, use **ST-Link SWD RTT** from Section 5 or the `DEBUG INFO` menu overlay.
- Production builds default to `DEBUG_LOG=0` (macro `C3M1_DEBUG_LOG=0`), completely stripping `USART1` initialization and `printf` calls (saving Flash and avoiding runtime blocking overhead).
- Only if you have soldered bodge wires to `PA9=TX` and `PA10=RX` (`115200 8N1`), build with `make clean && make DEBUG_LOG=1 -j` to enable UART logging.
