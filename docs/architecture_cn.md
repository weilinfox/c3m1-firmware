# C3M1 固件架构与硬件实测笔记

> **语言**：[English](./architecture.md) | **中文**

本文档记录 `c3m1-firmware` 在 C3M1 (C3MarkI) 量产硬件上的核心软件架构、关键时序设计与实机排坑经验，便于后续迭代与维护。

---

## 1. 常驻 RAW 微单化架构（Always-RAW Mirrorless Viewfinder）

### 1.1 为什么放弃“QVGA RGB565 预览 ↔ VGA RAW 拍照”双模式切换？
原厂与早期固件在取景时让 OV7725 输出 QVGA RGB565，按下快门后再发 SCCB 软复位并重载 `ov7725_init_reg_tbRAW`、丢弃 5 帧过渡帧、拍完再软复位切回 QVGA。这带来三个固有缺陷：
1. **严重快门时滞（0.4 ~ 1.5s）**：按下快门到真正锁帧跨越模式切换与多帧丢弃，手持移动时成片与取景错位。
2. **预览与成片曝光脱节**：QVGA RGB565 与 VGA RAW 的时钟/行频/片内 DSP 不同，无法实现真正的所见即所得（WYSIWYG）曝光模拟。
3. **4X 对焦放大卡顿**：需要重写 OV7725 窗口寄存器并丢帧。

