# Changelog

> **语言**：[English](./CHANGELOG.md) | **中文**

All notable changes to `c3m1-firmware` are documented in this file.

## [Unreleased]

## [v0.2.8] - 2026-12-14

详细发布说明见 [docs/releases/v0.2.8_cn.md](./docs/releases/v0.2.8_cn.md)。

### Added
- **Bootloader 救砖模式波轮 `.c3fw` 固件选择器（`bootloader/Src/bl_update.{h,c}`、`bootloader/Src/bl_main.c`）**：
  - 自动扫描 `/CAYE_FW/` 下最多 8 个 `.c3fw` 固件包（`BL_FW_NAME_MAX = 64`），支持拨动快门波轮切换（`[DIAL] SELECT`）、按 `SHOT` 手动刷写（保留 SD 卡 `.c3fw` 原文件不重命名 `rename_done = 0`，方便反复双固件切换）、`[4X] RESCAN` 重新扫描与 `[ASA] BOOT APP` 直接启动现有 App；
  - 严格保持 `C3BL ABI 2.0`（`+0 B` `BL_RAM`），先点亮救砖界面再等待 `4X` 松手，并对手动 `SHOT` 刷写增加 RTT `screen_dirty` 安全护栏。
- **原厂补丁固件重打包为 `C3BL ABI 2.0` App（`c3m1-factory-patch/{c3bl_factory_hooks.s,pack_c3bl_app.py,c3m1_factory_app.{c3fw,hex,bin},README*.md}`）**：
  - 将 `C3M1_patched_dng_tear_orient.hex` 经重定位（`Flash +0x10400`、`SRAM +0x1600`）打包为可直接刷写的 `C3BL ABI 2.0` App（`/CAYE_FW/c3m1_factory_app.c3fw`），与 `/CAYE_FW/c3m1_app.c3fw` 同卡共存；
  - 将原厂快门计数读写桥接至 C3BL 多槽磨损均衡计数器（`WEAR-LVL` / `STOCK` 无损互通），并在原厂取景态新增**长按 `4X ≥ 1.5 s`** 软重启回 C3BL 救砖菜单，无需电脑即可机内一键切回 C3M1 固件。
- **商业再分发徽标裁剪宏与 FOSSA 合规徽章（`Core/Src/boot_anim.c`、`Makefile`、`.github/workflows/{ci,release}.yml`、`README*.md`）**：
  - 新增 `C3M1_BOOT_LOGO=0/1` 编译开关（CI 自动验证 `C3M1_BOOT_LOGO=0` 下零残留保留开屏徽标符号）；
  - 在 `README.md` 与 `README_cn.md` 添加已通过的 FOSSA 许可证扫描状态徽章。

### Changed
- **双协议切换与全仓第三方合规清理（`LICENSE*`、`NOTICE`、`c3m1-factory-patch/LICENSE`、`Drivers/BSP/*`、`Drivers/SYSTEM/*`、`Middlewares/Third_Party/FatFs/src/diskio.c`、`Core/Src/sdio.c`、`FATFS/Target/bsp_driver_sd.c`）**：
  - 独立重写历史遗留 BSP 与系统驱动（`lcd`、`key`、`exti`、`stmflash`、`delay`、`sccb`、`ov7725`、`sys.h`），并将 `st-bsd-restricted` ST FatFs 胶水层替换为干净的 FatFs R0.15a `diskio.c`（同步加固 SD 热插拔）；
  - 全部原创及独立重写源码切换为 **`PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0`** 双协议，`c3m1-factory-patch/` 独立保留 `CC-BY-NC-SA-4.0`，CI 与 Release 自动随包附带全部许可证与声明文本（FOSSA 扫描全绿通过）。
- **内置 ASCII 点阵字库切换为 Ark Pixel 12/16（`Drivers/BSP/LCD/lcdfont.h`、`scripts/gen_ascii_font.py`、`NOTICE`、`README*.md`）**：
  - 将内置 `6×12`、`8×16` 及 `2×` `12×24` ASCII 字模替换为手绘等宽像素字体 **Ark Pixel Font `v2026.09.01`**（`OFL-1.1`，大写高 `8 px` / `10 px`，0 裁剪，纯 Python BDF 生成脚本），大幅改善中英混排菜单与状态栏清晰度。

## [v0.2.7] - 2026-12-14

详细发布说明见 [docs/releases/v0.2.7_cn.md](./docs/releases/v0.2.7_cn.md)。

### Added
- **机内按机身独立黑场校准（`Core/Inc/c3m1_cfg.h`、`Core/Src/c3m1_cfg.c`、`Core/Src/main.c`、`Core/Src/menu.c`、`Core/Inc/c3m1_i18n.h`、`Core/Src/c3m1_i18n.c`、`Core/Inc/c3m1_cjk_font.h`、`Drivers/BSP/OV7725/ov7725*`）**：
  - 移除旧 36 MHz 单机硬编码黑电平表，未校准时统一使用全 OV7725 通用 12 MHz 默认表（`TGT_* = 0x80`，四通道对称 `1×: 16 ADU → ≥16×: 0 ADU`）；
  - 新增 `CAMERA SETTINGS > DARK CALIBRATION / 黑场校准`（四语菜单 + 447 字 CJK 点阵字库），自动采集 4 档增益锚点（`[1×, 4×, 16×, 31×]`，`settle = 8` 帧，漏光拦截，实际暗帧数计入 `ShutterCount`），按 STM32 96-bit UID 24-bit CRC-32 哈希写入独立 44 字节严格 8.3 短文件名 `0:CAYE_CFG/BL<6HEX>.BIN`（`.TMP` 原子写/恢复，零 `c3m1.cfg` schema 改动，`FORMAT SD` 自动保留，`opt_rx` 自动临时切回 `TGT = 0x80`，已在双机跨卡交叉验证通过）。
- **DNG `NoiseProfile` (`0xC761`) 随 ISO 动态缩放（`Core/Src/c3m1_dng.c`）**：
  - 替换原固定 ISO 100 噪声对，采用纯整数 IEEE-754 binary64 编码器（`f64_rat_bits`，0 soft-float）按 `S = 8.85×10⁻⁴·(ISO/100)`、`O = 1.00×10⁻⁶·(ISO/100)²` 随 `exif->iso` 动态输出。
- **`C3M1 4mm F2.1` 镜头标定预设、胶片风格 3D LUT 与在线光传页（`Core/Src/c3m1_cfg.c`、`luts/{p400,p400_plus,g200,g200_v,c800}.{c3f,cube}`、`scripts/gen_{p400,g200,c800}_lut.py`、`tools/c3m1_optical_tx.html`）**：
  - 写入 `C3M1 4mm F2.1` 实测畸变（`-0.100`）与暗角（`+1.30`）标定参数；
  - 新增 `P400 / P400Plus`、`G200 / G200V`、`C800` 钨丝灯电影参数化胶片风格 3D LUT 及 GitHub Pages 双语在线无线光传固件/滤镜目录。

### Improved
- **光心偏心校准范围扩展至 `±120 px`（`Core/Inc/c3m1_cfg.h`、`Core/Inc/c3m1_dng.h`、`Core/Inc/c3m1_jpeg.h`、`Core/Src/c3m1_dng.c`、`Core/Src/c3m1_jpeg.c`、`Core/Src/c3m1_opt_rx.c`、`Core/Src/menu.c`、`Core/Src/playback.c`）**：
  - 将 `LENS PROFILES > OPTICAL CENTER` 从 `±64 px` 扩至 `±120 px`（`2 px` 步进，严格 1:1 匹配菜单 `240 px` 标尺，零 `c3m1.cfg` schema 改动、`+0 B .bss`），同步更新 `|kr1| <= 0.160 (4/25)` 护栏、`super16` 3 行边界安全裕量（全四象限 0 覆写）以及 DNG 回看解析上限（`k0 <= 6.0`、`crop_w <= 343`、`cy_q16` ULP 余量）。
- **全管线白点归一化与高光暗角裕量统一（`Core/Src/main.c`、`Core/Src/c3m1_jpeg.c`、`Core/Src/playback.c`）**：
  - 取景器 LUT、DNG 缩略图、彩色/黑白 JPEG、DNG 回看、1X/4X AE/ETTR 测光与 AWB 全面补齐 `4064 / (4064 - BL_c)` 白点归一化；对齐 HDR 逐帧 `unstep` 并解除缩略图、回看与无畸变彩色 JPEG 的过早 `4064` 暗角预截顶。

### Fixed
- **OV7725 手册合规单 12 MHz 时钟迁移与寄存器规范清理（`Drivers/BSP/OV7725/ov7725*`、`Core/Src/main.c`、`Core/Inc/c3m1_jpeg.h`、`tools/c3m1_optical_tx.html`、`docs/sensor_clock_review.md`、`docs/ov7725_experiments*.md`）**：
  - 将 OV7725 迁至符合手册 ADC 上限的单一 **12 MHz 内部时钟 / 6 MHz PCLK**（`COM4=0x41`、`CLKRC=0x81`、`COM2=0x00`、`7,653 lines/s`、`15.0 fps`），并严格保留手册 v1.2 Table 6 复位默认保留位（`CLKRC[7]`、`COM4[0]`、`COM5`、`COM13[1:0]`、`DSP_Ctrl3[4]`、`AWB_Ctrl0[5]`），根除部分批次芯片在 36/24/18 MHz 超频下出现的竖条纹、灯源上下对称黑块与重影异常；
  - 全量重算 15 档快门表、P 曲线、AWB 晴天蓝天护栏（`aec <= 8`）、慢门/唤醒/HDR/JSR 超时、`C3M1_OV7725_UNSTEP_MAX_AEC = 350U`，并将光传网页默认帧率下调至 `5 FPS` 匹配 15 fps 接收物理上限。

## [v0.2.6] - 2026-12-05

详细发布说明见 [docs/releases/v0.2.6_cn.md](./docs/releases/v0.2.6_cn.md)。

### Added
- **三套内置彩色 3D LUT 模式（`CANDY` / `CANDY 2` / `CLEAR`）与随仓 LUT（`Core/Inc/c3m1_lut_candy.h`、`Core/Inc/c3m1_cfg.h`、`Core/Src/c3m1_lut.c`、`Core/Src/menu.c`、`Core/Src/main.c`、`Core/Src/c3m1_dng.c`、`Core/Src/playback.c`、`Core/Src/c3m1_i18n.c`、`Core/Inc/c3m1_cjk_font.h`、`luts/{candy,candy_2,clear_s}.{c3f,cube}`、`scripts/gen_{candy,clear_s}_lut.py`）**：
  - 将内置 **`CANDY`（糖果色 / `キャンディ`，角标 `CND`，`"C3M1 Candy"`）** 升级为肤色保护新版（`luts/candy_2.c3f`，显著改善人像肤色偏洋红与冷暖撕裂），并将经典原版粉调糖果色（`luts/candy.c3f`）保留为内置 **`CANDY 2`（糖果色 2 / `キャンディ 2`，角标 `CND2`，`"C3M1 Candy 2"`）**；
  - 新增内置 **`CLEAR`（清透 / `クリア`，角标 `CLR`，`"C3M1 Clear"`，`luts/clear_s.c3f`）** 空气感清透 3D LUT，并重生成四语 CJK 点阵字库（`16px=445` 字形，四语 `0 overlaps`）；
  - 统一三内置 3D LUT 调度（`C3M1_COLOR_IS_BUILTIN_LUT`、`c3m1_lut_load_builtin_for_mode`、`c3m1_lut_get_builtin_table`），无 SD 卡亦可全链路贯通 `16×32×16` 实时取景、直出 JPEG、DNG 1.4 无损内嵌滤镜与 `4X` 回看（菜单顺序 `COLOR → CANDY → CANDY 2 → CLEAR → B&W → B&W HC → B&W RED`，`c3m1.cfg` `0..6` 向下兼容，`TOP_HUD_W` 扩宽至 `124 px`）。

### Improved
- **普朗克中性走廊 AWB 与日光 CCM 优化（`Core/Src/main.c`、`Core/Src/c3m1_jpeg.c`）**：
  - 引入纯整数普朗克中性走廊像素筛选（`awb_pixel_is_neutral`，同时过滤蓝天、绿桌/绿叶、品红偏色及高饱和黄/橙/红色块并保留 `2500K–9000K` 真实中性灰）、`[6.25%, 12.5%]` 区间 Q4 平滑过渡至全画面无偏均值（消除临界抖动并统一 1X/4X 比例）、晴天强光蓝天色温上限软压缩（`AEC <= 25`、`ISO 100–125`）及自适应 50%/25% 快速跟踪 IIR；
  - 微调日光 `5600K` JPEG CCM（`G[-54, 384, -74]`、`B[-18, -110, 384]`，三行和严格为 `256`），消除肤色与正红轻微偏粉，不影响钨丝灯 CCM 与黑白管线。
