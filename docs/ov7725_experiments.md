# OV7725 RAW On-Chip Companding, Black-Level Thermal Drift, and In-Camera Multi-Frame HDR Hardware Experiments

> **Language**: **English** | [中文](./ov7725_experiments_cn.md)

This document records the key low-level image quality, display, and power experiments conducted on **production C3M1 (C3MarkI) hardware** (raw test DNG files are not checked into the repository; they can be reproduced from the corresponding experiment commits and recomputed using the analysis scripts under `scripts/`):

1. **Experiment 1**: Feasibility of OV7725 on-chip 10-bit → 8-bit Gamma companding and proof of true 10-bit domain operation (experiment commit `1e1efaf` / revert `4e06fbb`)
2. **Experiment 2**: Cold-start vs. warm-up black-level thermal drift characterization of OV7725 hardware ABLC (`COM13`) (experiment commit `46ba9e8` / revert `d20b845`)
3. **Experiment 3**: Real-world dynamic range and SNR comparison of in-camera `12B 2F` / `14B 3F` / `16B 4F` streaming multi-frame HDR (firmware commit `7990b33`)
4. **Experiment 4**: Mechanism of diagonal viewfinder tearing and hardware comparison of ST7789V3 refresh rate / blanking synchronization (firmware commit `22b080b`)
5. **Experiment 5**: Measured battery voltage under full operating load vs. light sleep load and dual state-of-charge curve calibration (`Core/Src/adc.c`)
6. **Experiment 6**: Geometric distortion calibration of the stock C3M1 prime lens, optical center decentering analysis, and DNG 1.4 `OpcodeList3 (0xC74E)` verification (firmware commit `216dcac`)
7. **Experiment 7**: Stock 6mm f/1.6 lens flat-field vignetting & `FixVignetteRadial` calibration
8. **Experiment 8**: OV7725 fast-shutter incomplete-reset residual charge (`< 1/65 s`) & 1D inverse compensation
9. **Experiment 9**: Dual-illuminant color calibration (SpyderCheckr 24 + Sony A7R5 reference)
10. **Experiment 10**: OV7725 internal clock (`F_internal <= 12 MHz`) ADC margin verification & Datasheet v1.2 Table 6 register audit — prompted by and cross-checked against Minimax M4's [sensor_clock_review.md](./sensor_clock_review.md) (firmware commits `6bce935` / `19ae38d`)

### Data Provenance Convention
To make the confidence level and reproducibility of every value explicit, all experiments in this document classify numbers into three provenance categories:
- **`[Measured]`**: Raw observations or readings taken directly on C3M1 hardware or in the physical test environment (e.g., on-device DNG captures, on-chip ADC voltage readings, HUD frame-rate readouts, room thermometer readings, visual inspection on hardware, Adobe Camera Raw verification).
- **`[Script Stats]`**: Objective statistics and curve fits computed from raw pixel data of on-device DNG captures using analysis scripts (`scripts/*.py` or offline Python scripts).
- **`[Estimated/Theoretical]`**: Values not measured directly with dedicated bench instruments (such as an ammeter, oscilloscope, or integrating sphere flat-field source), but derived from datasheet formulas, schematic power budgets, single-point extrapolations, or empirical curve interpolation.

---

## Experiment 1: OV7725 On-Chip 10-bit → 8-bit Gamma Companding Verification

### 1.1 Objective and Methodology
Verify whether the OV7725 can enable its on-chip piecewise-linear Gamma curve (`GAM1..GAM15` + `SLOP`) in VGA RAW output mode, and determine whether the Gamma operates in the **10-bit ADC linear domain** (recovering the low 2 shadow bits lost to 8-bit truncation) or only in the **8-bit domain** (which would produce comb-like histogram gaps).

- **Experiment firmware**: `git cherry-pick 1e1efaf` (a single shutter press with fully locked exposure captures 7 consecutive register configurations: `GAM_G0.dng` ~ `GAM_G6.dng`).
- **Analysis script**: [scripts/analyze_gamma_exp.py](../scripts/analyze_gamma_exp.py)
  ```bash
  python3 scripts/analyze_gamma_exp.py <directory containing GAM_G*.dng> --export-dng GAM_G4_linearized.dng
  ```
- **Data provenance**: `[Measured]` on-device captures `GAM_G0..G6.dng`, `310 KB` file size, Adobe Camera Raw inspection; `[Script Stats]` full-frame means, four-channel means, `G4` medians, histograms `hist[0..24]`, 42-level shadow grayscale statistics, and inverse-LUT reconstructed means in the tables below (all computed by `scripts/analyze_gamma_exp.py`); `[Estimated/Theoretical]` theoretical piecewise output column and the `+0.375 × 2.5 ≈ +0.94` mean offset from `G0` low-2-bit truncation.

### 1.2 Round 1 (Normal Brightness Scene, All 7 Configurations)

| File | `COM7` (`0x12`) | `DSP_Ctrl1` (`0x64`) | `DSP_Ctrl4` (`0x67`) | Full-Frame Mean | `GRBG` 4-Channel Means (`G0 / R / B / G1`) | Conclusion |
| :--- | :---: | :---: | :---: | :---: | :---: | :--- |
| `GAM_G0.dng` | `0x13` | `0x83` | `0x03` | `82.52` | `88.39 / 96.79 / 57.74 / 88.03` | Linear RAW10 baseline |
| `GAM_G1.dng` | `0x13` | `0x87` | `0x03` | `82.75` | `88.61 / 97.06 / 57.94 / 88.25` | Matches `G0` (`COM7 Bit4=1` bypasses DSP) |
| `GAM_G2.dng` | `0x13` | `0x87` | `0x02` | `82.63` | `88.49 / 96.92 / 57.83 / 88.12` | Matches `G0` (`COM7 Bit4=1` bypasses DSP) |
| `GAM_G3.dng` | `0x11` | `0x87` | `0x02` | `82.51` | `88.34 / 96.79 / 57.77 / 87.98` | Matches `G0` (`COM7 Bit4=1` bypasses DSP) |
| **`GAM_G4.dng`** | **`0x01`** | **`0x87`** | **`0x02`** | **`120.43`** | **`128.25 / 137.81 / 89.23 / 127.59`** | **Gamma active; preserves `644×480` and `GRBG`** |
| `GAM_G5.dng` | `0x01` | `0x87` | `0x03` | `120.07` | `127.84 / 137.41 / 88.92 / 127.22` | Matches `G4` |
| `GAM_G6.dng` | `0x03` | `0x87` | `0x02` | `119.80` | `127.59 / 137.12 / 88.60 / 126.96` | Matches `G4` |

**Point-by-point comparison against the theoretical `GAM1..GAM15` piecewise-linear curve in `ov7725cfg.h` (`GAM_G0` → `GAM_G4`)**:

| Linear Input `G0` | Theoretical Piecewise Output | Measured `G4` Median | Error (`emp - theo`) | Notes |
| :---: | :---: | :---: | :---: | :--- |
| `8` (`0x08`) | `22.00` | `23` | `+1.00` | `G0` truncated low-2-bit mean `+0.375 × 2.5 ≈ +0.94` |
| `12` (`0x0C`) | `32.00` | `33` | `+1.00` | Same as above (evidence of sub-LSB low-2-bit recovery) |
| `16` (`0x10`) | `42.00` | `43` | `+1.00` | Same as above |
| `20` (`0x14`) | `51.00` | `51` | **`0.00`** | Exact match |
| `24` (`0x18`) | `60.00` | `60` | **`0.00`** | Exact match |
| `32` (`0x20`) | `78.00` | `78` | **`0.00`** | Exact match (`GAM4 = 0x4E = 78`) |
| `40` (`0x28`) | `97.00` | `97` | **`0.00`** | Exact match (`GAM5 = 0x61 = 97`) |
| `48` (`0x30`) | `111.00` | `111` | **`0.00`** | Exact match (`GAM6 = 0x6F = 111`) |
| `64` (`0x40`) | `134.00` | `134` | **`0.00`** | Exact match (`GAM8 = 0x86 = 134`) |
| `80` (`0x50`) | `151.00` | `151` | **`0.00`** | Exact match (`GAM10 = 0x97 = 151`) |

- Inverse-LUT reconstruction check: `GAM_G0` mean **`82.52`** vs. `GAM_G4` through `s_inv_gamma_10 / 4` mean **`81.97`**.

### 1.3 Round 2 (Underexposed Deep-Shadow Stress Scene, `GAM_G0` vs. `GAM_G4`)
Deliberately underexposed by 2–3 stops at manual `ISO 100` to probe the lowest shadow tonal range:

- **`GAM_G0.dng` (linear 8-bit)**: Full-frame mean `36.75`, median only `6`; **`114,700` pixels (37% of the frame)** are crushed into just 4 levels (`0, 1, 2, 3`); the shadow range `1..16` contains only **16 discrete tonal levels**:
  - `hist[0..16]`: `[4769, 37177, 47146, 25608, 15617, 13497, 12416, 9490, 7962, 8511, 7331, 5702, 5365, 5032, 4236, 3471, 3053]`
- **`GAM_G4.dng` (on-chip 10-bit Gamma companding)**: Full-frame mean `53.82`, median `18`; the original `0..3` band expands into **13 continuous levels** (`0..12`); the corresponding shadow range `1..42` has **42 continuous gap-free tonal levels (2.62× finer resolution)**:
  - `hist[0..24]`: `[809, 996, 1915, 11554, 11833, 10994, 26523, 13332, 9010, 15424, 6702, 4325, 8649, 7361, 3927, 6805, 3009, 6413, 5920, 3041, 4623, 1758, 4067, 3909, 2409]`
- Inverse-LUT reconstruction check: `GAM_G0` mean **`36.75`** vs. `GAM_G4` linearized (÷4) mean **`36.92`** (deviation of only `0.17` LSB).
- **Production adoption** (commit `c361b94`): Adopted `COM7=0x01 / DSP_Ctrl1=0x87 / DSP_Ctrl4=0x02` + compact 8-bit packing + DNG Tag `0xC618 LinearizationTable`, cutting single-shot file size from the stock 618 KB (half wasted `0x00` padding) down to **310 KB** (2× faster SD writes) while surpassing stock shadow precision by **2.62×**; verified in Adobe Camera Raw with exposure/shadow pushes.

---

## Experiment 2: OV7725 On-Chip ABLC (`COM13`) Cold vs. Warm Black-Level Thermal Drift Calibration

### 2.1 Objective and Methodology
At power-up the OV7725 defaults to `COM13 (0x3E) = 0xE2` (on-chip optical black pixel Automatic Black Level Calibration), whereas the stock RAW configuration overwrote it to `0x00` (all disabled). Under strict light-tight sealing, dark frames were captured from a **cold camera at 18.4°C (`test_blk_0`)** and a **warmed-up camera after continuous operation (`test_blk_1`)**, comparing dark-current drift and channel balance between `COM13 = 0x00` and `COM13 = 0xE6` (`Bit7/6/5/2` enabled).

- **Experiment firmware**: `git cherry-pick 46ba9e8` (one shutter press in total darkness captures 6 consecutive 310 KB auto-linearized DNGs; all four channels are evaluated over the active 640×480 region in the 10-bit linear domain `0..1016`).
- **Analysis script**: [scripts/analyze_blc_exp.py](../scripts/analyze_blc_exp.py)
  ```bash
  python3 scripts/analyze_blc_exp.py test_blk_0 test_blk_1
  ```
- **Data provenance**: `[Measured]` cold ambient temperature `18.4°C`, cold/warm total-darkness frames and `CDI00570.dng` capture, ACR `+5 EV` re-verification; `[Script Stats]` per-channel mean/`med`/`std`/`zero%`/thermal drift deltas in the tables below and Section 2.3 (computed by `scripts/analyze_blc_exp.py` and offline Python scripts); `[Estimated/Theoretical]` the 12-bit dynamic black-level formulas $`\text{BL}_G = 21 + 4\times\text{gain}_x`$ and $`\text{BL}_{RB} = 19 + \lfloor 4.5\times\text{gain}_x\rfloor`$ are two-point linear fits across the `ISO 100 (1×)` and `ISO 1600 (16×)` script statistics, with intermediate stops (`ISO 200 / 400 / 800`) linearly interpolated.

> Note: In this temporary experiment script, `1S_100` immediately followed `50_1600` with only 2 VSYNC waits (fewer than the 3 VSYNC waits of the production slow-shutter sequence), so `BLC_*_1S_100` effectively re-sampled a second settled `ISO 1600` frame (serving as a steady-state `ISO 1600` control).

### 2.2 Cold (18.4°C) vs. Warm Measured Data (10-bit Linear Domain `0..1016`)

#### (A) `1/50s, ISO 100` (`GAIN = 0x00`, 1×)

