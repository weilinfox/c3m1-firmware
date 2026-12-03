/**
 * @file        c3m1_jpeg.c
 * @brief       Pure-integer Baseline JPEG encoder (640x480 YCbCr 4:2:2, Q=96 Super Fine)
 *              for STM32F103ZET6 (zero float, zero heap, shared Bayer ring buffer).
 */

#pragma GCC optimize("O2")

#include <string.h>
#include "c3m1_jpeg.h"
#include "c3m1_clock.h"
#include "c3m1_lut.h"
#include "c3m1_srgb4065.h"

#define JPEG_W          640U
#define JPEG_H          480U
#define RAW_STRIDE      644U
#define MCU_COLS        (JPEG_W / 16U)  /* 40 */
#define MCU_ROWS        (JPEG_H / 8U)   /* 60 (YCbCr 4:2:2 16x8 MCU) */
#define BAYER_RING_ROWS      50U        /* 32,200 B shared scratch (reused by JPEG, DNG thumb, 1X VF, Playback) */
#define BAYER_RING_SUPER_MOD 34U        /* 16x16 super-tile ring for |distort|<=45 (max span 34); rows 34..49 (10,304 B) hold 40 bottom MCUs */

/* 50-row shared Bayer ring buffer (32,200 B .bss; reused by JPEG, DNG thumb, 1X viewfinder, Playback) */
static uint8_t s_bayer_strip[BAYER_RING_ROWS][RAW_STRIDE] __attribute__((aligned(8)));
/* 1-row USM top-border buffer (640 B .bss; shared by Color & Grayscale JPEG to keep peak stack < 5.6 KB) */
static int8_t  s_usm_bot_y[JPEG_W] __attribute__((aligned(4)));
/* Per-frame white-balanced 12-bit LUTs (2,048 B .bss; GRBG order {G0, R, B, G1}) for fringe-free warp demosaic */
static uint16_t s_wb_lut[4][256] __attribute__((aligned(4)));

_Static_assert((C3M1_VF_LUT3D_OFFSET + C3M1_VF_LUT3D_BYTES) <= sizeof(s_bayer_strip),
               "16x32x16 viewfinder 3D LUT must fit in idle tail of s_bayer_strip");
_Static_assert((C3M1_VF_LUT3D_OFFSET & 3UL) == 0UL,
               "16x32x16 viewfinder 3D LUT offset must be 4-byte aligned");

uint8_t *c3m1_jpeg_get_scratch_buf(uint32_t *size_out)
{
    c3m1_lut_vf3d_invalidate();
    if (size_out != NULL) *size_out = (uint32_t)sizeof(s_bayer_strip);
    return &s_bayer_strip[0][0];
}

uint8_t *c3m1_jpeg_get_vf_scratch_buf(uint32_t *size_out)
{
    if (size_out != NULL) *size_out = (uint32_t)sizeof(s_bayer_strip);
    return &s_bayer_strip[0][0];
}

/* Zig-zag index -> natural 8x8 index map (eliminates intermediate zz[64] scatter buffer) */
static const uint8_t s_unzigzag[64] = {
     0U,  1U,  8U, 16U,  9U,  2U,  3U, 10U,
    17U, 24U, 32U, 25U, 18U, 11U,  4U,  5U,
    12U, 19U, 26U, 33U, 40U, 48U, 41U, 34U,
    27U, 20U, 13U,  6U,  7U, 14U, 21U, 28U,
    35U, 42U, 49U, 56U, 57U, 50U, 43U, 36U,
    29U, 22U, 15U, 23U, 30U, 37U, 44U, 51U,
    58U, 59U, 52U, 45U, 38U, 31U, 39U, 46U,
    53U, 60U, 61U, 54U, 47U, 55U, 62U, 63U,
};

/* Standard ISO/IEC 10918-1 Annex K quantization tables scaled to Quality = 96 Super Fine (zig-zag order) */
static const uint8_t s_qtable_y_zz[64] = {
     1U,  1U,  1U,  1U,  1U,  1U,  1U,  1U,
     1U,  1U,  1U,  1U,  1U,  2U,  2U,  3U,
     2U,  2U,  2U,  2U,  2U,  4U,  3U,  3U,
     2U,  3U,  5U,  4U,  5U,  5U,  5U,  4U,
     4U,  4U,  5U,  6U,  7U,  6U,  5U,  5U,
     7U,  6U,  4U,  4U,  6U,  9U,  6U,  7U,
     8U,  8U,  8U,  8U,  8U,  5U,  6U,  9U,
    10U,  9U,  8U, 10U,  7U,  8U,  8U,  8U,
};

static const uint8_t s_qtable_c_zz[64] = {
     1U,  1U,  1U,  2U,  2U,  2U,  4U,  2U,
     2U,  4U,  8U,  5U,  4U,  5U,  8U,  8U,
     8U,  8U,  8U,  8U,  8U,  8U,  8U,  8U,
     8U,  8U,  8U,  8U,  8U,  8U,  8U,  8U,
     8U,  8U,  8U,  8U,  8U,  8U,  8U,  8U,
     8U,  8U,  8U,  8U,  8U,  8U,  8U,  8U,
     8U,  8U,  8U,  8U,  8U,  8U,  8U,  8U,
     8U,  8U,  8U,  8U,  8U,  8U,  8U,  8U,
};

/*
 * Zig-zag-order Q15 reciprocal & half-step LUTs in Flash (.rodata) for fused quantization + RLE:
 *   q8 = q * 8, half = q * 4, recip = ceil(32768 / q) (fits uint16_t even at q == 1 -> 32768)
 *   Proven exact: mag < half <=> qv == 0; else (((mag + half) >> 3) * recip) >> 15 == (mag + half) / q8 >= 1.
 */
static const uint16_t s_qrecip_y_zz[64] = {
    32768U, 32768U, 32768U, 32768U, 32768U, 32768U, 32768U, 32768U,
    32768U, 32768U, 32768U, 32768U, 32768U, 16384U, 16384U, 10923U,
    16384U, 16384U, 16384U, 16384U, 16384U,  8192U, 10923U, 10923U,
    16384U, 10923U,  6554U,  8192U,  6554U,  6554U,  6554U,  8192U,
     8192U,  8192U,  6554U,  5462U,  4682U,  5462U,  6554U,  6554U,
     4682U,  5462U,  8192U,  8192U,  5462U,  3641U,  5462U,  4682U,
     4096U,  4096U,  4096U,  4096U,  4096U,  6554U,  5462U,  3641U,
     3277U,  3641U,  4096U,  3277U,  4682U,  4096U,  4096U,  4096U,
};

static const uint8_t s_qhalf_y_zz[64] = {
     4U,  4U,  4U,  4U,  4U,  4U,  4U,  4U,
     4U,  4U,  4U,  4U,  4U,  8U,  8U, 12U,
     8U,  8U,  8U,  8U,  8U, 16U, 12U, 12U,
     8U, 12U, 20U, 16U, 20U, 20U, 20U, 16U,
    16U, 16U, 20U, 24U, 28U, 24U, 20U, 20U,
    28U, 24U, 16U, 16U, 24U, 36U, 24U, 28U,
    32U, 32U, 32U, 32U, 32U, 20U, 24U, 36U,
    40U, 36U, 32U, 40U, 28U, 32U, 32U, 32U,
};

static const uint16_t s_qrecip_c_zz[64] = {
    32768U, 32768U, 32768U, 16384U, 16384U, 16384U,  8192U, 16384U,
    16384U,  8192U,  4096U,  6554U,  8192U,  6554U,  4096U,  4096U,
     4096U,  4096U,  4096U,  4096U,  4096U,  4096U,  4096U,  4096U,
     4096U,  4096U,  4096U,  4096U,  4096U,  4096U,  4096U,  4096U,
     4096U,  4096U,  4096U,  4096U,  4096U,  4096U,  4096U,  4096U,
     4096U,  4096U,  4096U,  4096U,  4096U,  4096U,  4096U,  4096U,
     4096U,  4096U,  4096U,  4096U,  4096U,  4096U,  4096U,  4096U,
     4096U,  4096U,  4096U,  4096U,  4096U,  4096U,  4096U,  4096U,
};

static const uint8_t s_qhalf_c_zz[64] = {
     4U,  4U,  4U,  8U,  8U,  8U, 16U,  8U,
     8U, 16U, 32U, 20U, 16U, 20U, 32U, 32U,
    32U, 32U, 32U, 32U, 32U, 32U, 32U, 32U,
    32U, 32U, 32U, 32U, 32U, 32U, 32U, 32U,
    32U, 32U, 32U, 32U, 32U, 32U, 32U, 32U,
    32U, 32U, 32U, 32U, 32U, 32U, 32U, 32U,
    32U, 32U, 32U, 32U, 32U, 32U, 32U, 32U,
    32U, 32U, 32U, 32U, 32U, 32U, 32U, 32U,
};

/* Standard Annex K Huffman table specifications (bits[1..16] + symbol values) */
static const uint8_t s_dc_lum_bits[16] = { 0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0 };
static const uint8_t s_dc_lum_vals[12] = { 0,1,2,3,4,5,6,7,8,9,10,11 };

static const uint8_t s_dc_chr_bits[16] = { 0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0 };
static const uint8_t s_dc_chr_vals[12] = { 0,1,2,3,4,5,6,7,8,9,10,11 };

static const uint8_t s_ac_lum_bits[16] = { 0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,125 };
static const uint8_t s_ac_lum_vals[162] = {
    0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,
    0x22,0x71,0x14,0x32,0x81,0x91,0xA1,0x08,0x23,0x42,0xB1,0xC1,0x15,0x52,0xD1,0xF0,
    0x24,0x33,0x62,0x72,0x82,0x09,0x0A,0x16,0x17,0x18,0x19,0x1A,0x25,0x26,0x27,0x28,
    0x29,0x2A,0x34,0x35,0x36,0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,0x49,
    0x4A,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,0x69,
    0x6A,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
    0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,
    0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xC2,0xC3,0xC4,0xC5,
    0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,0xE1,0xE2,
    0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xF1,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,
    0xF9,0xFA,
};

static const uint8_t s_ac_chr_bits[16] = { 0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,119 };
static const uint8_t s_ac_chr_vals[162] = {
    0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,
    0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,0xA1,0xB1,0xC1,0x09,0x23,0x33,0x52,0xF0,
    0x15,0x62,0x72,0xD1,0x0A,0x16,0x24,0x34,0xE1,0x25,0xF1,0x17,0x18,0x19,0x1A,0x26,
    0x27,0x28,0x29,0x2A,0x35,0x36,0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,
    0x49,0x4A,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,
    0x69,0x6A,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x82,0x83,0x84,0x85,0x86,0x87,
    0x88,0x89,0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,
    0xA6,0xA7,0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xC2,0xC3,
    0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,
    0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,
    0xF9,0xFA,
};

typedef struct
{
    uint16_t code[12];
    uint8_t  len[12];
} huff_dc_lut_t;

typedef struct
{
    uint16_t code[256];
    uint8_t  len[256];
} huff_ac_lut_t;

/* Precomputed Annex K Huffman LUTs in Flash (.rodata): saves 3,072 B stack and 0 B RAM */
static const huff_dc_lut_t s_huff_dc_lum = {
    .code = {
        0x0000U, 0x0002U, 0x0003U, 0x0004U, 0x0005U, 0x0006U, 0x000EU, 0x001EU, 0x003EU, 0x007EU, 0x00FEU, 0x01FEU,
    },
    .len = {
         2U,  3U,  3U,  3U,  3U,  3U,  4U,  5U,  6U,  7U,  8U,  9U,
    },
};

static const huff_dc_lut_t s_huff_dc_chr = {
    .code = {
        0x0000U, 0x0001U, 0x0002U, 0x0006U, 0x000EU, 0x001EU, 0x003EU, 0x007EU, 0x00FEU, 0x01FEU, 0x03FEU, 0x07FEU,
    },
    .len = {
         2U,  2U,  2U,  3U,  4U,  5U,  6U,  7U,  8U,  9U, 10U, 11U,
    },
};

static const huff_ac_lut_t s_huff_ac_lum = {
    .code = {
        0x000AU, 0x0000U, 0x0001U, 0x0004U, 0x000BU, 0x001AU, 0x0078U, 0x00F8U,
        0x03F6U, 0xFF82U, 0xFF83U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x000CU, 0x001BU, 0x0079U, 0x01F6U, 0x07F6U, 0xFF84U, 0xFF85U,
        0xFF86U, 0xFF87U, 0xFF88U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x001CU, 0x00F9U, 0x03F7U, 0x0FF4U, 0xFF89U, 0xFF8AU, 0xFF8BU,
        0xFF8CU, 0xFF8DU, 0xFF8EU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x003AU, 0x01F7U, 0x0FF5U, 0xFF8FU, 0xFF90U, 0xFF91U, 0xFF92U,
        0xFF93U, 0xFF94U, 0xFF95U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x003BU, 0x03F8U, 0xFF96U, 0xFF97U, 0xFF98U, 0xFF99U, 0xFF9AU,
        0xFF9BU, 0xFF9CU, 0xFF9DU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x007AU, 0x07F7U, 0xFF9EU, 0xFF9FU, 0xFFA0U, 0xFFA1U, 0xFFA2U,
        0xFFA3U, 0xFFA4U, 0xFFA5U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x007BU, 0x0FF6U, 0xFFA6U, 0xFFA7U, 0xFFA8U, 0xFFA9U, 0xFFAAU,
        0xFFABU, 0xFFACU, 0xFFADU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x00FAU, 0x0FF7U, 0xFFAEU, 0xFFAFU, 0xFFB0U, 0xFFB1U, 0xFFB2U,
        0xFFB3U, 0xFFB4U, 0xFFB5U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x01F8U, 0x7FC0U, 0xFFB6U, 0xFFB7U, 0xFFB8U, 0xFFB9U, 0xFFBAU,
        0xFFBBU, 0xFFBCU, 0xFFBDU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x01F9U, 0xFFBEU, 0xFFBFU, 0xFFC0U, 0xFFC1U, 0xFFC2U, 0xFFC3U,
        0xFFC4U, 0xFFC5U, 0xFFC6U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x01FAU, 0xFFC7U, 0xFFC8U, 0xFFC9U, 0xFFCAU, 0xFFCBU, 0xFFCCU,
        0xFFCDU, 0xFFCEU, 0xFFCFU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x03F9U, 0xFFD0U, 0xFFD1U, 0xFFD2U, 0xFFD3U, 0xFFD4U, 0xFFD5U,
        0xFFD6U, 0xFFD7U, 0xFFD8U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x03FAU, 0xFFD9U, 0xFFDAU, 0xFFDBU, 0xFFDCU, 0xFFDDU, 0xFFDEU,
        0xFFDFU, 0xFFE0U, 0xFFE1U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x07F8U, 0xFFE2U, 0xFFE3U, 0xFFE4U, 0xFFE5U, 0xFFE6U, 0xFFE7U,
        0xFFE8U, 0xFFE9U, 0xFFEAU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0xFFEBU, 0xFFECU, 0xFFEDU, 0xFFEEU, 0xFFEFU, 0xFFF0U, 0xFFF1U,
        0xFFF2U, 0xFFF3U, 0xFFF4U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x07F9U, 0xFFF5U, 0xFFF6U, 0xFFF7U, 0xFFF8U, 0xFFF9U, 0xFFFAU, 0xFFFBU,
        0xFFFCU, 0xFFFDU, 0xFFFEU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
    },
    .len = {
         4U,  2U,  2U,  3U,  4U,  5U,  7U,  8U, 10U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  4U,  5U,  7U,  9U, 11U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  5U,  8U, 10U, 12U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  6U,  9U, 12U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  6U, 10U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  7U, 11U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  7U, 12U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  8U, 12U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  9U, 15U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  9U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  9U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U, 10U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U, 10U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U, 11U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
        11U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
    },
};

static const huff_ac_lut_t s_huff_ac_chr = {
    .code = {
        0x0000U, 0x0001U, 0x0004U, 0x000AU, 0x0018U, 0x0019U, 0x0038U, 0x0078U,
        0x01F4U, 0x03F6U, 0x0FF4U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x000BU, 0x0039U, 0x00F6U, 0x01F5U, 0x07F6U, 0x0FF5U, 0xFF88U,
        0xFF89U, 0xFF8AU, 0xFF8BU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x001AU, 0x00F7U, 0x03F7U, 0x0FF6U, 0x7FC2U, 0xFF8CU, 0xFF8DU,
        0xFF8EU, 0xFF8FU, 0xFF90U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x001BU, 0x00F8U, 0x03F8U, 0x0FF7U, 0xFF91U, 0xFF92U, 0xFF93U,
        0xFF94U, 0xFF95U, 0xFF96U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x003AU, 0x01F6U, 0xFF97U, 0xFF98U, 0xFF99U, 0xFF9AU, 0xFF9BU,
        0xFF9CU, 0xFF9DU, 0xFF9EU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x003BU, 0x03F9U, 0xFF9FU, 0xFFA0U, 0xFFA1U, 0xFFA2U, 0xFFA3U,
        0xFFA4U, 0xFFA5U, 0xFFA6U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x0079U, 0x07F7U, 0xFFA7U, 0xFFA8U, 0xFFA9U, 0xFFAAU, 0xFFABU,
        0xFFACU, 0xFFADU, 0xFFAEU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x007AU, 0x07F8U, 0xFFAFU, 0xFFB0U, 0xFFB1U, 0xFFB2U, 0xFFB3U,
        0xFFB4U, 0xFFB5U, 0xFFB6U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x00F9U, 0xFFB7U, 0xFFB8U, 0xFFB9U, 0xFFBAU, 0xFFBBU, 0xFFBCU,
        0xFFBDU, 0xFFBEU, 0xFFBFU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x01F7U, 0xFFC0U, 0xFFC1U, 0xFFC2U, 0xFFC3U, 0xFFC4U, 0xFFC5U,
        0xFFC6U, 0xFFC7U, 0xFFC8U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x01F8U, 0xFFC9U, 0xFFCAU, 0xFFCBU, 0xFFCCU, 0xFFCDU, 0xFFCEU,
        0xFFCFU, 0xFFD0U, 0xFFD1U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x01F9U, 0xFFD2U, 0xFFD3U, 0xFFD4U, 0xFFD5U, 0xFFD6U, 0xFFD7U,
        0xFFD8U, 0xFFD9U, 0xFFDAU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x01FAU, 0xFFDBU, 0xFFDCU, 0xFFDDU, 0xFFDEU, 0xFFDFU, 0xFFE0U,
        0xFFE1U, 0xFFE2U, 0xFFE3U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x07F9U, 0xFFE4U, 0xFFE5U, 0xFFE6U, 0xFFE7U, 0xFFE8U, 0xFFE9U,
        0xFFEAU, 0xFFEBU, 0xFFECU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x3FE0U, 0xFFEDU, 0xFFEEU, 0xFFEFU, 0xFFF0U, 0xFFF1U, 0xFFF2U,
        0xFFF3U, 0xFFF4U, 0xFFF5U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x03FAU, 0x7FC3U, 0xFFF6U, 0xFFF7U, 0xFFF8U, 0xFFF9U, 0xFFFAU, 0xFFFBU,
        0xFFFCU, 0xFFFDU, 0xFFFEU, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
    },
    .len = {
         2U,  2U,  3U,  4U,  5U,  5U,  6U,  7U,  9U, 10U, 12U,  0U,  0U,  0U,  0U,  0U,
         0U,  4U,  6U,  8U,  9U, 11U, 12U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  5U,  8U, 10U, 12U, 15U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  5U,  8U, 10U, 12U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  6U,  9U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  6U, 10U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  7U, 11U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  7U, 11U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  8U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  9U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  9U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  9U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U,  9U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U, 11U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
         0U, 14U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
        10U, 15U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U, 16U,  0U,  0U,  0U,  0U,  0U,
    },
};

/* Zero-division row % 50 lookup in Flash (.rodata) for |distort| > 45 and B&W */
#define MOD50_BLOCK \
     0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U,10U,11U,12U,13U,14U,15U,16U,17U,18U,19U,20U,21U,22U,23U,24U, \
    25U,26U,27U,28U,29U,30U,31U,32U,33U,34U,35U,36U,37U,38U,39U,40U,41U,42U,43U,44U,45U,46U,47U,48U,49U
static const uint8_t s_mod50[JPEG_H] = {
    MOD50_BLOCK, MOD50_BLOCK, MOD50_BLOCK, MOD50_BLOCK, MOD50_BLOCK,
    MOD50_BLOCK, MOD50_BLOCK, MOD50_BLOCK, MOD50_BLOCK,
     0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U,10U,11U,12U,13U,14U,15U,16U,17U,18U,19U,20U,21U,22U,23U,24U,
    25U,26U,27U,28U,29U,
};
#undef MOD50_BLOCK

/* Zero-division row % 34 lookup in Flash (.rodata) for |distort| <= 45 16x16 super-tile */
#define MOD34_BLOCK \
     0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U, 9U,10U,11U,12U,13U,14U,15U,16U, \
    17U,18U,19U,20U,21U,22U,23U,24U,25U,26U,27U,28U,29U,30U,31U,32U,33U
static const uint8_t s_mod34[JPEG_H] = {
    MOD34_BLOCK, MOD34_BLOCK, MOD34_BLOCK, MOD34_BLOCK, MOD34_BLOCK, MOD34_BLOCK, MOD34_BLOCK,
    MOD34_BLOCK, MOD34_BLOCK, MOD34_BLOCK, MOD34_BLOCK, MOD34_BLOCK, MOD34_BLOCK, MOD34_BLOCK,
     0U, 1U, 2U, 3U,
};
#undef MOD34_BLOCK

/* Static row pointer table into s_bayer_strip[0..49] in Flash (.rodata) */
static const uint8_t *const s_ring_rows[BAYER_RING_ROWS] = {
    s_bayer_strip[ 0], s_bayer_strip[ 1], s_bayer_strip[ 2], s_bayer_strip[ 3], s_bayer_strip[ 4],
    s_bayer_strip[ 5], s_bayer_strip[ 6], s_bayer_strip[ 7], s_bayer_strip[ 8], s_bayer_strip[ 9],
    s_bayer_strip[10], s_bayer_strip[11], s_bayer_strip[12], s_bayer_strip[13], s_bayer_strip[14],
    s_bayer_strip[15], s_bayer_strip[16], s_bayer_strip[17], s_bayer_strip[18], s_bayer_strip[19],
    s_bayer_strip[20], s_bayer_strip[21], s_bayer_strip[22], s_bayer_strip[23], s_bayer_strip[24],
    s_bayer_strip[25], s_bayer_strip[26], s_bayer_strip[27], s_bayer_strip[28], s_bayer_strip[29],
    s_bayer_strip[30], s_bayer_strip[31], s_bayer_strip[32], s_bayer_strip[33], s_bayer_strip[34],
    s_bayer_strip[35], s_bayer_strip[36], s_bayer_strip[37], s_bayer_strip[38], s_bayer_strip[39],
    s_bayer_strip[40], s_bayer_strip[41], s_bayer_strip[42], s_bayer_strip[43], s_bayer_strip[44],
    s_bayer_strip[45], s_bayer_strip[46], s_bayer_strip[47], s_bayer_strip[48], s_bayer_strip[49],
};

typedef struct
{
    const c3m1_jpeg_ctx_t *ctx;
    uint32_t out_pos;
    uint32_t total_bytes;
    uint32_t bitbuf;
    uint8_t  bitcnt;
    uint8_t  io_err;
} jstream_t;

static void js_flush(jstream_t *js)
{
    if (js->out_pos > 0U && !js->io_err)
    {
        if (js->ctx->write_fn(js->ctx->user, js->ctx->out_buf, js->out_pos))
        {
            js->total_bytes += js->out_pos;
        }
        else
        {
            js->io_err = 1U;
        }
        js->out_pos = 0U;
    }
}

static inline __attribute__((always_inline)) void js_put_byte(jstream_t *js, uint8_t b)
{
    if (__builtin_expect(js->io_err, 0))
    {
        return;
    }
    js->ctx->out_buf[js->out_pos++] = b;
    if (__builtin_expect(js->out_pos >= js->ctx->out_buf_size, 0))
    {
        js_flush(js);
    }
}

static void js_put_bytes(jstream_t *js, const uint8_t *data, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++)
    {
        js_put_byte(js, data[i]);
    }
}

static inline __attribute__((always_inline)) void js_put_bits(jstream_t *js, uint32_t bits, uint8_t nbits)
{
    js->bitbuf = (js->bitbuf << nbits) | (bits & ((1UL << nbits) - 1UL));
    js->bitcnt = (uint8_t)(js->bitcnt + nbits);
    while (js->bitcnt >= 8U)
    {
        js->bitcnt -= 8U;
        uint8_t b = (uint8_t)(js->bitbuf >> js->bitcnt);
        js_put_byte(js, b);
        if (__builtin_expect(b == 0xFFU, 0))
        {
            js_put_byte(js, 0x00U); /* Mandatory JPEG entropy byte-stuffing */
        }
    }
}

static void js_flush_bits(jstream_t *js)
{
    if (js->bitcnt > 0U)
    {
        uint8_t pad = (uint8_t)(8U - js->bitcnt);
        js_put_bits(js, (1UL << pad) - 1UL, pad);
    }
}

static void write_dqt(jstream_t *js, uint8_t id, const uint8_t qzz[64])
{
    uint8_t hdr[5] = { 0xFFU, 0xDBU, 0x00U, 67U, id };
    js_put_bytes(js, hdr, 5U);
    js_put_bytes(js, qzz, 64U);
}

static void write_dht(jstream_t *js, uint8_t tc_th, const uint8_t bits[16],
                      const uint8_t *vals, uint16_t nvals)
{
    uint16_t len = (uint16_t)(19U + nvals);
    uint8_t hdr[5] = { 0xFFU, 0xC4U, (uint8_t)(len >> 8), (uint8_t)(len & 0xFFU), tc_th };
    js_put_bytes(js, hdr, 5U);
    js_put_bytes(js, bits, 16U);
    js_put_bytes(js, vals, nvals);
}

static void exif_wr16(uint8_t *b, uint32_t off, uint16_t v)
{
    b[off]      = (uint8_t)(v & 0xFFU);
    b[off + 1U] = (uint8_t)(v >> 8);
}

static void exif_wr32(uint8_t *b, uint32_t off, uint32_t v)
{
    b[off]      = (uint8_t)(v & 0xFFU);
    b[off + 1U] = (uint8_t)((v >> 8) & 0xFFU);
    b[off + 2U] = (uint8_t)((v >> 16) & 0xFFU);
    b[off + 3U] = (uint8_t)(v >> 24);
}

static void exif_wr_ent(uint8_t *b, uint32_t *pos, uint16_t tag, uint16_t type, uint32_t cnt, uint32_t val)
{
    uint32_t p = *pos;
    exif_wr16(b, p,      tag);
    exif_wr16(b, p + 2U, type);
    exif_wr32(b, p + 4U, cnt);
    exif_wr32(b, p + 8U, val);
    *pos = p + 12U;
}

static void write_exif_app1(jstream_t *js)
{
    char dt[20];
    c3m1_clock_format_exif(dt);

    const c3m1_jpeg_ctx_t *c = js->ctx;
    uint32_t exp_num = (c->exp_num > 0UL && c->exp_den > 0UL) ? c->exp_num : 1UL;
    uint32_t exp_den = (c->exp_num > 0UL && c->exp_den > 0UL) ? c->exp_den : 100UL;
    uint16_t iso     = (c->iso > 0U) ? c->iso : 100U;
    int32_t  ev_num  = (c->ev_den > 0) ? c->ev_num : 0;
    int32_t  ev_den  = (c->ev_den > 0) ? c->ev_den : 3;

    uint8_t  has_prog  = (c->exp_program >= 1U && c->exp_program <= 4U) ? 1U : 0U;
    uint8_t  has_focal = (c->focal_x10 > 0U) ? 1U : 0U;
    uint8_t  has_eq35  = (c->focal_eq35 > 0U) ? 1U : 0U;
    uint32_t lm_len    = 0UL;
    if (c->lens_model != NULL && c->lens_model[0] != '\0')
    {
        size_t slen = strlen(c->lens_model);
        if (slen > 31U) slen = 31U;
        lm_len = (uint32_t)(slen + 1U);
    }
    uint8_t  has_lm    = (lm_len > 0UL) ? 1U : 0U;
    uint16_t exif_cnt  = (uint16_t)(6U + (has_prog ? 1U : 0U) + (has_focal ? 1U : 0U) + (has_eq35 ? 1U : 0U) + (has_lm ? 1U : 0U));
    uint32_t pay_base  = 62UL + 2UL + (uint32_t)exif_cnt * 12UL + 4UL;
    uint32_t pay_pos   = pay_base;

    uint32_t off_make  = pay_pos; pay_pos += 6UL;  /* "CAYE\0" + pad */
    uint32_t off_model = pay_pos; pay_pos += 6UL;  /* "C3M1\0" + pad */
    uint32_t off_dt    = pay_pos; pay_pos += 20UL; /* "YYYY:MM:DD HH:MM:SS\0" */
    uint32_t off_exp   = pay_pos; pay_pos += 8UL;  /* ExposureTime */
    uint32_t off_fnum  = pay_pos; pay_pos += 8UL;  /* FNumber (0/1 when F0) */
    uint32_t off_ev    = pay_pos; pay_pos += 8UL;  /* ExposureBiasValue */
    uint32_t off_focal = 0UL;
    if (has_focal) { off_focal = pay_pos; pay_pos += 8UL; }
    uint32_t off_lm    = 0UL;
    if (lm_len > 4UL) { off_lm = pay_pos; pay_pos += (lm_len + 1UL) & ~1UL; }

    uint32_t app1_len  = 10UL + pay_pos; /* Max 294 B with exp_prog + focal + 32 B LensModel */

    /* EXIF 2.32 APP1: Make, Model, DateTime, ExifIFD (ExposureTime, FNumber[, ExposureProgram], ISO, DateTime*, EV[, Focal][, LensModel]) */
    uint8_t app1[304];
    memset(app1, 0, app1_len);
    app1[0] = 0xFFU; app1[1] = 0xE1U;
    app1[2] = (uint8_t)((app1_len - 2UL) >> 8);
    app1[3] = (uint8_t)((app1_len - 2UL) & 0xFFU);
    memcpy(&app1[4], "Exif\0\0", 6U);

    uint8_t *tb = &app1[10];
    tb[0] = 'I'; tb[1] = 'I';
    exif_wr16(tb, 2U, 42U);
    exif_wr32(tb, 4U, 8U); /* IFD0 @ TIFF offset 8 */

    /* IFD0 (4 entries -> 54 B @ 8..61) */
    uint32_t p = 8U;
    exif_wr16(tb, p, 4U); p += 2U;
    exif_wr_ent(tb, &p, 0x010FU, 2U, 5U,  off_make);  /* Make */
    exif_wr_ent(tb, &p, 0x0110U, 2U, 5U,  off_model); /* Model */
    exif_wr_ent(tb, &p, 0x0132U, 2U, 20U, off_dt);    /* DateTime */
    exif_wr_ent(tb, &p, 0x8769U, 4U, 1U,  62U);       /* ExifIFD */
    exif_wr32(tb, p, 0U);

    /* ExifIFD (6..10 entries @ 62.., strictly ascending tags) */
    p = 62U;
    exif_wr16(tb, p, exif_cnt); p += 2U;
    exif_wr_ent(tb, &p, 0x829AU, 5U,  1U,  off_exp);  /* ExposureTime */
    exif_wr_ent(tb, &p, 0x829DU, 5U,  1U,  off_fnum); /* FNumber */
    if (has_prog)
    {
        exif_wr_ent(tb, &p, 0x8822U, 3U, 1U, c->exp_program); /* ExposureProgram (1=M,2=P,3=A,4=S) */
    }
    exif_wr_ent(tb, &p, 0x8827U, 3U,  1U,  iso);      /* ISOSpeedRatings */
    exif_wr_ent(tb, &p, 0x9003U, 2U,  20U, off_dt);   /* DateTimeOriginal */
    exif_wr_ent(tb, &p, 0x9004U, 2U,  20U, off_dt);   /* DateTimeDigitized */
    exif_wr_ent(tb, &p, 0x9204U, 10U, 1U,  off_ev);   /* ExposureBiasValue */
    if (has_focal)
    {
        exif_wr_ent(tb, &p, 0x920AU, 5U, 1U, off_focal);     /* FocalLength */
    }
    if (has_eq35)
    {
        exif_wr_ent(tb, &p, 0xA405U, 3U, 1U, c->focal_eq35); /* FocalLengthIn35mmFilm */
    }
    if (has_lm)
    {
        uint32_t lm_val = off_lm;
        if (lm_len <= 4UL)
        {
            lm_val = 0UL;
            for (uint32_t i = 0UL; i < lm_len; i++)
            {
                uint8_t ch = (i + 1UL < lm_len) ? (uint8_t)c->lens_model[i] : 0U;
                lm_val |= ((uint32_t)ch << (i * 8UL));
            }
        }
        exif_wr_ent(tb, &p, 0xA434U, 2U, lm_len, lm_val);    /* LensModel */
    }
    exif_wr32(tb, p, 0U);

    /* Payloads */
    memcpy(&tb[off_make],  "CAYE", 5U);
    memcpy(&tb[off_model], "C3M1", 5U);
    memcpy(&tb[off_dt],    dt, 20U);
    if (lm_len > 4UL)
    {
        memcpy(&tb[off_lm], c->lens_model, lm_len - 1UL);
        tb[off_lm + lm_len - 1UL] = '\0';
    }
    exif_wr32(tb, off_exp + 0UL, exp_num);
    exif_wr32(tb, off_exp + 4UL, exp_den);
    if (c->fnum_x10 == 0U)
    {
        exif_wr32(tb, off_fnum + 0UL, 0UL);
        exif_wr32(tb, off_fnum + 4UL, 1UL);
    }
    else
    {
        exif_wr32(tb, off_fnum + 0UL, (uint32_t)c->fnum_x10);
        exif_wr32(tb, off_fnum + 4UL, 10UL);
    }
    exif_wr32(tb, off_ev + 0UL, (uint32_t)ev_num);
    exif_wr32(tb, off_ev + 4UL, (uint32_t)ev_den);
    if (has_focal)
    {
        if ((c->focal_x10 % 10U) == 0U)
        {
            exif_wr32(tb, off_focal + 0UL, (uint32_t)(c->focal_x10 / 10U));
            exif_wr32(tb, off_focal + 4UL, 1UL);
        }
        else
        {
            exif_wr32(tb, off_focal + 0UL, (uint32_t)c->focal_x10);
            exif_wr32(tb, off_focal + 4UL, 10UL);
        }
    }

    js_put_bytes(js, app1, app1_len);
}

