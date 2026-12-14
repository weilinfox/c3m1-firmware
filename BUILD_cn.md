# 构建与烧录指南（macOS / Linux）

> **语言**：[English](./BUILD.md) | **中文**

本文档介绍如何在 macOS / Linux 下脱离 STM32CubeIDE，使用命令行工具链编译与烧录 `c3m1-firmware`。

---

## 1. 安装工具链

- **macOS**：
  ```bash
  brew install --cask gcc-arm-embedded
  brew install openocd
  ```
- **Ubuntu / Debian**：
  ```bash
  sudo apt update
  sudo apt install gcc-arm-none-eabi libnewlib-arm-none-eabi make openocd
  ```

---

## 2. 编译固件

```bash
make -j
```

构建产物输出至 `build/` 目录（`v0.2.0` 起采用 Bootloader + App 双分区布局）：
- `build/c3m1_full.hex`（**首次 SWD 整机烧录推荐**，含 `0x08000000` Bootloader + `0x08010000` App，严格不触碰 `0x08070000` 快门计数页）
- `build/c3m1_full.bin`（合并裸二进制）
- `build/c3m1_app.c3fw`（**SD 卡免拆升级包**，放入 SD 卡 `/CAYE_FW/c3m1_app.c3fw` 经 `CAMERA SETTINGS > FIRMWARE UPDATE` 或开机按住 `4X` 刷写）
- `build/c3m1_app.hex` / `build/c3m1_bootloader.hex`（独立分区镜像，开发时可用 `make flash-app-stlink` 仅快速重刷 App）
- `build/bootloader/c3m1_bootloader.{elf,map}` 与 `build/app/c3m1_app.{elf,map}`（带调试符号与内存映射表）
- `build/fw_version.h`（自动生成）

### 版本号与短哈希自动注入
`Makefile` 在每次编译前会自动生成 `build/fw_version.h`（带 `cmp -s` 变更检测，未变化时不触发多余重编）：
- `FW_VERSION_STR` / `FW_VER_MAJOR` / `FW_VER_MINOR` / `FW_VER_PATCH`：由 `Makefile` 中的 `FW_VERSION`（可通过 `make FW_VERSION=vX.Y.Z` 覆盖）解析，既用于开机画面、菜单底栏、`CAMERA INFO`（同时展示 Bootloader 与 App 版本）及 `C3AP` / `C3FW` 镜像头，也写入 SD 卡二进制配置 `0:CAYE_CFG/c3m1.cfg` 做固件版本校验。
- `FW_GIT_HASH_STR`：来自 `git rev-parse --short HEAD`；当工作区存在未提交改动时自动追加 `-dirty` 后缀（例如 `cf8b90d-dirty`），便于区分正式构建与本地调试版本。

如需清理全部构建产物：
```bash
make clean
```

---

## 3. 实机屏幕批次微调（可选）

若不同批次 2.0" ST7789V3 屏幕出现颜色反转或方向偏差，只需修改 `Drivers/BSP/LCD/lcd.h` 中对应宏后重新 `make -j`（无需改动业务逻辑）：
- `LCD_ST7789_INVERSION`：`1` 开启反相 (`0x21`，IPS 屏常用) / `0` 关闭反相 (`0x20`)
- `LCD_ST7789_RGB_ORDER`：`0x00` (RGB) / `0x08` (BGR)
- 如需将横屏取景画面 180° 翻转，可将 `Drivers/BSP/LCD/lcd.c` 中的 `ST7789_MADCTL_LANDSCAPE` 由 `0xA0U`（MY=1/MX=0/MV=1）调整为 `0x60U`（MY=0/MX=1/MV=1）。

---

## 4. SWD 烧录（MicroUSB 复用口）