### 1.2 常驻 RAW + AL422B 先锁帧后读与 DMA1 流水线设计
现行固件开机初始化一次后，**OV7725 永久运行在 `644×480` 8-bit `GRBG` 片内 10-bit Gamma 压扩 RAW 模式**（`COM7=0x01`, `DSP_Ctrl1=0x87`, `DSP_Ctrl4=0x02`, `COM13=0xE6`, `COM3=0xD0`, `COM4=0x41` 4× PLL = `48 MHz`, `CLKRC=0x81` → `F_internal = 12.0 MHz` 严格落在 12 MHz 共用 ADC 规格内 / `6.0 MHz` PCLK / **15.0 fps** / `7,653 行/秒` / `130.7 µs/行` / `62.7 ms` 卷帘扫描，`COM2=0x00` 与原厂一致的 1× 驱动；详见 [sensor_clock_review.md](./sensor_clock_review.md) 与 [ov7725_experiments_cn.md 第 10 节](./ov7725_experiments_cn.md#10-ov7725-内部时钟f_internal--12-mhzadc-裕量验证与寄存器合规审计)）：

- **单基址零溢出 SRAM 查表与 Cortex-M3 `USAT` 色度增强**：
  - Flash 中存放 256 项 12-bit 反 Gamma 表 `s_inv_gamma_12[256]` 与 IEC 61966-2-1 sRGB OETF 曲线表 `s_srgb_lut[256]`。
  - SRAM 中维护一块连续 `768 B` 零等待 6-bit 查找表 `s_lut_rgb6[3][256]`（`[0..255]=R6`、`[256..511]=G6`、`[512..767]=B6`，一次性融合动态黑电平、预览白平衡增益、慢门数字补偿增益与 12-bit 插值 sRGB OETF），解马赛克热循环通过单一基址指针配合 `| 0x100` / `| 0x200` 索引，实现 **0 Flash 常量池加载、0 栈溢出**；片上用代数等价式 `(7c - 3y) / 4` 配合 Cortex-M3 单周期 `USAT Rd, #5/#6, Rn, ASR #3/#2` 与 32-bit `REV16` 双像素打包完成 1.75× 色度增强，同时零拷贝输出 `G6` 行缓冲供 2D 峰值对焦复用。
- **AL422B 严格先锁帧后读取（C3M1 硬件硬约束，禁用边写边读）**：
  - 固件曾于 `ba7e287` 验证过 AL422B 边写边读（`g_vsync_state == 1` 起跑，读屏实测可推高至 1X 关矫正 `12 fps` / 开矫正 `10 fps` / 4X `8 fps`），但实机排查发现在 1X 关/开矫正与 4X 下均会偶发单帧蓝色错色（局部小块 / 中下部 / 整屏，底栏 HUD 正常；加宽 `RCLK` `__NOP()` 无效，单变量关闭边写边读后 100% 消失）。
  - 对照芯片手册（`AL422B.pdf`）与主板原理图（`主板电路图.pdf`），确认存在三条不可绕过的硬件约束：
    1. **`/RE` 接地导致无法合规做不规则并发读（`AL422B.pdf` p.7 §7.4、p.16–17 §8.3.1 `AL422-16`）**：主板 `U3 (AL422B-PBF)` Pin 24 (`/RE`) 直接接地，STM32 无法保持 `RCK` 持续运行（`T_RC <= 1000 ns / ≥1 MHz`）并用 `/RE` 门控，只能停停走走地突发翻转 `RCK`（手册 `AL422-16 Incorrect` 时序）。写空闲（`/WE = 1`）时由持续 18 MHz `WCK` 单独驱动内部 DRAM 刷新故完全稳定；一旦 `/WE = 0` 并发写读，不规则 `RCK` 会与写端口/刷新周期争抢内部 `Timing Generator & Arbiter`（p.13 `AL422-03`）。
    2. **128 字节内部 SRAM Cache 与禁止新旧帧混读规则（`AL422B.pdf` p.13–14、p.17 §8.3.2）**：读指针须全程严格滞后写指针 `128 ~ 393,247` 周期且单次 `/RRST` 周期内不可混读旧帧/新帧数据；而 VBLANK 期间 `/WE = 1` 下发的 `/WRST` 会延迟到首行 `HREF` 才生效（p.12 `AL422-15`、p.14 §8.1），任何 `DM_LN` 哑行或起跑余量波动都会触发手册注明的连续错读（*"some amount of consecutive unexpected data"*）。
    3. **主板 `VCC3.3` 瞬态余量偏紧（`主板电路图.pdf`）**：`Q2 (AMS1117-3.3V)` 输出电容 `C34` 仅 `1 µF`，同时供给 STM32 + AL422B（33–50 mA）+ FSMC 24-pin FPC；三路高速总线并发切换时电源/地瞬态抖动极易在后半帧写入窗口干扰 18 MHz 写采沿。
  - 因此现行固件严格坚持等第 2 次 VSYNC（`g_vsync_state == 2`，EXTI 硬件拉低 `WEN = 0`）后再调用 `fifo_prepare_read()` 读屏，保证写帧期间 `RCLK` 与 FSMC 总线完全静默、100% 零错色；帧率全部通过安全读屏阶段的纯软件 CPU/DMA 热循环压榨提升。
- **1X 与 4X DMA1 双缓冲流水线**：
  - **1X 全视野（`320×120` 逐行双倍 → 全屏 `320×240`）**：首行对预读 `R` 字节，随后每发送偶数液晶行 `y0` 的后台 DMA 期间，CPU 同步执行 `fifo_skip_bytes(2×644)` + 下一行对 `fifo_read_r_320()`，使 `y0` DMA 等待归零；发送奇数行 `y1` 期间并行完成 `(B, G1)` 解马赛克与 2D 峰值对焦，底部 20px 半透明 HUD 与直方图均在线合入行缓冲零闪烁输出，每 8 行对抽样 1,200 像素驱动 AWB/AE/直方图。
  - **4X 对焦放大（原生 `1:1` 中心 `320×240`）**：跳过前 120 行 RAW（偶数行保持 `GRBG` 相位不变），在双行 `322 B` 缓冲上做逐像素 `1:1` 解马赛克并通过 `DMA1` 双缓冲流式写屏，零 SCCB 写入、瞬时切换。
- **预览 AWB 与软件闭环 AE**：
  - 刷屏过程中抽样计算 Gray-World 白平衡并一阶 IIR 平滑更新 `s_lut_rgb6`；**AWB 仅作用于 LCD 预览查表，绝不修改传感器寄存器或 DNG 原始像素**。
  - `AUTO` 快门（拨盘 `15`，底栏显示 `SA:`）与 `AUTO` ISO（`g_iso_idx == 0`，底栏显示 `IA:`）由每 2 帧运行一次的软件闭环 AE 驱动，并延后至 `g_vsync_state == 1`（VBLANK 消隐期）原子写入防跨帧闪屏。

### 1.3 实时取景延迟（1X vs 4X）、快门延迟与推荐拍摄流程

#### (1) 实时监看刷新延迟（Motion-to-Photon，45 fps 传感器基准）
设 VSYNC #0 上升沿为 $`t = 0`$，传感器中心行（第 240 行）在 $`t_{\text{exp}} \approx 10.5\text{ ms}`$ 完成曝光并写入 FIFO，VSYNC #1（$`t = 22.22\text{ ms}`$）锁帧后启动读屏，屏幕中心（第 120 行）在 $`t_{\text{lcd}} = 22.22 + T_{\text{paint}} / 2`$ 刷入 ST7789V3 GRAM：
- **刚刷新瞬间最小延迟**：$`L_{\min} = t_{\text{lcd}} - t_{\text{exp}}`$
- **下次刷新前最大延迟**：$`L_{\max} = L_{\min} + T_{\text{period}}`$
- **画面中心平均监看延迟**：$`L_{\text{avg}} = L_{\min} + T_{\text{period}} / 2`$（叠加 ST7789V3 自身 60 Hz 面板刷新平均约 `+8 ms`）

| 取景模式 | 单帧绘制耗时 $`T_{\text{paint}}`$ | 帧周期 $`T_{\text{period}}`$ / 实测帧率（含非 0 `VIGNETTE COMP`） | 中心刷新延迟 $`L_{\min} \sim L_{\max}`$（均值，不含面板 ~8 ms） |
| :--- | :---: | :---: | :---: |
| **`1X`（`IN-CAM DISTORT = OFF`）** | `~49–60 ms` | `88.9–111.1 ms` / **`9–11 fps`** | `~42 ~ 135 ms`（均值 `~88 ms`） |
| **`1X`（`IN-CAM DISTORT = ON`）** | `~65–76 ms` | `88.9–111.1 ms` / **`9–10 fps`**（优化前 `8 fps`） | `~45 ~ 140 ms`（均值 `~92 ms`） |
| **`4X`（原生 `1:1` 中心放大）** | `~86–94 ms` | `111.1–122.2 ms` / **`8–9 fps`**（优化前 `7 fps`） | `~55 ~ 160 ms`（均值 `~105 ms`） |

#### (2) 快门延迟分解（按键物理触发 → 成片中心曝光）
为将快门响应压缩至 45 fps 硬件物理极限，固件实施四级协同优化：
1. **前沿瞬时触发 + 释放侧消抖（`Drivers/BSP/KEY/key.c`）**：`KEYSHOT` 无长按复用，按下低电平经 ~10 µs 抗干扰复查即刻触发 `BTN_EVT_SHOT`（消除原 25 ms 按下消抖）；消抖移至松手侧，须连续保持高电平 `30 ms` 后重新上膛，防止触点弹跳误连拍。
2. **取景刷屏中途 2–3 ms 快速截断（`Core/Src/main.c`）**：`1X` 每 4 行对（`~2 ms`）、`4X` 每 8 行（`~3 ms`）轮询快门引脚；一旦触发立即中止剩余刷屏。
3. **立即武装下一 VSYNC**：截断时原子将 `g_vsync_state` 从 `2` 清零为 `0`，立即武装下一 VSYNC 锁帧（时差 `10 ~ 33 ms`，均值 `~21 ms`）。同时移除拍前重复的 `c3m1_cfg_save()`（消除改 ISO 后首张 15–30 ms SD 写入阻塞）。
4. **定格画面与落盘成片严格一致（`0 ms` 差）**：`camera_capture_one_to_fifo()` 在 `g_vsync_state == 2` 锁死 FIFO 后，先调用 `camera_show_latched_preview()`（全屏 `320×240` + 50% 半透明 `SAVE` 底栏与 3×3 构图线，`~25 ms`，零额外 RAM）将**同一锁存帧**刷到屏幕再写 SD 卡，彻底消除快动目标下“屏幕定格帧 ≠ 成片”的错位与底栏闪黑。

| 拍摄档位 | 按键触发 | 刷屏截断 | 传感器曝光对齐 | 端到端快门延迟（按下→成片中心曝光） |
| :--- | :---: | :---: | :---: | :---: |
| **常规快门 `1/8000 ~ 1/50` & `AUTO`** | `~0.01 ms` | `0–2 ms` (1X) / `0–3 ms` (4X) | 下一 VSYNC 中心曝光（`10 ~ 33 ms`） | **`10 ~ 33 ms`（均值 `~21 ms`）** |
| **慢门 `1/25 ~ 2s`（及暗场慢速 `AUTO`）** | `~0.01 ms` | `0–3 ms` | VSYNC 切 `CLKRC=0x01`（`22–44 ms`）+ 完整慢门曝光 | `22 ~ 44 ms + 1× 快门时间` |

#### (3) 推荐工作流：4X 对焦 → 1X 监看拍摄
- **对焦阶段用 `4X`**：跳过上下各 120 行、原生 `1:1` 像素无抽行显示并叠加高灵敏度 2D 峰值，手动拧镜头的合焦判定最精准。
- **监看与抓拍阶段切回 `1X`（`IN-CAM DISTORT = OFF`）**：短按 `4X` 零 SCCB 写入瞬时切回 `1X`，视野完整、刷新更快且快门截断响应最快（`<= 2 ms`），最适合抓拍移动物体与决定性瞬间。

---

## 2. 16 档快门拨盘、零时滞快门与慢门高速预览

### 2.1 拨盘映射（`PF6~PF9` BCD）
| 拨盘值 | 显示档位 | 预览传感器状态 | 拍照执行路径 |
| :--- | :--- | :--- | :--- |
| `0..9` | `1/8000 ~ 1/25` | `CLKRC=0x81`（`15.0 fps`，`DM_LN=0`），**精确拍照曝光** | **单时钟零延迟直拍**：不写传感器、前沿触发、2–3 ms 截断刷屏，直接锁存并回显同一 FIFO 帧后写卡 |
| `10..14` | `1/8, 1/4, 1/2, 1s, 2s` | `CLKRC=0x81`，`DM_LN=0`、`AEC=490`（`15.0 fps` 传感器），由硬件 `GAIN`（最高 31×）+ 数字 LUT（最高 4×）补偿预览亮度 | VSYNC 边界原子写入 `DM_LN/AEC/GAIN`（**运行期不切 `CLKRC`**、无软复位；`2s = 15,306 行` 直接装入 16-bit；居中显示 `EXPOSING...`），曝光 1 帧并回显同一锁存帧写卡后恢复预览 |
| `15` | `AUTO` | `CLKRC=0x81`，4 段抗频闪 P 曲线软件闭环 AE（`1..153` 行常规快门，或按 `MIN AUTO SHUTTER` 扩展至 `957` 行），底栏显示 `SA:1/xxx` | `≤ 490` 行（`~1/15.6 s`）内同 `0..9` 零延迟直拍；暗场超过 `490` 行时自动走单帧原子慢门 |

> **为什么全快门档统一采用 `COM4=0x41, CLKRC=0x81`（`7,653 行/秒`）单时钟？**  
> 严格将内部时钟锁定在 `F_internal = 12.0 MHz`（`≤ 12 MHz` 共用 G/BR ADC 上限；详见 [sensor_clock_review.md](./sensor_clock_review.md) 与 [ov7725_experiments_cn.md 第 10 节](./ov7725_experiments_cn.md#10-ov7725-内部时钟f_internal--12-mhzadc-裕量验证与寄存器合规审计)）可在全系列 OV7725 工艺角下消除超频伪影，同时 `1/25 s = 306 行` 直接落在 `DM_LN=0` 内、`2 s = 15,306 行` 充裕装入 16-bit `AECH/AEC` 与 `DM_LNH/DM_LNL`，运行期全程零 `CLKRC` 切换。

---

## 3. 已验证的关键硬件问题与修复原理

### 3.1 AL422B 慢卡写 DNG 断层撕裂（已实机验证根除）
- **根因**：旧流程先执行 `f_open()` + `f_write(592)` + `stmflash_write()`（STM32F103 单 Bank Flash 页擦写会挂起 CPU/中断 20–40 ms），再等 `g_vsync_state == 2`。在慢速 SD 卡上，该延迟把下一帧推入正在写入的 AL422B 384 KB 环形缓冲区导致指针回绕覆盖，形成横向错位拼接断层。
- **修复**：`ov7725_camera_output()` 入口处**先等待 `g_vsync_state == 2`（`FIFO_WEN = 0` 硬件锁死 FIFO）**，再打开文件、写头与更新 Flash 快门计数；同时加宽 `exti.c` 中 `/WRST` 低脉冲宽度确保写指针可靠归零。

### 3.2 成片左右镜像与 Bayer 排列（已实机验证根除）
- **根因**：原厂 RAW 配置 `COM3=0x50`（仅水平镜像）叠加 DNG `Orientation=3`（180° 旋转），合成净变换为“仅垂直翻转”，导致成片左右镜像。
- **修复**：OV7725 硬件直接配置 `COM3=0xD0`（`VFLIP=1, HMIRROR=1`），DNG 头改为 `Orientation=1`（正向）+ 实测验证的 `CFAPattern=GRBG (01 00 02 01)`。

### 3.3 顶板 `LED1 (PD9)` 常亮问题（已实机验证根除）
- **根因**：顶板原理图中 `LED1` 阳极接在 **`VCC5.0`**（非 3.3V），`PD9` 设为推挽输出高电平（3.3V）时 LED 两端仍有 `1.7V` 压差导致取景期间微亮/常亮。
- **修复**：利用 STM32F103 `PD9` 的 5V 容忍特性，在 `Core/Src/gpio.c` 将其改为 **`GPIO_MODE_OUTPUT_OD`（开漏输出）**：输出 `1`（高阻）彻底熄灭，输出 `0`（接地）点亮。状态定义：取景全灭 / 曝光与锁帧常亮 / 写 SD 卡 80 ms 闪烁 / 出错快闪 3 次。

### 3.4 MicroUSB 复用 SWD 烧录口（避坑）
- 主板 `USB1` 脚位：`Pin1=VCC3.3`、`Pin2=SWDIO`、`Pin3=SWCLK`、`Pin4=NRST`、`Pin5=GND`。
- **禁止接电脑 5V USB**（会烧毁 3.3V 域芯片）；**禁止使用 OTG MicroUSB 线**（`Pin4 ID` 与 `GND` 短接会永久拉低 `NRST`，导致 OpenOCD 报 `Halt timed out` / `DHCSR=0x02010001`）。使用普通 4 芯非 OTG 线悬空 `NRST` 配合 `reset_config none` 即可稳定烧录。

### 3.5 无 RTC 硬件与时间戳约定
- 机身电源开关 `SW4` 硬切断电池正极，`VBAT` 接 `VCC3.3`，`PC14/PC15` 悬空无 32.768 kHz 晶振，硬件无 RTC。
- FatFs 文件修改日期（`FATFS/Target/ffconf.h`）配置为 `2026-12-26`，DNG 内嵌 `DateTime` 标签（Tag `0x0132`）配置为 `"2026:08:17 00:00:00"`。

### 3.6 根除传感器模拟/ADC 异常（回归 `F_internal = 12 MHz` 规格时钟 + Table 6 合规审计）
- **根因**（由 Minimax M4 在 [sensor_clock_review.md](./sensor_clock_review.md) 中首次指出，并在 [ov7725_experiments_cn.md 第 10 节](./ov7725_experiments_cn.md#10-ov7725-内部时钟f_internal--12-mhzadc-裕量验证与寄存器合规审计) 完成四档时钟交叉验证）：
  1. OV7725 的 `CLKRC (0x11)` 寄存器不经 VSYNC 阴影缓冲，录帧中途重写会打乱分频相位，且此前清零默认保留位 `Bit[7]=1` 违反手册 Table 6；
  2. OV7725 单个 10-bit ADC 由 G 与 BR 通道共用，上限 **12 MHz**（`OV7725_datasheet.pdf` p.3）；早期 `COM4=0xC1`（内部 `48 MHz`）与随后的 `COM4=0x81, CLKRC=0x00`（内部 `36 MHz` / `18 MHz` PCLK）均超出 12 MHz 上限，在工艺角略紧的机身（2 号机）上依次暴露出 `36 MHz` `Δy=-AEC` 暗绿负重影、`24 MHz` `~2.2 kHz` 加性横纹、`18 MHz` 整行暗电平跌落；
  3. 历史初始化表同时存在若干手册 v1.2 Table 6 违规写入（`COM9=0x70 Not allowed`、`COM5=0x00 Not allowed`、`DSP_Ctrl3=0x00` 误清 `Bit[4]=1` 及无效 YUV/RGB DSP 写项）。
- **修复**（`6bce935`、`19ae38d`）：
  1. 全快门统一回归合规单时钟（`COM4=0x41` 4× PLL = `48 MHz`、`CLKRC=0x81` → **`F_internal = 12.0 MHz`**、`6.0 MHz` PCLK、`7,653 行/秒`、`15.0 fps`），彻底取消运行期 `CLKRC` 切换，并将 `COM2` 设为与原厂一致的 `0x00`（1× 驱动）；
  2. 保留寄存器差量缓存与 `g_vsync_state = 0` 前置更新，将 `ov7725_init_reg_tbRAW` 清理为严格 Table 6 合规表（不写 `COM5` 保持默认 `0x01`、`COM9=0x4A`、`DSP_Ctrl3=0x10`、`COM8=0x00`，关键时钟/PLL 写入加 `2 ms` 稳定延时），并全库同步曝光/AE/HDR/EXIF/光学传输参数。2 号机实测全部异常 100% 消除。

### 3.7 SDXC（最高 2 TB / exFAT）与 `/CAYE_CAM/` 目录
- **FatFs R0.15a 升级**：替换原 CubeMX 自带的 FatFs R0.11，开启 `FF_FS_EXFAT = 1`、`FF_USE_LFN = 1`（静态 BSS 缓冲）、`FF_CODE_PAGE = 437`（紧凑 ASCII 码表，整机 Flash 仅 ~60.9 KB）、`FF_LBA64 = 0`（32-bit 扇区寻址覆盖完整 2 TB SDXC 上限）、`FF_FS_LOCK = 4`。
- **STM32F1 HAL SD 驱动修复（`stm32f1xx_hal_sd.c`）**：
  1. `ACMD41` 移除 `SD_SWITCH_1_8V_CAPACITY`（`S18R`）：STM32F103 为纯 3.3V IO 且不发 `CMD11` 降压，去除 `S18R` 后可避免严格 UHS-I SDXC 卡在初始化握手处卡死；
  2. `CSD v2` 满额 2 TB（`DeviceSize == 0x3FFFFF`）做 `0xFFFFFFFFU` 饱和保护，并将读写扇区边界检查升级为 `uint64_t` 防 32-bit 回绕；
  3. 解除 `diskio.c` 中旧版 `disk.is_initialized[]` 静态缓存锁死，`BSP_SD_Init()` 复用 `MX_SDIO_SD_Init()` 状态，确保 FAT32 / exFAT 卡热插拔互换无残留。
- **4-bit SDIO `DMA2_Channel4` 24 MHz 高速驱动（`Core/Src/sdio.c`、`4b6d48c` 及后续 HAL 竞态加固）**：
  1. **绕开 STM32F103 四大硬件/HAL 坑**：关闭存在 ES0340 §2.8.1 时钟毛刺勘误的 `SDIO_HARDWARE_FLOW_CONTROL_DISABLE`（原轮询模式 + HWFC 在 18 MHz 下即会在 SDHC/SDXC 全卡触发 `DCRCFAIL`/`TXUNDERR`），改用空闲的 `DMA2_Channel4`（与 LCD `DMA1_Channel1` 零冲突）；采用**同抢占、不同子优先级** `SDIO_IRQn (1,0)` / `DMA2_Channel4_5_IRQn (1,1)`（同挂起时优先响应 SDIO，同时彻底杜绝 `SDIO_IRQn` 抢占 DMA ISR 中 `CMD12` 导致 `SDMMC_GetCmdResp1` 重入卡死）；在每次 DMA 启停前显式 `__HAL_DMA_DISABLE(&hdma_sdio)` 绕过 `HAL_DMA_IRQHandler()` 保留 `DMA_CCR_EN=1` 导致写方向切换被硬件忽略的缺陷；在 `sdio_irq_handler()`、`SD_DMAReceiveCplt()` 与 TX 末态补齐末块 `DCRCFAIL`/`DATAEND` 错误优先锁存与 `RXACT` 校验，并保留 512 B 4 字节对齐中转缓冲（`s_sd_io_buf[4096]` 4 字节对齐零拷贝）。
  2. **四级自动探底降频与屏显**：`MX_SDIO_SD_Init()` 按 **`24.0 MHz (0x01) → 18.0 MHz (0x02) → 12.0 MHz (0x04) → 9.0 MHz (0x06)`** 顺序执行双次多块 `CMD18` DMA 读取 + FNV-1a 校验，兼顾 SD 默认模式 25 MHz 规范内最高速与老卡兼容性，并在 `CAMERA INFO` 的 `SD BUS` 行实时显示当前速率与 `(FB)` 回退状态。
  3. **三卡实机多频段压测数据**（屏幕压测固件留档于独立提交 `ea5c62c`、`5ea5156` 已回退以保生产固件纯净，日后复测可直接 `git cherry-pick ea5c62c`；测试项为 256 KB×2 裸读校验 + 256 KB FatFs 读写逐字节校验 + 16 KB 非对齐 `buf+1` 校验，免重启热插拔各卡 3~4 轮 100% PASS）：

| 存储卡 | `9.0 MHz` (裸读 / 写 / 读) | `12.0 MHz` | `14.4 MHz` | `18.0 MHz` | **`24.0 MHz` (`div=1`)** | 24M vs 9M 提速 |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **SanDisk Ultra 16 GB (SDHC)** | `2.25 / 1.13 / 1.96` MB/s | `2.63 / 1.21 / 2.23` | `2.84 / 1.25 / 2.42` | `3.12 / 1.30 / 2.60` | **`3.47 / 1.35 / 2.87` MB/s** | `+54% / +19% / +46%` |
| **Lexar GOLD 128 GB UHS-II (TF 转 SD)** | `2.33 / 1.13 / 1.96` MB/s | `2.77 / 1.22 / 2.25` | `3.08 / 1.30 / 2.42` | `3.01 / 1.01 / 2.60` | **`3.37 / 1.41 / 2.84` MB/s** | `+45% / +25% / +45%` |
| **Fanxiang K520 128 GB UHS-II** | `2.27 / 1.01 / 1.60` MB/s | `2.63 / 1.09 / 1.78` | `2.87 / 1.13 / 1.89` | `3.16 / 1.17 / 2.01` | **`3.52 / 1.23 / 2.15` MB/s** | `+55% / +22% / +34%` |

  4. **卡速瓶颈结论与选卡建议**：STM32F103 仅支持 3.3V Default Speed（≤ 25 MHz），UHS-I 高速与 UHS-II 均会降级回 24 MHz；同时受 64 KB SRAM 限制，流式存盘采用 `4 KB`（8 扇区）短突发写（单次 4 KB 写总耗时 `~2.8–3.0 ms`，其中 24 MHz 总线仅占 `0.34 ms`，其余 `~2.5 ms` 为卡内 FTL 刷页与 FatFs 元数据提交）。因此整机实际持续写卡上限约 **`1.2–1.4 MB/s`**（**低于 Class 4 标称的 4 MB/s**）：手里已有正规老牌 **C4 / C6** 卡从顺序带宽上已完全满足需求；如需新购（正规 C4 基本已停产且早期廉价 C4 偶有 4 KB GC 抖动），选用市面最入门的**正规大厂 C10 / U1 / A1 卡**即已彻底跑满 C3M1 性能上限（`A1` 专门约束 4 KB 随机写延迟），**购买 U3 / V30 / V60 / V90 / UHS-II 高速卡不会提升写卡或连拍速度**（实测部分 UHS-II 卡在 4 KB 短写下反略慢于入门 UHS-I 卡）。

- **照片目录归档**：挂载成功及每次拍照前均调用 `f_mkdir("0:CAYE_CAM")`（允许 `FR_EXIST`），所有成片统一写入 `0:CAYE_CAM/CDI00001.dng` ~ `CDI65535.dng`。
- **已实机验证 SDXC 存储卡**：
  - **Samsung EVO Plus 256 GB microSDXC**（配 TF 转 SD 卡套，exFAT）— 挂载、写 `/CAYE_CAM/` DNG、Camera Raw 打开均正常
  - **Lexar Professional 1800x 128 GB UHS-II SDXC**（exFAT）— 挂载、写 `/CAYE_CAM/` DNG、Camera Raw 打开均正常（验证去 `S18R` 后可向下兼容 UHS-II 3.3V 模式）
  - **SDXC（exFAT）↔ SDHC（FAT32）混插热插拔** — 运行中反复拔插切换均正常重挂与写卡

### 3.8 OV7725 片内 10-bit → 8-bit Gamma 压扩与 310 KB 自动还原 DNG
- **硬件实测结论（7 组对照 `GAM_G0..G6`，详细数据与脚本见 [ov7725_experiments.md](./ov7725_experiments_cn.md)）**：
  1. `COM7 Bit 4 (Sensor RAW)` 为 DSP 旁路开关（`0x13`/`0x11` 均会旁路 Gamma）；将其清零为 **`COM7 = 0x01`**（Processed Bayer RAW）+ **`DSP_Ctrl1 = 0x87`**（仅开 FIFO、Gamma、BPC/WPC，关去马赛克/色彩矩阵/SDE）+ **`DSP_Ctrl4 = 0x02`**（RAW8），片内 `GAM1..GAM15` 在 RAW 模式下完全生效且保持 `644×480` 与 `GRBG` 排列不变。
  2. 暗场对照实测证实片内 Gamma 作用在**真 10-bit ADC 线性域**（暗部 `G0=1..16` 展开为 `1..42` 连续无空洞 42 级，精细度提升 **2.62×**，分段端点与手册公式误差 `0.00` LSB）。
- **固件共享反表架构**：
  - 512 B `s_inv_gamma_10[256]`（`uint16_t`, `0..1016`）一表三用：直接作为 DNG Tag `0xC618`（`LinearizationTable`）写入 `1,120 B` 文件头、驱动 `raw_preview_rebuild_luts()` 做 10-bit 阴影分数插值 sRGB 监看（零帧率损耗）、并在线性光域驱动 AE / Gray-World AWB。
  - **为什么文件小了一半、暗部画质反而更好**：原厂固件输出 `618 KB` 是因为把线性 8-bit RAW 每像素补 1 字节 `0x00` 塞进 16-bit 容器，多出来的一半体积全是无效零填充，实际有效精度仅线性 8-bit（丢弃了 OV7725 10-bit ADC 的低 2 bit）；本固件取消无效零填充改为 `BitsPerSample = 8`（`WhiteLevel = 1016`），单张体积降至 **`310 KB`**（写卡提速 2×），同时借助片内 10-bit Gamma 压扩与 `LinearizationTable` 把原先丢失的暗部低 2 bit 完整保留下来，使实测暗部灰阶精度达到原厂的 **2.62×**；后期如需替换自定义 Log 曲线，仅需替换 `GAM1..GAM15` 与 `s_inv_gamma_10[256]` 两张常量表。
  - **硬件 ABLC 抗温漂、4 通道 12-bit 分段动态黑电平与无偏有符号 AWB（`COM13 = 0xE6`，详见 [ov7725_experiments.md](./ov7725_experiments_cn.md) 实验二）**：冷/热机全黑暗帧对照证实原厂关闭 `COM13=0x00` 在热机 `ISO 1600` 下暗电流飙升至 `G≈82 / R=B≈126`（+120 LSB 洋红暗雾）；开启 `COM13=0xE6` 后硬件光学暗像元在 10-bit Gamma 之前将温漂压死在 `±1.5` LSB；进一步将 `LinearizationTable` 放大至 12-bit 精度（`0..4064`、`WhiteLevel = 4064`，0 额外体积开销），并结合 `ISO 1600 / 3200` 稳态全黑（`1/50s` 与 `1/4000s`）及暖光实拍复标定，升级为 **4 通道 `GRBG` 分段黑电平**（`c3m1_black_level_grbg12`，`ISO 100: [25,23,23,25]`、`ISO 800: [35,36,34,35]`、`ISO 1600: [47,51,46,47]`、`ISO 3200: [95,96,75,76]`，精准抵消 `GAIN=0xF1..0xFF` 精细增益段引入的偶行 `G0/R` 相对奇行 `B/G1` 约 `+20 ADU` 分裂，并全链路贯通取景器 LUT、AWB/AE、DNG `0xC61A`/缩略图、JPEG、HDR 与回放）；同时将 `AUTO WB` 升级为**无偏有符号灰世界统计**（对全部未过曝像素直接累加原始 12-bit 并在帧末一次性有符号扣黑，彻底消除高 ISO 弱蓝光下 `bl >= 8` 门限引入的噪声选择偏置与整流偏置；过暗自动保持，暖光蓝增益上限 `1152 (4.50×)`，配合 `g_exposure_dirty_frames == 0U` 守卫）。

### 3.9 Type-C 充电口 `CC1`/`CC2` 共用单颗 `5.1k` 下拉（硬件避坑）
- **现象**：使用 MacBook 原装线或 100W/240W 等带 e-Marker 芯片的 USB-C 转 USB-C 快充线连接 PD 充电头时，机身无反应、无法充电。
- **根因**：主板原理图 `USB3 (TYPE-C 6P)` 将 `CC1 (A5)` 与 `CC2 (B5)` 直接短接并共用同一颗下拉电阻 `R20 (5.1k)`（与树莓派 4 初代相同的硬件缺陷）；插入带 e-Marker 的 C-to-C 线时，线内 `Ra (~1k)` 通过短接的 CC 节点被并联拉低，导致 PD 电源将其误识别为 Audio Adapter Accessory Mode 而拒绝输出 5V。
- **规避**：使用 **USB-A 转 USB-C 线** 或无 e-Marker 芯片的普通 3A C-to-C 线即可正常给板载 TP4056 充电。

### 3.10 为什么当前硬件无法实现“真断电软件关机”（电源树分析与 `AUTO SLEEP` 设计）
- **结论**：C3M1 量产主板**无法在不拨断物理电源开关 `SW4` 的前提下实现零漏电的“软件真关机”**；软件仅能实现**省电息屏休眠（`AUTO SLEEP`，省电约 85%~90%）**，适用于拍摄间隙短时待机，长时间存放仍必须拨断物理开关 `SW4`。
- **硬件电源树限制**：
  1. **无任何 MCU 可控的整机电源开关 / LDO 使能脚**：锂电池经纯机械开关 `SW4 (XKB5858)` 直连升压芯片 `U5 (MT3608L)` 的 `VIN` 与 `EN`（`EN` 经 `R21 = 47k` 焊死上拉至 `VIN`），升压至约 `6.19V (VCC5.0)` 后再分别经主板 `Q2 (AMS1117-3.3V)`、顶板 `U2 (XC6206P332MR)`、CMOS 板 `U2 (XC6206P332MR)` 与 `U5 (XC6206P282MR)` 降压供电，**MCU 没有任何 GPIO 可切断上述任一电源轨**。
  2. **Boost 拓扑自身无法仅靠 `EN` 断电**：即便改板将 `MT3608L EN` 接入 MCU，Boost 拓扑仍会经电感 `L2` 与肖特基二极管 `D1 (SS34)` 向后级直通输出 `Vbat - 0.3V`；若未来改板实现真软开关机，必须在电池与 `MT3608L VIN` 之间增加 PMOS 软开关自锁电路。
  3. **多颗外设无硬件断电/休眠脚，存在不可消除的静态底流**：
     - **`AL422B` FIFO (`U3`)**：直连 `VCC3.3`，内部 DRAM 需持续自刷新，无硬件关断脚，手册标称待机电流 `IDDS = 7 ~ 12 mA`。
     - **`AMS1117-3.3` (`Q2`)**：无 `EN` 脚，自身静态电流 `5 ~ 10 mA`。
     - **CMOS `OSC1`（12 MHz 有源晶振）**：`VDD` 与 `Tri-state` 均焊死在 `DOVDD (2.8V)` 上，持续起振耗电约 `3 ~ 8 mA`。
     - **`OV7725`**：硬件 `PWDN (C1)` 焊死接地，仅能通过 SCCB 写 `COM2[4] = 1` 进入软休眠（手册 `IDDS-SCCB ≈ 1 mA`，配合 `COM3 = 0xD0` 将 `PCLK`/数据线置高阻使 `AL422B` 退回待机）。
     - **SD 卡 (`CARD1`)**：`VDD` 直连 `VCC3.3`，空闲约 `0.2 ~ 2 mA`；另有电池分压与升压反馈电阻约 `0.3 mA`。
     - **6.19V 升压再线性降压的倍率放大与真机实测对照**：按器件手册最坏标称静态电流累加（`3.3V/2.8V` 侧 `16 ~ 32 mA` 经 `MT3608L` 折算电池端约 `35 ~ 65 mA`、理论待机 `15 ~ 25 小时`）；而在 `v0.1.16+` 落地两阶段 `500 kHz / 20 Hz` 深度休眠 + 休眠关 SD（`CMD0/DeInit`）+ 关 OV7725 6× PLL 后，**通宵实机实测**（休眠轻载读数 `02:47 3.99V (93%) → 09:00 3.92V (86%)`，`6.22 h` 仅掉电 **`~7%`**，约 **`1.13% / h`**、折合电池端实际底流仅 **`~11–18 mA`**，满电理论待机约 **`3 ~ 3.5 天`**，详见 [ov7725_experiments.md §5.4](./ov7725_experiments_cn.md)），日常出门或隔夜待机已完全实用，但多日存放与充电仍不可替代拨断物理开关 `SW4`。
  4. **`Standby` 待机模式不可用**：STM32F103 的 `PA0-WKUP` 原理图悬空未接（电池分压 `ADC` 接在 `PA1`），且无外部 32.768 kHz 晶振，无法用按键唤醒 `Standby` 模式；而 4 枚顶板按键均接在独立 `GPIOF` 引脚上，可通过轮询或 `EXTI` 唤醒。
- **固件 `AUTO SLEEP`、两阶段深度休眠与休眠关 SD 策略**：
  - 菜单 `AUTO SLEEP` 提供 **`5 MIN / 10 MIN（默认）/ 15 MIN / 20 MIN / 25 MIN / OFF`** 6 档无操作自动休眠；取景时**长按 `ASA (KEYISO)` ≥ 600 ms** 也可随时手动进入休眠。
  - **进休眠彻底断 SD 与全量时钟/引脚门控**：进入休眠前先将最新运行时间与配置落盘，随后立即 `f_mount(NULL, "0:", 0)` + 发送 `CMD0 (GO_IDLE_STATE)` 使 SD 卡退入最低功耗 Idle + `MX_SDIO_SD_DeInit()`（关 `SDIO`/`DMA2` 时钟并将 `PC8..12/PD2` 置为 `GPIO_MODE_ANALOG` 零漏电），**休眠期间不再做任何 SD 热插拔轮询**；同时关背光、`ST7789 SLPIN`、`OV7725` 关 6× PLL（`COM4=0x01`）+ 软休眠（`COM2=0x11`）、停放 `PG1..8`/`PF6..9`/`PA8` 至 `GPIO_MODE_ANALOG`、门控关闭 `FSMC`/`DMA1`/`ADC1`/`USART1`/`AFIO` 及 `GPIOA/B/C/E/G` 时钟（仅保留 `GPIOD`/`GPIOF`/`TIM6`/`PWR`，按 RM0008 §3.3.3 保持 Flash 预取开启）。
  - **两阶段自适应休眠（兼顾前 5 分钟呼吸灯仪式感与长时极致省电）**：
    1. **阶段 1（浅休眠，前 5 分钟 `0..300 s`）**：`HCLK = 1.0 MHz (HSI/8)`、`TIM6` `250 µs` 节拍驱动 100 Hz Gamma 2.0 平滑呼吸灯（3.0 s 周期）；
    2. **阶段 2（深度休眠，满 5 分钟自动无缝降档，或由亏电休眠回电接管）**：零闪烁降至 **`HCLK = 500 kHz (HSI/16)` + `TIM6 = 20.000 Hz`（`0.0 ppm` 精确 50 ms 节拍，唤醒频次降 200×）**，LED 切换为每 **4.00 s** 单闪 `50 ms` 的超低占空比心跳（`1.25%` 占空比，比呼吸灯省电 20× 且与亏电每 3.00 s 双闪一眼区分），每 60 s 暂停 `TIM6` 做 `~1.1 ms` 轻载电池巡检，连续 2 次 `< 3.30V`（`0%` 轻载，对齐 `3.20V` 带载静置回弹实测）则静默无缝转入亏电双闪休眠（夜间不亮屏打扰）。
  - **短按 `ASA` (`KEYISO`) 立即唤醒与 SD 自动重挂 / 其余顶键 3 s 电量速览**：两阶段均支持短按 `ASA` 立即唤醒，恢复 72 MHz PLL、外设时钟与引脚后先唤醒 OV7725 PLL，再调用 `sd_try_mount()` 统一重新探测并挂载当前槽内 SD 卡（自动适配休眠期间拔卡/插卡/换卡）并回写休眠走时后的最新时间戳，首帧稳定后零闪烁亮屏。普通/深度休眠期间按非唤醒键（`SHOT` / `4X` / 过片扳手）仍可在黑屏右下角速览最轻载电压与百分比 `3 s` 后按原阶段回睡。
- **为什么禁止在休眠 / 开机状态（`SW4` 闭合）下长时间充电（锂电安全分析）**：
  - 主板 `U6 (TP4056-MS)` 无 Power-Path（PMOS + 肖特基）负载分离电路，`Pin 5 (BAT)` 直接与锂电池和 `SW4 → MT3608L` 并联；`Pin 1 (TEMP)` 直接接地（无 NTC 温度保护）；`Pin 2 (PROG)` 经串联的 `R13 (1k) + R14 (1k) = 2.0 kΩ` 接地，对应恒流充电电流 $`I_{\text{CHG}} = 1200 / 2000 \approx 600\text{ mA}`$、恒压截止电流 $`I_{\text{TERM}} = 0.1 \times I_{\text{CHG}} \approx \mathbf{60\text{ mA}}`$。
  - 当 `SW4` 闭合处于休眠状态时，后级静态负载折算到 `4.2 V` 电池端仍有 **`~45–65 mA`**（开机取景更高达 `~300+ mA`），与 `60 mA` 截止阈值相当甚至超出：
    1. 若休眠负载 $`\ge 60\text{ mA}`$，`BAT` 端总电流永远不会跌破 `60 mA`，**TP4056 永不截止**，锂电将被长期钳位在 `4.20 V` 持续浮充（加速析锂、容量衰减与鼓包风险）；
    2. 即使休眠负载略低于 `60 mA`（如 `~45 mA`），不仅恒压阶段拖尾过充，截止后电池也会立即被休眠负载拉回 `4.05 V` 再充阈值，在密闭塑料外壳内形成无休止的 `4.05V ↔ 4.20V` 微循环充放与 `TP4056/MT3608L` 持续发热。
  - **实测补充与推荐操作**：本机实测在自动休眠与亏电休眠状态下外接充电均可正常跳绿灯自动停充（说明该样机在 `4.2V` 端休眠底流实际低于 `TP4056` 截止电流），但因两值余量较窄且不同批次/个体器件存在公差，仍不排除个别机身无法截止或微循环浮充的风险；日常长时间充电仍建议先长按 `ASA` 休眠落盘时间，再**拨断物理开关 `SW4`** 充电（此时后级负载为 `0 mA`，最稳妥）。
- **四档低电保护、`<3.20V` 低电强制休眠与工作/休眠双曲线电量标定**：
  - **带载与休眠轻载双曲线标定（`Core/Src/adc.c`，完整 24 组实测数据见 [ov7725_experiments.md 实验五](./ov7725_experiments_cn.md)）**：主板电池分压网络（`HC-1.25-2PWT Pin 2 → R17 10k → PA1 → R18 10k || C16 100nF → GND`）经稳定工作→立即休眠全段实测，呈现典型单节锂电 **U 型内阻特征**——高电端（`≥ 3.91V` 工作态，含 `3.91/3.94V` 切低功耗即回升 `+20 mV`）与低电端（`≤ 3.45V`）工作/休眠压差为 **`+50 mV`**，而中段放电平台（`3.50–3.84V`）压差稳定收窄至 **`+30 mV`**。扣除刚拔电表面虚电（绿灯停充 `4.05/4.09V`）后以工作 `4.00V` / 休眠 `4.05V` 为 `100%`、以禁写 SD 临界工作 `3.25V` / 休眠 `3.30V` 为 `0%`：工作态 `adc_mv_to_percent()` 采用 `3250 / 3380 / 3490 / 3550 / 3590 / 3630 / 3680 / 3740 / 3820 / 3910 / 4000 mV`，休眠轻载 `adc_mv_to_percent_light()` 采用分段标定表 `3300 / 3430 / 3530 / 3580 / 3620 / 3660 / 3710 / 3770 / 3850 / 3960 / 4050 mV`（全段误差 `≤ ±1%`、中位误差 `0%`），并按百分比同步黄/红警示色（`≤25%` 黄、`≤16%` 红），消除工作与休眠间的百分比及颜色跳变。
  - **四档电压阈值（仅真实电池 `≥ 2.00V` 生效，避免纯 ST-Link 供电误触发）**：
    - `< 3.52V`：底栏电量变黄预警（`~25%`）；
    - `< 3.45V`：底栏电量变红警告（`~16%`）；
    - `< 3.25V`：锁定全部 SD 卡写入（禁止拍照存卡、回看删片、格式化与写配置），菜单保存受阻时底栏明确显示红色 **`LOW BAT`** 而非 `CARD ERR`；
    - `< 3.20V`（`camera_enter_low_bat_sleep()`，及阶段 2 深度休眠每 60 s 巡检轻载 `< 3.30V` 静默切入）：在**开机 LCD 初始化后（跳过开机动画与 SD 挂载）、取景运行连续 2 次 2 s 采样、普通休眠 `ASA` 唤醒复检**三处弹出 **15 s** 红色提示框明确说明正在休眠而非断电（`LOW BATTERY! / x.xxV - SLEEPING (NOT OFF) / SWITCH OFF TO CHARGE / LED BLINK = POWER STILL ON`），并在阶段 2 深度休眠整夜掉电至 `< 3.30V` 时静默无缝切入；全路径先关闭 SD（`CMD0` + `DeInit` + `ANALOG`）与非必要外设/GPIO 时钟，进入 **`500 kHz (HSI/16)` + `TIM6 20.000 Hz`（`PSC=499, ARR=49`，`0.0 ppm`）** 的 SWD 安全 `__WFI()` 超低功耗休眠：
      1. 息屏期间以 `LED1` 每 3.00 s 短双闪（`50ms ON / 100ms OFF / 50ms ON`，占空比 `3.3%`）区别于阶段 1 呼吸灯与阶段 2 每 4 s 单闪，同时每 20 拍精准调用 `c3m1_clock_advance_sec(1)` **保持软件时钟持续走时**（期间 0 SD 轮询，唤醒时统一 `sd_try_mount()` 刷新）；
      2. 每 3.00 s 在灯灭间隙暂停 `TIM6` 并调用 `adc_battery_sample_hsi8_mv()`（临时切 `HPRE=DIV1 / 8 MHz` 使 `ADCCLK = 4 MHz`，单次仅耗时 `~1.1 ms`、`0.037%` 占空比，不启 HSE/PLL、采完即关 ADC1 并还原 `500 kHz`）巡检轻载电量；一旦检测到轻载电量恢复至 **`≥ 25%`**（约 `3.56V`，对齐低电插电重启实测 `3.53/3.57V`）并连续 2 次（6 s）确认，即保持息屏 `500 kHz` 停放态**零闪烁无缝交接回阶段 2 深度休眠**（每 4 s 单闪，恢复 `ASA` 唤醒与 3 s 电量速览，零递归调用栈，支持开机态、运行态与深度休眠全部入口）；
      3. 电量未恢复前按任意顶键仅复显 **5 s** 实时电压告警（全程保留走时）后继续回睡；若按键采样时电量已达 `≥ 25%` 则直接切入阶段 2 深度休眠。

### 3.11 机内 12-bit / 14-bit / 16-bit HDR 包围合成与 OV7725 时序要点
- **恒定 ISO、纯快门包围策略（不强限 ISO）**：
  - `HDR MODE`（`12B 2F`：`-1/+1 EV`，`14B 3F`：`-2/0/+2 EV`，`16B 4F`：`-3/-1/+1/+3 EV`，相邻帧恒定 2.0 EV / 4× 重叠，最高 64× 动态范围跨度填满 16-bit `WhiteLevel ≈ 64,576`）在整组拍摄中**锁定同一 `GAIN` 寄存器（ISO 不变）**，仅通过 `AEC / AECH` 与 `DM_LN / CLKRC` 调节积分行数实现曝光步进。
  - 因此即便 EV 0 已经处于 `ISO 3200`（`GAIN=0xFF`），`+1 EV` / `+2 EV` 长帧依然靠延长快门完成，**不存在“超过 ISO 3200 无法处理”的增益溢位问题**；唯一硬边界为快门极限（最短 `1` 行 = `1/23000s`，最长 `45,918` 行 = `2.0s`），触及时固件自动平移钳位，确保各分帧曝光严格递增无重复。
  - 固件刻意**不对 HDR 模式强加 ISO 上限**，以保持“除按下快门后执行流程不同外，其余操控与测光语义与普通拍照完全一致”。不过，OV7725 在 `ISO 1600/3200` 下模拟增益本身会抬高暗电流黑电平并压缩约 3–4 EV 有效动态范围，且 `AUTO 快门 + AUTO ISO` 的 P 曲线默认按手持防抖设计（暗场优先在 `1/50s` 上拉高 ISO）；因此**三脚架 HDR 拍摄时建议手动切至 `ISO 100` 或 `ISO 200`**，用更长快门换取最佳信噪比与色彩纯度。
- **已验证并根除的两项 OV7725 硬件时序陷阱**：
  1. **向上增大 `AEC` 时的 510 行整帧过渡 Bug**：当 `DM_LN == 0` 且新 `AEC > 旧 AEC` 时，OV7725 在 `VSYNC_A` 锁存后首帧的卷帘复位比较器会错过 `510 - AEC`，导致整帧 480 行积分满 510 行（高速快门下最高过曝 42×）。固件在 `ov7725_apply_exact_lines()` 中跳过未变化的 `CLKRC/COM8/COM5/DM_LN/GAIN` 写入，并在 `hdr_capture_frame_to_fifo()` 对所有 `<= 4592` 行（`<= 200 ms`，常规快门仅多 `+22 ms`）追加 1 帧稳定期 `VSYNC_C`，彻底根除该问题。
  2. **`DM_LN` 哑行插在 `HREF` 之前导致的提前锁存截断**：当长帧需要插入超过 ~1,000 行 `DM_LN`（`> 45 ms`）时，固定 `45 ms / 80 ms` 超时会在有效行 Row 0 到达前就拉低 `OV7725_WEN`，使 AL422B 残留上一帧旧数据。现统一改为完整等待下一次 VSYNC 中断（`g_vsync_state == 2`）由硬件同步锁存全部 `DM_LN` 哑行与 480 有效行，并辅以大于整帧周期的安全看门狗。
- **零额外 `.bss` 流式融合与保色相高光映射**：
  - 同组文件以首帧编号命名（`CDIxxxxx_0/_1[/_2[/_3]].dng` 与 `CDIxxxxx_hdr.dng`），`ShutterCount` 按实际曝光帧数累计（`2F` +2、`3F` +3、`4F` +4），最后一帧保留在 AL422B FIFO 中免重读；融合采用 `2×2` GRBG 色块同步权重（防止高光交接区三通道错位切帧产生色带）、受控 `[0.65×..1.55×]` 实测行比微调、白点锚定保色相 Reinhard 压肩（`c3m1_color_hdr_to_srgb8`）以及 `4,096 B` 扇区对齐写卡输出 `CDIxxxxx_hdr.dng`。
  - **实拍动态范围验证（`ISO 100`，详见 [ov7725_experiments.md](./ov7725_experiments_cn.md) 实验三）**：在 `1/100s` 同场景实拍中，有效动态范围从单帧 10-bit 的 **`9.32 EV`** 逐级提升至 `12B 2F` **`11.16~11.47 EV`**、`14B 3F` **`12.69~13.15 EV`**、`16B 4F` **`14.13~14.60 EV`**（`16B 4F` 较 `14B 3F` 实测再增 **`+1.21~+1.45 EV`**，高光实得 `+0.96 EV` 可将 `1/50s` 压测下 `0.88%` 过曝灯条拉回至 `0.00%`，暗部在散粒噪声区再增 `+2.2~+3.6 dB`）。

### 3.12 JSR 超分连拍模式（`JSR BURST` + 匹配黑场 + 满阱容量参考）
为方便三脚架拍摄多帧同曝光 RAW 序列并直接导入 **Jiangtherapee-Super-Resolution-World-Best（JSR）** 进行多帧超分重建与降噪，固件新增纯运行态挥发选项 `JSR BURST`（`OFF / 7F / 14F / 30F`，位于菜单 `HDR MODE` 正下方，不写入 `c3m1.cfg`，开机复位 `OFF`，零新增 `.bss` RAM）：
- **与 `HDR MODE` 正交组合 & 快门计数规则**：
  - `JSR BURST` + `HDR = OFF`：锁定首帧曝光行、增益与白平衡，连续零 SCCB 抖动采集 `7 / 14 / 30` 张 10-bit 线性化 DNG（左上角显示 `JSR7 / JSR14 / JSR30`），每张实际曝光快门计数 `+1`（连同黑场共 `N + 1` 次）。
  - `JSR BURST` + `HDR = 12B 2F / 14B 3F / 16B 4F`：连续拍摄 `7 / 14 / 30` 张机内流式合成的 12/14/16-bit 线性 HDR DNG（左上角显示 `H12x7 / H14x14 / H16x30`）；**首帧标定并锁定整组 `ratio_q8`、`WhiteLevel`、`BaselineExposure`**，后续全部亮帧与黑场完全复用同一套标定系数以消除帧间亮度微抖；快门计数与独立 HDR 一致，按实际物理曝光次数累计（每组 HDR `+nf`，连同黑场共 `(N + 1) × nf` 次）。
- **目录与文件命名、黑场提示及后置删单帧开关（`DELETE HDR SOURCE`）**：
  - 子目录以本次连拍第一张照片编号加张数后缀命名：`0:CAYE_CAM/YYYYMMDD/CDIxxxxx_7`（或 `_14` / `_30`）；`playback.c` 自动识别此类 JSR 子目录并将整组折叠为 1 条回看条目，默认选取首张代表亮帧（`CDIxxxxx.dng` 或 `CDIxxxxx_hdr.dng`）渲染 1X / CLIP / INFO / 1:1 放大，在底栏与 `INFO` 页以品红色标注具体拍摄类型（`JSR 7F/14F/30F` 或 `J7/J14/J30 H12/H14/H16`），`INFO` 页汇总目录内实际亮帧数、黑场完整性及整组体积，删除时二次确认整组清理目录。
  - 目录内文件命名与普通 / HDR 模式完全一致：10-bit 模式亮帧为 `CDIxxxxx.dng`，黑场为 `CDIyyyyy_dark.dng`；HDR 模式亮帧为 `CDIxxxxx_0.._(nf-1).dng` + `CDIxxxxx_hdr.dng`，黑场为 `CDIyyyyy_0.._(nf-1).dng` + `CDIyyyyy_dark.dng`。
  - 拍摄流程：按快门 → 3 秒脚架自拍倒计时（`JSR DELAY 3s..1s`，可按 `ASA/4X/扳手` 取消）→ 连续拍完 `N` 张亮帧（中途帧间按 `ASA` 可安全中止并保留已存帧）→ 弹出全屏醒目提示 **`JSR DARK FRAME / COVER LENS COMPLETELY`**，提醒用户**完全遮挡镜头**后按 `SHOT` 拍摄最后一张黑场 `CDIyyyyy_dark.dng`（也可按 `ASA` 跳过）→ 若菜单 `DELETE HDR SOURCE`（位于 `HIDE HDR SOURCE` 下方，`c3m1.cfg` schema v12，默认 `OFF`）开启，则在**全部亮帧与黑场拍完并合成完毕后**统一删除所有 `_0.._(nf-1)` 包围单帧（独立 `HDR MODE` 模式亦同步受此开关控制），最后恢复取景并一次写 Flash 更新 `ShutterCount`。
- **JSR 满阱容量（Full Well Capacity, 电子数 $`e^-`$）参数换算与参考表**：
  - **传感器基准**：OmniVision OV7725（`6.0 µm` 像素）数据手册标称阱容 `17,000–26,000 e⁻`；基于 C3M1 实机 `ISO 100` 平滑块光子转移斜率（PTC）实测估算 $`K_{12} \approx 4.5\ e^-/\text{ADU}_{12}`$，有效基准满阱容量 $`\text{FWC}_{\text{ISO 100}} \approx \mathbf{18,000\ e^-}`$（`17,000–20,000 e⁻`）。
  - **随 ISO 变化规律**：模拟增益 $`g = \text{ISO} / 100`$ 使单电子对应的数字输出放大 $`g`$ 倍，ADC 在 $`1/g`$ 物理电子数处提前饱和，故单帧等效满阱容量按增益反比下降：
    $$\text{FWC}_{\text{single}}(\text{ISO}) = \frac{\text{FWC}_{\text{ISO 100}}}{\text{ISO} / 100}$$
  - **随多帧 HDR 合成变化规律**：机内 HDR 合成保留最长曝光帧在暗部/中灰段的线性刻度（1 ADU 对应同 ISO 单帧的同一光子数），并将 `WhiteLevel` 拓展 $`M`$ 倍（实测 `12B 2F`: $`M \approx 4.1\times`$；`14B 3F`: $`M \approx 16.8\times`$；`16B 4F`: $`M \approx 65\times`$）。在 JSR 归一化至 `[0, 1]` 的泊松散粒噪声模型 $`\mathrm{Var}(x) = x / \mathrm{FWC}_{\text{eff}}`$ 下：
    - **暗部/中灰主导等效值（首选）**：$`\text{FWC}_{\text{HDR}} = M \times \text{FWC}_{\text{single}}(\text{ISO})`$；
    - **亮部/高光接管段注意**：当像素超过最长帧饱和点、改由短曝光帧乘以倍率 $`r`$ 接管时，局部散粒噪声方差会随 $`r`$ 放大，局部有效满阱逐级回落趋近 $`\text{FWC}_{\text{single}}(\text{ISO})`$；若大面积高光场景下觉得 JSR 亮部降噪偏弱或微噪，可将填入的满阱容量适当下调至表中 HDR 值的 `1/2 ~ 1/4`。
  - **重要提醒**：`7F / 14F / 30F` 连拍张数**不会**改变单张 DNG 的满阱容量！JSR 填入的是**单张输入 DNG** 对应的有效满阱电子数，软件内部会自动按输入帧数累计总光子统计，**切勿再乘以 7 / 14 / 30**。

| ISO（增益） | 单帧 `10-bit` DNG | `12B 2F` HDR（$`M \approx 4.1\times`$） | `14B 3F` HDR（$`M \approx 16.8\times`$） | `16B 4F` HDR（$`M \approx 65\times`$） |
| :--- | :---: | :---: | :---: | :---: |
| **`ISO 100` (`1×`)** | **`18,000 e⁻`** | `~74,000 e⁻` | `~302,000 e⁻` | `~1,170,000 e⁻` |
| **`ISO 200` (`2×`)** | **`9,000 e⁻`** | `~37,000 e⁻` | `~151,000 e⁻` | `~585,000 e⁻` |
| **`ISO 400` (`4×`)** | **`4,500 e⁻`** | `~18,500 e⁻` | `~75,500 e⁻` | `~292,000 e⁻` |
| **`ISO 800` (`8×`)** | **`2,250 e⁻`** | `~9,200 e⁻` | `~37,800 e⁻` | `~146,000 e⁻` |
| **`ISO 1600` (`16×`)** | **`1,125 e⁻`** | `~4,600 e⁻` | `~18,900 e⁻` | `~73,000 e⁻` |
| **`AUTO ISO 3200` (`31×`)** | **`~580 e⁻`** | `~2,400 e⁻` | `~9,750 e⁻` | `~37,700 e⁻` |

> **数据来源说明**：`ISO 100` 基准 `18,000 e⁻` 系 Python 离线脚本对真机实拍 DNG 平滑块方差斜率拟合并结合 OV7725 手册标称（`17,000–26,000 e⁻`）交叉印证的**估算值**；表中 `ISO 200..3200` 与 `12B/14B/16B HDR` 数值均为基于该单点基准按增益比与实测 HDR 扩展倍率（`M`）进行的**理论公式外推**。若更换不同批次 OV7725 机身或需要更高精度，可通过均匀白墙平场双帧差分 PTC 实测复核 `ISO 100` 基准后同比例缩放。

---

## 4. 四语菜单系统与 SD 卡二进制配置（`CAYE_CFG/c3m1.cfg`）

### 4.1 为什么将配置固化在 SD 卡而非内部 Flash？以及快门计数页磨损均衡
- 避免频繁切换 ISO / 调整菜单反复擦写 STM32F103 单 Bank 内部 Flash（页擦除会阻塞中断 20~40 ms 且存在擦写寿命限制），内部 Flash 仅保留位于最后 64 KB 保留区起点的 `0x08070000` 快门计数页（链接脚本 `bootloader/STM32F103ZETX_BL.ld` + `app/STM32F103ZETX_APP.ld` 硬锁固件上限 `64 KB + 384 KB = 448 KB = 0x08000000..0x0806FFFF` 防止越界覆写）。
- **快门计数页自动识别与 1,022 槽磨损均衡（`Drivers/BSP/STMFLASH/stmflash.{h,c}`）**：
  - 单页 `2 KB`（1,024 半字）支持 **`STOCK`**（原厂单槽：`slot[0]` 存计数值、`slot[1..1023] = 0xFFFF`）与 **`WEAR-LVL`**（`slot[0..1021]` 顺序追加写 + 页尾 `slot[1022..1023] = 0x574C / 0x4333` `"C3WL"` 魔数，写满 1,022 次才擦 1 次页，寿命 > 1,000 万次）两种格式；开机与写盘自动通过页尾魔数判别，并通过 **`CAMERA SETTINGS > COUNTER FORMAT`** 开关热切换（低电 `<3.25V` 拦截）。
  - **`STOCK → WEAR-LVL` 零擦除原地升级**：检测到 `slot[1..1023]` 全 `0xFFFF` 时直接补写页尾 `"C3WL"` 魔数（0 擦除、无断电窗口）；**`WEAR-LVL → STOCK` 降级**：擦页后仅写 `slot[0] = 最新计数`，与原厂格式 100% 字节一致。
  - **翻页防掉电顺序与 2 KB `.bss` 回收**：满槽擦除后严格先写 `slot[0]`、最后写 `magic_lo / magic_hi`（写魔数前掉电仍可按 `STOCK` 无损读回 `slot[0]`）；全路径校验 `HAL_FLASH_*` 返回值并立即回读比对，保留 `0xFFFF` 作空槽哨兵（`shutter_count_add()` 将有效计数回绕至 `1..65534`）；彻底移除原厂 `g_flashbuf[1024]`，永久回收 **`2,048 B` `.bss`**。
- **坏卡/无卡分级菜单访问**：插卡但未格式化或文件系统损坏时仍允许进菜单（底栏提示 `CARD ERR`）并执行 `FORMAT SD` 救卡；无 SD 卡时亦允许进菜单查看 `CAMERA INFO`、切换片内 Flash `COUNTER FORMAT` 及临时调节参数（底栏提示 `NO SD`、确认时显示 `UNSAVED` 不触碰 FatFs）；若在菜单打开期间热拔已插入的 SD 卡，菜单会立即检测到 `SDOK` 变化并安全退出、卸载文件系统。

### 4.2 80 字节二进制配置文件格式（schema v24）与无损迁移
配置结构 `c3m1_cfg_t`（`Core/Inc/c3m1_cfg.h`，`_Static_assert(sizeof == 80)`）保存在 `0:CAYE_CFG/c3m1.cfg`：
- 头部校验字段：`magic (0x314D3343 = "C3M1")`、`schema_ver (24)`、`struct_size (80)`、`fw_major / fw_minor / fw_patch`（由 `Makefile` 自动从最新 Git tag 解析注入 `build/fw_version.h`，仅作记录不再因小版本升级而重置用户配置）。
- 业务设置字段：覆盖 `iso_idx`（`A` 档 ISO `0:AUTO..5:1600`）、`max_auto_iso`、`min_auto_sht`、`flicker_mode`、`bat_disp`、`film_lever`、`hist_en`、`peak_color`、`grid_en`、`save_mode`、`wb_mode`、`debug_info`、`ev_comp`、`meter_mode`、`auto_sleep`、`boot_clock`、`saved_epoch`、`pb_skip_brk`、`del_hdr_brk`、`lens_focal_mm`、`lens_fnum_x10`、`lens_distort`、`lens_vignette`、`lens_dist_incam`、`lens_profile`、`high_iso_nr`（v18）、`anti_alias`（v18）、`color_mode`（v19）、`lens_cx_off / lens_cy_off`（v20，`-64..+64` VGA 像素光心偏移）、`shutter_dial / rel_dial_pos`（v21，`0=MARKED` / `1=RELATIVE` 快门波轮模式与 `A` 档记忆快门档位）、`exp_mode / man_iso_idx / s_dial_pos / m_dial_pos / mode_ev_comp[4]`（v22，`0=P / 1=A（默认，原生波轮+ASA）/ 2=S / 3=M` 与各模式独立记忆的 ISO、手动快门及曝光补偿）、`language`（v23，`0=EN / 1=zh-CN / 2=zh-HK / 3=ja`）以及 `lut_strength / lut_vf_mode / lut_file[16]`（v24，`0:100%..3:25%`、`0:ON / 1:OFF` 实时取景 3D LUT 监看开关及当前 `0:/LUTS/*.c3f` 文件名）。
- 尾部校验字段：IEEE 802.3 `crc32`（覆盖前 76 字节）。
- **加载与无损迁移策略**：开机及热插卡挂载时依次验证 `文件大小`（80 B，或兼容旧版 40 B v10–v14 / 44 B v15–v16 / 48 B v17–v19 / 52 B v20–v21 / 60 B v22 / 64 B v23）→ `magic/schema/struct_size` → `crc32` → 各字段枚举范围；遇到 v10–v23 旧配置时自动无损迁移（按需补齐 `lut_file = ""`、`lut_strength = 100%`、`lut_vf_mode = ON (0)`、`language = EN`、`exp_mode = A`）并在内存重签（下次保存时落盘为 80 B），实现跨版本升级零配置丢失。
- **取景态 ISO / EV / 波轮防抖落盘**：在 `A/M` 短按 `KEYISO` 切换 ISO、在 `P` 拧动波轮调节 `EV COMP`、在 `A/S/M` `RELATIVE` 模式下拧动波轮或在 `S/M` `MARKED` 模式下切换手动快门（`0..14`）均触发 `1200 ms` 延迟保存定时器（并在拍照、进菜单/回看或休眠前强制立即刷盘），避免连续操作时反复触发 SD 卡写操作。
- **SD 卡外置滤镜引擎（彩色 3D LUT + 专用黑白 LUT）与实时 `16×32×16` 取景监看（`Core/Inc/c3m1_lut.h`、`Core/Src/c3m1_lut.c`、`scripts/cube_to_c3f.py`、`scripts/gen_candy_lut.py`、`scripts/gen_clear_s_lut.py`、`luts/candy.{c3f,cube}`、`luts/candy_2.{c3f,cube}`、`luts/clear_s.{c3f,cube}`、`luts/ink_bw.c3f`、`luts/silver.c3f`）**：
  - **统一 `.c3f` 二进制格式与内置 `CANDY` / `CANDY 2` / `CLEAR`（糖果色 / 糖果色 2 / 清透）3D LUT**：单一 `.c3f` 包头（`32 B`、`"C3F1"`、`version=1`）按 `grid_size` 区分两种载荷：`grid_size=9` **彩色 3D LUT**（`2,224 B`：`9×9×9×3 = 2,187 B` RGB8 3D LUT + `1 B` 对齐 + `4 B` IEEE CRC-32）与 `grid_size=1` **专用黑白 1D LUT**（`292 B`：`flags & 0x01`、`reserved[0..5]` 存小端 `uint16_t` 线性 RGB 权重 `(wr, wg, wb)` 严格之和为 `256` + `256 B` 1D sRGB 影调表 + `4 B` IEEE CRC-32；`_end` 以上物理栈空间 `9,912 B`，最深 AEB 彩色 Super16 + LUT 调用链实测 `~6.8–7.0 KB < 8,704 B` `_Min_Stack_Size`）。除 SD 卡外置 `.c3f` 外，内置 **`糖果色`（`CANDY` / `キャンディ`，`C3M1_COLOR_CANDY = 4U`，对应 `luts/candy_2.c3f` 新版肤色保护，角标 `CND`，`"C3M1 Candy"`）**、**`糖果色 2`（`CANDY 2` / `キャンディ 2`，`C3M1_COLOR_CANDY2 = 5U`，对应 `luts/candy.c3f` 经典原版，角标 `CND2`，`"C3M1 Candy 2"`）** 与 **`清透`（`CLEAR` / `クリア`，`C3M1_COLOR_CLEAR = 6U`，对应 `luts/clear_s.c3f` 清透透明感，角标 `CLR`，`"C3M1 Clear"`）** 在菜单循环中排在 `彩色` 之后（`彩色 -> 糖果色 -> 糖果色 2 -> 清透 -> 黑白 -> 高反差黑白 -> 红滤镜黑白`，保持旧版 `c3m1.cfg` 的 `0..5` 枚举兼容），将三套 `2,187 B` `9×9×9` 查表固化于 Flash `.rodata`（`Core/Inc/c3m1_lut_candy.h`，`0 B` 新增 `.bss`）并由 `c3m1_lut_load_builtin_for_mode()` 加载，无 SD 卡亦可用，与 `16×32×16` 实时取景、直出 JPEG、DNG 缩略图、DNG 1.4 内嵌滤镜及 `LUT STRENGTH` 强度无缝贯通。`c3m1_lut_load_file()` 借用 8 字节对齐的 `s_bayer_strip` 尾部加载校验，零额外栈开销且坏文件绝不破坏当前生效滤镜；`c3m1_lut_scan_dir()` 扫描 `0:/LUTS/` 并按字母序保序维护前 16 个有效 `.c3f` 文件。
  - **专用黑白跳 CCM 管线（`grid_size=1`）**：激活 `grid_size=1` 专用黑白 `.c3f` 时，直出 JPEG 直接路由至 `jpeg_encode_bayer_vga_gray()`（单通道灰度 Baseline JPEG，跳过 3×3 彩色 CCM、色度降噪与 Cb/Cr 编码），DNG/HDR 嵌入 `160×120` 缩略图调用 `c3m1_color_bw_cam12_to_y8_w()` / `c3m1_color_hdr_to_bw_y8_w()`，`LUT STRENGTH`（`100%..25%`）同时将 `(wr, wg, wb)` 向中性 `(64, 174, 18)` 平滑混合（保持严格和 `256`）并将 256 级影调表向线性恒等混合（复用 `s_lut.lut[256..511]` 缓存，零额外缓冲）。
  - **高速 `9×9×9` 差分四面体核心（`grid_size=9`）**：利用全域恒等 `cell = v >> 5`（零 `>= 2048` 分支）、`512 B` Flash 小数表 `k_lut_frac[256]` 及差分 Sakamoto 插值（每像素仅 9 次乘法、零 `clamp`、Thumb-2 单条 `ADD ..., ASR #8`）；`c3m1_lut_apply_rgb8_planar()` 按 16 像素 MCU 行批量处理（将 `strength_idx` 提到循环外），覆盖畸变与非畸变直出 JPEG，DNG/HDR 嵌入 `160×120` 缩略图使用 `c3m1_lut_apply_rgb8()`。
  - **零额外 SRAM `16×32×16` 实时取景 LUT**：`c3m1_lut_vf3d_prepare()` 惰性预烘焙 `8,192` 项（`16,384 B`）小端 RGB565 表到 `s_bayer_strip` 空闲尾部 `C3M1_VF_LUT3D_OFFSET = 18×640 + 320 = 11,840 B`（`28,224 <= 32,200 B`，与 `vf_ring` / `aa_clean` / `peak_g` 严格互不重叠）：彩色 3D LUT 融合 `1.75×` 取景饱和度补偿 + `9×9×9` 四面体 LUT + 强度，专用黑白 LUT 跳过饱和度补偿、在 gamma-2.0 线性光下按自定义权重混色（`lut_isqrt_u16_round()`）并查 256 级影调表输出严格中性 RGB565（`y5 * 0x0841U`，零偏绿）。任何非取景借用方（`c3m1_jpeg_get_scratch_buf()` / `c3m1_jpeg_encode_bayer_vga()`）自动失效缓存，取景侧通过 `c3m1_jpeg_get_vf_scratch_buf()` 复用。全部 6 条取景解拜耳路径（`1X raw/AA/warp/vig`、`4X`）及 `camera_show_latched_preview()` 均通过 `2×2` Bayer 有序抖动 + 单次 `LDRH` 直查（`vf_lut3d_pack_rgb565()`），并由 `CAPTURE ASSISTANTS > LUT PREVIEW`（`g_cfg.lut_vf_mode`）独立开关。

### 4.3 菜单交互、四语 CJK 渲染引擎、机内格式化与版本哈希注入
- **四语菜单本地化与 2-bit 抗锯齿 CJK 渲染器（`c3m1_i18n.{h,c}`、`c3m1_ui_text.{h,c}`、`c3m1_cjk_font.h`、`scripts/gen_cjk_font.py`）**：全量覆盖 8 页两级菜单、49 个条目（非 App 构建下 48 个）、参数滑尺弹窗、确认弹窗、`CAMERA INFO` 与开机日期/时间界面的 `ENGLISH` / `简体中文`（`zh-CN`）/ `繁體中文`（香港繁體 `zh-HK`）/ `日本語`（`ja`），术语逐条溯源 Leica M11/Q3/SL3、Sony 中/港/日与 Pentax K-3 官方手册（`main.c` 中底层工程界面 `PC LINK` 与 `FIRMWARE UPDATE` 有意保持纯英文 ASCII）。构建脚本 `scripts/gen_cjk_font.py` 从 `Noto Sans CJK SC / HK / JP` Regular 精准按需光栅化去重 `16×16` / `12×12` 2-bit 抗锯齿子集字库（`439` 个 16px + `184` 个 12px 字形，`36.3 KB` App Flash、`0 B` `.bss`，并通过显式 HK/JP 异体覆盖表保留香港与日文地区字形），并在生成期自动校验四语全页/弹窗/系统信息在 `320×240` 下零像素重叠。运行期 `c3m1_ui_text.c` 以纯整数 4 级 RGB565 混合解码渲染 UTF-8（零浮点、零堆），ASCII 复用 Bootloader `lcd_show_char()`、CJK 直写 `lcd_set_window()` / `lcd_wr_pixel()`，无需改动 Bootloader ABI。
- **按键解耦**：`KEY4X (PF3)` 采用“松手触发短按（切换 1X/4X 放大）、按住 ≥ 600 ms 触发长按（进入菜单）”；`KEYISO (PF1)` 采用“松手触发短按（切换 ISO / 菜单返回 / 休眠唤醒）、按住 ≥ 600 ms 触发长按（手动休眠并保存时间）”；退出菜单时等待顶板按键全部释放再调用 `key_init_state()`，防止按 `SHOT` 选 `EXIT MENU` 后误触发快门。
- **可配置 4 段 P 曲线**：菜单中的 `MAX AUTO ISO`、`MIN AUTO SHUTTER`、`ANTI-FLICKER` 直接驱动软件 AE 闭环（`50HZ` 折点 `1/100↔1/50`，`60HZ` 折点 `1/120↔1/60`，`OFF` 直连）；当 `MIN AUTO SHUTTER` 允许慢于 `1/50s`（如 `1/25 / 1/15 / 1/8`）且暗光下 ISO 已顶至上限后，P 曲线进入第 4 段继续放慢快门（预览仍保 45 fps / 15F，拍照自动走慢门单帧原子曝光路径）。
- **零额外 RAM 机内格式化（`FORMAT SD`）**：开启 `FF_USE_MKFS = 1` 并修复 `sd_diskio.c` 中 `GET_BLOCK_SIZE` 返回值（`1` 扇区而非旧版 `512` 字节）；`f_mkfs()` 复用 DNG 写盘静态缓冲 `s_sd_io_buf[4096]`（零额外 SRAM 开销），使用 `FM_ANY` 自动按卡容量格式化为 FAT32（≤32 GB）或 exFAT（≥64 GB），格式化前检查 `>= 3.25V` 与二次确认，完成后自动重挂并重建 `CAYE_CAM` 与 `CAYE_CFG/c3m1.cfg`。
- **构建期自动版本与短哈希**：`Makefile` 在编译前自动生成 `build/fw_version.h`（带 `cmp -s` 变更检测避免无意义全量重编），定义 `FW_VERSION_STR` 与 `FW_GIT_HASH_STR`（工作区有改动时自动追加 `-dirty`），显示于开机动画、菜单底栏及 `CAMERA INFO` 页面。
- **隐藏离线 CMOS 物理真随机 256 位密钥二维码工具（`Core/Inc/c3m1_trng_qr.h`、`Core/Src/c3m1_trng_qr.c`、`main.c` 中 `trng_qr_run_modal()`）**：在 `CAMERA INFO`（`menu_show_system_info()`）中通过长拉过片拨杆 `BTN_EVT_FILM_LONG`（`FILMKEY ≥ 600 ms`）静默触发（菜单界面零提示，仅文档记录）。复用空闲的 `32.2 KB` `s_bayer_strip` 共享缓冲（经 `c3m1_jpeg_get_scratch_buf()` 获取并自动失效取景 3D LUT 缓存；仅 `4 B` 静态序号计数、`0 B` 额外 `.bss`；二维码编码器通过原地 bit-1 功能区标记将峰值栈压至 `400 B`，即 `c3m1_qr_encode_v4m` `328 B` + `qr_rs_ec18` `72 B`），按四档平滑自适应曝光（`459L@0xFF` / `45L@0x70` / `5L@0x30` / `1L@0x00`）连续采集 OV7725 GRBG 原始 RAW 帧对（步长 9 行抽样 `48 行 × 640 像素`，覆盖全部 4 个拜耳通道），校验双向与空间时间噪声健康阈值（`pair_active >= 6144`、`pair_pos >= 2048 && pair_neg >= 2048`、`active_rows >= 24`，单档最多尝试 4 组并自动补采至至少 2 组健康帧对且累计正负差分各 `>= 6144`，VSYNC 超时立即退出并区分 `SENSOR ERR` / `LOW ENTROPY` fail-closed 提示），将原始帧、逐像素差分、VSYNC `SysTick` 时钟抖动及电池 ADC 读数送入纯整数 FIPS 180-4 SHA-256（16 字滚动消息表且每次压缩后清零局部 `w[16]`）提取 32 字节密钥，经 RFC 4648 Base64 编码为 44 字符并生成 ISO/IEC 18004 正极性 QR Code Version 4-M（`33×33`、15% 容错、2 组 RS 块、8 掩码惩罚优选），在延续菜单配色体系的前提下以纯黑（`0x0000`）暗模块配低眩光暗青（`0x238E`，约 13.5% 屏幕发光量，防止手机扫码自动测光过曝晕光）4 模块静区底与 `0x194A` 钢蓝边框、搭配 `YELLOW`/`CYAN`/`0x9CD3` 菜单文字色渲染至 LCD（`4 px/模块`经 `lcd_set_window()` 流式直写）。按 `SHOT` 重新采样前先清空屏幕上残留的旧二维码与明文，渲染完成后立即通过 `c3m1_secure_zero()` 擦除密钥、Base64 文本、二维码矩阵与采样缓冲，并在退出或休眠时无条件清零、恢复取景曝光并重新冻结 AL422B FIFO。
- **无线光学固件与滤镜接收器（`C3OPT v1`：`Core/Inc/c3m1_opt_rx.h`、`Core/Src/c3m1_opt_rx.c`、`main.c` 中 `opt_rx_run_modal()`、离线网页发码器 `tools/c3m1_optical_tx.html`）**：在 `CAMERA SETTINGS > PC LINK` 界面通过长拉过片拨杆（`BTN_EVT_FILM_LONG ≥ 600 ms`，底栏提示 `LEVER:OPT RX`）进入，并在 VSYNC 等待、取景扫描行与 FIFO 阶段全链路轮询 `ASA` 前沿实现短按即时返回。采用 `48×36` 8 色（`3 bit/格`，`1,632` 数据格 = `612 B/帧`）光学网格，四角布置 `3×3` 黑环白心定位标，四边各置 8 色参考校准条（抗反光中间双值中位数 + 2D 空间线性插值 RGB 原型分类，自动抵消屏幕色温、OV7725 串扰与轻中度镜头暗角）。内嵌**双层 GF(256) `0x11D` 前向纠错**：内层空间 3 路交织 **`RS(204, 176)`**（单帧可原地修复最多 `42 B` 连续反光/噪点突发错）+ IEEE `CRC-32` 输出对齐 SD 扇区的 `512 B` 块；外层时间系统化 **Cauchy `RS(K+M, K)`**（每组 `K ≤ 16` = `8 KB` 条带，默认 `8 FPS / M = 4` 校验帧，每组任意丢 4 帧通过 `e×e` 高斯消元秒级还原，并支持 SD 卡暂存跨轮补洞及配合底栏 `MISS:` 编号的浏览器 `Only Stripes` 定向补传）。全程复用空闲 `32.2 KB` `s_bayer_strip`（接收峰值 `31,852 B`、`0 B` `.bss`、零浮点、零 Bootloader ABI 改动），采用**降频取景 + 每帧新鲜角点 AL422B 流水线**：Pass 1 在瞄准阶段与锁定后每 4 帧中的 1 帧（`~3 Hz`）单遍输出单 G `320×240` 单色实时取景（内联叠加 50% 半透明顶/底栏、实时对比度归一化合焦锐度读数 `FOC:cur/pk`、4 角绿色锁定十字、分段条带进度条，并统一由菜单 `DEBUG INFO` 控制诊断条），其余 3/4 锁定帧执行零 LCD 局部带状缩略图读取（`opt_rx_sample_thumb_bands()`，`~15–18 ms`）+ 当帧新鲜局部角点追踪（`c3opt_track_corners()`）；Pass 2 结合菜单已配的 `lens_distort` 与光学中心偏移 `lens_cx_off / lens_cy_off`（带粘滞锁定的 `k1` 候选回退），以 32 位 `SDIV` 列递推透视单应矩阵完成行分桶（`c3opt_build_pass2_buckets()`），按紧致 4 字节对齐 `[lo..hi]` 区间顺扫 FIFO（`opt_rx_sparse_sample()`）。**端到端 `BCJ + LZMA1` 流式压缩（`C3Z1`，`flags` bits `3..4`）**：`tools/c3m1_optical_tx.html` 内置零依赖纯 JS 的 ARM Thumb-2 `BL` BCJ + 标准 `LZMA1（dict = 16 KB, lc = 2, lp = 0, pb = 2）` 编码器（支持 `Compress: Auto / Off`，不可压缩的小 `.c3f` 滤镜自动回退原文），可将 `290.5 KB` 固件包在约 `150 ms` 内压至 `~176.7 KB`（`60.8%`，`22` 条带，`8 FPS / FEC 4` 下约 `54 秒` 传完）；收满 100% 后 `c3opt_lzma_decompress()` 复用空闲 `32.2 KB` scratch（`30,320 B` LZMA 工作区 + 尾部放置第二路 `FIL` 句柄，`0 B` `.bss`）在 SD 卡流式解压并绘制进度条，通过原始长度与全文件 IEEE `CRC-32` 校验后原子替换 `/CAYE_FW/c3m1_app.c3fw` 并直接跳入标准 `FIRMWARE UPDATE` 确认页（`.c3f` 滤镜自动写入 `/LUTS/<name>.c3f`）。同时支持**4 Hz 三帧一致性光学时间同步（`C3OPT_TYPE_TIME = 2`，`"C3TM"` + 本地 `YYYY-MM-DD HH:MM:SS.mmm` + 单调序号 `seq`）**：在开机日期/时间界面（`c3m1_menu_set_clock_ui()`）长拉过片拨杆触发 `opt_rx_time_sync_cb()`，复用同一 `opt_rx_run_modal()` 单色光学接收器（紧凑 `T-SYNC` HUD，显示 `SYNC 1/3..3/3`、无需 SD 卡），对准 `tools/c3m1_optical_tx.html` 的实时 4 Hz `Time Sync` 发码模式，连续校验 3 帧向前递增且帧间时间差与 `HAL_GetTick()` 误差在 `±500 ms` 内的实时帧后，精准对齐下一个整秒边界写入系统时钟。

### 4.4 零闪烁取景叠加层（迷你直方图、常驻峰值对焦、三分构图线）
三项取景辅助全部在 `ov7725_camera_refresh()` 的 DMA 行缓冲（`s_line_buf`）内联合成，**单次 DMA 发送完成、零闪烁、总静态开销仅 512 B SRAM**：
- **64 档实时迷你直方图（`HISTOGRAM` 菜单可开关）**：在 `1/4` 抽样行叠加统计之前（峰值对焦修改像素之前）按 `0.25R + 0.5G + 0.25B` 归入 64 档 sRGB 亮度桶（`128 B`），帧末归一化为 `0..22 px` 柱高（`64 B`）；下一帧在 `y = 192..217`（严格对齐 1X 双行偶奇边界）右下角直接内联渲染 `66×26 px` 暗底直方图与 1/4 刻度线，高光截断 >2% 时右侧边框与高光柱亮红警示。
- **常驻 2D 峰值对焦（`PEAKING COLOR` 菜单选 `RED / YELLOW / WHITE / BLUE`）**：提取解马赛克后 6-bit `G6` 通道（`0..63` sRGB 感知均匀空间），采用水平 1px NMS 细丝 + 对称垂直差分与双行乒乓 `s_peak_g[2][320]` + `s_lut_g6[256]` 零拷贝单遍扫描；使用两张 32 B Flash 亚线性噪声表按增益自适应调整阈值（`1X: 11..18 / 15..22`，`4X: 6..11 / 7..12`，精准匹配 `4X` 滑窗绿均值梯度折半特性并兼顾 `ISO 100–3200` 纯净平场零噪点）；`1X` 开启 U1 抗锯齿时，仅将竖向边缘 NMS 命中镜像到 `y1`（横边保留在 `y0` 维持 1 px 细丝不发粗，竖边连续不断线，背景仍全抗锯齿）。
- **半透明三分构图线（`GRID LINE` 菜单可开关）**：在 `1X` 构图模式下于 `x = 106, 213` 与 `y = 79, 159` 处以 2 条整数指令执行 50% 半透明提亮混合，1px 精细不遮挡主体；两条竖线贯通至屏幕最底端 `y = 239` 且先绘制于底栏之下，使其在底栏区被 50% 半透明暗底自然压暗；`4X` 放大对焦时自动隐藏。
- **无顶线 50% 半透明底栏（取景与全屏回看统一视觉）**：取景底栏（`vf_overlay_osd_row()`）与全屏回看 1X（`CLEAN`/`CLIP`）/ 4X `ZOOM`（`playback.c` 全路径含 18-bit RGB666 与 RGB565）均覆盖完整 `320×240` 画面并在 `y = 220..239` 内联叠加 **50% 半透明暗底**（无顶部分割横线；1X 抗锯齿同步覆盖底栏 20 px 消除 `y = 220` 交界断层）；回看通过 `c3m1_pb_ctx_t.bar_buf` 复用空闲的 `s_osd_bar_buf[12][160]`（0 B `.bss` 增长，最深调用链含中断 `~5,360 B < 6,144 B` `_Min_Stack_Size`），退出回看立即重建取景底栏。

### 4.5 DNG 嵌入预览图（`IFD0` + `SubIFD`）、`OpcodeList3` 镜头矫正与流式 VGA JPEG 直出
- **多 IFD DNG 1.4 布局与无损内嵌滤镜（`Core/Src/c3m1_dng.c`）**：程序化生成固定 `2,048 B` 文件头（所有 EXIF、`OpcodeList3` 与滤镜目录项全开最坏仅占 `1,956 / 2,048 B`），`IFD0` 承载 `160×120×3` 未压缩校准（或已应用滤镜的）RGB 预览图（`57,600 B`，偏移 `0x800`；`ANTI-ALIASING = ON` 时采用 `4×4` 线性光盒式抗锯齿），通过 `SubIFDs (0x014A)` 指向承载完整 `644×480` 无损 Bayer RAW 的 `SubIFD`（`309,120 B` 10-bit Gamma 压扩或 `618,240 B` 16-bit HDR）。开启任意内置（`B&W / B&W HC / B&W RED / CANDY`）或外置 SD `.c3f`（专用黑白 `grid=1` / 彩色 3D `grid=9`）滤镜时，`IFD0` 追加 6 项标准 DNG 1.4 标签并将数据流式写入 **RAW 之后的 4 字节对齐尾部附录**（黑白约 `864 B`、彩色 3D 约 `4,804 B`、普通 `COLOR` 为 `0 B`；纯整数 IEEE-754 `wr_f32_rat_le()` + 分段 Q12 sRGB OETF 实现零软浮点、`+0 B` `.bss`）：`ProfileName (0xC6F8)`、33 点单调 `ProfileToneCurve (0xC6FC)`、`ProfileLookTableDims (0xC725)`（黑白 `[12,2,1]` / 彩色 3D `[12,4,4]` 且对 `ProfileToneCurve` 做逆映射避免双重对比度）、`ProfileLookTableData (0xC726)`、`ProfileLookTableEncoding (0xC7A4 = 1 sRGB)` 以及自包含 `DNGPrivateData (0xC634, "CAYE C3M1\0C3PL")`（内嵌精确 `(wr, wg, wb, tone[256])` 或 `lut[2187]` + `strength_idx`）。机内回放 `playback.c` 解析 `0xC634`（向下兼容旧版 `0x010E`），仅在进入 `4X` 放大（畸变/非畸变、8-bit/16-bit HDR、高感降噪后应用 3D LUT）与 `1X`/`INFO` RAW 回退路径时按需借用空闲 `s_lut.lut`（`+0 B .bss`，退出回放自动恢复当前拍摄 LUT），即使删改 SD 卡 `/LUTS/*.c3f` 也能完整还原单张 DNG 滤镜。
- **镜头预设列表（`LENS PROFILE`）、EXIF 元数据（`FOCAL LENGTH` / `LENS APERTURE`）、DNG 1.4 `OpcodeList3 (0xC74E)` 与全链路机内矫正（标定见 [ov7725_experiments.md 实验 6 / 实验 7](./ov7725_experiments_cn.md)）**：在 `LENS PROFILES` 子菜单中、`FOCAL LENGTH` 正上方提供持久化镜头列表 `LENS PROFILE`（默认 `0 = CUSTOM`；`1 = C3M1 6mm F1.6` 自动填充 `6mm / F1.6 / -0.072 / +1.15`；`2 = C3M1 4mm F2.1` 自动填充 `4mm / F2.1 / 0 / 0`，畸变与暗角待后续标定）：选择已知镜头时自动填充下方 `FOCAL LENGTH` / `LENS APERTURE` / `DISTORTION COMP` / `VIGNETTE COMP`（之后仍允许单独自定义微调），并在 DNG（常规与 HDR）与直出 JPEG 的 `ExifIFD` 写入标准 `LensModel (0xA434)`（如 `"C3M1 6mm F1.6"` / `"C3M1 4mm F2.1"`）；选择 `CUSTOM` 时保持当前四项配置不变，且 EXIF `LensModel` 留空（不写入）；下方依次提供 `FOCAL LENGTH`（`lens_focal_mm ∈ {0, 4..500}`，结构体直接存镜头原始标称毫米值，非零时同步写入标准 EXIF `FocalLength (0x920A)` 及按 `9×` 换算的 `FocalLengthIn35mmFilm (0xA405)`）、`LENS APERTURE`（`lens_fnum_x10 ∈ [0, 320]`，步进 `0.1`、范围 `F0..F32.0`，同步写入 `FNumber (0x829D)`）、`DISTORTION COMP`（`-0.200..+0.200`，步进 `0.002`）、`VIGNETTE COMP`（`0..+2.50`，步进 `0.05`）、`OPTICAL CENTER`（`CX / CY` `-64..+64 px`，步进 `2 px`，切换预设时保留不覆盖）与 `IN-CAM DISTORT`（默认 `OFF`）。`DISTORTION COMP` 与 `VIGNETTE COMP` 固定以 $`m_0 = 400\text{ px}`$ 为镜头固有基准，与机身装配偏心彻底解耦；任意一项非零时在 SubIFD 写入大端序标准 `OpcodeList3`（先在原始镜头坐标执行 `FixVignetteRadial` ID=3：$`g(r) = 1 + k_0 r^2`$，再执行单平面 `WarpRectilinear` ID=1：$`r_{\text{src}} = r(k_{r0} + k_{r1} r^2)`$，写入归一化光学中心 $`c_x = (320 + \text{CX})/640`$、$`c_y = (240 + \text{CY})/480`$，按 DNG 最远角半径 $`m^2 = (320+|\text{CX}|)^2 + (240+|\text{CY}|)^2`$ 自动换算 $`k_0 = k_{0,400} \cdot m^2/400^2`$ 与 $`k_{r1} = \text{clamp}(k_{r1,400} \cdot m^2/400^2, -0.200, +0.200)`$，并按无黑边最大内接 $`k_{r0} = 1 - k_{r1}(d_{\min}^2/m^2)`$（桶形）或 $`1 - k_{r1}`$（枕形）缩放，JSR 黑场自动跳过，`playback.c` 回看对称解析）：
  1. **直出 VGA JPEG（`c3m1_jpeg.c`）**：开启 `IN-CAM DISTORT` 时走 50 行滚动 Bayer 环形缓冲 + 逐 `16×8` MCU `warp_tile_t` 预计算瓦片缓存（`24×14` G + `14×9` R/B，配 32-bit 打包读与共享步长 `r_mm`/`b_mm` 防色溢钳位）+ MCU 四角分段双线性步进 + **白平衡域 Hamilton-Adams 边缘定向 5×5 绿通道引导恒色调重采样**（无削顶 `s_wb_lut[4][256]` + `median4` 色差 + 局部 2×2 同通道 `[min, max]` 防色溢钳位，零 `% 50` 除法，源镜头坐标无削顶线性暗角补偿）；关闭时统一走 `12` 行滑动条带（彩色 4:2:2 `16×8` 与黑白一致）+ Malvar-He-Cutler 5×5 梯度修正解马赛克快路径；
  2. **DNG / HDR 嵌入 `160×120` 缩略图（`main.c`）**：复用 16 行 RGB888 环形缓冲做双线性 `WarpRectilinear` + 线性暗角补偿与 `4×4` 盒式抗锯齿，使机内 1X 回看与桌面相册缩略图严格对齐 Lightroom；
  3. **1X 实时取景监看（`main.c`）**：采用 **64 级融合暗角**（将 Padé 近似 $`g^{1/2.2}`$ 的 Q8 增益表 `s_vf_vig_lut[65]` 按 16 像素段预乘 `g7 = 7·g_q8` / `ng3 = -3·g_q8` 融合进低寄存器 Thumb-2 APB2 流水线 `raw_demosaic_320_to_ring_vig_color()` 的零溢出 `MLA` + `USAT ASR` 指令与黑白 S 曲线前缩放，彻底移除第二遍 RGB565 后处理与 `1,568 B` 暗角查表 `.bss`），配合低寄存器 Thumb-2 `fifo_read_r_320()`、11 节点水平对称 + 单行跨越 4 步二分零溢出 `vf_warp_row_1x()`、U1 行间 50/50 SWAR 混色（`vf_avg_row_be()` `LDRD/STRD`）及 100% 比特精确的 **4 像素 SWAR 峰值平缓区快跳**（`vf_apply_focus_peaking()`，实测从 `10.82 ms` 降至 `4.84 ms`），实机 `DEBUG INFO` 实测满屏 `240` 行 `6mm F1.6`（`DISTORTION COMP=-36`、`VIGNETTE COMP=+1.15`）+ `IN-CAM DISTORT=ON` + `ANTI-ALIASING=ON` + 峰值/直方图/网格全开下彩色单帧仅 **`76 ms`**（`DWT->CYCCNT` 精确 `75.73 ms`，距 `4×22.22 = 88.89 ms` VSYNC 台阶留出 **`~13 ms`** 余量，全部 4 种矫正/抗锯齿组合稳跑 **`9–10 fps`**），`4X` 原生 1:1 放大（$`r \le 0.5`$ 畸变 `< 1.4 px`，始终不重采样以保对焦锐度）降至 **`94 ms`**（稳跑 **`8–9 fps`**）。
- **纯整数流式 VGA JPEG 编码器（`Core/Src/c3m1_jpeg.c`，`Super Fine` Q=96 + YCbCr 4:2:2）**：彩色路径采用 `50×644 B`（`32.2 KB`，分时共享）滑动 Bayer 缓冲 + 逐 `16×8` MCU `warp_tile_t` 瓦片缓存（`2,096 B` 栈空间，与 NR/FatFs 栈帧互不重叠）完成 Malvar 5×5 / Hamilton-Adams 绿通道引导畸变解马赛克 → 12-bit 线性化扣黑 → 无削顶线性暗角与 Gray-World AWB → 保色相高光滚降与双通道饱和去饱和归白 → 去青绿串扰 OV7725 线性 CCM（`[312,-84,28; -28,324,-40; -16,-48,320]/256`）→ 4 KB Flash 精确 `c3m1_srgb4065.h` OETF 查表 → BT.601 **YCbCr 4:2:2**（`SOF0 0x21`，`16×8` MCU，垂直色度全分辨率）→ ISO 自适应三级滑窗降噪 + 带噪点死区 3×3 高斯亮度采集锐化（USM，配 `s_usm_bot_y[640]` 跨 MCU 边界缓存与暗部/白边保护）→ 融合纯整数 IJG Loeffler 8×8 DCT + Annex K **Q=96** 自然序 **Q15** 倒数无除法量化（`ceil(32768/q)`，`q==1` 无溢出）+ 标准霍夫曼编码（零浮点、零堆分配；最深 AEB 彩色畸变调用栈中断前 `6,692 B`，稳居 `_Min_Stack_Size = 0x2200 = 8,704 B` 内）；黑白路径经 `noinline` 兄弟函数 `jpeg_encode_bayer_vga_gray`（栈帧 `1,360 B`）跳过彩色 CCM 直接编码 Q=96 单通道灰度 Baseline JPEG（`SOF0 Nf=1, 1×1 8×8 MCU`）。机内回放（`c3m1_jdec.c` + `playback.c` `jpg_1x_mcu_cb`）原生支持 4:2:2（`16×8`）、4:2:0（`16×16`）与灰度（`8×8`）走快速 2:1 条带 DMA。

### 4.6 统一抗锯齿、三级高感降噪与全链路黑白胶片模式
- **统一抗锯齿管线（`ANTI-ALIASING`，schema v18 默认 `ON`，0 新增 `.bss`）**：
  - **1X 监看 + 快门定格预览 U1 抗锯齿**：在 `IN-CAM DISTORT = OFF / ON` 两条路径上用 Thumb-2 `LDRD/STRD` 8 像素展开执行行间 50/50 混色（`y1 = avg(cur_clean, next_clean)`），借 `scratch` 尾部存放双清洁行与第 3 槽 `peak_g[2]` 实现 `y0` 原地零 `memcpy` DMA，峰值对焦仅叠于 `y0` 保持 1 px 锐线；
  - **成片抗锯齿**：DNG `160×120` 缩略图采用 `4×4` 全区域线性光盒式下采样消除回看锯齿与摩尔纹；直出 VGA JPEG 常规路径采用 Malvar-He-Cutler 5×5 梯度修正解马赛克消除斜线拉链锯齿与红蓝彩边。
- **ISO 自适应三级高感降噪（`HIGH ISO NR`，schema v18 默认 `ON`，0 软浮点）**：
  - **直出 JPEG（`c3m1_jpeg.c`）**：`ISO ≤ 200` 或关闭时旁路降噪（保留采集锐化）；`ISO 250–320` 轻度色度联合双边；`ISO 400–3200` 全程保留 5×5 Malvar / Hamilton-Adams 高解析度解马赛克并随 ISO 渐进叠加 8-bit Gamma 域热/冷像素剔除 + 强力查表色度联合双边 + 保细节轻度亮度双边 + 轻度 DCT AC 柔缩（兼容畸变开/关）；
  - **DNG 1X / 4X 机内回看（`playback.c`）**：按单文件 EXIF `ISO` 与 `HIGH ISO NR` 开关驱动（绝不修改磁盘 DNG），复用共享 `scratch` 尾部实现 1X 缩略图 3×3 联合双边与 4X 放大（畸变/非畸变、8-bit/16-bit HDR）热像素剔除 + 5-tap 色度联合双边 + 3-tap 暗部增强亮度双边，配内联 `cam12→sRGB8` 与单周期 `__USAT`/`__SSAT` 融合 RGB666 抖动输出。
- **全链路黑白胶片模式（`COLOR MODE`，schema v19 默认 `COLOR`，0 新增 `.bss`）**：
  - **色彩科学**：跳过 OV7725 彩色 CCM（避免负权重矩阵带来约 `1.55×` 噪声放大），在线性光域以正权重混色（`B&W`：`(64R + 174G + 18B + 128) >> 8`；`B&W HC` / `ink_bw.c3f`：`(112R + 138G + 6B + 128) >> 8`；`B&W RED` `#25A`：`(168R + 80G + 8B + 128) >> 8`），再经 Flash `.rodata` 三张 256 级单调 S 曲线查表输出影调；
  - **四链路贯通**：取景器采用 64 级严格中性 RGB565 查表（`R5 == G6/2 == B5` 零偏绿、保留彩色峰值与后台 AWB/AE，左上角叠加 `BW/BW+/BWR`）；直出 JPEG 编码真单通道灰度 Baseline JPEG（`SOF0 Nf=1`，S 曲线前执行保颗粒柔和亮度 NR 并跳过色度 NR）；DNG 保持 100% 无损彩色 Bayer RAW 并写 IFD0 `0x010E`（`"C3M1 B&W"` / `"C3M1 B&W HI"` / `"C3M1 B&W RED"`）与黑白嵌入缩略图；回看解析单文件 `0x010E` 还原对应黑白影调与单通道高感降噪，且 `c3m1_jdec` 原生支持 `Nf=1` 灰度 JPEG 1X / 4X / CLIP / INFO（标注 `JPEG GRAY`）。

---

## 5. MicroUSB 调试口硬件分析与 ST-Link SWD RTT 电脑直连

### 5.1 为什么 MicroUSB 调试口（`USB1`）不能直接作为 USB 设备连电脑？
经核对原厂《主板电路图.pdf》，即使物理断开 `VBUS`（避免 5V 灌入 `VCC3.3` 烧毁主板），`USB1` 也**无法**在不飞线改板的前提下作为标准 USB 设备连接电脑：
- **`USB1` 实际引脚连接**：`Pin1 (VBUS) = VCC3.3`、`Pin2 (D-)` 经 `R11 (100Ω)` 接 `PA13 (SWDIO)`、`Pin3 (D+)` 经 `R12 (100Ω)` 接 `PA14 (SWCLK)`、`Pin4 (ID) = NRST`、`Pin5 = GND`。
- **硬件 USB FS 不可复用**：STM32F103ZET6 唯一片上 USB FS 控制器硬连在 **`PA11 (USB_DM)` / `PA12 (USB_DP)`**（不支持 AFIO 重映射），且主板原理图中 `PA11 / PA12` 与 `PA9 / PA10 (USART1)` 均**完全悬空未引出**；侧面 Type-C 充电口 `USB3` 为 6-pin 纯充电座（仅电源与 CC 下拉电阻，无 `D+/D-`）。
- **软件 Bit-Bang Low-Speed USB 亦不可行**：
  1. 缺少外部 `1.5 kΩ` 上拉电阻（USB 主机通过 `D-` 经 `1.5 kΩ` 上拉至 `3.3V` 识别低速设备；STM32 内部弱上拉约 `40 kΩ`，与主机 `15 kΩ` 下拉分压仅约 `0.9 V < 2.0 V` 门限，且线上串联 `R11/R12 = 100Ω` 超出 USB 规范）；
  2. USB 1.1 Low-Speed 协议禁止 Bulk 端点，既不能枚举为标准 U 盘（MSC）也不能作串口（CDC），仅能靠 HID 控制/中断传输跑几 KB/s；
  3. 复用 `PA13/PA14` 为普通 GPIO 会禁用 SWJ-DP 调试口，一旦配置出错或死循环极易导致 ST-Link 无法直连，需要拆机短接 `BOOT0`。

### 5.2 最稳免改板方案：ST-Link V2 SWD + SEGGER RTT 双向主机桥
复用现有 ST-Link V2 的 SWD 链路与 OpenOCD 0.12+ 原生 `rtt` 服务器，在不改动任何硬件、不占用串口引脚、不复位芯片的前提下，通过独立菜单界面实现电脑与相机的双向通信与 SD 卡文件拉取：
- **底层传输与共享文件引擎（`Core/Src/c3m1_rtt.c`、`bootloader/Src/bl_rtt.c`、`C3BL ABI 2.0`）**：
  - 全局唯一 72 字节 `_SEGGER_RTT` 控制块（`_Static_assert` 锁定 ABI）、`Up[0] = 2,048 B`（`NO_BLOCK_SKIP`）与 `Down[0] = 1,024 B`（支持 512 B 分块流控上传）常驻 `BL_RAM`（`0x20000000..0x200015DF`），总计 `3,144 B` `.bss`，经 `C3BL` 跳转表（`rtt_init/read/write/cmd_ls/cmd_get/cmd_put`）供 Bootloader 与 App 复用。
  - `c3m1_rtt_init()` 在 Bootloader → App 跳转时幂等保留已激活控制块，并分字节写入 `"SEGGER RTT"` 魔数加 `__DMB()` 内存屏障，保证 Flash `.rodata/.data` 中不存在重复魔数字符串，OpenOCD 扫描 `0x20000000..0x20010000` 唯一精准命中 `_SEGGER_RTT`。
  - Bootloader 救砖模式（开机按住 `4X` / `APP CRC INVALID`）与 App **`CAMERA SETTINGS > PC LINK`** 共享同一套零 stdio `ls` / `get` / `put` 引擎，即使 App 损坏或无读卡器也可通过 `push-fw --flash`、`flash`、`boot` 一键救砖。
- **独立菜单项与专有联机界面（`menu.c` + `main.c`：`MITEM_SWD_LINK` / `swd_link_run_modal()`）**：
  - 位于 `CAMERA SETTINGS > PC LINK`（`FIRMWARE UPDATE` 正上方）；按 `SHOT` 进入独立全屏联机界面，按 **`ASA`** 随时中断传输并安全退出返回子菜单（退出前等待按键松手并重置按键状态，避免连带退出主菜单）。
  - **彻底隔离取景器与 1 ms 低延迟响应**：进入菜单时 AL422B FIFO 已锁停（`WEN=0`），取景主循环零额外代码且与 SDIO/RTT 完全解耦；联机界面以 `1 ms` 周期轮询 RTT 并实时在屏幕渲染 3 线安全提示、连接状态、最近命令、SD 容量、1 Hz 实时时钟/电量与文件传输进度条；同步支持 SD 卡热拔检测、活跃传输期间防自动休眠与低电保护。
  - **支持命令**：`ping`、`help`、`status`（固件版本/哈希、电池电压与百分比、取景统计、快门数、增益、WB、4 通道黑电平、SDIO 频率与剩余空间）、`time`、`sync YYYY-MM-DD HH:MM:SS`（同步时钟并立即落盘至 `c3m1.cfg`）、`log 0|1`（1 Hz 状态遥测流）、`ls [path]`（借用 `s_sd_io_buf` 放 `FILINFO` 零栈膨胀）、`get <path>`（1 KB 分块读取、流式计算 IEEE 802.3 `CRC32`、屏幕进度条 + LED1 闪烁，支持按 `ASA` 即时中止并安全关文件）、`put <size> <crc32> <path>`（512 B 分块流控接收、自动创建父目录、4 KB 对齐 DMA2 写 `_swd.tmp` 校验 CRC-32 无误后原子重命名，支持 `push-fw` 免读卡器推送 `.c3fw` 升级包）。
- **零依赖电脑端 CLI 与实机吞吐（`scripts/c3m1_swd.py`）**：纯 Python 标准库封装 `openocd` 原生 `rtt setup/start/server`（不发 `reset`/`halt`，默认 `1800 kHz` SWD 以兼容板载 `R11/R12 = 100Ω` 串阻），提供 `ping / status / time / sync-time / ls / get / pull / put / push-fw / log / shell` 一键子命令（`pull` 支持单次连接批量拉取与 `--range` / `-r` / `--match` / `--skip-existing`）。ST-Link V2（`V2J31S7`）实机验收：单张 `368,768 B` DNG 拉取速率 **`75.9 KB/s`（~4.7 s）**、`54–97 KB` JPEG 速率 **`76–84 KB/s`**、10 文件 `2,213,812 B`（5×DNG + 5×JPG）批量连续拉取均速 **`74.1 KB/s`**、`put`/`push-fw` 上传 `181,268 B` `.c3fw` 速率 **`37.9 KB/s`（~4.7 s）**，逐文件 IEEE CRC-32 校验 100% 通过，`ASA` 退出与菜单返回正常；详细用法见 [BUILD.md](../BUILD_cn.md#5-通过-st-link-实时连接电脑swd-rtt-命令行与导图)。

---

## 6. 双分区 Bootloader + 共享驱动服务表（`C3BL` ABI）与 SD 卡免拆升级架构（`v0.2.0`）

为解决日常更新固件需拆机/接 MicroUSB SWD 线的问题，并避免 Bootloader 与 App 重复编译 FatFs / SDIO / LCD / Flash 驱动浪费空间，自 `v0.2.0` 起 STM32F103ZET6（512 KB Flash / 64 KB SRAM）拆分为 **Bootloader（64 KB）+ 可升级 App（384 KB）+ 快门计数保护页（2 KB）** 三段布局：

### 6.1 Flash 与 SRAM 物理分区图
| 区域 | 起始地址 | 大小 | 用途与保护约束 |
| :--- | :--- | :---: | :--- |
| **Bootloader 分区** | `0x08000000` | `64 KB` | 启动校验、4X 救砖 UI、SD 卡 `.c3fw` 刷写器、共享只读驱动库；固定偏移 **`0x08000200`** 放置 `C3BL` 服务跳转表（`c3m1_bl_api_t`） |
| **Updatable App 分区** | `0x08010000` | `384 KB` | 相机主程序（`SCB->VTOR = 0x08010000`）；固定偏移 **`0x08010200`** 嵌入 128 B `C3AP` 镜像头（含 `image_size` 与 IEEE `CRC-32`） |
| **ShutterCount 保护区** | `0x08070000` | `2 KB`（保留至 `0x0807FFFF` 共 `64 KB`） | **永不擦除**：链接脚本、`c3m1_pack_fw.py`、CI 校验脚本与 Bootloader Flash 写入器四重硬锁 `< 0x08070000`，确保升级固件与整机烧录绝不丢失快门数 |
| **Bootloader 常驻 SRAM** | `0x20000000` | `5,600 B` | 供共享驱动（`hsd`、`hdma_sdio`、`uwTick`、FatFs 驱动链表、LCD 状态）与全局唯一 `_SEGGER_RTT` 控制块及 3 KB 环缓常驻；实占 `~5,216 B`（零 `libc_nano` stdio 缓冲） |
| **Reset 存活信箱** | `0x200015E0` | `32 B` | `NOLOAD` 区间（`C3M1_MBOX_MAGIC` + 命令 + 校验和），供 App 菜单 `FIRMWARE UPDATE` 触发 `NVIC_SystemReset()` 后通知 Bootloader 自动升级 |
| **App SRAM / BL Scratch** | `0x20001600` | `58.5 KB` | Bootloader 刷写与 RTT 救砖阶段将 `FATFS` / `FIL` / `4 KB` 缓冲放于 `.bl_scratch`（`0x20001600..`）；跳转至 App 后该 `58.5 KB` 连同 `_estack = 0x20010000` **100% 归还 App**（实余 `~12.4 KB` 栈余量） |

### 6.2 共享驱动服务表（`shared/c3m1_bl_api.h`，`C3BL ABI 2.0`）
- **仅共享冷路径与外设基础驱动**：FatFs R0.15a（FAT32/exFAT）、4-bit 24 MHz DMA2 SDIO、内部 Flash 磨损均衡快门计数（`stmflash`）、ST7789V3 初始化/休眠/基础绘图与点阵字库、共享 `uwTick`（`HAL_GetTick` / `HAL_IncTick` / `HAL_Delay`）、以及共享 SEGGER RTT 传输层与零 stdio `ls`/`get`/`put` 文件传输引擎。启动时 App 在 `HAL_Init()` 之前即调用 `c3m1_app_check_bl_abi()` / `c3m1_app_init_bl_bridge()` 校验 `magic ("C3BL")`、`abi_major`、`abi_minor`、`table_size` 以及 `sizeof(FATFS/FIL/DIR/FILINFO)` 四项结构体尺寸，防止 ABI 漂移。
- **零取景器性能回退**：App 独占 `OV7725`、AL422B FIFO、FSMC `DMA1_Channel2` 像素流、所有取景/解马赛克/畸变/峰值/JPEG/DNG 热循环，全部直连硬件寄存器并常驻 Flash ICode 总线，实测与单镜像版 `1X 76 ms / 4X 94 ms` 完全一致。

### 6.3 两种 SD 卡升级入口与防变砖机制
1. **菜单一键升级（常规路径）**：将发行包 `c3m1_app.c3fw` 放入 SD 卡 `/CAYE_FW/c3m1_app.c3fw` → 进入 **`CAMERA SETTINGS > FIRMWARE UPDATE`** → App 预检电池（`>= 3.45 V`，SWD 供电 `< 2.0 V` 自动放行）与 64 B `C3FW` 包头校验和并显示版本确认框 → 按 `SHOT` 写信箱并软复位交由 Bootloader 执行升级。
2. **开机按住 `4X`（`PF3`）物理与 SWD RTT 救砖模式**：即使 App 意外损坏（或开机 CRC-32 校验失败），Bootloader 自动进入可视化救砖界面并同步开启 SEGGER RTT（支持 `ping/help/status/ls/get/put/flash/boot`）——既可插卡按 `SHOT` 刷写，也可通过 ST-Link SWD 直接运行 `python3 scripts/c3m1_swd.py push-fw build/c3m1_app.c3fw --flash` 一键推送并刷写 `/CAYE_FW/c3m1_app.c3fw`（有效 App 状态下按 `ASA` 或执行 `c3m1_swd.py boot` 即可正常启动）。
3. **两遍先验后擦流程**：Bootloader 先整包流式校验 `C3FW` 的 `payload_crc32` 与内嵌 `C3AP` 的 `image_crc32`，确认 100% 完整且电池安全后才逐 2 KB 页擦写与逐半字回读校验，写完后重算整区 Flash CRC-32，成功则重命名为 `/CAYE_FW/c3m1_app.c3fw.done` 并自动跳转新固件。