static void write_jpeg_headers(jstream_t *js)
{
    /* SOI + APP0 (JFIF 1.01) + APP1 (EXIF DateTime) */
    static const uint8_t soi_jfif[20] = {
        0xFF, 0xD8,
        0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00,
        0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
    };
    js_put_bytes(js, soi_jfif, sizeof(soi_jfif));
    write_exif_app1(js);

    /* Quantization tables (0=Y, 1=Cb/Cr) */
    write_dqt(js, 0U, s_qtable_y_zz);
    write_dqt(js, 1U, s_qtable_c_zz);

    /* SOF0: 640x480 Baseline DCT, YCbCr 4:2:2 (16x8 MCU, Super Fine chroma) */
    static const uint8_t sof0[19] = {
        0xFF, 0xC0, 0x00, 0x11, 0x08,
        (uint8_t)(JPEG_H >> 8), (uint8_t)(JPEG_H & 0xFFU),
        (uint8_t)(JPEG_W >> 8), (uint8_t)(JPEG_W & 0xFFU),
        0x03,
        0x01, 0x21, 0x00, /* Y:  2x1 (4:2:2), QT 0 */
        0x02, 0x11, 0x01, /* Cb: 1x1, QT 1 */
        0x03, 0x11, 0x01, /* Cr: 1x1, QT 1 */
    };
    js_put_bytes(js, sof0, sizeof(sof0));

    /* Standard Annex K Huffman tables */
    write_dht(js, 0x00U, s_dc_lum_bits, s_dc_lum_vals, sizeof(s_dc_lum_vals));
    write_dht(js, 0x10U, s_ac_lum_bits, s_ac_lum_vals, sizeof(s_ac_lum_vals));
    write_dht(js, 0x01U, s_dc_chr_bits, s_dc_chr_vals, sizeof(s_dc_chr_vals));
    write_dht(js, 0x11U, s_ac_chr_bits, s_ac_chr_vals, sizeof(s_ac_chr_vals));

    /* SOS: Start of Scan */
    static const uint8_t sos[14] = {
        0xFF, 0xDA, 0x00, 0x0C, 0x03,
        0x01, 0x00, /* Y:  DC 0, AC 0 */
        0x02, 0x11, /* Cb: DC 1, AC 1 */
        0x03, 0x11, /* Cr: DC 1, AC 1 */
        0x00, 0x3F, 0x00,
    };
    js_put_bytes(js, sos, sizeof(sos));
}

static void write_jpeg_headers_gray(jstream_t *js)
{
    static const uint8_t soi_jfif[20] = {
        0xFF, 0xD8,
        0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00,
        0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
    };
    js_put_bytes(js, soi_jfif, sizeof(soi_jfif));
    write_exif_app1(js);

    /* Single luminance quantization table (QT 0) */
    write_dqt(js, 0U, s_qtable_y_zz);

    /* SOF0: 640x480 Baseline DCT, single-component Grayscale (Nf=1, 1x1 8x8 MCU) */
    static const uint8_t sof0_gray[13] = {
        0xFF, 0xC0, 0x00, 0x0B, 0x08,
        (uint8_t)(JPEG_H >> 8), (uint8_t)(JPEG_H & 0xFFU),
        (uint8_t)(JPEG_W >> 8), (uint8_t)(JPEG_W & 0xFFU),
        0x01,
        0x01, 0x11, 0x00, /* Y: 1x1, QT 0 */
    };
    js_put_bytes(js, sof0_gray, sizeof(sof0_gray));

    /* Standard Annex K Luminance Huffman tables only */
    write_dht(js, 0x00U, s_dc_lum_bits, s_dc_lum_vals, sizeof(s_dc_lum_vals));
    write_dht(js, 0x10U, s_ac_lum_bits, s_ac_lum_vals, sizeof(s_ac_lum_vals));

    /* SOS: Start of Scan (1 component) */
    static const uint8_t sos_gray[10] = {
        0xFF, 0xDA, 0x00, 0x08, 0x01,
        0x01, 0x00, /* Y: DC 0, AC 0 */
        0x00, 0x3F, 0x00,
    };
    js_put_bytes(js, sos_gray, sizeof(sos_gray));
}

/* ---------------- IJG Loeffler Pure-Integer 8x8 FDCT (CONST_BITS=13, PASS1_BITS=2) ---------------- */
#define CONST_BITS  13
#define PASS1_BITS  2
#define DESCALE(x, n) (((x) + (1L << ((n) - 1))) >> (n))

#define FIX_0_298631336  2446L
#define FIX_0_390180644  3196L
#define FIX_0_541196100  4433L
#define FIX_0_765366865  6270L
#define FIX_0_899976223  7373L
#define FIX_1_175875602  9633L
#define FIX_1_501321110  12299L
#define FIX_1_847759065  15137L
#define FIX_1_961570560  16069L
#define FIX_2_053119869  16819L
#define FIX_2_562915447  20995L
#define FIX_3_072711026  25172L

static void __attribute__((noinline, optimize("O2"))) fdct_islow_i8(
    const int8_t *src, uint32_t stride, int32_t data[64])
{
    int32_t *dataptr = data;

    /* Pass 1: read int8_t rows directly (zero intermediate int32_t copy) */
    for (int ctr = 7; ctr >= 0; ctr--)
    {
        int32_t d0 = (int32_t)src[0], d7 = (int32_t)src[7];
        int32_t d1 = (int32_t)src[1], d6 = (int32_t)src[6];
        int32_t d2 = (int32_t)src[2], d5 = (int32_t)src[5];
        int32_t d3 = (int32_t)src[3], d4 = (int32_t)src[4];
        src += stride;

        int32_t tmp0 = d0 + d7;
        int32_t tmp7 = d0 - d7;
        int32_t tmp1 = d1 + d6;
        int32_t tmp6 = d1 - d6;
        int32_t tmp2 = d2 + d5;
        int32_t tmp5 = d2 - d5;
        int32_t tmp3 = d3 + d4;
        int32_t tmp4 = d3 - d4;

        int32_t tmp10 = tmp0 + tmp3;
        int32_t tmp13 = tmp0 - tmp3;
        int32_t tmp11 = tmp1 + tmp2;
        int32_t tmp12 = tmp1 - tmp2;

        dataptr[0] = (tmp10 + tmp11) * (1L << PASS1_BITS);
        dataptr[4] = (tmp10 - tmp11) * (1L << PASS1_BITS);

        int32_t z1 = (tmp12 + tmp13) * FIX_0_541196100;
        dataptr[2] = DESCALE(z1 + tmp13 * FIX_0_765366865, CONST_BITS - PASS1_BITS);
        dataptr[6] = DESCALE(z1 - tmp12 * FIX_1_847759065, CONST_BITS - PASS1_BITS);

        z1 = tmp4 + tmp7;
        int32_t z2 = tmp5 + tmp6;
        int32_t z3 = tmp4 + tmp6;
        int32_t z4 = tmp5 + tmp7;
        int32_t z5 = (z3 + z4) * FIX_1_175875602;

        tmp4 *= FIX_0_298631336;
        tmp5 *= FIX_2_053119869;
        tmp6 *= FIX_3_072711026;
        tmp7 *= FIX_1_501321110;
        z1   *= -FIX_0_899976223;
        z2   *= -FIX_2_562915447;
        z3   *= -FIX_1_961570560;
        z4   *= -FIX_0_390180644;

        z3 += z5;
        z4 += z5;

        dataptr[7] = DESCALE(tmp4 + z1 + z3, CONST_BITS - PASS1_BITS);
        dataptr[5] = DESCALE(tmp5 + z2 + z4, CONST_BITS - PASS1_BITS);
        dataptr[3] = DESCALE(tmp6 + z2 + z3, CONST_BITS - PASS1_BITS);
        dataptr[1] = DESCALE(tmp7 + z1 + z4, CONST_BITS - PASS1_BITS);

        dataptr += 8;
    }

    /* Pass 2: process columns */
    dataptr = data;
    for (int ctr = 7; ctr >= 0; ctr--)
    {
        int32_t tmp0 = dataptr[8 * 0] + dataptr[8 * 7];
        int32_t tmp7 = dataptr[8 * 0] - dataptr[8 * 7];
        int32_t tmp1 = dataptr[8 * 1] + dataptr[8 * 6];
        int32_t tmp6 = dataptr[8 * 1] - dataptr[8 * 6];
        int32_t tmp2 = dataptr[8 * 2] + dataptr[8 * 5];
        int32_t tmp5 = dataptr[8 * 2] - dataptr[8 * 5];
        int32_t tmp3 = dataptr[8 * 3] + dataptr[8 * 4];
        int32_t tmp4 = dataptr[8 * 3] - dataptr[8 * 4];

        int32_t tmp10 = tmp0 + tmp3;
        int32_t tmp13 = tmp0 - tmp3;
        int32_t tmp11 = tmp1 + tmp2;
        int32_t tmp12 = tmp1 - tmp2;

        dataptr[8 * 0] = DESCALE(tmp10 + tmp11, PASS1_BITS);
        dataptr[8 * 4] = DESCALE(tmp10 - tmp11, PASS1_BITS);

        int32_t z1 = (tmp12 + tmp13) * FIX_0_541196100;
        dataptr[8 * 2] = DESCALE(z1 + tmp13 * FIX_0_765366865, CONST_BITS + PASS1_BITS);
        dataptr[8 * 6] = DESCALE(z1 - tmp12 * FIX_1_847759065, CONST_BITS + PASS1_BITS);

        z1 = tmp4 + tmp7;
        int32_t z2 = tmp5 + tmp6;
        int32_t z3 = tmp4 + tmp6;
        int32_t z4 = tmp5 + tmp7;
        int32_t z5 = (z3 + z4) * FIX_1_175875602;

        tmp4 *= FIX_0_298631336;
        tmp5 *= FIX_2_053119869;
        tmp6 *= FIX_3_072711026;
        tmp7 *= FIX_1_501321110;
        z1   *= -FIX_0_899976223;
        z2   *= -FIX_2_562915447;
        z3   *= -FIX_1_961570560;
        z4   *= -FIX_0_390180644;

        z3 += z5;
        z4 += z5;

        dataptr[8 * 7] = DESCALE(tmp4 + z1 + z3, CONST_BITS + PASS1_BITS);
        dataptr[8 * 5] = DESCALE(tmp5 + z2 + z4, CONST_BITS + PASS1_BITS);
        dataptr[8 * 3] = DESCALE(tmp6 + z2 + z3, CONST_BITS + PASS1_BITS);
        dataptr[8 * 1] = DESCALE(tmp7 + z1 + z4, CONST_BITS + PASS1_BITS);

        dataptr++;
    }
}

static inline __attribute__((always_inline)) uint8_t vli_bits(int32_t val, uint32_t *out_code)
{
    if (val == 0)
    {
        *out_code = 0U;
        return 0U;
    }
    uint32_t mag = (val < 0) ? (uint32_t)(-val) : (uint32_t)val;
    uint8_t  n   = (uint8_t)(32U - (uint32_t)__builtin_clz(mag));
    *out_code    = (val < 0) ? (uint32_t)(val + ((1L << n) - 1L)) : mag;
    return n;
}

static uint32_t __attribute__((noinline, optimize("O2"))) js_flush_op(jstream_t *js, uint32_t op)
{
    js->out_pos = (uint16_t)op;
    js_flush(js);
    return (uint32_t)js->out_pos;
}

/* Cold fallback for encode_block_i8 when caller out_buf_size < 512 B (never hit with 4 KB SD I/O buffer) */
static void __attribute__((noinline, optimize("Os"))) encode_block_i8_smallbuf(
    jstream_t *js,
    const int32_t blk[64],
    const uint16_t qrecip_zz[64],
    const uint8_t qhalf_zz[64],
    const huff_dc_lut_t *dc_lut,
    const huff_ac_lut_t *ac_lut,
    int32_t *prev_dc,
    uint16_t nr_ac_tau)
{
    uint32_t bb   = js->bitbuf;
    uint32_t bc   = (uint32_t)js->bitcnt;
    uint8_t *ob   = js->ctx->out_buf;
    uint32_t op   = (uint32_t)js->out_pos;
    uint32_t ocap = (uint32_t)js->ctx->out_buf_size;

#define EMIT_SLOW(code_, len_) do { \
        uint32_t _l = (uint32_t)(len_); \
        bb = (bb << _l) | (uint32_t)(code_); \
        bc += _l; \
        while (bc >= 8UL) { \
            bc -= 8UL; \
            uint8_t _b = (uint8_t)(bb >> bc); \
            ob[op++] = _b; \
            if (op >= ocap) { op = js_flush_op(js, op); if (js->io_err) return; } \
            if (_b == 0xFFU) { \
                ob[op++] = 0x00U; \
                if (op >= ocap) { op = js_flush_op(js, op); if (js->io_err) return; } \
            } \
        } \
    } while (0)

    {
        int32_t  v0   = blk[0];
        uint32_t mag0 = (v0 >= 0) ? (uint32_t)v0 : (uint32_t)(-v0);
        uint32_t qv0  = (((mag0 + (uint32_t)qhalf_zz[0]) >> 3) * (uint32_t)qrecip_zz[0]) >> 15;
        int32_t  dc   = (v0 >= 0) ? (int32_t)qv0 : -(int32_t)qv0;
        int32_t  diff = dc - *prev_dc;
        *prev_dc = dc;
        uint32_t vcode = 0UL;
        uint8_t  vlen  = vli_bits(diff, &vcode);
        EMIT_SLOW(dc_lut->code[vlen], dc_lut->len[vlen]);
        if (vlen > 0U) EMIT_SLOW(vcode, vlen);
    }

    uint32_t run = 0UL;
    const uint32_t tau_hi = (uint32_t)nr_ac_tau;
    const uint32_t tau_lo = tau_hi >> 1;
    for (uint32_t z = 1UL; z < 64UL; z++)
    {
        int32_t  v   = blk[s_unzigzag[z]];
        uint32_t mag = (v >= 0) ? (uint32_t)v : (uint32_t)(-v);
        if (tau_hi != 0UL)
        {
            uint32_t tau = (z < 10UL) ? tau_lo : tau_hi;
            if (mag <= tau) { run++; continue; }
            if (mag < (tau << 1)) mag = (mag - tau) << 1;
        }
        uint32_t qh = (uint32_t)qhalf_zz[z];
        if (mag < qh) { run++; continue; }
        uint32_t qv = (((mag + qh) >> 3) * (uint32_t)qrecip_zz[z]) >> 15;
        while (run >= 16UL)
        {
            EMIT_SLOW(ac_lut->code[0xF0U], ac_lut->len[0xF0U]);
            run -= 16UL;
        }
        uint32_t vlen  = 32UL - (uint32_t)__builtin_clz(qv);
        uint32_t vcode = (v < 0) ? (((1UL << vlen) - 1UL) - qv) : qv;
        uint32_t sym   = (run << 4) | vlen;
        EMIT_SLOW(ac_lut->code[sym], ac_lut->len[sym]);
        EMIT_SLOW(vcode, vlen);
        run = 0UL;
    }
    if (run > 0UL) EMIT_SLOW(ac_lut->code[0x00U], ac_lut->len[0x00U]);
#undef EMIT_SLOW

    js->bitbuf  = bb;
    js->bitcnt  = (uint8_t)bc;
    js->out_pos = (uint16_t)op;
}

/* Fused FDCT + zig-zag quantization + NR shrinkage + RLE + single-guard pointer-cached Huffman writer */
static void __attribute__((noinline, optimize("O2"))) encode_block_i8(
    jstream_t *js,
    const int8_t *src,
    uint32_t stride,
    const uint16_t qrecip_zz[64],
    const uint8_t qhalf_zz[64],
    const huff_dc_lut_t *dc_lut,
    const huff_ac_lut_t *ac_lut,
    int32_t *prev_dc,
    uint16_t nr_ac_tau)
{
    if (__builtin_expect(js->io_err, 0))
    {
        return;
    }

    int32_t blk[64];
    fdct_islow_i8(src, stride, blk);

    uint8_t *ob   = js->ctx->out_buf;
    uint32_t op   = (uint32_t)js->out_pos;
    uint32_t ocap = (uint32_t)js->ctx->out_buf_size;

    if (__builtin_expect(ocap < 512UL, 0))
    {
        encode_block_i8_smallbuf(js, blk, qrecip_zz, qhalf_zz, dc_lut, ac_lut, prev_dc, nr_ac_tau);
        return;
    }
    /* Worst-case single 8x8 block <= 209 bytes * 2 (all 0xFF stuffed) = 418 B < 448 B -> zero per-byte bounds checks */
    if (__builtin_expect(op > (ocap - 448UL), 0))
    {
        op = js_flush_op(js, op);
        if (__builtin_expect(js->io_err, 0))
        {
            return;
        }
    }

    uint32_t bb = js->bitbuf;
    uint32_t bc = (uint32_t)js->bitcnt;
    uint8_t *p  = ob + op;

#define PUT_BYTE_FAST(b_) do { \
        uint8_t _bt = (uint8_t)(b_); \
        *p++ = _bt; \
        if (__builtin_expect(_bt == 0xFFU, 0)) { *p++ = 0x00U; } \
    } while (0)

#define EMIT_FAST(code_, len_) do { \
        uint32_t _l = (uint32_t)(len_); \
        bb = (bb << _l) | (uint32_t)(code_); \
        bc += _l; \
        while (bc >= 8UL) { \
            bc -= 8UL; \
            PUT_BYTE_FAST(bb >> bc); \
        } \
    } while (0)

/* Fused Huffman(<=16b) + VLI(<=10b) emitter: drains 2 bytes if bc>=16 mid-way so bc<=25<=31 always */
#define EMIT_AC_PAIR(hc_, hl_, vc_, vl_) do { \
        uint32_t _hl = (uint32_t)(hl_); \
        bb = (bb << _hl) | (uint32_t)(hc_); \
        bc += _hl; \
        if (__builtin_expect(bc >= 16UL, 0)) { \
            bc -= 16UL; \
            uint32_t _w = bb >> bc; \
            PUT_BYTE_FAST(_w >> 8); \
            PUT_BYTE_FAST(_w); \
        } \
        uint32_t _vl = (uint32_t)(vl_); \
        bb = (bb << _vl) | (uint32_t)(vc_); \
        bc += _vl; \
        if (bc >= 16UL) { \
            bc -= 16UL; \
            uint32_t _w = bb >> bc; \
            PUT_BYTE_FAST(_w >> 8); \
            PUT_BYTE_FAST(_w); \
        } \
        if (bc >= 8UL) { \
            bc -= 8UL; \
            PUT_BYTE_FAST(bb >> bc); \
        } \
    } while (0)

    /* Quantize & encode DC (z == 0, strictly untouched by NR, Q15 reciprocal) */
    {
        int32_t  v0   = blk[0];
        uint32_t mag0 = (v0 >= 0) ? (uint32_t)v0 : (uint32_t)(-v0);
        uint32_t qv0  = (((mag0 + (uint32_t)qhalf_zz[0]) >> 3) * (uint32_t)qrecip_zz[0]) >> 15;
        int32_t  dc   = (v0 >= 0) ? (int32_t)qv0 : -(int32_t)qv0;
        int32_t  diff = dc - *prev_dc;
        *prev_dc = dc;

        uint32_t vcode = 0UL;
        uint8_t  vlen  = vli_bits(diff, &vcode);
        EMIT_FAST(dc_lut->code[vlen], dc_lut->len[vlen]);
        if (vlen > 0U)
        {
            EMIT_FAST(vcode, vlen);
        }
    }

    /* Fused zig-zag AC quantization + optional NR firm shrinkage + RLE + ZRL/EOB */
    uint32_t run = 0UL;
    if (nr_ac_tau == 0U)
    {
        for (uint32_t z = 1UL; z < 64UL; z++)
        {
            int32_t  v   = blk[s_unzigzag[z]];
            uint32_t mag = (v >= 0) ? (uint32_t)v : (uint32_t)(-v);
            uint32_t qh  = (uint32_t)qhalf_zz[z];
            if (mag < qh)
            {
                run++;
                continue;
            }
            uint32_t qv = (((mag + qh) >> 3) * (uint32_t)qrecip_zz[z]) >> 15;
            while (__builtin_expect(run >= 16UL, 0))
            {
                EMIT_FAST(ac_lut->code[0xF0U], ac_lut->len[0xF0U]); /* ZRL */
                run -= 16UL;
            }
            uint32_t vlen  = 32UL - (uint32_t)__builtin_clz(qv);
            uint32_t vcode = (v < 0) ? (((1UL << vlen) - 1UL) - qv) : qv;
            uint32_t sym   = (run << 4) | vlen;
            EMIT_AC_PAIR(ac_lut->code[sym], ac_lut->len[sym], vcode, vlen);
            run = 0UL;
        }
    }
    else
    {
        const uint32_t tau_hi = (uint32_t)nr_ac_tau;
        const uint32_t tau_lo = tau_hi >> 1;
        /* Split z = 1..9 (tau_lo) and z = 10..63 (tau_hi) so zero z < 10 check in hot loop */
        uint32_t z_end = 10UL;
        uint32_t tau   = tau_lo;
        uint32_t z     = 1UL;
        for (;;)
        {
            for (; z < z_end; z++)
            {
                int32_t  v   = blk[s_unzigzag[z]];
                uint32_t mag = (v >= 0) ? (uint32_t)v : (uint32_t)(-v);
                if (mag <= tau)
                {
                    run++;
                    continue;
                }
                if (mag < (tau << 1))
                {
                    mag = (mag - tau) << 1;
                }
                uint32_t qh = (uint32_t)qhalf_zz[z];
                if (mag < qh)
                {
                    run++;
                    continue;
                }
                uint32_t qv = (((mag + qh) >> 3) * (uint32_t)qrecip_zz[z]) >> 15;
                while (__builtin_expect(run >= 16UL, 0))
                {
                    EMIT_FAST(ac_lut->code[0xF0U], ac_lut->len[0xF0U]); /* ZRL */
                    run -= 16UL;
                }
                uint32_t vlen  = 32UL - (uint32_t)__builtin_clz(qv);
                uint32_t vcode = (v < 0) ? (((1UL << vlen) - 1UL) - qv) : qv;
                uint32_t sym   = (run << 4) | vlen;
                EMIT_AC_PAIR(ac_lut->code[sym], ac_lut->len[sym], vcode, vlen);
                run = 0UL;
            }
            if (z_end == 64UL) break;
            z_end = 64UL;
            tau   = tau_hi;
        }
    }

    if (run > 0UL)
    {
        EMIT_FAST(ac_lut->code[0x00U], ac_lut->len[0x00U]); /* EOB */
    }
#undef EMIT_AC_PAIR
#undef EMIT_FAST
#undef PUT_BYTE_FAST

    js->bitbuf  = bb;
    js->bitcnt  = (uint8_t)bc;
    js->out_pos = (uint16_t)(p - ob);
}

/* ---------------- Calibrated Color Pipeline (Shared by JPEG & DNG Preview) ---------------- */
static inline __attribute__((always_inline)) uint8_t lin12_to_srgb8(int32_t v12, const uint8_t srgb_lut[256])
{
    if (v12 <= 0)    return 0U;
    if (v12 >= 4064) return 255U;
    uint32_t idx  = (uint32_t)v12 >> 4;
    int32_t  frac = (int32_t)((uint32_t)v12 & 15UL);
    int32_t  s0   = (int32_t)srgb_lut[idx];
    int32_t  s1   = (int32_t)srgb_lut[idx + 1U];
    /* s0, s1 in [0..255] and frac in [0..15] -> convex combination strictly in [0..255] */
    return (uint8_t)(s0 + (((s1 - s0) * frac + 8) >> 4));
}

static void __attribute__((noinline, optimize("O2"))) color_highlight_compress(
    int32_t *io_r, int32_t *io_g, int32_t *io_b, int32_t peak)
{
    int32_t rl = *io_r, gl = *io_g, bl = *io_b;
    int32_t lo = (rl < gl) ? rl : gl;
    if (bl < lo) lo = bl;
    int32_t med = rl + gl + bl - peak - lo;

    /* Exact saturation shortcut: when med >= 4000, level == 4064 and a == 1024 -> all 3 channels == 4064 */
    if (med >= 4000L)
    {
        *io_r = 4064L;
        *io_g = 4064L;
        *io_b = 4064L;
        return;
    }

    int32_t d = peak - 3072L;
    int32_t level = 3072L + (int32_t)(((uint32_t)d * 992UL) / (uint32_t)(d + 992L));
    if (med > 3072L)
    {
        int32_t lift = ((4064L - level) * (med - 3072L)) >> 10;
        level += lift;
    }
    if (level > 4064L) level = 4064L;

    uint32_t pk   = (uint32_t)peak;
    uint32_t half = pk >> 1;
    rl = (int32_t)(((uint32_t)rl * (uint32_t)level + half) / pk);
    gl = (int32_t)(((uint32_t)gl * (uint32_t)level + half) / pk);
    bl = (int32_t)(((uint32_t)bl * (uint32_t)level + half) / pk);

    if (med > 2816L)
    {
        int32_t a = med - 2816L;
        if (a > 1024L) a = 1024L;
        rl += ((level - rl) * a) >> 10;
        gl += ((level - gl) * a) >> 10;
        bl += ((level - bl) * a) >> 10;
    }
    *io_r = rl;
    *io_g = gl;
    *io_b = bl;
}

static inline int16_t ccm_lerp_i16(int32_t a, int32_t b, uint32_t t_q8)
{
    int32_t d = (b - a) * (int32_t)t_q8;
    int32_t step = (d >= 0L) ? (int32_t)(((uint32_t)d + 128UL) >> 8)
                             : -(int32_t)(((uint32_t)(-d) + 128UL) >> 8);
    return (int16_t)(a + step);
}

static inline int16_t ccm_damp_i16(int32_t v, uint32_t damp_q8)
{
    int32_t p = v * (int32_t)damp_q8;
    return (p >= 0L) ? (int16_t)(((uint32_t)p + 128UL) >> 8)
                     : (int16_t)(-(int32_t)(((uint32_t)(-p) + 128UL) >> 8));
}

void c3m1_ccm_from_wb_iso(uint16_t wb_r_q8, uint16_t wb_b_q8, uint16_t iso, c3m1_ccm_q8_t *out)
{
    if (out == NULL)
    {
        return;
    }

    /*
     * SpyderCheckr 24 + Sony A7R5 dual-illuminant OV7725 linear-light CCM -> sRGB (Q8, row sums == 256):
     *   - Tungsten 3200 K (ratio <= 88):  R[319,  34, -97], G[-90, 398, -52], B[-22, -116, 394]
     *   - Daylight 5600 K (ratio >= 170): R[328,   0, -72], G[-75, 405, -74], B[ -8, -114, 378]
     *   - High-ISO gentle off-diagonal damping (ISO <= 400: 100%, ISO 800: 91%, ISO 1600: 73%,
     *     ISO 3200: 58%) trims shadow chroma noise without shifting neutral WB (row sums stay == 256).
     */
    uint32_t ratio = (wb_b_q8 != 0U)
                     ? (((uint32_t)wb_r_q8 * 256UL + ((uint32_t)wb_b_q8 >> 1)) / (uint32_t)wb_b_q8)
                     : 170UL;

    uint32_t t_q8;
    if (ratio <= 88UL)
    {
        t_q8 = 0UL;
    }
    else if (ratio >= 170UL)
    {
        t_q8 = 256UL;
    }
    else
    {
        t_q8 = ((ratio - 88UL) * 3197UL + 512UL) >> 10; /* 0..256 across [88..170] */
    }

    int16_t m1 = ccm_lerp_i16(  34L,    0L, t_q8);
    int16_t m2 = ccm_lerp_i16( -97L,  -72L, t_q8);
    int16_t m3 = ccm_lerp_i16( -90L,  -75L, t_q8);
    int16_t m5 = ccm_lerp_i16( -52L,  -74L, t_q8);
    int16_t m6 = ccm_lerp_i16( -22L,   -8L, t_q8);
    int16_t m7 = ccm_lerp_i16(-116L, -114L, t_q8);

    if (iso > 400U)
    {
        uint32_t damp_q8;
        if (iso <= 1600U)
        {
            damp_q8 = 256UL - (((uint32_t)(iso - 400U) * 68UL + 600UL) / 1200UL);
        }
        else if (iso < 3200U)
        {
            damp_q8 = 188UL - (((uint32_t)(iso - 1600U) * 40UL + 800UL) / 1600UL);
        }
        else
        {
            damp_q8 = 148UL;
        }
        m1 = ccm_damp_i16((int32_t)m1, damp_q8);
        m2 = ccm_damp_i16((int32_t)m2, damp_q8);
        m3 = ccm_damp_i16((int32_t)m3, damp_q8);
        m5 = ccm_damp_i16((int32_t)m5, damp_q8);
        m6 = ccm_damp_i16((int32_t)m6, damp_q8);
        m7 = ccm_damp_i16((int32_t)m7, damp_q8);
    }

    out->m[1] = m1;
    out->m[2] = m2;
    out->m[0] = (int16_t)(256 - (int32_t)m1 - (int32_t)m2);

    out->m[3] = m3;
    out->m[5] = m5;
    out->m[4] = (int16_t)(256 - (int32_t)m3 - (int32_t)m5);

    out->m[6] = m6;
    out->m[7] = m7;
    out->m[8] = (int16_t)(256 - (int32_t)m6 - (int32_t)m7);
}