> **安全警告**：
> 1. 主板 MicroUSB (`USB1`) 的 `VBUS` 直连 **`VCC3.3`**，**严禁直接插电脑 5V USB 口**！请仅通过外部 ST-Link / CMSIS-DAP 的 3.3V SWD 接口连接（引脚定义：`Pin1=3.3V, Pin2=SWDIO, Pin3=SWCLK, Pin4=NRST, Pin5=GND`；关机/开机供电接线区别见下文）。
> 2. **切勿使用 OTG MicroUSB 线**：MicroUSB `Pin4 (ID)` 在主板上直连 STM32 `NRST`，OTG 线内部将 `ID` 与 `GND` 短接会导致芯片被永久拉低复位而无法连接烧录（OpenOCD 报 `Halt timed out` / `DHCSR=0x02010001`）。请使用普通 **4 芯非 OTG MicroUSB 线**（悬空 `NRST`），配合 `reset_config none` 即可稳定烧录。

### 固件刷写用线材和连线示例

推荐使用 **非 OTG 免焊 MicroUSB 端子线 + 4 根公对母杜邦线** 连接 ST-Link V2（或 CMSIS-DAP）进行刷写，无需焊接即可稳定复接：

- **线材挑选注意**：具有 5pin 绿端子的免焊 MicroUSB 线，第 5 个引脚（常标为 `S`）往往并未引出 `ID` 引脚，而是引出了 MicroUSB 接口的金属外壳屏蔽层；只需用万用表确认线材内部 **`ID` 引脚悬空（未与 `GND` 短接）** 即可正常使用，端子上的 `S` 脚保持悬空不接。
- **4 线接线对照**（仅需接以下 4 根线，切勿误接 ST-Link 的 `5.0V`）：

| MicroUSB 端子丝印 | MicroUSB 引脚 | C3M1 主板信号 | ST-Link V2 引脚 | 示例图线色 / 说明 |
| :---: | :---: | :---: | :---: | :--- |
| **`+`** | `Pin 1 (VBUS)` | **`VCC3.3`** | **`3.3V`** | 示例红线；**仅关机烧录时接**，严禁接 `5.0V` |
| **`D-`** | `Pin 2 (D-)` | **`SWDIO`** | **`SWDIO`** | 示例棕线 |
| **`D+`** | `Pin 3 (D+)` | **`SWCLK`** | **`SWCLK`** | 示例黑线 |
| **`-`** | `Pin 5 (GND)` | **`GND`** | **`GND`** | 示例白线 |
| `ID` / `S` | `Pin 4` / 外壳 | `NRST` / 屏蔽 | **不接（悬空）** | 配合 `reset_config none` 无需接 `NRST` |

- **机身电源开关 `SW4` 开启 vs 关闭时的接线区别（重要）**：

| 机身电源开关 `SW4` 状态 | 接线方式 | 说明与注意事项 |
| :--- | :--- | :--- |
| **关闭（推荐）** | **接 4 线**：`+ (3.3V)`、`D- (SWDIO)`、`D+ (SWCLK)`、`- (GND)` | 由 ST-Link 的 `3.3V` 引脚单独给主板 `VCC3.3`（STM32）供电，无双电源冲突、不受休眠影响；由于屏幕背光与摄像头由电池升压轨 `VCC5.0` 供电，**关机刷写时黑屏属正常现象**，刷完拔线再开机即可。 |
| **开启（电池供电）** | **仅接 3 线**：`D- (SWDIO)`、`D+ (SWCLK)`、`- (GND)`，**断开 `+ (3.3V)` 红线** | 常见铝壳 ST-Link V2 的 `3.3V` 脚为 **LDO 电源输出**，开机时主板 `AMS1117-3.3V` 也在向 `VCC3.3` 输出 3.3V，切勿把两路 3.3V 输出直接并联以免压差反灌发热或损坏 LDO；开机状态下刷完可直接复位亮屏看效果。<br>（例外：原装 ST-Link / J-Link 等带高阻 `VTref / TVCC` 电平检测脚的调试器不对外供电，开机刷写时仍需接 `VTref` 脚以检测目标板电平。） |

- **上电与连接提示**：
  1. 拧紧端子后，首次使用前建议先用万用表确认 `+` 与 `-` 无短路，且 ST-Link 端确认插在 **`3.3V`** 而非相邻的 `5.0V`。
  2. 开机刷写时，若相机已自动进入低功耗休眠，SWD 可能报 `unable to connect to the target`；先短按 `ASA` 唤醒相机后再执行烧录命令。