- **取景 3D LUT + 暗角热循环优化（`Core/Src/main.c`）**：
  - 优化同时开启 3D LUT 与径向暗角补偿时的 `1X` 取景解马赛克热循环，提升取景帧率。

### Fixed
- **斜边峰值对焦锯齿修复与 `v0.2.5` 审计问题收尾（`Core/Src/main.c`、`Core/Src/menu.c`、`Core/Src/c3m1_dng.c`、`Core/Src/playback.c`、`scripts/gen_cjk_font.py`）**：
  - 通过垂直 1D NMS 与次行斜边对齐消除 `1X` / `4X` 实时取景峰值对焦在斜边上的 `1×2` 竖砖锯齿，平坦区域零额外开销；
  - 修复 `v0.2.5` 审计项：`CANDY` 与 `SD LUT` 状态互斥保护、无线光传 `.c3f` 严格头/CRC 校验、HDR/AEB 写盘失败清理残缺文件，并将 `gen_cjk_font.py` 四语行宽防重叠校验扩展至全部 7 种色彩风格。

## [v0.2.5] - 2026-12-04

详细发布说明见 [docs/releases/v0.2.5_cn.md](./docs/releases/v0.2.5_cn.md)。

### Added
- **DNG 1.4 无损内嵌滤镜与机内 `4X` 放大回看全滤镜还原（`Core/Inc/c3m1_dng.h`、`Core/Src/c3m1_dng.c`、`Core/Inc/c3m1_lut.h`、`Core/Src/c3m1_lut.c`、`Core/Src/playback.c`、`Core/Src/main.c`）**：
  - 在 RAW 之后的 4 字节对齐尾部附录流式写入标准 DNG 1.4 滤镜元数据（同时覆盖单帧与 12/14/16-bit HDR DNG；普通 `COLOR` 为 `0 B` 增量；固定 `2,048 B` 文件头最坏占 `1,956 B`；纯整数 IEEE-754 `wr_f32_rat_le()` + 分段 Q12 sRGB OETF 零软浮点；`+0 B` `.bss`）：`ProfileName (0xC6F8)`、33 点单调 `ProfileToneCurve (0xC6FC)`、`ProfileLookTableDims (0xC725)`（黑白 `[12,2,1]` / 彩色 3D `[12,4,4]` 且对 `ProfileToneCurve` 逆映射防双重对比度）、`ProfileLookTableData (0xC726)`、`ProfileLookTableEncoding (0xC7A4 = 1 sRGB)` 及自包含 `DNGPrivateData (0xC634, "CAYE C3M1\0C3PL")`（内嵌精确 `(wr, wg, wb, tone[256])` 或 `lut[2187] + strength_idx`）；
  - `playback.c` 解析 `0xC634 (C3PL)`（向下兼容旧版 `0x010E`），在 `4X` 放大（畸变/非畸变、8-bit/16-bit HDR，彩色 3D LUT 在 `HIGH ISO NR` 之后执行）及 `1X`/`INFO` RAW 回退路径完整还原内嵌黑白与彩色 3D 滤镜，即使后续删改 SD 卡 `/LUTS/*.c3f` 仍能准确还原，按需借用空闲 `s_lut.lut`（`+0 B` `.bss`，退出回看自动恢复）。
- **内置 `CANDY`（糖果色）3D LUT 模式与 `ink_bw` 升级版 `B&W HC`（`Core/Inc/c3m1_lut_candy.h`、`Core/Src/c3m1_jpeg.c`、`Core/Src/c3m1_lut.c`、`Core/Src/main.c`、`Core/Src/menu.c`、`Core/Src/c3m1_i18n.c`、`Core/Inc/c3m1_cjk_font.h`、`luts/ink_bw.c3f`）**：
  - 将 `luts/candy.c3f` 收入 Flash 内置为 `C3M1_COLOR_CANDY`（菜单顺序 `COLOR → CANDY → B&W → B&W HC → B&W RED`，`2,187 B` `.rodata`、`0 B` `.bss`，无 SD 卡亦可用，实时 `16×32×16` 取景预览配左上角 `CND` 角标，支持 `LUT STRENGTH` 与四语 CJK 字库更新）；
  - 新增高反差专用黑白滤镜 `luts/ink_bw.c3f`（`292 B`，`(112, 138, 6)` 线性通道权重、`0..41→0` 深黑截断、`~2.19×` 中灰斜率、`220..255→255` 脆白高光），并将菜单内置 `B&W HC`（高反差黑白）全链路（取景/JPEG/DNG 缩略图/内嵌滤镜/4X 回看）升级为该套曲线与权重。
- **C3OPT v1 无线光传固件/滤镜接收器与光学时间同步（`Core/Inc/c3m1_opt_rx.h`、`Core/Src/c3m1_opt_rx.c`、`tools/c3m1_optical_tx.html`、`Core/Src/menu.c`）**：
  - 新增纯前端光学发射页（`tools/c3m1_optical_tx.html`）与机内 `C3OPT v1` 接收器（双层 RS FEC、流式 ARM Thumb-2 BCJ + LZMA1 `d=16KB` 压缩、抽行取景鲜角跟踪、`FOC:cur/pk` 合焦读数、按条带定向补传、前沿响应短按 `ASA` 秒退），在 `CAMERA SETTINGS > PC LINK`（原 `SWD PC LINK` 改名）内长拉过片拨杆（`≥ 600 ms`）即可用手机/电脑屏幕无线传输 `.c3fw` 固件或 `.c3f` 滤镜；
  - 在开机 `SET DATE/TIME` 界面新增 4 Hz 三帧一致性光学时间同步（`C3OPT_TYPE_TIME = 2`），长拉过片拨杆对准网页 `Time Sync` 模式 `< 1 s` 完成校时。
- **隐藏式离线 CMOS TRNG 256-bit Base64 密钥二维码生成器（`Core/Inc/c3m1_trng_qr.h`、`Core/Src/c3m1_trng_qr.c`、`Core/Src/menu.c`）**：
  - 在 `CAMERA INFO` 内新增离线硬件 CMOS 暗噪声真随机数生成器（四档熵梯、健康检查、SHA-256 提纯），以低眩光柔青底色（`0x238E`）+ 纯黑码块展示 256-bit Base64 PSK 二维码，防止手机扫码自动曝光过曝糊码。
- **`.c3f` 专用黑白（`grid=1`）SD 滤镜支持与跳 CCM 纯灰度管线（`Core/Inc/c3m1_lut.h`、`Core/Src/c3m1_lut.c`、`Core/Inc/c3m1_jpeg.h`、`Core/Src/c3m1_jpeg.c`、`Core/Src/main.c`、`scripts/cube_to_c3f.py`、`luts/silver.c3f`）**：
  - 在统一 `.c3f` 格式（`version=1`）下扩展紧凑 `292 B` 专用黑白配置（`grid_size=1`、`flags=0x01`、小端 `uint16_t` 线性 RGB 滤镜权重 `(wr, wg, wb)` 严格之和为 `256` + `256 B` 1D sRGB 影调曲线 + `4 B` IEEE CRC-32），与 `2,224 B` `9×9×9` 3D LUT 在 `0:/LUTS/` 无缝共存，零配置结构变更（沿用 `v24`）；
  - 激活专用黑白滤镜时直通跳过彩色 CCM 的灰度管线（`jpeg_encode_bayer_vga_gray()` 单通道灰度 JPEG、`c3m1_color_bw_cam12_to_y8_w()`、`c3m1_color_hdr_to_bw_y8_w()`），`LUT STRENGTH` 同步向中性权重 `(64, 174, 18)` 与线性影调平滑混合，实时取景烘焙采用 gamma-2.0 线性混色与严格中性 RGB565（`y5 * 0x0841U`，零偏绿）；
  - 扩展 `scripts/cube_to_c3f.py` 支持 `--mono` 参数化生成（`--filter` / `--weights` / `--curve` / `--contrast` / `--gamma` / `--black` / `--white`）、从黑白 `.cube` 自动提取 256 级曲线与线性权重（`--mono in.cube out.c3f`）及统一 `--verify`，随仓附带橙镜 `#21` 银盐示例滤镜 `luts/silver.c3f`。

### Fixed & Hardened
- **全库审计修复、构建确定性与 `C3BL ABI 2.0` Bootloader 加固（`d4334dd`、`1ee2b21`、`59c1d72`、`ae6596f`）**：
  - 修复全库深度审计发现的 9 项已验证 Bug 与画质漂移问题（`F-1..F-9`）；
  - 实现可复现确定性构建、单一 OV7725 初始化路径、堆保护、CRC/DNG/菜单去重、清理无用正点原子 BSP 文件、裸机延时加固与 CI 自动 CJK 字库覆盖校验；
  - 在严格保持 `C3BL ABI 2.0` 向下兼容的前提下加固 Bootloader（16 项半字节查表 CRC-32、SWD `put` 原子替换与 LCD/ADC/SDIO 稳定性加固）。

## [v0.2.4] - 2026-12-03

详细发布说明见 [docs/releases/v0.2.4_cn.md](./docs/releases/v0.2.4_cn.md)。

### Added
- **SD 卡外置 3D LUT（`.c3f`）引擎与二级 `COLOR MODE` 色彩子菜单（`Core/Inc/c3m1_lut.h`、`Core/Src/c3m1_lut.c`、`Core/Src/menu.c`、`scripts/cube_to_c3f.py`）**：
  - 将 `COLOR MODE` 升级为二级子菜单（`COLOR STYLE`、`SD LUT`、`LUT STRENGTH`：`100% / 75% / 50% / 25%`），进入子菜单按字母序动态扫描 `0:/LUTS/` 下最多 16 个 `.c3f` 文件，0 字节内置 Flash 滤镜；
  - 定义定长 `2,224 B` `.c3f` v1 二进制格式（`32 B` `"C3F1"` 包头 + `9×9×9×3` RGB8 3D LUT + `4 B` IEEE CRC-32），提供 `.cube` 转换脚本 `scripts/cube_to_c3f.py` 与示例糖果色滤镜 `luts/candy.c3f` / `luts/candy.cube`（`scripts/gen_candy_lut.py`）；
  - 直出 JPEG（畸变/非畸变全路径）与 DNG / HDR 嵌入 `160×120` 缩略图完整套用全 3D 调色，DNG 原始 Bayer RAW 保持 100% 无损不受影响。
- **可开关、零额外 SRAM 的 `16×32×16` 真 3D 实时取景 LUT 与 `拍摄辅助 > LUT 预览`（`Core/Src/c3m1_lut.c`、`Core/Src/main.c`、`Core/Src/menu.c`、`Core/Src/c3m1_i18n.c`、`Core/Inc/c3m1_cjk_font.h`）**：
  - 在 `s_bayer_strip` 空闲尾部（`C3M1_VF_LUT3D_OFFSET = 11,840 B`，`0 B` 额外 `.bss`，任意非取景借用或 JPEG 编码自动失效）惰性预烘焙 `16(R)×32(G)×16(B)` 小端 RGB565 3D 表（`16,384 B`，融合 `1.75×` 取景饱和度补偿 + `9×9×9` 四面体 LUT + 强度），在全部 6 条取景解拜耳路径（`1X raw/AA/warp/vig`、`4X`）及 `camera_show_latched_preview()` 中执行 `2×2` Bayer 有序抖动 + 单 `LDRH` 直查；
  - 在 `CAPTURE ASSISTANTS`（拍摄辅助）新增四语 `LUT PREVIEW`（`ON` / `OFF`，持久化写入 `c3m1.cfg` schema `v24` `80 B` 的 `lut_vf_mode`，兼容 `v10–v23` 无损迁移），左上角 `LUT` 角标按预览开关区分青色（实时预览开）与白色（仅拍照应用）。

### Changed
- **`9×9×9` 四面体 3D LUT 查表提速与内存加固（`Core/Src/c3m1_lut.c`、`Core/Src/c3m1_jpeg.c`）**：
  - 改为比特精确的差分 Sakamoto 插值（每像素 9 次乘法、零 `clamp`）、纯移位格点索引（`v >> 5`）、`512 B` Flash 小数表 `k_lut_frac[256]` 以及 16 像素 MCU 行批量接口 `c3m1_lut_apply_rgb8_planar()`（将强度分支提到循环外）；加固 `s_bayer_strip` 中 FatFs `FIL` 的 8 字节对齐。