void c3m1_ccm_from_wb(uint16_t wb_r_q8, uint16_t wb_b_q8, c3m1_ccm_q8_t *out)
{
    c3m1_ccm_from_wb_iso(wb_r_q8, wb_b_q8, 100U, out);
}

static inline __attribute__((always_inline)) void c3m1_apply_ccm(
    int32_t rl, int32_t gl, int32_t bl, const c3m1_ccm_q8_t *ccm, int32_t rgb[3])
{
    const int16_t *const m = ccm->m;
    rgb[0] = ((int32_t)m[0] * rl + (int32_t)m[1] * gl + (int32_t)m[2] * bl + 128L) >> 8;
    rgb[1] = ((int32_t)m[3] * rl + (int32_t)m[4] * gl + (int32_t)m[5] * bl + 128L) >> 8;
    rgb[2] = ((int32_t)m[6] * rl + (int32_t)m[7] * gl + (int32_t)m[8] * bl + 128L) >> 8;
}

static inline __attribute__((always_inline)) void color_norm_wb_q8(
    uint16_t wb_r_q8, uint16_t wb_b_q8,
    uint16_t *out_r, uint16_t *out_g, uint16_t *out_b)
{
    uint32_t min_wb = 256UL;
    if ((uint32_t)wb_r_q8 < min_wb) min_wb = (uint32_t)wb_r_q8;
    if ((uint32_t)wb_b_q8 < min_wb) min_wb = (uint32_t)wb_b_q8;
    if (min_wb < 256UL && min_wb > 0UL)
    {
        *out_r = (uint16_t)(((uint32_t)wb_r_q8 * 256UL + (min_wb >> 1)) / min_wb);
        *out_g = (uint16_t)((65536UL + (min_wb >> 1)) / min_wb);
        *out_b = (uint16_t)(((uint32_t)wb_b_q8 * 256UL + (min_wb >> 1)) / min_wb);
    }
    else
    {
        *out_r = wb_r_q8;
        *out_g = 256U;
        *out_b = wb_b_q8;
    }
}

static inline __attribute__((always_inline)) void color_cam12_to_srgb8_norm(
    uint16_t r12, uint16_t g12, uint16_t b12,
    uint16_t wbr_n, uint16_t wbg_n, uint16_t wbb_n,
    const c3m1_ccm_q8_t *ccm,
    const uint8_t srgb_lut[256],
    uint8_t *out_r, uint8_t *out_g, uint8_t *out_b)
{
    int32_t rl = (int32_t)(((uint32_t)r12 * (uint32_t)wbr_n) >> 8);
    int32_t gl = (int32_t)(((uint32_t)g12 * (uint32_t)wbg_n) >> 8);
    int32_t bl = (int32_t)(((uint32_t)b12 * (uint32_t)wbb_n) >> 8);

    /*
     * Chromaticity-preserving highlight roll-off + 2-channel clipped highlight desaturation:
     *   - Under tungsten WB (e.g. wb_b ~2.35x) + radial vignetting, B or G can exceed 4064
     *     while R stays unclipped, twisting blue irises and specular catchlights into cyan.
     *   - Below 3072: completely untouched.
     *   - Above 3072: soft Reinhard shoulder on peak (preserves hue instead of flat-topping B),
     *     and as the 2nd-largest channel (med) approaches 4064 (clipped highlight), smoothly
     *     desaturate toward neutral white so catchlights render pure white without cyan rims.
     */
    int32_t peak = (rl > gl) ? rl : gl;
    if (bl > peak) peak = bl;

    if (__builtin_expect(peak > 3072L, 0))
    {
        color_highlight_compress(&rl, &gl, &bl, peak);
    }

    int32_t rgb[3];
    c3m1_apply_ccm(rl, gl, bl, ccm, rgb);
    *out_r = lin12_to_srgb8(rgb[0], srgb_lut);
    *out_g = lin12_to_srgb8(rgb[1], srgb_lut);
    *out_b = lin12_to_srgb8(rgb[2], srgb_lut);
}

void __attribute__((optimize("O2"))) c3m1_color_cam12_to_srgb8_norm(
    uint16_t r12, uint16_t g12, uint16_t b12,
    uint16_t wbr_n, uint16_t wbg_n, uint16_t wbb_n,
    const c3m1_ccm_q8_t *ccm,
    const uint8_t srgb_lut[256],
    uint8_t *out_r, uint8_t *out_g, uint8_t *out_b)
{
    color_cam12_to_srgb8_norm(r12, g12, b12, wbr_n, wbg_n, wbb_n, ccm, srgb_lut, out_r, out_g, out_b);
}

void c3m1_color_cam12_to_srgb8(uint16_t r12, uint16_t g12, uint16_t b12,
                               uint16_t wb_r_q8, uint16_t wb_b_q8,
                               const uint8_t srgb_lut[256],
                               uint8_t *out_r, uint8_t *out_g, uint8_t *out_b)
{
    uint16_t wbr_n, wbg_n, wbb_n;
    c3m1_ccm_q8_t ccm;
    color_norm_wb_q8(wb_r_q8, wb_b_q8, &wbr_n, &wbg_n, &wbb_n);
    c3m1_ccm_from_wb(wb_r_q8, wb_b_q8, &ccm);
    color_cam12_to_srgb8_norm(r12, g12, b12, wbr_n, wbg_n, wbb_n, &ccm, srgb_lut, out_r, out_g, out_b);
}

void __attribute__((optimize("O2"))) c3m1_color_hdr_to_srgb8_ccm(uint16_t r16, uint16_t g16, uint16_t b16,
                                                                 uint16_t wb_r_q8, uint16_t wb_b_q8,
                                                                 uint32_t ref_white, uint32_t white_level,
                                                                 const c3m1_ccm_q8_t *ccm,
                                                                 const uint8_t srgb_lut[256],
                                                                 uint8_t *out_r, uint8_t *out_g, uint8_t *out_b)
{
    if (ref_white == 0UL || white_level == 0UL || ccm == NULL)
    {
        *out_r = 0U;
        *out_g = 0U;
        *out_b = 0U;
        return;
    }

    /*
     * Clamp white-balanced channels at the sensor's neutral saturation ceiling
     * (white_level * min(wb_r, 1.0, wb_b)) BEFORE CCM, matching single-frame DNG
     * and ACR so clipped highlights stay pure white instead of tinting toward
     * the high-gain WB channel (typically blue/purple when wb_b > 1.0).
     */
    uint32_t min_wb = 256UL;
    if ((uint32_t)wb_r_q8 < min_wb) min_wb = (uint32_t)wb_r_q8;
    if ((uint32_t)wb_b_q8 < min_wb) min_wb = (uint32_t)wb_b_q8;
    int32_t wb_ceil = (int32_t)((white_level * min_wb) >> 8);
    if (wb_ceil < 1) wb_ceil = 1;

    int32_t rl = (int32_t)(((uint32_t)r16 * (uint32_t)wb_r_q8) >> 8);
    int32_t gl = (int32_t)g16;
    int32_t bl = (int32_t)(((uint32_t)b16 * (uint32_t)wb_b_q8) >> 8);
    if (rl > wb_ceil) rl = wb_ceil;
    if (gl > wb_ceil) gl = wb_ceil;
    if (bl > wb_ceil) bl = wb_ceil;

    int32_t rgb[3];
    c3m1_apply_ccm(rl, gl, bl, ccm, rgb);
    for (uint8_t ch = 0U; ch < 3U; ch++)
    {
        if (rgb[ch] < 0)
        {
            rgb[ch] = 0;
        }
    }

    uint32_t peak = (uint32_t)((rgb[0] > rgb[1]) ? rgb[0] : rgb[1]);
    if ((uint32_t)rgb[2] > peak)
    {
        peak = (uint32_t)rgb[2];
    }
    if (peak == 0UL)
    {
        *out_r = 0U;
        *out_g = 0U;
        *out_b = 0U;
        return;
    }

    /* Map 0 EV white to 4064; compress HDR highlight headroom [2400..x_max] -> [2400..4064] with shared RGB scale */
    uint32_t x_max = (uint32_t)(((uint64_t)(uint32_t)wb_ceil * 4064ULL + (uint64_t)(ref_white >> 1)) /
                                (uint64_t)ref_white);
    uint32_t level = (uint32_t)(((uint64_t)peak * 4064ULL + (uint64_t)(ref_white >> 1)) / (uint64_t)ref_white);
    if (level > 2400UL)
    {
        if (x_max <= 4064UL)
        {
            if (level > 4064UL)
            {
                level = 4064UL;
            }
        }
        else
        {
            uint32_t span = x_max - 2400UL;
            uint32_t d    = (level >= x_max) ? span : (level - 2400UL);
            uint64_t den  = (uint64_t)span * (uint64_t)(d + 1664UL);
            uint64_t num  = 1664ULL * (uint64_t)d * (uint64_t)(span + 1664UL);
            level = 2400UL + (uint32_t)((num + (den >> 1)) / den);
            if (level > 4064UL)
            {
                level = 4064UL;
            }
        }
    }

    int32_t r12 = (int32_t)(((uint32_t)rgb[0] * level + (peak >> 1)) / peak);
    int32_t g12 = (int32_t)(((uint32_t)rgb[1] * level + (peak >> 1)) / peak);
    int32_t b12 = (int32_t)(((uint32_t)rgb[2] * level + (peak >> 1)) / peak);
    *out_r = lin12_to_srgb8(r12, srgb_lut);
    *out_g = lin12_to_srgb8(g12, srgb_lut);
    *out_b = lin12_to_srgb8(b12, srgb_lut);
}

void c3m1_color_hdr_to_srgb8(uint16_t r16, uint16_t g16, uint16_t b16,
                             uint16_t wb_r_q8, uint16_t wb_b_q8,
                             uint32_t ref_white, uint32_t white_level,
                             const uint8_t srgb_lut[256],
                             uint8_t *out_r, uint8_t *out_g, uint8_t *out_b)
{
    c3m1_ccm_q8_t ccm;
    c3m1_ccm_from_wb(wb_r_q8, wb_b_q8, &ccm);
    c3m1_color_hdr_to_srgb8_ccm(r16, g16, b16, wb_r_q8, wb_b_q8,
                                ref_white, white_level, &ccm, srgb_lut,
                                out_r, out_g, out_b);
}

/* ---------------- Filmic B&W Linear-Light Channel Mixing + S-Curve LUTs (.rodata, 0 B RAM) ---------------- */
/* Classic natural B&W (Ilford FP4 / Leica Monochrom style, ~1.19x midtone slope, subtle toe) */
static const uint8_t s_bw_tone_std[256] = {
      0U,   0U,   0U,   0U,   0U,   0U,   1U,   1U,   2U,   3U,   4U,   4U,   5U,   6U,   7U,   8U,
      8U,   9U,  10U,  11U,  12U,  13U,  13U,  14U,  15U,  16U,  17U,  18U,  19U,  19U,  20U,  21U,
     22U,  23U,  24U,  25U,  26U,  27U,  28U,  29U,  30U,  30U,  31U,  32U,  33U,  34U,  35U,  36U,
     37U,  38U,  39U,  40U,  41U,  42U,  43U,  44U,  45U,  46U,  47U,  48U,  49U,  50U,  51U,  52U,
     53U,  55U,  56U,  57U,  58U,  59U,  60U,  61U,  62U,  63U,  64U,  65U,  66U,  68U,  69U,  70U,
     71U,  72U,  73U,  74U,  75U,  76U,  78U,  79U,  80U,  81U,  82U,  83U,  85U,  86U,  87U,  88U,
     89U,  90U,  91U,  93U,  94U,  95U,  96U,  97U,  99U, 100U, 101U, 102U, 103U, 104U, 106U, 107U,
    108U, 109U, 110U, 112U, 113U, 114U, 115U, 116U, 118U, 119U, 120U, 121U, 122U, 124U, 125U, 126U,
    127U, 128U, 130U, 131U, 132U, 133U, 134U, 136U, 137U, 138U, 139U, 140U, 141U, 143U, 144U, 145U,
    146U, 147U, 149U, 150U, 151U, 152U, 153U, 154U, 156U, 157U, 158U, 159U, 160U, 161U, 163U, 164U,
    165U, 166U, 167U, 168U, 170U, 171U, 172U, 173U, 174U, 175U, 176U, 177U, 179U, 180U, 181U, 182U,
    183U, 184U, 185U, 186U, 187U, 188U, 189U, 191U, 192U, 193U, 194U, 195U, 196U, 197U, 198U, 199U,
    200U, 201U, 202U, 203U, 204U, 205U, 206U, 207U, 208U, 209U, 210U, 211U, 212U, 213U, 214U, 215U,
    216U, 217U, 218U, 219U, 220U, 221U, 222U, 223U, 223U, 224U, 225U, 226U, 227U, 228U, 229U, 230U,
    231U, 231U, 232U, 233U, 234U, 235U, 236U, 237U, 237U, 238U, 239U, 240U, 241U, 241U, 242U, 243U,
    244U, 245U, 245U, 246U, 247U, 248U, 248U, 249U, 250U, 251U, 251U, 252U, 253U, 254U, 254U, 255U,
};

/* High-Contrast B&W (Ricoh GR Hi-BW / Moriyama style, ~1.69x midtone punch, deep blacks, smooth shoulder) */
static const uint8_t s_bw_tone_hi[256] = {
      0U,   0U,   0U,   0U,   0U,   0U,   0U,   0U,   0U,   0U,   0U,   0U,   0U,   0U,   0U,   0U,
      0U,   0U,   0U,   0U,   0U,   0U,   1U,   1U,   2U,   2U,   3U,   3U,   4U,   4U,   5U,   6U,
      6U,   7U,   8U,   8U,   9U,  10U,  10U,  11U,  12U,  13U,  13U,  14U,  15U,  16U,  16U,  17U,
     18U,  19U,  20U,  21U,  21U,  22U,  23U,  24U,  25U,  26U,  27U,  28U,  29U,  30U,  31U,  32U,
     33U,  34U,  35U,  36U,  38U,  39U,  40U,  41U,  42U,  43U,  45U,  46U,  47U,  48U,  50U,  51U,
     52U,  54U,  55U,  56U,  58U,  59U,  60U,  62U,  63U,  64U,  66U,  67U,  69U,  70U,  72U,  73U,
     75U,  76U,  78U,  79U,  81U,  82U,  84U,  86U,  87U,  89U,  90U,  92U,  94U,  95U,  97U,  99U,
    100U, 102U, 104U, 105U, 107U, 109U, 110U, 112U, 114U, 115U, 117U, 119U, 120U, 122U, 124U, 125U,
    127U, 129U, 130U, 132U, 134U, 135U, 137U, 139U, 140U, 142U, 144U, 145U, 147U, 149U, 150U, 152U,
    154U, 155U, 157U, 158U, 160U, 162U, 163U, 165U, 166U, 168U, 169U, 171U, 172U, 174U, 175U, 177U,
    178U, 180U, 181U, 182U, 184U, 185U, 187U, 188U, 189U, 191U, 192U, 193U, 195U, 196U, 197U, 198U,
    200U, 201U, 202U, 203U, 204U, 205U, 207U, 208U, 209U, 210U, 211U, 212U, 213U, 214U, 215U, 216U,
    217U, 218U, 219U, 220U, 221U, 222U, 223U, 224U, 225U, 225U, 226U, 227U, 228U, 229U, 229U, 230U,
    231U, 232U, 233U, 233U, 234U, 235U, 235U, 236U, 237U, 237U, 238U, 239U, 239U, 240U, 240U, 241U,
    242U, 242U, 243U, 243U, 244U, 244U, 245U, 245U, 246U, 246U, 247U, 247U, 248U, 248U, 249U, 249U,
    250U, 250U, 250U, 251U, 251U, 252U, 252U, 252U, 253U, 253U, 253U, 254U, 254U, 254U, 255U, 255U,
};

/* Red-Filter B&W (#25A Tri-X style, ~1.31x midtone contrast) */
static const uint8_t s_bw_tone_red[256] = {
      0U,   0U,   0U,   0U,   0U,   0U,   0U,   0U,   0U,   1U,   1U,   2U,   3U,   3U,   4U,   5U,
      5U,   6U,   7U,   8U,   8U,   9U,  10U,  11U,  11U,  12U,  13U,  14U,  15U,  15U,  16U,  17U,
     18U,  19U,  20U,  20U,  21U,  22U,  23U,  24U,  25U,  26U,  27U,  27U,  28U,  29U,  30U,  31U,
     32U,  33U,  34U,  35U,  36U,  37U,  38U,  39U,  40U,  41U,  42U,  43U,  44U,  45U,  46U,  47U,
     48U,  49U,  51U,  52U,  53U,  54U,  55U,  56U,  57U,  58U,  59U,  61U,  62U,  63U,  64U,  65U,
     66U,  68U,  69U,  70U,  71U,  72U,  73U,  75U,  76U,  77U,  78U,  80U,  81U,  82U,  83U,  85U,
     86U,  87U,  88U,  90U,  91U,  92U,  93U,  95U,  96U,  97U,  98U, 100U, 101U, 102U, 104U, 105U,
    106U, 108U, 109U, 110U, 111U, 113U, 114U, 115U, 117U, 118U, 119U, 121U, 122U, 123U, 125U, 126U,
    127U, 129U, 130U, 131U, 132U, 134U, 135U, 136U, 138U, 139U, 140U, 142U, 143U, 144U, 145U, 147U,
    148U, 149U, 151U, 152U, 153U, 154U, 156U, 157U, 158U, 160U, 161U, 162U, 163U, 165U, 166U, 167U,
    168U, 169U, 171U, 172U, 173U, 174U, 176U, 177U, 178U, 179U, 180U, 181U, 183U, 184U, 185U, 186U,
    187U, 188U, 189U, 191U, 192U, 193U, 194U, 195U, 196U, 197U, 198U, 199U, 200U, 201U, 203U, 204U,
    205U, 206U, 207U, 208U, 209U, 210U, 211U, 212U, 213U, 214U, 215U, 216U, 216U, 217U, 218U, 219U,
    220U, 221U, 222U, 223U, 224U, 225U, 226U, 226U, 227U, 228U, 229U, 230U, 231U, 231U, 232U, 233U,
    234U, 235U, 235U, 236U, 237U, 238U, 238U, 239U, 240U, 241U, 241U, 242U, 243U, 244U, 244U, 245U,
    246U, 246U, 247U, 248U, 248U, 249U, 250U, 250U, 251U, 251U, 252U, 253U, 253U, 254U, 254U, 255U,
};

const uint8_t *c3m1_color_bw_tone_lut(uint8_t color_mode)
{
    if (color_mode == 1U) return s_bw_tone_std;
    if (color_mode == 2U) return s_bw_tone_hi;
    if (color_mode == 3U) return s_bw_tone_red;
    return NULL;
}

void c3m1_color_bw_weights(uint8_t color_mode, uint16_t *out_wr, uint16_t *out_wg, uint16_t *out_wb)
{
    if (color_mode == 3U)
    {
        /* Red #25A filter: 0.66 R + 0.31 G + 0.03 B (dramatically darkens blue skies) */
        if (out_wr != NULL) *out_wr = 168U;
        if (out_wg != NULL) *out_wg = 80U;
        if (out_wb != NULL) *out_wb = 8U;
    }
    else
    {
        /* Standard & Hi-BW: 0.25 R + 0.68 G + 0.07 B (G-heavy for max SNR & low tungsten B noise) */
        if (out_wr != NULL) *out_wr = 64U;
        if (out_wg != NULL) *out_wg = 174U;
        if (out_wb != NULL) *out_wb = 18U;
    }
}

static inline __attribute__((always_inline)) uint8_t color_bw_cam12_to_y8_norm_w(
    uint16_t r12, uint16_t g12, uint16_t b12,
    uint16_t wbr_n, uint16_t wbg_n, uint16_t wbb_n,
    uint16_t wr, uint16_t wg, uint16_t wb,
    const uint8_t srgb_lut[256])
{
    int32_t rl = (int32_t)(((uint32_t)r12 * (uint32_t)wbr_n) >> 8);
    int32_t gl = (int32_t)(((uint32_t)g12 * (uint32_t)wbg_n) >> 8);
    int32_t bl = (int32_t)(((uint32_t)b12 * (uint32_t)wbb_n) >> 8);
    if (rl > 4064) rl = 4064;
    if (gl > 4064) gl = 4064;
    if (bl > 4064) bl = 4064;

    /* Positive-weight linear mix (wr+wg+wb == 256, skips color CCM to avoid ~1.55x noise amplification) */
    int32_t yl = ((int32_t)wr * rl + (int32_t)wg * gl + (int32_t)wb * bl + 128L) >> 8;
    return lin12_to_srgb8(yl, srgb_lut);
}

uint8_t c3m1_color_bw_cam12_to_y8_w(uint16_t r12, uint16_t g12, uint16_t b12,
                                    uint16_t wb_r_q8, uint16_t wb_b_q8,
                                    uint16_t wr, uint16_t wg, uint16_t wb,
                                    const uint8_t srgb_lut[256])
{
    uint16_t wbr_n, wbg_n, wbb_n;
    color_norm_wb_q8(wb_r_q8, wb_b_q8, &wbr_n, &wbg_n, &wbb_n);
    return color_bw_cam12_to_y8_norm_w(r12, g12, b12, wbr_n, wbg_n, wbb_n, wr, wg, wb, srgb_lut);
}

uint8_t c3m1_color_bw_cam12_to_y8(uint16_t r12, uint16_t g12, uint16_t b12,
                                  uint16_t wb_r_q8, uint16_t wb_b_q8,
                                  uint8_t color_mode,
                                  const uint8_t srgb_lut[256])
{
    uint16_t wr, wg, wb;
    c3m1_color_bw_weights(color_mode, &wr, &wg, &wb);
    return c3m1_color_bw_cam12_to_y8_w(r12, g12, b12, wb_r_q8, wb_b_q8, wr, wg, wb, srgb_lut);
}

uint16_t c3m1_wb_gains_to_kelvin(uint16_t wb_r_q8, uint16_t wb_b_q8)
{
    /* Calibrated from SpyderCheckr 24 + Sony A7R5 (3200K/5200K G2) dual-illuminant CM1/CM2:
     * ratio = (wb_r_q8 * 256) / wb_b_q8 -> CCT (K) */
    static const uint16_t r_tbl[16] = {
        50U, 64U, 82U, 99U, 115U, 133U, 150U, 167U,
        183U, 198U, 212U, 226U, 238U, 249U, 259U, 276U,
    };
    static const uint16_t k_tbl[16] = {
        2500U, 2800U, 3200U, 3600U, 4000U, 4500U, 5000U, 5500U,
        6000U, 6500U, 7000U, 7500U, 8000U, 8500U, 9000U, 9900U,
    };
    if (wb_b_q8 == 0U) return 5500U;
    uint32_t ratio = ((uint32_t)wb_r_q8 * 256UL + (wb_b_q8 >> 1)) / wb_b_q8;
    if (ratio <= r_tbl[0])  return k_tbl[0];
    if (ratio >= r_tbl[15]) return k_tbl[15];
    for (uint8_t i = 0U; i < 15U; i++)
    {
        if (ratio <= r_tbl[i + 1U])
        {
            uint32_t span = (uint32_t)(r_tbl[i + 1U] - r_tbl[i]);
            uint32_t k    = (uint32_t)k_tbl[i] +
                            (((ratio - r_tbl[i]) * (uint32_t)(k_tbl[i + 1U] - k_tbl[i]) + (span >> 1)) / span);
            return (uint16_t)(((k + 50UL) / 100UL) * 100UL); /* Round to clean 100K step */
        }
    }
    return 5500U;
}

uint8_t __attribute__((optimize("O2"))) c3m1_color_hdr_to_bw_y8_w(uint16_t r16, uint16_t g16, uint16_t b16,
                                                                  uint16_t wb_r_q8, uint16_t wb_b_q8,
                                                                  uint32_t ref_white, uint32_t white_level,
                                                                  uint16_t wr, uint16_t wg, uint16_t wb,
                                                                  const uint8_t srgb_lut[256])
{
    if (ref_white == 0UL || white_level == 0UL) return 0U;

    uint32_t min_wb = 256UL;
    if ((uint32_t)wb_r_q8 < min_wb) min_wb = (uint32_t)wb_r_q8;
    if ((uint32_t)wb_b_q8 < min_wb) min_wb = (uint32_t)wb_b_q8;
    int32_t wb_ceil = (int32_t)((white_level * min_wb) >> 8);
    if (wb_ceil < 1) wb_ceil = 1;

    int32_t rl = (int32_t)(((uint32_t)r16 * (uint32_t)wb_r_q8) >> 8);
    int32_t gl = (int32_t)g16;
    int32_t bl = (int32_t)(((uint32_t)b16 * (uint32_t)wb_b_q8) >> 8);
    if (rl > wb_ceil) rl = wb_ceil;
    if (gl > wb_ceil) gl = wb_ceil;
    if (bl > wb_ceil) bl = wb_ceil;

    uint32_t yl = (uint32_t)(((int32_t)wr * rl + (int32_t)wg * gl + (int32_t)wb * bl + 128L) >> 8);
    if (yl == 0UL) return 0U;

    uint32_t x_max = (uint32_t)(((uint64_t)(uint32_t)wb_ceil * 4064ULL + (uint64_t)(ref_white >> 1)) /
                                (uint64_t)ref_white);
    uint32_t level = (uint32_t)(((uint64_t)yl * 4064ULL + (uint64_t)(ref_white >> 1)) / (uint64_t)ref_white);
    if (level > 2400UL)
    {
        if (x_max <= 4064UL)
        {
            if (level > 4064UL) level = 4064UL;
        }
        else
        {
            uint32_t span = x_max - 2400UL;
            uint32_t d    = (level >= x_max) ? span : (level - 2400UL);
            uint64_t den  = (uint64_t)span * (uint64_t)(d + 1664UL);
            uint64_t num  = 1664ULL * (uint64_t)d * (uint64_t)(span + 1664UL);
            level = 2400UL + (uint32_t)((num + (den >> 1)) / den);
            if (level > 4064UL) level = 4064UL;
        }
    }
    return lin12_to_srgb8((int32_t)level, srgb_lut);
}

uint8_t c3m1_color_hdr_to_bw_y8(uint16_t r16, uint16_t g16, uint16_t b16,
                                uint16_t wb_r_q8, uint16_t wb_b_q8,
                                uint32_t ref_white, uint32_t white_level,
                                uint8_t color_mode,
                                const uint8_t srgb_lut[256])
{
    uint16_t wr, wg, wb;
    c3m1_color_bw_weights(color_mode, &wr, &wg, &wb);
    return c3m1_color_hdr_to_bw_y8_w(r16, g16, b16, wb_r_q8, wb_b_q8, ref_white, white_level, wr, wg, wb, srgb_lut);
}

/* ---------------- OV7725 Fast-Shutter Incomplete-Reset Compensation (Experiment 8) ---------------- */
/*
 * 33-entry Q10 logistic LUT over z = Q_idle - Q_mid in [-1600, +1600] (step 100, Q_w = 300),
 * clamped smoothly to 0 and 1024 at the endpoints (66 B Flash, 0 B RAM, 100% monotone).
 */
static const uint16_t s_ov7725_sig_q10[33] = {
       0U,    7U,   10U,   13U,   18U,   26U,   35U,   49U,   67U,   91U,  122U,
     163U,  214U,  275U,  347U,  427U,  512U,  597U,  677U,  749U,  810U,  861U,
     902U,  933U,  957U,  975U,  989U,  998U, 1006U, 1011U, 1014U, 1017U, 1024U,
};

uint16_t c3m1_ov7725_aec_from_exp(uint32_t exp_num, uint32_t exp_den)
{
    if (exp_num == 0UL || exp_den == 0UL)
    {
        return 500U;
    }
    /* Exposure >= 1/50 s (exp_num * 50 >= exp_den, overflow-free) -> return 500 (exact identity) */
    if (exp_den <= 50UL || exp_num > ((exp_den - 1UL) / 50UL))
    {
        return 500U;
    }
    while (exp_num > 65535UL || exp_den > 0x40000000UL)
    {
        exp_num >>= 1;
        exp_den >>= 1;
    }
    if (exp_den == 0UL)
    {
        return 500U;
    }
    uint32_t aec = (exp_num * 22959UL + (exp_den >> 1)) / exp_den;
    if (aec < 1UL)   aec = 1UL;
    if (aec > 500UL) aec = 500UL;
    return (uint16_t)aec;
}

uint16_t c3m1_ov7725_gain_q4_from_iso(uint16_t iso)
{
    if (iso == 0U)
    {
        return 16U;
    }
    uint32_t gq4 = ((uint32_t)iso * 16UL + 50UL) / 100UL;
    if (gq4 < 16UL)  gq4 = 16UL;
    if (gq4 > 496UL) gq4 = 496UL;
    return (uint16_t)gq4;
}

static uint32_t ov7725_dq_eval(uint32_t y_true, uint32_t t_idle, uint32_t denom,
                               uint32_t dq_max_g, uint32_t q_mid)
{
    /* Max numerator: 4064 * 499 * 16 = 32,446,976 << UINT32_MAX (pure 32-bit UDIV) */
    uint32_t q_idle = (y_true * t_idle * 16UL + (denom >> 1)) / denom;
    int32_t  u      = (int32_t)q_idle - (int32_t)q_mid + 1600L;
    if (u <= 0L)
    {
        return 0UL;
    }
    uint32_t sig_q10;
    if (u >= 3200L)
    {
        sig_q10 = 1024UL;
    }
    else
    {
        uint32_t idx = (uint32_t)u / 100UL;
        uint32_t rem = (uint32_t)u - idx * 100UL;
        uint32_t s0  = (uint32_t)s_ov7725_sig_q10[idx];
        uint32_t s1  = (uint32_t)s_ov7725_sig_q10[idx + 1UL];
        sig_q10 = s0 + (((s1 - s0) * rem + 50UL) / 100UL);
    }
    return (dq_max_g * sig_q10 + 512UL) >> 10;
}

uint16_t c3m1_ov7725_unstep_12(uint16_t y_meas, uint16_t aec_fast, uint16_t gain_q4, uint16_t q_mid)
{
    if (aec_fast >= C3M1_OV7725_UNSTEP_MAX_AEC || y_meas == 0U)
    {
        return y_meas;
    }
    if (aec_fast < 1U)  aec_fast = 1U;
    if (gain_q4  < 16U) gain_q4  = 16U;
    if (gain_q4  > 496U) gain_q4 = 496U;

    const uint32_t ym       = (y_meas > 4064U) ? 4064UL : (uint32_t)y_meas;
    const uint32_t t_idle   = 500UL - (uint32_t)aec_fast;
    const uint32_t denom    = (uint32_t)aec_fast * (uint32_t)gain_q4;
    const uint32_t dq_max_g = (76UL * (uint32_t)gain_q4 + 8UL) >> 4;

    uint32_t lo = (ym > dq_max_g) ? (ym - dq_max_g) : 0UL;
    uint32_t hi = ym;
    while (lo < hi)
    {
        uint32_t mid = (lo + hi + 1UL) >> 1;
        if (mid + ov7725_dq_eval(mid, t_idle, denom, dq_max_g, (uint32_t)q_mid) <= ym)
        {
            lo = mid;
        }
        else
        {
            hi = mid - 1UL;
        }
    }
    if (lo < ym)
    {
        uint32_t f0 = lo + ov7725_dq_eval(lo, t_idle, denom, dq_max_g, (uint32_t)q_mid);
        uint32_t f1 = (lo + 1UL) + ov7725_dq_eval(lo + 1UL, t_idle, denom, dq_max_g, (uint32_t)q_mid);
        if (ym >= f0 && f1 > ym && (f1 - ym) < (ym - f0))
        {
            lo++;
        }
    }
    return (uint16_t)lo;
}

