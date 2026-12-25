# C3M1 (C3MarkI) Camera Firmware

> **语言**：[English](./README.md) | **中文**

[![Release](https://img.shields.io/github/v/release/weilinfox/c3m1-firmware?include_prereleases&label=release&color=blue)](https://github.com/weilinfox/c3m1-firmware/releases)
[![Build](https://img.shields.io/github/actions/workflow/status/weilinfox/c3m1-firmware/ci.yml?branch=main&label=build)](https://github.com/weilinfox/c3m1-firmware/actions/workflows/ci.yml)
[![Last Commit](https://img.shields.io/github/last-commit/weilinfox/c3m1-firmware?label=last%20commit)](https://github.com/weilinfox/c3m1-firmware/commits/main)
![MCU](https://img.shields.io/badge/MCU-STM32F103ZET6-03234B?logo=stmicroelectronics&logoColor=white)
![Sensor](https://img.shields.io/badge/Sensor-OV7725%20RAW-555555)
[![License: PolyForm NC 1.0.0 OR MulanPubL 2.0](https://img.shields.io/badge/License-PolyForm%20NC%201.0.0%20%7C%20MulanPubL%202.0-lightgrey.svg)](./LICENSE)
[![FOSSA Status](https://app.fossa.com/api/projects/git%2Bgithub.com%2Fweilinfox%2Fc3m1-firmware.svg?type=shield)](https://app.fossa.com/projects/git%2Bgithub.com%2Fweilinfox%2Fc3m1-firmware?ref=badge_shield)

适配 **C3M1 / C3MarkI 量产硬件** 的开源 STM32F103ZET6 RAW 数码相机固件。

> - **在线网页光传刷机 / 滤镜库 / 光学对时**：**[weilinfox.github.io/c3m1-firmware](https://weilinfox.github.io/c3m1-firmware/)**（CI 自动构建并部署至独立 `gh-pages` 分支，浏览器内直接选择历史 `.c3fw` 发布版、`main` 最新开发版或 `.c3f` 滤镜一键光传，机内已内置的 LUT 同步标注对应版本与内置模式；亦可离线打开 [`tools/c3m1_optical_tx.html`](./tools/c3m1_optical_tx.html)）
> - 编译、烧录与屏幕微调指南见 **[BUILD.md](./BUILD_cn.md)**
> - 架构设计、硬件排坑与 OV7725 实测见 **[docs/architecture.md](./docs/architecture_cn.md)** 与 **[docs/ov7725_experiments.md](./docs/ov7725_experiments_cn.md)**
> - 版本变更记录见 **[CHANGELOG.md](./CHANGELOG_cn.md)**；原厂二进制固件定向补丁见 **[c3m1-factory-patch/](./c3m1-factory-patch/README_cn.md)**

---

## 核心特性

- **常驻 RAW 微单化取景、极限低延迟与零快门时滞**：
  - OV7725 开机初始化一次后全程常驻 `644×480` `GRBG` 片内 10-bit Gamma 压扩 RAW（`COM7=0x01`、`DSP_Ctrl1=0x87`、`DSP_Ctrl4=0x02`、`COM13=0xE6` 硬件 ABLC 防热机高 ISO 温漂、`COM3=0xD0` 硬件正向、`COM4=0x81` 6× PLL / 18 MHz PCLK / 45 fps / `20.9 ms` 卷帘扫描、`COM2=0x01` 柔和驱动防排线振铃），彻底消除取景↔拍照模式切换与软复位等待。
  - 取景器采用 `768 B` 单基址零溢出 SRAM 查表（`s_lut_rgb6[3][256]`，融合 12-bit 反 Gamma + 动态黑电平 + Gray-World AWB + IEC sRGB OETF + Cortex-M3 单周期 `USAT` 1.75× 色度增强）、**AL422B 严格先锁帧后读取（`g_vsync_state == 2`, `WEN = 0`）** 与 `DMA1` 双缓冲异步刷屏：在 OV7725 18 MHz PCLK 写入 AL422B 期间保持 `RCLK` 与 FSMC 总线静默，彻底杜绝并发边写边读引发的偶发 DRAM 错色/局部偏蓝；读屏阶段通过行对预取重叠最大化压榨取景帧率。
  - **快门 `1/8000 ~ 1/50` 与 `AUTO`（常规快门）**：`KEYSHOT` 采用**按下前沿瞬时触发（`~0.01 ms`，消抖移至释放侧 `30 ms`）**，并在取景刷屏循环内每 `2–3 ms` 截断重绘、立即武装下一 VSYNC 锁帧（端到端快门延迟 **`10 ~ 33 ms`**）；锁帧后在写 SD 卡前先将同一锁存帧刷新至屏幕（`~20 ms`），保证**定格预览与落盘成片严格为同一帧（`0 ms` 差）**。
  - **慢门 `1/25s ~ 2s`**：取景保持传感器 45 fps（由硬件 `GAIN` + 数字 LUT 补偿预览亮度，**全慢门档位维持常规取景帧率不卡顿**）；按下快门时在 VSYNC 边界原子切入真实低 ISO 慢门曝光（`CLKRC=0x01`），单帧锁存后先刷定格帧再写卡并自动切回高速预览。

### 监看延迟、快门延迟与推荐拍摄流程（45 fps 传感器基准）

> **推荐工作流：使用 `4X` 精准对焦，切回 `1X`（`IN-CAM DISTORT = OFF`）监看构图并拍摄。**  
> `4X` 具备原生 `1:1` 中心像素与细粒度峰值，最适合手动合焦；合焦后短按 `4X` 零丢帧瞬切回 `1X`，可获得全机**最低的监看刷新延迟、最高取景帧率**与完整 4:3 视野。

| 模式 / 场景 | 帧率 / 刷新周期 | 监看延迟（画面中心曝光→刷至 LCD，不含面板 ~8 ms 扫描） | 快门延迟（按下→成片中心曝光，常规 `1/8000..1/50` & `AUTO`） | 适用定位 |
| :--- | :---: | :---: | :---: | :--- |
| **`1X` 全视野（`IN-CAM DISTORT = OFF`）** | **`9–11 fps`**（实测，`88.9–111 ms`） | `~42 ~ 135 ms`（均值 `~88 ms`） | **`10 ~ 33 ms`**（均值 **`~21 ms`**） | **推荐日常监看、构图与抓拍**（延迟最低、视野完整；开启 U1 抗锯齿与 64 级融合暗角 `+1.15` 仍稳跑 `9–10 fps`） |
| **`1X` 全视野（`IN-CAM DISTORT = ON`）** | **`9–10 fps`**（实测含 U1 抗锯齿与暗角，`100–111 ms`） | `~45 ~ 145 ms`（均值 `~95 ms`） | `10 ~ 33 ms`（均值 `~21 ms`） | 仅需实时畸变参考时开启；日常建议关闭，改由 DNG `OpcodeList3` 无损后处理 |
| **`4X` 中心 `1:1` 放大** | **`8 fps`**（实测，`111–133 ms`） | `~55 ~ 170 ms`（均值 `~110 ms`） | `10 ~ 33 ms`（均值 `~21 ms`） | **推荐手动精准对焦**（1:1 原始像素无抽行；对完焦切回 `1X` 拍摄） |
| **慢门 `1/25 ~ 2s`（含 `AUTO` 暗场慢门）** | 取景同上（传感器恒定 45 fps） | 同当前 `1X / 4X` | `22 ~ 44 ms` 模式切入 + `1× 快门时间` | 夜景 / 三脚架长曝（自动居中提示 `EXPOSING...`） |

> 1. 实机对比验证表明，AL422B 在 OV7725 18 MHz 写帧期间并发执行 `RCLK` 读与 FSMC DMA 刷屏（边写边读）虽可多省 1 个 VSYNC 周期，但会偶发单帧局部/中下部/整屏蓝色错色；故现行固件坚持严格先锁帧后读取（`g_vsync_state == 2`），确保 100% 零错色，详见 [docs/architecture.md §1.2](./docs/architecture_cn.md#12-常驻-raw--al422b-先锁帧后读与-dma1-流水线设计)。  
> 2. 无论 `1X` 或 `4X`，按下快门后写卡期间定格在屏幕上的画面与写入 SD 卡的 DNG/JPEG 均源自同一帧已锁死的 AL422B FIFO 数据，高速运动物体亦保证**所见即所拍（`0 ms` 差）**。
- **高可靠 360 KB 含嵌入预览图 DNG 1.4、直出 VGA JPEG、黑白胶片模式与高感降噪**：
  - 严格先锁死 AL422B `FIFO_WEN = 0` 再执行文件 I/O 与 Flash 写入，彻底根除慢卡环形回绕断层撕裂。
  - **DNG 嵌入预览图（`IFD0` + `SubIFD`）**：相比原厂将线性 8-bit 零填充进 16-bit 容器的 `618 KB` 文件，本固件采用 **片内 10-bit Gamma 压扩 + 硬件 ABLC（`COM13=0xE6`）+ 紧凑 8-bit 封装 + DNG 12-bit 精度 `LinearizationTable`（Tag `0xC618`, `0..4064`）与分通道动态 `GRBG BlackLevel`**，并内嵌标准 **`160×120` 4×4 线性光盒式抗锯齿预览图（`IFD0`）**，单张约 **360 KB**（仍显著小于原厂 618 KB），实测暗部灰阶精细度达原厂 **2.62×**，系统文件管理器/手机相册原生可见缩略图，Adobe Camera Raw / Lightroom 自动线性还原。
  - **机内流式 VGA JPEG（`Super Fine`）直出与同帧双出**：内置纯整数 Malvar-He-Cutler 5×5 / Hamilton-Adams 绿通道引导畸变解马赛克 + 校准 sRGB 色彩矩阵 + ISO 自适应三级高感降噪（`HIGH ISO NR`，`ISO ≤ 200` 零改动旁路）+ 带噪点死区采集锐化（USM）+ 融合 IJG 整数 DCT 软编 Baseline JPEG（**`640×480` YCbCr 4:2:2 Q=96 Super Fine**，彩色约 110~180 KB / 黑白单通道约 110~140 KB），支持在菜单 `FILE FORMAT` 切换 **`DNG`（默认）/ `DNG+JPG` / `JPG`**；`DNG+JPG` 复用 AL422B `/RRST` 读指针复位，从同一锁存帧按当前日期输出至 `/CAYE_CAM/YYYYMMDD/CDIxxxxx.dng` 与 `/CAYE_CAM/YYYYMMDD/CDIxxxxx.jpg`（实机全程约 5~6 s）。
  - **全链路滤镜、自定义 `.c3f` 与 DNG 1.4 无损内嵌滤镜（`COLOR / CANDY / CANDY 2 / CLEAR / B&W / B&W HC / B&W RED` + SD `.c3f`）**：内置黑白与外置专用黑白 `.c3f`（`grid=1`，如 `ink_bw.c3f`、`silver.c3f`）跳过彩色 CCM（避免负权重噪声放大），以线性光正权重混色 + 1D 影调曲线驱动并直出标准单通道灰度 Baseline JPEG（`SOF0 Nf=1`）；内置 `CANDY` / `CANDY 2` / `CLEAR` 与外置彩色 3D `.c3f`（`grid=9`）采用纯整数 9×9×9 四面体插值并支持 `LUT STRENGTH`（`100/75/50/25%`）。所有滤镜模式（含单帧与 HDR）下 DNG 仍保持 100% 无损彩色 Bayer RAW，并在文件尾无损追加标准 DNG 1.4 色彩配置标签（`ProfileName`、`ProfileToneCurve`、`ProfileLookTable`、`ProfileLookTableEncoding=sRGB`，导入 Lightroom / ACR / Darktable 自动带出对应滤镜且随时可一键还原）与自包含 `DNGPrivateData (0xC634)` 载荷，使机内 `4X` 放大回看即使删改 SD 卡 `/LUTS/*.c3f` 也能精准还原原片滤镜（普通 `COLOR` DNG 保持 0 字节增量）。
  - **统一抗锯齿（`ANTI-ALIASING`）与高 ISO 降噪（`HIGH ISO NR`）**：1X 实时取景支持 U1 行间 50/50 SWAR 混色抗锯齿（开启畸变与 `+1.15` 64 级融合暗角均稳跑 `9–10 fps`）；`HIGH ISO NR` 同时覆盖直出 JPEG 与 DNG `1X / 4X` 机内回看（按单文件 EXIF `ISO` 自动触发，不修改磁盘 DNG 原片）。
  - **内部 Flash 快门计数磨损均衡（`COUNTER FORMAT`）**：`0x08070000` 快门页支持原厂单槽（`STOCK`）与 1,022 槽顺序追加磨损均衡（`WEAR-LVL`，寿命 > 1,000 万次）自动识别与菜单热切换，并移除原厂 `2 KB` 静态备份缓冲回收 `.bss`。
- **原生 SDXC / exFAT 存储支持（最高 2 TB）**：
  - 基于 **FatFs R0.15a**（开启 `FF_FS_EXFAT` + `FF_USE_LFN` + `FF_USE_MKFS`），兼容 FAT16 / FAT32 / exFAT，并修复 STM32F1 HAL SD 驱动（去除 3.3V 主控不适用的 `S18R`、防护 2 TB 边界 32-bit 溢出），支持 64 GB ~ 2 TB 出厂 exFAT SDXC 卡即插即用与 SDXC/SDHC 混插热插拔（已实机验证三星 EVO Plus 256 GB、雷克沙 1800x 128 GB UHS-II）。

---

## 操控说明

### 顶板物理控件
- **快门波轮 `TSR1/2/4/8 (PF6~PF9)`（16 档 BCD）**：
  - `0..8`：机顶刻度 `1/8000, 1/4000, 1/2000, 1/1000, 1/500, 1/300, 1/150, 1/100, 1/50`
  - `9..14`：扩展慢门 `1/25, 1/8, 1/4, 1/2, 1s, 2s`
  - `15`：`AUTO` 自动测光档（默认 `A` 档下生效，4 段可配置微单 P 曲线软件闭环 AE，底栏实时显示 `SA:1/xxx` 与 `IA:xxx`）。随 **`EXPOSURE MODE`** 自适应：**`P`** 档拧波轮直接按 `±1/3 EV` 调节曝光补偿；**`A`** 档自由切换 `0..15`（支持 `MARKED` / `RELATIVE`）；**`S`/`M`** 档控制手动快门 `0..14`（`MARKED` 拨到丝印 `AUTO` 时保持上一手动快门）
- **`KEYISO / ASA (PF1)`**：
  - **短按**（松手触发）：**`A`** 档循环切换 `AUTO / 100 / 200 / 400 / 800 / 1600`，**`M`** 档循环切换手动 `100 / 200 / 400 / 800 / 1600`（各自独立防抖落盘），**`P`/`S`** 档弹出 `"P: AUTO ISO"` / `"S: AUTO ISO"` 提示；**休眠态短按立即唤醒**（自动吞掉唤醒按键，不误切 ISO）。
  - **长按 ≥ 600 ms**：**手动进入休眠并保存当前时间与配置至 SD 卡**（熄屏、`LED1` 进入呼吸灯；此时可直接拨断物理电源开关 `SW4` 安全关机以保留准确关机时间，随时短按 `ASA` 唤醒继续拍摄，或短按 **`SHOT` / `4X` / 过片扳手** 在屏幕右下角亮屏 `3 s` 速览当前最轻载电压与百分比 `x.xxV xxx%`）。
- **`KEY4X (PF3)`**：
  - **短按**（松手触发）：瞬时切换 `1X` 全视野 / `4X` 中心 `1:1` 放大对焦。
  - **长按 ≥ 600 ms**：进入纯英文菜单系统（插卡未格式化/损坏时仍可进入执行 `FORMAT SD` 救卡；无卡时可查看 `CAMERA INFO`、切换 `COUNTER FORMAT` 与临时调参）。
- **`FILMKEY (PF10)`**（过片扳手）：
  - **短拨**（松手触发）：过片上弦（未上弦时居中显示 `WIND FILM LEVER` 并静默忽略快门；可在菜单 `FILM LEVER` 中实时关闭）。
  - **长按 ≥ 600 ms**：进入**照片回看（Playback）**，默认从最新一张开始。
- **`KEYSHOT (PF2)`**：快门拍照（慢门档居中显示 `EXPOSING...`）。在 `HDR MODE`（`12B 2F / 14B 3F / 16B 4F`）与 `JSR BURST`（`7F / 14F / 30F`）模式下，按下快门后进入 3 秒脚架自拍倒计时（屏幕逐秒显示 `HDR/JSR DELAY 3s` → `2s` → `1s`，底栏显示 `DLY`，LED1 按慢闪→最后 1 秒快闪提示；期间按 `ASA` / `4X` 或拨动过片扳手可随时取消且不消耗快门计数）。`JSR BURST` 拍完亮帧后会自动弹窗提示完全遮挡镜头，再按快门拍摄同参数匹配黑场（按 `ASA` 可跳过）。

### 照片回看（Playback）
- **支持格式、高感降噪、黑白还原与 18-bit 显示**：自动扫描 `/CAYE_CAM/YYYYMMDD/` 日期子目录及 JSR 连拍子目录（`CDIxxxxx_7 / _14 / _30/`），并向下兼容旧版 `/CAYE_CAM/` 根目录照片（最多索引最新 800 条），同目录同编号 `DNG+JPG` 自动合并为单条；**每个 JSR 连拍目录折叠为 1 条回看记录**，选取首张亮帧（`CDIxxxxx.dng` 或 `CDIxxxxx_hdr.dng`）进行 1X / CLIP / INFO / 1:1 放大回看，底栏与 `INFO` 页以品红色明确标注拍摄类型（如 `JSR 14F`、`J14 H16` / `JSR 14F H16`），`INFO` 页额外统计目录内实际亮帧数、是否含黑场及总占用空间，删图时弹出 `DELETE JSR SET?` 整组删除整个连拍目录。优先全屏 `320×240` 4:3（无黑边、与取景一致的 50% 半透明无顶线底栏内联叠加于 1X `CLEAN`/`CLIP` 与 4X `ZOOM` 底部）极速显示 DNG 嵌入 `160×120` 预览图，兼容历史无预览 DNG、单通道灰度 Baseline JPEG（`JPEG GRAY`）与 4:2:2 / 4:2:0 VGA JPEG（`JPEG 4:2:2` / `JPEG 4:2:0`，均走 2:1 快速条带 DMA）；DNG 1X 与 1:1 放大均切换 ST7789V3 **RGB666（18-bit）+ 2×2 有序抖动** 显著消除 2 寸屏渐变色带，并按单文件 EXIF `ISO` 与内嵌配置自动应用 **`HIGH ISO NR` 机内降噪**、**`OpcodeList3` 镜头畸变/暗角矫正** 与 **内嵌滤镜还原（`B&W` / `CANDY` / 外置黑白与彩色 3D `.c3f`，经 `DNGPrivateData 0xC634` 自包含读取并向下兼容旧版 `0x010E`）**（不修改磁盘 DNG 文件）。
- **1X 全图浏览**：
  - **快门波轮**：前/后翻看照片（支持首尾循环）。
  - **`快门` 短按**：三态循环切换显示模式（翻页与退出 4X 后均保持当前模式）：
    1. **纯净 1X 全图**（默认进入无叠加）；
    2. **1X 溢出标注（`CLIP`）**：画面叠加红斜纹（过曝高光）与蓝斜纹（死黑欠曝），底栏亮橙色 `CLIP`；
    3. **索尼风格详细信息（`INFO`）**：左上角显示 `160×120` 缩略图（同步叠加红蓝 `CLIP` 斜纹），右侧叠排显示 **`Y / R / G / B` 四通道 64 档直方图**（带四等分刻度与边缘溢出提示），下方展示目录文件名、格式、**曝光参数（快门时间 / ISO / 曝光补偿 EV / 光圈 F 值 / 白平衡色温）**、拍摄时间、**镜头焦距（原始标称 + `9×` 等效焦距 `EQ`）**、分辨率/位深、文件大小以及实时高光/暗部溢出占比与平均亮度，底栏亮青色 `INFO`。
  - **`4X`**：进入 `1:1` 像素放大检查模式（DNG 直接流式解全尺寸 Bayer RAW，JPG 流式解码 ROI 区域，右上角带迷你视口框）。
  - **过片扳手短拨**：打开删图确认窗，默认选中 `NO`。波轮切换 `NO/YES`，快门确认，`ASA` 或再次拨动扳手取消并返回当前照片。确认删除后同时删除同名 `.DNG` 与 `.JPG`，`<3.25V` 低电保护禁删。
  - **`ASA`**：退出回看返回取景。
- **放大（Zoom 1:1）模式**：
  - **快门波轮**：上下平移；**`ASA`**：向左平移；**`快门`**：向右平移；再按 **`4X`**：退回 1X 回看；**短拨过片扳手**：打开当前照片的删除确认窗。取消后回到原放大位置，删除成功后以全图显示剩余照片。

### 软件时间系统（无硬件 RTC 方案）
机身无外部 32.768 kHz RTC 晶振与备用电池，本固件内置 2000–2099 闰年软件时钟，配合 SD 卡持久化让开机工作期间的照片与文件系统都能记录真实时间：
- **开屏构建时间**：开屏动画版本号后直接显示本次固件构建时间（`vX.Y.Z (<hash>) YYYY-MM-DD HH:MM:SS`）。
- **开机两页式设时（`BOOT DATE/TIME`）**：
  - 菜单 `BOOT DATE/TIME` 默认 `ON`：每次开机在动画结束后依次进入 **`SET DATE (1/2)`**（4 位年-月-日，自动适配闰年与大小月）→ **`SET TIME (2/2)`**（时:分:秒）；**波轮**调数、**快门**确认并跳下一项（连按快门即可直接沿用当前值）、**`4X`** 返回上一项。
  - **初值来源**：首次使用或未插 SD 卡时以**固件构建时间**为初值；之后自动读取 SD 卡 `c3m1.cfg` 中上次保存的时间为初值。
  - 若在菜单将 `BOOT DATE/TIME` 设为 `OFF`，开机将跳过设时界面，直接以**固件构建时间**为起点走时。
- **走时、照片写入与关机前存时**：
  - 正常取景时按系统滴答精准走时；进入两阶段休眠（前 5 分钟 `1 MHz` 呼吸灯浅休眠 → 满 5 分钟无缝降入 `500 kHz / 20 Hz (0 ppm)` 深度休眠，休眠期彻底关断 SD 并在唤醒时自动重挂）与 `<3.20V`（或深休眠轻载 `<3.30V`）亏电休眠（`500 kHz / 20 Hz`）后均继续每秒走时不丢时，亏电休眠外接充电回升至 `≥ 25%` 即无缝交接回阶段 2 深度休眠。
  - 拍摄产生的 **DNG**（`IFD0 DateTime` + `ExifIFD` 曝光时间 / 光圈 `FNumber` / `ISO` / `EV` 补偿 / 焦距 `FocalLength` & `35mm` 等效焦距 / `DateTimeOriginal`）、直出 **JPEG**（EXIF `APP1` 同套完整曝光、镜头与时间字段）以及 **SD 卡文件系统修改时间** 均实时写入当前时钟与拍摄参数。
  - **开机设时确认、每次拍照后、进入休眠前、休眠唤醒后及所有配置保存**都会自动刷新 SD 卡保存的时间；因物理开关 `SW4` 直断电池无法在断电瞬间写卡，日常关机建议先**长按 `ASA` ≥ 600 ms 进入休眠**落盘当前精确时间，再拨断物理开关 `SW4`。

### 状态栏与指示灯
- **满屏 4:3 取景、左上角透明 HUD 与底部 20px 半透明 HUD**：实时取景覆盖完整 `320×240`（`640×480` 无裁切 4:3 全视野，无左右黑边）。左上角无暗底阴影内联叠加**曝光模式角标**（`P` 绿 / `A` 青 / `S` 黄 / `M` 橙）、**卡剩余可拍张数**（按当前存储格式 / 拍照模式 / HDR / JSR 连拍自动折算，超 `99999` 显示 `>99999`，`<50` 黄字、`0` 或无卡 `----` 红字）、**拍摄模式标识**（`DNG` 青 / `D+J` 黄 / `JPG` 绿 / 连拍 `B:DNG`·`B:D+J`·`B:JPG` / 包围曝光 `AEB`·`AEB+J`·`AEBJ` 橙 / `H12`·`H14`·`H16` 青 / `JSR7`·`JSR14`·`JSR30` 或组合 `H16x14` 青）以及黑白模式下的 **`BW` / `BW+` / `BWR`** 灰白角标；底部 `y = 220..239` 以 50% 半透明暗底（无顶部分割横线）内联叠加状态栏（零闪烁，3×3 构图竖线自然延伸至屏幕底端并被底栏半透明遮盖），依次显示快门（`S:/SA:`，`A/S/M` 开启 `SHUTTER DIAL = RELATIVE` 时亮青色）、ISO（`I:/IA:`）、**实时测光 EV 偏差**（`+0.0EV` ~ `-5.0EV / +3.0EV`，相对 18% 线性灰，手动与自动档均生效；`±0.3EV` 内白字、`±1.3EV` 内黄字、超限红字、补偿生效青字）、**实时白平衡色温**（自动 `A5500K` 白字 / 锁定预设 `3200K`/`5500K`/`6500K` 黄字）、`4X` 放大标记、状态（`RDY`/`WIND`/`EXP`/`SAVE`/`B001`/`AEB`/`NOSD`）与内部 `VREFINT` 自校准电池电量（菜单可选 `3.xxV` 电压或 `xx%` 百分比，`<3.52V` 黄、`<3.45V` 红、`<3.25V` 低电写卡保护、`<3.20V` 强制低电休眠）。快门计数（`#00001`）移至 `DEBUG INFO` 叠加层与 `CAMERA INFO` 查看（存内部 Flash `0x08070000` 只增不减，支持原厂单槽与 1,022 槽磨损均衡自动识别与菜单切换，固件不提供清零功能）。
- **`LED1 (PD9)`**：开漏输出适配 `VCC5.0` 供电 — **取景全灭 / 曝光与锁帧常亮 / 写卡 80 ms 闪烁 / 写卡异常快闪 3 次 / 浅休眠（前 5 分钟）100 Hz 平滑呼吸灯 / 深度休眠（5 分钟后）每 4 s 单闪 50 ms / 亏电强制休眠每 3 s 双闪提示（表明 `SW4` 尚未断开，按任意顶键可复显提示）**。
- **电池电量监测与四档低电保护**：
  - **带载与休眠双放电百分比曲线**：开机取景带载电流约 `~350–420 mA`，扣除刚拔电表面虚电（绿灯停充 `4.05/4.09V`）后以 `4.00V` 标定为 `100%`、以禁写 SD 临界 `3.25V` 标定为 `0%`（工作曲线 `3.25 / 3.38 / 3.49 / 3.55 / 3.59 / 3.63 / 3.68 / 3.74 / 3.82 / 3.91 / 4.00 V` 对应 `0%–100%`）；休眠最轻载（`~70 mA`）经全段 24 组稳定工作→休眠实测呈现典型锂电 U 型内阻（两端 `≤ 3.45V` / `≥ 3.91V` 压差 `+50 mV`，中段 `3.50–3.84V` 稳定 `+30 mV`），`adc_mv_to_percent_light()` 采用分段标定表（`3.30 / 3.43 / 3.53 / 3.58 / 3.62 / 3.66 / 3.71 / 3.77 / 3.85 / 3.96 / 4.05 V`），全段工作/休眠百分比误差 `≤ ±1%`。
  - **四档保护阈值**（仅在真实电池 `≥ 2.00V` 时生效，纯 ST-Link 供电不误触发）：`<3.52V` 底栏黄警（`~25%`）→ `<3.45V` 底栏红警（`~16%`）→ **`<3.25V` 锁死全部 SD 卡写入**（禁止拍照存卡、删片、格式化与写配置，菜单底栏明确显示红色 **`LOW BAT`** 而非 `CARD ERR`）→ **`<3.20V` 强制低电休眠**（开机拦截、取景连续 2 次 2 s 采样触发、休眠唤醒复检三入口及深休眠轻载 `<3.30V` 静默切入全覆盖：非静默入口首次显示 15 s `LOW BATTERY! / SLEEPING (NOT OFF) / SWITCH OFF TO CHARGE`，息屏后关断 SD 并进入 `500 kHz (HSI/16) + 20 Hz (0 ppm)` 超低功耗休眠，继续保持软件时钟走时并以 `LED1` 每 3 s 短双闪提示电源开关仍未断开，按任意顶键可复显 5 s 提示；每 3 s 仅以 `~1.1 ms` 8 MHz HSI 零 PLL 采样巡检轻载电量，一旦外接充电回升至 **`≥ 25%`** 连续两次确认即自动无闪烁切换回阶段 2 深度休眠并恢复 `ASA` 唤醒）。

---

## 菜单系统与配置（Menu & `CAYE_CFG`）

### 进入与交互
- **进入条件**：在取景界面**长按 `KEY4X (4X)` ≥ 600 ms** 即可进入 **Leica M11 风格两级四语菜单**（支持 **`ENGLISH`** / **`简体中文`** / **`繁體中文`（香港繁體 `zh-HK`）** / **`日本語`**，可在 `CAMERA SETTINGS > LANGUAGE` 实时切换，内置 2-bit 抗锯齿 Noto Sans CJK SC/HK/JP 地区字形；一级 `15` 行：`EXPOSURE MODE (P/A/S/M)` + 7 项日常高频拍摄直控，其后汇集 `HDR SETTINGS` / `COLOR MODE` / `ISO SETTINGS` / `LENS PROFILES` / `CAPTURE ASSISTANTS` / `CUSTOMIZE CONTROL` / `CAMERA SETTINGS` 共 7 个子菜单；SD 正常挂载时显示 `READY`，卡未格式化/损坏时显示 `CARD ERR` 并支持进 `CAMERA SETTINGS > FORMAT SD` 救卡，无卡时显示 `NO SD` 仍可查看 `CAMERA INFO`、切换 `COUNTER FORMAT` 与 `UNSAVED` 临时调参；中途热拔卡立即安全退出并卸载文件系统）。
- **操作映射**：
  - **旋转快门波轮**：上下选择菜单项（支持跨 `15↔0` 循环与滚动条翻页），在确认弹窗中切换 `NO / YES`；在光圈、畸变、暗角、光心等大跨度滑条中快速同向连续拧动自动触发 **5× 加速**（慢拧保留单格精度）。
  - **按 `KEYSHOT`（快门）**：循环切换当前设置项（即时保存至 SD 卡，弹窗未改动值确认时免写卡）、进入子菜单（`>`）或确认执行子操作。
  - **短按 `KEYISO (ASA)`**：在二级子菜单中返回一级主菜单（保留原光标行），在一级主菜单中退出菜单回取景；**长按 `KEYISO (ASA)` ≥ 600 ms**：从任意层级直接一步退回实时取景（退出前等待按键松开防误拍，并按当前 `SHUTTER DIAL` 模式同步或重锚物理快门波轮）。
- **版本与哈希底栏**：菜单最底部常驻显示当前固件版本号与 Git 短哈希（工作区未提交修改时自动带 `-dirty`，例如 `v0.2.8 (c3194a6)`）以及配置状态（`READY` / `SAVED` / `SESSION` / `UNSAVED` / `CARD ERR` / `NO SD` / `LOW BAT`）。

### 两级菜单结构与条目一览（Leica M11 体系）
- **一级主菜单（15 行）**：
  - **日常拍摄直控**：`EXPOSURE MODE`（`P/A/S/M`）· `DRIVE MODE` · `HDR SETTINGS >` · `FILE FORMAT` · `COLOR MODE >` · `WHITE BALANCE` · `EXPOSURE COMP` · `METERING MODE`
  - **子菜单与系统**：`ISO SETTINGS >` · `ANTI-ALIASING` · `LENS PROFILES >` · `CAPTURE ASSISTANTS >` · `CUSTOMIZE CONTROL >` · `CAMERA SETTINGS >` · `EXIT MENU`

| 菜单路径 / 条目 | 可选值 / 操作 | 说明 |
| :--- | :--- | :--- |
| **`EXPOSURE MODE`** | `P` / `A` / `S` / `M`（默认 **`A`**，**持久化**） | 曝光模式（持久化写入 `c3m1.cfg` schema v22+，取景左上角常驻彩色 `P/A/S/M` 角标，并向 DNG 与 JPEG 写入标准 EXIF `ExposureProgram 0x8822`）：**`A`**（默认，原生机身自由模式——C3M1 无机内电动光圈）完全保留原机顶板手感，快门波轮可在 `1/8000..2s` 与 `AUTO`（`0..15`）间自由切换、`ASA` 可自由切换 `AUTO / 100..1600`；**`P`**（程序自动）锁定自动快门（4 段抗频闪 P 曲线）与自动 ISO（`100..MAX AUTO ISO`），顶板波轮直接按 `±1/3 EV` 调节曝光补偿；**`S`**（快门优先）锁定手动快门（`1/8000..2s`，遵循 `SHUTTER DIAL`）+ 自动 ISO；**`M`**（全手动）锁定手动快门（`1/8000..2s`）+ 手动 ISO（`100..1600`），底栏实时测光提示 `±EV` |
| **`DRIVE MODE`** | `SINGLE` / `BURST` / `AEB 3F`（默认 `SINGLE`，**不写配置**） | 拍照驱动模式（仅运行态生效、关机自动复位 `SINGLE`，与 `HDR` 下模式自动互斥）：`SINGLE` 单张拍摄；`BURST` 按住快门持续连拍直至松手（实时刷新每张锁存预览并显示 `B001..`，遵循当前 `FILE FORMAT`，连拍结束后一次性提交快门计数）；`AEB 3F` 无倒计时自动包围曝光 3 张（`0EV / -2EV / +2EV`，锁当前 ISO 与白平衡，保存 `CDIxxxxx_0/_1/_2.{dng,jpg}`，不做 HDR 合成且不受 `DELETE HDR SOURCE` 影响） |
| **`HDR SETTINGS > HDR MODE`** | `OFF` / `12B 2F` / `14B 3F` / `16B 4F`（默认 `OFF`，**不写配置**） | 脚架机内多帧流式 HDR 合成（一级 `HDR SETTINGS` 行实时显示当前组合状态 `OFF >` / `16B 4F >` / `JSR14 >` / `H16x14 >`；仅运行态生效、关机自动复位 `OFF`）：全程**锁定当前 ISO、仅调节快门时间**（即使 `ISO 3200` 也可靠延长快门完成包围），拍摄 `2` 帧（`-1/+1 EV` → 真 **12-bit** DNG）、`3` 帧（`-2/0/+2 EV` → 真 **14-bit** DNG）或 `4` 帧（`-3/-1/+1/+3 EV` → 真 **16-bit** DNG，约 `676 KB`），输出 `CDIxxxxx_0.._3.dng` 与 `CDIxxxxx_hdr.dng`，左上角显示青色 `H12`/`H14`/`H16`。**画质建议**：上脚架时建议手动将 ISO 设为 `100` 或 `200` |
| **`HDR SETTINGS > JSR BURST`** | `OFF` / `7F` / `14F` / `30F`（默认 `OFF`，**不写配置**） | **JSR（Jiangtherapee Super-Resolution）三脚架超分连拍**（仅运行态生效、关机自动复位 `OFF`，可与 `HDR MODE` 正交组合输出 10/12/14/16-bit 序列）：3 秒脚架倒计时后锁定曝光/ISO/白平衡并创建 `/CAYE_CAM/YYYYMMDD/CDIxxxxx_7`（`_14` / `_30`）；拍完亮帧后弹窗 **`JSR DARK FRAME / COVER LENS COMPLETELY`** 提示遮挡镜头拍摄匹配黑场 `CDIyyyyy_dark.dng`（按 `ASA` 可跳过）；左上角显示 `JSR7/14/30` 或 `H16x14`，详见下方 JSR 满阱容量表 |
| **`HDR SETTINGS > HIDE HDR SOURCE`** | `OFF` / `ON`（默认 `OFF`） | 回看跳过 HDR 包围单帧：开启后，若同一组 HDR 存在合成片 `_hdr`，回看自动跳过同组 `_0` / `_1` / `_2` / `_3` 直接浏览 `_hdr` |
| **`HDR SETTINGS > DELETE HDR SOURCE`** | `OFF` / `ON`（默认 `OFF`） | 删除 HDR 包围单帧：开启后，单次 `HDR MODE` 在 `_hdr` 合成完成后自动删除 `_0.._3`；`JSR BURST` + `HDR` 在整组亮帧与黑场**全部拍完并合成完毕后**统一删除所有 `_0.._3`，仅保留 `_hdr` 与 `_dark` |
| **`FILE FORMAT`** | `DNG` / `DNG+JPG` / `JPG`（默认 `DNG`） | 存储格式：单 DNG（含嵌入预览图）、同帧 DNG+JPEG 双出、或单 VGA JPEG 直出 |
| **`COLOR MODE > COLOR STYLE`** | `COLOR` / `CANDY` / `CANDY 2` / `CLEAR` / `B&W` / `B&W HC` / `B&W RED`（默认 `COLOR`） | 内置色彩/胶片风格（一级 `COLOR MODE >` 行实时显示当前风格或已加载的 SD 滤镜名；切换 `糖果色`、`糖果色 2`、`清透` 或任意 `B&W*` 时自动关闭 `SD LUT`）：`COLOR`（彩色）标准彩色；`CANDY`（`糖果色` / `キャンディ`，**对应仓库内 `luts/candy_2.{c3f,cube}`**，新版肤色保护糖果色）、`CANDY 2`（`糖果色 2` / `キャンディ 2`，**对应仓库内 `luts/candy.{c3f,cube}`**，经典原版粉调糖果色）与 `CLEAR`（`清透` / `クリア`，**对应仓库内 `luts/clear_s.{c3f,cube}`**，清透透明感 `Clear-S`）三内置 `9×9×9` 3D LUT（`3 × 2,187 B` Flash `.rodata`、`0 B` `.bss`，无 SD 卡亦可用，实时 `16×32×16` 取景预览配左上角 `CND` / `CND2` / `CLR` 角标，支持 `LUT STRENGTH` 强度调节）；`B&W` 经典中性黑白（跳过彩色 CCM，线性光正权重混色 + 温和胶片 S 曲线）；`B&W HC`（高反差黑白，**对应仓库内 `luts/ink_bw.c3f`**）硬派高反差街拍黑白（`(112R+138G+6B)/256` 压蓝天提暖调权重 + 深黑截断与脆白高光曲线）；`B&W RED` `#25A` 红滤镜黑白（左上角 `BW/BW+/BWR`，直出单通道灰度 `SOF0 Nf=1` JPEG）。以上滤镜均在保持 DNG Bayer RAW 100% 无损的同时自动内嵌标准 DNG 1.4 滤镜元数据（`ProfileLookTable` + `ProfileToneCurve` + `DNGPrivateData`） |
| **`COLOR MODE > SD LUT`** | `OFF` / `/LUTS/*.c3f`（默认 `OFF`，**仅支持从 SD 卡导入**） | SD 卡外置滤镜通用壳（进入子菜单按字母序扫描 `0:/LUTS/*.c3f`，最多 16 个，持久化写入 `c3m1.cfg` schema v24）。统一 `.c3f` 格式同时支持 **`9×9×9` 彩色 3D LUT**（`2,224 B`，`grid=9`，`python3 scripts/cube_to_c3f.py in.cube out.c3f`，随仓附带：已内置为 `CANDY` 的 `luts/candy_2.{c3f,cube}`、已内置为 `CANDY 2` 的 `luts/candy.{c3f,cube}`、已内置为 `CLEAR`（清透）的 `luts/clear_s.{c3f,cube}`，以及基于参数化调色生成的胶片风格仿色外置样片（针对 C3M1 调校的风格化仿色，非实测底片 1:1 复刻）：仿 Kodak Portra 400 风格（`luts/p400.{c3f,cube}` / 过曝空气感版 `luts/p400plus.{c3f,cube}`，见 `scripts/gen_portra400_lut.py`）、仿 Kodak Gold 200 风格（`luts/g200.{c3f,cube}` / 复古怀旧版 `luts/g200v.{c3f,cube}`，见 `scripts/gen_gold200_lut.py`）与仿 CineStill 800T 灯光电影卷风格（`luts/c800.{c3f,cube}`，见 `scripts/gen_c800_lut.py`））与 **专用黑白 1D LUT**（`292 B`，`grid=1`，`python3 scripts/cube_to_c3f.py --mono ...`，附带已内置为 `B&W HC` 高反差黑白的 `luts/ink_bw.c3f` 以及橙镜 `#21` 银盐影调 `luts/silver.c3f`：**跳过彩色 CCM**、支持自定义线性 RGB 滤镜权重 + 256 级精确 1D 影调曲线、直出单通道灰度 JPEG 并烘焙严格中性 RGB565 实时取景）。两者均作用于 **直出 JPEG**、**DNG/HDR 嵌入 `160×120` 缩略图** 与 **DNG 1.4 无损内嵌滤镜**（Lightroom/ACR 与机内 `4X` 回看同步还原，不触碰无损 RAW 像素），取景启用**零掉帧 `16×32×16` 实时监看**（带 `2×2` 有序抖动，与 `IN-CAM DISTORT` / `ANTI-ALIASING` / `4X` 放大及冻结预览完全共存，可在 `拍摄辅助 > LUT 预览` 随时开关），左上角显示 **`LUT`** 角标（实时预览开时为青色，关闭时为白色） |
| **`COLOR MODE > LUT STRENGTH`** | `100%` / `75%` / `50%` / `25%`（默认 `100%`） | 当前内置 `糖果色` / `糖果色 2` / `清透` 或 SD 外置滤镜的叠加混合强度（彩色 3D LUT 向原色混合；专用黑白 LUT 将 RGB 滤镜权重向中性 `(64,174,18)`、1D 影调表向线性恒等混合，同步作用于直出 JPEG、DNG/HDR 缩略图与实时取景监看） |
| **`WHITE BALANCE`** | `AUTO` / `3200K` / `5500K` / `6500K`（默认 `AUTO`） | 白平衡：自动白平衡、灯光卷（`3200K`）、普通胶片（`5500K`）、日光卷（`6500K`），同步作用于取景、DNG `AsShotNeutral` 与直出 JPEG |
| **`EXPOSURE COMP`** | `-2.0EV` ~ `+2.0EV`（`1/3 EV` 步进，默认 `+0.0EV`） | 曝光补偿（±2 档微单标尺弹窗：波轮微调、`4X` 归零、快门保存、`ASA` 取消），实时作用于自动测光（补偿生效且合焦时底栏 EV 亮青字） |
| **`METERING MODE`** | `STD` / `CENTER` / `HIGHLIGHT`（默认 `STD`） | 测光策略：全局 18% 灰（`STD`）、中央 50% 区域 3× 加权（`CENTER`，取景叠加四角测光框与中心十字）、或高光重点向右曝光（`HIGHLIGHT` / ETTR，保高光提暗部信噪比） |
| **`ISO SETTINGS > MAX AUTO ISO`** | `400` / `800` / `1600` / `3200`（默认 `1600`） | `AUTO` 自动 ISO 上限（`3200` 对应 OV7725 硬件最高 `31×` 增益；手动 ISO 保持最高 `1600`） |
| **`ISO SETTINGS > MIN AUTO SHUTTER`** | `1/100` / `1/50` / `1/25` / `1/15` / `1/8`（默认 `1/50`） | `AUTO` 快门最慢下限；慢于 `1/50` 时取景仍保持高速预览，拍照自动走单帧原子慢门 |
| **`ISO SETTINGS > HIGH ISO NR`** | `ON` / `OFF`（默认 **`ON`**） | ISO 自适应高感降噪总开关（不改动磁盘 DNG RAW）：`ISO ≤ 200` 或关闭时 100% 旁路；开启后对**直出 JPEG**（`ISO 250–320` 轻度色度双边、`ISO 400–640` 保留 Malvar 5×5 + 热像素剔除 + 色度/亮度联合双边 + DCT 柔缩、`ISO 800–3200` 渐进增强；黑白模式在 S 曲线前执行柔和亮度 NR）与 **DNG 1X / 4X 机内回看**同步生效 |
| **`ANTI-ALIASING`** | `ON` / `OFF`（默认 **`ON`**） | 统一抗锯齿总开关：开启后在 **1X 实时取景与快门定格预览**启用 U1 行间 50/50 混色（稳跑 `9–10 fps`），在 **DNG 嵌入 `160×120` 缩略图**启用 4×4 线性光盒式下采样，并在 **直出 VGA JPEG** 启用 Malvar-He-Cutler 5×5 梯度修正解马赛克 |
| **`LENS PROFILES > LENS PROFILE`** | `CUSTOM`（默认）/ `C3M1 6mm F1.6` / `C3M1 4mm F2.1` | 镜头预设列表（持久化写入 `c3m1.cfg`）：选择已知镜头预设（`C3M1 6mm F1.6` 等效 54mm，自动填充 `6mm / F1.6 / -0.072 / +1.15`；`C3M1 4mm F2.1` 等效 36mm，自动填充 `4mm / F2.1 / -0.100 / +1.30`；之后均支持单独微调）时自动填充下方 **`FOCAL LENGTH` / `LENS APERTURE` / `DISTORTION COMP` / `VIGNETTE COMP`** 并写入标准 EXIF `LensModel (0xA434)`；选择 **`CUSTOM`** 时保持当前四项配置不变，且 EXIF `LensModel` 留空 |
| **`LENS PROFILES > FOCAL LENGTH`** | `OFF`、`4mm` ~ `500mm`（39 档，默认 **`6mm`**） | 镜头原始标称焦距（标尺弹窗同步显示 `9×` 等效焦距，如 `6mm (EQ 54mm)`，`4X` 复位 `6mm`）：非 `OFF` 时写入标准 EXIF `FocalLength (0x920A)` 与 `FocalLengthIn35mmFilm (0xA405)` |
| **`LENS PROFILES > LENS APERTURE`** | `F0`、`F0.1` ~ `F32.0`（步进 `0.1`，默认 **`F0`**） | 镜头光圈值（标尺弹窗：`0.1` 步进、`4X` 归零 `F0`）：写入标准 EXIF `FNumber (0x829D)`（`F0` 写入 `0/1`）并在回看 `INFO` 页展示 |
| **`LENS PROFILES > DISTORTION COMP`** | `-0.200` ~ `+0.200`（步进 `0.002`，默认 **`0`**） | 镜头几何畸变矫正：非零时在 DNG 1.4 写入标准 `OpcodeList3 (0xC74E)` 单平面 `WarpRectilinear`（$`r_{\text{src}} = r(k_{r0} + k_{r1} r^2)`$，自带无黑边 `maxfov` 缩放；原装镜头甜点约 `-0.072`）；机内实时取景与 JPEG 是否应用畸变由 `IN-CAM DISTORT` 独立控制 |
| **`LENS PROFILES > VIGNETTE COMP`** | `0` ~ `+2.50`（步进 `0.05`，默认 **`0`**） | 镜头径向暗角补偿：以固定基准半径 $`m_0 = 400\text{ px}`$ 定义 $`g(r) = 1 + k_0 r^2`$（与 `OPTICAL CENTER` 彻底解耦；原装 6mm F1.6 甜点 `+1.15`），同步写入 DNG `OpcodeList3` `FixVignetteRadial` 并实时补偿 JPEG、DNG/HDR 缩略图与 1X 取景（64 级融合暗角不掉帧，JSR 黑场自动跳过） |
| **`LENS PROFILES > OPTICAL CENTER`** | `CENTER X / Y` `-120` ~ `+120 px`（步进 `2 px`，默认 **`0,0`**） | 机身光心偏移校准（VGA 像素，`cx = 320 + X`、`cy = 240 + Y`；单弹窗 `240 px` 1:1 双轴标尺支持 `5×` 快拧加速、`4X` 归零、`SHOT` 步进 `CENTER X → CENTER Y → 保存`；切换 `LENS PROFILE` 时保留不覆盖）：补偿 M12 镜座/传感器机械偏心，同步作用于 DNG `OpcodeList3`、直出 JPEG、缩略图、1X 取景与回看 |
| **`LENS PROFILES > IN-CAM DISTORT`** | `OFF` / `ON`（默认 **`OFF`**） | 机内畸变矫正开关：**`OFF`** 仅向 DNG 写入 `OpcodeList3` 元数据（1X 保持最低延迟与最快 JPEG 出图）；**`ON`** 在 **1X 实时取景**、**直出 VGA JPEG** 与 **DNG / HDR 嵌入缩略图**同步应用同源 `maxfov` 畸变矫正（`4X` 放大始终保持 1:1 原生像素） |
| **`CAPTURE ASSISTANTS > FOCUS ASSIST`** | `PEAKING` / `PRISM S` / `PRISM L` / `OFF`（默认 **`PEAKING`**，**持久化**） | 实时取景手动对焦辅助：**`PEAKING`（峰值）**（`1X` 与 `4X` 全屏 2D 峰值对焦）、**`PRISM S`（微棱镜小，`48×47 px`）** / **`PRISM L`（微棱镜大，`78×77 px`）**（`1X` 纯 1:1 胶片单反中心微棱镜对焦屏，精确居中于 `(159.5, 119)` 与 3×3 九宫格四边对称；失焦时边缘微棱面闪烁碎裂，合焦瞬间清澈并伴随微单式外环短暂微亮锁定提示，`4X` 保持纯净 1:1 像素），或 **`OFF`（关闭）**（纯净无辅助取景） |
| **`CAPTURE ASSISTANTS > PEAKING COLOR`** | `RED` / `YELLOW` / `WHITE` / `BLUE`（默认 `RED`） | 当 `FOCUS ASSIST` 为 `PEAKING` 时的索尼微单风格 2D 峰值高亮颜色（随 ISO 自动调整抗噪阈值，`1X` 与 `4X` 均生效） |
| **`CAPTURE ASSISTANTS > HISTOGRAM`** | `ON` / `OFF`（默认 `ON`） | 右下角 64 档实时迷你亮度直方图（`64×24 px`，高光截断 >2% 时右侧亮红线警示） |
| **`CAPTURE ASSISTANTS > GRID LINE`** | `OFF` / `ON`（默认 `OFF`） | `1X` 取景半透明三分构图线（`4X` 放大对焦时自动隐藏） |
| **`CAPTURE ASSISTANTS > LUT PREVIEW`** | `ON` / `OFF`（默认 **`ON`**，**持久化**） | 实时取景 `16×32×16` 3D LUT 监看开关（`ON` 在 1X / 4X / 冻结预览实时监看当前 SD LUT，左上角 `LUT` 角标为青色；`OFF` 仅关闭取景预览、显示原始彩色画面且 `LUT` 角标转为白色，拍照直出 JPEG 与 DNG 缩略图仍正常应用 LUT） |
| **`CUSTOMIZE CONTROL > SHUTTER DIAL`** | `MARKED` / `RELATIVE`（默认 `MARKED`，**持久化**） | `A` / `S` / `M` 模式下快门波轮工作模式（持久化写入 `c3m1.cfg`；`P` 模式下拧波轮直接按 `±1/3 EV` 调节曝光补偿）：**`MARKED`** 遵循顶板丝印（`A` 档全量 `0..15`；`S`/`M` 档 `0..14`，拨到丝印 `AUTO` 时保持上一手动快门不跳出）；**`RELATIVE`** 忽略顶板丝印，按 `±1` 相对命令拨盘循环步进（`A` 档 `0..15`，`S`/`M` 档 `0..14`；底栏 `S:`/`SA:` 亮青色），进出菜单、回看、开机设时与休眠唤醒后保持并记忆上次快门档位 |
| **`CUSTOMIZE CONTROL > FILM LEVER`** | `ON` / `OFF`（默认 `ON`） | 是否要求每次拍照前拨动过片扳手上弦 |
| **`CAMERA SETTINGS > LANGUAGE`** | `ENGLISH` / `简体中文` / `繁體中文` / `日本語`（默认 **`ENGLISH`**，**持久化**） | 四语菜单与开机日期/时间界面切换（涵盖简体中文、香港繁體 `zh-HK` 与日本語，逐条溯源 Leica M11/Q3/SL3、Sony 中/港/日官方手册及 Pentax K-3 术语；采用 App 内嵌 2-bit 抗锯齿 `16×16` / `12×12` Noto Sans CJK SC/HK/JP 分区字库，无需改动 Bootloader；选项值始终使用母语自称便于任意语言下快速切回） |
| **`CAMERA SETTINGS > BATTERY DISPLAY`** | `VOLTAGE` / `PERCENT`（默认 `VOLTAGE`） | 底栏电量显示格式：`3.xxV` 实时带载电压 或 10 段带载锂电百分比 `xx%` |
| **`CAMERA SETTINGS > AUTO SLEEP`** | `5 MIN` / `10 MIN` / `15 MIN` / `20 MIN` / `25 MIN` / `OFF`（默认 `10 MIN`） | 无操作自动息屏低功耗休眠（`LED1` 呼吸灯提示，短按 `ASA` 唤醒；长时不用仍需拨断物理开关 `SW4`） |
| **`CAMERA SETTINGS > BOOT DATE/TIME`** | `ON` / `OFF`（默认 `ON`） | 开机时间设定开关：开启后每次开机分两页设定年月日与时分秒（**在此界面长拉过片拨杆 `≥ 600 ms` 可进入 4 Hz 三帧一致性光学时间同步 `T-SYNC`**，对准 [在线光传网页](https://weilinfox.github.io/c3m1-firmware/) 或离线 [`tools/c3m1_optical_tx.html`](./tools/c3m1_optical_tx.html) 的 `Time Sync` 模式 `< 1 s` 自动校时并直入取景，短按 `ASA` 返回手动设定）；关闭时以固件构建时间为基准运行 |
| **`CAMERA SETTINGS > ANTI-FLICKER`** | `50HZ` / `60HZ` / `OFF`（默认 `50HZ`） | 地区工频抗频闪折点（`50HZ: 1/100↔1/50`，`60HZ: 1/120↔1/60`，`OFF` 无阶梯） |
| **`CAMERA SETTINGS > COUNTER FORMAT`** | `STOCK` / `WEAR-LVL`（自动识别 Flash 格式） | 内部 Flash `0x08070000` 快门计数页存储格式切换（`<3.25V` 保护）：**`STOCK`** 原厂单槽格式（100% 兼容原厂固件）；**`WEAR-LVL`** 1,022 槽顺序追加磨损均衡（寿命 > 1,000 万次，随时可无损切回 `STOCK`） |
| **`CAMERA SETTINGS > DARK CALIBRATION`** | `OFF >` / `ON >` | 机内按机身独立黑电平校准（`TGT = 0x90`，`[1×, 4×, 16×, 31×]` 四档增益锚点、`8` 帧稳态收敛、漏光检测）：按 STM32 96-bit UID 哈希写入独立 44 字节严格 8.3 短文件名 `0:CAYE_CFG/BL<6HEX>.BIN`，同一张 SD 卡插在不同机身互不覆盖、各自生效（零 `c3m1.cfg` schema 改动；实拍暗帧计入快门数；按 `FILM` 可一键恢复通用 `TGT = 0x80` 默认表） |
| **`CAMERA SETTINGS > PC LINK`** | `>` | 进入独立**电脑联机界面**（支持 SWD RTT 与无线光传；按 **`ASA`** 随时退出；有线联机务必**仅接 3 线 `SWDIO/SWCLK/GND`、断开 `3.3V` 红线**）：以 1 ms 延迟响应 `scripts/c3m1_swd.py`（实测 DNG 拉取约 `75.9 KB/s`，详见 [BUILD.md §5](./BUILD_cn.md#5-通过-st-link-实时连接电脑swd-rtt-命令行与导图)）。**在此界面长拉过片拨杆（`≥ 600 ms`，底栏 `LEVER:OPT RX`）** 进入**无线光学接收模式（`C3OPT v1`）**，对准 [在线光传网页（GitHub Pages）](https://weilinfox.github.io/c3m1-firmware/) 或离线 [`tools/c3m1_optical_tx.html`](./tools/c3m1_optical_tx.html) 直接选择固件版本或 `.c3f` 滤镜无线光传（默认 `5 FPS / FEC 4` + 自动 `BCJ+LZMA1` 压缩；带实时 `FOC:cur/pk` 合焦读数、分段条带进度与按条带定向补传，短按 `ASA` 立即返回） |
| **`CAMERA SETTINGS > FIRMWARE UPDATE`** | `>` | **SD 卡免拆机固件升级**（`/CAYE_FW/c3m1_app.c3fw`）：校验电池（`>= 3.45V`）与 `C3FW` 包头后软复位交由 Bootloader 完成校验刷写（绝不触碰 `0x08070000` 快门数；开机按住 `4X` 可进物理救砖模式） |
| **`CAMERA SETTINGS > FORMAT SD`** | `>`（`NO / YES` 二次确认） | 机内格式化 SD 卡（自动按容量选 FAT32/exFAT，`<3.25V` 禁格，完成后自动重建 `/CAYE_CAM` 与配置） |
| **`CAMERA SETTINGS > CAMERA INFO`** | `>` | 查看文件系统类型、`SD BUS` 速率与回退状态、SD 总容量/剩余容量、快门计数及格式（`STOCK` / `WL N`）、电池电压/百分比、配置路径、App 固件版本哈希及 Bootloader 版本/ABI *（隐藏入口：在此页长拉过片拨杆 `≥ 600 ms` 进入离线 CMOS 256 位随机密钥二维码生成器，详见下文）* |
| **`CAMERA SETTINGS > DEBUG INFO`** | `OFF` / `ON`（默认 `OFF`） | 调试信息开关：在直方图正上方内联显示实时取景帧率、1 秒平均单帧耗时（`xxF  xxxms`）及快门计数（`SHT: xxxxx`） |
| **`EXIT MENU`** | `BACK` | 退出菜单返回实时取景 |

### 二进制配置文件（`0:CAYE_CFG/c3m1.cfg`）
- 所有菜单项（除 `DRIVE MODE` / `HDR MODE` / `JSR BURST` 运行态项与存片内 Flash 的 `COUNTER FORMAT`）以及**菜单语言（`EN / zh-CN / zh-HK / ja`）、已选 SD 外置滤镜文件名、强度与 `LUT 预览` 开关、当前曝光模式（`P/A/S/M`）、各模式上次最后设定（分模式 `EV COMP`、`A`/`M` 各自 ISO、`A`/`S`/`M` 各自快门档位）与保存时间**统一以定长 **80 字节二进制格式**（schema v24，支持从旧版 40 字节 v10–v14、44 字节 v15–v16、48 字节 v17–v19、52 字节 v20–v21、60 字节 v22 与 64 字节 v23 无损迁移）固化在 SD 卡 `CAYE_CFG/c3m1.cfg` 中（不消耗 STM32 内部 Flash 擦写寿命）。
- 每次开机或热插卡挂载时依次执行 4 重校验：**文件大小（80 B 或旧版 64 B / 60 B / 52 B / 48 B / 44 B / 40 B 兼容迁移）→ `C3M1` 魔数与 `schema_ver` 结构版本 → IEEE 802.3 CRC-32 → 字段范围**；只要结构版本支持迁移，跨版本升级固件**保留全部用户配置不重置**；开机状态下热插不带配置/配置损坏的卡，以及执行机内 **`FORMAT SD`** 格式化后，均保留并写入**当前机身运行配置**（冷开机直插空白卡时因内存为出厂默认配置，自动写入默认配置）。

### JSR 超分导入与 OV7725 满阱容量（Full Well Capacity, $`e^-`$）参考
使用 [Jiangtherapee-Super-Resolution-World-Best (JSR)](https://github.com/y-g-jiang/Jiangtherapee-Super-Resolution-World-Best) 导入 `CDIxxxxx_7 / _14 / _30/` 目录中的亮帧与 `CDIyyyyy_dark.dng` 黑场时，需按**单张输入 DNG** 对应的等效满阱电子数填写（基于 C3M1 OV7725 实机 `ISO 100 ≈ 18,000 e⁻` 估算；JSR 内部会自动累计 `7 / 14 / 30` 帧统计，**切勿再乘以连拍张数**）：

| ISO（增益） | 单帧 `10-bit` DNG | `12B 2F` HDR（`~4.1×`） | `14B 3F` HDR（`~16.8×`） | `16B 4F` HDR（`~65×`） |
| :--- | :---: | :---: | :---: | :---: |
| **`ISO 100` (`1×`)** | `18,000 e⁻` | `~74,000 e⁻` | `~302,000 e⁻` | `~1,170,000 e⁻` |
| **`ISO 200` (`2×`)** | `9,000 e⁻` | `~37,000 e⁻` | `~151,000 e⁻` | `~585,000 e⁻` |
| **`ISO 400` (`4×`)** | `4,500 e⁻` | `~18,500 e⁻` | `~75,500 e⁻` | `~292,000 e⁻` |
| **`ISO 800` (`8×`)** | `2,250 e⁻` | `~9,200 e⁻` | `~37,800 e⁻` | `~146,000 e⁻` |
| **`ISO 1600` (`16×`)** | `1,125 e⁻` | `~4,600 e⁻` | `~18,900 e⁻` | `~73,000 e⁻` |

> HDR 数值为暗部/中灰主导等效满阱（详见 [docs/architecture.md §3.12](./docs/architecture_cn.md) 原理推导）；若大面积亮部场景下感觉高光降噪偏弱，可将 HDR 档填写值下调至表值的 `1/2 ~ 1/4`。

### 隐藏功能：离线 CMOS 物理真随机 256 位 Base64 密钥二维码生成器
- **隐藏入口（菜单零提示）**：进入 **`CAMERA SETTINGS > CAMERA INFO`（相机信息）** 后，**长拉过片拨杆（`≥ 600 ms`）** 即可进入；菜单及相机信息界面不显示任何提示，仅在文档记录。
- **按键操作**：进入后立即自动采样生成 256 位密钥并显示二维码；按 **`SHOT`** 重新采样生成新密钥，按 **`ASA`** 返回 `CAMERA INFO`。
- **物理熵源与输出格式**：连续采集 OV7725 GRBG 原始 RAW 帧对（每帧跨全拜耳 4 通道抽样 `48 行 × 640 像素`，内置 `1/50s@31× → 1/510s@8× → 1/4600s@4× → 1/23000s@1×` 四档平滑自适应曝光，无论盖镜头盖暗场、室内还是强光直射均可可靠采样），执行防频闪双向与空间噪声健康检查（要求未饱和活跃像素 `≥ 20%`、正负帧间差分各 `≥ 2,048` 且至少 `24/48` 行独立贡献双向噪声；若单对偏低自动补采至累计双向差分各 `≥ 6,144`，不达标则严格 fail-closed 显示 `LOW ENTROPY` / `SENSOR ERR`），将原始帧、逐像素帧间差分、VSYNC `SysTick` 时钟抖动及电池 ADC 噪声送入纯整数 FIPS 180-4 **SHA-256** 提纯为 **256 位** 密钥，按 **RFC 4648 Base64** 编码为标准 44 字符字符串（格式完全兼容 `wg genpsk` / `openssl rand -base64 32`），并以延续菜单配色风格的 ISO/IEC 18004 正极性 **QR Code Version 4-M（`33×33`，15% 容错，纯黑 `0x0000` 模块配低眩光暗青 `0x238E` 静区底，~13.5% 液晶发光量以防手机扫码过曝眩光）** 与 4×11 等宽字符同步呈现，支持各类手机与桌面扫码器直接识别。
- **完全断网与零落盘**：全程仅在 RAM 运行，绝不写入 SD 卡或 Flash；渲染至 LCD 显存后立即通过 `c3m1_secure_zero()` 擦除原始帧缓冲、256 位密钥、Base64 字符串与二维码矩阵，退出或自动休眠时无条件清零并恢复传感器取景曝光。

---

## 硬件引脚对照与使用注意（C3MarkI 量产板）

| 模块 | 引脚分配 | 说明 |
| :--- | :--- | :--- |
| **8 位 FSMC LCD** | `D0~D3`: `PD14/15/0/1`, `D4~D7`: `PE7~10`, `RD`: `PD4`, `WR`: `PD5`, `DC/RS`: `PG0(A10)` | `CS` 顶板接地，Bank1 NE1 (`0x60000000`)，配合 `DMA1_Channel1` 异步直写 |
| **LCD 控制** | `LCDEN(BL)`: `PF4` (高有效), `LCDRST`: `PF5` (低复位) | ZJY200K-IF09 2.0" IPS ST7789V3 |
| **OV7725 + AL422B** | `D0~D7`: `PG1~PG8`, `VSYNC`: `PA8`, `SCL`: `PD3`, `SDA`: `PG13`, `WRST`: `PD6`, `RRST`: `PG14`, `OE`: `PG15`, `WEN`: `PB3`, `RCLK`: `PB4`, `U7 OE#`: `PD11`, `/WE`: `PD10(高阻)` | AL422B `/RE` 接地，`U4` 实现 `OV_WEN NAND HREF -> /WE`。<br>**① 光学 IR-Cut 说明**：出厂机身/模组的 650 nm 红外截止（IR-Cut）较弱甚至缺失；拍摄强近红外热源（电烤发热管、炭火、红外遥控器）时，漏入的近红外经室内暖光高 `B_gain` 放大后呈明显紫/品红色，更换无 IR-Cut 镜头时日光下绿叶与黑色织物也可能发灰发紫（详见 [docs/ov7725_experiments_cn.md §9.5](./docs/ov7725_experiments_cn.md)）。<br>**② 镜头光学中心偏心**：受 M12 镜座与传感器机械装配公差影响，实机镜头光心可能明显偏离 `(320, 240)`，导致边缘畸变不对称与四角暗角不均。因每台机身存在个体差异，固件默认 `(0, 0)` 并提供 **`LENS PROFILES > OPTICAL CENTER`**（`CENTER X / Y`，`-120..+120 px`）按机身独立校准；在我们的测试相机上，日常标定参数为 **`CENTER X = 0, CENTER Y = -32`**（对应光心 `(320, 208)`；实验六自由中心 Plumb-line 畸变拟合约为 `(280, 200)` 即 `(-40, -40)`，详见 [docs/ov7725_experiments_cn.md §6](./docs/ov7725_experiments_cn.md)） |
| **顶板按键与机构** | `KEYISO`: `PF1`, `KEYSHOT`: `PF2`, `KEY4X`: `PF3`, `FILMKEY`: `PF10` (外置上拉低有效)；`TSR1/2/4/8`: `PF6~PF9` (内部下拉高有效 BCD) | 详见 `Drivers/BSP/KEY/` |
| **SDIO + 检测** | `D0~D3`: `PC8~11`, `CK`: `PC12`, `CMD`: `PD2`, `SDOK`: `PB7` (0=有卡) | 4-bit `DMA2_Channel4` 最高 `24 MHz`（自动 `24→18→12→9 MHz` 探底回退），支持规范热插拔（TF 转 SD 请连同卡套整体插拔）；主板卡座 `Pin 11 (WP)` 悬空，物理 `LOCK` 写保护拨片不生效；因 STM32F103 仅支持 3.3V Default Speed（≤25 MHz）且受 64 KB SRAM 4 KB 短写限制，整机持续写速约 `1.2–1.4 MB/s`（**低于 C4 级别**），**已有正规老牌 C4/C6 卡即可满足带宽，新购选市面最入门的正规 C10/U1/A1 卡即已彻底跑满（`A1` 更利于 4 KB 短写稳定），买 U3/V30/UHS-II 不会提速**（详测见 [docs/architecture.md](./docs/architecture_cn.md) §3.7） |
| **其他 / 调试口** | `BAT_ADC`: `PA1(ADC1_IN1)`, `LED1`: `PD9` (**5V 容忍开漏低亮**), `USB1 (MicroUSB)`: `VBUS=VCC3.3`, `D-→R11(100Ω)→PA13(SWDIO)`, `D+→R12(100Ω)→PA14(SWCLK)`, `ID=NRST` | `PA11/PA12`（硬件 USB）与 `PA9/PA10`（`USART1`）在原厂板均悬空未引出；`USB1` 严禁直插电脑 5V USB，日常烧录与免改板电脑导图/对时均通过 ST-Link V2 SWD RTT（菜单 `PC LINK` / 电脑联机）完成 |
| **Type-C 充电** | `USB3 (TYPE-C 6P)` → `TP4056` | **① 线材兼容**：主板将 `CC1 (A5)` 与 `CC2 (B5)` 短接共用单颗 `5.1k (R20)`，插带 e-Marker 的 C-to-C 快充线会被 PD 头误判为音频配件拒绝供电，请使用 **USB-A 转 USB-C 线** 或无 e-Marker 的普通 3A C-to-C 线充电；<br>**② 充电操作建议**：主板**无 Power-Path 负载路径分离电路**，`TP4056` `BAT` 脚直连电池与后级 `MT3608L`，`R_PROG = 2 kΩ`（恒流 `~600 mA`、截止电流约 `60 mA`）。虽然本机实测在自动休眠与亏电休眠状态下均可正常亮绿灯自动停充（且亏电休眠回电至 `≥ 25%` 会自动切回普通休眠），但因 `SW4` 闭合时休眠静态底流（`~40–65 mA`）接近 `60 mA` 截止阈值，**不同机身个体差异下仍存在不截止或微循环浮充风险**；日常长时间充电仍建议先**长按 `ASA` 休眠落盘时间，再拨断物理开关 `SW4`** 后充电（详见 [docs/architecture.md](./docs/architecture_cn.md) §3.10） |
| **物理电源开关** | `SW4 (XKB5858)` → `MT3608L` | **不支持真断电软件关机**：主板无 MCU 可控电源开关，`MT3608L`、`AMS1117-3.3`、`AL422B` 与 CMOS 12 MHz 有源晶振在 `SW4` 闭合时持续耗电（软件休眠电池侧仍余 `~45 mA`）；日常关机建议先**长按 `ASA` 进入休眠**（自动将当前时间与配置落盘至 SD 卡），再拨断物理开关 `SW4`（详见 [docs/architecture.md](./docs/architecture_cn.md) §3.10） |

---

## 许可证

本仓库中所有原创及独立重写的固件源码、Bootloader、脚本、上位机工具、LUT 与文档（不含 `c3m1-factory-patch/`、保留开屏徽标及 [NOTICE](./NOTICE) 中列明的第三方组件）采用**双协议（二选一，`PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0`）**授权——详见 [LICENSE](./LICENSE) 与 [NOTICE](./NOTICE)：

- **[PolyForm Noncommercial License 1.0.0](https://polyformproject.org/licenses/noncommercial/1.0.0)**（[LICENSE-POLYFORM-NC](./LICENSE-POLYFORM-NC)）——仅限非商业用途，修改后不强制开源源码；
- **[木兰公共许可证，第2版（`MulanPubL-2.0`）](http://license.coscl.org.cn/MulanPubL-2.0)**（[LICENSE-MULANPUBL](./LICENSE-MULANPUBL)）——允许商业用途，但具备强传染性（分发硬件/固件或提供在线服务时，必须按 `MulanPubL-2.0` 公开衍生作品对应源代码）。

- **选择 `MulanPubL-2.0` 商业再分发的必须排除项**：
  - **保留开屏徽标**：`Core/Src/boot_anim.c` 中的「白玉楼制作所」徽标与名称保留全部权利（不含在 `MulanPubL-2.0` 授权内）；商业再分发时**必须**使用 `make C3M1_BOOT_LOGO=0` 编译移除（或替换为自有品牌标识）。
  - **原厂固件补丁与历史提交**：`c3m1-factory-patch/` 目录单独保留 **[CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/)**（[c3m1-factory-patch/LICENSE](./c3m1-factory-patch/LICENSE)），`<= v0.2.7` 的历史 Git 提交亦保留其历史许可；商业再分发时**必须**排除 `c3m1-factory-patch/` 与历史提交。
- **第三方组件与素材声明**（完整清单见 [NOTICE](./NOTICE)）：
  - **STM32F1xx HAL 驱动与 STM32CubeMX 模板**：STMicroelectronics（BSD-3-Clause）。
  - **ARM CMSIS**：Arm Limited（Apache-2.0）。
  - **FatFs R0.15a**：ChaN（FatFs 类 BSD 许可）。
  - **Independent JPEG Group（IJG）**：本软件部分基于 Independent JPEG Group 的工作（`c3m1_jpeg.c` / `c3m1_jdec.c` 整数 DCT/IDCT）。
  - **内置点阵字库**：`Drivers/BSP/LCD/lcdfont.h`（ASCII 6×12/8×16/12×24，取自 **Ark Pixel Font** `v2026.09.01`，`Copyright (c) 2021, TakWolf`）与 `Core/Inc/c3m1_cjk_font.h` + `Core/Src/boot_anim.c` 中 `s_org_name_24`（中日汉字，由 **Google Noto Sans CJK** `Copyright 2014-2021 Adobe / Google LLC` 光栅化生成）；所有内置字模表单独遵循 [SIL Open Font License 1.1（OFL-1.1）](./LICENSE-OFL)。