## [v0.2.3] - 2026-12-03

详细发布说明见 [docs/releases/v0.2.3_cn.md](./docs/releases/v0.2.3_cn.md)。

### Added
- **四语相机菜单（`ENGLISH` / `简体中文` / `繁體中文` `zh-HK` / `日本語`）与 2-bit 抗锯齿 CJK 渲染器（`Core/Inc/c3m1_i18n.h`、`Core/Src/c3m1_i18n.c`、`Core/Inc/c3m1_ui_text.h`、`Core/Src/c3m1_ui_text.c`、`Core/Inc/c3m1_cjk_font.h`、`scripts/gen_cjk_font.py`）**：
  - 全量本地化 7 页两级菜单、45 个条目、选项值、参数标尺弹窗、确认/格式化弹窗、`CAMERA INFO` 与开机日期/时间界面，术语逐条溯源 Leica M11/Q3/SL3、Sony（中/港/日）与 Pentax K-3 官方手册（繁體中文采用正宗香港繁體 `zh-HK` 词库与字形）；
  - 在 `CAMERA SETTINGS` 首项新增 `LANGUAGE`（母语自称便于任意语言下切回，切换后全页即时重绘，持久化写入 `c3m1.cfg` schema v23）；
  - 通过 `scripts/gen_cjk_font.py` 从 `Noto Sans CJK SC / HK / JP` Regular 按需光栅化去重 2-bit 抗锯齿 `16×16` / `12×12` 子集字库（`426` 个 16px + `184` 个 12px 字形，占 `35.5 KB` App Flash、`0 B` `.bss`），搭配零浮点、零堆 UTF-8 渲染器（含 overlong/代理区拦截与屏幕边缘裁剪），零 Bootloader ABI 改动。
- **`P / A / S / M` 曝光模式与分模式持久化设置、取景角标及 EXIF（`Core/Inc/c3m1_cfg.h`、`Core/Src/c3m1_cfg.c`、`Core/Src/main.c`、`Core/Src/menu.c`、`Core/Src/c3m1_dng.c`、`Core/Src/c3m1_jpeg.c`）**：
  - 新增 `EXPOSURE MODE`（`P` / `A` / `S` / `M`，默认 **`A`** 100% 保持原机身快门波轮 `0..15` + `ASA` 自由操控）：`P` 锁定 4 段抗频闪程序自动曝光与自动 ISO，顶板波轮直接按 `±1/3 EV` 调节曝光补偿并弹出 `250 ms` 提示；`S` 锁定手动快门（`0..14`）+ 自动 ISO；`M` 锁定手动快门与手动 ISO（`100..1600`）并提供底栏实时 `±EV` 测光；
  - 各模式独立持久化记忆 `EV COMP`、`A`/`M` ISO 与 `A`/`S`/`M` 快门档位，取景左上角常驻彩色 `P/A/S/M` 角标，并向 DNG 与 JPEG 写入标准 EXIF `ExposureProgram (0x8822)`。
- **Leica M11 风格两级菜单与持久化 `SHUTTER DIAL`（`MARKED` / `RELATIVE`）模式（`Core/Src/menu.c`、`Core/Src/main.c`、`Core/Src/c3m1_cfg.c`）**：
  - 将平铺菜单重构为 15 行一级主菜单 + 6 个二级子菜单（`HDR SETTINGS`、`ISO SETTINGS`、`LENS PROFILES`、`CAPTURE ASSISTANTS`、`CUSTOMIZE CONTROL`、`CAMERA SETTINGS`），支持 `ASA` 短按返上一级、长按跨层级一步退回取景，并全面润色菜单与提示文案；
  - 新增 `CUSTOMIZE CONTROL > SHUTTER DIAL`（`MARKED` 遵循顶板快门丝印；`RELATIVE` 忽略丝印作 `±1` 相对命令拨盘，底栏 `S:`/`SA:` 亮青色并在菜单/回看/设时/休眠后保持记忆档位）。
- **解耦式机身 `OPTICAL CENTER`（`CENTER X / Y`）光心校准（`Core/Src/menu.c`、`Core/Src/c3m1_cfg.c`、`Core/Src/c3m1_dng.c`、`Core/Src/c3m1_jpeg.c`、`Core/Src/main.c`、`Core/Src/playback.c`）**：
  - 新增双轴 `-64..+64` VGA 像素光心偏移校准（`LENS PROFILES > OPTICAL CENTER`，切换 `LENS PROFILE` 时保留），暗角以固定基准半径 `m0 = 400 px` 与光心彻底解耦，同步生效于 DNG 1.4 `OpcodeList3`、直出 JPEG、缩略图、1X 取景与回看。

### Changed
- **配置文件升级至 `schema v23`（`64 B`，`Core/Inc/c3m1_cfg.h`、`Core/Src/c3m1_cfg.c`）**：
  - `c3m1.cfg` 由 `48 B`（`v19`）扩展至 `64 B`（`v23`），依次纳入 `lens_cx_off`/`lens_cy_off`（`v20`）、`shutter_dial`/`rel_dial_pos`（`v21`）、`exp_mode`/`man_iso_idx`/`s_dial_pos`/`m_dial_pos`/`mode_ev_comp[4]`（`v22`）及 `language`（`v23`），全面兼容 `v10–v22`（`40/44/48/52/60 B`）旧配置自动无损迁移。
- **文档更新（`docs/ov7725_experiments*.md`、`README*.md`、`docs/architecture*.md`）**：
  - 补充 OV7725 红外截止/近红外泄漏与换镜头色彩实测笔记；同步更新中英文 README 与架构文档中的四语菜单、`P/A/S/M` 曝光模式、两级菜单、`SHUTTER DIAL` 相对模式、`OPTICAL CENTER` 与 `schema v23` 说明。

## [v0.2.2] - 2026-12-02

详细发布说明见 [docs/releases/v0.2.2_cn.md](./docs/releases/v0.2.2_cn.md)。

### Added
- **双光源 DNG 1.4 色彩标定与随白平衡插值 Q8 CCM（`Core/Src/c3m1_dng.c`、`Core/Src/c3m1_jpeg.c`、`Core/Src/playback.c`、`Core/Src/main.c`）**：
  - 基于 Datacolor SpyderCheckr 24 色卡与 Sony A7R5 自定义白平衡参考，在灯光（`3200K`）与日光（`5600K`）双光源下完成 OV7725 色彩标定，单帧与 16-bit HDR DNG 同步升级为真双光源 DNG 1.4（`ColorMatrix1` StdA `17` + `ColorMatrix2` D65 `21`，DNG `ΔE2000` 由 `5.55/6.36` 降至 `3.02/3.34`）；
  - 将固定线性 CCM 升级为逐帧随白平衡平滑插值的 Q8 CCM（`3200K ↔ 5600K`，严格行和 `256`），完整覆盖 VGA JPEG、DNG 嵌入缩略图、HDR 预览图与全部 DNG 液晶回看渲染（移除 `playback.c` 遗留 `384/-92/-36` 矩阵），实拍色卡直出 JPEG 18 色 `ΔE2000` 降低 `-37%`（`5600K`：`6.79 → 4.30`）与 `-47%`（`3200K`：`9.40 → 5.01`），18% 中性灰卡 `max Δ = 2.1–2.2 / 255`；
  - 重新标定 `c3m1_wb_gains_to_kelvin()` 色温查找表（`r_tbl[16]`）、手动白平衡预设（`3200K: 214/667`、`5500K: 290/444`、`6500K: 311/402`）与开机初始白平衡 `(290, 444)`。
- **OV7725 高速快门（`< 1/65 s`）不完全复位 1D 逆向补偿（`Drivers/BSP/OV7725/ov7725.c`、`Core/Src/c3m1_dng.c`、`Core/Src/c3m1_jpeg.c`、`Core/Src/main.c`）**：
  - 针对 OV7725 高速快门（`AEC < 350`，`< 1/65 s`）不完全复位导致的亮场景黄绿条带新增实测 1D 逆向补偿，覆盖 DNG、直出 JPEG、取景与 AWB，且 `>= 1/65 s` 保持逐位恒等零开销。
- **高感（`ISO 800–1600`）稳态黑电平校准与高感 CCM 彩噪抑制（`Core/Src/c3m1_jpeg.c`、`Core/Src/playback.c`）**：
  - 将 `c3m1_black_level_grbg12()` 在 `ISO 800`（`[37, 37, 39, 37]`）与 `ISO 1600`（`[50, 54, 58, 50]`）对齐稳态黑场基底，同时保持 `ISO 100`（`[25, 23, 23, 25]`）与 `ISO 3200`（`[95, 96, 75, 76]`）逐位不变且 `gain_x = 1..31` 严格单调；
  - 新增 `c3m1_ccm_from_wb_iso()` 高感 CCM 衰减（`ISO <= 400: 100%`、`ISO 800: 91%`、`ISO 1600: 73%`、`ISO 3200: 58%`，严格行和 `256`）覆盖直出 JPEG 与全部 DNG 回看路径，`ISO 1600` 暗光实拍暗部蓝雾下降 `-62%`~`-80%`（`B-G`: `+30.2 → +5.9..+11.5`）、暗部彩噪下降 `-44%`~`-70%`（`σ(B-G)` `-44%`~`-55%`，`σ(R-G)` `-70%`）。

### Changed
- **Q=96 YCbCr 4:2:2 超精细 JPEG 与编码管线深度提速（`Core/Src/c3m1_jpeg.c`、`Core/Src/c3m1_jdec.c`）**：
  - 默认直出 JPEG 升级为 **Q=96 YCbCr 4:2:2 Super Fine**，并支持 `16×8` 快速 DMA 回看解码；
  - 通过 `16×16` 超块畸变缓存（`46` 行环缓 + 尾部 `warp_tile_t`）、4 KB 直查 sRGB LUT、滑动 HA5/mm、3-pass 采样、紧凑对称 H5+V3 色度降噪、高感跳过 USM、逐位精确单守卫 Huffman 写入与融合 FDCT/Huffman 将 JPEG 存卡提速约 `600 ms+`，并将 App 最小栈警戒线上调至 `8 KB`。
- **文档更新（`docs/ov7725_experiments*.md`、`README*.md`、`docs/architecture*.md`）**：
  - 补充实验 8.4（热漂移 vs `VDD` 漂移验证）及实验 9 / 9.4 节（SpyderCheckr 24 双光源色卡标定与 ISO 800–1600 黑电平/CCM 验证）；同步更新 README 与架构文档中的 Q=96 4:2:2 JPEG 说明。

## [v0.2.1] - 2026-12-01

详细发布说明见 [docs/releases/v0.2.1_cn.md](./docs/releases/v0.2.1_cn.md)。

### Breaking Changes（不兼容变更）
- **与 `v0.2.0` Bootloader 不兼容（`C3BL ABI 1.0` → `2.0`）**：
  - 将 `C3M1_BL_ABI_MAJOR` 由 `1` 升级为 `2`，并调整 SRAM 三段布局（`BL_RAM` 由 `3,040 B` 扩至 `5,600 B`（`0x20000000..0x200015DF`）以常驻全局唯一 `_SEGGER_RTT` 控制块与 3 KB 环缓；`BL_MBOX` 由 `0x20000BE0` 移至 `0x200015E0`；`APP_RAM` 由 `0x20000C00` 移至 `0x20001600`，`58.5 KB`）；
  - **`v0.2.1` 的 App 升级包（`.c3fw`）无法在 `v0.2.0` Bootloader 上直接通过 SD 卡升级**（`v0.2.0` Bootloader 会在擦除 Flash 前安全拦截并提示 `BL ABI TOO OLD`）。从 `v0.2.0`（或 `v0.1.x`）升级必须先通过 SWD 整机刷入一次 **`c3m1_full_v0.2.1.hex`**（不触碰 `0x08070000` 快门计数页）。