void c3m1_ov7725_build_lin_dng(uint16_t dst[256], const uint16_t src[256], const uint16_t bl4[4],
                               uint32_t exp_num, uint32_t exp_den, uint16_t iso)
{
    uint16_t aec = c3m1_ov7725_aec_from_exp(exp_num, exp_den);
    if (aec >= C3M1_OV7725_UNSTEP_MAX_AEC)
    {
        memcpy(dst, src, 256U * sizeof(uint16_t));
        return;
    }

    uint16_t gain_q4 = c3m1_ov7725_gain_q4_from_iso(iso);
    uint16_t bl_ref  = (uint16_t)(((uint32_t)bl4[0] + (uint32_t)bl4[3] + 1UL) >> 1);
    uint32_t wp_max  = (src[255] > bl_ref) ? (uint32_t)(src[255] - bl_ref) : 1UL;
    uint32_t wp_un   = (uint32_t)c3m1_ov7725_unstep_12((uint16_t)wp_max, aec, gain_q4, C3M1_OV7725_QMID_SHARED);
    if (wp_un < 256UL)
    {
        wp_un = 256UL;
    }

    for (uint32_t i = 0UL; i < 256UL; i++)
    {
        if (src[i] <= bl_ref)
        {
            dst[i] = src[i];
        }
        else
        {
            uint16_t y_net = (uint16_t)(src[i] - bl_ref);
            uint32_t y_un  = (uint32_t)c3m1_ov7725_unstep_12(y_net, aec, gain_q4, C3M1_OV7725_QMID_SHARED);
            uint32_t y_sc  = (y_un * wp_max + (wp_un >> 1)) / wp_un;
            uint32_t out   = (uint32_t)bl_ref + y_sc;
            if (out > 4064UL)
            {
                out = 4064UL;
            }
            dst[i] = (uint16_t)out;
        }
    }
}

/* ---------------- 3x3 Bilinear GRBG Bayer Demosaic + Streaming VGA JPEG ---------------- */
static inline __attribute__((always_inline)) uint16_t lin_sub(uint16_t v12, uint16_t bl)
{
    return (v12 > bl) ? (uint16_t)(v12 - bl) : 0U;
}

/* Build per-channel UNCLIPPED white-balanced LUTs (BlackLevel subtracted, fast-shutter unstepped, WB applied) */
static void jpeg_build_wb_luts(const uint16_t lin[256], const uint16_t bl4[4],
                               uint16_t wbr_n, uint16_t wbg_n, uint16_t wbb_n,
                               uint32_t exp_num, uint32_t exp_den, uint16_t iso)
{
    const uint16_t wb4[4]   = { wbg_n, wbr_n, wbb_n, wbg_n };
    const uint16_t qmid4[4] = {
        C3M1_OV7725_QMID_G, C3M1_OV7725_QMID_R, C3M1_OV7725_QMID_B, C3M1_OV7725_QMID_G
    };
    const uint16_t aec      = c3m1_ov7725_aec_from_exp(exp_num, exp_den);
    const uint16_t gain_q4  = c3m1_ov7725_gain_q4_from_iso(iso);
    uint32_t wp_max = 1UL, wp_un = 1UL;
    if (aec < C3M1_OV7725_UNSTEP_MAX_AEC)
    {
        uint16_t bl_g_ref = (uint16_t)(((uint32_t)bl4[0] + (uint32_t)bl4[3] + 1UL) >> 1);
        wp_max = (lin[255] > bl_g_ref) ? (uint32_t)(lin[255] - bl_g_ref) : 1UL;
        wp_un  = (uint32_t)c3m1_ov7725_unstep_12((uint16_t)wp_max, aec, gain_q4, C3M1_OV7725_QMID_G);
        if (wp_un < 256UL)
        {
            wp_un = 256UL;
        }
    }

    for (uint8_t ch = 0U; ch < 4U; ch++)
    {
        uint16_t bl   = bl4[ch];
        uint32_t wb   = (uint32_t)wb4[ch];
        uint16_t qmid = qmid4[ch];
        uint16_t *dst = s_wb_lut[ch];
        for (uint32_t i = 0UL; i < 256UL; i++)
        {
            uint32_t v = (lin[i] > bl) ? (uint32_t)(lin[i] - bl) : 0UL;
            if (aec < C3M1_OV7725_UNSTEP_MAX_AEC && v > 0UL)
            {
                v = (uint32_t)c3m1_ov7725_unstep_12((uint16_t)v, aec, gain_q4, qmid);
                v = (v * wp_max + (wp_un >> 1)) / wp_un;
                if (v > 4064UL)
                {
                    v = 4064UL;
                }
            }
            uint32_t w = (v * wb + 128UL) >> 8;
            dst[i] = (w > 16383UL) ? 16383U : (uint16_t)w;
        }
    }
}

/* Build per-channel G/R/B unstepped 12-bit linearization tables in idle s_wb_lut[0..2] for distort == 0 */
static void jpeg_build_unstep_lin3(const uint16_t lin[256], const uint16_t bl4[4],
                                   uint32_t exp_num, uint32_t exp_den, uint16_t iso,
                                   const uint16_t **out_g, const uint16_t **out_r, const uint16_t **out_b)
{
    uint16_t aec = c3m1_ov7725_aec_from_exp(exp_num, exp_den);
    if (aec >= C3M1_OV7725_UNSTEP_MAX_AEC)
    {
        *out_g = lin;
        *out_r = lin;
        *out_b = lin;
        return;
    }

    uint16_t gain_q4  = c3m1_ov7725_gain_q4_from_iso(iso);
    uint16_t bl_g_ref = (uint16_t)(((uint32_t)bl4[0] + (uint32_t)bl4[3] + 1UL) >> 1);
    const uint16_t bl_ch[3] = { bl_g_ref, bl4[1], bl4[2] };
    const uint16_t qmid[3]  = { C3M1_OV7725_QMID_G, C3M1_OV7725_QMID_R, C3M1_OV7725_QMID_B };
    uint32_t wp_max = (lin[255] > bl_g_ref) ? (uint32_t)(lin[255] - bl_g_ref) : 1UL;
    uint32_t wp_un  = (uint32_t)c3m1_ov7725_unstep_12((uint16_t)wp_max, aec, gain_q4, C3M1_OV7725_QMID_G);
    if (wp_un < 256UL)
    {
        wp_un = 256UL;
    }

    for (uint8_t ch = 0U; ch < 3U; ch++)
    {
        uint16_t  bl  = bl_ch[ch];
        uint16_t  qm  = qmid[ch];
        uint16_t *dst = s_wb_lut[ch];
        for (uint32_t i = 0UL; i < 256UL; i++)
        {
            if (lin[i] <= bl)
            {
                dst[i] = lin[i];
            }
            else
            {
                uint16_t y_net = (uint16_t)(lin[i] - bl);
                uint32_t y_un  = (uint32_t)c3m1_ov7725_unstep_12(y_net, aec, gain_q4, qm);
                uint32_t y_sc  = (y_un * wp_max + (wp_un >> 1)) / wp_un;
                uint32_t out   = (uint32_t)bl + y_sc;
                if (out > 4064UL)
                {
                    out = 4064UL;
                }
                dst[i] = (uint16_t)out;
            }
        }
    }
    *out_g = s_wb_lut[0];
    *out_r = s_wb_lut[1];
    *out_b = s_wb_lut[2];
}

/*
 * Per-MCU / Super-Tile source cache for white-balanced Hamilton-Adams 5x5 Green + median4 constant-hue warp:
 *   - Covers BOTH 16x16 color super-tiles (|distort|<=45: max G=20x19, C=11x11)
 *     AND 16x8 MCUs / B&W pairs (|distort|<=100: max G=22x13, C=12x8).
 *   - Placed on leaf stack (2,888 B, non-overlapping with NR/EXIF/FatFs -> peak AEB stack ~7.4 KB < 8,704 B).
 */
#define WARP_TILE_G_W   24U
#define WARP_TILE_G_H   20U
#define WARP_TILE_C_W   14U
#define WARP_TILE_C_H   12U

typedef struct
{
    int32_t  ix_min, iy_min;
    uint32_t ru_min, rv_min;
    uint32_t bu_min, bv_min;
    uint16_t g[WARP_TILE_G_H][WARP_TILE_G_W];
    int16_t  dr[WARP_TILE_C_H][WARP_TILE_C_W];
    int16_t  db[WARP_TILE_C_H][WARP_TILE_C_W];
    uint32_t r_mm[WARP_TILE_C_H - 1U][WARP_TILE_C_W]; /* Packed (max << 16) | min; stride matches dr[] */
    uint32_t b_mm[WARP_TILE_C_H - 1U][WARP_TILE_C_W]; /* Packed (max << 16) | min; stride matches db[] */
} warp_tile_t;

typedef struct
{
    int8_t y[8][16];
    int8_t cb[8][8];
    int8_t cr[8][8];
} mcu_buf_422_t; /* 256 B */

_Static_assert(sizeof(mcu_buf_422_t) == 256U, "mcu_buf_422_t must be 256 B");
_Static_assert(BAYER_RING_SUPER_MOD * RAW_STRIDE + MCU_COLS * sizeof(mcu_buf_422_t) <= sizeof(s_bayer_strip),
               "40 bottom 16x8 MCUs must fit inside s_bayer_strip[34..49]");

static inline mcu_buf_422_t *jpeg_super16_bot_row(void)
{
    return (mcu_buf_422_t *)(void *)s_bayer_strip[BAYER_RING_SUPER_MOD];
}

static inline __attribute__((always_inline)) int32_t median4_i32(int32_t a, int32_t b, int32_t c, int32_t d)
{
    int32_t lo_h = (a < b) ? a : b;
    int32_t hi_h = (a > b) ? a : b;
    int32_t lo_v = (c < d) ? c : d;
    int32_t hi_v = (c > d) ? c : d;
    int32_t mid1 = (lo_h > lo_v) ? lo_h : lo_v;
    int32_t mid2 = (hi_h < hi_v) ? hi_h : hi_v;
    return (mid1 + mid2 + 1L) >> 1;
}

/* Cold helper for mirrored border Hamilton-Adams 5x5 Green at x < 2 or x > 637 */
static uint16_t __attribute__((noinline, optimize("O2"))) warp_ha5_g_border(
    int32_t x, int32_t y,
    const uint8_t *rc, const uint8_t *rp, const uint8_t *rn,
    const uint8_t *rp2, const uint8_t *rn2,
    const uint16_t *lc, const uint16_t *lgh, const uint16_t *lgv)
{
    if (((x + y) & 1L) == 0L)
    {
        return lgh[rc[x]];
    }
    int32_t xm  = (x > 0L)   ? (x - 1L) : 1L;
    int32_t xp  = (x < 639L) ? (x + 1L) : 638L;
    int32_t xm2 = (x > 1L)   ? (x - 2L) : (2L - x);
    int32_t xp2 = (x < 638L) ? (x + 2L) : (1276L - x);

    int32_t c_val = (int32_t)lc[rc[x]];
    int32_t gl    = (int32_t)lgh[rc[xm]];
    int32_t gr    = (int32_t)lgh[rc[xp]];
    int32_t gt    = (int32_t)lgv[rp[x]];
    int32_t gb    = (int32_t)lgv[rn[x]];
    int32_t cl2   = (int32_t)lc[rc[xm2]];
    int32_t cr2   = (int32_t)lc[rc[xp2]];
    int32_t ct2   = (int32_t)lc[rp2[x]];
    int32_t cb2   = (int32_t)lc[rn2[x]];

    int32_t lap_h = (c_val << 1) - cl2 - cr2;
    int32_t lap_v = (c_val << 1) - ct2 - cb2;
    int32_t dh    = ((gl > gr) ? (gl - gr) : (gr - gl)) + ((lap_h < 0L) ? -lap_h : lap_h);
    int32_t dv    = ((gt > gb) ? (gt - gb) : (gb - gt)) + ((lap_v < 0L) ? -lap_v : lap_v);

    int32_t gv;
    if ((dh + (dh >> 1)) < dv)
    {
        gv = (((gl + gr) << 1) + lap_h + 2L) >> 2;
    }
    else if ((dv + (dv >> 1)) < dh)
    {
        gv = (((gt + gb) << 1) + lap_v + 2L) >> 2;
    }
    else
    {
        gv = (4L * c_val + 2L * (gl + gr + gt + gb) - (cl2 + cr2 + ct2 + cb2) + 4L) >> 3;
    }
    if (gv < 0L)     gv = 0L;
    if (gv > 16383L) gv = 16383L;
    return (uint16_t)gv;
}

/* 1. Zero-spill Green tile precompute (inline parity-unrolled interior Hamilton-Adams 5x5) */
static void __attribute__((noinline, optimize("O2"))) warp_tile_precompute_g(
    warp_tile_t *t,
    uint16_t sx_min, uint16_t sx_max,
    uint16_t sy_min, uint16_t sy_max,
    const uint8_t *const *ring_rows,
    const uint8_t *mod_tbl)
{
    const uint16_t *const lg0 = s_wb_lut[0];
    const uint16_t *const lr  = s_wb_lut[1];
    const uint16_t *const lb  = s_wb_lut[2];
    const uint16_t *const lg1 = s_wb_lut[3];

    int32_t ix_min = (int32_t)(sx_min >> 4);
    int32_t ix_hi  = (int32_t)(sx_max >> 4) + 1L;
    if ((ix_hi - ix_min + 1L) > (int32_t)WARP_TILE_G_W) ix_hi = ix_min + (int32_t)WARP_TILE_G_W - 1L;
    int32_t ix_max = (ix_hi > 639L) ? 639L : ix_hi;

    int32_t iy_min = (int32_t)(sy_min >> 4);
    int32_t iy_hi  = (int32_t)(sy_max >> 4) + 1L;
    if ((iy_hi - iy_min + 1L) > (int32_t)WARP_TILE_G_H) iy_hi = iy_min + (int32_t)WARP_TILE_G_H - 1L;
    int32_t iy_max = (iy_hi > 479L) ? 479L : iy_hi;

    t->ix_min = ix_min;
    t->iy_min = iy_min;

    const int32_t x_int_end = (ix_max < 637L) ? ix_max : 637L;

    for (int32_t y = iy_min; y <= iy_max; y++)
    {
        int32_t ym  = (y > 0L)   ? (y - 1L) : 1L;
        int32_t yp  = (y < 479L) ? (y + 1L) : 478L;
        int32_t ym2 = (y > 1L)   ? (y - 2L) : (2L - y);
        int32_t yp2 = (y < 478L) ? (y + 2L) : (956L - y);

        const uint8_t *rc  = ring_rows[mod_tbl[y]];
        const uint8_t *rp  = ring_rows[mod_tbl[ym]];
        const uint8_t *rn  = ring_rows[mod_tbl[yp]];
        const uint8_t *rp2 = ring_rows[mod_tbl[ym2]];
        const uint8_t *rn2 = ring_rows[mod_tbl[yp2]];

        const uint8_t even_y  = (uint8_t)((y & 1L) == 0L);
        const uint16_t *lc    = even_y ? lr  : lb;
        const uint16_t *lgh   = even_y ? lg0 : lg1;
        const uint16_t *lgv   = even_y ? lg1 : lg0;
        uint16_t *dst_g       = t->g[y - iy_min];

        int32_t x = ix_min;
        while (x <= ix_max && x < 2L)
        {
            dst_g[x - ix_min] = warp_ha5_g_border(x, y, rc, rp, rn, rp2, rn2, lc, lgh, lgv);
            x++;
        }
        if (x <= x_int_end && (((x + y) & 1L) == 0L))
        {
            dst_g[x - ix_min] = lgh[rc[x]];
            x++;
        }
        for (; x <= x_int_end; x += 2L)
        {
            int32_t c_val = (int32_t)lc[rc[x]];
            int32_t gl    = (int32_t)lgh[rc[x - 1L]];
            int32_t gr    = (int32_t)lgh[rc[x + 1L]];
            int32_t gt    = (int32_t)lgv[rp[x]];
            int32_t gb    = (int32_t)lgv[rn[x]];
            int32_t cl2   = (int32_t)lc[rc[x - 2L]];
            int32_t cr2   = (int32_t)lc[rc[x + 2L]];
            int32_t ct2   = (int32_t)lc[rp2[x]];
            int32_t cb2   = (int32_t)lc[rn2[x]];

            int32_t lap_h = (c_val << 1) - cl2 - cr2;
            int32_t lap_v = (c_val << 1) - ct2 - cb2;
            int32_t dh    = ((gl > gr) ? (gl - gr) : (gr - gl)) + ((lap_h < 0L) ? -lap_h : lap_h);
            int32_t dv    = ((gt > gb) ? (gt - gb) : (gb - gt)) + ((lap_v < 0L) ? -lap_v : lap_v);

            int32_t gv;
            if ((dh + (dh >> 1)) < dv)
            {
                gv = (((gl + gr) << 1) + lap_h + 2L) >> 2;
            }
            else if ((dv + (dv >> 1)) < dh)
            {
                gv = (((gt + gb) << 1) + lap_v + 2L) >> 2;
            }
            else
            {
                gv = (4L * c_val + 2L * (gl + gr + gt + gb) - (cl2 + cr2 + ct2 + cb2) + 4L) >> 3;
            }
            if (gv < 0L)     gv = 0L;
            if (gv > 16383L) gv = 16383L;
            dst_g[x - ix_min] = (uint16_t)gv;

            if (x + 1L <= x_int_end)
            {
                dst_g[x + 1L - ix_min] = (uint16_t)gr;
            }
        }
        for (x = (x_int_end + 1L > ix_min) ? (x_int_end + 1L) : ix_min; x <= ix_max; x++)
        {
            dst_g[x - ix_min] = warp_ha5_g_border(x, y, rc, rp, rn, rp2, rn2, lc, lgh, lgv);
        }
        if (ix_hi > ix_max)
        {
            dst_g[ix_hi - ix_min] = dst_g[ix_max - ix_min];
        }
    }
    if (iy_hi > iy_max)
    {
        memcpy(t->g[iy_hi - iy_min], t->g[iy_max - iy_min], (size_t)(ix_hi - ix_min + 1L) * sizeof(uint16_t));
    }
}

/* 2. Zero-spill R tile precompute: (R_wb - G_wb_med4) & packed 2x2 [r_min, r_max] */
static void __attribute__((noinline, optimize("O2"))) warp_tile_precompute_r(
    warp_tile_t *t,
    uint16_t sx_min, uint16_t sx_max,
    uint16_t sy_min, uint16_t sy_max,
    const uint8_t *const *ring_rows,
    const uint8_t *mod_tbl)
{
    const uint16_t *const lg0 = s_wb_lut[0];
    const uint16_t *const lr  = s_wb_lut[1];
    const uint16_t *const lg1 = s_wb_lut[3];

    uint32_t rx_q5_min = (sx_min > 16U) ? (uint32_t)(sx_min - 16U) : 0UL;
    uint32_t rx_q5_max = (sx_max > 16U) ? (uint32_t)(sx_max - 16U) : 0UL;
    uint32_t ru_min    = rx_q5_min >> 5;
    uint32_t ru_hi     = (rx_q5_max >> 5) + 1UL;
    if (ru_min > 319UL) ru_min = 319UL;
    if ((ru_hi - ru_min + 1UL) > WARP_TILE_C_W) ru_hi = ru_min + WARP_TILE_C_W - 1UL;
    uint32_t ru_max = (ru_hi > 319UL) ? 319UL : ru_hi;

    uint32_t rv_min = (uint32_t)sy_min >> 5;
    uint32_t rv_hi  = ((uint32_t)sy_max >> 5) + 1UL;
    if (rv_min > 239UL) rv_min = 239UL;
    if ((rv_hi - rv_min + 1UL) > WARP_TILE_C_H) rv_hi = rv_min + WARP_TILE_C_H - 1UL;
    uint32_t rv_max = (rv_hi > 239UL) ? 239UL : rv_hi;

    t->ru_min = ru_min;
    t->rv_min = rv_min;

    uint16_t c_row_a[WARP_TILE_C_W];
    uint16_t c_row_b[WARP_TILE_C_W];
    uint16_t *c_prev = c_row_a;
    uint16_t *c_cur  = c_row_b;
    const uint32_t r_cols_mm = ru_hi - ru_min;

    for (uint32_t v = rv_min; v <= rv_max; v++)
    {
        int32_t y  = (int32_t)(v << 1);
        int32_t ym = (y > 0L)   ? (y - 1L) : 1L;
        int32_t yp = (y < 479L) ? (y + 1L) : 478L;
        const uint8_t *rp = ring_rows[mod_tbl[ym]];
        const uint8_t *rc = ring_rows[mod_tbl[y]];
        const uint8_t *rn = ring_rows[mod_tbl[yp]];
        int16_t *dst_dr   = t->dr[v - rv_min];

        for (uint32_t u = ru_min; u <= ru_max; u++)
        {
            int32_t x  = (int32_t)((u << 1) + 1UL);
            int32_t xp = (x < 639L) ? (x + 1L) : 638L;
            int32_t cv = (int32_t)lr[rc[x]];
            int32_t gv = median4_i32((int32_t)lg0[rc[x - 1L]], (int32_t)lg0[rc[xp]],
                                     (int32_t)lg1[rp[x]],      (int32_t)lg1[rn[x]]);
            c_cur[u - ru_min]  = (uint16_t)cv;
            dst_dr[u - ru_min] = (int16_t)(cv - gv);
        }
        if (ru_hi > ru_max)
        {
            c_cur[ru_hi - ru_min]  = c_cur[ru_max - ru_min];
            dst_dr[ru_hi - ru_min] = dst_dr[ru_max - ru_min];
        }
        if (v > rv_min)
        {
            uint32_t *dst_mm = t->r_mm[v - rv_min - 1UL];
            for (uint32_t du = 0UL; du < r_cols_mm; du++)
            {
                uint32_t c00 = c_prev[du], c10 = c_prev[du + 1UL];
                uint32_t c01 = c_cur[du],  c11 = c_cur[du + 1UL];
                uint32_t mn  = (c00 < c10) ? c00 : c10;
                uint32_t mx  = (c00 > c10) ? c00 : c10;
                if (c01 < mn) mn = c01; else if (c01 > mx) mx = c01;
                if (c11 < mn) mn = c11; else if (c11 > mx) mx = c11;
                dst_mm[du] = (mx << 16) | mn;
            }
        }
        uint16_t *tmp_p = c_prev; c_prev = c_cur; c_cur = tmp_p;
    }
    if (rv_hi > rv_max)
    {
        memcpy(t->dr[rv_hi - rv_min], t->dr[rv_max - rv_min], (size_t)(ru_hi - ru_min + 1UL) * sizeof(int16_t));
        uint32_t *dst_mm = t->r_mm[rv_hi - rv_min - 1UL];
        for (uint32_t du = 0UL; du < r_cols_mm; du++)
        {
            uint32_t c00 = c_prev[du], c10 = c_prev[du + 1UL];
            uint32_t mn  = (c00 < c10) ? c00 : c10;
            uint32_t mx  = (c00 > c10) ? c00 : c10;
            dst_mm[du] = (mx << 16) | mn;
        }
    }
}

/* 3. Zero-spill B tile precompute: (B_wb - G_wb_med4) & packed 2x2 [b_min, b_max] */
static void __attribute__((noinline, optimize("O2"))) warp_tile_precompute_b(
    warp_tile_t *t,
    uint16_t sx_min, uint16_t sx_max,
    uint16_t sy_min, uint16_t sy_max,
    const uint8_t *const *ring_rows,
    const uint8_t *mod_tbl)
{
    const uint16_t *const lg0 = s_wb_lut[0];
    const uint16_t *const lb  = s_wb_lut[2];
    const uint16_t *const lg1 = s_wb_lut[3];

    uint32_t bu_min = (uint32_t)sx_min >> 5;
    uint32_t bu_hi  = ((uint32_t)sx_max >> 5) + 1UL;
    if (bu_min > 319UL) bu_min = 319UL;
    if ((bu_hi - bu_min + 1UL) > WARP_TILE_C_W) bu_hi = bu_min + WARP_TILE_C_W - 1UL;
    uint32_t bu_max = (bu_hi > 319UL) ? 319UL : bu_hi;

    uint32_t by_q5_min = (sy_min > 16U) ? (uint32_t)(sy_min - 16U) : 0UL;
    uint32_t by_q5_max = (sy_max > 16U) ? (uint32_t)(sy_max - 16U) : 0UL;
    uint32_t bv_min    = by_q5_min >> 5;
    uint32_t bv_hi     = (by_q5_max >> 5) + 1UL;
    if (bv_min > 239UL) bv_min = 239UL;
    if ((bv_hi - bv_min + 1UL) > WARP_TILE_C_H) bv_hi = bv_min + WARP_TILE_C_H - 1UL;
    uint32_t bv_max = (bv_hi > 239UL) ? 239UL : bv_hi;

    t->bu_min = bu_min;
    t->bv_min = bv_min;

    uint16_t c_row_a[WARP_TILE_C_W];
    uint16_t c_row_b[WARP_TILE_C_W];
    uint16_t *c_prev = c_row_a;
    uint16_t *c_cur  = c_row_b;
    const uint32_t b_cols_mm = bu_hi - bu_min;

    for (uint32_t v = bv_min; v <= bv_max; v++)
    {
        int32_t y  = (int32_t)((v << 1) + 1UL);
        int32_t ym = (y > 0L)   ? (y - 1L) : 1L;
        int32_t yp = (y < 479L) ? (y + 1L) : 478L;
        const uint8_t *rp = ring_rows[mod_tbl[ym]];
        const uint8_t *rc = ring_rows[mod_tbl[y]];
        const uint8_t *rn = ring_rows[mod_tbl[yp]];
        int16_t *dst_db   = t->db[v - bv_min];

        for (uint32_t u = bu_min; u <= bu_max; u++)
        {
            int32_t x  = (int32_t)(u << 1);
            int32_t xm = (x > 0L) ? (x - 1L) : 1L;
            int32_t cv = (int32_t)lb[rc[x]];
            int32_t gv = median4_i32((int32_t)lg1[rc[xm]], (int32_t)lg1[rc[x + 1L]],
                                     (int32_t)lg0[rp[x]],  (int32_t)lg0[rn[x]]);
            c_cur[u - bu_min]  = (uint16_t)cv;
            dst_db[u - bu_min] = (int16_t)(cv - gv);
        }
        if (bu_hi > bu_max)
        {
            c_cur[bu_hi - bu_min]  = c_cur[bu_max - bu_min];
            dst_db[bu_hi - bu_min] = dst_db[bu_max - bu_min];
        }
        if (v > bv_min)
        {
            uint32_t *dst_mm = t->b_mm[v - bv_min - 1UL];
            for (uint32_t du = 0UL; du < b_cols_mm; du++)
            {
                uint32_t b00 = c_prev[du], b10 = c_prev[du + 1UL];
                uint32_t b01 = c_cur[du],  b11 = c_cur[du + 1UL];
                uint32_t mn  = (b00 < b10) ? b00 : b10;
                uint32_t mx  = (b00 > b10) ? b00 : b10;
                if (b01 < mn) mn = b01; else if (b01 > mx) mx = b01;
                if (b11 < mn) mn = b11; else if (b11 > mx) mx = b11;
                dst_mm[du] = (mx << 16) | mn;
            }
        }
        uint16_t *tmp_p = c_prev; c_prev = c_cur; c_cur = tmp_p;
    }
    if (bv_hi > bv_max)
    {
        memcpy(t->db[bv_hi - bv_min], t->db[bv_max - bv_min], (size_t)(bu_hi - bu_min + 1UL) * sizeof(int16_t));
        uint32_t *dst_mm = t->b_mm[bv_hi - bv_min - 1UL];
        for (uint32_t du = 0UL; du < b_cols_mm; du++)
        {
            uint32_t b00 = c_prev[du], b10 = c_prev[du + 1UL];
            uint32_t mn  = (b00 < b10) ? b00 : b10;
            uint32_t mx  = (b00 > b10) ? b00 : b10;
            dst_mm[du] = (mx << 16) | mn;
        }
    }
}

static void __attribute__((noinline, optimize("O2"))) warp_tile_precompute_box(
    warp_tile_t *t,
    uint16_t sx_min, uint16_t sx_max,
    uint16_t sy_min, uint16_t sy_max,
    const uint8_t *const *ring_rows,
    const uint8_t *mod_tbl)
{
    if (sx_max > (uint16_t)(639U << 4)) sx_max = (uint16_t)(639U << 4);
    if (sy_max > (uint16_t)(479U << 4)) sy_max = (uint16_t)(479U << 4);
    if (sx_min > sx_max) sx_min = sx_max;
    if (sy_min > sy_max) sy_min = sy_max;

    /* Couple defensive tile capacity bounds back into sx_max/sy_max so G/R/B tiles are strictly in-bounds */
    uint32_t cap_sx = (((uint32_t)(sx_min >> 4) + (WARP_TILE_G_W - 2UL)) << 4) | 15UL;
    uint32_t cap_sy = (((uint32_t)(sy_min >> 4) + (WARP_TILE_G_H - 2UL)) << 4) | 15UL;
    if ((uint32_t)sx_max > cap_sx) sx_max = (uint16_t)cap_sx;
    if ((uint32_t)sy_max > cap_sy) sy_max = (uint16_t)cap_sy;

    warp_tile_precompute_g(t, sx_min, sx_max, sy_min, sy_max, ring_rows, mod_tbl);
    warp_tile_precompute_r(t, sx_min, sx_max, sy_min, sy_max, ring_rows, mod_tbl);
    warp_tile_precompute_b(t, sx_min, sx_max, sy_min, sy_max, ring_rows, mod_tbl);
}

