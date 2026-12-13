/**
 ****************************************************************************************************
 * @file        ov7725cfg.h
 * @author      正点原子团队(ALIENTEK)
 * @version     V1.0
 * @date        2020-04-26
 * @brief       OV7725 驱动代码
 * @license     Copyright (c) 2020-2032, 广州市星翼电子科技有限公司
 ****************************************************************************************************
 * @attention
 *
 * 实验平台:正点原子 STM32F103开发板
 * 在线视频:www.yuanzige.com
 * 技术论坛:www.openedv.com
 * 公司网址:www.alientek.com
 * 购买地址:openedv.taobao.com
 *
 * 修改说明
 * V1.0 20200426
 * 第一次发布
 *
 ****************************************************************************************************
 */

#ifndef __OV7725CFG_H
#define __OV7725CFG_H

#include "ov7725.h"

/* OV7725寄存器宏定义 */
#define GAIN      0x00
#define BLUE      0x01
#define RED       0x02
#define GREEN     0x03
#define BAVG      0x05
#define GAVG      0x06
#define RAVG      0x07
#define AECH      0x08
#define COM2      0x09
#define PID       0x0A
#define VER       0x0B
#define COM3      0x0C
#define COM4      0x0D
#define COM5      0x0E
#define COM6      0x0F
#define AEC       0x10
#define CLKRC     0x11
#define OV7725_CLKRC_RESERVED 0x80U /* Bit[7] reset default = 1 (datasheet p.13) */
#define OV7725_CLKRC_VAL      (OV7725_CLKRC_RESERVED | 0x01U) /* 0x81: F_int=12MHz (<=12MHz ADC spec), 6MHz PCLK, 7,653 lines/s */
#define OV7725_CLKRC_FAST     OV7725_CLKRC_VAL
#define OV7725_CLKRC_SLOW     OV7725_CLKRC_VAL
#define COM7      0x12
#define COM8      0x13
#define COM9      0x14
#define COM10     0x15
#define REG16     0x16
#define HSTART    0x17
#define HSIZE     0x18
#define VSTRT     0x19
#define VSIZE     0x1A
#define PSHFT     0x1B
#define MIDH      0x1C
#define MIDL      0x1D
#define LAEC      0x1F
#define COM11     0x20
#define BDBase    0x22
#define BDMStep   0x23
#define AEW       0x24
#define AEB       0x25
#define VPT       0x26
#define REG28     0x28
#define HOutSize  0x29
#define EXHCH     0x2A
#define EXHCL     0x2B
#define VOutSize  0x2C
#define ADVFL     0x2D
#define ADVFH     0x2E
#define YAVE      0x2F
#define LumHTh    0x30
#define LumLTh    0x31
#define HREF      0x32
#define DM_LNL    0x33
#define DM_LNH    0x34
#define ADoff_B   0x35
#define ADoff_R   0x36
#define ADoff_Gb  0x37
#define ADoff_Gr  0x38
#define Off_B     0x39
#define Off_R     0x3A
#define Off_Gb    0x3B
#define Off_Gr    0x3C
#define COM12     0x3D
#define COM13     0x3E
#define COM14     0x3F
#define COM16     0x41
#define TGT_B     0x42
#define TGT_R     0x43
#define TGT_Gb    0x44
#define TGT_Gr    0x45
#define LC_CTR    0x46
#define LC_XC     0x47
#define LC_YC     0x48
#define LC_COEF   0x49
#define LC_RADI   0x4A
#define LC_COEFB  0x4B
#define LC_COEFR  0x4C
#define FixGain   0x4D
#define AREF1     0x4F
#define AREF6     0x54
#define UFix      0x60
#define VFix      0x61
#define AWBb_blk  0x62
#define AWB_Ctrl0 0x63
#define DSP_Ctrl1 0x64
#define DSP_Ctrl2 0x65
#define DSP_Ctrl3 0x66
#define DSP_Ctrl4 0x67
#define AWB_bias  0x68
#define AWBCtrl1  0x69
#define AWBCtrl2  0x6A
#define AWBCtrl3  0x6B
#define AWBCtrl4  0x6C
#define AWBCtrl5  0x6D
#define AWBCtrl6  0x6E
#define AWBCtrl7  0x6F
#define AWBCtrl8  0x70
#define AWBCtrl9  0x71
#define AWBCtrl10 0x72
#define AWBCtrl11 0x73
#define AWBCtrl12 0x74
#define AWBCtrl13 0x75
#define AWBCtrl14 0x76
#define AWBCtrl15 0x77
#define AWBCtrl16 0x78
#define AWBCtrl17 0x79
#define AWBCtrl18 0x7A
#define AWBCtrl19 0x7B
#define AWBCtrl20 0x7C
#define AWBCtrl21 0x7D
#define GAM1      0x7E
#define GAM2      0x7F
#define GAM3      0x80
#define GAM4      0x81
#define GAM5      0x82
#define GAM6      0x83
#define GAM7      0x84
#define GAM8      0x85
#define GAM9      0x86
#define GAM10     0x87
#define GAM11     0x88
#define GAM12     0x89
#define GAM13     0x8A
#define GAM14     0x8B
#define GAM15     0x8C
#define SLOP      0x8D
#define DNSTh     0x8E
#define EDGE0     0x8F
#define EDGE1     0x90
#define DNSOff    0x91
#define EDGE2     0x92
#define EDGE3     0x93
#define MTX1      0x94
#define MTX2      0x95
#define MTX3      0x96
#define MTX4      0x97
#define MTX5      0x98
#define MTX6      0x99
#define MTX_Ctrl  0x9A
#define BRIGHT    0x9B
#define CNST      0x9C
#define UVADJ0    0x9E
#define UVADJ1    0x9F
#define SCAL0     0xA0
#define SCAL1     0xA1
#define SCAL2     0xA2
#define SDE       0xA6
#define USAT      0xA7
#define VSAT      0xA8
#define HUECOS    0xA9
#define HUESIN    0xAA
#define SIGN      0xAB
#define DSPAuto   0xAC