### Added
- **Bootloader/App 共享 SEGGER RTT 传输层与 Bootloader 救砖 RTT 引擎（`C3BL ABI 2.0`）**：
  - 将全局唯一 `_SEGGER_RTT` 控制块（`0x20000044`）与零 stdio `ls` / `get` / `put` 文件传输引擎下沉至 Bootloader 并通过 `C3BL` 跳转表导出 9 项 RTT 服务指针（`rtt_init`、`rtt_has_data`、`rtt_read`、`rtt_flush_rx`、`rtt_write_nonblock`、`rtt_write_blocking`、`rtt_cmd_ls`、`rtt_cmd_get`、`rtt_cmd_put`），移除 App 重复 RTT 控制块及约 325 行重复文件传输代码（App Flash 净省 `3.0 KB`，栈余量增至 `12.4 KB`）；
  - 在 Bootloader 救砖模式（开机按住 `4X` 或 `APP CRC INVALID`）内置 SEGGER RTT 服务端，即使 App 损坏或缺失也可直接经 ST-Link SWD 执行 `ping`、`help`、`status`、`ls`、`get`、`put`、`flash`、`boot`；
  - `scripts/c3m1_swd.py` 新增 `push-fw --flash`、`flash`、`boot` 子命令（实机实测救砖态 `39.2 KB/s` 一键推送 + 原地刷写自动进 App，App 态共享引擎 `get` 实测 `81.0 KB/s`）；
  - 经多模型审查加固跨分区跳转与边界安全：幂等 `c3m1_rtt_init()`、挂载失败与跳转前无条件 `f_mount(NULL)` 清理、`300 B` `ls` 缓冲保底换行、8 字节对齐 `FILINFO`、严格 `get`/`put` 空路径/尾 `'/'`/`_swd.tmp` 防护、`ERR TOO_LONG` 超长命令拦截及 `HAL_Init()` 前的 App `C3BL` ABI 预检。

### Fixed
- **修复深度休眠状态下 SWD 烧录连接失败（`Makefile` / `BUILD_cn.md`）**：`make flash-stlink` 与 `make flash-app-stlink` 改为先以 `50 kHz` 接入并 `reset halt`，再提速至 `1000 kHz` 编程，彻底解决相机处于 `500 kHz` 深度休眠时 OpenOCD 接入失败的问题。

## [v0.2.0] - 2026-12-01

详细发布说明见 [docs/releases/v0.2.0_cn.md](./docs/releases/v0.2.0_cn.md)。

### Added
- **Bootloader + App 双分区架构与 SD 卡 `.c3fw` 自升级（`0x08000000` / `0x08010000`）**：
  - 将 STM32F103ZET6 512 KB Flash 拆分为 `64 KB` Bootloader（`0x08000000`，已用 `50.0 KB`，`0x08000200` 固定 `C3BL` 服务跳转表供 App 零冗余复用 FatFs、24 MHz 4-bit SDIO DMA2、ST7789V3 LCD 与字库）与 `384 KB` 可升级 App（`0x08010000`，已用 `181.8 KB`，`0x08010200` 嵌 `C3AP` CRC-32 元数据头），严格保护 `0x08070000` 持久 `ShutterCount` 快门计数扇区永不擦写；
  - 新增开机自动检测 `/CAYE_FW/c3m1_app.c3fw` 升级流程：内置电量门槛（`>= 3.45V`）、擦除前全包 IEEE CRC-32 预检、逐页写后回读校验、成功后自动改名 `.c3fw.done` 及按住 `4X` 开机救砖模式（`ASA` 返回 App）；
  - 新增统一 `Makefile` 与 `scripts/c3m1_pack_fw.py`，一键打包 `c3m1_full.{hex,bin}`、`c3m1_app.{hex,bin,c3fw}` 与 `c3m1_bootloader.hex`，取景器零性能回退（`1X 76 ms / 4X 94 ms`）。
- **SWD RTT 双向文件上传与一键推送升级包（`put` / `push-fw`）**：
  - 在 `c3m1_rtt.c` 中新增带流控的 RTT 下行上传通道（`1024 B` 下行环缓、`512 B` 分块、`_swd.tmp` 原子重命名与全链路 IEEE CRC-32 校验）及 `scripts/c3m1_swd.py put` / `push-fw` 子命令（实机实测 `37.9 KB/s`，免拔卡一键将 `.c3fw` 写入 `/CAYE_FW/c3m1_app.c3fw`）；
  - 经四模型审查加固上传路径校验、`f_close` 返回值检查、`_swd.tmp` 自删保护与异常路径 RX 环缓清空。
- **全仓库双语文档（英文默认 + `*_cn.md` 中文归档）**：
  - 将全部 26 份文档（README、BUILD、CHANGELOG、架构、实验记录、里程碑与全部 Release Notes）译为默认英文，并保留完整中文版本为 `*_cn.md` 且互加顶部语言切换栏。

### Changed
- **机内直出 JPEG 清晰度、高光滚降与色彩还原全面升级（`Core/Src/c3m1_jpeg.c`）**：
  - `INCAM DISTORT = ON` 畸变矫正路径由粗粒度 2 px 双线性/菱形绿采样升级为 **白平衡域 Hamilton-Adams 边缘定向 5×5 绿通道引导恒色调重采样**（无削顶 `s_wb_lut[4][256]` + `median4` 色差 + 局部 2×2 同通道 `[min, max]` 防色溢钳位），彩色与黑白（尤其是 `B&W RED`）分辨率大幅提升；
  - 彩色与黑白直出全链路新增 **ISO 自适应带噪点死区 3×3 高斯亮度采集锐化（USM）**（`s_usm_bot_y[640]` 跨 MCU 边界缓存、暗部保护与 `±22` 白边钳位），并在全部 ISO（`100–3200`）保持 5×5 高解析度解马赛克与保细节高感亮度降噪；
  - 新增 **保色相高光滚降 + 双通道饱和高光平滑归白**，并将线性 OV7725 CCM 校准为精确行和 256 的 `[312,-84,28; -28,324,-40; -16,-48,320]/256`，彻底消除暖光白平衡下眼神光青绿镶边与蓝瞳偏青绿现象；通过 160 组主机 ASan + UBSan 全组合测试（`0 OOB, 0 UB`）。

### Fixed
- **修复畸变彩色编码边缘步进负值左移 UB**：将 `jpeg_encode_bayer_vga_color` 在极端正枕形畸变（`+100`）下可能触发负数 `<< 8` 的计算改为精确整数乘法缩放（`* 2185L >> 7`）。

## [v0.1.18] - 2026-11-29

详细发布说明见 [docs/releases/v0.1.18.md](./docs/releases/v0.1.18_cn.md)。

### Added
- **免拔卡 SWD 照片导出与电脑直连模式（`SWD PC LINK` + `scripts/c3m1_swd.py`）**：
  - 新增零外部依赖、零硬件改动的 SEGGER RTT over ST-Link SWD 传输层（`Core/Inc/c3m1_rtt.h` / `Core/Src/c3m1_rtt.c`，静态缓冲仅 `2,248 B` `.bss`）；
  - 菜单倒数第二项（`EXIT MENU` 上方）新增独立模态界面 **`SWD PC LINK`**（实时显示时钟、电量、SD 状态与传输进度条，`ASA` 键随时退出，正常取景零开销，界面提醒 `NO 3.3V WIRE!`）；
  - 配套零依赖主机 Python 3 工具 `scripts/c3m1_swd.py`，支持 `status` / `ls` / `get` / `pull`（`--range` / `-r` / `--match` / `--skip-existing` 批量拉取 + 逐文件 CRC-32 校验），实机实测持续拉取 `74.1–75.9 KB/s`、`10` 文件（`2.21 MB`）CRC-32 100% 通过。
- **`DEBUG INFO` 新增单帧绘制耗时显示**：顶部调试窗同步展示 1 秒均值单帧绘制耗时（`xxF xxxms`），便于实机直观观测取景性能与 VSYNC 余量。

### Changed
- **取景器 `1X / 4X` 核心热路径大幅提速（`1X` 满载 `86 ms → 76 ms`，`4X` `103 ms → 94 ms`）**：
  - `vf_apply_focus_peaking()` 引入 100% 比特精确的 **4 像素 SWAR 平缓区快跳**（利用 6-bit `G6 ∈ [0..63]` 高 2 位恒 0 的性质做无借位/进位单字 4 像素同时判平，边缘词由 `vf_peak_slow4()` 精确处理），实机 `DWT->CYCCNT` 实测 `1X` 峰值耗时从 `10.82 ms` 降至 **`4.84 ms`**（`-55%`）；
  - 硬化低寄存器 Thumb-2 热循环：`fifo_read_r_320()`（APB2 写缓冲交错打包，`7.96 ms`）、`raw_demosaic_320_to_ring_vig_color()`（预乘 `7·g_q8` / `-3·g_q8` 零溢出 MLA 流水线）、`raw_demosaic_320_sampled()` 拆分 `vf_accumulate_row_stats()`（消除 `155` 次栈溢出）及 `vf_warp_row_1x()` 单行跨越 4 步二分与 Thumb-2 配对循环；
  - 实机满载（`6mm F1.6` `-0.072 / +1.15` + `INCAM DISTORT=ON` + `ANTI-ALIASING=ON` + 峰值/直方图/网格全开）`1X` 降至 **`76 ms`**（`DWT` `75.73 ms`，距 `88.89 ms` 4-VSYNC 台阶留出 **`~13 ms`** 余量，稳锁 `9–10 fps`），`4X` 降至 **`94 ms`**（`8–9 fps`），`.bss` 零增长。
- **GitHub Actions CI / Release 切换为 `macos-latest` Arm GNU Toolchain**：`.github/workflows/ci.yml` 与 `release.yml` 改用 `macos-latest` + `brew install --cask gcc-arm-embedded`（与本地实机测试一致的 Arm GNU Toolchain 15.3）及 `shasum -a 256`，消除 CI 与本地编译器的代码生成差异。
- **实机验证与工程归档补齐**：记录 `v0.1.17` 过夜 `6.22 h` `500 kHz / 20 Hz` 深度休眠实测、户外 `CDI01268`–`01272`（`ISO 320..3200`）高 ISO 白平衡实拍验收，并归档 `docs/milestones/v0.1.x.md`。

### Fixed
- **校准 `1X / 4X` 峰值对焦阈值并优化线条精细度**：改用 64 B Flash 亚线性 6-bit `G6` 噪声补偿表（`1X: 11..18 / 15..22`，`4X: 6..11 / 7..12`），解决 `1X` 峰值过淡与 `4X` 几乎不可见的问题；在 `1X` 抗锯齿模式下仅对垂直边缘 NMS 命中镜像到 `y1`，保持竖向发丝连贯而水平边缘维持锐利 1 px 细线。

## [v0.1.17] - 2026-11-29

详细发布说明见 [docs/releases/v0.1.17.md](./docs/releases/v0.1.17_cn.md)。

### Added
- **临时自动快门锁（`AUTO SHT LOCK`）**：菜单 `HDR MERGE` 上方新增不持久化开关 `AUTO SHT LOCK`（默认 `OFF`，不写入 `c3m1.cfg`）；开启后通过 `camera_effective_dial_pos()` 锁定全部拍摄与取景路径为 `AUTO` 快门、忽略物理快门旋钮（菜单与回看仍正常支持旋钮导航），底栏 `SA:` 以青色提示。
- **新增 `C3M1 4mm F2.1` 镜头预设 & 菜单右列拓宽**：标配镜头预设更名为 `C3M1 6mm F1.6`，新增 `C3M1 4mm F2.1`（`4mm / F2.1 / dist=0 / vig=0`，等效 `36mm`，兼容旧卡 `schema v19`）；`menu_draw_row()` 右列右对齐宽度上限由 `100 px` 扩宽至 `160 px`。
- **免焊刷写线图文教程与开关机供电接线说明（`BUILD.md`）**：新增免焊 MicroUSB 端子线 + 杜邦线 + ST-Link V2 完整接线指南（附 C3M1 实拍图），明确 `SW4` 关机 4 线供电 vs 开机 3 线防反灌接法，并补充 GitHub Release 预编译固件直接烧录步骤。

### Changed
- **开机插空卡与机内格式化保留当前内存配置**：运行时插入空白/配置损坏的 SD 卡或执行 `FORMAT SD` 后，自动保留并写回当前内存 `g_cfg`（不再重置为默认参数）。