/* Branchless 3-mul bilinear lookup with 32-bit packed halfword loads + shared-stride [min, max] clamp */
static inline __attribute__((always_inline)) void warp_tile_sample_wb12_ex(
    const warp_tile_t *t,
    uint16_t sx_q4, uint16_t sy_q4, uint8_t interior,
    uint16_t *out_r, uint16_t *out_g, uint16_t *out_b)
{
    /* 1. Full-res white-balanced Green bilinear (3-mul algebraic identity, packed 32-bit pair loads) */
    uint32_t gx0 = (uint32_t)((int32_t)(sx_q4 >> 4) - t->ix_min);
    uint32_t fx  = (uint32_t)(sx_q4 & 15U);
    uint32_t gy0 = (uint32_t)((int32_t)(sy_q4 >> 4) - t->iy_min);
    uint32_t fy  = (uint32_t)(sy_q4 & 15U);

    const uint16_t *gr0 = t->g[gy0] + gx0;
    const uint16_t *gr1 = gr0 + WARP_TILE_G_W;
    int32_t g00, g10, g01, g11;
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    uint32_t gp0, gp1;
    memcpy(&gp0, gr0, 4U);
    memcpy(&gp1, gr1, 4U);
    g00 = (int32_t)(gp0 & 0xFFFFUL); g10 = (int32_t)(gp0 >> 16);
    g01 = (int32_t)(gp1 & 0xFFFFUL); g11 = (int32_t)(gp1 >> 16);
#else
    g00 = (int32_t)gr0[0]; g10 = (int32_t)gr0[1];
    g01 = (int32_t)gr1[0]; g11 = (int32_t)gr1[1];
#endif
    int32_t g_top = (g00 << 4) + (int32_t)fx * (g10 - g00);
    int32_t g_bot = (g01 << 4) + (int32_t)fx * (g11 - g01);
    int32_t g12   = ((g_top << 4) + (int32_t)fy * (g_bot - g_top) + 128L) >> 8;

    /* 2. Bilinear (R_wb - G_wb) + shared-index 32-bit packed [r_min, r_max] clamp */
    uint32_t rx_q5 = interior ? (uint32_t)(sx_q4 - 16U)
                              : ((sx_q4 > 16U) ? (uint32_t)(sx_q4 - 16U) : 0UL);
    uint32_t rx0   = (rx_q5 >> 5) - t->ru_min;
    uint32_t rfx   = rx_q5 & 31UL;
    uint32_t ry0   = ((uint32_t)sy_q4 >> 5) - t->rv_min;
    uint32_t rfy   = (uint32_t)sy_q4 & 31UL;
    uint32_t r_idx = ry0 * WARP_TILE_C_W + rx0;

    const int16_t *drr0 = &t->dr[0][0] + r_idx;
    const int16_t *drr1 = drr0 + WARP_TILE_C_W;
    int32_t dr00, dr10, dr01, dr11;
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    uint32_t rp0, rp1;
    memcpy(&rp0, drr0, 4U);
    memcpy(&rp1, drr1, 4U);
    dr00 = (int32_t)(int16_t)(rp0 & 0xFFFFUL); dr10 = (int32_t)(int16_t)(rp0 >> 16);
    dr01 = (int32_t)(int16_t)(rp1 & 0xFFFFUL); dr11 = (int32_t)(int16_t)(rp1 >> 16);
#else
    dr00 = (int32_t)drr0[0]; dr10 = (int32_t)drr0[1];
    dr01 = (int32_t)drr1[0]; dr11 = (int32_t)drr1[1];
#endif
    int32_t dt_r = dr00 * 32L + (int32_t)rfx * (dr10 - dr00);
    int32_t db_r = dr01 * 32L + (int32_t)rfx * (dr11 - dr01);
    int32_t r12  = g12 + ((dt_r * 32L + (int32_t)rfy * (db_r - dt_r) + 512L) >> 10);

    uint32_t rmm   = (&t->r_mm[0][0])[r_idx];
    int32_t  r_min = (int32_t)(rmm & 0xFFFFUL);
    int32_t  r_max = (int32_t)(rmm >> 16);
    if (r12 < r_min) r12 = r_min; else if (r12 > r_max) r12 = r_max;

    /* 3. Bilinear (B_wb - G_wb) + shared-index 32-bit packed [b_min, b_max] clamp */
    uint32_t bx0   = ((uint32_t)sx_q4 >> 5) - t->bu_min;
    uint32_t bfx   = (uint32_t)sx_q4 & 31UL;
    uint32_t by_q5 = interior ? (uint32_t)(sy_q4 - 16U)
                              : ((sy_q4 > 16U) ? (uint32_t)(sy_q4 - 16U) : 0UL);
    uint32_t by0   = (by_q5 >> 5) - t->bv_min;
    uint32_t bfy   = by_q5 & 31UL;
    uint32_t b_idx = by0 * WARP_TILE_C_W + bx0;

    const int16_t *dbr0 = &t->db[0][0] + b_idx;
    const int16_t *dbr1 = dbr0 + WARP_TILE_C_W;
    int32_t db00, db10, db01, db11;
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
    uint32_t bp0, bp1;
    memcpy(&bp0, dbr0, 4U);
    memcpy(&bp1, dbr1, 4U);
    db00 = (int32_t)(int16_t)(bp0 & 0xFFFFUL); db10 = (int32_t)(int16_t)(bp0 >> 16);
    db01 = (int32_t)(int16_t)(bp1 & 0xFFFFUL); db11 = (int32_t)(int16_t)(bp1 >> 16);
#else
    db00 = (int32_t)dbr0[0]; db10 = (int32_t)dbr0[1];
    db01 = (int32_t)dbr1[0]; db11 = (int32_t)dbr1[1];
#endif
    int32_t dt_b = db00 * 32L + (int32_t)bfx * (db10 - db00);
    int32_t db_b = db01 * 32L + (int32_t)bfx * (db11 - db01);
    int32_t b12  = g12 + ((dt_b * 32L + (int32_t)bfy * (db_b - dt_b) + 512L) >> 10);

    uint32_t bmm   = (&t->b_mm[0][0])[b_idx];
    int32_t  b_min = (int32_t)(bmm & 0xFFFFUL);
    int32_t  b_max = (int32_t)(bmm >> 16);
    if (b12 < b_min) b12 = b_min; else if (b12 > b_max) b12 = b_max;

    *out_r = (uint16_t)r12;
    *out_g = (uint16_t)g12;
    *out_b = (uint16_t)b12;
}

static inline __attribute__((always_inline)) void warp_tile_sample_wb12(
    const warp_tile_t *t,
    uint16_t sx_q4, uint16_t sy_q4,
    uint16_t *out_r, uint16_t *out_g, uint16_t *out_b)
{
    warp_tile_sample_wb12_ex(t, sx_q4, sy_q4, 0U, out_r, out_g, out_b);
}

/* ---------------- Pure-Integer Fast High-ISO 3-Stage NR (0 B .bss, Warped + Unwarped) ---------------- */
typedef struct
{
    uint16_t lvl;           /* 0 (ISO<=200/OFF) .. 64 (400) .. 128 (800) .. 192 (1600) .. 256 (3200) */
    uint8_t  raw_imp_thr;   /* Stage 1 8-bit Gamma-domain hot/cold pixel threshold (0 = OFF) */
    uint8_t  use_bilin_nr;  /* Keep 0 so Malvar 5x5 acuity is preserved across all ISOs */
    uint8_t  has_luma_nr;   /* 1 at ISO >= 400: run Stage 2B light edge-preserving luma NR */
    uint16_t dct_tau_y;     /* Stage 3 DCT AC firm-shrinkage tau for Y (8x FDCT scale) */
    uint16_t dct_tau_c;     /* Stage 3 DCT AC firm-shrinkage tau for Cb/Cr (8x FDCT scale) */
    uint16_t usm_gain_q8;   /* Capture sharpening 3x3 Gaussian USM amount (Q8: 256 = 1.0x) */
    uint8_t  usm_coring;    /* Noise deadzone so flat skies/shadows are never sharpened */
    uint8_t  usm_max_boost; /* Halo overshoot clamp (luma levels) */
    uint8_t  w_c1[64];      /* Chroma Pass-H inner tap (±1) LUT [0..14] for denom 64 (>> 6) */
    uint8_t  w_c2[64];      /* Chroma Pass-H outer tap (±2) LUT [0..10] for denom 64 (>> 6) */
    uint8_t  w_cv[64];      /* Chroma Pass-V 3-tap (±1) LUT [0..22] for denom 64 (>> 6) */
    uint8_t  w_y_mid[64];   /* Luma midtone tap (±1) LUT [0..3] for denom 16 (>> 4) */
    uint8_t  w_y_sh[64];    /* Luma shadow  tap (±1) LUT [0..3] for denom 16 (>> 4) */
} nr_params_t;

typedef struct
{
    int8_t prev_bot_y[JPEG_W];
    int8_t prev_bot_cb[JPEG_W / 2U];
    int8_t prev_bot_cr[JPEG_W / 2U];
    int8_t prev_bot_yh[JPEG_W / 2U];
    int8_t prev_right_y[8];
    int8_t usm_right_y[8];
    int8_t usm_prev_tl;
    int8_t prev_right_cb[8][2];
    int8_t prev_right_cr[8][2];
    int8_t prev_right_yh[8][2];
} nr_border_t;

static void nr_init_usm(nr_params_t *nr, uint16_t iso, uint8_t warped)
{
    /* Cored, halo-clamped capture sharpening to recover Bayer + lens + warp MTF roll-off */
    uint16_t base_gain = warped ? 304U : 208U;
    uint16_t min_gain  = warped ? 176U : 128U;
    uint32_t t         = 0UL;
    if (iso > 200U)
    {
        t = (iso >= 1600U) ? 256UL : (((uint32_t)(iso - 200U) * 256UL) / 1400UL);
    }
    nr->usm_gain_q8   = (uint16_t)(base_gain - (((uint32_t)(base_gain - min_gain) * t) >> 8));
    nr->usm_coring    = (iso <= 200U) ? 2U : ((iso <= 400U) ? 3U : ((iso <= 800U) ? 4U : 5U));
    nr->usm_max_boost = 22U;
}

static void nr_init_params(nr_params_t *nr, uint8_t enable, uint16_t iso, uint8_t warped)
{
    memset(nr, 0, sizeof(*nr));
    nr_init_usm(nr, iso, warped);
    if (!enable || iso <= 200U)
    {
        return;
    }

    uint32_t lvl;
    if (iso <= 400U)
    {
        lvl = ((uint32_t)(iso - 200U) * 64UL) / 200UL;
    }
    else if (iso <= 800U)
    {
        lvl = 64UL + ((uint32_t)(iso - 400U) * 64UL) / 400UL;
    }
    else if (iso <= 1600U)
    {
        lvl = 128UL + ((uint32_t)(iso - 800U) * 64UL) / 800UL;
    }
    else if (iso <= 3200U)
    {
        lvl = 192UL + ((uint32_t)(iso - 1600U) * 64UL) / 1600UL;
    }
    else
    {
        lvl = 256UL;
    }
    if (lvl == 0UL)
    {
        return;
    }

    nr->lvl = (uint16_t)lvl;

    /* Stage 1: 8-bit Gamma-domain hot/cold pixel despeckle (keep Malvar 5x5 active across all ISOs) */
    if (lvl >= 64UL)
    {
        nr->raw_imp_thr = (uint8_t)(28UL - ((lvl * 10UL) >> 8)); /* 26@400, 23@800, 21@1600, 18@3200 */
    }

    /* Stage 2A Chroma Joint-Bilateral LUTs: 5-tap Pass H + 3-tap Pass V (matching smoothing power) */
    uint32_t sc = 12UL + ((lvl * 44UL) >> 8); /* 23@400, 34@800, 45@1600, 56@3200 */
    for (uint32_t e = 0UL; e < sc && e < 64UL; e++)
    {
        uint32_t rem = sc - e;
        uint32_t w1  = (14UL * rem + (sc >> 1)) / sc;
        uint32_t w2  = (10UL * rem + (sc >> 1)) / sc;
        uint32_t wv  = w1 + w2;
        if (wv > 22UL) wv = 22UL;
        nr->w_c1[e] = (uint8_t)w1;
        nr->w_c2[e] = (uint8_t)w2;
        nr->w_cv[e] = (uint8_t)wv;
    }

    /* At ISO >= 800 with high-ISO NR enabled, skip capture USM (avoids boosting grain & saves ~167 ms) */
    if (iso >= 800U)
    {
        nr->usm_gain_q8 = 0U;
    }

    /* Stage 2B Luma Edge-Preserving Bilateral: tight threshold so fine hair/texture is never smeared */
    if (lvl >= 64UL)
    {
        nr->has_luma_nr = 1U;
        uint32_t sy    = 4UL + ((lvl * 14UL) >> 8); /* 7@400, 11@800, 14@1600, 18@3200 */
        uint32_t sy_sh = (sy * 5UL) >> 2;           /* 1.25x wider in dark shadows (Y < -48) */
        for (uint32_t d = 0UL; d < sy && d < 64UL; d++)
        {
            nr->w_y_mid[d] = (uint8_t)((3UL * (sy - d) + (sy >> 1)) / sy); /* max [3,10,3]/16 */
        }
        for (uint32_t d = 0UL; d < sy_sh && d < 64UL; d++)
        {
            nr->w_y_sh[d] = (uint8_t)((3UL * (sy_sh - d) + (sy_sh >> 1)) / sy_sh);
        }
    }

    /* Stage 3 DCT AC Firm Shrinkage: strong on chroma, very gentle on luma to preserve micro-texture */
    if (lvl >= 64UL)
    {
        nr->dct_tau_c = (uint16_t)((lvl * 80UL) >> 8); /* 20@400, 40@800, 60@1600, 80@3200 */
        if (lvl > 64UL)
        {
            nr->dct_tau_y = (uint16_t)(((lvl - 64UL) * 16UL) >> 8); /* 0@400, 4@800, 8@1600, 12@3200 */
        }
    }
}

static inline __attribute__((always_inline)) int32_t abs_i32(int32_t v)
{
    return (v >= 0) ? v : -v;
}

static inline __attribute__((always_inline)) int8_t clamp_i8(int32_t v)
{
    if (v < -128) return -128;
    if (v >  127) return  127;
    return (int8_t)v;
}

/* Fast 8-bit Gamma-domain isolated hot/cold pixel rejection (4 same-color neighbors, ~6 cyc/px) */
static inline __attribute__((always_inline)) uint8_t bayer_despeckle_u8(uint8_t c,
                                                                        uint8_t n0, uint8_t n1,
                                                                        uint8_t n2, uint8_t n3,
                                                                        uint8_t thr)
{
    uint8_t lo = n0, hi = n0;
    if (n1 < lo) lo = n1;
    if (n1 > hi) hi = n1;
    if (n2 < lo) lo = n2;
    if (n2 > hi) hi = n2;
    if (n3 < lo) lo = n3;
    if (n3 > hi) hi = n3;

    if (__builtin_expect((int32_t)c > ((int32_t)hi + (int32_t)thr) ||
                         (int32_t)c < ((int32_t)lo - (int32_t)thr), 0))
    {
        return (uint8_t)(((uint32_t)n0 + n1 + n2 + n3 + 2UL) >> 2);
    }
    return c;
}

/* Compact zero-spill 5-tap joint-bilateral chroma Pass-H kernel (fast path skips per-tap is_sh branch) */
static void __attribute__((noinline, optimize("O2"))) chroma_nr_filter_line8_h5(
    const int8_t lcb[12], const int8_t lcr[12], const int8_t lyh[12],
    const nr_params_t *nr,
    int8_t out_cb[8], int8_t out_cr[8])
{
    const uint8_t *const wc1 = nr->w_c1;
    const uint8_t *const wc2 = nr->w_c2;

    uint8_t any_sh = 0U;
    for (uint32_t i = 2UL; i < 10UL; i++)
    {
        if (lyh[i] < -48) { any_sh = 1U; break; }
    }

#define CHROMA_TAP_NOSH(idx, wlut) do { \
        int32_t _dcb = (int32_t)lcb[idx] - c0; \
        int32_t _dcr = (int32_t)lcr[idx] - r0; \
        uint32_t _dy = (uint32_t)abs_i32((int32_t)lyh[idx] - y0); \
        uint32_t _dc = ((uint32_t)abs_i32(_dcb) + (uint32_t)abs_i32(_dcr)) >> 1; \
        uint32_t _e  = _dy + (_dy >> 1) + _dc; \
        if (_e < 64UL) { \
            int32_t _w = (int32_t)(wlut)[_e]; \
            acc_cb += _w * _dcb; \
            acc_cr += _w * _dcr; \
        } \
    } while (0)

    if (__builtin_expect(any_sh == 0U, 1))
    {
        for (uint32_t i = 0UL; i < 8UL; i++)
        {
            int32_t c0     = lcb[i + 2UL];
            int32_t r0     = lcr[i + 2UL];
            int32_t y0     = lyh[i + 2UL];
            int32_t acc_cb = 32L;
            int32_t acc_cr = 32L;
            CHROMA_TAP_NOSH(i,       wc2);
            CHROMA_TAP_NOSH(i + 1UL, wc1);
            CHROMA_TAP_NOSH(i + 3UL, wc1);
            CHROMA_TAP_NOSH(i + 4UL, wc2);
            out_cb[i] = (int8_t)(c0 + (acc_cb >> 6));
            out_cr[i] = (int8_t)(r0 + (acc_cr >> 6));
        }
        return;
    }
#undef CHROMA_TAP_NOSH

#define CHROMA_TAP_SH(idx, wlut) do { \
        int32_t _dcb = (int32_t)lcb[idx] - c0; \
        int32_t _dcr = (int32_t)lcr[idx] - r0; \
        uint32_t _dy = (uint32_t)abs_i32((int32_t)lyh[idx] - y0); \
        uint32_t _dc = ((uint32_t)abs_i32(_dcb) + (uint32_t)abs_i32(_dcr)) >> 1; \
        if (is_sh) _dc = (_dc + (_dc << 1)) >> 2; \
        uint32_t _e  = _dy + (_dy >> 1) + _dc; \
        if (_e < 64UL) { \
            int32_t _w = (int32_t)(wlut)[_e]; \
            acc_cb += _w * _dcb; \
            acc_cr += _w * _dcr; \
        } \
    } while (0)

    for (uint32_t i = 0UL; i < 8UL; i++)
    {
        int32_t c0     = lcb[i + 2UL];
        int32_t r0     = lcr[i + 2UL];
        int32_t y0     = lyh[i + 2UL];
        uint8_t is_sh  = (y0 < -48L) ? 1U : 0U;
        int32_t acc_cb = 32L;
        int32_t acc_cr = 32L;
        CHROMA_TAP_SH(i,       wc2);
        CHROMA_TAP_SH(i + 1UL, wc1);
        CHROMA_TAP_SH(i + 3UL, wc1);
        CHROMA_TAP_SH(i + 4UL, wc2);
        out_cb[i] = (int8_t)(c0 + (acc_cb >> 6));
        out_cr[i] = (int8_t)(r0 + (acc_cr >> 6));
    }
#undef CHROMA_TAP_SH
}

/* Compact zero-spill 3-tap joint-bilateral chroma Pass-V kernel for 4:2:2 (2 taps vs 4, halves Pass-V work) */
static void __attribute__((noinline, optimize("O2"))) chroma_nr_filter_line8_v3(
    const int8_t lcb[10], const int8_t lcr[10], const int8_t lyh[10],
    const nr_params_t *nr,
    int8_t *out_cb, int8_t *out_cr)
{
    const uint8_t *const wcv = nr->w_cv;

    uint8_t any_sh = 0U;
    for (uint32_t i = 1UL; i < 9UL; i++)
    {
        if (lyh[i] < -48) { any_sh = 1U; break; }
    }

#define CHROMA_V3_NOSH(idx) do { \
        int32_t _dcb = (int32_t)lcb[idx] - c0; \
        int32_t _dcr = (int32_t)lcr[idx] - r0; \
        uint32_t _dy = (uint32_t)abs_i32((int32_t)lyh[idx] - y0); \
        uint32_t _dc = ((uint32_t)abs_i32(_dcb) + (uint32_t)abs_i32(_dcr)) >> 1; \
        uint32_t _e  = _dy + (_dy >> 1) + _dc; \
        if (_e < 64UL) { \
            int32_t _w = (int32_t)wcv[_e]; \
            acc_cb += _w * _dcb; \
            acc_cr += _w * _dcr; \
        } \
    } while (0)

    if (__builtin_expect(any_sh == 0U, 1))
    {
        for (uint32_t i = 0UL; i < 8UL; i++)
        {
            int32_t c0     = lcb[i + 1UL];
            int32_t r0     = lcr[i + 1UL];
            int32_t y0     = lyh[i + 1UL];
            int32_t acc_cb = 32L;
            int32_t acc_cr = 32L;
            CHROMA_V3_NOSH(i);
            CHROMA_V3_NOSH(i + 2UL);
            *out_cb = (int8_t)(c0 + (acc_cb >> 6));
            *out_cr = (int8_t)(r0 + (acc_cr >> 6));
            out_cb += 8;
            out_cr += 8;
        }
        return;
    }
#undef CHROMA_V3_NOSH

#define CHROMA_V3_SH(idx) do { \
        int32_t _dcb = (int32_t)lcb[idx] - c0; \
        int32_t _dcr = (int32_t)lcr[idx] - r0; \
        uint32_t _dy = (uint32_t)abs_i32((int32_t)lyh[idx] - y0); \
        uint32_t _dc = ((uint32_t)abs_i32(_dcb) + (uint32_t)abs_i32(_dcr)) >> 1; \
        if (is_sh) _dc = (_dc + (_dc << 1)) >> 2; \
        uint32_t _e  = _dy + (_dy >> 1) + _dc; \
        if (_e < 64UL) { \
            int32_t _w = (int32_t)wcv[_e]; \
            acc_cb += _w * _dcb; \
            acc_cr += _w * _dcr; \
        } \
    } while (0)

    for (uint32_t i = 0UL; i < 8UL; i++)
    {
        int32_t c0     = lcb[i + 1UL];
        int32_t r0     = lcr[i + 1UL];
        int32_t y0     = lyh[i + 1UL];
        uint8_t is_sh  = (y0 < -48L) ? 1U : 0U;
        int32_t acc_cb = 32L;
        int32_t acc_cr = 32L;
        CHROMA_V3_SH(i);
        CHROMA_V3_SH(i + 2UL);
        *out_cb = (int8_t)(c0 + (acc_cb >> 6));
        *out_cr = (int8_t)(r0 + (acc_cr >> 6));
        out_cb += 8;
        out_cr += 8;
    }
#undef CHROMA_V3_SH
}

/* Stage 2A: Zero-division fixed-denom (>> 6) 5x3 separable Joint-Bilateral Chroma NR for 4:2:2 */
static void __attribute__((noinline, optimize("O2"))) jpeg_nr_chroma_mcu(
    const nr_params_t *nr,
    nr_border_t *brd,
    uint8_t mcu_x, uint8_t mcu_y,
    const int8_t y_mcu[8][16],
    int8_t cb_mcu[8][8],
    int8_t cr_mcu[8][8])
{
    /* 4:2:2 guide luma: horizontal 2:1 average at full vertical resolution */
    int8_t yh_mcu[8][8];
    for (uint8_t cy = 0U; cy < 8U; cy++)
    {
        const int8_t *r0 = y_mcu[cy];
        int8_t       *dy = yh_mcu[cy];
        for (uint8_t cx = 0U; cx < 8U; cx++)
        {
            uint8_t x2 = (uint8_t)(cx << 1);
            dy[cx] = (int8_t)(((int32_t)r0[x2] + r0[x2 + 1U] + 1L) >> 1);
        }
    }

    int8_t cb_h[8][8], cr_h[8][8];
    int8_t line_cb[12], line_cr[12], line_yh[12]; /* Pass H: [-2..-1 | 0..7 | +8..+9]; Pass V: [-1 | 0..7 | +8] */

    /* Pass H (5-tap across 320 chroma cols) */
    for (uint8_t cy = 0U; cy < 8U; cy++)
    {
        if (mcu_x > 0U)
        {
            line_cb[0] = brd->prev_right_cb[cy][0]; line_cb[1] = brd->prev_right_cb[cy][1];
            line_cr[0] = brd->prev_right_cr[cy][0]; line_cr[1] = brd->prev_right_cr[cy][1];
            line_yh[0] = brd->prev_right_yh[cy][0]; line_yh[1] = brd->prev_right_yh[cy][1];
        }
        else
        {
            line_cb[0] = cb_mcu[cy][0]; line_cb[1] = cb_mcu[cy][0];
            line_cr[0] = cr_mcu[cy][0]; line_cr[1] = cr_mcu[cy][0];
            line_yh[0] = yh_mcu[cy][0]; line_yh[1] = yh_mcu[cy][0];
        }
        memcpy(&line_cb[2], cb_mcu[cy], 8U);
        memcpy(&line_cr[2], cr_mcu[cy], 8U);
        memcpy(&line_yh[2], yh_mcu[cy], 8U);
        line_cb[10] = cb_mcu[cy][7]; line_cb[11] = cb_mcu[cy][7];
        line_cr[10] = cr_mcu[cy][7]; line_cr[11] = cr_mcu[cy][7];
        line_yh[10] = yh_mcu[cy][7]; line_yh[11] = yh_mcu[cy][7];

        brd->prev_right_cb[cy][0] = cb_mcu[cy][6]; brd->prev_right_cb[cy][1] = cb_mcu[cy][7];
        brd->prev_right_cr[cy][0] = cr_mcu[cy][6]; brd->prev_right_cr[cy][1] = cr_mcu[cy][7];
        brd->prev_right_yh[cy][0] = yh_mcu[cy][6]; brd->prev_right_yh[cy][1] = yh_mcu[cy][7];

        chroma_nr_filter_line8_h5(line_cb, line_cr, line_yh, nr, cb_h[cy], cr_h[cy]);
    }

    /* Pass V (3-tap across 480 chroma rows) */
    const uint16_t cx0 = (uint16_t)mcu_x * 8U;
    for (uint8_t cx = 0U; cx < 8U; cx++)
    {
        uint16_t gx = (uint16_t)(cx0 + cx);
        if (mcu_y > 0U)
        {
            line_cb[0] = brd->prev_bot_cb[gx];
            line_cr[0] = brd->prev_bot_cr[gx];
            line_yh[0] = brd->prev_bot_yh[gx];
        }
        else
        {
            line_cb[0] = cb_h[0][cx];
            line_cr[0] = cr_h[0][cx];
            line_yh[0] = yh_mcu[0][cx];
        }
        for (uint8_t cy = 0U; cy < 8U; cy++)
        {
            line_cb[cy + 1U] = cb_h[cy][cx];
            line_cr[cy + 1U] = cr_h[cy][cx];
            line_yh[cy + 1U] = yh_mcu[cy][cx];
        }
        line_cb[9] = cb_h[7][cx];
        line_cr[9] = cr_h[7][cx];
        line_yh[9] = yh_mcu[7][cx];

        brd->prev_bot_cb[gx] = cb_h[7][cx];
        brd->prev_bot_cr[gx] = cr_h[7][cx];
        brd->prev_bot_yh[gx] = yh_mcu[7][cx];

        chroma_nr_filter_line8_v3(line_cb, line_cr, line_yh, nr, &cb_mcu[0][cx], &cr_mcu[0][cx]);
    }
}

/* Stage 2B: Zero-division fixed-denom (>> 4) sliding 3-tap separable Luma NR for 16x8 MCU */
static void __attribute__((noinline, optimize("O2"))) jpeg_nr_luma_mcu(
    const nr_params_t *nr,
    nr_border_t *brd,
    uint8_t mcu_x, uint8_t mcu_y,
    int8_t y_mcu[8][16])
{
    const uint8_t *const w_mid = nr->w_y_mid;
    const uint8_t *const w_sh  = nr->w_y_sh;
    int8_t y_h[8][16];

    /* Pass H (sliding register window: 1 load & 1 abs per pixel, zero memcpy) */
    for (uint8_t dy = 0U; dy < 8U; dy++)
    {
        const int8_t *src = y_mcu[dy];
        int8_t       *dst = y_h[dy];
        int32_t  p1  = (int32_t)src[0];
        int32_t  p0  = (mcu_x > 0U) ? (int32_t)brd->prev_right_y[dy] : p1;
        brd->prev_right_y[dy] = src[15];

        int32_t  dl  = p0 - p1;
        uint32_t al  = (uint32_t)((dl < 0L) ? -dl : dl);
        for (uint8_t dx = 0U; dx < 15U; dx++)
        {
            int32_t  p2  = (int32_t)src[dx + 1U];
            int32_t  dr  = p2 - p1;
            uint32_t ar  = (uint32_t)((dr < 0L) ? -dr : dr);
            const uint8_t *wl = (p1 < -48L) ? w_sh : w_mid;
            int32_t  acc = 8L;
            if (al < 64UL) acc += (int32_t)wl[al] * dl;
            if (ar < 64UL) acc += (int32_t)wl[ar] * dr;
            dst[dx] = (int8_t)(p1 + (acc >> 4));
            p1 = p2;
            dl = -dr;
            al = ar;
        }
        /* dx == 15: right border duplicates p1, so dr == 0 */
        {
            const uint8_t *wl = (p1 < -48L) ? w_sh : w_mid;
            int32_t  acc = 8L;
            if (al < 64UL) acc += (int32_t)wl[al] * dl;
            dst[15] = (int8_t)(p1 + (acc >> 4));
        }
    }

    /* Pass V (sliding register window strided directly over y_h, zero column copies) */
    const uint16_t x0 = (uint16_t)mcu_x * 16U;
    for (uint8_t dx = 0U; dx < 16U; dx++)
    {
        uint16_t      gx  = (uint16_t)(x0 + dx);
        const int8_t *col = &y_h[0][dx];
        int8_t       *dst = &y_mcu[0][dx];
        int32_t  p1  = (int32_t)col[0];
        int32_t  p0  = (mcu_y > 0U) ? (int32_t)brd->prev_bot_y[gx] : p1;
        brd->prev_bot_y[gx] = col[7U * 16U];

        int32_t  du  = p0 - p1;
        uint32_t au  = (uint32_t)((du < 0L) ? -du : du);
        for (uint8_t dy = 0U; dy < 7U; dy++)
        {
            int32_t  p2  = (int32_t)col[(dy + 1U) * 16U];
            int32_t  dd  = p2 - p1;
            uint32_t ad  = (uint32_t)((dd < 0L) ? -dd : dd);
            const uint8_t *wl = (p1 < -48L) ? w_sh : w_mid;
            int32_t  acc = 8L;
            if (au < 64UL) acc += (int32_t)wl[au] * du;
            if (ad < 64UL) acc += (int32_t)wl[ad] * dd;
            dst[dy * 16U] = (int8_t)(p1 + (acc >> 4));
            p1 = p2;
            du = -dd;
            au = ad;
        }
        /* dy == 7: bottom border duplicates p1, so dd == 0 */
        {
            const uint8_t *wl = (p1 < -48L) ? w_sh : w_mid;
            int32_t  acc = 8L;
            if (au < 64UL) acc += (int32_t)wl[au] * du;
            dst[7U * 16U] = (int8_t)(p1 + (acc >> 4));
        }
    }
}

/* Cored, halo-clamped separable 3x3 Gaussian Luma USM for 16x8 MCU (3 loads/px sliding column sums) */
static void __attribute__((noinline, optimize("O2"))) jpeg_usm_luma_mcu(
    const nr_params_t *nr,
    nr_border_t *brd,
    uint8_t mcu_x, uint8_t mcu_y,
    int8_t y_mcu[8][16])
{
    const uint16_t x0        = (uint16_t)mcu_x * 16U;
    const int32_t  gain_q8   = (int32_t)nr->usm_gain_q8;
    const int32_t  coring    = (int32_t)nr->usm_coring;
    const int32_t  neg_cor   = -coring;
    const int32_t  max_boost = (int32_t)nr->usm_max_boost;
    int8_t ys[10][18];

    if (mcu_y > 0U)
    {
        memcpy(&ys[0][1], &s_usm_bot_y[x0], 16U);
        ys[0][0]  = (mcu_x > 0U) ? brd->usm_prev_tl : ys[0][1];
        ys[0][17] = (x0 + 16U < JPEG_W) ? s_usm_bot_y[x0 + 16U] : ys[0][16];
    }
    else
    {
        memcpy(&ys[0][1], y_mcu[0], 16U);
        ys[0][0]  = (mcu_x > 0U) ? brd->usm_right_y[0] : ys[0][1];
        ys[0][17] = ys[0][16];
    }
    brd->usm_prev_tl = ys[0][16];

    for (uint8_t dy = 0U; dy < 8U; dy++)
    {
        ys[dy + 1U][0] = (mcu_x > 0U) ? brd->usm_right_y[dy] : y_mcu[dy][0];
        memcpy(&ys[dy + 1U][1], y_mcu[dy], 16U);
        ys[dy + 1U][17] = y_mcu[dy][15];
        brd->usm_right_y[dy] = y_mcu[dy][15];
    }
    memcpy(ys[9], ys[8], 18U);
    memcpy(&s_usm_bot_y[x0], y_mcu[7], 16U);

    for (uint8_t dy = 0U; dy < 8U; dy++)
    {
        const int8_t *ru = ys[dy];
        const int8_t *rc = ys[dy + 1U];
        const int8_t *rd = ys[dy + 2U];
        int8_t *dst      = y_mcu[dy];

        int32_t c_cur  = (int32_t)rc[1];
        int32_t s_prev = (int32_t)ru[0] + (int32_t)rc[0] * 2L + (int32_t)rd[0];
        int32_t s_cur  = (int32_t)ru[1] + c_cur * 2L          + (int32_t)rd[1];

        for (uint8_t dx = 0U; dx < 16U; dx++)
        {
            int32_t c_nxt = (int32_t)rc[dx + 2U];
            int32_t s_nxt = (int32_t)ru[dx + 2U] + c_nxt * 2L + (int32_t)rd[dx + 2U];
            int32_t blur  = (s_prev + s_cur * 2L + s_nxt + 8L) >> 4;
            int32_t hp    = c_cur - blur;
            if (hp > coring)
            {
                int32_t boost = ((hp - coring) * gain_q8 + 128L) >> 8;
                if (c_cur < -80L) boost >>= 1;
                if (boost > max_boost) boost = max_boost;
                int32_t out = c_cur + boost;
                dst[dx] = (out > 127L) ? 127 : (int8_t)out;
            }
            else if (hp < neg_cor)
            {
                int32_t boost = ((-hp - coring) * gain_q8 + 128L) >> 8;
                if (c_cur < -80L) boost >>= 1;
                if (boost > max_boost) boost = max_boost;
                int32_t out = c_cur - boost;
                dst[dx] = (out < -128L) ? -128 : (int8_t)out;
            }
            s_prev = s_cur;
            s_cur  = s_nxt;
            c_cur  = c_nxt;
        }
    }
}