/* OV7725 644x480 Processed Bayer RAW (10-bit Gamma -> 8-bit) minimal datasheet-compliant table.
 * Verified bit-for-bit against OV7725 Datasheet v1.2 Table 6:
 *   - COM4=0x41 (4x PLL=48MHz) + CLKRC=0x81 -> F_internal=12.0MHz (<=12MHz ADC limit), 6MHz PCLK, 15fps
 *   - COM2=0x00 (1x I/O drive, matches factory firmware, minimizes DOVDD/VCC3.3 switching droop)
 *   - COM5 left at reset default 0x01 (avoids Rev 1.2 Bit[3:2]=00 "Not allowed")
 *   - Unused YUV/RGB DSP registers (MTX/SDE/UVADJ/EDGE/AEW/AWBCtrl3) left at reset defaults.
 */
const uint8_t ov7725_init_reg_tbRAW[][2] =
{
    /* Clock & output drive */
    {COM4,      0x41}, /* 4x PLL (48MHz from 12MHz XCLK); reset default */
    {CLKRC,     OV7725_CLKRC_VAL}, /* 0x81: Bit[7]=1 default, /2 prescaler -> F_int=12MHz, 7,653 lines/s */
    {COM2,      0x00}, /* 1x output drive (matches stock firmware; reduces rail switching noise) */
    {COM7,      0x01}, /* VGA Processed Bayer RAW (Bit4=0 enables 10-bit DSP Gamma -> 8-bit companding) */

    /* Manual exposure, gain, ABLC, and AWB disable */
    {AECH,      0x00},
    {AEC,       0x4D}, /* Initial ~1/100s (77 lines @7,653 lines/s) */
    {GAIN,      0x00}, /* 1x analog gain (ISO 100) */
    {COM13,     0xE6}, /* Hardware ABLC ON + gain trigger (Bit[7:5]=111, Bit[2]=1, Bit[1]=1 default; TGT_* default 0x80) */
    {AWB_Ctrl0, 0x30}, /* Disable AWB gain & calc (Bit[7:6]=00), preserve Bit[5:4]=11 default */
    {COM8,      0x00}, /* Disable all on-chip auto loops (AEC/AGC/AWB/banding/fast-AE) */
    {COM9,      0x4A}, /* Reset default (32x ceiling, Bit[3]=1 reserved, Bit[1]=1 drop corrupt HREF) */

    /* Active 644x480 VGA RAW window (matches factory RAW capture window) */
    {HSTART,    0x23},
    {VSTRT,     0x07},
    {HSIZE,     0xA1}, /* 644 px */
    {VSIZE,     0xF0}, /* 480 lines */
    {HREF,      0x00},
    {HOutSize,  0xA1}, /* 644 px */
    {VOutSize,  0xF0}, /* 480 lines */

    /* DSP control: FIFO + 10-bit Gamma + BPC/WPC only */
    {FixGain,   0x00},
    {DSP_Ctrl1, 0x87}, /* FIFO + 10-bit Gamma (GAM1..GAM15) + BPC/WPC; demosaic/matrix/SDE/UV off */
    {DSP_Ctrl2, 0x00},
    {DSP_Ctrl3, 0x10}, /* Preserve Bit[4]=1 reset default (color bar & power-down bits off) */
    {DSP_Ctrl4, 0x02}, /* RAW8 post-Gamma companded output */

    /* 10-bit -> 8-bit Gamma LUT (matches c3m1_dng.c LinearizationTable) */
    {GAM1,      0x0c},
    {GAM2,      0x16},
    {GAM3,      0x2a},
    {GAM4,      0x4e},
    {GAM5,      0x61},
    {GAM6,      0x6f},
    {GAM7,      0x7b},
    {GAM8,      0x86},
    {GAM9,      0x8e},
    {GAM10,     0x97},
    {GAM11,     0xa4},
    {GAM12,     0xaf},
    {GAM13,     0xc5},
    {GAM14,     0xd7},
    {GAM15,     0xe8},
    {SLOP,      0x20},

    {COM3,      0xD0}, /* VFLIP + HMIRROR: upright orientation matching C3M1 preview */
};

#endif



