### Fixed
- **根治高 ISO（`ISO 1600 / 3200`）低照度与高快门偏黄绿**：
  - 基于稳态全黑暗帧与暖光实拍复标定，将 12-bit 动态黑电平升级为 **4 通道 `GRBG` 分段模型 `c3m1_black_level_grbg12()`**（`ISO 100 → [25,23,23,25]`、`ISO 800 → [35,36,34,35]`、`ISO 1600 → [47,51,46,47]`、`ISO 3200 → [95,96,75,76]`），修正 `ISO 1600` 过扣并抵消 `ISO 3200`（`GAIN=0xFF`）全画面偶行（`G0/R`）相对奇行（`B/G1`）约 `+20 ADU` 暗电平分裂，全链路贯通取景器 LUT、AWB/AE、DNG `0xC61A`/缩略图、JPEG 3×3/5×5/畸变重采样、HDR 与 1X/4X 回放。
  - 将 `AUTO WB` 升级为**无偏有符号灰世界统计**：移除高 ISO 弱蓝光下产生噪声选择偏置的 `rl/gl/bl >= 8` 门限，对所有未过曝像元直接累加原始 12-bit 并在帧末一次性有符号扣黑（全黑自动冻结不漂移）；暖光蓝增益上限放宽至 `1152 (4.50×)`（回放解析上限放宽至 `1536`），并叠加 `g_exposure_dirty_frames == 0U && g_ae_settle_frames == 0U` 守卫消除切档与 AE 调增益瞬态抖动。

## [v0.1.16] - 2026-11-28

详细发布说明见 [docs/releases/v0.1.16.md](./docs/releases/v0.1.16_cn.md)。

### Added
- **全模态电源看门狗（开机设表 / 菜单 / 回看）与坏卡/无卡分级菜单**：`c3m1_power_service_modal()` 覆盖开机两页设表、主菜单及全部子弹窗、照片回看与删图弹窗，自动执行 `< 3.20V` 强制低电休眠与 `AUTO SLEEP` 息屏（开机设表休眠唤醒完整保留走时且不误写旧快照）；取消未挂载 SD 卡拒进菜单限制，插卡但未格式化/损坏时可进入菜单执行 `FORMAT SD`（先自动重初始化 SDIO）救卡，无卡时亦可查看 `SYSTEM INFO`、切换 `COUNTER FMT` 及临时调参（`RAM ONLY` 提示、不触碰 FatFs）。
- **两阶段超低功耗休眠（5 分钟后自动降入 500 kHz / 20 Hz 深度休眠）与休眠彻底关 SD**：进入休眠落盘配置后立即卸载 FatFs、发送 `CMD0` 使 SD 卡进入最低功耗 Idle 并 `MX_SDIO_SD_DeInit()`（关 `SDIO`/`DMA2` 时钟且 SDIO 引脚切 `ANALOG` 零漏电），休眠期间取消全部 SD 热插拔轮询，唤醒时统一 `sd_try_mount()` 自动刷新插拔/换卡状态并回写走时；同时停放 OV7725 数据线/`VSYNC`/拨盘引脚至 `ANALOG`、关断 OV7725 6× PLL（`COM4=0x01`）、门控关闭 `FSMC`/`DMA1`/`ADC1`/`USART1`/`AFIO` 与 `GPIOA/B/C/E/G` 时钟；前 **5 分钟**以 `1 MHz (HSI/8)` 保留丝滑呼吸灯，满 5 分钟后零闪烁自动降入 **`500 kHz (HSI/16)` + `20 Hz`（`0 ppm`）深度休眠**（每 4 s 单闪 50 ms、`1.25%` 占空比，较原 8 MHz / 4 kHz 呼吸灯休眠再省 ~15–25 mA 电池端电流，且每 60 s 巡检轻载电量 `< 3.30V` 时静默无缝转入亏电双闪休眠）。
- **4-bit SDIO 升级 `DMA2_Channel4` + 关闭 `HWFC` 并提频至 `24.0 MHz`（`4b6d48c`；独立屏幕压测工具留档于 `ea5c62c` / `5ea5156`）**：彻底解决原轮询模式与 STM32F103 ES0340 §2.8.1 `HWFC` 勘误在 18 MHz 下的读写失败，绕过 STM32F1 `HAL_DMA_IRQHandler` 遗留 `DMA_CCR_EN=1` 导致半双工写方向切换被硬件忽略的 HAL 缺陷，采用 `SDIO_IRQn (1,0)` / `DMA2_Channel4_5_IRQn (1,1)` 同抢占分级杜绝 `CMD12` 重入卡死，并补齐末块 `DCRCFAIL`/`DATAEND` 优先锁存、`RXACT` 超时判错、512 B 非对齐中转及 `FORMAT SD` 失败状态同步；`MX_SDIO_SD_Init()` 自动按 **`24 MHz (0x01) → 18 MHz (0x02) → 12 MHz (0x04) → 9 MHz (0x06)`** 阶梯执行双次多块 DMA 读取 + FNV-1a 校验降频，并在 `SYSTEM INFO` 新增 `SD BUS` 行直观展示当前速率与降频回退状态；实机三卡（SanDisk Ultra 16GB SDHC、TF 转接 Lexar GOLD 128GB UHS-II、Fanxiang K520 128GB UHS-II）热插拔多轮复测全档位 100% PASS，24 MHz 较 9 MHz 裸读提速 **+45%~+55%**、FatFs 读提速 **+34%~+46%**、FatFs 写提速 **+19%~+25%**（受 3.3V Default Speed 与 4 KB 短写提交延迟限制，实测持续写速 `~1.2–1.4 MB/s`，本身低于 C4 级别：已有正规老牌 C4/C6 卡即够用，新购最入门正规 C10/U1/A1 卡已彻底跑满，买 U3/V30/UHS-II 不会提速）。
- **生产态串口日志编译门控（`C3M1_DEBUG_LOG`）**：`Makefile` 新增 `DEBUG_LOG ?= 0`（默认关闭串口 TX 与 `printf`，省 `~6.6 KB` Flash、`huart1`/newlib 缓冲并消除阻塞毛刺；调试可随时 `make DEBUG_LOG=1` 一键恢复）。

### Changed
- **取景热路径、LCD 流式绘制与全屏半透明定格预览**：`raw_demosaic_1x1_to_buf` 改 2× 展开实现 **0 字节栈帧 / 0 寄存器溢出**（`-418 B` Flash）；`vf_chroma_vig_pack_rgb565` 改单寄存器 `g_q8` 消除内循环溢出；`lcd_show_char` 与 `lcd_draw_rectangle` 升级窗口流式 FSMC 写并修复 `y0 + size == 240` 底边截断；`ov7725_camera_refresh` 拆分为 3 个 `noinline` 子函数（`vf_render_1x_aa / 1x_raw / 4x`）；快门定格升级为全屏 `320×240` + 50% 半透明 `SAVE` 底栏与 3×3 构图线；顶部 HUD 扩宽至 `104 px` 防止大容量卡长模式标截断 `BW/BW+/BWR`。
- **HDR / JPEG / 回看性能与体验全面提速**：HDR Pass 1 升级 `4,096 B` 扇区对齐 + `256 B` carry 至 Pass 2（全片 `165 × 4,096 B` 零半扇区写）+ 免费水平 AA + Pass 2 复用空闲 `scratch` `5–8` 行对批读；JPEG 编码消除 `/ 15L` 除法、4 px 暗角步进并改单行 `cb_row/cr_row`（降栈 `-224 B`）；灰度 `640×480` JPEG 1X 回看补齐 4 行条带 DMA 快路径；回看扫描按 `(date_packed, num, variant)` 排序并按日期降序剪枝旧目录；菜单大跨度参数（光圈/畸变/暗角）支持快速拧动 5× 加速、未改值确认免写 SD 卡并全处补齐 `ASA` 长按退回；`FILINFO` 与 `c3m1_cfg` `FIL` 复用于 `work_buf` / `s_work_buf` 顶端（回看/配置降栈 `572–616 B`）；去重 `c3m1_dng.c` 静态表与 `c3m1_wb_gains_to_kelvin()`。

### Fixed
- **根治暖光 / `3200K` 高光青斑与 `B&W RED` 亮部封顶不足**：单帧 JPEG、取景 LUT 与 4X DNG 回看统一按 `min(wb_r, 256, wb_b)` 每帧一次归一白点（零热循环除法、`5500K/6500K` 逐位一致），饱和高光稳定达纯白 `RGB=(255,255,255)`。
- **修复 `H16` `BaselineExposure` 截断、包围快门时序与旧版 DNG 回看一致性**：`BaselineExposure` 钳位由 `±5.00 EV` 拓宽至 `±7.00 EV`，`H16` `ref_white` 锚定中帧 `ratio_q8[1]`；慢门 HDR/AEB 禁用首帧 `CLKRC` 切换并修正手动 `0 EV` 子帧 EXIF；HDR/AEB/JSR 与慢门路径完整传播 VSYNC 超时；单张存盘改为写完并 `f_close` 成功后再提交快门计数，失败自动 `f_unlink` 清除残档；低电休眠回电切普通休眠唤醒后强制重挂防换卡残留；峰值对焦垂直阈值对称化；旧版无缩略图 DNG 1X/INFO 回看同步支持黑白影调与 16-bit HDR 映射。

## [v0.1.15] - 2026-11-28

详细发布说明见 [docs/releases/v0.1.15.md](./docs/releases/v0.1.15_cn.md)。

### Added
- **全链路机内黑白胶片模式（`COLOR MODE`，`schema v19` 复用最后 1 B 保持 48 B、0 B `.bss` 增长）**：菜单第 1 项新增 `COLOR MODE`（`COLOR / B&W / B&W HI / B&W RED`），`FILE FORMAT` 顺延至第 3 项；取景器采用 64 级严格中性 RGB565 胶片 S 曲线查表（零偏绿、保留彩色对焦峰值与后台 AWB/AE，左上角叠加 `BW/BW+/BWR`）；直出 JPEG 跳过彩色 CCM、线性光正权重混色并编码标准单通道灰度 Baseline JPEG（`SOF0 Nf=1`，S 曲线前执行保颗粒柔和亮度 NR）；DNG 保持 100% 无损彩色 Bayer RAW 并写 IFD0 `0x010E` 影调标记与黑白嵌入缩略图，回看 1X/4X 自动按单文件还原对应黑白影调与单通道高感降噪。
- **内部 Flash 快门计数页（`0x08070000`）磨损均衡与 `COUNTER FMT` 菜单开关**：支持原厂单槽（`STOCK`）与 1,022 槽顺序追加写（`WEAR-LVL`，页尾 `"C3WL"` 魔数自动识别，寿命 > 1,000 万次，翻页先写 `slot[0]` 再写魔数防断电丢计数）热切换；`STOCK → WEAR-LVL` 零擦除原地升级、`WEAR-LVL → STOCK` 还原 100% 原厂单槽布局；移除 `stmflash.c` 中 `g_flashbuf[1024]` 净省 **`2,048 B` `.bss`**，补充全路径 `HAL_FLASH_*` 返回值校验、即时回读验证与 `0xFFFF` 空槽哨兵防护，`SYSTEM INFO` 同步显示格式与已用槽位。
- **亏电休眠 60 Hz 走时与回电 `≥ 25%` 自动切回普通休眠**：亏电休眠改用 8 MHz HSI + 60 Hz `TIM6`（`+10 ppm`）驱动双闪并持续推进软件时钟（期间不做 SD 热插拔检测，交由切入普通休眠后再监测）；每 3 s 以 `~1.1 ms` 零 PLL 8 MHz HSI ADC 采样（`adc_battery_sample_hsi8_mv()`）巡检轻载电量，连续 2 次（6 s）达到 **`≥ 25%`** 即在息屏状态下零闪烁、零递归无缝切回普通呼吸灯休眠（覆盖开机、运行与唤醒全部 3 个入口）。

### Changed
- **休眠轻载电量曲线分段实测重标定（实验五增补至 24 组稳定工作→休眠数据对）**：实测确认高电端（`≥ 3.91V`）与低电端（`≤ 3.45V`）压差为 `+50 mV`、中段放电平台（`3.50–3.84V`）稳定收窄为 `+30 mV`；将 `adc_mv_to_percent_light()` 由固定扣减 `50 mV` 升级为 11 点分段轻载曲线（`3300 / 3430 / 3530 / 3580 / 3620 / 3660 / 3710 / 3770 / 3850 / 3960 / 4050 mV`），消除中段休眠速览 `-3%~-5%` 偏低跳变，全段实测误差 `≤ ±1%`（中位 `0%`）。
- **取景与全屏回看底栏通透化、去顶线与 3×3 构图线全屏贯通**：取景底栏（`y = 220..239`）与全屏回看（1X `CLEAN`/`CLIP`、4X `ZOOM`，含 DNG 18-bit RGB666 与 JPEG RGB565 全路径）统一升级为全屏 `320×240` + **50% 半透明暗底**内联叠加（移除顶部分割横线，1X 抗锯齿覆盖底栏 20 px、回看底栏提示字提亮至浅银 `0xD69A` 保可读，复用 `s_osd_bar_buf` 保持 **0 B `.bss` 增长且峰值栈严守 `< 6 KB`**）；取景 `3×3` 九宫格竖线延伸至屏幕最底端 `y = 239` 并先绘于底栏之下实现自然半透明遮盖。
- **标配 `6mm F1.6` 镜头预设暗角定标（实验 7）**：经白屏垫纸漫射全对焦行程平场测试及叠合 `WarpRectilinear (-0.072)` 验证，将 `6mm F1.6` 预设的 `.vignette` 由 `0` 更新为 **`23`（`+1.15`）**。
- **1X 实时取景融合 64 级暗角优化（回收 `1,568 B` `.bss`）**：将暗角增益直接代数融合进解马赛克 `vf_chroma_vig_pack_rgb565`（单周期 `MUL` + `USAT ASR`）与黑白 S 曲线前缩放，彻底移除第二遍 `vf_apply_vig_row_be/le` 后处理与 `1.5 KB` 暗角查表；实机验证 `LENS VIG = +1.15` 下 1X 取景由 `8 fps` 恢复至 **`9–10 fps`**，且暗角过渡由 16 档提升至 64 级。