附图（使用 C3M1 拍摄，固件版本 `v0.1.16`）：

**已经连好的线材（免焊 MicroUSB 端子线 + 杜邦线 + ST-Link V2）：**

![已经连好的线材](./docs/imgs/CDI01157.jpg)

**5pin 免焊端子与 ST-Link V2 引脚特写（`S` 脚悬空；图示为关机刷写的 `- / D+ / D- / +` 四线接法，若开机电池供电则断开红线 `3.3V`）：**

![杜邦线特写](./docs/imgs/CDI01160.jpg)

### 直接烧录 GitHub Release 预编译固件（免编译）
若无需本地编译，可直接从 GitHub Releases 下载对应版本的发布包（及 `SHA256SUMS.txt` 校验完整性）：
- **首次从旧版升级（SWD 整机刷入 Bootloader + App）**：下载 `c3m1_full_vX.Y.Z.hex` 后使用 OpenOCD + ST-Link 烧录（不触碰 `0x08070000` 快门数）：
  ```bash
  shasum -a 256 -c SHA256SUMS.txt   # Linux 可用 sha256sum -c SHA256SUMS.txt
  openocd -f interface/stlink.cfg -f target/stm32f1x.cfg \
    -c "reset_config none; adapter speed 50; init; reset halt; adapter speed 1000; program c3m1_full_vX.Y.Z.hex verify reset exit"
  ```
- **后续日常升级（免插线 SD 卡升级）**：下载 `c3m1_app_vX.Y.Z.c3fw` 重命名为 `c3m1_app.c3fw` 放入 SD 卡 `/CAYE_FW/c3m1_app.c3fw`，在相机菜单进入 **`CAMERA SETTINGS > FIRMWARE UPDATE`** 确认升级（或在开机时按住 **`4X`** 进入 Bootloader 救砖界面按 `SHOT` 刷写）。
- **STM32CubeProgrammer / J-Flash**：接口选择 **SWD**，Reset Mode 选择 **Software system reset**，烧录 `c3m1_full_vX.Y.Z.hex`（或 `c3m1_full_vX.Y.Z.bin` 指定起始地址 `0x08000000`）。

### 使用 ST-Link V2（源码构建后推荐）
```bash
make flash-stlink       # 刷写整机（Bootloader + App，保留快门数）
make flash-app-stlink   # 仅刷写 App 分区（0x08010000，开发快速迭代）
```
（已内置 `interface/stlink.cfg`、`target/stm32f1x.cfg` 与 `reset_config none`，自动校验并复位启动。）

### 使用 CMSIS-DAP / DAPLink
```bash
make flash
```
（使用仓库根目录的 `dap.cfg`。）

### 恢复出厂固件
如需恢复出厂固件，直接烧录原资料包中的 `软件部分/C3M1生产烧录.hex`，或使用 [c3m1-factory-patch/](./c3m1-factory-patch/README_cn.md) 中已验证的定向补丁版。

---

## 5. 通过 ST-Link 实时连接电脑（SWD RTT 命令行与导图）

原厂主板 `PA11/PA12`（硬件 USB FS）与 `PA9/PA10`（USART1）均未引出，`USB1` MicroUSB 口实际连接 `PA13/PA14 (SWD)`。固件在 **`CAMERA SETTINGS > PC LINK`** 内置了独立的联机界面（基于 SEGGER RTT over SWD，无需改板、不复位），进入后自动暂停取景、以 1 ms 延迟响应电脑命令并在屏幕实时显示状态与传输进度条，按 **`ASA`** 即可随时退出返回子菜单。配合仓库自带的零依赖 Python 工具 `scripts/c3m1_swd.py` 与 OpenOCD 0.12+ 即可通过现有 ST-Link V2 与相机交互：

> **接线与操作步骤**：
> 1. **仅接 3 线（`SWDIO`、`SWCLK`、`GND`），务必断开普通 ST-Link V2 的 `3.3V` 红线**，避免开机电池供电时双 3.3V LDO 并联反灌；
> 2. 相机开机进入菜单（长按 `4X`），进入 **`CAMERA SETTINGS > PC LINK`**，按 `SHOT` 打开独立联机界面（完成后按 **`ASA`** 退出）；
> 3. 在电脑端 `c3m1-firmware/` 目录下运行下方命令。