| Mode | Channel | Cold Mean (`std` / `zero%`) | Warm Mean (`std` / `zero%`) | Thermal Drift |
| :--- | :---: | :---: | :---: | :---: |
| **`COM13 = 0x00`** (BLC off) | `G0` | `3.58` (`1.20` / `1.5%`) | `6.14` (`1.52` / `0.0%`) | `+2.56` |
| | `R` | `3.90` (`1.12` / `0.6%`) | `5.92` (`1.52` / `0.0%`) | `+2.02` |
| | `B` | `3.90` (`1.11` / `0.7%`) | `7.03` (`1.39` / `0.0%`) | `+3.13` |
| | `G1` | `3.57` (`1.19` / `1.5%`) | `6.73` (`1.45` / `0.0%`) | `+3.16` |
| **`COM13 = 0xE6`** (ABLC on) | `G0` | `6.36` (`1.50` / `0.0%`) | `6.15` (`1.52` / `0.0%`) | **`-0.20`** |
| | `R` | `5.65` (`1.49` / `0.0%`) | `5.91` (`1.52` / `0.0%`) | **`+0.26`** |
| | `B` | `6.08` (`1.52` / `0.0%`) | `6.02` (`1.52` / `0.0%`) | **`-0.06`** |
| | `G1` | `5.71` (`1.49` / `0.0%`) | `6.21` (`1.52` / `0.0%`) | **`+0.50`** |

#### (B) `1/50s, ISO 1600` (`GAIN = 0x7F`, 16×)

| Mode | Channel | Cold Mean (`med` / `std` / `zero%`) | Warm Mean (`med` / `std` / `zero%`) | Thermal Drift |
| :--- | :---: | :---: | :---: | :---: |
| **`COM13 = 0x00`** (BLC off) | `G0` | `2.47` (`0` / `4.95` / `70.3%`) | **`85.23`** (`85` / `12.60` / `0.0%`) | **`+82.75`** |
| | `R` | `6.25` (`3` / `7.94` / `44.6%`) | **`125.63`** (`126` / `12.65` / `0.0%`) | **`+119.38`** |
| | `B` | `6.11` (`3` / `7.87` / `45.3%`) | **`125.90`** (`126` / `12.60` / `0.0%`) | **`+119.79`** |
| | `G1` | `2.45` (`0` / `4.96` / `70.8%`) | **`78.32`** (`78` / `12.59` / `0.0%`) | **`+75.87`** |
| **`COM13 = 0xE6`** (ABLC on) | `G0` | `19.35` (`19` / `11.60` / `7.1%`) | `23.89` (`24` / `12.22` / `3.4%`) | `+4.54` |
| | `R` | `17.99` (`18` / `11.47` / `9.1%`) | `24.08` (`24` / `12.16` / `3.3%`) | `+6.09` |
| | `B` | `22.16` (`22` / `11.89` / `4.5%`) | `20.76` (`21` / `11.93` / `5.9%`) | `-1.40` |
| | `G1` | `21.14` (`21` / `11.85` / `5.4%`) | `23.69` (`24` / `12.17` / `3.6%`) | `+2.55` |
| **`COM13 = 0xE6`** (steady-state control frame) | `G0` | `22.29` (`22` / `11.94` / `4.4%`) | `21.53` (`21` / `12.28` / `5.8%`) | **`-0.76`** |
| | `R` | `23.25` (`24` / `12.09` / `3.8%`) | `22.85` (`24` / `12.21` / `4.3%`) | **`-0.39`** |
| | `B` | `21.96` (`21` / `11.91` / `4.7%`) | `22.83` (`22` / `12.21` / `4.3%`) | **`+0.86`** |
| | `G1` | `20.76` (`21` / `11.86` / `5.8%`) | `22.28` (`22` / `12.22` / `4.9%`) | **`+1.52`** |

### 2.3 Key Conclusions and Engineering Parameters
1. **Stock BLC disabled (`COM13 = 0x00`) suffers severe high-ISO thermal drift**: At cold `ISO 1600`, 70% of `G` pixels clip to `0` while elevated `R/B` creates purple shadows; once warmed up, this worsens to `G ≈ 82`, `R = B ≈ 126` (consuming ~12% of dynamic range and introducing heavy magenta shadow haze).
2. **Enabling hardware ABLC (`COM13 = 0xE6`) locks down dark-current drift**: Hardware optical-black subtraction runs **before** the 10-bit Gamma stage, compressing cold-to-warm drift from `+120` LSB down to **within `±1.5` LSB**, with all four `G0/R/B/G1` channels balanced and cast-free.
3. **Dynamic black-level calibration model (upgraded to 12-bit precision `0..4064` to eliminate green tint on extreme pushes)**:
   - Using a uniform 10-bit integer `BlackLevel = (6, 6, 6, 6)` on a total-darkness `ISO 100` frame (`CDI00570.dng`), the four-channel means measured `G0=6.20, R=5.82, B=5.81, G1=6.25`: `G` sat slightly above `6` (`+0.22`) while `R/B` sat slightly below `6` (`-0.18`, clamping to zero after signed subtraction), leaving a faint green haze when pushed `+5 EV` in Camera Raw.
   - Scaling `LinearizationTable` uniformly by 4× to **12-bit precision (`0..4064`, `WhiteLevel = 4064`, 0.25-LSB granularity, 0 extra bytes in DNG size)** revealed a consistent four-channel trend across all 6 cold/warm/real-world sample sets:
     - `ISO 100 (1×)`: `G ≈ 24.8`, `R/B ≈ 23.4` (`G - RB ≈ +1.0`)
     - `ISO 1600 (16×)`: `G ≈ 86`, `R/B ≈ 91` (`G - RB ≈ -4.5`)
   - Adopted a per-channel dynamic model (written in `GRBG` order to Tag `0xC61A` and applied consistently across viewfinder LUTs and AE/AWB):
     - $`\text{BL}_{G} = 21 + 4 \times \text{gain}_x`$ (`ISO 100 → 25`, `ISO 1600 → 85`)
     - $`\text{BL}_{RB} = 19 + \lfloor 4.5 \times \text{gain}_x \rfloor`$ (`ISO 100 → 23`, `ISO 1600 → 91`)
   - Verified with `CDI00570_neutral.dng` pushed `+5 EV` in Adobe Camera Raw: the shadow green haze disappeared completely.

### 2.4 Steady-State High-ISO / Fast-Shutter Recalibration, 4-Channel Piecewise `ISO 3200` Black Level, and Unbiased AWB (`v0.1.16+`)

#### (A) Steady-State `ISO 1600` Recalibration (Eliminating Over-Subtraction from Unsettled 8-Frame Burst)
- **Reproduction and finding**: The original Experiment 2 burst script waited only 8 frames (`~180 ms`) after switching `ISO 100 → ISO 1600`, before the `COM13 = 0xE6` hardware ABLC feedback loop had fully converged (means were still at `86–91 ADU`). Warm-light (`~2700K`) elevator-lobby comparison shots (`CDI01171` `1/2s ISO 125` vs. `CDI01170/1172/1173` `1/25s ISO 1600`) revealed a clear yellow-green cast at high ISO; steady-state dark frames captured after **3 seconds of settling** in strict darkness showed:
  - **`1/50s, ISO 1600` (`CDI01252.dng`)**: `G0/G1` median `53` (mean `57.8`, zero rate `15.8%`, unclipped Gaussian center `μ ≈ 51`), `R/B` median `64` (mean `63.3`, zero rate `12.9%`, `μ ≈ 57`), `σ ≈ 51`;
  - **`1/4000s, ISO 1600` (`CDI01251.dng`)**: `G0/B/G1` median `48` (mean `51`, zero rate `19.5%`, `μ ≈ 44`), `R` median `53` (mean `57.7`, zero rate `15.7%`, `μ ≈ 50`), `σ ≈ 51`.
  - The original linear model over-subtracted by `+34 ~ +47 ADU` at `ISO 1600` (wiping out ~30% of the weak warm-light blue channel), compounded by the previous `AUTO WB` blue-gain ceiling capped at `680 (2.65×)`, producing the yellow-green cast.

#### (B) Steady-State `ISO 3200` Dark-Frame Calibration: Discovery of Full-Frame Even/Odd Row `+16 ~ +23 ADU` Black-Level Split
Steady-state total-darkness frames (`CDI01257` `1/4000s`, `CDI01258` `1/50s`) and a warm-light shot (`CDI01254` `1/1000s`) captured at `ISO 3200` (`GAIN = 0xFF`, `31×`, enabling the `1.9375×` fine-gain stage) produced the following statistics (12-bit linear domain `0..4064`, `[Measured / Script Stats]`):

| Sample | Shutter / Scene | `G0` Mean / Median / `μ` (`zero%`) | `R` Mean / Median / `μ` (`zero%`) | `B` Mean / Median / `μ` (`zero%`) | `G1` Mean / Median / `μ` (`zero%`) | Even − Odd Row Delta |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: |
| **`CDI01257.dng`** | `1/4000s` total dark frame | `109.5 / 102 / 99.7` (`14.7%`) | `108.0 / 102 / 98.6` (`15.1%`) | `90.9 / 83 / 76.0` (`20.8%`) | `91.5 / 83 / 77.0` (`20.4%`) | **`G0-G1=+22.7`, `R-B=+22.6`** |
| **`CDI01258.dng`** | `1/50s` total dark frame | `122.6 / 115 / 114.5` (`11.3%`) | `128.6 / 128 / 118.9` (`9.8%`) | `111.0 / 102 / 101.5` (`14.0%`) | `111.0 / 102 / 101.2` (`14.1%`) | **`G0-G1=+13.3`, `R-B=+17.4`** |
| **`CDI01254.dng`** | `1/1000s` warm-light dark corner (`240..315, 5..70`) | `120.7` (`11.1%`) | `122.5` (`10.8%`) | `87.6` (`21.9%`) | `99.4` (`15.8%`) | **`G0-G1=+21.3`, `R-B=+34.8`** |

- **Row-by-row verification**: Across all eight 60-row bands from row `0` to row `479`, both `CDI01257` and `CDI01258` consistently exhibit `G0/R > B/G1` (`+15 ~ +20 ADU`), ruling out transient gradients. This is an amplification of the even/odd-row ADC pedestal offset (already hinted at `R-B ≈ +6 ADU` at `ISO 1600 1/4000s`) by the OV7725 `0xF1..0xFF` fine analog gain stage. Keeping a symmetric 2-channel black level `[70, 75, 75, 70]` leaves residual `R=+23.6, G=+18.4, B=+1.0` on `CDI01257`, directly yellowing the shadows.

#### (C) Diagnosing AWB Noise-Selection Bias on `CDI01254.dng` (`ISO 3200, 1/1000s`)
- Even after initially raising the `tb` cap to `1024 (4.00×)`, `AsShotNeutral` on `CDI01254.dng` stayed stuck at `wb_r = 0.859, wb_b = 2.465 (631)` (whereas neutralizing the white stripe on the left side of the frame requires `wb_r = 0.888, wb_b = 4.123 (1055)`), leaving both the image and thumbnail distinctly yellow-green.
- **Root cause**: The old viewfinder AWB inclusion threshold `rl >= 8 && gl >= 8 && bl >= 8` required `b12 >= BL_B + 128 = 203 ADU`. In `CDI01254`, the `B` channel median was only `128` and the 75th percentile was `205` (75% of the frame `< 203`). Combined with `ISO 3200` read noise `σ ≈ 94 ADU`, that threshold discarded 78% of pixels (`wc` dropped from `19,440` to `4,251`) and kept only **pixels where positive blue noise spikes crossed `203`**, artificially nearly doubling the measured `B` mean and cutting `wb_b` in half to `2.46×`. Furthermore, per-pixel `max(0, b12 - bl)` clamping introduced half-normal rectification bias.

#### (D) Final Implementation: 4-Channel `GRBG` Piecewise Black Level + Unbiased Signed Gray-World AWB
1. **4-channel `GRBG` piecewise black level `c3m1_black_level_grbg12(gain_x, bl4[4])`** (unified end-to-end across viewfinder LUTs, AWB/AE, DNG Tag `0xC61A` and thumbnails, JPEG 3×3/5×5/distortion resampling, HDR, and DNG 1X/4X playback):
   - Coarse gain range (`gain_x <= 16`): `G0 = G1 = 23 + ⌊(3·gain_x + 1)/2⌋`, `R = 21 + ⌊(15·gain_x + 4)/8⌋`, `B = 21 + ⌊(25·gain_x + 8)/16⌋`
   - Fine gain range (`16 < gain_x <= 31`, let `d = gain_x - 16`): `G0 = 47 + ⌊(48d + 7)/15⌋`, `R = 51 + ⌊(45d + 7)/15⌋`, `B = 46 + ⌊(29d + 7)/15⌋`, `G1 = 47 + ⌊(29d + 7)/15⌋`
   - Typical stops: `ISO 100 → [25, 23, 23, 25]`, `ISO 800 → [35, 36, 34, 35]`, `ISO 1600 → [47, 51, 46, 47]`, `ISO 3200 → [95, 96, 75, 76]` (the 1× viewfinder samples only odd-row `G1`, so its green LUT and AWB precisely use `bl4[3]`).