## [v0.1.14] - 2026-11-27

详细发布说明见 [docs/releases/v0.1.14.md](./docs/releases/v0.1.14_cn.md)。

### Added
- **统一抗锯齿管线（`schema v18`，48 B 无损迁移，`ANTI-ALIASING` 默认 `ON`）**：1X 实时监看与快门定格预览在 `INCAM DISTORT = OFF / ON` 两条路径上统一启用 U1 行间 50/50 混色（峰值对焦仅叠于 `y0` 保持 1 px 锐线）；DNG `160×120` IFD0 缩略图升级 `4×4` 线性光全区域盒式下采样；直出 VGA JPEG 常规路径升级 `20` 行滑动条带 + Malvar-He-Cutler 5×5 梯度修正解马赛克，显著消除斜线拉链锯齿与红蓝彩边。
- **直出 JPEG 三级 ISO 自适应高感降噪（`HIGH ISO NR` 默认 `ON`，0 B `.bss` 增长）**：覆盖畸变矫正开/关全路径，纯整数零除法零软浮点；`ISO ≤ 200`（100/125/160/200）或关闭时 100% 旁路（逐字节一致）；`ISO 250–320` 仅轻度色度联合双边；`ISO 400–640` 优先画质保留 Malvar 5×5 解马赛克并叠加 8-bit Gamma 域热/冷像素剔除 + 查表色度/暗部增强亮度双边 + 融合 DCT AC 柔缩；`ISO 800–3200` 切换平滑 3×3 双线性并随 ISO 渐进加强。
- **DNG 回看机内高感降噪（受 `HIGH ISO NR` 与 DNG EXIF `ISO` 控制，不改动磁盘 DNG）**：复用共享 `scratch` 尾部实现 `1X` 缩略图 3×3 联合双边与 `4X` 1:1 放大（畸变/非畸变、8-bit/16-bit HDR 全覆盖）8-bit 热像素剔除 + 2×2 5-tap 色度联合双边 + 3-tap 暗部增强亮度双边，全程保持 18-bit RGB666 + 2×2 抖动 DMA1 输出。

### Changed
- **1X 监看全组合稳跑 `9–10 fps` 与回看热路径提速**：以 Thumb-2 `LDRD/STRD` 8 像素展开重写 `vf_avg_row_be()`（~2.99 ms/110 行）、`scratch` 第 3 槽 `peak_g[2]` 实现 `y0` 原地零 `memcpy` DMA，配合 `vf_warp_row_1x()` 11 节点水平对称与 0 栈溢出 4 px 循环（`-648 B` Flash、省 `~4 ms`），实机验证 `INCAM DISTORT (ON/OFF) × ANTI-ALIASING (ON/OFF)` 全部 4 种组合均稳跑 **`9–10 fps`**（`4X` 维持 `8 fps`）；DNG 4X 回看内联 `cam12→sRGB8`、`pb_chroma_row_t` 连续排布、单周期 `__SSAT`/`__USAT` 融合 RGB666 抖动并恢复 8-bit 畸变 16 行批量读卡。
- **链接脚本栈下限加固**：`STM32F103ZETX_FLASH.ld` `_Min_Stack_Size` 由 `0x1000`（4 KB）提升至 `0x1800`（6 KB），实测 JPEG/回看全链路峰值栈均严守 6 KB 红线以内。

## [v0.1.13] - 2026-11-27

详细发布说明见 [docs/releases/v0.1.13.md](./docs/releases/v0.1.13_cn.md)。

### Added
- **全链路机内镜头矫正与 `LENS PROFILE` 预设（`schema v16/v17`，48 B 无损迁移）**：新增 `LENS PROFILE`（`UNKNOWN` / `6mm F1.6`，自动填充参数并写 EXIF `LensModel`）与 `INCAM DISTORT` 开关（默认 `OFF` 仅写 DNG `OpcodeList3`；开启后同步驱动 1X 实时监看、快门定格预览帧、直出 VGA JPEG 单遍双线性采样与 DNG/HDR 嵌入缩略图）；DNG 回看 `4X` 放大直接从文件自身 SubIFD `OpcodeList3 (0xC74E)` 纯整数解析 `FixVignetteRadial` + `WarpRectilinear`，以 35 行水平裁剪环形缓存实时还原 8-bit 与 16-bit HDR DNG 的畸变和暗角。
- **运行态 `DRIVE MODE`（`SINGLE / BURST / AEB 3F`）**：支持按住快门连续连拍与免倒计时 3 张独立 `0EV / -2EV / +2EV` 包围曝光。

### Changed
- **取景器、存卡、回放与 Flash/栈第一梯队性能优化**：
  - 严守 AL422B 非并发帧锁（`g_vsync_state == 2`）下完成纯软件热循环提速（16 段径向暗角 LUT、小端 `vf_ring` + `-O3` 行指针外提 `vf_warp_row_1x`、4X 4B 对齐 `s_raw_row_buf[648]` + 4× 展开 `fifo_read_bytes` + 32-bit `raw_demosaic_1x1_to_buf`、默认关闭 1 Hz 阻塞串口打印），非零暗角下实测稳跑 **`1X 9–10 fps / 4X 8 fps`** 且全程零错色；
  - VGA JPEG 编码器全文件 `-O2` + 自然序 Q16 倒数量化表（0 除法）+ `__builtin_clz` + 全内联；DNG Pass 1 按 `4,096 B` 对齐切分 + Pass 2 借用 `s_bayer_strip` 按 `30,720 B` 批量落盘（`DNG+JPG` 单拍由 `5–6 s` 降至稳定 **`5 s`**）；
  - 回放升级 `c3m1_jdec` `-O2` + `2048 B` `inbuf` + `stream_getc` 内联快路径、640×480 JPEG `320×8` 条带 DMA、DNG 1X/INFO/4X 批量读 + 18-bit RGB666 DMA1 双缓冲、以及 JSR 目录单遍 `f_opendir/f_readdir` 扫描；
  - 移除未用 `asc2_3216`（`-6 KB` Flash）、纯整数 IEEE-754 编解码清零 `__aeabi_d*/f*` 软浮点库、`hsram1` 局部化（`-72 B .bss`）、HDR `FIL tf[3]` 挪至 `scratch` 尾部（`-1,776 B` 峰值栈）。
- **低时滞快门与电量曲线对齐**：`KEYSHOT` 改前沿瞬时触发 + 渲染中段早退，按下快门先绘精确锁存定格帧再写卡；工作态电量 `0%` 对齐 `3.25V`（`3.25–4.00V`），休眠轻载曲线统一 `+50 mV` 偏移（`3.30–4.05V`）。

### Fixed
- **根除 AL422B 边写边读偶发蓝色错色**：对照 `AL422B.pdf` 与主板原理图确认 `/RE` 接地、128 B 缓存与 `C34 = 1 µF` 硬件约束，关闭 RWW 恢复严格 `g_vsync_state == 2` 锁帧后错色 100% 消失。
- **四模型交叉代码审计全量加固**：修复 `BOOT CLOCK = OFF` 与热插卡时钟恢复、`c3m1_cfg_load` 纯只读 + 低电禁写修复、`c3m1_jdec` `DRI/RSTm` 与 IDCT 中间溢出防护、`SD_DATATIMEOUT = 2000 ms` + `HAL_GetTick()` 超时、VSYNC 原子状态机与 `SENSOR TIMEOUT!` 保护、`TIM6` 按需启停、`USART1` 纯 TX 防悬空 RX、链接脚本 `448 KB` Flash 边界保护、以及 4X 畸变环形缓存防超前驱逐与外部畸形 DNG 边界校验。

## [v0.1.12] - 2026-11-27

详细发布说明见 [docs/releases/v0.1.12.md](./docs/releases/v0.1.12_cn.md)。

### Added
- **真 16-bit 4 帧机内 HDR（`16B 4F`）与 `DEL HDR BRK`**：`HDR MERGE` 新增 `16B 4F`（`-3/-1/+1/+3 EV`，总跨度 64×，实测动态范围达 `14.13–14.60 EV`）；菜单新增 `DEL HDR BRK`（默认 `OFF`），开启后在 HDR / JSR+HDR 全部拍完合成完毕后自动删除 `_0.._3` 包围单帧。
- **`JSR BURST` 三脚架超分连拍与回看整组支持**：新增运行态 `JSR BURST`（`OFF / 7F / 14F / 30F`，不写配置），与 `HDR MERGE` 正交组合归档至 `CDIxxxxx_7/_14/_30/`，拍完亮帧弹窗引导拍摄同参数匹配黑场 `CDIyyyyy_dark.dng`；回看自动折叠每个 JSR 目录为 1 条，支持品红类型标签、`INFO` 亮帧/黑场/体积统计与 `DELETE JSR SET?` 整组删除。
- **镜头焦距 / 光圈 EXIF 与 DNG 1.4 `OpcodeList3` 镜头矫正（`schema v15`，44 B 无损迁移 v10–v14）**：新增 `LENS FOCAL`（`OFF`、`4mm~500mm` 39 档原始标称，默认 `6mm`，EXIF 写 `0x920A` + 官方 `9×` `0xA405`）、`LENS APERTURE`（`F0~F32.0` 步进 `0.1`，默认 `F0`，EXIF 始终写 `0x829D` 含 `F0 → 0/1`）、`LENS DIST`（`-0.200~+0.200` 步进 `0.002`，写入标准 `OpcodeList3 (0xC74E)` `WarpRectilinear` 及 4:3 最大内接无黑边 `maxfov` 缩放，C3M1 原装镜头甜点 `-0.072`）与 `LENS VIG`（`0~+2.50` 步进 `0.05`，写入 `FixVignetteRadial` 并同步补偿直出 JPEG 与 DNG 缩略图线性域）；回看 `INFO` 页同步展示光圈与原始/等效焦距。
- **工作态 / 休眠轻载双电量曲线**：基于 9 组实测压差标定工作曲线 `3.20–4.00V` 与休眠速览专属轻载曲线 `3.30–4.05V`，消除工作态与休眠速览间的百分比及颜色跳变。

### Changed
- **实验文档完善**：在 `docs/ov7725_experiments.md` 补齐实验三至实验六（HDR 动态范围、LCD 撕裂、双电量曲线、镜头畸变标定与 `maxfov` 对比），并清晰标注 `[实测]` / `[脚本统计]` / `[估算/理论]` 来源。

## [v0.1.11] - 2026-11-26

详细发布说明见 [docs/releases/v0.1.11.md](./docs/releases/v0.1.11_cn.md)。

