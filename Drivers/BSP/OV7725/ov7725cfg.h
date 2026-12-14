/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        ov7725cfg.h
 * @brief       OV7725 Datasheet v1.2 register addresses and C3M1 12 MHz 644x480 Bayer RAW init table.
 */

#ifndef C3M1_OV7725CFG_H_
#define C3M1_OV7725CFG_H_

#include "ov7725.h"

/* OV7725 Datasheet v1.2 Table 6 register addresses used by C3M1 */
#define GAIN                  0x00U
#define AECH                  0x08U
#define COM2                  0x09U
#define PID                   0x0AU
#define VER                   0x0BU
#define COM3                  0x0CU
#define COM4                  0x0DU
#define COM5                  0x0EU
#define AEC                   0x10U
#define CLKRC                 0x11U
#define COM7                  0x12U
#define COM8                  0x13U
#define COM9                  0x14U
#define HSTART                0x17U
#define HSIZE                 0x18U
#define VSTRT                 0x19U
#define VSIZE                 0x1AU
#define MIDH                  0x1CU
#define MIDL                  0x1DU
#define HOutSize              0x29U
#define VOutSize              0x2CU
#define HREF                  0x32U
#define DM_LNL                0x33U
#define DM_LNH                0x34U
#define COM13                 0x3EU
#define TGT_B                 0x42U
#define TGT_R                 0x43U
#define TGT_Gb                0x44U
#define TGT_Gr                0x45U
#define FixGain               0x4DU
#define AWB_Ctrl0             0x63U
#define DSP_Ctrl1             0x64U
#define DSP_Ctrl2             0x65U
#define DSP_Ctrl3             0x66U
#define DSP_Ctrl4             0x67U
#define GAM1                  0x7EU
#define GAM2                  0x7FU
#define GAM3                  0x80U
#define GAM4                  0x81U
#define GAM5                  0x82U
#define GAM6                  0x83U
#define GAM7                  0x84U
#define GAM8                  0x85U
#define GAM9                  0x86U
#define GAM10                 0x87U
#define GAM11                 0x88U
#define GAM12                 0x89U
#define GAM13                 0x8AU
#define GAM14                 0x8BU
#define GAM15                 0x8CU
#define SLOP                  0x8DU

#define OV7725_CLKRC_RESERVED 0x80U /* Bit[7] reset default = 1 (datasheet p.13) */
#define OV7725_CLKRC_VAL      (OV7725_CLKRC_RESERVED | 0x01U) /* 0x81: F_int=12MHz, 6MHz PCLK, 7,653 lines/s */
#define OV7725_CLKRC_FAST     OV7725_CLKRC_VAL
#define OV7725_CLKRC_SLOW     OV7725_CLKRC_VAL

/* C3M1 644x480 Processed Bayer RAW (10-bit Gamma -> 8-bit) datasheet-compliant initialization table */
static const uint8_t ov7725_init_reg_tbRAW[][2] =
{
    /* Clock & output drive */
    { COM4,      0x41U }, /* 4x PLL (48 MHz from 12 MHz XCLK); reset default */
    { CLKRC,     OV7725_CLKRC_VAL }, /* 0x81: F_int = 12 MHz (<= 12 MHz ADC spec), 6 MHz PCLK, 7,653 lines/s */
    { COM2,      0x00U }, /* 1x output drive (minimizes DOVDD/VCC3.3 switching droop) */
    { COM7,      0x01U }, /* VGA Processed Bayer RAW (Bit4=0 keeps 10-bit DSP Gamma -> 8-bit companding) */

    /* Manual exposure, gain, ABLC, and AWB disable */
    { AECH,      0x00U },
    { AEC,       0x4DU }, /* Initial ~1/100 s (77 lines @ 7,653 lines/s) */
    { GAIN,      0x00U }, /* 1x analog gain (ISO 100) */
    { COM13,     0xE6U }, /* Hardware ABLC ON + gain trigger; preserve Bit[1:0]=10 default; TGT_* default 0x80 */
    { AWB_Ctrl0, 0x30U }, /* Disable AWB gain & calc (Bit[7:6]=00), preserve Bit[5:4]=11 default */
    { COM8,      0x00U }, /* Disable all on-chip auto loops (AEC/AGC/AWB/banding/fast-AE) */
    { COM9,      0x4AU }, /* Reset default (32x ceiling, Bit[3]=1 reserved, Bit[1]=1 drop corrupt HREF) */

    /* Active 644x480 VGA RAW window */
    { HSTART,    0x23U },
    { VSTRT,     0x07U },
    { HSIZE,     0xA1U }, /* 644 px */
    { VSIZE,     0xF0U }, /* 480 lines */
    { HREF,      0x00U },
    { HOutSize,  0xA1U }, /* 644 px */
    { VOutSize,  0xF0U }, /* 480 lines */

    /* DSP control: FIFO + 10-bit Gamma + BPC/WPC only */
    { FixGain,   0x00U },
    { DSP_Ctrl1, 0x87U }, /* FIFO + 10-bit Gamma (GAM1..GAM15) + BPC/WPC; demosaic/matrix/SDE/UV off */
    { DSP_Ctrl2, 0x00U },
    { DSP_Ctrl3, 0x10U }, /* Preserve Bit[4]=1 reset default */
    { DSP_Ctrl4, 0x02U }, /* RAW8 post-Gamma companded output */

    /* 10-bit -> 8-bit Gamma LUT (matches c3m1_dng.c LinearizationTable) */
    { GAM1,      0x0CU },
    { GAM2,      0x16U },
    { GAM3,      0x2AU },
    { GAM4,      0x4EU },
    { GAM5,      0x61U },
    { GAM6,      0x6FU },
    { GAM7,      0x7BU },
    { GAM8,      0x86U },
    { GAM9,      0x8EU },
    { GAM10,     0x97U },
    { GAM11,     0xA4U },
    { GAM12,     0xAFU },
    { GAM13,     0xC5U },
    { GAM14,     0xD7U },
    { GAM15,     0xE8U },
    { SLOP,      0x20U },

    { COM3,      0xD0U }, /* VFLIP + HMIRROR: upright orientation matching C3M1 preview */
};

#endif /* C3M1_OV7725CFG_H_ */