static void jpeg_nr_and_encode_mcu(jstream_t *js,
                                   const nr_params_t *nr,
                                   nr_border_t *brd,
                                   uint8_t mcu_x, uint8_t mcu_y,
                                   int8_t y_mcu[8][16],
                                   int8_t cb_mcu[8][8],
                                   int8_t cr_mcu[8][8],
                                   int32_t *prev_dc_y,
                                   int32_t *prev_dc_cb,
                                   int32_t *prev_dc_cr)
{
    if (nr->lvl != 0U)
    {
        jpeg_nr_chroma_mcu(nr, brd, mcu_x, mcu_y, y_mcu, cb_mcu, cr_mcu);
        if (nr->has_luma_nr)
        {
            jpeg_nr_luma_mcu(nr, brd, mcu_x, mcu_y, y_mcu);
        }
    }
    if (nr->usm_gain_q8 != 0U)
    {
        jpeg_usm_luma_mcu(nr, brd, mcu_x, mcu_y, y_mcu);
    }

    /* Encode 2 Y blocks + 1 Cb + 1 Cr (YCbCr 4:2:2 16x8 MCU) directly from int8_t MCU buffers */
    encode_block_i8(js, &y_mcu[0][0], 16UL, s_qrecip_y_zz, s_qhalf_y_zz, &s_huff_dc_lum, &s_huff_ac_lum,
                    prev_dc_y, nr->dct_tau_y);
    encode_block_i8(js, &y_mcu[0][8], 16UL, s_qrecip_y_zz, s_qhalf_y_zz, &s_huff_dc_lum, &s_huff_ac_lum,
                    prev_dc_y, nr->dct_tau_y);
    encode_block_i8(js, &cb_mcu[0][0], 8UL, s_qrecip_c_zz, s_qhalf_c_zz, &s_huff_dc_chr, &s_huff_ac_chr,
                    prev_dc_cb, nr->dct_tau_c);
    encode_block_i8(js, &cr_mcu[0][0], 8UL, s_qrecip_c_zz, s_qhalf_c_zz, &s_huff_dc_chr, &s_huff_ac_chr,
                    prev_dc_cr, nr->dct_tau_c);
}

/* B&W Grayscale NR params: keep Stage 1 hot-pixel rejection, skip Chroma, very gentle Luma & DCT to keep crisp fur/grain */
static void nr_init_params_bw(nr_params_t *nr, uint8_t enable, uint16_t iso, uint8_t warped)
{
    nr_init_params(nr, enable, iso, warped);
    if (nr->lvl == 0U)
    {
        return;
    }
    memset(nr->w_y_mid, 0, sizeof(nr->w_y_mid));
    memset(nr->w_y_sh,  0, sizeof(nr->w_y_sh));
    if (nr->has_luma_nr)
    {
        uint32_t sy    = 3UL + (((uint32_t)nr->lvl * 10UL) >> 8); /* 5@400, 8@800, 10@1600, 13@3200 */
        uint32_t sy_sh = (sy * 5UL) >> 2;
        for (uint32_t d = 0UL; d < sy && d < 64UL; d++)
        {
            nr->w_y_mid[d] = (uint8_t)((2UL * (sy - d) + (sy >> 1)) / sy); /* max [2,12,2]/16 */
        }
        for (uint32_t d = 0UL; d < sy_sh && d < 64UL; d++)
        {
            nr->w_y_sh[d] = (uint8_t)((2UL * (sy_sh - d) + (sy_sh >> 1)) / sy_sh);
        }
        nr->dct_tau_y = (nr->lvl > 96U) ? (uint16_t)((((uint32_t)nr->lvl - 96UL) * 10UL) >> 8) : 0U;
    }
    nr->dct_tau_c = 0U;
}

/* 8x8 Grayscale Luma NR (zero-division >> 4, pre-tone domain, preserves film grain) */
static void __attribute__((noinline, optimize("O2"))) jpeg_nr_luma_8x8(
    const nr_params_t *nr,
    int8_t prev_bot_y[JPEG_W],
    int8_t prev_right_y[8],
    uint8_t bx, uint8_t by,
    int8_t y_blk[8][8])
{
    const uint8_t *const w_mid = nr->w_y_mid;
    const uint8_t *const w_sh  = nr->w_y_sh;
    int8_t y_h[8][8];
    int8_t line[10]; /* [-1 | 0..7 | +8] */

    for (uint8_t dy = 0U; dy < 8U; dy++)
    {
        line[0] = (bx > 0U) ? prev_right_y[dy] : y_blk[dy][0];
        memcpy(&line[1], y_blk[dy], 8U);
        line[9] = y_blk[dy][7];
        prev_right_y[dy] = y_blk[dy][7];

        int8_t *dst = y_h[dy];
        for (uint8_t dx = 0U; dx < 8U; dx++)
        {
            int32_t c  = line[dx + 1U];
            const uint8_t *wl = (c < -48) ? w_sh : w_mid;
            int32_t dl = (int32_t)line[dx]      - c;
            int32_t dr = (int32_t)line[dx + 2U] - c;
            uint32_t al = (uint32_t)abs_i32(dl);
            uint32_t ar = (uint32_t)abs_i32(dr);
            int32_t acc = 8;
            if (al < 64U) acc += (int32_t)wl[al] * dl;
            if (ar < 64U) acc += (int32_t)wl[ar] * dr;
            dst[dx] = (int8_t)(c + (acc >> 4));
        }
    }

    const uint16_t x0 = (uint16_t)bx * 8U;
    for (uint8_t dx = 0U; dx < 8U; dx++)
    {
        uint16_t gx = (uint16_t)(x0 + dx);
        line[0] = (by > 0U) ? prev_bot_y[gx] : y_h[0][dx];
        for (uint8_t dy = 0U; dy < 8U; dy++)
        {
            line[dy + 1U] = y_h[dy][dx];
        }
        line[9] = y_h[7][dx];
        prev_bot_y[gx] = y_h[7][dx];

        for (uint8_t dy = 0U; dy < 8U; dy++)
        {
            int32_t c  = line[dy + 1U];
            const uint8_t *wl = (c < -48) ? w_sh : w_mid;
            int32_t du = (int32_t)line[dy]      - c;
            int32_t dd = (int32_t)line[dy + 2U] - c;
            uint32_t au = (uint32_t)abs_i32(du);
            uint32_t ad = (uint32_t)abs_i32(dd);
            int32_t acc = 8;
            if (au < 64U) acc += (int32_t)wl[au] * du;
            if (ad < 64U) acc += (int32_t)wl[ad] * dd;
            y_blk[dy][dx] = (int8_t)(c + (acc >> 4));
        }
    }
}

/* Cored, halo-clamped 3x3 Gaussian Luma USM for 8x8 Grayscale block (pre-tone domain) */
static void __attribute__((noinline, optimize("O2"))) jpeg_usm_luma_8x8(
    const nr_params_t *nr,
    int8_t usm_bot_y[JPEG_W],
    int8_t usm_right_y[8],
    int8_t *usm_prev_tl,
    uint8_t bx, uint8_t by,
    int8_t y_blk[8][8])
{
    const uint16_t x0        = (uint16_t)bx * 8U;
    const int32_t  gain_q8   = (int32_t)nr->usm_gain_q8;
    const int32_t  coring    = (int32_t)nr->usm_coring;
    const int32_t  max_boost = (int32_t)nr->usm_max_boost;
    int8_t ys[10][10];

    if (by > 0U)
    {
        memcpy(&ys[0][1], &usm_bot_y[x0], 8U);
        ys[0][0] = (bx > 0U) ? *usm_prev_tl : ys[0][1];
        ys[0][9] = (x0 + 8U < JPEG_W) ? usm_bot_y[x0 + 8U] : ys[0][8];
    }
    else
    {
        memcpy(&ys[0][1], y_blk[0], 8U);
        ys[0][0] = (bx > 0U) ? usm_right_y[0] : ys[0][1];
        ys[0][9] = ys[0][8];
    }
    *usm_prev_tl = ys[0][8];

    for (uint8_t dy = 0U; dy < 8U; dy++)
    {
        ys[dy + 1U][0] = (bx > 0U) ? usm_right_y[dy] : y_blk[dy][0];
        memcpy(&ys[dy + 1U][1], y_blk[dy], 8U);
        ys[dy + 1U][9]  = y_blk[dy][7];
        usm_right_y[dy] = y_blk[dy][7];
    }
    memcpy(ys[9], ys[8], 10U);
    memcpy(&usm_bot_y[x0], y_blk[7], 8U);

    for (uint8_t dy = 0U; dy < 8U; dy++)
    {
        const int8_t *ru = ys[dy];
        const int8_t *rc = ys[dy + 1U];
        const int8_t *rd = ys[dy + 2U];
        int8_t *dst      = y_blk[dy];
        for (uint8_t dx = 0U; dx < 8U; dx++)
        {
            int32_t c    = (int32_t)rc[dx + 1U];
            int32_t blur = (4L * c
                            + 2L * ((int32_t)ru[dx + 1U] + (int32_t)rd[dx + 1U] +
                                    (int32_t)rc[dx]      + (int32_t)rc[dx + 2U])
                            + (int32_t)ru[dx] + (int32_t)ru[dx + 2U] +
                              (int32_t)rd[dx] + (int32_t)rd[dx + 2U] + 8L) >> 4;
            int32_t hp  = c - blur;
            int32_t ahp = abs_i32(hp);
            if (ahp > coring)
            {
                int32_t boost = ((ahp - coring) * gain_q8 + 128L) >> 8;
                if (c < -80L) boost >>= 1;
                if (boost > max_boost) boost = max_boost;
                dst[dx] = clamp_i8((hp > 0L) ? (c + boost) : (c - boost));
            }
        }
    }
}

static void jpeg_bw_nr_tone_and_encode(jstream_t *js,
                                       const nr_params_t *nr,
                                       const uint8_t *tone_lut,
                                       int8_t prev_bot_y[JPEG_W],
                                       int8_t prev_right_y[8],
                                       int8_t usm_bot_y[JPEG_W],
                                       int8_t usm_right_y[8],
                                       int8_t *usm_prev_tl,
                                       uint8_t bx, uint8_t by,
                                       int8_t y_blk[8][8],
                                       int32_t *prev_dc_y)
{
    if (nr->has_luma_nr)
    {
        jpeg_nr_luma_8x8(nr, prev_bot_y, prev_right_y, bx, by, y_blk);
    }
    if (nr->usm_gain_q8 != 0U)
    {
        jpeg_usm_luma_8x8(nr, usm_bot_y, usm_right_y, usm_prev_tl, bx, by, y_blk);
    }
    int8_t *dst = &y_blk[0][0];
    for (uint8_t i = 0U; i < 64U; i++)
    {
        uint8_t y8 = (uint8_t)((int32_t)dst[i] + 128);
        dst[i] = (int8_t)((int32_t)tone_lut[y8] - 128);
    }
    encode_block_i8(js, dst, 8UL, s_qrecip_y_zz, s_qhalf_y_zz, &s_huff_dc_lum, &s_huff_ac_lum,
                    prev_dc_y, nr->dct_tau_y);
}

/* Helper to sample one 8x8 grayscale block from an already-precomputed warp_tile_t */
static void __attribute__((noinline, optimize("O2"))) warp_fill_one_blk_gray(
    const warp_tile_t *tile,
    uint16_t sx00, uint16_t sy00, uint16_t sx10, uint16_t sy10,
    uint16_t sx01, uint16_t sy01, uint16_t sx11, uint16_t sy11,
    uint32_t gq8, uint16_t bw_wr, uint16_t bw_wg, uint16_t bw_wb, const uint8_t *srgb,
    int8_t y_blk[8][8])
{
    /* Multiply by 1/7 in Q15 (4681/32768) to avoid hardware division */
    const int32_t dlx = (((int32_t)sx01 - (int32_t)sx00) * 4681L) >> 7;
    const int32_t dly = (((int32_t)sy01 - (int32_t)sy00) * 4681L) >> 7;
    const int32_t drx = (((int32_t)sx11 - (int32_t)sx10) * 4681L) >> 7;
    const int32_t dry = (((int32_t)sy11 - (int32_t)sy10) * 4681L) >> 7;

    int32_t clx = (int32_t)sx00 << 8;
    int32_t cly = (int32_t)sy00 << 8;
    int32_t crx = (int32_t)sx10 << 8;
    int32_t cry = (int32_t)sy10 << 8;
    for (uint8_t dy = 0U; dy < 8U; dy++)
    {
        int32_t dsx = ((crx - clx) * 4681L) >> 15;
        int32_t dsy = ((cry - cly) * 4681L) >> 15;
        int32_t csx = clx + 128L;
        int32_t csy = cly + 128L;
        clx += dlx; cly += dly; crx += drx; cry += dry;

        for (uint8_t dx = 0U; dx < 8U; dx++)
        {
            uint16_t sx_q4 = (uint16_t)((uint32_t)csx >> 8);
            uint16_t sy_q4 = (uint16_t)((uint32_t)csy >> 8);
            csx += dsx;
            csy += dsy;

            uint16_t rl, gl, bl;
            warp_tile_sample_wb12(tile, sx_q4, sy_q4, &rl, &gl, &bl);
            if (gq8 > 257UL)
            {
                uint32_t rr = ((uint32_t)rl * gq8 + 128UL) >> 8;
                uint32_t gg = ((uint32_t)gl * gq8 + 128UL) >> 8;
                uint32_t bb = ((uint32_t)bl * gq8 + 128UL) >> 8;
                rl = (rr > 4064UL) ? 4064U : (uint16_t)rr;
                gl = (gg > 4064UL) ? 4064U : (uint16_t)gg;
                bl = (bb > 4064UL) ? 4064U : (uint16_t)bb;
            }
            uint8_t y8 = color_bw_cam12_to_y8_norm_w(rl, gl, bl, 256U, 256U, 256U, bw_wr, bw_wg, bw_wb, srgb);
            y_blk[dy][dx] = (int8_t)((int32_t)y8 - 128);
        }
    }
}

/* Noinline leaf helper sharing one warp_tile_t across a 16x8 pair of B&W 8x8 blocks (halves precomputes) */
static void __attribute__((noinline, optimize("O2"))) jpeg_warp_fill_pair_gray(
    uint16_t x0, uint16_t y0, uint16_t y_bot,
    const c3m1_lens_warp_t *warp,
    uint32_t vig_scale, uint16_t bw_wr, uint16_t bw_wg, uint16_t bw_wb, const uint8_t *srgb,
    int8_t y_blk_l[8][8], int8_t y_blk_r[8][8])
{
    uint16_t lx00, ly00, lx10, ly10, lx01, ly01, lx11, ly11;
    uint16_t rx00, ry00, rx10, ry10, rx01, ry01, rx11, ry11;
    c3m1_lens_warp_vga_q4_ex(x0,                   y0,    warp, &lx00, &ly00);
    c3m1_lens_warp_vga_q4_ex((uint16_t)(x0 + 7U),  y0,    warp, &lx10, &ly10);
    c3m1_lens_warp_vga_q4_ex(x0,                   y_bot, warp, &lx01, &ly01);
    c3m1_lens_warp_vga_q4_ex((uint16_t)(x0 + 7U),  y_bot, warp, &lx11, &ly11);

    c3m1_lens_warp_vga_q4_ex((uint16_t)(x0 + 8U),  y0,    warp, &rx00, &ry00);
    c3m1_lens_warp_vga_q4_ex((uint16_t)(x0 + 15U), y0,    warp, &rx10, &ry10);
    c3m1_lens_warp_vga_q4_ex((uint16_t)(x0 + 8U),  y_bot, warp, &rx01, &ry01);
    c3m1_lens_warp_vga_q4_ex((uint16_t)(x0 + 15U), y_bot, warp, &rx11, &ry11);

    const uint16_t xs[8] = { lx00, lx10, lx01, lx11, rx00, rx10, rx01, rx11 };
    const uint16_t ys[8] = { ly00, ly10, ly01, ly11, ry00, ry10, ry01, ry11 };
    uint16_t sx_min = xs[0], sx_max = xs[0], sy_min = ys[0], sy_max = ys[0];
    for (uint8_t k = 1U; k < 8U; k++)
    {
        if (xs[k] < sx_min) sx_min = xs[k]; else if (xs[k] > sx_max) sx_max = xs[k];
        if (ys[k] < sy_min) sy_min = ys[k]; else if (ys[k] > sy_max) sy_max = ys[k];
    }

    warp_tile_t tile;
    warp_tile_precompute_box(&tile, sx_min, sx_max, sy_min, sy_max, s_ring_rows, s_mod50);

    uint32_t gq8_l = 256UL, gq8_r = 256UL;
    if (vig_scale != 0UL)
    {
        gq8_l = c3m1_lens_vig_gain_q8_ex((uint16_t)(((uint32_t)lx00 + lx10 + lx01 + lx11) >> 6),
                                         (uint16_t)(((uint32_t)ly00 + ly10 + ly01 + ly11) >> 6),
                                         warp->cx, warp->cy, vig_scale);
        gq8_r = c3m1_lens_vig_gain_q8_ex((uint16_t)(((uint32_t)rx00 + rx10 + rx01 + rx11) >> 6),
                                         (uint16_t)(((uint32_t)ry00 + ry10 + ry01 + ry11) >> 6),
                                         warp->cx, warp->cy, vig_scale);
    }

    warp_fill_one_blk_gray(&tile, lx00, ly00, lx10, ly10, lx01, ly01, lx11, ly11, gq8_l, bw_wr, bw_wg, bw_wb, srgb, y_blk_l);
    warp_fill_one_blk_gray(&tile, rx00, ry00, rx10, ry10, rx01, ry01, rx11, ry11, gq8_r, bw_wr, bw_wg, bw_wb, srgb, y_blk_r);
}

/* Streaming true Grayscale Baseline JPEG (Nf=1, 1x1 8x8 MCU, skips CCM & Cb/Cr, noinline stack sibling) */
static uint8_t __attribute__((noinline, optimize("O2"))) jpeg_encode_bayer_vga_gray(
    const c3m1_jpeg_ctx_t *ctx,
    uint32_t *out_total_bytes)
{
    uint16_t bw_wr = 64U, bw_wg = 174U, bw_wb = 18U;
    const uint8_t *tone_lut = NULL;
    if (ctx->color_mode != 0U)
    {
        tone_lut = c3m1_color_bw_tone_lut(ctx->color_mode);
        c3m1_color_bw_weights(ctx->color_mode, &bw_wr, &bw_wg, &bw_wb);
    }
    else if (ctx->lut_enable && c3m1_lut_is_mono_dedic())
    {
        (void)c3m1_lut_get_mono_params(ctx->lut_strength, &bw_wr, &bw_wg, &bw_wb, &tone_lut);
    }
    if (tone_lut == NULL)
    {
        return 0U;
    }

    jstream_t js;
    memset(&js, 0, sizeof(js));
    js.ctx = ctx;

    write_jpeg_headers_gray(&js);
    if (js.io_err)
    {
        return 0U;
    }

    const uint16_t *const lin       = ctx->inv_gamma_12;
    const uint8_t  *const srgb      = ctx->srgb_lut;
    const uint16_t *const bl4       = ctx->bl4;
    const uint16_t        bl_g0     = bl4[0];
    const uint16_t        bl_r      = bl4[1];
    const uint16_t        bl_b      = bl4[2];
    const uint16_t        bl_g1     = bl4[3];
    const uint16_t        bl_g_avg  = (uint16_t)(((uint32_t)bl_g0 + bl_g1 + 1UL) >> 1);
    const uint16_t        wbr       = ctx->wb_r_q8;
    const uint16_t        wbb       = ctx->wb_b_q8;
    const int8_t          cx_off    = c3m1_lens_clamp_ctr_off(ctx->lens_cx_off);
    const int8_t          cy_off    = c3m1_lens_clamp_ctr_off(ctx->lens_cy_off);
    const int16_t         vig_cx    = (int16_t)(320 + (int16_t)cx_off);
    const int16_t         vig_cy    = (int16_t)(240 + (int16_t)cy_off);
    const uint32_t        vig_scale = c3m1_lens_vig_scale_q16_ex(ctx->lens_vignette, cx_off, cy_off);
    int8_t                distort   = ctx->lens_distort;
    if (distort < -100) distort = -100;
    if (distort >  100) distort =  100;

    uint16_t wbr_n, wbg_n, wbb_n;
    color_norm_wb_q8(wbr, wbb, &wbr_n, &wbg_n, &wbb_n);

    nr_params_t nr;
    nr_init_params_bw(&nr, ctx->high_iso_nr, ctx->iso, (distort != 0) ? 1U : 0U);

    int8_t  prev_bot_y[JPEG_W];
    int8_t  prev_right_y[8];
    int8_t  usm_right_y[8];
    int8_t  usm_prev_tl = 0;
    int8_t  y_blk[8][8];
    int32_t prev_dc_y = 0;

    const uint8_t blk_rows = (uint8_t)(JPEG_H / 8U); /* 60 */
    const uint8_t blk_cols = (uint8_t)(JPEG_W / 8U); /* 80 */

    if (distort != 0)
    {
        jpeg_build_wb_luts(lin, bl4, wbr_n, wbg_n, wbb_n, ctx->exp_num, ctx->exp_den, ctx->iso);
        c3m1_lens_warp_t warp;
        c3m1_lens_warp_init(&warp, distort, cx_off, cy_off);
        const uint16_t chk_x[3] = { 0U, (uint16_t)warp.cx, 639U };
        uint16_t next_fifo_row = 0U;

        for (uint8_t by = 0U; by < blk_rows; by++)
        {
            const uint16_t y0    = (uint16_t)by * 8U;
            const uint16_t y_bot = (uint16_t)(y0 + 7U);

            uint16_t req_max = 3U;
            for (uint8_t k = 0U; k < 3U; k++)
            {
                uint16_t sx_q4, sy_q4;
                c3m1_lens_warp_vga_q4_ex(chk_x[k], y_bot, &warp, &sx_q4, &sy_q4);
                uint16_t sy0 = (uint16_t)(sy_q4 >> 4);
                uint16_t hi  = (sy0 + 3U < JPEG_H) ? (uint16_t)(sy0 + 3U) : (uint16_t)(JPEG_H - 1U);
                if (hi > req_max) req_max = hi;
            }
            while (next_fifo_row <= req_max && next_fifo_row < JPEG_H)
            {
                ctx->read_row_fn(ctx->user, s_bayer_strip[s_mod50[next_fifo_row]]);
                next_fifo_row++;
            }

            int8_t y_blk_r[8][8];
            for (uint8_t bx = 0U; bx < blk_cols; bx = (uint8_t)(bx + 2U))
            {
                const uint16_t x0 = (uint16_t)bx * 8U;

                jpeg_warp_fill_pair_gray(x0, y0, y_bot, &warp,
                                         vig_scale, bw_wr, bw_wg, bw_wb, srgb, y_blk, y_blk_r);

                jpeg_bw_nr_tone_and_encode(&js, &nr, tone_lut, prev_bot_y, prev_right_y,
                                           s_usm_bot_y, usm_right_y, &usm_prev_tl, bx, by, y_blk, &prev_dc_y);
                if (js.io_err) return 0U;

                jpeg_bw_nr_tone_and_encode(&js, &nr, tone_lut, prev_bot_y, prev_right_y,
                                           s_usm_bot_y, usm_right_y, &usm_prev_tl,
                                           (uint8_t)(bx + 1U), by, y_blk_r, &prev_dc_y);
                if (js.io_err) return 0U;
            }
        }
    }
    else
    {
        const uint8_t use_malvar  = (ctx->anti_alias && !nr.use_bilin_nr) ? 1U : 0U;
        const uint8_t raw_imp_thr = nr.raw_imp_thr;
        const uint16_t *lin_g, *lin_r, *lin_b;
        jpeg_build_unstep_lin3(lin, bl4, ctx->exp_num, ctx->exp_den, ctx->iso, &lin_g, &lin_r, &lin_b);

        for (uint8_t by = 0U; by < blk_rows; by++)
        {
            /* 12-row sliding Bayer strip: [0..1] top border, [2..9] active 8 rows, [10..11] bottom border */
            if (by == 0U)
            {
                for (uint8_t r = 2U; r <= 11U; r++)
                {
                    ctx->read_row_fn(ctx->user, s_bayer_strip[r]);
                }
                memcpy(s_bayer_strip[0], s_bayer_strip[4], RAW_STRIDE);
                memcpy(s_bayer_strip[1], s_bayer_strip[3], RAW_STRIDE);
            }
            else if (by < (blk_rows - 1U))
            {
                memcpy(s_bayer_strip[0], s_bayer_strip[8],  RAW_STRIDE);
                memcpy(s_bayer_strip[1], s_bayer_strip[9],  RAW_STRIDE);
                memcpy(s_bayer_strip[2], s_bayer_strip[10], RAW_STRIDE);
                memcpy(s_bayer_strip[3], s_bayer_strip[11], RAW_STRIDE);
                for (uint8_t r = 4U; r <= 11U; r++)
                {
                    ctx->read_row_fn(ctx->user, s_bayer_strip[r]);
                }
            }
            else
            {
                memcpy(s_bayer_strip[0], s_bayer_strip[8],  RAW_STRIDE);
                memcpy(s_bayer_strip[1], s_bayer_strip[9],  RAW_STRIDE);
                memcpy(s_bayer_strip[2], s_bayer_strip[10], RAW_STRIDE);
                memcpy(s_bayer_strip[3], s_bayer_strip[11], RAW_STRIDE);
                for (uint8_t r = 4U; r <= 9U; r++)
                {
                    ctx->read_row_fn(ctx->user, s_bayer_strip[r]);
                }
                memcpy(s_bayer_strip[10], s_bayer_strip[8], RAW_STRIDE);
                memcpy(s_bayer_strip[11], s_bayer_strip[7], RAW_STRIDE);
            }

            for (uint8_t bx = 0U; bx < blk_cols; bx++)
            {
                const uint16_t x0 = (uint16_t)bx * 8U;
                for (uint8_t dy = 0U; dy < 8U; dy++)
                {
                    const uint8_t *rp2 = s_bayer_strip[dy];
                    const uint8_t *rp  = s_bayer_strip[dy + 1U];
                    const uint8_t *rc  = s_bayer_strip[dy + 2U];
                    const uint8_t *rn  = s_bayer_strip[dy + 3U];
                    const uint8_t *rn2 = s_bayer_strip[dy + 4U];
                    const uint8_t  even_y = (uint8_t)((dy & 1U) == 0U);
                    const uint16_t py     = (uint16_t)((uint16_t)by * 8U + dy);
                    const int32_t  vdy    = (int32_t)py - (int32_t)vig_cy;
                    const uint32_t vdy2   = (uint32_t)(vdy * vdy);
                    uint32_t       vig_gq8 = 256UL;

                    for (uint8_t dx = 0U; dx < 8U; dx++)
                    {
                        const uint16_t x   = (uint16_t)(x0 + dx);
                        const uint16_t xm  = (x > 0U) ? (uint16_t)(x - 1U) : 1U;
                        const uint16_t xp  = (x + 1U < 640U) ? (uint16_t)(x + 1U) : 638U;
                        const uint8_t  even_x = (uint8_t)((dx & 1U) == 0U);
                        uint16_t r12, g12, b12;

                        if (use_malvar)
                        {
                            const uint16_t xm2 = (x > 1U) ? (uint16_t)(x - 2U) : (uint16_t)(2U - x);
                            const uint16_t xp2 = (x + 2U < 640U) ? (uint16_t)(x + 2U) : (uint16_t)(x - 2U);
                            uint8_t c_raw = rc[x];
                            if (raw_imp_thr != 0U)
                            {
                                if (even_y == even_x)
                                {
                                    c_raw = bayer_despeckle_u8(c_raw, rp[xm], rp[xp], rn[xm], rn[xp], raw_imp_thr);
                                }
                                else
                                {
                                    c_raw = bayer_despeckle_u8(c_raw, rc[xm2], rc[xp2], rp2[x], rn2[x], raw_imp_thr);
                                }
                            }
                            int32_t rv, gv, bv;
                            if (even_y)
                            {
                                if (even_x)
                                {
                                    int32_t c_val = (int32_t)lin_g[c_raw];
                                    int32_t diag = (int32_t)lin_g[rp[xm]] + (int32_t)lin_g[rp[xp]] +
                                                   (int32_t)lin_g[rn[xm]] + (int32_t)lin_g[rn[xp]];
                                    int32_t h2   = (int32_t)lin_g[rc[xm2]] + (int32_t)lin_g[rc[xp2]];
                                    int32_t v2   = (int32_t)lin_g[rp2[x]]  + (int32_t)lin_g[rn2[x]];
                                    gv = c_val;
                                    rv = (10 * c_val + 8 * ((int32_t)lin_r[rc[xm]] + (int32_t)lin_r[rc[xp]]) -
                                          2 * (diag + h2) + v2 + 8) >> 4;
                                    bv = (10 * c_val + 8 * ((int32_t)lin_b[rp[x]]  + (int32_t)lin_b[rn[x]])  -
                                          2 * (diag + v2) + h2 + 8) >> 4;
                                }
                                else
                                {
                                    int32_t c_val = (int32_t)lin_r[c_raw];
                                    int32_t hv1  = (int32_t)lin_g[rc[xm]] + (int32_t)lin_g[rc[xp]] +
                                                   (int32_t)lin_g[rp[x]]  + (int32_t)lin_g[rn[x]];
                                    int32_t hv2  = (int32_t)lin_r[rc[xm2]] + (int32_t)lin_r[rc[xp2]] +
                                                   (int32_t)lin_r[rp2[x]]  + (int32_t)lin_r[rn2[x]];
                                    int32_t diag = (int32_t)lin_b[rp[xm]] + (int32_t)lin_b[rp[xp]] +
                                                   (int32_t)lin_b[rn[xm]] + (int32_t)lin_b[rn[xp]];
                                    rv = c_val;
                                    gv = (4 * c_val + 2 * hv1 - hv2 + 4) >> 3;
                                    bv = (12 * c_val + 4 * diag - 3 * hv2 + 8) >> 4;
                                }
                            }
                            else
                            {
                                if (even_x)
                                {
                                    int32_t c_val = (int32_t)lin_b[c_raw];
                                    int32_t hv1  = (int32_t)lin_g[rc[xm]] + (int32_t)lin_g[rc[xp]] +
                                                   (int32_t)lin_g[rp[x]]  + (int32_t)lin_g[rn[x]];
                                    int32_t hv2  = (int32_t)lin_b[rc[xm2]] + (int32_t)lin_b[rc[xp2]] +
                                                   (int32_t)lin_b[rp2[x]]  + (int32_t)lin_b[rn2[x]];
                                    int32_t diag = (int32_t)lin_r[rp[xm]] + (int32_t)lin_r[rp[xp]] +
                                                   (int32_t)lin_r[rn[xm]] + (int32_t)lin_r[rn[xp]];
                                    bv = c_val;
                                    gv = (4 * c_val + 2 * hv1 - hv2 + 4) >> 3;
                                    rv = (12 * c_val + 4 * diag - 3 * hv2 + 8) >> 4;
                                }
                                else
                                {
                                    int32_t c_val = (int32_t)lin_g[c_raw];
                                    int32_t diag = (int32_t)lin_g[rp[xm]] + (int32_t)lin_g[rp[xp]] +
                                                   (int32_t)lin_g[rn[xm]] + (int32_t)lin_g[rn[xp]];
                                    int32_t h2   = (int32_t)lin_g[rc[xm2]] + (int32_t)lin_g[rc[xp2]];
                                    int32_t v2   = (int32_t)lin_g[rp2[x]]  + (int32_t)lin_g[rn2[x]];
                                    gv = c_val;
                                    bv = (10 * c_val + 8 * ((int32_t)lin_b[rc[xm]] + (int32_t)lin_b[rc[xp]]) -
                                          2 * (diag + h2) + v2 + 8) >> 4;
                                    rv = (10 * c_val + 8 * ((int32_t)lin_r[rp[x]]  + (int32_t)lin_r[rn[x]])  -
                                          2 * (diag + v2) + h2 + 8) >> 4;
                                }
                            }
                            if (rv < 0) rv = 0; else if (rv > 4095) rv = 4095;
                            if (gv < 0) gv = 0; else if (gv > 4095) gv = 4095;
                            if (bv < 0) bv = 0; else if (bv > 4095) bv = 4095;
                            r12 = (uint16_t)rv;
                            g12 = (uint16_t)gv;
                            b12 = (uint16_t)bv;
                        }
                        else
                        {
                            uint8_t c_raw = rc[x];
                            if (raw_imp_thr != 0U)
                            {
                                if (even_y == even_x)
                                {
                                    c_raw = bayer_despeckle_u8(c_raw, rp[xm], rp[xp], rn[xm], rn[xp], raw_imp_thr);
                                }
                                else
                                {
                                    const uint16_t xm2 = (x > 1U) ? (uint16_t)(x - 2U) : (uint16_t)(2U - x);
                                    const uint16_t xp2 = (x + 2U < 640U) ? (uint16_t)(x + 2U) : (uint16_t)(x - 2U);
                                    c_raw = bayer_despeckle_u8(c_raw, rc[xm2], rc[xp2], rp2[x], rn2[x], raw_imp_thr);
                                }
                            }
                            if (even_y)
                            {
                                if (even_x)
                                {
                                    g12 = lin_g[c_raw];
                                    r12 = (uint16_t)(((uint32_t)lin_r[rc[xm]] + lin_r[rc[xp]] + 1U) >> 1);
                                    b12 = (uint16_t)(((uint32_t)lin_b[rp[x]]  + lin_b[rn[x]]  + 1U) >> 1);
                                }
                                else
                                {
                                    r12 = lin_r[c_raw];
                                    g12 = (uint16_t)(((uint32_t)lin_g[rc[xm]] + lin_g[rc[xp]] + lin_g[rp[x]] + lin_g[rn[x]] + 2U) >> 2);
                                    b12 = (uint16_t)(((uint32_t)lin_b[rp[xm]] + lin_b[rp[xp]] + lin_b[rn[xm]] + lin_b[rn[xp]] + 2U) >> 2);
                                }
                            }
                            else
                            {
                                if (even_x)
                                {
                                    b12 = lin_b[c_raw];
                                    g12 = (uint16_t)(((uint32_t)lin_g[rc[xm]] + lin_g[rc[xp]] + lin_g[rp[x]] + lin_g[rn[x]] + 2U) >> 2);
                                    r12 = (uint16_t)(((uint32_t)lin_r[rp[xm]] + lin_r[rp[xp]] + lin_r[rn[xm]] + lin_r[rn[xp]] + 2U) >> 2);
                                }
                                else
                                {
                                    g12 = lin_g[c_raw];
                                    b12 = (uint16_t)(((uint32_t)lin_b[rc[xm]] + lin_b[rc[xp]] + 1U) >> 1);
                                    r12 = (uint16_t)(((uint32_t)lin_r[rp[x]]  + lin_r[rn[x]]  + 1U) >> 1);
                                }
                            }
                        }

                        uint16_t bl_g_site = (even_y == even_x) ? (even_y ? bl_g0 : bl_g1) : bl_g_avg;
                        uint16_t rl = lin_sub(r12, bl_r);
                        uint16_t gl = lin_sub(g12, bl_g_site);
                        uint16_t bl = lin_sub(b12, bl_b);
                        if (vig_scale != 0UL)
                        {
                            if ((dx & 3U) == 0U)
                            {
                                int32_t  vdx = (int32_t)x + 1 - (int32_t)vig_cx;
                                uint32_t d2  = (uint32_t)(vdx * vdx) + vdy2;
                                vig_gq8 = 256UL + ((d2 * vig_scale + 32768UL) >> 16);
                            }
                            uint32_t rr  = ((uint32_t)rl * vig_gq8 + 128UL) >> 8;
                            uint32_t gg  = ((uint32_t)gl * vig_gq8 + 128UL) >> 8;
                            uint32_t bb  = ((uint32_t)bl * vig_gq8 + 128UL) >> 8;
                            rl = (rr > 32767UL) ? 32767U : (uint16_t)rr;
                            gl = (gg > 32767UL) ? 32767U : (uint16_t)gg;
                            bl = (bb > 32767UL) ? 32767U : (uint16_t)bb;
                        }
                        uint8_t y8 = color_bw_cam12_to_y8_norm_w(rl, gl, bl, wbr_n, wbg_n, wbb_n, bw_wr, bw_wg, bw_wb, srgb);
                        y_blk[dy][dx] = (int8_t)((int32_t)y8 - 128);
                    }
                }

                jpeg_bw_nr_tone_and_encode(&js, &nr, tone_lut, prev_bot_y, prev_right_y,
                                           s_usm_bot_y, usm_right_y, &usm_prev_tl, bx, by, y_blk, &prev_dc_y);
                if (js.io_err) return 0U;
            }
        }
    }

    js_flush_bits(&js);
    js_put_byte(&js, 0xFFU);
    js_put_byte(&js, 0xD9U); /* EOI */
    js_flush(&js);

    if (!js.io_err && out_total_bytes != NULL)
    {
        *out_total_bytes = js.total_bytes;
    }
    return js.io_err ? 0U : 1U;
}