### Added
- **机内 12-bit / 14-bit 多帧流式 HDR 合成（`HDR MERGE`）**：菜单新增运行态 `HDR MERGE`（`OFF / 12B 2F / 14B 3F`，默认 `OFF`，不写配置），三脚架 3 秒可取消自拍倒计时，全程锁定当前 ISO 纯快门包围并保留同组单帧 `_0/_1[/_2].dng` 与合成片 `_hdr.dng`，快门计数按实际曝光帧数累加（`2F +2`、`3F +3`）。
- **DNG / JPEG 完整 EXIF 曝光参数写入与回看 `INFO` 展示**：统一写入 `ExifIFD`（快门 `ExposureTime`、`ISOSpeedRatings`、`ExposureBiasValue`、`DateTimeOriginal/Digitized`），HDR 单帧 `_0/_1/_2` 自动叠加实际包围 EV 偏移；回看 `INFO` 页新增 `EXP` 行显示快门、ISO、EV 与白平衡色温。
- **回看跳过 HDR 包围单帧（`PB SKIP BRK`，`schema v11`）**：菜单 `BOOT CLOCK` 下方新增持久化开关（默认 `OFF`，无损兼容旧 `schema v10` 配置），开启后若同组存在 `_hdr` 则回看直接跳过 `_0/_1/_2`。
- **左上角剩余张数 / 拍摄模式透明 HUD 与新版色彩管线**：左上角内联叠加剩余可拍张数（`>99999` 5 位封顶）与拍摄模式（`DNG / D+J / JPG / H12 / H14`），快门计数移至 `DEBUG INFO`（`FPS:` / `SHT:` 双行对齐）；升级 Filmic S-Curve LUT、取景饱和度增益与鲜明 OV7725 CCM。
- **`< 3.20V` 低电强制休眠、带载电量曲线与休眠电量速览**：开机/运行/休眠唤醒三入口拦截 `< 3.20V` 低电并弹出 15 s 提示（`SWITCH OFF TO CHARGE`），息屏后 `LED1` 每 3 s 短双闪提示电源未断、按任意顶键复显 5 s 最轻载实时电压；百分比按 C3M1 ~400 mA 带载曲线标定为 `3.20V (0%) ~ 4.00V (100%)`（黄警对齐 `3.52V ≈ 25%`）；普通休眠按非唤醒键（`SHOT / 4X / 过片扳手`）在右下角显示最轻载电压与百分比 `3 s`（按 `ASA` 秒醒）。

### Changed
- **回看删图交互统一**：1X 全图与 4X 放大视图均改用过片扳手短拨触发删图确认弹窗。
- **文档补充**：`README.md` 与 `docs/architecture.md` 补充 TP4056 休眠充电安全分析、HDR 恒定 ISO 包围与 OV7725 时序要点、以及四档低电保护与带载电量标定说明。

### Fixed
- **根治 `4X` 放大下波轮锁死与按键漏触发**：在取景渲染循环每 16 行中段轮询顶板按键与 BCD 波轮（`~9–11 ms` 周期）并将 `DIAL_STALE_GAP_MS` 放宽至 `250 ms`。
- **修复 HDR 多项硬件与色彩缺陷**：修复 OV7725 向上增曝光 510 行过渡帧过曝、`DM_LN` 哑行提前锁存截断、以及白平衡高光未钳位导致的 HDR 1X/4X 回看过曝偏色与直方图未顶头问题。
- **修复低电菜单提示与休眠速览残影**：亏电阻止保存配置时菜单底栏改显红色 `LOW BAT`（不再误报 `SD ERR`）；`lcd_sleep_enter()` 进入 `SLPIN` 前先清黑 GRAM 且速览亮背光前等待 1 帧刷新，消除休眠首次速览的旧取景画面残影。

## [v0.1.10] - 2026-11-26

详细发布说明见 [docs/releases/v0.1.10.md](./docs/releases/v0.1.10_cn.md)。

### Added
- **回看 `1X` 短按快门三态循环与索尼风格 `INFO` 详情页**：短按快门在「纯净 `1X` → `CLIP` 溢出标注 → `INFO` 详细信息」间循环切换；`INFO` 页左上角显示带红/蓝 `CLIP` 斜纹的 `160×120` 缩略图，右侧叠排 `Y / R / G / B` 四通道 64 档直方图（含网格线与边缘溢出提示），下方显示目录文件名、格式、EXIF/文件系统时间、分辨率/位深与白平衡色温、文件大小以及实时高光/暗部溢出占比与平均亮度。
- **照片按 8 位日期子目录（`CAYE_CAM/YYYYMMDD/`）存储与回看**：拍照按当前软件时钟自动建目录归档（`DNG+JPG` 同帧共享同一日期），回看自动跨日期子目录扫描并向下兼容旧版 `CAYE_CAM/` 根目录照片（索引容量 800 张，删空自动清理空日期目录）。

### Fixed
- **根治 16 档 BCD 波轮回看翻页跳两张与乱序**：`key.c` 改用单脚分时下拉采样消除 `R10=10k` 与四脚内部 `40k` 下拉在高位档（`7/11/13/14/15`）造成的电平跌落，并将消抖升级为 `55 ms` + 连续 `≥ 3` 次采样及渲染后自动重置窗口。
- **回看交互与边界加固**：`1X` 退回看及删图取消弹窗同步支持长按事件；`DNG+JPG` 部分删图失败仅清除成功侧标志位并提示 `PARTIAL DELETE!`；严格校验 EXIF `DateTime` 数字位以正确触发 FatFs 时间回退；`DNG+JPG` 中 `.dng` 损坏时自动回退显示 `.jpg`；开机设时消抖余量增至 `90 ms`；链接脚本 `_Min_Stack_Size` 提升至 `0x1000`。

## [v0.1.9] - 2026-11-26

详细发布说明见 [docs/releases/v0.1.9.md](./docs/releases/v0.1.9_cn.md)。

### Added
- **回看 1X 过曝 / 过暗区域标注与 4X 过片手柄快捷退出**：回看 1X 全图（新 DNG 缩略图、老 DNG 解拜耳、纯 JPEG）以 45° 红斜纹标注过曝（`RGB ≥ 250`）、蓝斜纹标注死黑欠曝（`RGB ≤ 4`），4X 1:1 放大时不显示叠加；4X 放大态支持直接拨动过片手柄退出回看返回取景。
- **`README.md` 补充软件时间系统原理章节**：完整说明开屏构建时间、两页式开机设时、休眠走时与长按 `ASA` 休眠落盘时间流程。

### Fixed
- **跨版本升级保留 SD 卡用户配置**：`c3m1.cfg` 加载移除 `fw_major/minor/patch` 强一致拒载，只要 `schema_ver`（`v10`）与 CRC-32/字段范围合法即完整保留用户配置与保存时间。
- **修复开机设时年份偶发自跳**：`SET DATE (1/2)` 先执行 `key_init_state()` 与 50 ms BCD 拨盘消抖后再锁存初始拨盘位置。
- **修复慢门 `AUTO` 预览亮度脱节**：`MIN AUTO SHT` 低于 `1/50s`（`auto_aec > 500`）时在预览叠加 `GAIN` + 数字 LUT 补偿，消除暗光 AE 跑飞与成片过曝。
- **加固休眠唤醒、编解码器与 SDIO 边界**：唤醒前置 `HAL_ResumeTick()` 并检测休眠期 SD 拔/换卡；修复 `c3m1_jdec` Huffman Kraft 越界与非 `1×1` 灰度 MCU、DNG 解析 `uint32_t` 溢出与 `1×N` 下溢、小图放大迷你框越界、`c3m1_jpeg` `io_err` 短路、`sd_diskio` 拔卡快退及 `sdio` 死循环隐患。

## [v0.1.8] - 2026-11-26

详细发布说明见 [docs/releases/v0.1.8.md](./docs/releases/v0.1.8_cn.md)。

### Added
- **软件时钟系统与两页式开机设时（`BOOT CLOCK`）**：开屏动画版本号后显示完整构建时间（`YYYY-MM-DD HH:MM:SS`）；菜单新增 `BOOT CLOCK`（`ON / OFF`，默认 `ON`），开启后每次开机分两页设定年月日（4 位年）与时分秒（波轮调数、快门确认下一项、`4X` 返回上一项，首次取构建时间、后续取 SD 卡保存时间，关闭时按构建时间运行）；实时驱动 FatFs `get_fattime()`、DNG `DateTime` 及直出 JPEG EXIF `APP1`，并在开机确认、拍照后、进出休眠与配置保存时自动持久化至 SD 卡（休眠期间同步按秒计时）。
- **低功耗呼吸灯休眠（`AUTO SLEEP`）与手动休眠**：菜单新增 `AUTO SLEEP`（`5M / 10M / 15M / 20M / 25M / OFF`，默认 `10M`）；休眠时关闭背光、ST7789（`SLPIN`）、OV7725（软休眠）、`ADC1` 与 HSE/PLL 降频至 8 MHz HSI + `__WFI()`，以 100 Hz Gamma 2.0 PWM 驱动 `LED1` 做 3 秒周期呼吸灯；短按 `ASA` 秒醒并自动吞掉唤醒按键。
- **硬件电源树文档**：在 `README.md` 与 `docs/architecture.md`（§3.10）详细记录主板无法真断电软关机的硬件原因与休眠关机操作建议。

### Changed
- **顶板长按交互重映射**：长按 `4X`（≥ 600 ms）改为进入菜单，长按 `ASA`（≥ 600 ms）改为手动进入休眠并保存当前时间（方便拨断物理开关 `SW4` 前落盘时间）。
- **曝光补偿收敛为精确 `±2.0EV`**：`EXP COMP` 调整为 `-2.0EV ~ +2.0EV`（13 档 `1/3 EV`，弹窗标尺改为宽距 `-2..0..+2`），与 OV7725 相对 18% 中灰 `+2.43 EV` 的真实上限严格一致。
- **配置结构升级 `schema v10`（40 B）**：新增持久化 `auto_sleep`、`boot_clock` 与 `saved_epoch`。

## [v0.1.7] - 2026-11-26

详细发布说明见 [docs/releases/v0.1.7.md](./docs/releases/v0.1.7_cn.md)。

### Added
- **全屏 4:3 无裁切取景（`320×240`）与半透明内联 HUD**：取景覆盖全部 480 行 RAW，底部 20 px 区域改为 25% 压暗半透明随行合成（零闪烁），`4X` 放大与 `GRID 3X3` 水平线同步居中校准。
- **三种测光模式（`METER MODE`）与中心测光取景框**：菜单 `EXP COMP` 下方新增 `METER MODE`（`STD / CENTER / ETTR`，`schema v7`）；`CENTER` 采用中央 6× 权重（中心占比 67%，取消全局高光拉低钳制）并在画面叠加 75% 亮白四角框与中心十字指示；`ETTR` 以第 98 百分位高光为目标向右曝光。
- **回看 18-bit RGB666 满宽显示与快速 DNG 放大**：回看切换至 ST7789V3 `COLMOD=0x66` + 2×2 Bayer 有序抖动并铺满 `320 px` 全宽，新 DNG 预览图无除法 2× 缩放，DNG 1:1 放大改用无分支快速 8-bit 路径。

### Fixed
- **P 档 AE 收敛提速与 `ETTR` 过曝回拉修复**：改用事件驱动 1 帧稳定等待、大偏差 `±2.0 EV`/步快速收敛，并基于过曝像素比例加速 `ETTR` 过曝回拉。
- **手动快门切回 `AUTO`（如 `1/8000s → AUTO`）过冲修复**：切入 `AUTO` 快门/ISO 时按当前等效物理曝光量无缝映射至 P 曲线，且 AE 等待切档后的 2 帧脏帧排空，彻底消除切档爆白与快门冲顶回落。
- **构建零警告**：新增 `-Wl,--no-warn-rwx-segments` 消除 GCC 15 链接器 RWX 段提示，实现 0 编译警告 + 0 链接警告。

## [v0.1.6] - 2026-11-25

详细发布说明见 [docs/releases/v0.1.6.md](./docs/releases/v0.1.6_cn.md)。

### Added
- **机内照片回看（Playback）与 1:1 放大平移**：过片扳手（`FILMKEY/PF10`）支持短拨上弦 / 长按 ≥ 600 ms 进入回看（永远从最新一张开始，自动合并同编号 `DNG+JPG`，复用 `11.3 KB` 条带缓冲实现 `.bss` 零新增）；1X 态支持波轮循环翻页、优先 65 ms 极速显示 DNG 嵌入 `160×120` 预览图、自动兼容历史无预览老 DNG 与纯 Baseline JPEG（内置纯整数流式 `c3m1_jdec` 解码器）；`4X` 进入 1:1 像素放大（DNG 直解全尺寸 Bayer RAW，JPG 按 ROI 跳过解码，右上角带迷你视口框，波轮上下 / `ASA` 左 / 快门右平移，再按 `4X` 退回 1X）；1X 态短按 `ASA` 弹出二次确认删图窗（同步删除同名 `.DNG` 与 `.JPG`），短拨过片扳手退出回看。
- **底部状态栏 0.1 EV 实时测光表**：基于每帧线性光均值按纯整数 `log2(eff_g / 46)` 在 ISO 与白平衡之间实时显示 `-5.0EV ~ +3.0EV` 曝光偏差（手动 M 档与自动档均生效，白/黄/红/青多色状态提示）。
- **±3 EV（1/3 EV 步进）曝光补偿（`EXP COMP`）**：菜单第 3 项新增 `EXP COMP`（`-3.0EV ~ +3.0EV` 共 19 档），按快门弹出微单风格 `-3..0..+3` 刻度标尺窗（波轮左右微调、`4X` 一键归零、快门保存、`ASA` 取消），直接驱动 Q4 精度软件闭环 AE。
- **调试信息开关（`DEBUG INFO`）与独立 FPS 徽标**：菜单 `FORMAT SD` 与 `SYSTEM INFO` 之间新增 `DEBUG INFO`（`OFF / ON`，默认 `OFF`），将帧率移出底栏；开启后在直方图正上方内联零闪烁显示完整 `FPS: xx`。
- **配置结构 `schema v6`**：`0:CAYE_CFG/c3m1.cfg` 保持 32 字节定长，新增持久化 `debug_info` 与 `ev_comp`。