2. **Unbiased signed Gray-World AWB**: Removed the per-pixel `rl/gl/bl >= 8` floor and per-pixel zero clamping; raw 12-bit `r12 / g12 / b12` values are accumulated directly over all non-clipped pixels (`< 3920`), with `wb_cnt × bl_x` subtracted once in signed arithmetic at end of frame (zero-mean read noise averages out to `< 1 ADU` over 19,200 pixels). White balance only updates when net means satisfy `avg_r >= 48 && avg_g >= 48 && avg_b >= 32` (automatically holding without drift on total dark frames), and the warm-light blue-gain cap is widened to `1152 (4.50×)` (playback parser ceiling raised to `1536`).
3. **Offline re-verification on 10 real-world / dark DNGs**:
   - All 4 dark frames (`CDI01251/1252/1257/1258`) trigger `HOLD` with zero drift, and post-subtraction RGB channel mean deltas stay `≤ 3 ADU`;
   - `CDI01254` (`ISO 3200, 1/1000s`): AWB recovers from `(0.86, 2.46)` to `(0.86, 4.50)`, restoring the white stripe to neutral white;
   - Same-scene warm-light pair `CDI01171` (`ISO 125`) vs. `CDI01173` (`ISO 1600`): `(1.04, 3.63)` vs. `(1.01, 3.75)` closely match; daylight `CDI01179` (`ISO 100`) stays `(1.30, 1.96)` with zero regression.

#### (E) Outdoor Same-Scene Stepped ISO / Shutter Acceptance Test (`CDI01268`–`CDI01272`, `v0.1.17`)
- **Test method**: Using `v0.1.17` firmware with the 4-channel piecewise black level and unbiased AWB integrated, captured 5 consecutive `DNG+JPG` pairs of the same outdoor concrete wall and white warning sign from one tripod position, stepping from dark fast-shutter max-gain `ISO 3200, 1/1000s` down to normal `ISO 320, 1/58s` (`[Measured / Script Stats]`):

| Sample | Exposure | DNG 4-Ch `BL` | Camera `WB (R / B)` (vs. Ideal GW Ratio) | Same Concrete Wall JPEG RGB (`R-G / B-G`) | Visual Assessment |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **`CDI01272`** | `ISO 320, 1/58s` | `[29, 29, 27, 29]` | `1.19 / 2.41` (`1.00 / 1.00`) | `(180.9, 176.9, 171.1)` (`+4.0 / -5.9`) | Clean baseline; neutral wall and white sign |
| **`CDI01271`** | `ISO 800, 1/100s` | `[35, 36, 34, 35]` | `1.19 / 2.46` (`1.00 / 1.00`) | `(195.3, 191.9, 186.9)` (`+3.4 / -5.0`) | Color virtually identical to `ISO 320` |
| **`CDI01270`** | `ISO 2500, 1/300s` | `[79, 81, 65, 66]` | `1.24 / 2.60` (`1.03 / 0.97`) | `(212.8, 204.1, 198.3)` (`+8.6 / -5.8`) | No cold blue/purple haze; consistent WB |
| **`CDI01269`** | `ISO 3200, 1/500s` | `[95, 96, 75, 76]` | `1.28 / 2.81` (`1.03 / 0.98`) | `(171.0, 160.2, 154.7)` (`+10.9 / -5.4`) | **PASS**: max-gain `ISO 3200` wall `B-G = -5.4` matches `ISO 320` |
| **`CDI01268`** | `ISO 3200, 1/1000s` (~2 EV underexposed) | `[95, 96, 75, 76]` | `1.23 / 2.88` (`1.03 / 0.79`) | `(116.1, 111.3, 90.0)` (`+4.8 / -21.3`) | No blue/purple collapse; slight overall warm-yellow tint |

- **Acceptance conclusions and incidental OV7725 `ISO 3200` lit-scene ABLC finding**:
  1. The previous cold-blue / purple / runaway color cast under low-light high-ISO fast-shutter shooting is completely resolved; white balance is tightly consistent across all four stops from `ISO 320` up to max-gain `ISO 3200 (1/500s)`.
  2. Taking a linear difference across the same concrete-wall patch between the equal-gain pair (`CDI01268` `1/1000s` vs. `CDI01269` `1/500s`) yields a slope $`\Delta B / \Delta G = (524 - 271)/(1391 - 749) = 0.394`$, matching the true `ISO 320` chromaticity (`0.396`). However, extrapolating back to zero exposure reveals that in illuminated `ISO 3200` scenes, the OV7725 hardware ABLC (`COM13 = 0xE6`) clamps the `B` pedestal downward to ~`10 ADU` (below the `75 ADU` measured in total darkness, causing ~`67–68 ADU` extra subtraction on `B` in both frames and `8,543` zeroed `B` pixels in the shadows of `CDI01268`). At normal exposure (`CDI01269`), the unbiased `AUTO WB` automatically compensates by raising `WB_B` to `2.81×`; only in the ~`2 EV` underexposed `CDI01268`, where `WB_B` stops at `2.88×` (vs. `3.65×` ideal full compensation), does a mild warm-yellow residual remain.

---

## Experiment 3: In-Camera `12B 2F` / `14B 3F` / `16B 4F` Multi-Frame HDR Dynamic Range Comparison

### 3.1 Conditions and Methodology
- **Firmware verified**: commit `7990b33` (`v0.1.11` + `16B 4F`), tripod-mounted high-contrast indoor desktop scene at `ISO 100` (bright cool-white overhead LED strip + dark black keyboard/chassis bezel).
- **Test groups** (22 DNGs total):
  - **Scene 1 (base shutter `1/100s`)**: Single-frame 10-bit (`CDI00704`), `12B 2F` (`CDI00705`), `14B 3F` (`CDI00707`), `16B 4F` (`CDI00710`).
  - **Scene 2 (base shutter `1/50s`, `+1 EV` brighter overall to stress highlights)**: `14B 3F` (`CDI00714`), `16B 4F` (`CDI00717`).
- **Noise and dynamic range metrics**: Across the same 150 dark `8×8` patches and the smoothest 5% of dark patches, the measured noise floor is estimated from horizontal adjacent same-color green pixel differences $`\sigma_G = \sqrt{\frac{1}{2N}\sum (G_{x+2} - G_x)^2}`$, yielding effective dynamic range $`\mathrm{DR} = \log_2(\mathrm{WhiteLevel}_{\text{eff}} / \sigma_G)`$ and dark-region SNR $`\mathrm{SNR} = 20\log_{10}(\mu_G / \sigma_G)`$.
- **Data provenance**:
  - `[Measured]`: 22 tripod-mounted on-device DNG captures, plus `WhiteLevel`, `BaselineExposure`, actual EXIF bracket shutter speeds, and adjacent-frame gain ratios (`~4.10×`) measured and written into DNG headers by firmware.
  - `[Script Stats]`: Dark-region median SNR, effective DR, peak pixel value, highlight clip percentage in the tables below, and the green-channel smooth `8×8` patch local variance slope on `CDI00704.dng` / `CDI00710_3.dng` ($`\Delta\mathrm{Var}_{12}/\Delta\mu_{12} \approx 0.223`$), all computed directly from real DNG pixels by offline Python analysis scripts.
  - `[Estimated/Theoretical]`: Conversion gain $`K_{12} \approx 4.5\ e^-/\text{ADU}_{12}`$ and $`\text{FWC}_{\text{ISO 100}} \approx 18,000\ e^-`$ inverted from single-frame smooth-patch variance slope (PRNU not yet removed via uniform flat-field two-frame differencing; cross-checked against the OV7725 datasheet spec of `17,000–26,000 e⁻`). All other ISO and multi-frame HDR full-well electron figures in [architecture.md §3.12](./architecture.md) are extrapolated by formula from this single-point estimate; the `+1.8 ~ +1.9 EV` `16B 4F` gain in extreme read-noise-limited night scenes is likewise a theoretical extrapolation.

### 3.2 Scene 1 (`1/100s, ISO 100`) Four-Mode Real-World Comparison

| Mode | File | Actual Bracket Shutters (EXIF EV Offsets) | `WhiteLevel` | `BaselineExposure` | Dark-Region Median SNR | Measured Effective DR (Dark Median / Smoothest 5% Dark Patches) | Highlight Clip Rate |
| :--- | :--- | :--- | :---: | :---: | :---: | :---: | :---: |
| **10-bit Single** | `CDI00704.dng` | `1/100s` (`+0.0EV`) | `4,064` | — | `13.11 dB` | `9.32 EV` | `4.29%` |
| **12B 2F HDR** | `CDI00705_hdr.dng` | `1/200, 1/50s` (`-1.0 / +1.0EV`) | `4,162` | `+1.00 EV` | `19.17 dB` (`+6.06 dB`) | `11.16 EV` / `11.47 EV` (`+1.84 EV`) | `1.04%` |
| **14B 3F HDR** | `CDI00707_hdr.dng` | `1/400, 1/100, 1/25s` (`-2.0 / 0 / +2.0EV`) | `17,121` | `+2.03 EV` | `22.60 dB` (`+3.68 dB`) | `12.69 EV` / `13.15 EV` (`+1.51 EV`) | `0.00%` |
| **16B 4F HDR** | `CDI00710_hdr.dng` | `1/790, 1/200, 1/49, 1/12s` (`-3 / -1 / +1 / +3EV`) | `65,535` | `+2.99 EV` | `26.15 dB` (`+3.55 dB`) | **`14.13 EV` / `14.60 EV`** (**`+1.45 EV`**) | **`0.00%`** |

### 3.3 Scene 2 (`1/50s, ISO 100`) Highlight Stress Comparison (`14B 3F` vs. `16B 4F`)

| Mode | File | Actual Bracket Shutters (EXIF EV Offsets) | `WhiteLevel` | `BaselineExposure` | Peak Pixel / `WL` | Dark-Region Median SNR | Measured Effective DR (Dark Median / Smoothest 5% Dark Patches) | Highlight Clip Rate |
| :--- | :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **14B 3F HDR** | `CDI00714_hdr.dng` | `1/200, 1/50, 1/13s` (`-2.0 / 0 / +2.0EV`) | `17,252` | `+2.04 EV` | `17,252 / 17,252` | `27.49 dB` | `12.30 EV` / `12.59 EV` | `0.88%` |
| **16B 4F HDR** | `CDI00717_hdr.dng` | `1/400, 1/100, 1/25, 1/6s` (`-3 / -1 / +1 / +3EV`) | `65,535` | `+3.00 EV` | `50,550 / 65,535` | `29.67 dB` (`+2.18 dB`) | **`13.51 EV` / `13.89 EV`** (**`+1.21 EV`**) | **`0.00%`** |

### 3.4 Key Conclusions
1. **Per-step DR gains follow sensor physics**:
   - `10-bit → 12B 2F`: Shadows are read-noise-dominated, so shadow SNR jumps `+6.06 dB` (`+1.01 EV`) plus `+1.00 EV` highlight headroom, giving **`+1.84 EV`** net effective DR;
   - `12B 2F → 14B 3F`: Highlights gain another `+1.03 EV` while shadows enter the shot-noise transition regime (`+3.68 dB`), giving **`+1.51 EV`** additional effective DR;
   - `14B 3F → 16B 4F`: Theoretical container span grows another **`+1.94 ~ +2.00 EV`** (`16× → 64×`); real captures gain **`+0.96 EV`** highlight headroom (in Scene 2, pulling the `0.88%` clipped LED strip remaining in `14B 3F` all the way down to `0.00%` with `0.37 EV` headroom to spare) and **`+3.55 dB` (`+0.49 EV`)** in the shot-noise-dominated shadow region, yielding **`+1.21 ~ +1.45 EV`** net effective DR in typical indoor scenes (**`14.13 ~ 14.60 EV`** measured in the `1/100s` group). In very dark read-noise-limited night scenes, shadow gains can approach the full `+1.0 EV` (total gain approaching `+1.8 ~ +1.9 EV`).
2. **`WhiteLevel = 65535` saturation boundary behaves cleanly**: Measured OV7725 adjacent-frame effective gain ratio is slightly above nominal `4.00×` (~`4.10×`, three-step product ~`69×`), so `1009 × 69` triggers `UINT16_MAX = 65535` clamping (trimming only the top ~`0.09 EV` of the `-3 EV` frame). `BaselineExposure` stays accurately anchored at `+2.99 ~ +3.00 EV`, with zero overflow, color cast, or blend seams across the entire image.
3. **Estimated effective OV7725 full-well capacity (for JSR super-resolution noise-model configuration)**: Measuring the local variance slope over smooth `8×8` green patches on `CDI00704.dng` and `CDI00710_3.dng` (`ISO 100`, `WL_eff = 4039`) yields $`\Delta \mathrm{Var}_{12} / \Delta \mu_{12} \approx 0.223`$ after removing read noise, implying a conversion gain of $`K_{12} \approx 4.5\ e^-/\text{ADU}_{12}`$ and an effective full-well capacity of $`\text{FWC}_{\text{ISO 100}} \approx \mathbf{18,000\ e^-}`$ (closely consistent with the OV7725 datasheet rating of `17,000–26,000 e⁻`). Full equivalent electron tables across ISO stops and multi-frame HDR modes are given in [architecture.md §3.12](./architecture.md).