> **实测传输速率（ST-Link V2，默认 `1800 kHz` SWD + `1 ms` RTT 轮询，全流程 IEEE CRC-32 校验）**：
> - 单张 `360 KB`（`368,768 B`）DNG：**`75.9 KB/s`**（约 **`4.7 s`**）；
> - 单张 `54–97 KB` 直出 JPEG：**`76–84 KB/s`**（约 **`0.6–1.3 s`**）；
> - 单次连接批量 `pull` 10 个文件（5×DNG + 5×JPG，共 `2,213,812 B`）：均速 **`74.1 KB/s`**（约 **`29 s`**），零错码通过；
> - `put` / `push-fw` 上传 `181 KB` `.c3fw` 升级包至 SD 卡：**`37.9 KB/s`**（约 **`4.7 s`**，512 B 分块流控 + `_swd.tmp` 原子重命名 + IEEE CRC-32 校验）。

常用命令（在 `c3m1-firmware/` 目录下运行）：
```bash
# 查看相机实时状态（固件版本/哈希、电量、实时 FPS/绘制耗时、增益、WB、黑电平、SD 剩余空间）
python3 scripts/c3m1_swd.py status

# 一键将电脑当前时间同步给相机（自动写入 SD 卡配置）
python3 scripts/c3m1_swd.py sync-time

# 列出 SD 卡相册目录（默认 /CAYE_CAM，也可指定 / 或 /CAYE_CFG）
python3 scripts/c3m1_swd.py ls
python3 scripts/c3m1_swd.py ls /CAYE_CFG

# 从相机 SD 卡拉取单张 DNG / JPEG 或配置文件（自动校验 IEEE CRC-32）
python3 scripts/c3m1_swd.py get /CAYE_CAM/20261129/CDI01268.dng
python3 scripts/c3m1_swd.py get /CAYE_CFG/c3m1.cfg

# 单次连接批量拉取目录或编号区间（支持 -r 递归、--range、--match、--skip-existing）
python3 scripts/c3m1_swd.py pull /CAYE_CAM/20261129 ./photos --range 1268-1272
python3 scripts/c3m1_swd.py pull -r /CAYE_CAM ./photos --skip-existing

# 向相机 SD 卡上传文件，或一键推送 .c3fw 固件包供菜单 FIRMWARE UPDATE 免读卡器升级
python3 scripts/c3m1_swd.py put ./local_file.bin /CAYE_FW/local_file.bin
python3 scripts/c3m1_swd.py push-fw build/c3m1_app.c3fw

# Bootloader 救砖模式（开机按住 4X 或 App CRC 异常时自动开启 RTT）：
# 一键推送 .c3fw 并立即刷写、触发 SD 刷写，或远程启动现有有效 App
python3 scripts/c3m1_swd.py push-fw build/c3m1_app.c3fw --flash
python3 scripts/c3m1_swd.py flash
python3 scripts/c3m1_swd.py boot

# 实时订阅 1 Hz 取景遥测日志（Ctrl-C 停止并自动关闭输出）
python3 scripts/c3m1_swd.py log

# 进入交互式命令行（ping / status / time / ls / get / put / flash / boot / help）
python3 scripts/c3m1_swd.py shell
```

---

## 6. 串口调试日志（仅限自行飞线，默认关闭）
- **注意**：C3M1 原厂主板未引出 `USART1`（`PA9/PA10` 悬空），日常调试与实时遥测请直接使用第 5 节的 **ST-Link SWD RTT** 或 **`CAMERA SETTINGS > DEBUG INFO`**。
- 生产构建默认 `DEBUG_LOG=0`（编译宏 `C3M1_DEBUG_LOG=0`），完全裁剪 `USART1` 初始化与 `printf`（节省 Flash 与运行期阻塞耗时）。
- 仅在自行飞线引出 `PA9=TX`、`PA10=RX`（`115200 8N1`）时，才使用 `make clean && make DEBUG_LOG=1 -j` 开启串口日志。