### Fixed
- **底栏高速自动快门截断修复**：扩宽底栏快门字段至 10 字符（60 px），完整显示 `SA:1/23000` / `SA:1/11500` 并重排 320 px 状态栏间距。
- **SD 热插卡配置保护加固**：热插卡挂载前暂停 OV7725 FIFO 写入以防中断干扰 SDIO，并区分 `CFG_LOAD_IO_ERR`（自动延时重试一次，读错时绝不覆写卡内原有有效配置）。

## [v0.1.5] - 2026-11-25

详细发布说明见 [docs/releases/v0.1.5.md](./docs/releases/v0.1.5_cn.md)。

### Added
- **DNG 嵌入预览图（`IFD0` + `SubIFD`）**：遵循标准 DNG 1.4 规范在 `IFD0` 写入 `160×120` 校准 sRGB 缩略图（~57.6 KB，复用写卡缓冲零额外 RAM），`SubIFD` 保持全尺寸 `644×480` 8-bit 自动线性化 Bayer RAW，兼容 macOS 访达预览、Adobe Camera Raw 及后续机内快速回看。
- **纯整数流式 VGA Baseline JPEG 直出与同帧双出（`FILE FORMAT`）**：新增无浮点条带编码器（`18×644 B` 行带 3×3 双线性去马赛克 + 12-bit 线性扣黑 + 3×3 色彩矩阵 + IJG 整数 DCT，输出 `640×480` YCbCr 4:2:0 Q90 JPEG）；菜单新增首项 `FILE FORMAT`（`DNG` / `DNG+JPG` / `JPG`，默认 `DNG`），`DNG+JPG` 复用 AL422B `/RRST` 实现严格同帧双出。
- **白平衡预设（`WHITE BAL`）与底栏实时色温显示**：菜单第二项新增 `WHITE BAL`（按色温升序排列：`AUTO` / `3200K` 灯光卷 / `5500K` 普通胶片 / `6500K` 日光卷，默认 `AUTO`），同步作用于取景、DNG `AsShotNeutral` 与直出 JPEG；底部状态栏第三项新增实时白平衡色温显示（自动模式白字 `A5500K`，固定色温黄字 `3200K`/`5500K`/`6500K`）。
- **自动 ISO 上限扩展至 `3200`（`MAX AUTO ISO`）**：新增 `3200` 档位（对应 OV7725 硬件最高 `31×` 增益），底栏自动 ISO 1/3 档读数同步扩展至 `3200`。
- **配置结构 `schema v4`**：`0:CAYE_CFG/c3m1.cfg` 保持 32 字节定长，新增持久化 `save_mode` 与 `wb_mode`。

### Fixed
- **统一 OV7725 DNG 与直出 JPEG 色彩管线**：修正原厂倒置的 DNG `ColorMatrix1`，改用经 Bradford 色适应校准的 `D65` `ColorMatrix1` + 动态写入 `AsShotNeutral (0xC628)`，并与 JPEG 编码器 3×3 CCM 严格对应，使 Adobe Camera Raw「原照设置」与机内直出 JPEG 白平衡及色彩高度一致。

## [v0.1.4] - 2026-11-25

详细发布说明见 [docs/releases/v0.1.4.md](./docs/releases/v0.1.4_cn.md)。

### Added
- **索尼微单风格常驻 1px 峰值对焦（`PEAK COLOR`）**：永远开启，菜单支持 `RED / YELLOW / WHITE / BLUE` 选色与色块预览；采用水平 1px NMS 细丝 + 随 ISO 自适应阈值 + `s_lut_g6` 双行乒乓零拷贝加速，`1X` / `4X` 均生效。
- **64 档实时迷你直方图（`HISTOGRAM`）**：菜单可开关，右下角内联渲染 `66×26 px` 暗底直方图与 1/4 刻度线，完整覆盖 `0..63` 满量程亮度，高光截断 >2% 时右侧亮红警示。
- **半透明三分构图线（`GRID 3X3`）**：菜单可开关，在 `1X` 取景模式叠加 50% 半透明 1px 三分线，`4X` 放大自动隐藏。
- **配置结构 `schema v2`**：`0:CAYE_CFG/c3m1.cfg` 保持 32 字节定长并持久化 `peak_color`、`hist_en`、`grid_en`。

## [v0.1.3] - 2026-11-25

详细发布说明见 [docs/releases/v0.1.3.md](./docs/releases/v0.1.3_cn.md)。

### Added
- **纯英文菜单系统（8 项）**：长按 `ASA` ≥ 600 ms 进入（无 SD 卡拒绝进入），波轮跨 `15↔0` 滚动、`SHOT` 切换/确认、`ASA` 返回；支持 `MAX AUTO ISO`、`MIN AUTO SHT`（4 段 P 曲线衔接慢门）、`ANTI-FLICKER`（50/60Hz/OFF）、`BATTERY DISP`（VOLT/PCT）、`FILM LEVER`（ON/OFF）、`FORMAT SD`（`FF_USE_MKFS=1` 零额外 RAM 机内格式化）与 `SYSTEM INFO`，底栏常驻版本号与 Git 短哈希（`-dirty`）。
- **SD 卡二进制配置固化（`0:CAYE_CFG/c3m1.cfg`）**：32 字节二进制格式，开机/热插卡执行长度、魔数、结构版本、固件版本号、CRC-32 与字段范围 6 重校验，并持久化全部菜单项与上一次关机的 ISO 模式。
- **白玉楼制作所 0.5s 开机动画**：仅占 ~1 KB Flash / 0 B 静态 RAM（徽标归白玉楼制作所所有；「白玉楼制作所」字模采用开源字体 Google Noto Sans CJK SC DemiLight / SIL OFL 1.1），后半段与 SD/传感器初始化并行，显示完整版本号与短哈希。
- **构建期版本号与短哈希注入**：`Makefile` 自动生成 `build/fw_version.h`，并在 CI 中启用 `fetch-depth: 0`。

### Changed
- 拆分 [BUILD.md](./BUILD_cn.md) 与 [README.md](./README_cn.md)，在 `README.md` 新增独立菜单说明与素材/字体许可声明。
- 移除所有快门计数清零逻辑，保持与原厂一致的只增不减计数行为。

## [v0.1.2] - 2026-11-25

详细发布说明见 [docs/releases/v0.1.2.md](./docs/releases/v0.1.2_cn.md)。

### Added
- **OV7725 片内 10-bit Gamma 压扩 + 310 KB 自动还原 DNG**：开启 `COM7=0x01 / DSP_Ctrl1=0x87 / DSP_Ctrl4=0x02`，改为紧凑 8-bit 封装并内嵌 12-bit 精度 `LinearizationTable`（Tag `0xC618`, `0..4064`），体积较原厂 618 KB 减半、写卡提速 2×，同时暗部灰阶精细度提升至 2.62×。
- **OV7725 硬件 ABLC 抗温漂与分通道动态黑电平**：开启 `COM13=0xE6` 彻底消除热机高 ISO `+120` LSB 洋红暗部雾霾，并按当前增益动态写入分通道 `GRBG BlackLevel` 消除极端拉曝光暗部偏绿。
- **实验报告与分析脚本归档**：新增 `docs/ov7725_experiments.md` 及 `scripts/analyze_gamma_exp.py`、`scripts/analyze_blc_exp.py`，并记录 Type-C `CC1/CC2` 共用单颗 `5.1k` 充电避坑说明。

## [v0.1.1] - 2026-11-25

详细发布说明见 [docs/releases/v0.1.1.md](./docs/releases/v0.1.1_cn.md)。

### Added
- 新增 GitHub Actions CI 自动编译工作流（`.github/workflows/ci.yml`），对 `main` 分支推送与 PR 自动校验构建。
- 新增标签触发自动构建与 Pre-release 发布工作流（`.github/workflows/release.yml`），自动读取 `docs/releases/<tag>.md` 并附带 CI 编译体积与 SHA-256 校验值上传 `.hex` / `.bin` 产物。

### Changed
- 从 `main` 分支清理 `releases/v0.1.0/` 中已跟踪的二进制文件，后续所有发行产物统一由 CI 发布至 GitHub Release Assets；发布说明归档至 `docs/releases/`。

## [v0.1.0] - 2026-11-25

首个完成全链路实机验证的开源基础发行版，详细发布说明与烧录校验见 [docs/releases/v0.1.0.md](./docs/releases/v0.1.0_cn.md)。

### Added
- **常驻 RAW 微单化取景**：OV7725 全程常驻 `644×480` 8-bit `GRBG` RAW（`COM4=0x81` / 18 MHz / 45 fps），`1.5 KB` SRAM LUT + `DMA1` 双缓冲刷屏实现全 16 档 **15F** 取景与瞬时 `4X` 1:1 放大对焦。
- **零快门时滞与 50Hz 抗频闪 P 曲线 AE**：快门 `1/8000 ~ 1/50` 与 `AUTO`（`1/23000 ~ 1/50s`、ISO `100 ~ 1600`）零时滞拍摄，慢门 `1/25 ~ 2s` VSYNC 原子单帧长曝。
- **SDXC 原生支持（FAT32 + exFAT 至 2 TB）与 `/CAYE_CAM/` 目录**：升级至 FatFs R0.15a，修复 STM32F1 HAL SD `S18R` 握手与 2 TB 边界溢出，所有 DNG 自动建目录保存至 `/CAYE_CAM/CDIxxxxx.dng`。
- **安全 SD 热插拔与 `VREFINT` 自校准电池电压**：`SDIO_CLOCK_POWER_SAVE` + 拔卡 `DeInit` + 150 ms 消抖重挂；内部 1.20V 基准校准 `3.xxV` 三色显示与 `<3.25V` 低电写卡保护。
- **胶片式计数与 `LED1` 开漏状态反馈**：过片上弦推进待拍编号，`PD9` 开漏输出适配 `VCC5.0` 彻底消除取景微亮。

### Fixed
- 修复慢速 SD 卡写 DNG 时 AL422B FIFO 环形回绕造成的断层撕裂。
- 修复原厂 `COM3=0x50` + `Orientation=3` 导致的成片左右镜像，改用硬件正向 `COM3=0xD0` + `Orientation=1` + `GRBG`。
- 消除中帧重写 `CLKRC` 与 `COM4=0xC1` / `COM2=0x03` 振铃导致的偶发 1~2 行错色。

## [v0.0.1] - 2026-11-25

原厂二进制固件定向补丁结项版本（[c3m1-factory-patch/README.md](./c3m1-factory-patch/README_cn.md)），针对原厂 `C3M1生产烧录.hex` 做最小化二进制补丁并完成实机验证。

### Added
- 新增原厂量产机 64 KB Flash 实机备份（与官方生产 hex 比特级一致）及自包含二进制补丁脚本与产物（`c3m1-factory-patch/`）。
- 统一补丁与自研基线的默认日期约定：FAT 文件日期 `2026-12-26`，DNG 内嵌 `DateTime` 为 `2026:08:17 00:00:00`。

### Fixed
- **DNG 慢卡断层撕裂修复**（`C3M1_patched_dng_tear.hex`）：前置 `ov_sta == 2`（锁死 `FIFO_WEN = 0`）后再写 SD 卡与 Flash，实机验证彻底消除 AL422B 回绕拼接断层。
- **DNG 左右镜像修复**（`C3M1_patched_dng_tear_orient.hex`）：将 OV7725 RAW 改为 `COM3 = 0xD0` 硬件正向，同步调整 DNG `Orientation = 1` 与 `CFAPattern = GRBG`，实机验证色彩与方向均正常。