---

## Experiment 4: Diagonal Viewfinder Tearing Mechanism and ST7789V3 Refresh Rate / Blanking Sync Comparison

### 4.1 Phenomenon and Root Cause
- **Hardware observation**: Panning the camera produces consistent diagonal layered tearing in the live viewfinder (at baseline 60 Hz: ~4 bands in `1X`, ~1 band in `4X`).
- **Physical root causes**:
  1. **90° orthogonal scan axes**: The 2.0" `ZJY200K-IF09` (`ST7789V3`) is natively a `240×320` portrait glass panel whose hardware gate driver scans along the 320-pixel long edge. In landscape orientation (`320×240`, `MADCTL MV=1`), the panel refreshes **horizontally left-to-right**, whereas the MCU renders the viewfinder **vertically row-by-row** (`y = 0 → 239`). The intersection locus of two mutually perpendicular scan fronts is a diagonal line.
  2. **Hard architectural constraints**: Eliminating orthogonal tearing completely requires either full-frame SRAM double buffering (`320×240` RGB565 needs `150 KB`, far exceeding STM32F103ZET6's `64 KB` SRAM, and ST7789V3 has no dual-page GRAM) or squeezing an entire FIFO read + demosaic + LCD write cycle into LCD V-Blank (`≤ 12–18 ms`), whereas at 72 MHz simply reading/skipping 309 KB of RAW from the AL422B over GPIO already exceeds `20 ms`.

### 4.2 Controlled Hardware Comparison (Same `ST7789V3` + `OV7725` Board)
- **Data provenance**: `[Measured]` HUD frame rates (`~10 / 7 fps`) and visual tearing band count / subjective quality during panning; `[Estimated/Theoretical]` "Theoretical Refresh Rate / Period" (`~59.3 / 109.3 / 40.8 Hz`), `8.8 ms` V-Blank, and `46%` shorter TFT charging time are derived from the ST7789V3 datasheet nominal `10 MHz` internal oscillator and `FRCTRL2`/`PORCTRL` register formulas (not measured with an oscilloscope on the panel sync pin), and the `>20 ms` GPIO FIFO read lower bound is estimated from 72 MHz instruction cycles.

| Test Group | ST7789V3 Config & Software Changes | Theoretical Refresh Rate / Period `[Estimated/Theoretical]` | Measured FPS (`1X / 4X`) `[Measured]` | Visual Impression & Tearing Bands `[Measured]` |
| :--- | :--- | :---: | :---: | :--- |
| **Baseline (Kept)** | `FRCTRL2 (0xC6) = 0x0F`, `PORCTRL (0xB2) = 0x0C/0x0C` (stock 490 clks/line) | `~59.3 Hz` / `16.9 ms` | `~10 / 7 fps` (indoor) | **~4 bands in `1X`, only 1 band in `4X`**; most natural and stable overall look, normal panel contrast |
| **Option 1 (High Refresh)** | `FRCTRL2 (0xC6) = 0x01` (266 clks/line) | `~109.3 Hz` / `9.15 ms` | `~10 / 7 fps` | Individual diagonal lines slightly thinner, but panel sweeps twice as often per frame; **temporal refresh banding noticeably worse, `4X` visibly degraded** (and per-line TFT charging time cut by 46%) |
| **Option 2 (High Refresh + Hot-Loop Speedup)** | Option 1 plus `raw_demosaic` `noinline/O3` + fused `USAT` + 32-bit `__REV16` writes + removing `FIFO_SKIP_1` `__NOP()` | `~109.3 Hz` / `9.15 ms` | `10 / 7 fps` | Slightly alters slice cadence, fails to offset high-frequency banding; still visually worse than stock 60 Hz |
| **Option 3 (Low Refresh Long V-Blank + Scanline Sync)** | Restore `0xC6 = 0x0F`, `PORCTRL (0xB2) = 0x5A/0x5A` (90/90 Porch, 8.8 ms V-Blank) + start-of-frame `0x45 (GSCAN)` wait for blanking | `~40.8 Hz` / `24.5 ms` | `~10 / 7 fps` | Only rearranges tearing band positions; **no meaningful visual improvement over stock 60 Hz**, and `4X` less clean than stock single-band |

### 4.3 Conclusion
- **No code changes merged; firmware retains the stock `60 Hz` (`0xC6 = 0x0F`, `0xB2 = 0x0C/0x0C`) configuration**: Without full-frame double buffering and while $`T_{\text{paint}} > T_{\text{lcd}}`$, merely tuning ST7789V3 refresh rate or adding `GSCAN` blanking sync only redistributes tear bands without delivering a substantive visual gain; stock 60 Hz (`1X` ~4 bands, `4X` 1 band) remains the best balance under the current hardware constraints.

---

## Experiment 5: Measured Battery Voltage Under Operating Load vs. Light Sleep Load & Dual SoC Curve Calibration

### 5.1 Test Method and Circuit Conditions
- **Hardware path**: Single-cell Li-ion battery via `HC-1.25-2PWT Pin 2 → R17 (10k) → PA1 (ADC1_IN1) → R18 (10k) || C16 (100nF) → GND`. Firmware self-calibrates using the STM32F103 internal `1.20V VREFINT (CH17)` reference (8-sample average).
- **Two load states and sampling protocol**:
  - **Active operating load (estimated `~350–420 mA` `[Estimated/Theoretical]`)**: 72 MHz active, ST7789V3 backlight at full brightness, OV7725 live viewfinder or SD capture.
  - **Lightest sleep load (estimated `~70 mA` `[Estimated/Theoretical]`)**: After steady active operation, immediately long-press `ASA` to enter normal sleep and press a non-wake key to trigger Battery Peek (keeping OV7725 asleep and completing ADC sampling before turning on the backlight; **all paired measurements use the "steady active → immediate sleep" protocol rather than unloaded wake-transient voltages**).
- **Data provenance**:
  - `[Measured]`: All 26 pairs of active voltage $`V_{\text{work}}`$ and sleep voltage $`V_{\text{sleep}}`$ in Table 5.2 (24 unplugged active→sleep pairs plus the two endpoints: full-charge USB-plugged `≥4.15V` and forced-sleep rested `3.20V`) are direct on-screen readings from the on-chip ADC (`1.20V VREFINT` self-calibrated); $`\Delta V`$ is the direct difference of each measured pair.
  - `[Estimated/Theoretical]`: Active `~350–420 mA` and sleep `~70 mA` currents are estimated from board component datasheets (**not measured with an in-series ammeter**). The `10%–90%` knees of the active curve in Section 5.3 follow a typical loaded single-cell Li-ion discharge profile, while the piecewise voltage offsets of the light-load sleep curve `s_light_mv_tbl` are anchored directly to the full-range paired measurements in Table 5.2. The rightmost column of Table 5.2 ("Calibrated Displayed %") is the deterministic output of plugging the measured voltages into the piecewise interpolation tables in `adc.c`.

### 5.2 Complete Measured Voltage Log (Full Charge to Low-Battery Cutoff)

| Stage / Load Condition | Active Load Voltage ($`V_{\text{work}}`$) `[Measured]` | Light Sleep Voltage ($`V_{\text{sleep}}`$) `[Measured]` | Voltage Delta ($`\Delta V = V_{\text{sleep}} - V_{\text{work}}`$) `[Measured Diff]` | Calibrated Displayed % (Active / Sleep) `[Formula]` |
| :--- | :---: | :---: | :---: | :---: |
| Full charge, USB still connected | `≥ 4.15 V` (earlier `4.14 V`) | `4.15 V` | `+10 mV` | `100%` / `100%` |
| Unplugged right after green-LED auto-termination | `4.05 V` | `4.09 V` | `+40 mV` (`4.05→4.00V` transient swings `+30~+50 mV`) | `100%` / `100%` |
| Steady full charge (`100%` reference) | **`4.00 V`** | **`4.05 V`** | **`+50 mV`** | **`100%` / `100%`** |
| High-SoC steady state | `3.99 V` | `4.04 V` | `+50 mV` | `98%` / `98%` |
| High-SoC steady state | `3.98 V` | `4.03 V` | `+50 mV` | `97%` / `97%` |
| High-SoC (rebounds `+20 mV` on entering low-power) | `3.92 V` | `3.95 V` (`3.97 V` after rebound) | `+30 mV` (calibrated at `+50 mV`) | `91%` / `91%` (post-rebound) |
| High-SoC (rebounds `+20 mV` on entering low-power) | **`3.91 V`** | **`3.94 V`** (**`3.96 V`** after rebound) | `+30 mV` (calibrated at **`+50 mV`**) | **`90%` / `90%`** (post-rebound) |
| High → mid transition | `3.90 V` | `3.93 V` | `+30 mV` | `88%` / `87%` |
| High → mid transition (settled) | `3.86 V` | `3.90 V` | `+40 mV` | `84%` / `84%` |
| Mid discharge plateau (steady active → sleep) | `3.84 V` | `3.87 V` | `+30 mV` | `82%` / `81%` |
| Mid discharge plateau (steady active → sleep) | **`3.82 V`** | **`3.85 V`** | **`+30 mV`** | **`80%` / `80%`** |
| Mid discharge plateau (steady active → sleep) | `3.79 V` | `3.82 V` | `+30 mV` | `76%` / `76%` |
| Mid discharge plateau (steady active → sleep) | `3.69 V` | `3.72 V` | `+30 mV` | `61%` / `61%` |
| Mid discharge plateau (steady active → sleep) | `3.67 V` | `3.70 V` | `+30 mV` | `58%` / `58%` |
| Mid discharge plateau (steady active → sleep) | `3.66 V` | `3.69 V` | `+30 mV` | `56%` / `56%` |
| Mid discharge plateau (steady active → sleep) | **`3.59 V`** | **`3.62 V`** | **`+30 mV`** | **`40%` / `40%`** |
| Mid discharge plateau (steady active → sleep) | `3.54 V` | `3.57 V` | `+30 mV` | `28%` / `28%` |
| Low-bat sleep plugged in & rebooted | **`3.53 V`** | **`3.57 V`** | `+40 mV` | **`26%` / `28%`** (`≥ 25%` exits low-bat sleep) |
| Mid → low transition (steady active → sleep) | `3.50 V` | `3.53 V` | `+30 mV` | `21%` / `20%` |
| Low-bat red-warning threshold (IR rising) | **`3.45 V`** | **`3.50 V`** | **`+50 mV`** | **`16%` / `17%`** (both yellow) |
| Low-bat warning region (steady active → sleep) | **`3.44 V`** | **`3.49 V`** | **`+50 mV`** | **`15%` / `16%`** (both red) |
| Low-bat warning region (earlier measurement) | `3.43 V` | `3.48 V` | `+50 mV` | `14%` / `15%` |
| Low-bat warning region (earlier measurement) | `3.41 V` | `3.46 V` | `+50 mV` | `12%` / `13%` |
| Near-cutoff low-bat region (earlier measurement) | `3.30 V` | `3.35 V` | `+50 mV` | `3%` / `3%` |
| Low-bat SD write-lock threshold (`0%` reference) | **`3.25 V`** (wake transient `3.27 V`) | **`3.31 V`** | **`+60 mV`** (mean `+50 mV`) | **`0%` / `0%`** |
| Forced low-bat sleep rested rebound (earlier measurement) | **`3.20 V`** | **`3.29–3.30 V`** (rested polarization recovery) | `+90 ~ +100 mV` | **`0%` / `0%`** |

### 5.3 Calibration Conclusions and Firmware Implementation (`Core/Src/adc.c`)
1. **Selection of `100%` and `0%` reference points**: Full charge reads `≥ 4.15V` on USB and `4.05/4.09V` right after green-LED auto-termination unplug (surface-charge region `4.05→4.00V` fluctuates by `30–50 mV`), so **`4.00V` (active) / `4.05V` (sleep)** is retained as the settled `100%` full-charge reference. At the bottom end, **`3.25V` (active) / `3.30V` (sleep)**—the SD write-protection shoot-lock threshold—is anchored as **`0%`**, aligning "battery depleted" strictly with "unable to save photos" (forced sleep at `3.20V` and its rested rebound at `3.29–3.30V` also read cleanly as `0%`).
2. **U-shaped Li-ion DC internal-resistance piecewise dual curves (replacing the old fixed `+50 mV` offset)**: The 24 steady active→sleep pairs clearly reveal the classic **U-shaped DC internal resistance** of a single Li-ion cell—both the high-SoC end (`≥ 3.91V`, including the `+20 mV` rebound at `3.91/3.94V` upon entering low-power) and low-SoC end (`≤ 3.45V`) show a **`+50 mV`** sag delta, whereas the mid-discharge plateau (`3.50–3.84V`, `30%–80%`) has the lowest internal resistance and narrows consistently to **`+30 mV`**. `adc_mv_to_percent_light()` was upgraded to an independent 11-point lookup table (measured error across the full range `≤ ±1%`, median error **`0%`**):
   - **Active load curve `adc_mv_to_percent()`**: `3250 / 3380 / 3490 / 3550 / 3590 / 3630 / 3680 / 3740 / 3820 / 3910 / 4000 mV` (`0%..100%`)
   - **Light sleep curve `adc_mv_to_percent_light()`**: `3300 / 3430 / 3530 / 3580 / 3620 / 3660 / 3710 / 3770 / 3850 / 3960 / 4050 mV` (`0%..100%`, `+50 mV` at both ends, `+40 mV` transition at `20%`, `+30 mV` across `30%–80%`)
3. **Sleep peek color thresholds and low-battery recovery alignment**:
   - `sleep_show_battery_peek()` uses `adc_mv_to_percent_light()` with `≤ 25%` (yellow) and `≤ 16%` (red) aligned to the active-mode `3.52V / 3.45V` warning boundaries (measured `3.45/3.50V` both yellow, `3.44/3.49V` both red), eliminating percentage and color jumps between active and sleep modes.
   - Plugging in from low-battery sleep and rebooting measured `3.53/3.57V`, so the auto-recovery threshold from low-battery sleep back to normal sleep is set to **`BAT_RECOVER_PCT = 25%`** (~`3.56 V` light-load; `3.57 V` reads `28%`, clearing cleanly with `≥ 360 mV` hysteresis).

### 5.4 `v0.1.16+` Two-Stage `500 kHz / 20 Hz` Deep Sleep Overnight Measurement (`[Measured]` + `[Estimated/Theoretical]`)
- **Test conditions**: Production `v0.1.17` firmware (two-stage `500 kHz / 20 Hz` deep sleep + SD `CMD0/DeInit` in sleep + OV7725 6× PLL powered down), physical power switch `SW4` kept closed, resting idle from `02:47` to `09:00` the next morning (**`6 hours 13 minutes = 6.22 h`**).
- **Observed readings `[Measured]`** (light-load sleep Battery Peek readings): Start **`3.99 V` (`93%`)** → `09:00` **`3.92 V` (`86%`)**, overnight voltage drop **`-70 mV`**.
- **Equivalent drain and standby runtime conversion `[Estimated/Theoretical]`**:
  - On the light-load sleep curve (`adc_mv_to_percent_light`): `6.22 h` consumed only **`~7%`** (~**`1.13% / h`**);
  - Scaled to the `1000 mAh` cell, actual average battery-side deep-sleep quiescent current is **`~11–18 mA`** (substantially better than the earlier ~`45 mA` worst-case datasheet estimate), giving a theoretical full-charge deep-sleep standby life of **`~3 to 3.5 days (~70–85 hours)`**—more than enough for full-day outings and overnight standby (for multi-day storage or charging, long-pressing `ASA` to persist state and flipping `SW4` off is still recommended).

---

## Experiment 6: Stock C3M1 Prime Lens Geometric Distortion Calibration & DNG `OpcodeList3 (0xC74E)` Verification

### 6.1 Objective, Methodology, and Data Provenance
Characterize the geometric distortion of the stock C3M1 ~50mm-equivalent manual prime lens across focusing distances, calibrate the optimal `kr1` coefficient for firmware DNG 1.4 `OpcodeList3 (0xC74E)` single-plane `WarpRectilinear` ($`r_{\text{src}} = r(k_{r0} + k_{r1} r^2)`$, normalized radius $`m = \sqrt{320^2 + 240^2} = 400\text{ px}`$, default centered `(0.5, 0.5)`), and verify the output directly in Adobe Lightroom Classic / Camera Raw.

- **Test samples** (6 on-device C3M1 DNG captures, not checked into git):
  - Far distance `CDI00623.dng` (~20 m+, horizontal bridge guardrails and vertical lamp post)
  - Mid-far distance `CDI00621.dng` (~10 m, road markings and curb)
  - Mid distance `CDI00629.dng` (~3–5 m, full-height left/right bus-stop pillars)
  - Close distance `CDI00628.dng` (~0.3 m, vertical metal car-headrest post)
  - Close standard rectangular frames `CDI00817.dng` (four-sided laptop bezel) and `CDI00819.dng` (high-contrast large monitor top/bottom white edges + left/right black bezels symmetrically framing all four edges)
- **Data provenance**:
  - `[Measured]`: All 6 on-device DNG captures, plus step-by-step visual comparisons in Adobe Lightroom / Camera Raw after injecting candidate `kr1` values (`-0.02 .. -0.10` and `+0.04/+0.08`, down to `0.001` steps) into standard DNG `OpcodeList3 (0xC74E)` (confirming automatic `0xC74E` activation, spotting pincushion over-correction at `-0.080..-0.090`, spotting top/bottom distortion asymmetry, and selecting the sweet spot **`kr1 = -0.072`**).
  - `[Script Stats]`: Offline Python plumb-line straight-line fitting using sub-pixel edge extraction on real DNGs to compute per-line and joint `kr1`, pre/post-correction line RMS residuals, 2nd-order `kr2` tests, and free optical-center `(cx, cy)` fits.
  - `[Estimated/Theoretical]`: Field-of-view retention percentages and geometric derivation of `kr0 = 1 - 0.36·kr1` maximum inscribed borderless scaling; focus-throw image-distance extension `< 0.08 mm` from `∞` to `0.5 m` (thin-lens estimate using real focal length $`f \approx 5\text{–}6\text{ mm}`$).

### 6.2 Cross-Distance Plumb-Line Fit Results (`[Script Stats]`, Fixed Center `(320, 240)`)

| Sample & Distance | Clean Fitted Lines | Individual / Joint `kr1` | Pre → Post Line RMS Residual |
| :--- | :--- | :---: | :---: |
| `CDI00623.dng` (far ~20 m+) | 3 lower horizontal guardrails + left vertical lamp-post centerline (4 lines) | `-0.0866` (post `-0.0711` / bottom rail `-0.0854`) | `2.08 px` → `0.29 px` |
| `CDI00621.dng` (mid-far ~10 m) | 3 lower road-surface markings (3 lines) | `-0.0900` (bottom edge `-0.0752`) | `0.83 px` → `0.16 px` |
| `CDI00629.dng` (mid ~3–5 m) | Left & right full-height bus-stop pillars (2 lines) | `-0.0867` (left pillar `-0.0926` / right pillar `-0.0663`) | `1.21 px` → `0.44 px` |
| `CDI00819.dng` (monitor 4 edges) | **Top white edge** (`n=159`) | **`-0.0524`** | `0.93 px` → **`0.086 px`** |
| `CDI00819.dng` (monitor 4 edges) | **Bottom white edge** (`n=161`) | **`-0.0963`** | `1.62 px` → **`0.096 px`** |
| `CDI00819.dng` (monitor 4 edges) | **Left / right bezel** (`n=46 / 63`) | `-0.0390` / **`-0.0726`** | `0.56→0.46 px` / `0.53→0.24 px` |
| **`CDI00819.dng` 4-edge joint (centered)** | Full top/bottom/left/right frame (`cx=320, cy=240`) | **`-0.0708`** (identical `0.436 px` at `-0.072`) | `1.17 px` → **`0.436 px`** |
| **`CDI00819.dng` 4-edge joint (free center)** | Free `(cx, cy)` converges to **`(280, 200)`** (~40 px upper-left decentering) | **`-0.0721`** | `1.17 px` → **`0.214 px`** |

> Note: Adding a second-order term `kr2` across the far-distance set (`623 / 621 / 629`) converged to `kr2 = +0.0000` (zero RMS improvement), confirming the lens has essentially pure 3rd-order radial barrel distortion along each axis with no need for higher-order terms.

### 6.3 Key Findings and Firmware Adoption
1. **Located and fixed a DNG `OpcodeList3` Tag ID bug**: Early firmware mistakenly wrote `0xC742`, causing Lightroom / Camera Raw to ignore it silently. Correcting the tag to **`0xC74E` (51022)** per the DNG 1.3/1.4 specification made Lightroom and Camera Raw apply lens distortion correction automatically on open.
2. **Identified the physical cause of top/bottom distortion asymmetry (lens assembly decentering)**:
   - Visual Lightroom checks matched the `CDI00819.dng` four-edge script fit closely: the top white edge alone fits `-0.0524` (`0.086 px` RMS), while the bottom white edge reaches `-0.0963` (`0.096 px` RMS). Releasing the optical center yields **`(cx, cy) ≈ (280, 200)`**, halving the 4-edge residual to `0.214 px`, with the true radial coefficient landing right at **`kr1 = -0.0721`**.
   - This fully explains why early centered `(320, 240)` fits relying solely on lower-half guardrails/road lines (`CDI00623` / `CDI00621`) skewed high to `-0.087 ~ -0.090` and looked mildly pincushion-overcorrected full-frame, whereas the full-frame sweet spot lands precisely at **`kr1 = -0.072`** (`[Measured]` visual Lightroom calibration `-0.072` matches `[Script Stats]` free-center fit `-0.0721` to `0.0001`).
3. **Maximum inscribed borderless scaling `maxfov` acceptance test (`kr1 = -0.072`)**:
   - Compared `kr0 = 1.0` vs. `maxfov` across all 6 real captures in Lightroom / Camera Raw (for 4:3 frames the top/bottom edge midpoints lie at $`r^2 = 0.36`$, so barrel distortion uses $`k_{r0} = 1 - 0.36 k_{r1} = 1.02592`$ while pincushion uses $`k_{r0} = 1 - k_{r1}`$):

| Option (`kr1 = -0.072`) | Top/Bottom Midpoint FoV Retention `[Estimated/Theoretical]` | Left/Right Midpoint FoV Retention `[Estimated/Theoretical]` | Corner Diagonal Retention `[Estimated/Theoretical]` | Lightroom / ACR Visual Result `[Measured]` |
| :--- | :---: | :---: | :---: | :--- |
| Standard scaling (`kr0 = 1.0000`) | `97.4%` (`6.2 px` cropped top & bottom) | `95.4%` (`14.7 px` cropped left & right) | `92.8%` (`28.8 px` diagonal crop) | Straight lines corrected, but noticeable edge cropping on all four sides |
| **`maxfov` (`kr0 = 1.0259`)** | **`100.0%` (0 top/bottom crop)** | **`98.0%` (only `6.5 px` cropped left & right)** | **`95.4%` (`18.4 px` diagonal crop)** | **Visibly wider FoV, pixel loss halved, zero black borders on all sides; selected for firmware** |

4. **Firmware menu and config refinement (`c3m1.cfg` schema v14 → v16)**:
   - Refined `LENS DIST` step size from `0.01` to **`0.002`** (range `-0.200 .. +0.200`, still fitting in the same `1 B` `int8_t`, lossless migration from v13 configs), allowing exact in-camera selection of **`-0.072`**;
   - `c3m1_dng.c` enables `maxfov` inscribed scaling by default in `WarpRectilinear` ($`k_{r0} = 1 - 0.36 k_{r1}`$ for $`k_{r1} < 0`$, $`k_{r0} = 1 - k_{r1}`$ for $`k_{r1} > 0`$), maximizing retained 640×480 edge pixels with zero black borders;
   - Retained centered `(0.5, 0.5)` to accommodate unit-to-unit lens assembly tolerances across bodies (single-unit decentering finding recorded in the batch-variance checklist); `LENS VIG` retains `0.05` steps (~`0.024–0.07 EV`/step at corners), with full calibration results detailed in Experiment 7 below.
5. **In-camera real-time correction (1X live view & straight-out-of-camera JPEG) performance measurements and known trade-offs (`[Measured]`)**:
   - Initial in-camera distortion prototype (4× full 3×3 demosaic + per-pixel nonlinear resampling, without DMA1 overlap) measured **`7 fps`** in 1X live view and **`6 s`** for JPEG encode + SD write on STM32F103ZET6;
   - After Round 1 optimization (`272ee41`: JPEG switched to MCU four-corner piecewise-bilinear stepping + single-pass 12-LUT Bayer channel / diamond-green bilinear interpolation with zero `% 50` division; 1X live view switched to 20-segment 16-px piecewise-linear branchless halfword copy + AL422B prefetch overlapped with DMA1 row transfer), both distortion ON and OFF measured **`8 fps`** at 1X and **`6–7 fps`** at `4X`, with noticeably faster JPEG writes;
   - After Round 2 viewfinder hot-loop optimization (`871c5a4`: algebraically simplified 1.75× chroma boost fused with single-cycle Cortex-M3 `USAT ASR` + 32-bit `REV16` dual-pixel writes, removed redundant `FIFO_SKIP_1` `__NOP()`, 4× unrolled branchless main paths in `fifo_read_r_320` / `raw_demosaic_320_sampled` / `vf_apply_focus_peaking`, 32-bit SWAR HUD darkening, 0 new `.bss`), hardware re-tests improved to: **`1X (INCAM DISTORT = OFF)` `9–10 fps`**, **`1X (INCAM DISTORT = ON)` `8 fps`**, **`4X` native 1:1 zoom `8 fps`** (`4X` visibly smoother than the earlier `6–7 fps`);
   - **Record of 1X live-view "stair-stepped edge" artifact (`[Measured]`)**: With in-camera real-time distortion enabled, straight lines near frame edges in 1X live view show visible **2-px-tall horizontal stair-step discontinuities**. This occurs because 1X live view renders `320×120` paired rows (2× vertically duplicated to the `320×240` LCD) with nearest-neighbor resampling for speed, so whenever the warp crosses a source row-pair boundary it steps by 2 LCD pixels. The artifact exists only in 1X live preview—neither bilinear-interpolated straight-out-of-camera JPEGs, nor embedded DNG thumbnails, nor lossless DNG RAWs are affected;
   - **Dedicated `INCAM DISTORT` toggle (schema v16, below `LENS VIG`, default `OFF`)**: When `OFF`, firmware only writes `OpcodeList3 (0xC74E)` metadata to DNG without geometrically resampling 1X live view, JPEGs, or thumbnails. After subsequently adding U1 inter-row anti-aliasing optimization (`15b824c`) and 64-level fused vignetting (`9a0b1e3`), **all four combinations of `INCAM DISTORT (ON/OFF) × ANTI-ALIASING (ON/OFF)` run steadily at `9–10 fps` even with `LENS VIG = +1.15`** (`4X` holds `8 fps`).

---

## Experiment 7: Stock 6mm f/1.6 Lens Flat-Field Vignetting & `FixVignetteRadial` Calibration

- **Data provenance**: `[Measured]` flat-field DNG control sets captured with the stock 6mm f/1.6 lens (bare white LCD monitor `CDI00994/996/997`, white wall/paper `CDI00995/999`, paper-diffused white screen across 4 focus stops `CDI01001–01004`, `LENS VIG = +1.05` re-test `CDI01005–01008`, `LENS VIG = +1.15` re-test `CDI01009–01012`); `[Script Stats]` linearized (via `0xC618` LUT minus `BL`), binned into 32×32 tiles taking the 70th percentile to reject grid lines, and jointly least-squares fitted against a 2D linear illumination tilt plus DNG 1.4 `FixVignetteRadial` ($`g(r) = 1 + k_0 r^2`$, $`r = \sqrt{(x-320)^2 + (y-240)^2} / 400`$), then evaluated for radial flatness on the final output frame after composing `WarpRectilinear (kr1 = -0.072, kr0 = 1.02592)`.

### 7.1 Light-Source Pitfall Controls & Diffused Flat-Field Fit Results

| Sample Group | Shooting Condition | Optimal 1st-Order `k0` (2D Detilted) | Raw Corner Brightness (`r=0.97`) | 2D Fit RMS | Conclusion |
| :--- | :--- | :---: | :---: | :---: | :--- |
| `CDI00994 / 996 / 997` | **Bare white computer monitor** (ISO 100) | `+1.96 ~ +2.25` | `0.30 ~ 0.32` | — | **Invalid**: contaminated by LCD BEF/polarizer off-axis falloff and `B/G` viewing-angle color shift, overestimating apparent vignetting by ~2× |
| `CDI00995 / 999` | Indoor white paper / wall (ISO 100 / 500) | `+1.07` / `+1.25` | `0.46 ~ 0.55` | `2.67%` | True-range reference; individual shots contain strong overhead-lamp vertical gradients (up to 15%) |
| `CDI01001–01004` | **Paper-diffused white monitor** (4 focus stops: close → ∞, ISO 160) | **`+0.98 → +0.99 → +1.02 → +1.14`** | `0.55 ~ 0.58` | `2.60–3.18%` | Paper diffuser cleanly removes LCD off-axis falloff and color shift; accurately tracks vignetting rising smoothly from `+0.99` (extended close focus) to `+1.14` (retracted infinity focus) |
| `CDI01005–01008` | Paper-diffused white monitor (ISO 100, in-camera `LENS VIG = +1.05` re-test) | `+0.92` (closest) / **`+1.07 ~ +1.10`** (mid–far) | `0.55 ~ 0.61` | `3.08–3.56%` | Highly repeatable independent re-test; mid-to-far focus `k0` converges reliably to `+1.07 ~ +1.14` |

### 7.2 Composed `WarpRectilinear (-0.072)` Verification: `k0 = +1.05` vs. `+1.15`

- Color vignetting check: Across all diffused samples at `r = 0.97`, `R/G` drops by only `2–4%` and `B/G` rises by only `4–5%`, confirming that a single shared `FixVignetteRadial` plane is sufficient without per-channel RGB vignetting tables.
- Radial flatness on the final output frame after `WarpRectilinear (kr1 = -0.072)` crops the extreme corners ($`r > 0.954`$) (`CDI01007 / 1008` linear `G/G0`, `r = 0.05 → 0.95`):
  - **`k0 = +1.05` (21 steps)**: A faint `-4% ~ -5%` (`0.95–0.96`) darkened ring remains in the outer-mid zone `r = 0.55–0.75`;
  - **`k0 = +1.15` (23 steps)**: Flattens `r = 0.05–0.85` completely to **`0.98 ~ 1.01`** (`±1–2%`), eliminating the outer-mid dark ring; the very corner tip `r = 0.95` is only `+7%` linear (~`+3%` sRGB, visually imperceptible), matching both the infinity flat-field measurement (`+1.14`) and visual inspection of `CDI01009–01012`.
- **Firmware adoption**: Updated `.vignette` of the `6mm F1.6` lens preset in [c3m1_cfg.c](../Core/Src/c3m1_cfg.c) from `0U` to **`23U` (`+1.15`)**. Selecting the `6mm F1.6` preset automatically populates `FOCAL=6mm / F1.6 / DIST=-0.072 / VIG=+1.15`, while still allowing manual adjustment or disabling in the menu.

---

## Experiment 8: OV7725 Fast-Shutter Incomplete-Reset Residual Charge (`< 1/65 s`) & 1D Inverse Compensation

### 8.1 Phenomenon & Motivation

During 5600K/6000K color-checker and uniform 18% gray-card shoots at fast shutters (`1/500 s` – `1/1000 s`, `ISO 100`), straight-out-of-camera JPEGs and DNGs exhibited a **sharp yellow-green band / step** along the vignette-darkened left/right edges (e.g., `CDI01496`, `CDI01500` showing a `-13.7%` localized `B/G` dip around `x ≈ 450` and `x ≈ 110`, completely absent at `1/100 s` `CDI01498` and `1/25 s` `CDI01492`). Cross-checking 10+ historical captures showed the dip always occurred at a constant **idle-line integrated charge** rather than a fixed spatial coordinate, pointing to an OV7725 rolling-shutter pixel reset anomaly.

- **Data provenance**:
  - `[Measured]`: Controlled live-hardware register sweep (Experiment A: `A0–A6`) and exposure/ISO/dummy-line sweep (Experiment B: `B1`, 10 conditions × 32 horizontal 20×64-px bins) acquired directly from the OV7725 AL422B FIFO on the stationary 5600K 18% gray card (`x = 130..510`), plus out-of-sample real DNGs (`CDI01500` `1/500 s`, `CDI01496` `1/500 s`, `CDI01493` `1/1000 s`).
  - `[Script Stats]`: Nonlinear logistic fit over all 12 hardware sweeps and verification of pure-integer monotonicity and residual `B/G` error.

### 8.2 Experiment A: Hardware Root-Cause Isolation (`AEC = 46`, `1/500 s`, `ISO 100`, Stationary 5600K Gray Card)

| Test | OV7725 Register Change | `B/G` Dip (`x=130..510`) | Key Linear Observation (`linB` @ `x=330` vs `x=450`) | Conclusion |
| :--- | :--- | :---: | :--- | :--- |
| `A0` Baseline | Stock `ov7725_RAW_init()` (`DM_LN=0`, `45 fps`) | **`-13.9%`** | `539.5` vs `320.8` (`B/G: 0.621 → 0.536`) | Reference yellow-green step |
| `A1` BPC/WPC OFF | `DSP_Ctrl1 (0x64) = 0x84` | `-14.0%` | Identical to `A0` | **Ruled out** (not defect-pixel correction) |
| `A2` Gamma OFF | `COM7 = 0x11`, `DSP_Ctrl1 = 0x80` (linear raw) | **`-17.2%`** | Step **persists** in pure linear raw | **Proves pre-DSP / pre-Gamma analog origin** |
| `A3` ABLC OFF | `COM13 = 0x00 / 0x80 / 0xE2` | `-13.7% .. -14.1%` | Identical to `A0` | **Ruled out** (not black-level clamp) |
| `A6` Misc Timing | `COM12 = 0x00/0x80/0xC0`, `COM6 = 0xC5/0x43`, `COM8 = 0x00` | `-13.3% .. -14.3%` | Identical to `A0` | **Ruled out** (not HREF/reset/AE-digital) |
| **`A4` Dummy Lines** | `DM_LN = 250 / 500 / 1000` (fixed `AEC = 46`) | `-13.9%` → **`-3.5%`** | `x=450` Blue jumps **`320.8 → 405.4 (+84.6 LSB)`** while `x=330` locks at `540.9 (+1.4 LSB)` | **Proves fixed `+76..85 LSB` saturation ceiling driven by $`T_{\text{idle}} = (500 + \text{DM\_LN}) - \text{AEC}`$** |
| **`A5` Frame Rate** | `COM4 = 0xC1` (`60 fps`, `AEC = 61`, same `1/500 s`) | Step **moves to center** | Center `x=330` Blue drops **`539.5 → 457.0 (-82.5 LSB)`** | **Proves 25% shorter $`T_{\text{idle}}`$ shifts the overflow threshold right across the frame center** |

**Proven silicon law**: During rolling-shutter idle lines $`T_{\text{idle}} = (500 + \text{DM\_LN}) - \text{AEC}`$, pixels accumulate un-readout charge $`Q_{\text{idle}} \propto (y_{\text{true}} / \text{GAIN}) \cdot (T_{\text{idle}} / \text{AEC})`$. Once $`Q_{\text{idle}}`$ overflows the OV7725 photodiode anti-blooming / soft-reset well (`Q_mid ≈ 3300–4200` 12-bit pre-gain units), the incomplete pixel reset leaves a fixed pre-gain residual charge $`\Delta Q_{\max} \approx +76\text{ LSB}`$ that is then amplified by analog `GAIN`:

$$y_{\text{meas}} = y_{\text{true}} + \text{GAIN} \cdot \Delta Q_{\max} \cdot \sigma\!\left(\frac{Q_{\text{idle}} - Q_{\text{mid},c}}{Q_w}\right), \qquad Q_{\text{idle}} = \frac{y_{\text{true}} \cdot T_{\text{idle}}}{\text{AEC} \cdot \text{GAIN}}$$

Because `G` is ~1.7× brighter than `B` under 5600K light, as lens vignetting dims the edges, `B` drops below its overflow threshold *earlier* than `G`—losing `+76 LSB` while `G` still carries `+76 LSB`, producing the sudden `-14% .. -40%` `B/G` yellow-green band. No OV7725 register disables this analog soft-reset ceiling.

### 8.3 Experiment B: Pure-Integer 1D Inverse Model & Firmware Adoption

- **Calibrated parameters (`[Script Stats]`, 10 `DM_LN=0` live hardware sweeps `1/1900 s .. 1/128 s`, `ISO 100..400`, centered across cold/warm die states `CDI01496 / 1500 / 1501`)**:
  - `dQ_max = 76 LSB` (pre-gain 12-bit), `Q_w = 300`, `Q_mid_R = 4200`, `Q_mid_G = 4400`, `Q_mid_B = 3600` (per-channel JPEG/LCD/AWB, centered between cold `~3840` and hot `~3150` die states), `Q_mid_shared = 4000` (single-table DNG `0xC618`).
  - Implemented as a 33-entry symmetric `Q10` logistic Flash LUT (`66 B` `.rodata`, `0 B` `.bss`, `0` float, `0` 64-bit div) inverted via exact integer bisection (`<= 12` iterations, proven 100% monotone across `0..4064 × all AECs × ISO 100..3200`).
  - Strictly disabled (**bit-exact identity**) for `AEC >= 350` (`>= 1/65 s`, completely bypassing indoor 50 Hz `1/50 s` and 60 Hz `1/60 s`, where the forward step is identically zero), leaving indoor/slow/night captures 100% untouched. Shared G-anchored white-point rescale preserves `raw8 = 255 → 4064` with zero color-ratio drift.

| Hardware Sweep (`5600K` Gray Card) | Raw `B/G` Dip (`x=130..510`) | Shared 1D (`Q_mid=4000`, DNG) | Per-Channel 1D (`R/G/B`, JPEG/LCD) |
| :--- | :---: | :---: | :---: |
| `B1_iso400_12` (`1/1900 s`, `ISO 400`) | `-39.6%` | `-14.9%` | **`-4.1%`** |
| `B1_aec_16` (`1/1435 s`, `ISO 100`) | `-33.1%` | `-10.4%` | **`-3.3%`** |
| `B1_aec_23` (`1/1000 s`, `ISO 100`) | `-26.2%` | `-7.3%` | **`-3.5%`** |
| `B1_iso200_23` (`1/1000 s`, `ISO 200`) | `-25.6%` | `-7.9%` | **`-3.3%`** |
| `B1_aec_32` (`1/717 s`, `ISO 100`) | `-18.9%` | `-5.7%` | **`-5.2%`** |
| `B1_aec_46` (`1/500 s`, `ISO 100`) | `-13.8%` | `-6.2%` | **`-2.2%`** |
| `B1_aec_65` (`1/353 s`, `ISO 100`) | `-10.0%` | `-4.5%` | **`-2.1%`** |
| `B1_aec_92` (`1/250 s`, `ISO 100`) | `-6.7%` | `-3.3%` | **`-2.9%`** |
| `B1_aec_180` (`1/128 s`, `ISO 100`) | `-3.5%` | `-3.3%` | **`-2.1%`** |
| **Overall Pure-Integer LUT Fit (10 sweeps)** | — | — | **`RMS = 1.16%`, `max = 3.22%`** |
| *Out-of-sample `CDI01500.dng` (`1/500 s`)* | `-13.7%` | — | **`-2.9%`** |

- **Firmware integration (`0 ms` pixel-loop overhead, `+4 B` `.data`, `0 B` `.bss`)**:
  - **JPEG** ([c3m1_jpeg.c](../Core/Src/c3m1_jpeg.c)): Per-channel `(R=4200, G=4400, B=3600)` folded into `s_wb_lut[0..3]` for all 4 paths (Color & B&W, Warped & Unwarped).
  - **DNG** ([main.c](../Core/Src/main.c) `save_dng_from_fifo`): Shared `Q_mid=4000` `LinearizationTable (0xC618)` built in scratch SRAM (`0 B` stack/RAM) for both the DNG header and 160×120 embedded thumbnail.
  - **Live View & AWB** ([main.c](../Core/Src/main.c) + [ov7725.c](../Drivers/BSP/OV7725/ov7725.c)): Per-channel `(4200, 4400, 3600)` folded into `s_lut_r6/g6/b6` (rebuilt only on >6% fast-shutter AEC change) and applied to Gray-World AWB frame averages `(avg_r, avg_g, avg_b)` so fast-shutter auto white balance is unbiased.
- **On-device shot verification (`[Measured]`, 5600K 18% gray card, `ISO 100`)**:
  - `CDI01505.jpg` (`1/500 s`, raw `B/G -12.2%`): right-edge transition zone (`x = 420..540`) flattened to sRGB `B-G = +0.3 .. -1.1 LSB` (vs. `CDI01500.jpg` `+6.3 → -3.9 LSB` olive-yellow band); all 6 top gray patches clean.
  - `CDI01504.jpg` (`1/1000 s`, raw `B/G -21.7%`): transition zone flattened to `B-G = +1.0 .. -2.0 LSB`, zero visible band.
  - `CDI01506.jpg` (`1/300 s`, raw `B/G -7.0%`): full-frame sRGB `B-G` swing `3.4 LSB`.
  - Cold-vs-warm comparison (`CDI01496` cold `Q_mid_B ≈ 3840`, `CDI01501` cool `~3550`, `CDI01500 / 1505 / B1` warm `~3130–3250`) revealed ~`±10%` thermal drift of the photodiode reset threshold; centered `(4200, 4400, 3600)` balances both cold and warm die states.

### 8.4 Thermal vs. Supply-Voltage Drift Control Experiment

To test whether the observed `±10%` `Q_mid_B` drift could be dynamically compensated using STM32F103's internal temperature sensor (`ADC1 CH16`, self-calibrated against `VREFINT CH17`), a controlled cold-boot → 10-min battery warm-up → USB-charging experiment was executed on the same 5600K gray card (`[Measured]`):

| Sample / State | `MCU_T` (`CH16`) | `VDD` (`VREFINT`) | `Vbat` | Measured `Q_mid_B` | Option 1 (`4200/4400/3600`) Full-Frame `B-G` Swing (Transition `x=360..510`) |
| :--- | :---: | :---: | :---: | :---: | :---: |
| `CDI01496` (cold boot) | *~36 °C* | — | — | `3,840` | — |
| `CDI01501` (cool reboot) | *~38 °C* | — | — | `3,704` | — |
| **`CDI01508` (10-min battery warm-up, `1/510 s`)** | **`41.9 °C`** | **`3237 mV`** | `3345 mV` | **`3,410`** | **`3.8 LSB`** (`+2.5 .. +2.1`, **`±0.9 LSB`**) |
| **`CDI01509` (+8-min USB charging, `1/490 s`)** | **`43.8 °C (+1.9 °C)`** | **`3305 mV (+68 mV)`** | `3631 mV` | **`3,255 (-155)`** | **`4.6 LSB`** (`-0.6 .. -0.7`, **`±0.45 LSB`**) |
| `CDI01505` (19-min continuous warm, `1/500 s`) | *~44.5 °C* | — | — | `3,219` | `5.7 LSB` (`+0.3 .. -1.1`, `±0.7 LSB`) |

- **Physical proof**: Plugging in USB raised `VDD` by `+68 mV` (`3237 → 3305 mV`) and `Vbat` by `+286 mV`, yet `Q_mid_B` moved **downward** by `-155` as `MCU_T` rose `+1.9 °C` (`-81 / °C`, `-2.4% / °C`), conclusively ruling out supply-voltage variation and proving thermal drift of the photodiode reset barrier.
- **Production decision (no uncalibrated `CH16` thermal term)**: Unlike STM32F4/G0/H7, the STM32F103 stores **no factory ROM temperature calibration constants**; per DS5319 Table 50, `V25` spans `1.34–1.52 V` (`±90 mV ≈ ±21 °C` chip-to-chip). Applying an uncalibrated `Q_mid(T_mcu)` formula across production units would inject up to `±1,680` error. Because fixed centered `(4200, 4400, 3600)` already flattens the transition zone to **`±0.5–1.0 LSB`** across cold boot, battery warm-up, and USB charging with zero unit-to-unit risk, it is retained as the final production calibration.

---

## 9. Dual-Illuminant Color Calibration (SpyderCheckr 24 + Sony A7R5 Reference)

### 9.1 Setup, Linearity Verification & Optical Glare Separation

Using a **Datacolor SpyderCheckr 24** (`SpyderCheckr_Color_Data_V2`, CIE Lab D50 reference) lit by a high-CRI bi-color studio LED at 45° incidence, 9 zero-clipping RAW calibration frames (`CDI01510–CDI01518`) were captured on `v0.2.1 (fc90893)` alongside Sony A7R5 custom-WB reference readings on the 18% gray card:

- **Illuminant ground truth (Sony A7R5 on 18% gray card)**:
  - Lamp 3200K setting → A7R5 **`3200K G2`**; Lamp 5600K setting → A7R5 **`5200K G2`**.
  - Reconciled quantitatively: SpyderCheckr's matte paper itself has mild warm-pink reflectance (`3E Gray40: a* = +0.69, b* = +1.86`, shifting neutral WB `~-380 K` under 5600K and `~-110 K` under 3200K), while the studio LED sits slightly below the daylight/Planckian locus (`duv ≈ -0.0016`, requiring `G2` / ACR Tint `~-6 .. -8` green compensation).
- **Spatial gradient cancellation**:
  - **5600K** (`CDI01511` + `CDI01510` 18% gray card): 2D quadratic flat-field (`residual mean 0.92%`, lens color-shading span `~4%`); with vs. without flat-fielding changed fitted CCM accuracy by only `0.01 ΔE2000`.
  - **3200K** (`CDI01515` 0° × `CDI01517` 180° geometric mean): cancels `-28.3%/400px` horizontal and `+10.6%/300px` vertical 45° lamp gradient identically; held-out `CDI01516` (`1/100 s` 180°) cross-validated to `0.01 ΔE2000`.
- **Independent exposure-ratio linearity & veiling-glare check (`CDI01517 1/50 s` vs `CDI01516 1/100 s`)**:
  - Linearized `1E..5E` ratios spanned **`2.008–2.027`** (`< 0.5%` linearity error across the full tone scale), while `6E Black` also doubled (`2.064×`), proving the residual `~1.5–2%` black lift is optical veiling glare from the uncoated M12 lens rather than black-level error. Separating glare during fitting prevented over-amplifying matrix noise on dark saturated patches.

### 9.2 Root Cause & Fitted Dual-Illuminant Matrices

Auditing the legacy single-illuminant firmware exposed two systematic issues:
1. The hand-tuned JPEG CCM (`R: [312, -84, +28]`, `G: [-28, 324, -40]`, `B: [-16, -48, 320]`) had the **wrong sign on `R←B` (`+28`)**, adding rather than subtracting OV7725's blue/cyan crosstalk into red, causing severe desaturation and hue shift on Cyan (`1F`), Magenta (`2F`, shifted salmon-orange), Green (`5F/5G`), and Yellow (`3F`). `playback.c` still carried an even older legacy CCM (`384/-92/-36`).
2. `c3m1_dng.c` wrote only a single `CalibrationIlluminant1 = 21 (D65)` matrix (`ColorMatrix1`), leaving 3200K tungsten scenes under-saturated in green/yellow, and `c3m1_wb_gains_to_kelvin()` / `c3m1_cfg_wb_gains()` drifted from measured gains.

**Production calibration deployed (`[Measured]`)**:
- **DNG 1.4 Dual-Illuminant Matrices** ([c3m1_dng.c](../Core/Src/c3m1_dng.c), both single-frame and 16-bit HDR DNG; worst-case header `1,872 B / 2,048 B`, `176 B` spare):
  - `ColorMatrix1` (`CalibrationIlluminant1 = 17`, StdA 2856 K, Q10000): `[29208, -19755, 1580; -88, 8900, 3053; 663, 296, 6557]`
  - `ColorMatrix2` (`CalibrationIlluminant2 = 21`, D65 6504 K, Q10000): `[20229, -8752, -2076; -1256, 9677, 1339; 131, 1120, 4682]`
  - Simulated Lightroom/ACR eyedropper on `CDI01510` 18% gray card: **`5182K, Tint -9.6`**; on `CDI01515` `3E`: **`3137K, Tint -6.8`** (matching Sony A7R5 `5200K G2` / `3200K G2`).
- **Per-Frame WB-Interpolated Q8 CCM** ([c3m1_jpeg.h](../Core/Inc/c3m1_jpeg.h), [c3m1_jpeg.c](../Core/Src/c3m1_jpeg.c), [playback.c](../Core/Src/playback.c); exact row sums `== 256`, noise L2 `1.31–1.63×`, `0 B` `.bss` growth):
  - `3200K` (`ratio <= 88`): `R[319, 34, -97]`, `G[-90, 398, -52]`, `B[-22, -116, 394]`
  - `5600K` (`ratio >= 170`): `R[328, 0, -72]`, `G[-75, 405, -74]`, `B[-8, -114, 378]`
  - Computed once per frame by `c3m1_ccm_from_wb()`, shared across VGA JPEG (warped + unwarped), DNG 160×120 thumbnail, HDR tone-mapping, and DNG LCD playback.
- **Synced Kelvin LUT & Manual WB Presets** ([c3m1_jpeg.c](../Core/Src/c3m1_jpeg.c), [c3m1_cfg.c](../Core/Src/c3m1_cfg.c), [main.c](../Core/Src/main.c)):
  - `c3m1_wb_gains_to_kelvin()` `r_tbl[16]`: `{50, 64, 82, 99, 115, 133, 150, 167, 183, 198, 212, 226, 238, 249, 259, 276}` (`2500–9900 K`).
  - Manual WB presets: `3200K = (214, 667)` (`ratio 82`), `5500K = (290, 444)` (`ratio 167`), `6500K = (311, 402)` (`ratio 198`); boot/fallback daylight seed `(290, 444)`.

### 9.3 Before/After Color Accuracy & Live Hardware Verification

| Pipeline / Metric | 5600K `ΔE2000` (24-patch)<br>(Clean CFA / Real Glare) | 3200K `ΔE2000` (24-patch)<br>(Clean CFA / Real Glare) | 18-Color Chroma `ΔE2000`<br>(5600K / 3200K) |
| :--- | :---: | :---: | :---: |
| **Old JPEG CCM (`312/-84/+28`)** | `6.10` / `7.33` | `7.29` / `8.44` | `6.85` / `8.81` |
| **Old DNG Single `CM1` (`D65`)** | `5.55` / `7.20` | `6.36` / `7.67` | — |
| **New Dual Q8 JPEG CCM** | **`3.26` / `4.60`** | **`3.91` / `5.14`** | **`3.09` / `4.54`** |
| **New Dual DNG `CM1 (StdA) + CM2 (D65)`** | **`3.02` / `4.19`** | **`3.34` / `4.36`** | **`2.73` / `3.60`** |

- **On-device shot verification (`[Measured]`, `CDI01519–CDI01522`, `1/100 s`, `ISO 100`)**:
  - **18% Gray Card AWB & Neutrality**: `CDI01519.jpg` (`3200K`) center sRGB = **`(102.2, 101.1, 100.1)`** (`max Δ = 2.1`, Kelvin readout **`3100 K`**); `CDI01522.jpg` (`5600K`) center sRGB = **`(98.8, 100.1, 101.0)`** (`max Δ = 2.2`, Kelvin readout **`5300 K`**).
  - **Straight-out-of-camera JPEG 18-color Chroma `ΔE2000`**: `5600K` dropped from **`6.79 → 4.30` (-37%)** (`CDI01511` → `CDI01521`: Blue `2.21`, Red `2.73`, Light Skin `4.35`, Magenta `10.75 → 5.80`); `3200K` dropped from **`9.40 → 5.01` (-47%)** (`CDI01515` → `CDI01520`: Red `2.29`, Blue `3.30`, Orange `5.08`).
  - **DNG header check**: All 4 captures passed strict ascending TIFF IFD0 tag validation with `CI1 = 17`, `CI2 = 21`, and exact `CM1/CM2` payloads.

### 9.4 High-ISO Verification, Steady-State `BL_B` Alignment & CCM Chroma-Noise Damping

To verify ISO invariance under the most demanding illuminant (`3200K` tungsten, `WB_B ≈ 2.65–2.72×`), paired `ISO 800` (`CDI01526`) and `ISO 1600` (`CDI01527`) SpyderCheckr frames were compared against `ISO 100` (`CDI01520`):

- **CFA matrix ISO invariance confirmed (`[Measured]`)**: Straight-out-of-camera 18-color Chroma `ΔE2000` stayed nearly constant from `ISO 100` (`5.73`) → `ISO 800` (`5.76`) → `ISO 1600` (`6.01`), proving separate per-ISO color matrices are unnecessary.
- **Shadow blue-haze diagnosis**: At `ISO 1600`, dark shadows (`6E Black` and matte black bezel) showed a `+30.2 .. +33.5` sRGB blue cast (`σ(B-G) = 29.5`). RAW median inspection across 3 dark zones revealed `BL_B = 46` (from the short-exposure dark frame) under-subtracted `B` by `~18–22 ADU` relative to steady-state `CDI01252` (`~64 ADU`), which multiplied by `vignette (1.6×) × WB_B (2.72×) × CCM B_diag (1.54×) ≈ 6.7×` into visible blue shadow fog.
- **Production fixes (`+0 B` RAM, `0` warnings)**:
  1. **Steady-state `ISO 800–1600` black level** ([main.c](../Core/Src/main.c) `c3m1_black_level_grbg12`): Updated `ISO 1600` (`gain_x = 16`) anchor from `[47, 51, 46, 47]` → `[50, 54, 58, 50]` (`ISO 800 → [37, 37, 39, 37]`), preserving bit-exact `ISO 100 = [25, 23, 23, 25]`, `ISO 3200 = [95, 96, 75, 76]`, and strict monotonicity across `gain_x = 1..31`.
  2. **High-ISO CCM off-diagonal damping** ([c3m1_jpeg.h](../Core/Inc/c3m1_jpeg.h), [c3m1_jpeg.c](../Core/Src/c3m1_jpeg.c), [playback.c](../Core/Src/playback.c) `c3m1_ccm_from_wb_iso`): `ISO <= 400` keeps 100% bit-exact full CCM; `ISO 800 → 91%`, `ISO 1600 → 73%`, `ISO 3200 → 58%` off-diagonal scale with exact row sums `== 256` (zero neutral WB shift).
- **On-device verification (`[Measured]`, `ISO 1600` low-light `CDI01528` `1/65 s` & `CDI01529` `1/15 s`)**: Shadow (`G < 50`) blue bias dropped from **`+30.2 → +11.5 / +5.9`** (-62% to -80%), `σ(B-G)` dropped from **`29.5 → 16.6 / 13.3`** (-44% to -55%), and `σ(R-G)` on `CDI01528` dropped from **`36.3 → 10.9`** (-70%).

### 9.5 Optical IR-Cut / Near-Infrared (NIR) Leakage & Lens-Swapping Notes
- **Hardware limitation**: Factory C3M1 units and typical M12 lenses provide weak interference-coated IR-cut filtering (or rely entirely on the lens rear element without a sensor-side IR-cut glass). Because silicon Bayer CFA dyes become largely transparent above `~800 nm`, strong NIR thermal sources (e.g., `700–900 °C` electric BBQ heating coils, glowing charcoal, IR remote LEDs) leak directly into `R/G/B` channels; under warm indoor WB (`B_gain ≈ 667` vs `R_gain ≈ 214`, `~3.1×` blue boost), this NIR leakage renders unmistakably **purple / magenta**. This is an optical hardware characteristic that firmware CCM matrices cannot cancel.
- **Validity of Experiment 9 calibration across lens swaps**: Because the SpyderCheckr 24 calibration in §9.1–§9.4 was captured under LED lighting (negligible `> 700 nm` NIR output), the fitted DNG `ColorMatrix1/2` and in-camera CCM represent the **visible-spectrum OV7725 CFA response** free of NIR contamination:
  - **Swapping to a lens with a standard `650 nm` IR-cut filter**: The `v0.2.2+` color calibration remains directly applicable (`ΔE2000` coating shift is typically `< 0.5–1.5`, mostly absorbed by AWB; only `LENS DIST` and `LENS VIG` need per-lens calibration). Using an **absorptive blue-glass `650 nm` IR-cut** (e.g., BG39-style) eliminates electric-coil purple casts and stabilizes outdoor foliage/black fabrics.
  - **Swapping to a lens without IR-cut (when no sensor-side IR-cut is installed)**: Colors remain accurate under modern indoor LEDs, but strong daylight or tungsten/thermal light will introduce severe NIR contamination (pinkish-grey foliage, purple black polyester, bright purple heating elements) unless a `650 nm` IR-cut filter is added to the optical path.

---

## 10. OV7725 Internal Clock (`F_internal <= 12 MHz`) ADC Margin Verification & Register Audit

### 10.1 Trigger & Review Reference
Following Minimax M4's sensor clock and timing audit ([docs/sensor_clock_review.md](./sensor_clock_review.md), commit `3b234d5`), a second production C3M1 unit (`Camera #2`) was cross-checked across four clock operating points (`29` on-device DNG/JPG pairs, `CDI00073`–`CDI00101`), factory production firmware (`C3M1生产烧录.hex`) disassembly, `OV7725_datasheet.pdf` v1.2, `AL422B.pdf`, and the C3M1 schematics (`CMOS模块电路图.pdf`, `主板电路图.pdf`).

### 10.2 What `sensor_clock_review.md` Correctly Flagged vs. Empirical Refinements
- **Confirmed core finding (`[Measured]` + Datasheet)**:
  - `OV7725_datasheet.pdf` p.3 specifies a single 10-bit A/D converter **shared by the G and BR channels** operating **up to 12 MHz**, and p.13 defines $`F_{\text{internal}} = F_{\text{PLL}} / (2 \times (\text{CLKRC}[5:0] + 1))`$.
  - With the module's `12 MHz` oscillator (`OSC1`), the previous `COM4=0x81 (6× = 72 MHz)` + `CLKRC=0x00/0x80` setting ran at **`F_internal = 36 MHz`** (`300%` of the 12 MHz limit; `f_pixel = PCLK = 18 MHz`, `150%`), invalidating the earlier "25% ADC headroom" claim.
  - Preserving `CLKRC Bit[7]=1` (reset default `0x80`) and respecting `tS:REG` settling on init/mode switches were also confirmed.
  - Earlier informal counter-arguments citing Linux `drivers/media/i2c/ov772x.c` were rejected because `ov772x.c` only exposes 2-byte/pixel `YUV/RGB` output modes (`tP = 2 × tPCLK`), not 1-byte/pixel Bayer RAW (`tP = tPCLK`).
- **Empirical refinements (`[Script Stats]` + `AL422B.pdf`)**:
  - The failure domain is **OV7725's internal analog / ADC reference domain**, not the AL422B digital write-side setup/hold window: `AL422B.pdf` p.8 only requires `tDS >= 6 ns`, `tDH >= 3 ns`, `tWC >= 20 ns` (`50 MHz` max), whereas OV7725's `tSU = 15 ns` is the minimum setup *guaranteed* by the sensor. Every corrupted row across `CDI00073`–`CDI00101` exhibited **zero horizontal pixel shift** and manifested as pre-gain additive analog offsets, rolling-shutter reset crosstalk, or whole-row black-clamp collapses with symmetric positive pre-/post-overshoots.
  - Disassembling `C3M1生产烧录.hex` showed factory live preview (`0x08002518`) runs at `COM4=0x41 (4× = 48 MHz)`, `CLKRC=0x01 (/2)` → **`F_internal = 12.0 MHz`** (`f_pixel = 6.0 MHz`, `GAIN <= 8×`), which is why factory preview was clean on `Camera #2`.

### 10.3 Four-Clock Step Verification on `Camera #2` (`[Measured]` / `[Script Stats]`)

| Operating Point | `COM4` (PLL) | `CLKRC` | `F_internal` | `f_pixel` (`PCLK`) | Ratio vs. `12 MHz` | Observed on `Camera #2` (Same Scene / Hardware) |
| :--- | :---: | :---: | :---: | :---: | :---: | :--- |
| `6bce935` (`CDI00073–75`) | `0x81` (`6×` = 72M) | `0x80` (`/1`) | **`36 MHz`** | `18 MHz` | `3.0×` | Severe `Δy = -AEC` dark-green negative ghost (`R/B/G1` crushed, `G0` intact) + `y + AEC = 502..503` VBLANK crosstalk band (also faintly present on `Camera #1` `CDI01271`) |
| 4× fast (`CDI00076, 79–82`) | `0x41` (`4×` = 48M) | `0x80` (`/1`) | **`24 MHz`** | `12 MHz` | `2.0×` | Ghost gone; full-screen `~2.0–2.6 kHz` pure additive pre-gain offset stripes (equal RMS on bright wall `36.1` vs. dark monitor `32.8 ADU`, scales linearly with ISO) |
| 6× div2 (`CDI00084–95`) | `0x81` (`6×` = 72M) | `0x81` (`/2`) | **`18 MHz`** | `9 MHz` | `1.5×` | Ghost & `2 kHz` stripes gone; intermittent whole-row negative black collapses (`-40..-80 raw8`) with `+20..+45` positive pre-/post-spikes |
| 6× div2, `COM13=0x00` (`CDI00096–101`) | `0x81` (`6×` = 72M) | `0x81` (`/2`) | **`18 MHz`** | `9 MHz` | `1.5×` | Worse (up to 56 consecutive zeroed rows in `CDI00101`, `GR/BG` row split) → ruled out hardware ABLC (`COM13`) as root cause |
| **`19ae38d` + `CDI00077/78/83` + Stock Preview** | **`0x41` (`4×` = 48M)** | **`0x81` (`/2`)** | **`12 MHz`** | **`6 MHz`** | **`1.0×`** | **All three artifact classes 100% eliminated** |

### 10.4 Production Fix (`6bce935` + `19ae38d`)
1. **Single datasheet-compliant clock across all shutter speeds (`1/8000 s` – `2 s`)**: `COM4 = 0x41` (4× PLL = `48 MHz`) + `CLKRC = 0x81` (`Bit[7]=1` preserved) → **`F_internal = 12.0 MHz`**, `PCLK = f_pixel = 6.0 MHz`, `OV7725_LINES_PER_SEC = 7,653` (`15.0 fps` VGA RAW). Because `1/25 s = 306 lines < 510` (`DM_LN=0`) and `2 s = 15,306 lines < 65,535`, runtime `CLKRC` switching is completely eliminated.
2. **Datasheet v1.2 Table 6 register audit**: Preserved `CLKRC Bit[7]=1`, `DSP_Ctrl3 = 0x10`, `COM9 = 0x4A` (removed `0x70 Not allowed`); removed `COM5 = 0x00` (Rev 1.2 `Bit[3:2]=00 Not allowed`, leaving reset default `0x01`); set `COM2 = 0x00` (1× drive matching factory firmware) and `COM8 = 0x00`; removed unused YUV/RGB DSP writes (`COM6`, `AWBCtrl3=0xAA`, `MTX*`, `SDE`, `UVADJ0`, `EDGE*`); added `2 ms` settle delays after `COM4`/`CLKRC`/`COM7` writes and sleep-wake PLL restore.
3. **Full-pipeline constant resynchronization**: Updated shutter/dummy tables, `c3m1_cfg_min_auto_aec()`, anti-flicker P-curve knees, EXIF shutter conversion, HDR/JSR/TRNG/wake VSYNC timeouts, AWB daylight ceiling guard (`aec_fast <= 8`), `C3M1_OV7725_UNSTEP_MAX_AEC` (kept at `350U` since `(500 - AEC)/AEC` is a dimensionless line ratio), `c3m1_ov7725_aec_from_exp()`, and optical TX default rate (`8 → 6 FPS` for the 15 fps AL422B Nyquist ceiling). Verified clean on `Camera #2` with zero warnings and zero soft-float.