/* Dedicated zero-spill YCbCr 4:2:2 row converter using 4 KB Flash direct sRGB LUT (bit-exact with lin12_to_srgb8) */
/* Active SD 3D LUT flags for current JPEG encode pass (set in jpeg_encode_bayer_vga_color) */
static uint8_t s_jpeg_lut_en  = 0U;
static uint8_t s_jpeg_lut_str = 0U;

static void __attribute__((noinline, optimize("O2"))) jpeg_color_row_to_ycc_fast(
    const uint16_t r_row[16], const uint16_t g_row[16], const uint16_t b_row[16],
    const c3m1_ccm_q8_t *ccm,
    int8_t dst_y[16], int8_t dst_cb[8], int8_t dst_cr[8])
{
    int16_t cb16[16];
    int16_t cr16[16];
    const uint8_t *const lut    = s_lin12_srgb_4065;
    const int16_t *const m      = ccm->m;
    const uint8_t        lut_en = s_jpeg_lut_en;
    const uint8_t        lut_st = s_jpeg_lut_str;
    if (__builtin_expect(lut_en != 0U, 0))
    {
        uint8_t sr_buf[16];
        uint8_t sg_buf[16];
        uint8_t sb_buf[16];
        for (uint8_t dx = 0U; dx < 16U; dx++)
        {
            int32_t rl   = (int32_t)r_row[dx];
            int32_t gl   = (int32_t)g_row[dx];
            int32_t bl   = (int32_t)b_row[dx];
            int32_t peak = (rl > gl) ? rl : gl;
            if (bl > peak) peak = bl;
            if (__builtin_expect(peak > 3072L, 0))
            {
                int32_t tr = rl, tg = gl, tb = bl;
                color_highlight_compress(&tr, &tg, &tb, peak);
                rl = tr; gl = tg; bl = tb;
            }
            int32_t c0 = ((int32_t)m[0] * rl + (int32_t)m[1] * gl + (int32_t)m[2] * bl + 128L) >> 8;
            int32_t c1 = ((int32_t)m[3] * rl + (int32_t)m[4] * gl + (int32_t)m[5] * bl + 128L) >> 8;
            int32_t c2 = ((int32_t)m[6] * rl + (int32_t)m[7] * gl + (int32_t)m[8] * bl + 128L) >> 8;
            sr_buf[dx] = (__builtin_expect((uint32_t)c0 < 4064UL, 1) ? lut[c0] : ((c0 <= 0L) ? 0U : 255U));
            sg_buf[dx] = (__builtin_expect((uint32_t)c1 < 4064UL, 1) ? lut[c1] : ((c1 <= 0L) ? 0U : 255U));
            sb_buf[dx] = (__builtin_expect((uint32_t)c2 < 4064UL, 1) ? lut[c2] : ((c2 <= 0L) ? 0U : 255U));
        }
        c3m1_lut_apply_rgb8_planar(sr_buf, sg_buf, sb_buf, 16UL, lut_st);
        for (uint8_t dx = 0U; dx < 16U; dx++)
        {
            int32_t sr = (int32_t)sr_buf[dx];
            int32_t sg = (int32_t)sg_buf[dx];
            int32_t sb = (int32_t)sb_buf[dx];
            dst_y[dx] = (int8_t)(((77L * sr + 150L * sg + 29L * sb + 128L) >> 8) - 128L);
            cb16[dx]  = (int16_t)(((sb << 7) - 43L * sr - 85L * sg + 128L) >> 8);
            cr16[dx]  = (int16_t)(((sr << 7) - 107L * sg - 21L * sb + 128L) >> 8);
        }
    }
    else
    {
        for (uint8_t dx = 0U; dx < 16U; dx++)
        {
            int32_t rl   = (int32_t)r_row[dx];
            int32_t gl   = (int32_t)g_row[dx];
            int32_t bl   = (int32_t)b_row[dx];
            int32_t peak = (rl > gl) ? rl : gl;
            if (bl > peak) peak = bl;
            if (__builtin_expect(peak > 3072L, 0))
            {
                int32_t tr = rl, tg = gl, tb = bl;
                color_highlight_compress(&tr, &tg, &tb, peak);
                rl = tr; gl = tg; bl = tb;
            }

            int32_t c0 = ((int32_t)m[0] * rl + (int32_t)m[1] * gl + (int32_t)m[2] * bl + 128L) >> 8;
            int32_t c1 = ((int32_t)m[3] * rl + (int32_t)m[4] * gl + (int32_t)m[5] * bl + 128L) >> 8;
            int32_t c2 = ((int32_t)m[6] * rl + (int32_t)m[7] * gl + (int32_t)m[8] * bl + 128L) >> 8;
            int32_t sr = (int32_t)(__builtin_expect((uint32_t)c0 < 4064UL, 1) ? lut[c0] : ((c0 <= 0L) ? 0U : 255U));
            int32_t sg = (int32_t)(__builtin_expect((uint32_t)c1 < 4064UL, 1) ? lut[c1] : ((c1 <= 0L) ? 0U : 255U));
            int32_t sb = (int32_t)(__builtin_expect((uint32_t)c2 < 4064UL, 1) ? lut[c2] : ((c2 <= 0L) ? 0U : 255U));

            dst_y[dx] = (int8_t)(((77L * sr + 150L * sg + 29L * sb + 128L) >> 8) - 128L);
            cb16[dx]  = (int16_t)(((sb << 7) - 43L * sr - 85L * sg + 128L) >> 8);
            cr16[dx]  = (int16_t)(((sr << 7) - 107L * sg - 21L * sb + 128L) >> 8);
        }
    }
    for (uint8_t cx = 0U; cx < 8U; cx++)
    {
        uint8_t dx = (uint8_t)(cx << 1);
        dst_cb[cx] = clamp_i8(((int32_t)cb16[dx] + (int32_t)cb16[dx + 1U] + 1L) >> 1);
        dst_cr[cx] = clamp_i8(((int32_t)cr16[dx] + (int32_t)cr16[dx + 1U] + 1L) >> 1);
    }
}

/* Fallback zero-spill YCbCr 4:2:2 row converter for arbitrary 256-entry srgb_lut */
static void __attribute__((noinline, optimize("O2"))) jpeg_color_row_to_ycc(
    const uint16_t r_row[16], const uint16_t g_row[16], const uint16_t b_row[16],
    const c3m1_ccm_q8_t *ccm,
    const uint8_t *srgb, int8_t dst_y[16], int8_t dst_cb[8], int8_t dst_cr[8])
{
    int16_t cb16[16];
    int16_t cr16[16];
    const uint8_t lut_en = s_jpeg_lut_en;
    const uint8_t lut_st = s_jpeg_lut_str;
    uint8_t sr_buf[16];
    uint8_t sg_buf[16];
    uint8_t sb_buf[16];
    for (uint8_t dx = 0U; dx < 16U; dx++)
    {
        color_cam12_to_srgb8_norm(r_row[dx], g_row[dx], b_row[dx], 256U, 256U, 256U, ccm, srgb,
                                  &sr_buf[dx], &sg_buf[dx], &sb_buf[dx]);
    }
    if (__builtin_expect(lut_en != 0U, 0))
    {
        c3m1_lut_apply_rgb8_planar(sr_buf, sg_buf, sb_buf, 16UL, lut_st);
    }
    for (uint8_t dx = 0U; dx < 16U; dx++)
    {
        int32_t sr  = (int32_t)sr_buf[dx];
        int32_t sg  = (int32_t)sg_buf[dx];
        int32_t sb  = (int32_t)sb_buf[dx];
        int32_t yv  = (( 77 * sr + 150 * sg +  29 * sb + 128) >> 8) - 128;
        int32_t cbv = ((sb << 7) - 43 * sr -  85 * sg + 128) >> 8;
        int32_t crv = ((sr << 7) - 107 * sg -  21 * sb + 128) >> 8;
        dst_y[dx] = (int8_t)yv;
        cb16[dx]  = (int16_t)cbv;
        cr16[dx]  = (int16_t)crv;
    }
    for (uint8_t cx = 0U; cx < 8U; cx++)
    {
        uint8_t dx = (uint8_t)(cx << 1);
        dst_cb[cx] = clamp_i8(((int32_t)cb16[dx] + (int32_t)cb16[dx + 1U] + 1L) >> 1);
        dst_cr[cx] = clamp_i8(((int32_t)cr16[dx] + (int32_t)cr16[dx + 1U] + 1L) >> 1);
    }
}

/* Zero-spill dedicated 16-px row sampler: 3 separate low-register G / R / B passes + optional 4-px vignette */
static void __attribute__((noinline, optimize("O2"))) warp_tile_sample_row_int(
    const warp_tile_t *t,
    int32_t sx_q12, int32_t sy_q12,
    int32_t dsx, int32_t dsy,
    int16_t vig_cx, int16_t vig_cy, uint32_t vig_scale,
    uint16_t r_row[16], uint16_t g_row[16], uint16_t b_row[16])
{
    uint32_t sxy[16];
    sx_q12 += 128L;
    sy_q12 += 128L;

    /* Pass 1: Full-res Green bilinear + pack (sy_q4 << 16) | sx_q4 */
    {
        const uint16_t *const g_base = &t->g[0][0];
        const int32_t ix_min = t->ix_min;
        const int32_t iy_min = t->iy_min;
        for (uint32_t dx = 0UL; dx < 16UL; dx++)
        {
            uint32_t sx_q4 = (uint32_t)sx_q12 >> 8;
            uint32_t sy_q4 = (uint32_t)sy_q12 >> 8;
            sx_q12 += dsx;
            sy_q12 += dsy;
            sxy[dx] = (sy_q4 << 16) | sx_q4;

            uint32_t gx0 = (uint32_t)((int32_t)(sx_q4 >> 4) - ix_min);
            uint32_t gy0 = (uint32_t)((int32_t)(sy_q4 >> 4) - iy_min);
            uint32_t fx  = sx_q4 & 15UL;
            uint32_t fy  = sy_q4 & 15UL;
            const uint16_t *gr0 = g_base + gy0 * WARP_TILE_G_W + gx0;
            uint32_t gp0, gp1;
            memcpy(&gp0, gr0, 4U);
            memcpy(&gp1, gr0 + WARP_TILE_G_W, 4U);
            int32_t g00   = (int32_t)(gp0 & 0xFFFFUL), g10 = (int32_t)(gp0 >> 16);
            int32_t g01   = (int32_t)(gp1 & 0xFFFFUL), g11 = (int32_t)(gp1 >> 16);
            int32_t g_top = (g00 << 4) + (int32_t)fx * (g10 - g00);
            int32_t g_bot = (g01 << 4) + (int32_t)fx * (g11 - g01);
            g_row[dx]     = (uint16_t)(((g_top << 4) + (int32_t)fy * (g_bot - g_top) + 128L) >> 8);
        }
    }

    /* Pass 2: R = clamp(G + bilinear(dR), r_mm) */
    {
        const int16_t  *const dr_base = &t->dr[0][0];
        const uint32_t *const rm_base = &t->r_mm[0][0];
        const uint32_t ru_min = t->ru_min;
        const uint32_t rv_min = t->rv_min;
        for (uint32_t dx = 0UL; dx < 16UL; dx++)
        {
            uint32_t pk    = sxy[dx];
            uint32_t rx_q5 = (pk & 0xFFFFUL) - 16UL;
            uint32_t sy_q4 = pk >> 16;
            uint32_t r_idx = ((sy_q4 >> 5) - rv_min) * WARP_TILE_C_W + ((rx_q5 >> 5) - ru_min);
            uint32_t rfx   = rx_q5 & 31UL;
            uint32_t rfy   = sy_q4 & 31UL;
            const int16_t *drr0 = dr_base + r_idx;
            uint32_t rp0, rp1;
            memcpy(&rp0, drr0, 4U);
            memcpy(&rp1, drr0 + WARP_TILE_C_W, 4U);
            int32_t dr00 = (int32_t)(int16_t)(rp0 & 0xFFFFUL), dr10 = (int32_t)(int16_t)(rp0 >> 16);
            int32_t dr01 = (int32_t)(int16_t)(rp1 & 0xFFFFUL), dr11 = (int32_t)(int16_t)(rp1 >> 16);
            int32_t dt_r = dr00 * 32L + (int32_t)rfx * (dr10 - dr00);
            int32_t db_r = dr01 * 32L + (int32_t)rfx * (dr11 - dr01);
            int32_t r12  = (int32_t)g_row[dx] + ((dt_r * 32L + (int32_t)rfy * (db_r - dt_r) + 512L) >> 10);
            uint32_t rmm = rm_base[r_idx];
            int32_t r_mn = (int32_t)(rmm & 0xFFFFUL);
            int32_t r_mx = (int32_t)(rmm >> 16);
            if (r12 < r_mn) r12 = r_mn; else if (r12 > r_mx) r12 = r_mx;
            r_row[dx] = (uint16_t)r12;
        }
    }

    /* Pass 3: B = clamp(G + bilinear(dB), b_mm) */
    {
        const int16_t  *const db_base = &t->db[0][0];
        const uint32_t *const bm_base = &t->b_mm[0][0];
        const uint32_t bu_min = t->bu_min;
        const uint32_t bv_min = t->bv_min;
        for (uint32_t dx = 0UL; dx < 16UL; dx++)
        {
            uint32_t pk    = sxy[dx];
            uint32_t sx_q4 = pk & 0xFFFFUL;
            uint32_t by_q5 = (pk >> 16) - 16UL;
            uint32_t b_idx = ((by_q5 >> 5) - bv_min) * WARP_TILE_C_W + ((sx_q4 >> 5) - bu_min);
            uint32_t bfx   = sx_q4 & 31UL;
            uint32_t bfy   = by_q5 & 31UL;
            const int16_t *dbr0 = db_base + b_idx;
            uint32_t bp0, bp1;
            memcpy(&bp0, dbr0, 4U);
            memcpy(&bp1, dbr0 + WARP_TILE_C_W, 4U);
            int32_t db00 = (int32_t)(int16_t)(bp0 & 0xFFFFUL), db10 = (int32_t)(int16_t)(bp0 >> 16);
            int32_t db01 = (int32_t)(int16_t)(bp1 & 0xFFFFUL), db11 = (int32_t)(int16_t)(bp1 >> 16);
            int32_t dt_b = db00 * 32L + (int32_t)bfx * (db10 - db00);
            int32_t db_b = db01 * 32L + (int32_t)bfx * (db11 - db01);
            int32_t b12  = (int32_t)g_row[dx] + ((dt_b * 32L + (int32_t)bfy * (db_b - dt_b) + 512L) >> 10);
            uint32_t bmm = bm_base[b_idx];
            int32_t b_mn = (int32_t)(bmm & 0xFFFFUL);
            int32_t b_mx = (int32_t)(bmm >> 16);
            if (b12 < b_mn) b12 = b_mn; else if (b12 > b_mx) b12 = b_mx;
            b_row[dx] = (uint16_t)b12;
        }
    }

    /* Pass 4: optional 4-px batched radial vignette scaling */
    if (vig_scale != 0UL)
    {
        for (uint32_t bx = 0UL; bx < 16UL; bx += 4UL)
        {
            uint32_t pk      = sxy[bx];
            uint32_t vig_gq8 = c3m1_lens_vig_gain_q8_ex((uint16_t)((pk & 0xFFFFUL) >> 4),
                                                        (uint16_t)(pk >> 20), vig_cx, vig_cy, vig_scale);
            for (uint32_t k = 0UL; k < 4UL; k++)
            {
                uint32_t idx = bx + k;
                uint32_t rr  = ((uint32_t)r_row[idx] * vig_gq8 + 128UL) >> 8;
                uint32_t gg  = ((uint32_t)g_row[idx] * vig_gq8 + 128UL) >> 8;
                uint32_t bb  = ((uint32_t)b_row[idx] * vig_gq8 + 128UL) >> 8;
#if defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__)
                uint32_t sr, sg, sb;
                __asm__("usat %0, #15, %1" : "=r"(sr) : "r"(rr));
                __asm__("usat %0, #15, %1" : "=r"(sg) : "r"(gg));
                __asm__("usat %0, #15, %1" : "=r"(sb) : "r"(bb));
                r_row[idx] = (uint16_t)sr;
                g_row[idx] = (uint16_t)sg;
                b_row[idx] = (uint16_t)sb;
#else
                r_row[idx] = (rr > 32767UL) ? 32767U : (uint16_t)rr;
                g_row[idx] = (gg > 32767UL) ? 32767U : (uint16_t)gg;
                b_row[idx] = (bb > 32767UL) ? 32767U : (uint16_t)bb;
#endif
            }
        }
    }
}

/* Cold border 16-px row sampler (sx_min <= 16 or sy_min <= 16, optional 4-px vignette) */
static void __attribute__((noinline, optimize("O2"))) warp_tile_sample_row_edge(
    const warp_tile_t *t,
    int32_t sx_q12, int32_t sy_q12,
    int32_t dsx, int32_t dsy,
    int16_t vig_cx, int16_t vig_cy, uint32_t vig_scale,
    uint16_t r_row[16], uint16_t g_row[16], uint16_t b_row[16])
{
    sx_q12 += 128L;
    sy_q12 += 128L;
    if (vig_scale == 0UL)
    {
        for (uint8_t dx = 0U; dx < 16U; dx++)
        {
            uint16_t sx_q4 = (uint16_t)((uint32_t)sx_q12 >> 8);
            uint16_t sy_q4 = (uint16_t)((uint32_t)sy_q12 >> 8);
            sx_q12 += dsx;
            sy_q12 += dsy;
            warp_tile_sample_wb12_ex(t, sx_q4, sy_q4, 0U, &r_row[dx], &g_row[dx], &b_row[dx]);
        }
        return;
    }
    for (uint8_t bx = 0U; bx < 16U; bx = (uint8_t)(bx + 4U))
    {
        uint16_t sx0     = (uint16_t)((uint32_t)sx_q12 >> 8);
        uint16_t sy0     = (uint16_t)((uint32_t)sy_q12 >> 8);
        uint32_t vig_gq8 = c3m1_lens_vig_gain_q8_ex((uint16_t)(sx0 >> 4),
                                                    (uint16_t)(sy0 >> 4), vig_cx, vig_cy, vig_scale);
        for (uint8_t k = 0U; k < 4U; k++)
        {
            uint16_t sx_q4 = (uint16_t)((uint32_t)sx_q12 >> 8);
            uint16_t sy_q4 = (uint16_t)((uint32_t)sy_q12 >> 8);
            sx_q12 += dsx;
            sy_q12 += dsy;

            uint16_t rl, gl, bl;
            warp_tile_sample_wb12_ex(t, sx_q4, sy_q4, 0U, &rl, &gl, &bl);
            uint32_t rr = ((uint32_t)rl * vig_gq8 + 128UL) >> 8;
            uint32_t gg = ((uint32_t)gl * vig_gq8 + 128UL) >> 8;
            uint32_t bb = ((uint32_t)bl * vig_gq8 + 128UL) >> 8;
            r_row[bx + k] = (rr > 32767UL) ? 32767U : (uint16_t)rr;
            g_row[bx + k] = (gg > 32767UL) ? 32767U : (uint16_t)gg;
            b_row[bx + k] = (bb > 32767UL) ? 32767U : (uint16_t)bb;
        }
    }
}

/* Helper sampling 8 rows of one 16x8 color MCU from an already-precomputed warp_tile_t */
static void __attribute__((optimize("O2"))) jpeg_warp_sample_8rows_color(
    const warp_tile_t *tile,
    uint16_t xtl, uint16_t ytl, uint16_t xtr, uint16_t ytr,
    uint16_t xbl, uint16_t ybl, uint16_t xbr, uint16_t ybr,
    uint8_t interior, int16_t vig_cx, int16_t vig_cy, uint32_t vig_scale, const c3m1_ccm_q8_t *ccm,
    const uint8_t *srgb, uint8_t use_fast_srgb,
    int8_t y_mcu[8][16], int8_t cb_mcu[8][8], int8_t cr_mcu[8][8])
{
    /* Q12 corner coordinates & vertical edge increments (* 4681 >> 7 == / 7, zero SDIV) */
    int32_t lx  = (int32_t)xtl << 8;
    int32_t ly  = (int32_t)ytl << 8;
    int32_t rx  = (int32_t)xtr << 8;
    int32_t ry  = (int32_t)ytr << 8;
    int32_t dlx = (((int32_t)xbl - (int32_t)xtl) * 4681L) >> 7;
    int32_t dly = (((int32_t)ybl - (int32_t)ytl) * 4681L) >> 7;
    int32_t drx = (((int32_t)xbr - (int32_t)xtr) * 4681L) >> 7;
    int32_t dry = (((int32_t)ybr - (int32_t)ytr) * 4681L) >> 7;

    for (uint8_t dy = 0U; dy < 8U; dy++)
    {
        int32_t sx_q12 = lx;
        int32_t sy_q12 = ly;
        int32_t dsx    = ((rx - lx) * 2185L) >> 15;
        int32_t dsy    = ((ry - ly) * 2185L) >> 15;
        lx += dlx; ly += dly;
        rx += drx; ry += dry;

        uint16_t r_row[16];
        uint16_t g_row[16];
        uint16_t b_row[16];

        if (__builtin_expect(interior != 0U, 1))
        {
            warp_tile_sample_row_int(tile, sx_q12, sy_q12, dsx, dsy, vig_cx, vig_cy, vig_scale, r_row, g_row, b_row);
        }
        else
        {
            warp_tile_sample_row_edge(tile, sx_q12, sy_q12, dsx, dsy, vig_cx, vig_cy, vig_scale, r_row, g_row, b_row);
        }

        if (use_fast_srgb)
        {
            jpeg_color_row_to_ycc_fast(r_row, g_row, b_row, ccm, y_mcu[dy], cb_mcu[dy], cr_mcu[dy]);
        }
        else
        {
            jpeg_color_row_to_ycc(r_row, g_row, b_row, ccm, srgb, y_mcu[dy], cb_mcu[dy], cr_mcu[dy]);
        }
    }
}

/* Noinline leaf helper sampling one 16x8 color MCU (used when 16x16 super-tile span > 34) */
static void __attribute__((noinline, optimize("O2"))) jpeg_warp_fill_mcu_color(
    uint16_t xtl, uint16_t ytl, uint16_t xtr, uint16_t ytr,
    uint16_t xbl, uint16_t ybl, uint16_t xbr, uint16_t ybr,
    int16_t vig_cx, int16_t vig_cy, uint32_t vig_scale, const c3m1_ccm_q8_t *ccm, const uint8_t *srgb, uint8_t use_fast_srgb,
    int8_t y_mcu[8][16], int8_t cb_mcu[8][8], int8_t cr_mcu[8][8])
{
    uint16_t sx_min = xtl, sx_max = xtl;
    if (xtr < sx_min) sx_min = xtr; else if (xtr > sx_max) sx_max = xtr;
    if (xbl < sx_min) sx_min = xbl; else if (xbl > sx_max) sx_max = xbl;
    if (xbr < sx_min) sx_min = xbr; else if (xbr > sx_max) sx_max = xbr;

    uint16_t sy_min = ytl, sy_max = ytl;
    if (ytr < sy_min) sy_min = ytr; else if (ytr > sy_max) sy_max = ytr;
    if (ybl < sy_min) sy_min = ybl; else if (ybl > sy_max) sy_max = ybl;
    if (ybr < sy_min) sy_min = ybr; else if (ybr > sy_max) sy_max = ybr;

    const uint8_t interior = (sx_min > 16U && sy_min > 16U) ? 1U : 0U;

    warp_tile_t tile;
    warp_tile_precompute_box(&tile, sx_min, sx_max, sy_min, sy_max, s_ring_rows, s_mod50);
    jpeg_warp_sample_8rows_color(&tile, xtl, ytl, xtr, ytr, xbl, ybl, xbr, ybr,
                                 interior, vig_cx, vig_cy, vig_scale, ccm, srgb, use_fast_srgb,
                                 y_mcu, cb_mcu, cr_mcu);
}

/*
 * Noinline leaf helper sharing ONE 16x16 warp_tile_t across a vertical pair of 16x8 4:2:2 MCUs
 * (34-row ring -> halves warp_tile_precompute_box calls from 2,400 to 1,200, 100% bit-exact!).
 */
static void __attribute__((noinline, optimize("O2"))) jpeg_warp_fill_super16_color(
    uint16_t x0, uint16_t y0,
    const c3m1_lens_warp_t *warp,
    uint32_t vig_scale, const c3m1_ccm_q8_t *ccm, const uint8_t *srgb, uint8_t use_fast_srgb,
    int8_t y_top[8][16], int8_t cb_top[8][8], int8_t cr_top[8][8],
    mcu_buf_422_t *bot)
{
    const uint16_t x1 = (uint16_t)(x0 + 15U);
    uint16_t t_xtl, t_ytl, t_xtr, t_ytr, t_xbl, t_ybl, t_xbr, t_ybr;
    uint16_t b_xtl, b_ytl, b_xtr, b_ytr, b_xbl, b_ybl, b_xbr, b_ybr;

    c3m1_lens_warp_vga_q4_ex(x0, y0,                  warp, &t_xtl, &t_ytl);
    c3m1_lens_warp_vga_q4_ex(x1, y0,                  warp, &t_xtr, &t_ytr);
    c3m1_lens_warp_vga_q4_ex(x0, (uint16_t)(y0 + 7U), warp, &t_xbl, &t_ybl);
    c3m1_lens_warp_vga_q4_ex(x1, (uint16_t)(y0 + 7U), warp, &t_xbr, &t_ybr);

    c3m1_lens_warp_vga_q4_ex(x0, (uint16_t)(y0 + 8U),  warp, &b_xtl, &b_ytl);
    c3m1_lens_warp_vga_q4_ex(x1, (uint16_t)(y0 + 8U),  warp, &b_xtr, &b_ytr);
    c3m1_lens_warp_vga_q4_ex(x0, (uint16_t)(y0 + 15U), warp, &b_xbl, &b_ybl);
    c3m1_lens_warp_vga_q4_ex(x1, (uint16_t)(y0 + 15U), warp, &b_xbr, &b_ybr);

    const uint16_t xs[8] = { t_xtl, t_xtr, t_xbl, t_xbr, b_xtl, b_xtr, b_xbl, b_xbr };
    const uint16_t ys[8] = { t_ytl, t_ytr, t_ybl, t_ybr, b_ytl, b_ytr, b_ybl, b_ybr };
    uint16_t sx_min = xs[0], sx_max = xs[0], sy_min = ys[0], sy_max = ys[0];
    for (uint8_t k = 1U; k < 8U; k++)
    {
        if (xs[k] < sx_min) sx_min = xs[k]; else if (xs[k] > sx_max) sx_max = xs[k];
        if (ys[k] < sy_min) sy_min = ys[k]; else if (ys[k] > sy_max) sy_max = ys[k];
    }

    const uint8_t interior = (sx_min > 16U && sy_min > 16U) ? 1U : 0U;

    warp_tile_t tile;
    warp_tile_precompute_box(&tile, sx_min, sx_max, sy_min, sy_max, s_ring_rows, s_mod34);

    jpeg_warp_sample_8rows_color(&tile, t_xtl, t_ytl, t_xtr, t_ytr, t_xbl, t_ybl, t_xbr, t_ybr,
                                 interior, warp->cx, warp->cy, vig_scale, ccm, srgb, use_fast_srgb,
                                 y_top, cb_top, cr_top);
    jpeg_warp_sample_8rows_color(&tile, b_xtl, b_ytl, b_xtr, b_ytr, b_xbl, b_ybl, b_xbr, b_ybr,
                                 interior, warp->cx, warp->cy, vig_scale, ccm, srgb, use_fast_srgb,
                                 bot->y, bot->cb, bot->cr);
}

static uint8_t __attribute__((noinline, optimize("O2"))) jpeg_encode_bayer_vga_color(
    const c3m1_jpeg_ctx_t *ctx,
    uint32_t *out_total_bytes)
{
    jstream_t js;
    memset(&js, 0, sizeof(js));
    js.ctx = ctx;

    write_jpeg_headers(&js);
    if (js.io_err)
    {
        return 0U;
    }

    const uint16_t *const lin       = ctx->inv_gamma_12;
    const uint8_t  *const srgb      = ctx->srgb_lut;
    const uint16_t *const bl4       = ctx->bl4;
    const uint16_t        bl_g0     = bl4[0];
    const uint16_t        bl_r      = bl4[1];
    const uint16_t        bl_b      = bl4[2];
    const uint16_t        bl_g1     = bl4[3];
    const uint16_t        bl_g_avg  = (uint16_t)(((uint32_t)bl_g0 + bl_g1 + 1UL) >> 1);
    const uint16_t        wbr       = ctx->wb_r_q8;
    const uint16_t        wbb       = ctx->wb_b_q8;
    const int8_t          cx_off    = c3m1_lens_clamp_ctr_off(ctx->lens_cx_off);
    const int8_t          cy_off    = c3m1_lens_clamp_ctr_off(ctx->lens_cy_off);
    const int16_t         vig_cx    = (int16_t)(320 + (int16_t)cx_off);
    const int16_t         vig_cy    = (int16_t)(240 + (int16_t)cy_off);
    const uint32_t        vig_scale = c3m1_lens_vig_scale_q16_ex(ctx->lens_vignette, cx_off, cy_off);
    int8_t                distort   = ctx->lens_distort;
    if (distort < -100) distort = -100;
    if (distort >  100) distort =  100;
    s_jpeg_lut_en  = (ctx->lut_enable != 0U && c3m1_lut_is_active()) ? 1U : 0U;
    s_jpeg_lut_str = ctx->lut_strength;

    uint16_t wbr_n, wbg_n, wbb_n;
    color_norm_wb_q8(wbr, wbb, &wbr_n, &wbg_n, &wbb_n);
    c3m1_ccm_q8_t ccm;
    c3m1_ccm_from_wb_iso(wbr, wbb, ctx->iso, &ccm);

    nr_params_t nr;
    nr_init_params(&nr, ctx->high_iso_nr, ctx->iso, (distort != 0) ? 1U : 0U);
    nr_border_t nr_brd;
    nr_brd.usm_prev_tl = 0;
    int8_t      y_mcu[8][16];
    int8_t      cb_mcu[8][8];
    int8_t      cr_mcu[8][8];

    int32_t prev_dc_y = 0, prev_dc_cb = 0, prev_dc_cr = 0;

    if (distort != 0)
    {
        /*
         * High-acuity warped path (YCbCr 4:2:2, 16x8 MCU, Q=96 Super Fine):
         *  - |distort| <= 45: 34-row ring (s_mod34) + 16x16 super-tile + 40 bottom MCUs in s_bayer_strip[34..49]
         *  - |distort| >  45: 50-row ring (s_mod50) + per-16x8 MCU tile (warp_tile_t on leaf stack)
         *  - Piecewise-bilinear WarpRectilinear across each 16x8 MCU (4 warp calls per 128 px, <0.06 px err)
         *  - Malvar 5x5 full-res Green + smooth (R-G)/(B-G) constant-hue reconstruction
         */
        jpeg_build_wb_luts(lin, bl4, wbr_n, wbg_n, wbb_n, ctx->exp_num, ctx->exp_den, ctx->iso);
        const uint8_t use_fast_srgb = (memcmp(srgb, s_srgb_ref256, 256U) == 0) ? 1U : 0U;
        c3m1_lens_warp_t warp;
        c3m1_lens_warp_init(&warp, distort, cx_off, cy_off);
        const uint16_t chk_x[3] = { 0U, (uint16_t)warp.cx, 639U };

        /* Verify exact worst-case 16-row super-tile Bayer ring span before engaging 34-row ring */
        uint8_t use_super16 = 0U;
        if (distort >= -45 && distort <= 45)
        {
            uint16_t max_span16 = 0U;
            static const uint16_t s_chk_y0[2] = { 0U, 464U };
            for (uint8_t yi = 0U; yi < 2U; yi++)
            {
                uint16_t req = 3U, lo = JPEG_H - 1U;
                for (uint8_t k = 0U; k < 3U; k++)
                {
                    uint16_t sx_q4, sy_t, sy_b;
                    c3m1_lens_warp_vga_q4_ex(chk_x[k], s_chk_y0[yi], &warp, &sx_q4, &sy_t);
                    c3m1_lens_warp_vga_q4_ex(chk_x[k], (uint16_t)(s_chk_y0[yi] + 15U), &warp, &sx_q4, &sy_b);
                    uint16_t hi = ((sy_b >> 4) + 3U < JPEG_H) ? (uint16_t)((sy_b >> 4) + 3U) : (uint16_t)(JPEG_H - 1U);
                    uint16_t mn = ((sy_t >> 4) > 2U) ? (uint16_t)((sy_t >> 4) - 2U) : 0U;
                    if (hi > req) req = hi;
                    if (mn < lo)  lo  = mn;
                }
                uint16_t sp = (uint16_t)(req - lo + 1U);
                if (sp > max_span16) max_span16 = sp;
            }
            if (max_span16 <= BAYER_RING_SUPER_MOD)
            {
                use_super16 = 1U;
            }
        }

        uint16_t next_fifo_row = 0U;

        if (use_super16)
        {
            /*
             * 16x16 Super-Tile fast path (max_span16 <= 34):
             *  - 34-row Bayer ring (s_bayer_strip[0..33]) + 40 bottom 16x8 MCUs (s_bayer_strip[34..49], 10,240 B)
             *  - Halves warp_tile_precompute_box calls from 2,400 -> 1,200 (100% bit-exact with 16x8!)
             */
            mcu_buf_422_t *const bot_row = jpeg_super16_bot_row();

            for (uint8_t mcu_y = 0U; mcu_y < MCU_ROWS; mcu_y = (uint8_t)(mcu_y + 2U))
            {
                const uint16_t y0    = (uint16_t)mcu_y * 8U;
                const uint16_t y_bot = (uint16_t)(y0 + 15U);

                uint16_t req_max = 3U;
                for (uint8_t k = 0U; k < 3U; k++)
                {
                    uint16_t sx_q4, sy_q4;
                    c3m1_lens_warp_vga_q4_ex(chk_x[k], y_bot, &warp, &sx_q4, &sy_q4);
                    uint16_t sy0 = (uint16_t)(sy_q4 >> 4);
                    uint16_t hi  = (sy0 + 3U < JPEG_H) ? (uint16_t)(sy0 + 3U) : (uint16_t)(JPEG_H - 1U);
                    if (hi > req_max) req_max = hi;
                }
                while (next_fifo_row <= req_max && next_fifo_row < JPEG_H)
                {
                    ctx->read_row_fn(ctx->user, s_bayer_strip[s_mod34[next_fifo_row]]);
                    next_fifo_row++;
                }

                for (uint8_t mcu_x = 0U; mcu_x < MCU_COLS; mcu_x++)
                {
                    const uint16_t x0 = (uint16_t)mcu_x * 16U;
                    jpeg_warp_fill_super16_color(x0, y0, &warp,
                                                 vig_scale, &ccm, srgb, use_fast_srgb,
                                                 y_mcu, cb_mcu, cr_mcu, &bot_row[mcu_x]);

                    jpeg_nr_and_encode_mcu(&js, &nr, &nr_brd, mcu_x, mcu_y,
                                           y_mcu, cb_mcu, cr_mcu,
                                           &prev_dc_y, &prev_dc_cb, &prev_dc_cr);
                    if (js.io_err) return 0U;
                }

                const uint8_t mcu_y1 = (uint8_t)(mcu_y + 1U);
                for (uint8_t mcu_x = 0U; mcu_x < MCU_COLS; mcu_x++)
                {
                    jpeg_nr_and_encode_mcu(&js, &nr, &nr_brd, mcu_x, mcu_y1,
                                           bot_row[mcu_x].y, bot_row[mcu_x].cb, bot_row[mcu_x].cr,
                                           &prev_dc_y, &prev_dc_cb, &prev_dc_cr);
                    if (js.io_err) return 0U;
                }
            }
        }
        else
        {
            for (uint8_t mcu_y = 0U; mcu_y < MCU_ROWS; mcu_y++)
            {
                const uint16_t y0    = (uint16_t)mcu_y * 8U;
                const uint16_t y_bot = (uint16_t)(y0 + 7U);

                /* Advance FIFO to cover max source Bayer row (+3 margin for Malvar 5x5 G & R/B cdiff) */
                uint16_t req_max = 3U;
                for (uint8_t k = 0U; k < 3U; k++)
                {
                    uint16_t sx_q4, sy_q4;
                    c3m1_lens_warp_vga_q4_ex(chk_x[k], y_bot, &warp, &sx_q4, &sy_q4);
                    uint16_t sy0 = (uint16_t)(sy_q4 >> 4);
                    uint16_t hi  = (sy0 + 3U < JPEG_H) ? (uint16_t)(sy0 + 3U) : (uint16_t)(JPEG_H - 1U);
                    if (hi > req_max) req_max = hi;
                }
                while (next_fifo_row <= req_max && next_fifo_row < JPEG_H)
                {
                    ctx->read_row_fn(ctx->user, s_bayer_strip[s_mod50[next_fifo_row]]);
                    next_fifo_row++;
                }

                for (uint8_t mcu_x = 0U; mcu_x < MCU_COLS; mcu_x++)
                {
                    const uint16_t x0 = (uint16_t)mcu_x * 16U;
                    const uint16_t x1 = (uint16_t)(x0 + 15U);

                    /* Evaluate WarpRectilinear at the 4 corners of this 16x8 MCU */
                    uint16_t xtl, ytl, xtr, ytr, xbl, ybl, xbr, ybr;
                    c3m1_lens_warp_vga_q4_ex(x0, y0,    &warp, &xtl, &ytl);
                    c3m1_lens_warp_vga_q4_ex(x1, y0,    &warp, &xtr, &ytr);
                    c3m1_lens_warp_vga_q4_ex(x0, y_bot, &warp, &xbl, &ybl);
                    c3m1_lens_warp_vga_q4_ex(x1, y_bot, &warp, &xbr, &ybr);

                    jpeg_warp_fill_mcu_color(xtl, ytl, xtr, ytr, xbl, ybl, xbr, ybr,
                                             warp.cx, warp.cy, vig_scale, &ccm, srgb, use_fast_srgb, y_mcu, cb_mcu, cr_mcu);

                    jpeg_nr_and_encode_mcu(&js, &nr, &nr_brd, mcu_x, mcu_y,
                                           y_mcu, cb_mcu, cr_mcu,
                                           &prev_dc_y, &prev_dc_cb, &prev_dc_cr);

                    if (js.io_err)
                    {
                        return 0U;
                    }
                }
            }
        }

        js_flush_bits(&js);
        js_put_byte(&js, 0xFFU);
        js_put_byte(&js, 0xD9U); /* EOI */
        js_flush(&js);

        if (!js.io_err && out_total_bytes != NULL)
        {
            *out_total_bytes = js.total_bytes;
        }
        return js.io_err ? 0U : 1U;
    }

    /* At ISO >= 800 with NR ON, fall back from 5x5 sharpening to smooth 3x3 bilinear (faster + zero noise boost) */
    const uint8_t use_malvar  = (ctx->anti_alias && !nr.use_bilin_nr) ? 1U : 0U;
    const uint8_t raw_imp_thr = nr.raw_imp_thr;
    const uint16_t *lin_g, *lin_r, *lin_b;
    jpeg_build_unstep_lin3(lin, bl4, ctx->exp_num, ctx->exp_den, ctx->iso, &lin_g, &lin_r, &lin_b);

    for (uint8_t mcu_y = 0; mcu_y < MCU_ROWS; mcu_y++)
    {
        /* Fill 12-row sliding Bayer strip (rows 0..1 = top border, rows 2..9 = active 8 rows, rows 10..11 = bottom border) */
        if (mcu_y == 0U)
        {
            for (uint8_t r = 2U; r <= 11U; r++)
            {
                ctx->read_row_fn(ctx->user, s_bayer_strip[r]);
            }
            /* Parity-preserving top mirror: row -2 -> row +2 (strip[4]), row -1 -> row +1 (strip[3]) */
            memcpy(s_bayer_strip[0], s_bayer_strip[4], RAW_STRIDE);
            memcpy(s_bayer_strip[1], s_bayer_strip[3], RAW_STRIDE);
        }
        else if (mcu_y < (MCU_ROWS - 1U))
        {
            memcpy(s_bayer_strip[0], s_bayer_strip[8],  RAW_STRIDE);
            memcpy(s_bayer_strip[1], s_bayer_strip[9],  RAW_STRIDE);
            memcpy(s_bayer_strip[2], s_bayer_strip[10], RAW_STRIDE);
            memcpy(s_bayer_strip[3], s_bayer_strip[11], RAW_STRIDE);
            for (uint8_t r = 4U; r <= 11U; r++)
            {
                ctx->read_row_fn(ctx->user, s_bayer_strip[r]);
            }
        }
        else
        {
            /* Last strip (rows 472..479): 6 raw rows left in FIFO (474..479 -> strip[4..9]) */
            memcpy(s_bayer_strip[0], s_bayer_strip[8],  RAW_STRIDE);
            memcpy(s_bayer_strip[1], s_bayer_strip[9],  RAW_STRIDE);
            memcpy(s_bayer_strip[2], s_bayer_strip[10], RAW_STRIDE);
            memcpy(s_bayer_strip[3], s_bayer_strip[11], RAW_STRIDE);
            for (uint8_t r = 4U; r <= 9U; r++)
            {
                ctx->read_row_fn(ctx->user, s_bayer_strip[r]);
            }
            /* Parity-preserving bottom mirror: row 480 -> row 478 (strip[8]), row 481 -> row 477 (strip[7]) */
            memcpy(s_bayer_strip[10], s_bayer_strip[8], RAW_STRIDE);
            memcpy(s_bayer_strip[11], s_bayer_strip[7], RAW_STRIDE);
        }

        for (uint8_t mcu_x = 0; mcu_x < MCU_COLS; mcu_x++)
        {
            const uint16_t x0 = (uint16_t)mcu_x * 16U;

            for (uint8_t dy = 0; dy < 8U; dy++)
            {
                const uint8_t *rp2 = s_bayer_strip[dy];      /* y - 2 */
                const uint8_t *rp  = s_bayer_strip[dy + 1U]; /* y - 1 */
                const uint8_t *rc  = s_bayer_strip[dy + 2U]; /* y     */
                const uint8_t *rn  = s_bayer_strip[dy + 3U]; /* y + 1 */
                const uint8_t *rn2 = s_bayer_strip[dy + 4U]; /* y + 2 */
                const uint8_t  even_y = (uint8_t)((dy & 1U) == 0U);
                const uint16_t py = (uint16_t)((uint16_t)mcu_y * 8U + dy);
                const int32_t  vdy = (int32_t)py - (int32_t)vig_cy;
                const uint32_t vdy2 = (uint32_t)(vdy * vdy);
                uint32_t vig_gq8 = 256UL;
                int32_t  cb_even = 0L, cr_even = 0L;
                uint8_t  row_r[16], row_g[16], row_b[16];

                for (uint8_t dx = 0; dx < 16U; dx++)
                {
                    const uint16_t x   = (uint16_t)(x0 + dx);
                    const uint16_t xm  = (x > 0U) ? (uint16_t)(x - 1U) : 1U;
                    const uint16_t xp  = (x + 1U < 640U) ? (uint16_t)(x + 1U) : 638U;
                    const uint8_t  even_x = (uint8_t)((dx & 1U) == 0U);

                    uint16_t r12, g12, b12;
                    /* GRBG layout: (even_y,even_x)=G, (even_y,odd_x)=R, (odd_y,even_x)=B, (odd_y,odd_x)=G */
                    if (use_malvar)
                    {
                        /* Malvar-He-Cutler 5x5 gradient-corrected demosaic (ISO < 800 or NR OFF) */
                        const uint16_t xm2 = (x > 1U) ? (uint16_t)(x - 2U) : (uint16_t)(2U - x);
                        const uint16_t xp2 = (x + 2U < 640U) ? (uint16_t)(x + 2U) : (uint16_t)(x - 2U);
                        uint8_t c_raw = rc[x];
                        if (raw_imp_thr != 0U)
                        {
                            if (even_y == even_x)
                            {
                                c_raw = bayer_despeckle_u8(c_raw, rp[xm], rp[xp], rn[xm], rn[xp], raw_imp_thr);
                            }
                            else
                            {
                                c_raw = bayer_despeckle_u8(c_raw, rc[xm2], rc[xp2], rp2[x], rn2[x], raw_imp_thr);
                            }
                        }
                        int32_t rv, gv, bv;
                        if (even_y)
                        {
                            if (even_x)
                            {
                                /* G on R row */
                                int32_t c_val = (int32_t)lin_g[c_raw];
                                int32_t diag = (int32_t)lin_g[rp[xm]] + (int32_t)lin_g[rp[xp]] +
                                               (int32_t)lin_g[rn[xm]] + (int32_t)lin_g[rn[xp]];
                                int32_t h2   = (int32_t)lin_g[rc[xm2]] + (int32_t)lin_g[rc[xp2]];
                                int32_t v2   = (int32_t)lin_g[rp2[x]]  + (int32_t)lin_g[rn2[x]];
                                gv = c_val;
                                rv = (10 * c_val + 8 * ((int32_t)lin_r[rc[xm]] + (int32_t)lin_r[rc[xp]]) -
                                      2 * (diag + h2) + v2 + 8) >> 4;
                                bv = (10 * c_val + 8 * ((int32_t)lin_b[rp[x]]  + (int32_t)lin_b[rn[x]])  -
                                      2 * (diag + v2) + h2 + 8) >> 4;
                            }
                            else
                            {
                                /* R site */
                                int32_t c_val = (int32_t)lin_r[c_raw];
                                int32_t hv1  = (int32_t)lin_g[rc[xm]] + (int32_t)lin_g[rc[xp]] +
                                               (int32_t)lin_g[rp[x]]  + (int32_t)lin_g[rn[x]];
                                int32_t hv2  = (int32_t)lin_r[rc[xm2]] + (int32_t)lin_r[rc[xp2]] +
                                               (int32_t)lin_r[rp2[x]]  + (int32_t)lin_r[rn2[x]];
                                int32_t diag = (int32_t)lin_b[rp[xm]] + (int32_t)lin_b[rp[xp]] +
                                               (int32_t)lin_b[rn[xm]] + (int32_t)lin_b[rn[xp]];
                                rv = c_val;
                                gv = (4 * c_val + 2 * hv1 - hv2 + 4) >> 3;
                                bv = (12 * c_val + 4 * diag - 3 * hv2 + 8) >> 4;
                            }
                        }
                        else
                        {
                            if (even_x)
                            {
                                /* B site */
                                int32_t c_val = (int32_t)lin_b[c_raw];
                                int32_t hv1  = (int32_t)lin_g[rc[xm]] + (int32_t)lin_g[rc[xp]] +
                                               (int32_t)lin_g[rp[x]]  + (int32_t)lin_g[rn[x]];
                                int32_t hv2  = (int32_t)lin_b[rc[xm2]] + (int32_t)lin_b[rc[xp2]] +
                                               (int32_t)lin_b[rp2[x]]  + (int32_t)lin_b[rn2[x]];
                                int32_t diag = (int32_t)lin_r[rp[xm]] + (int32_t)lin_r[rp[xp]] +
                                               (int32_t)lin_r[rn[xm]] + (int32_t)lin_r[rn[xp]];
                                bv = c_val;
                                gv = (4 * c_val + 2 * hv1 - hv2 + 4) >> 3;
                                rv = (12 * c_val + 4 * diag - 3 * hv2 + 8) >> 4;
                            }
                            else
                            {
                                /* G on B row */
                                int32_t c_val = (int32_t)lin_g[c_raw];
                                int32_t diag = (int32_t)lin_g[rp[xm]] + (int32_t)lin_g[rp[xp]] +
                                               (int32_t)lin_g[rn[xm]] + (int32_t)lin_g[rn[xp]];
                                int32_t h2   = (int32_t)lin_g[rc[xm2]] + (int32_t)lin_g[rc[xp2]];
                                int32_t v2   = (int32_t)lin_g[rp2[x]]  + (int32_t)lin_g[rn2[x]];
                                gv = c_val;
                                bv = (10 * c_val + 8 * ((int32_t)lin_b[rc[xm]] + (int32_t)lin_b[rc[xp]]) -
                                      2 * (diag + h2) + v2 + 8) >> 4;
                                rv = (10 * c_val + 8 * ((int32_t)lin_r[rp[x]]  + (int32_t)lin_r[rn[x]])  -
                                      2 * (diag + v2) + h2 + 8) >> 4;
                            }
                        }
                        r12 = (rv <= 0) ? 0U : ((rv > 4064) ? 4064U : (uint16_t)rv);
                        g12 = (gv <= 0) ? 0U : ((gv > 4064) ? 4064U : (uint16_t)gv);
                        b12 = (bv <= 0) ? 0U : ((bv > 4064) ? 4064U : (uint16_t)bv);
                    }
                    else
                    {
                        uint8_t c_raw = rc[x];
                        if (raw_imp_thr != 0U)
                        {
                            if (even_y == even_x)
                            {
                                c_raw = bayer_despeckle_u8(c_raw, rp[xm], rp[xp], rn[xm], rn[xp], raw_imp_thr);
                            }
                            else
                            {
                                const uint16_t xm2 = (x > 1U) ? (uint16_t)(x - 2U) : (uint16_t)(2U - x);
                                const uint16_t xp2 = (x + 2U < 640U) ? (uint16_t)(x + 2U) : (uint16_t)(x - 2U);
                                c_raw = bayer_despeckle_u8(c_raw, rc[xm2], rc[xp2], rp2[x], rn2[x], raw_imp_thr);
                            }
                        }
                        if (even_y)
                        {
                            if (even_x)
                            {
                                /* G site */
                                g12 = lin_g[c_raw];
                                r12 = (uint16_t)(((uint32_t)lin_r[rc[xm]] + lin_r[rc[xp]]) >> 1);
                                b12 = (uint16_t)(((uint32_t)lin_b[rp[x]]  + lin_b[rn[x]])  >> 1);
                            }
                            else
                            {
                                /* R site */
                                r12 = lin_r[c_raw];
                                g12 = (uint16_t)(((uint32_t)lin_g[rc[xm]] + lin_g[rc[xp]] + lin_g[rp[x]] + lin_g[rn[x]]) >> 2);
                                b12 = (uint16_t)(((uint32_t)lin_b[rp[xm]] + lin_b[rp[xp]] + lin_b[rn[xm]] + lin_b[rn[xp]]) >> 2);
                            }
                        }
                        else
                        {
                            if (even_x)
                            {
                                /* B site */
                                b12 = lin_b[c_raw];
                                g12 = (uint16_t)(((uint32_t)lin_g[rc[xm]] + lin_g[rc[xp]] + lin_g[rp[x]] + lin_g[rn[x]]) >> 2);
                                r12 = (uint16_t)(((uint32_t)lin_r[rp[xm]] + lin_r[rp[xp]] + lin_r[rn[xm]] + lin_r[rn[xp]]) >> 2);
                            }
                            else
                            {
                                /* G site */
                                g12 = lin_g[c_raw];
                                b12 = (uint16_t)(((uint32_t)lin_b[rc[xm]] + lin_b[rc[xp]]) >> 1);
                                r12 = (uint16_t)(((uint32_t)lin_r[rp[x]]  + lin_r[rn[x]])  >> 1);
                            }
                        }
                    }

                    uint16_t bl_g_site = (even_y == even_x) ? (even_y ? bl_g0 : bl_g1) : bl_g_avg;
                    uint16_t rl = lin_sub(r12, bl_r);
                    uint16_t gl = lin_sub(g12, bl_g_site);
                    uint16_t bl = lin_sub(b12, bl_b);
                    if (vig_scale != 0UL)
                    {
                        if ((dx & 3U) == 0U)
                        {
                            int32_t  vdx = (int32_t)x + 1 - (int32_t)vig_cx;
                            vig_gq8 = 256UL + ((((uint32_t)(vdx * vdx) + vdy2) * vig_scale + 32768UL) >> 16);
                        }
                        uint32_t rr  = ((uint32_t)rl * vig_gq8 + 128UL) >> 8;
                        uint32_t gg  = ((uint32_t)gl * vig_gq8 + 128UL) >> 8;
                        uint32_t bb  = ((uint32_t)bl * vig_gq8 + 128UL) >> 8;
                        rl = (rr > 4064UL) ? 4064U : (uint16_t)rr;
                        gl = (gg > 4064UL) ? 4064U : (uint16_t)gg;
                        bl = (bb > 4064UL) ? 4064U : (uint16_t)bb;
                    }

                    uint8_t sr, sg, sb;
                    color_cam12_to_srgb8_norm(rl, gl, bl, wbr_n, wbg_n, wbb_n, &ccm, srgb, &sr, &sg, &sb);
                    if (__builtin_expect(s_jpeg_lut_en != 0U, 0))
                    {
                        row_r[dx] = sr;
                        row_g[dx] = sg;
                        row_b[dx] = sb;
                    }
                    else
                    {
                        int32_t yv  = (( 77 * (int32_t)sr + 150 * (int32_t)sg +  29 * (int32_t)sb + 128) >> 8) - 128;
                        int32_t cbv = ((-43 * (int32_t)sr -  85 * (int32_t)sg + 128 * (int32_t)sb + 128) >> 8);
                        int32_t crv = ((128 * (int32_t)sr - 107 * (int32_t)sg -  21 * (int32_t)sb + 128) >> 8);

                        y_mcu[dy][dx] = (int8_t)yv;
                        if (even_x)
                        {
                            cb_even = cbv;
                            cr_even = crv;
                        }
                        else
                        {
                            uint8_t cx = (uint8_t)(dx >> 1);
                            cb_mcu[dy][cx] = clamp_i8((cb_even + cbv + 1L) >> 1);
                            cr_mcu[dy][cx] = clamp_i8((cr_even + crv + 1L) >> 1);
                        }
                    }
                }
                if (__builtin_expect(s_jpeg_lut_en != 0U, 0))
                {
                    c3m1_lut_apply_rgb8_planar(row_r, row_g, row_b, 16UL, s_jpeg_lut_str);
                    for (uint8_t dx = 0U; dx < 16U; dx++)
                    {
                        int32_t sr  = (int32_t)row_r[dx];
                        int32_t sg  = (int32_t)row_g[dx];
                        int32_t sb  = (int32_t)row_b[dx];
                        int32_t yv  = (( 77 * sr + 150 * sg +  29 * sb + 128) >> 8) - 128;
                        int32_t cbv = ((-43 * sr -  85 * sg + 128 * sb + 128) >> 8);
                        int32_t crv = ((128 * sr - 107 * sg -  21 * sb + 128) >> 8);

                        y_mcu[dy][dx] = (int8_t)yv;
                        if ((dx & 1U) == 0U)
                        {
                            cb_even = cbv;
                            cr_even = crv;
                        }
                        else
                        {
                            uint8_t cx = (uint8_t)(dx >> 1);
                            cb_mcu[dy][cx] = clamp_i8((cb_even + cbv + 1L) >> 1);
                            cr_mcu[dy][cx] = clamp_i8((cr_even + crv + 1L) >> 1);
                        }
                    }
                }
            }

            jpeg_nr_and_encode_mcu(&js, &nr, &nr_brd, mcu_x, mcu_y,
                                   y_mcu, cb_mcu, cr_mcu,
                                   &prev_dc_y, &prev_dc_cb, &prev_dc_cr);

            if (js.io_err)
            {
                return 0U;
            }
        }
    }

    js_flush_bits(&js);
    js_put_byte(&js, 0xFFU);
    js_put_byte(&js, 0xD9U); /* EOI */
    js_flush(&js);

    if (!js.io_err && out_total_bytes != NULL)
    {
        *out_total_bytes = js.total_bytes;
    }
    return js.io_err ? 0U : 1U;
}

uint8_t c3m1_jpeg_encode_bayer_vga(const c3m1_jpeg_ctx_t *ctx,
                                   uint32_t *out_total_bytes)
{
    if (out_total_bytes != NULL)
    {
        *out_total_bytes = 0UL;
    }
    if (ctx == NULL || ctx->inv_gamma_12 == NULL || ctx->srgb_lut == NULL ||
        ctx->out_buf == NULL || ctx->out_buf_size == 0U ||
        ctx->read_row_fn == NULL || ctx->write_fn == NULL)
    {
        return 0U;
    }
    c3m1_lut_vf3d_invalidate();
    if (ctx->color_mode != 0U || (ctx->lut_enable && c3m1_lut_is_mono_dedic()))
    {
        return jpeg_encode_bayer_vga_gray(ctx, out_total_bytes);
    }
    return jpeg_encode_bayer_vga_color(ctx, out_total_bytes);
}

