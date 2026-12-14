/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_dng.c
 * @brief       Programmatic DNG 1.4 (TIFF/EP) multi-IFD header builder.
 *              Layout:
 *                [0..2047]      TIFF header + IFD0 (160x120 RGB preview) + SubIFD (644x480 CFA RAW) + tag data
 *                [2048..59647]  160x120x3 uncompressed RGB preview thumbnail (57,600 B)
 *                [59648..368767] 644x480 8-bit Gamma-companded GRBG Bayer RAW (309,120 B)
 */

#include <string.h>
#include "c3m1_dng.h"
#include "c3m1_clock.h"
#include "c3m1_lut.h"

/* TIFF field types */
#define TIFF_BYTE       1U
#define TIFF_ASCII      2U
#define TIFF_SHORT      3U
#define TIFF_LONG       4U
#define TIFF_RATIONAL   5U
#define TIFF_UNDEFINED  7U
#define TIFF_SRATIONAL  10U
#define TIFF_FLOAT      11U
#define TIFF_DOUBLE     12U

static void wr16(uint8_t *buf, uint32_t off, uint16_t v)
{
    buf[off]     = (uint8_t)(v & 0xFFU);
    buf[off + 1] = (uint8_t)(v >> 8);
}

static void wr32(uint8_t *buf, uint32_t off, uint32_t v)
{
    buf[off]     = (uint8_t)(v & 0xFFU);
    buf[off + 1] = (uint8_t)((v >> 8) & 0xFFU);
    buf[off + 2] = (uint8_t)((v >> 16) & 0xFFU);
    buf[off + 3] = (uint8_t)(v >> 24);
}

static void wr32_be(uint8_t *buf, uint32_t off, uint32_t v)
{
    buf[off + 0U] = (uint8_t)(v >> 24);
    buf[off + 1U] = (uint8_t)((v >> 16) & 0xFFU);
    buf[off + 2U] = (uint8_t)((v >> 8) & 0xFFU);
    buf[off + 3U] = (uint8_t)(v & 0xFFU);
}

static void wr_u64_be(uint8_t *buf, uint32_t off, uint64_t v)
{
    wr32_be(buf, off + 0U, (uint32_t)(v >> 32));
    wr32_be(buf, off + 4U, (uint32_t)(v & 0xFFFFFFFFUL));
}

static void wr_u64_le(uint8_t *buf, uint32_t off, uint64_t v)
{
    wr32(buf, off + 0U, (uint32_t)(v & 0xFFFFFFFFUL));
    wr32(buf, off + 4U, (uint32_t)(v >> 32));
}

/*
 * Pure-integer exact rational (num / den) -> IEEE-754 binary64 bits (round-to-nearest-even).
 * Eliminates soft-float __aeabi_d* library calls (~2 KB Flash) while keeping bit-exact DNG doubles.
 * Preconditions: |num| < 2^31, 0 < den < 2^31.
 */
static uint64_t f64_rat_bits(int32_t num, uint32_t den)
{
    if (num == 0 || den == 0UL)
    {
        return 0ULL;
    }

    uint64_t sign = (num < 0) ? 1ULL : 0ULL;
    uint64_t n    = (num < 0) ? (uint64_t)(-(int64_t)num) : (uint64_t)num;
    uint64_t d    = (uint64_t)den;
    int32_t  exp  = 0;

    while (n < d)
    {
        n <<= 1;
        exp--;
    }
    while (n >= (d << 1))
    {
        d <<= 1;
        exp++;
    }

    n -= d; /* Implicit leading 1 bit removed; 0 <= n < d */
    uint64_t frac = 0ULL;
    for (uint8_t i = 0U; i < 52U; i++)
    {
        n <<= 1;
        frac <<= 1;
        if (n >= d)
        {
            n -= d;
            frac |= 1ULL;
        }
    }

    /* IEEE-754 round-to-nearest-even */
    n <<= 1;
    if (n > d || (n == d && (frac & 1ULL)))
    {
        frac++;
        if (frac == (1ULL << 52))
        {
            frac = 0ULL;
            exp++;
        }
    }

    return (sign << 63) | ((uint64_t)(uint32_t)(exp + 1023) << 52) | frac;
}

static void wr_f64_rat_be(uint8_t *buf, uint32_t off, int32_t num, uint32_t den)
{
    wr_u64_be(buf, off, f64_rat_bits(num, den));
}

static void wr_f64_rat_le(uint8_t *buf, uint32_t off, int32_t num, uint32_t den)
{
    wr_u64_le(buf, off, f64_rat_bits(num, den));
}

/*
 * Pure-integer exact rational (num / den) -> IEEE-754 binary32 (round-to-nearest-even), little-endian.
 * Used for DNG 1.4 ProfileToneCurve (0xC6FC) and ProfileLookTableData (0xC726) with 0 soft-float calls.
 */
static void wr_f32_rat_le(uint8_t *buf, uint32_t off, int32_t num, uint32_t den)
{
    if (num == 0 || den == 0UL)
    {
        wr32(buf, off, 0UL);
        return;
    }

    uint32_t sign = (num < 0) ? 1UL : 0UL;
    uint64_t n    = (num < 0) ? (uint64_t)(-(int64_t)num) : (uint64_t)num;
    uint64_t d    = (uint64_t)den;
    int32_t  exp  = 0;

    while (n < d)
    {
        n <<= 1;
        exp--;
    }
    while (n >= (d << 1))
    {
        d <<= 1;
        exp++;
    }

    n -= d; /* Implicit leading 1 bit removed; 0 <= n < d */
    uint32_t frac = 0UL;
    for (uint8_t i = 0U; i < 23U; i++)
    {
        n <<= 1;
        frac <<= 1;
        if (n >= d)
        {
            n -= d;
            frac |= 1UL;
        }
    }

    /* IEEE-754 round-to-nearest-even */
    n <<= 1;
    if (n > d || (n == d && (frac & 1UL)))
    {
        frac++;
        if (frac == (1UL << 23))
        {
            frac = 0UL;
            exp++;
        }
    }

    int32_t bexp = exp + 127;
    if (bexp <= 0)
    {
        wr32(buf, off, sign << 31);
        return;
    }
    if (bexp >= 255)
    {
        wr32(buf, off, (sign << 31) | 0x7F7FFFFFUL);
        return;
    }

    uint32_t bits = (sign << 31) | ((uint32_t)bexp << 23) | frac;
    wr32(buf, off, bits);
}

/* Piecewise-linear sRGB OETF (linear Q16 [0..65536] -> sRGB Q12 [0..4096], 68 B Flash, 0 float) */
static const uint16_t k_srgb_lo_q12[17] = {
       0U,  203U,  347U,  452U,  539U,  613U,  679U,  739U,
     794U,  846U,  894U,  939U,  982U, 1023U, 1062U, 1100U, 1136U,
};
static const uint16_t k_srgb_hi_q12[17] = {
       0U, 1136U, 1592U, 1926U, 2200U, 2436U, 2646U, 2837U,
    3012U, 3175U, 3327U, 3471U, 3608U, 3738U, 3862U, 3981U, 4096U,
};

static uint16_t dng_lin_q16_to_srgb_q12(uint32_t y_lin_q16)
{
    if (y_lin_q16 >= 65536UL)
    {
        return 4096U;
    }
    if (y_lin_q16 < 4096UL)
    {
        uint32_t s = y_lin_q16 >> 8;
        uint32_t f = y_lin_q16 & 255UL;
        return (uint16_t)(k_srgb_lo_q12[s] +
                          (((uint32_t)(k_srgb_lo_q12[s + 1U] - k_srgb_lo_q12[s]) * f + 128UL) >> 8));
    }
    uint32_t s = y_lin_q16 >> 12;
    uint32_t f = y_lin_q16 & 4095UL;
    return (uint16_t)(k_srgb_hi_q12[s] +
                      (((uint32_t)(k_srgb_hi_q12[s + 1U] - k_srgb_hi_q12[s]) * f + 2048UL) >> 12));
}

/*
 * Build DNG 1.4 OpcodeList3 (0xC74E) payload in mandatory BIG-ENDIAN byte order:
 *   1. FixVignetteRadial (ID=3, g(r) = 1 + k0*r^2) runs first in original sensor coordinates.
 *   2. WarpRectilinear   (ID=1, single plane, r_src = r*(1 + kr1*r^2)) runs second.
 * Returns exact payload length in bytes (0 if both parameters are zero or lens == NULL).
 */
static uint32_t build_opcode_list3(uint8_t *dst, const c3m1_dng_lens_t *lens)
{
    static const uint64_t F64_ZERO = 0x0000000000000000ULL;

    if (lens == NULL || (lens->distort == 0 && lens->vignette == 0U))
    {
        return 0UL;
    }

    int32_t cx_off = (int32_t)lens->cx_off;
    int32_t cy_off = (int32_t)lens->cy_off;
    if (cx_off < -120L) cx_off = -120L;
    if (cx_off >  120L) cx_off =  120L;
    if (cy_off < -120L) cy_off = -120L;
    if (cy_off >  120L) cy_off =  120L;

    const int32_t  cx_px   = 320L + cx_off;
    const int32_t  cy_px   = 240L + cy_off;
    const uint32_t abs_cx  = (uint32_t)((cx_off < 0L) ? -cx_off : cx_off);
    const uint32_t abs_cy  = (uint32_t)((cy_off < 0L) ? -cy_off : cy_off);
    const uint32_t dx_max  = 320UL + abs_cx;
    const uint32_t dy_max  = 240UL + abs_cy;
    const uint32_t m2      = dx_max * dx_max + dy_max * dy_max; /* 160000..323200 */
    const uint32_t dx_min  = 320UL - abs_cx;
    const uint32_t dy_min  = 240UL - abs_cy;
    const uint32_t d_min   = (dx_min < dy_min) ? dx_min : dy_min;
    const uint32_t d_min2  = d_min * d_min;

    uint32_t count = 0UL;
    uint32_t pos   = 4UL;

    if (lens->vignette != 0U)
    {
        /*
         * Decoupled physical vignette referenced to fixed m0=400 px (m0^2 = 160,000):
         *   k0_400 = vignette / 20  ->  DNG k0 = k0_400 * (m^2 / 160,000) = (vignette * m^2) / 3,200,000
         */
        uint32_t vig = (lens->vignette <= 50U) ? (uint32_t)lens->vignette : 50UL;
        wr32_be(dst, pos + 0U,  3UL);          /* Opcode ID = 3 (FixVignetteRadial) */
        wr32_be(dst, pos + 4U,  0x01030000UL); /* DNG Spec Version 1.3.0.0 */
        wr32_be(dst, pos + 8U,  1UL);          /* Flags: Optional */
        wr32_be(dst, pos + 12U, 56UL);         /* 7 x float64 = 56 B */
        pos += 16U;
        wr_f64_rat_be(dst, pos + 0U, (int32_t)(vig * m2), 3200000UL); /* k0 */
        wr_u64_be(dst, pos + 8U,  F64_ZERO);   /* k1 */
        wr_u64_be(dst, pos + 16U, F64_ZERO);   /* k2 */
        wr_u64_be(dst, pos + 24U, F64_ZERO);   /* k3 */
        wr_u64_be(dst, pos + 32U, F64_ZERO);   /* k4 */
        wr_f64_rat_be(dst, pos + 40U, cx_px, 640UL); /* cx = (320 + cx_off) / 640 */
        wr_f64_rat_be(dst, pos + 48U, cy_px, 480UL); /* cy = (240 + cy_off) / 480 */
        pos += 56U;
        count++;
    }

    if (lens->distort != 0)
    {
        int32_t dist = (int32_t)lens->distort;
        if (dist < -100L) dist = -100L;
        if (dist >  100L) dist =  100L;
        /*
         * Decoupled physical distortion referenced to fixed m0=400 px (m0^2 = 160,000):
         *   kr1_400 = dist / 500 -> DNG kr1 = kr1_400 * (m^2 / 160,000) = (dist * m^2) / 80,000,000
         *   Clamped to |kr1| <= 0.160 (12,800,000 / 80,000,000 = 4/25) to guarantee <= 47-row JPEG / <= 35-row PB ring span.
         * Max-FOV inscribed zero-black-border scale on 640x480 active area for arbitrary (cx, cy):
         *   barrel     (kr1 < 0): kr0 = 1 - kr1 * (d_min^2 / m^2)
         *   pincushion (kr1 > 0): kr0 = 1 - kr1
         */
        int32_t  kr1_num = dist * (int32_t)m2;
        uint8_t  clamped = 0U;
        if (kr1_num < -12800000L) { kr1_num = -12800000L; clamped = 1U; }
        if (kr1_num >  12800000L) { kr1_num =  12800000L; clamped = 1U; }

        int32_t  kr0_num;
        uint32_t kr0_den;
        if (kr1_num < 0L)
        {
            if (clamped)
            {
                /* kr1 = -4/25 -> kr0 = 1 + (4/25) * (d_min^2 / m^2) = (25*m^2 + 4*d_min^2) / (25*m^2) */
                kr0_num = (int32_t)(25UL * m2 + 4UL * d_min2);
                kr0_den = 25UL * m2;
            }
            else
            {
                /* kr0 = 1 - (dist/500) * (d_min^2 / 160,000) = (80,000,000 - dist*d_min^2) / 80,000,000 */
                kr0_num = (int32_t)(80000000UL + (uint32_t)(-dist) * d_min2);
                kr0_den = 80000000UL;
            }
        }
        else
        {
            kr0_num = 80000000L - kr1_num;
            kr0_den = 80000000UL;
        }

        wr32_be(dst, pos + 0U,  1UL);          /* Opcode ID = 1 (WarpRectilinear) */
        wr32_be(dst, pos + 4U,  0x01030000UL); /* DNG Spec Version 1.3.0.0 */
        wr32_be(dst, pos + 8U,  1UL);          /* Flags: Optional */
        wr32_be(dst, pos + 12U, 68UL);         /* uint32 planes + 8 x float64 = 68 B */
        pos += 16U;
        wr32_be(dst, pos, 1UL);                /* 1 plane (uniform geometric undistortion, no CA) */
        pos += 4U;
        wr_f64_rat_be(dst, pos + 0U, kr0_num, kr0_den);     /* kr0 (inscribed max-FOV scale) */
        wr_f64_rat_be(dst, pos + 8U, kr1_num, 80000000UL);  /* kr1 (DNG normalized to m^2) */
        wr_u64_be(dst, pos + 16U, F64_ZERO);   /* kr2 */
        wr_u64_be(dst, pos + 24U, F64_ZERO);   /* kr3 */
        wr_u64_be(dst, pos + 32U, F64_ZERO);   /* kt0 */
        wr_u64_be(dst, pos + 40U, F64_ZERO);   /* kt1 */
        wr_f64_rat_be(dst, pos + 48U, cx_px, 640UL); /* cx = (320 + cx_off) / 640 */
        wr_f64_rat_be(dst, pos + 56U, cy_px, 480UL); /* cy = (240 + cy_off) / 480 */
        pos += 64U;
        count++;
    }

    wr32_be(dst, 0U, count);
    return pos;
}

static void wr_entry(uint8_t *buf, uint32_t *pos, uint16_t tag, uint16_t type, uint32_t count, uint32_t val)
{
    uint32_t p = *pos;
    wr16(buf, p,      tag);
    wr16(buf, p + 2,  type);
    wr32(buf, p + 4,  count);
    wr32(buf, p + 8,  val);
    *pos = p + 12U;
}

static uint32_t alloc_data(uint32_t *data_pos, uint32_t len)
{
    uint32_t off = *data_pos;
    *data_pos = (off + len + 3U) & ~3UL; /* 4-byte align all external tag payloads */
    return off;
}

static const char *dng_color_mode_desc(uint8_t color_mode, uint32_t *out_len)
{
    if (color_mode == 1U) { *out_len = 9UL;  return "C3M1 B&W"; }
    if (color_mode == 2U) { *out_len = 12UL; return "C3M1 B&W HI"; }
    if (color_mode == 3U) { *out_len = 13UL; return "C3M1 B&W RED"; }
    if (color_mode == 4U) { *out_len = 11UL; return "C3M1 CANDY"; }
    if (color_mode == 5U) { *out_len = 13UL; return "C3M1 CANDY 2"; }
    if (color_mode == 6U) { *out_len = 11UL; return "C3M1 CLEAR"; }
    *out_len = 0UL;
    return NULL;
}

static uint32_t exif_lens_model_len(const c3m1_dng_exif_t *exif)
{
    if (exif == NULL || exif->lens_model == NULL || exif->lens_model[0] == '\0')
    {
        return 0UL;
    }
    size_t slen = strlen(exif->lens_model);
    if (slen > 31U) slen = 31U;
    return (uint32_t)(slen + 1U); /* Includes NUL terminator */
}

static uint32_t exif_pack_inline_str4(const char *s, uint32_t len)
{
    uint32_t v = 0UL;
    for (uint32_t i = 0UL; i < len && i < 4UL; i++)
    {
        uint8_t ch = (i + 1UL < len) ? (uint8_t)s[i] : 0U;
        v |= ((uint32_t)ch << (i * 8UL));
    }
    return v;
}

static void write_exif_ifd(uint8_t *out, uint32_t exif_off, uint32_t off_dt,
                           uint32_t off_exp, uint32_t off_fnum, uint32_t off_ev,
                           uint32_t off_focal, uint32_t off_lm, uint32_t lm_len,
                           const c3m1_dng_exif_t *exif)
{
    uint32_t exp_num    = (exif != NULL && exif->exp_num > 0UL && exif->exp_den > 0UL) ? exif->exp_num : 1UL;
    uint32_t exp_den    = (exif != NULL && exif->exp_num > 0UL && exif->exp_den > 0UL) ? exif->exp_den : 100UL;
    uint16_t iso        = (exif != NULL && exif->iso > 0U) ? exif->iso : 100U;
    int32_t  ev_num     = (exif != NULL && exif->ev_den > 0) ? exif->ev_num : 0;
    int32_t  ev_den     = (exif != NULL && exif->ev_den > 0) ? exif->ev_den : 3;
    uint16_t fnum_x10   = (exif != NULL) ? exif->fnum_x10   : 0U;
    uint16_t focal_x10  = (exif != NULL) ? exif->focal_x10  : 0U;
    uint16_t focal_eq35 = (exif != NULL) ? exif->focal_eq35 : 0U;
    uint8_t  exp_prog   = (exif != NULL) ? exif->exp_program : 0U;
    uint8_t  has_prog   = (exp_prog >= 1U && exp_prog <= 4U) ? 1U : 0U;
    uint8_t  has_focal  = (focal_x10 > 0U && off_focal > 0UL) ? 1U : 0U;
    uint8_t  has_eq35   = (focal_eq35 > 0U) ? 1U : 0U;
    uint8_t  has_lm     = (lm_len > 0UL && exif != NULL && exif->lens_model != NULL) ? 1U : 0U;

    wr32(out, off_exp + 0U, exp_num);
    wr32(out, off_exp + 4U, exp_den);
    if (fnum_x10 == 0U)
    {
        wr32(out, off_fnum + 0U, 0UL);
        wr32(out, off_fnum + 4U, 1UL);
    }
    else
    {
        wr32(out, off_fnum + 0U, (uint32_t)fnum_x10);
        wr32(out, off_fnum + 4U, 10UL);
    }
    wr32(out, off_ev  + 0U, (uint32_t)ev_num);
    wr32(out, off_ev  + 4U, (uint32_t)ev_den);
    if (has_focal)
    {
        if ((focal_x10 % 10U) == 0U)
        {
            wr32(out, off_focal + 0U, (uint32_t)(focal_x10 / 10U));
            wr32(out, off_focal + 4U, 1UL);
        }
        else
        {
            wr32(out, off_focal + 0U, (uint32_t)focal_x10);
            wr32(out, off_focal + 4U, 10UL);
        }
    }
    if (has_lm && lm_len > 4UL)
    {
        memcpy(&out[off_lm], exif->lens_model, lm_len - 1UL);
        out[off_lm + lm_len - 1UL] = '\0';
    }

    /* ExifIFD: 6..10 entries in strictly ascending tag order */
    uint16_t cnt = (uint16_t)(6U + (has_prog ? 1U : 0U) + (has_focal ? 1U : 0U) + (has_eq35 ? 1U : 0U) + (has_lm ? 1U : 0U));
    uint32_t p = exif_off;
    wr16(out, p, cnt);
    p += 2U;
    wr_entry(out, &p, 0x829AU, TIFF_RATIONAL,  1U,  off_exp);  /* ExposureTime */
    wr_entry(out, &p, 0x829DU, TIFF_RATIONAL,  1U,  off_fnum); /* FNumber */
    if (has_prog)
    {
        wr_entry(out, &p, 0x8822U, TIFF_SHORT, 1U,  exp_prog); /* ExposureProgram (1=M,2=P,3=A,4=S) */
    }
    wr_entry(out, &p, 0x8827U, TIFF_SHORT,     1U,  iso);      /* ISOSpeedRatings */
    wr_entry(out, &p, 0x9003U, TIFF_ASCII,     20U, off_dt);  /* DateTimeOriginal */
    wr_entry(out, &p, 0x9004U, TIFF_ASCII,     20U, off_dt);  /* DateTimeDigitized */
    wr_entry(out, &p, 0x9204U, TIFF_SRATIONAL, 1U,  off_ev);  /* ExposureBiasValue */
    if (has_focal)
    {
        wr_entry(out, &p, 0x920AU, TIFF_RATIONAL, 1U, off_focal);  /* FocalLength */
    }
    if (has_eq35)
    {
        wr_entry(out, &p, 0xA405U, TIFF_SHORT,    1U, focal_eq35); /* FocalLengthIn35mmFilm */
    }
    if (has_lm)
    {
        uint32_t lm_val = (lm_len > 4UL) ? off_lm : exif_pack_inline_str4(exif->lens_model, lm_len);
        wr_entry(out, &p, 0xA434U, TIFF_ASCII, lm_len, lm_val);    /* LensModel */
    }
    wr32(out, p, 0U);
}

/*
 * SpyderCheckr 24 + Sony A7R5 (3200K G2 / 5200K G2) dual-illuminant OV7725 matrices
 * (CIE XYZ_D50 -> Camera RAW, Q10000; deduplicated across single-frame & HDR DNG):
 *   - ColorMatrix1: CalibrationIlluminant1 = 17 (Standard light A, 2856 K)
 *   - ColorMatrix2: CalibrationIlluminant2 = 21 (D65, 6504 K)
 */
static const int32_t s_color_matrix1[9] = {
     29208, -19755,  1580,
       -88,   8900,  3053,
       663,    296,  6557,
};

static const int32_t s_color_matrix2[9] = {
     20229,  -8752, -2076,
     -1256,   9677,  1339,
       131,   1120,  4682,
};

static void wr_color_matrix(uint8_t *out, uint32_t off, const int32_t mat[9])
{
    for (uint8_t i = 0U; i < 9U; i++)
    {
        wr32(out, off + (uint32_t)i * 8U + 0U, (uint32_t)mat[i]);
        wr32(out, off + (uint32_t)i * 8U + 4U, 10000U);
    }
}

/* Universal OV7725 ISO-scaled NoiseProfile (Var(x) = S*x + O, DNG 1.3+ 0xC761):
 *   - S(iso) = 8.85e-4 * (iso / 100)       : photon shot noise scales linearly with analog gain
 *   - O(iso) = 1.00e-6 * (iso / 100)^2     : 60 dB datasheet DR read noise scales with gain^2
 */
static void wr_noise_profile(uint8_t *out, uint32_t off, uint16_t iso)
{
    uint32_t g_iso = (iso >= 100U) ? (uint32_t)iso : 100UL;
    if (g_iso > 3200UL) g_iso = 3200UL;
    int32_t s_num = (int32_t)(885UL * g_iso);               /* S = s_num / 1e8 */
    int32_t o_num = (int32_t)((g_iso * g_iso + 5UL) / 10UL);/* O = o_num / 1e9 = 1e-6 * (iso/100)^2 */
    for (uint8_t ch = 0U; ch < 3U; ch++)
    {
        wr_f64_rat_le(out, off + (uint32_t)ch * 16U + 0U, s_num, 100000000UL);
        wr_f64_rat_le(out, off + (uint32_t)ch * 16U + 8U, o_num, 1000000000UL);
    }
}

static const char s_make[]   = "CAYE";
static const char s_model[]  = "C3M1";
static const char s_unique[] = "CAYE C3M1";

typedef struct
{
    uint8_t     valid;
    uint32_t    off_priv;
    uint32_t    priv_len;
    uint32_t    off_pname;
    uint32_t    pname_len;
    uint32_t    off_ptc;
    uint32_t    ptc_count;
    uint32_t    off_lt_dims;
    uint32_t    off_lt_data;
    uint32_t    lt_count;
    uint32_t    lt_h;
    uint32_t    lt_s;
    uint32_t    lt_v;
    uint32_t    total_tail_bytes;
    const char *pname_str;
} dng_look_layout_t;

static uint8_t dng_look_is_valid(const c3m1_dng_look_t *look)
{
    if (look == NULL)
    {
        return 0U;
    }
    if (look->mode == C3M1_DNG_LOOK_MONO)
    {
        uint32_t wsum = (uint32_t)look->mono_wr + (uint32_t)look->mono_wg + (uint32_t)look->mono_wb;
        return (look->mono_tone256 != NULL && wsum == 256UL) ? 1U : 0U;
    }
    if (look->mode == C3M1_DNG_LOOK_COLOR3D)
    {
        return (look->color_lut2187 != NULL) ? 1U : 0U;
    }
    return 0U;
}

static void dng_compute_look_layout(const c3m1_dng_look_t *look, uint32_t tail_base, dng_look_layout_t *ly)
{
    static const char s_default_pname[] = "C3M1 Look";
    memset(ly, 0, sizeof(*ly));
    if (!dng_look_is_valid(look))
    {
        return;
    }

    size_t slen = 0U;
    while (slen < (sizeof(look->profile_name) - 1U) && look->profile_name[slen] != '\0')
    {
        slen++;
    }
    if (slen >= 4U)
    {
        ly->pname_str = look->profile_name;
        ly->pname_len = (uint32_t)(slen + 1U); /* >= 5 -> always external offset, never inline */
    }
    else
    {
        ly->pname_str = s_default_pname;
        ly->pname_len = (uint32_t)sizeof(s_default_pname);
    }

    uint32_t pos = tail_base;
    ly->valid     = 1U;
    ly->priv_len  = (look->mode == C3M1_DNG_LOOK_MONO) ? C3M1_DNG_PRIV_MONO_BYTES : C3M1_DNG_PRIV_LUT_BYTES;
    ly->off_priv  = alloc_data(&pos, ly->priv_len);
    ly->off_pname = alloc_data(&pos, ly->pname_len);
    ly->ptc_count = 66UL; /* 33 x (x, y) float32 pairs = 264 B */
    ly->off_ptc   = alloc_data(&pos, ly->ptc_count * 4UL);
    ly->off_lt_dims = alloc_data(&pos, 12UL);

    if (look->mode == C3M1_DNG_LOOK_MONO)
    {
        ly->lt_h = 12UL;
        ly->lt_s = 2UL;
        ly->lt_v = 1UL;
    }
    else
    {
        ly->lt_h = 12UL;
        ly->lt_s = 4UL;
        ly->lt_v = 4UL;
    }
    ly->lt_count         = ly->lt_h * ly->lt_s * ly->lt_v * 3UL;
    ly->off_lt_data      = alloc_data(&pos, ly->lt_count * 4UL);
    ly->total_tail_bytes = pos - tail_base;
}

static void dng_build_header_common(uint8_t *out,
                                    uint8_t is_hdr,
                                    const uint16_t inv_gamma_12[256],
                                    const uint16_t bl4[4],
                                    uint16_t white_level,
                                    int32_t baseline_ev_x100,
                                    uint16_t wb_r_q8,
                                    uint16_t wb_b_q8,
                                    const c3m1_dng_exif_t *exif,
                                    const c3m1_dng_lens_t *lens,
                                    const c3m1_dng_look_t *look)
{
    char s_dt[20];
    c3m1_clock_format_exif(s_dt);

    memset(out, 0, C3M1_DNG_HEADER_SIZE);

    /* TIFF Little-Endian Header */
    out[0] = 'I';
    out[1] = 'I';
    wr16(out, 2U, 42U);
    wr32(out, 4U, 8U); /* IFD0 offset */

    uint8_t op3_buf[160];
    uint32_t op3_len = build_opcode_list3(op3_buf, lens);
    uint8_t has_op3  = (op3_len > 0UL) ? 1U : 0U;

    uint32_t desc_len = 0UL;
    const char *desc_str = (exif != NULL) ? dng_color_mode_desc(exif->color_mode, &desc_len) : NULL;
    uint8_t has_desc = (desc_str != NULL && desc_len > 0UL) ? 1U : 0U;

    const uint32_t raw_bytes = is_hdr ? C3M1_DNG_HDR_RAW_BYTES : C3M1_DNG_RAW_BYTES;
    dng_look_layout_t look_ly;
    dng_compute_look_layout(look, C3M1_DNG_RAW_OFFSET + raw_bytes, &look_ly);
    const uint8_t has_look = look_ly.valid;

    const uint16_t ifd0_cnt    = (uint16_t)((has_desc ? 30U : 29U) + (is_hdr ? 1U : 0U) + (has_look ? 6U : 0U));
    const uint32_t ifd0_off    = 8U;
    const uint32_t subifd_off  = (ifd0_off + 2U + (uint32_t)ifd0_cnt * 12U + 4U + 3U) & ~3UL;
    const uint16_t subifd_cnt  = (uint16_t)((has_op3 ? 25U : 24U) - (is_hdr ? 1U : 0U));
    const uint32_t exififd_off = (subifd_off + 2U + (uint32_t)subifd_cnt * 12U + 4U + 3U) & ~3UL;
    const uint32_t lm_len      = exif_lens_model_len(exif);
    const uint32_t exif_cnt    = 6UL + ((exif != NULL && exif->exp_program >= 1U && exif->exp_program <= 4U) ? 1UL : 0UL)
                                     + ((exif != NULL && exif->focal_x10 > 0U) ? 1UL : 0UL)
                                     + ((exif != NULL && exif->focal_eq35 > 0U) ? 1UL : 0UL)
                                     + ((lm_len > 0UL) ? 1UL : 0UL);
    uint32_t data_pos          = (exififd_off + 2U + exif_cnt * 12U + 4U + 3U) & ~3UL;

    /* ---- Allocate external tag payloads ---- */
    uint32_t off_bps_rgb = alloc_data(&data_pos, 6U);
    wr16(out, off_bps_rgb + 0U, 8U);
    wr16(out, off_bps_rgb + 2U, 8U);
    wr16(out, off_bps_rgb + 4U, 8U);

    uint32_t off_desc = 0UL;
    if (has_desc)
    {
        off_desc = alloc_data(&data_pos, desc_len);
        memcpy(&out[off_desc], desc_str, desc_len);
    }

    uint32_t off_make = alloc_data(&data_pos, sizeof(s_make));
    memcpy(&out[off_make], s_make, sizeof(s_make));

    uint32_t off_model = alloc_data(&data_pos, sizeof(s_model));
    memcpy(&out[off_model], s_model, sizeof(s_model));

    uint32_t off_unique = alloc_data(&data_pos, sizeof(s_unique));
    memcpy(&out[off_unique], s_unique, sizeof(s_unique));

    uint32_t off_res = alloc_data(&data_pos, 8U);
    wr32(out, off_res + 0U, 72U);
    wr32(out, off_res + 4U, 1U);

    uint32_t off_dt = alloc_data(&data_pos, sizeof(s_dt));
    memcpy(&out[off_dt], s_dt, sizeof(s_dt));

    uint32_t off_exp   = alloc_data(&data_pos, 8U);
    uint32_t off_fnum  = alloc_data(&data_pos, 8U);
    uint32_t off_ev    = alloc_data(&data_pos, 8U);
    uint32_t off_focal = (exif != NULL && exif->focal_x10 > 0U) ? alloc_data(&data_pos, 8U) : 0UL;
    uint32_t off_lm    = (lm_len > 4UL) ? alloc_data(&data_pos, lm_len) : 0UL;

    uint32_t off_cm1 = alloc_data(&data_pos, 9U * 8U);
    wr_color_matrix(out, off_cm1, s_color_matrix1);
    uint32_t off_cm2 = alloc_data(&data_pos, 9U * 8U);
    wr_color_matrix(out, off_cm2, s_color_matrix2);

    /* AsShotNeutral (0xC628): inverse of capture AWB gains, normalized into (0, 1] */
    if (wb_r_q8 == 0U) wb_r_q8 = 256U;
    if (wb_b_q8 == 0U) wb_b_q8 = 256U;
    uint32_t wb_min = 256UL;
    if (wb_r_q8 < wb_min) wb_min = wb_r_q8;
    if (wb_b_q8 < wb_min) wb_min = wb_b_q8;
    uint32_t off_asn = alloc_data(&data_pos, 3U * 8U);
    wr32(out, off_asn + 0U,  wb_min); wr32(out, off_asn + 4U,  wb_r_q8);
    wr32(out, off_asn + 8U,  wb_min); wr32(out, off_asn + 12U, 256UL);
    wr32(out, off_asn + 16U, wb_min); wr32(out, off_asn + 20U, wb_b_q8);

    uint32_t off_bev = 0UL;
    if (is_hdr)
    {
        off_bev = alloc_data(&data_pos, 8U);
        wr32(out, off_bev + 0U, (uint32_t)baseline_ev_x100);
        wr32(out, off_bev + 4U, 100U);
    }

    uint32_t off_bl = alloc_data(&data_pos, 4U * 2U);
    if (is_hdr || bl4 == NULL)
    {
        /* HDR data is already black-subtracted -> (0,0,0,0) */
        wr16(out, off_bl + 0U, 0U);
        wr16(out, off_bl + 2U, 0U);
        wr16(out, off_bl + 4U, 0U);
        wr16(out, off_bl + 6U, 0U);
    }
    else
    {
        wr16(out, off_bl + 0U, bl4[0]); /* G0 (even row, even col) */
        wr16(out, off_bl + 2U, bl4[1]); /* R  (even row, odd col)  */
        wr16(out, off_bl + 4U, bl4[2]); /* B  (odd row, even col)  */
        wr16(out, off_bl + 6U, bl4[3]); /* G1 (odd row, odd col)   */
    }

    uint32_t off_scale = alloc_data(&data_pos, 2U * 8U);
    wr32(out, off_scale + 0U,  1U); wr32(out, off_scale + 4U,  1U);
    wr32(out, off_scale + 8U,  1U); wr32(out, off_scale + 12U, 1U);

    uint32_t off_active = alloc_data(&data_pos, 4U * 4U);
    wr32(out, off_active + 0U,  0U);
    wr32(out, off_active + 4U,  0U);
    wr32(out, off_active + 8U,  480U);
    wr32(out, off_active + 12U, 640U);

    uint32_t off_noise = alloc_data(&data_pos, 48U);
    wr_noise_profile(out, off_noise, (exif != NULL) ? exif->iso : 100U);

    uint32_t off_op3 = 0UL;
    if (has_op3)
    {
        off_op3 = alloc_data(&data_pos, op3_len);
        memcpy(&out[off_op3], op3_buf, op3_len);
    }

    uint32_t off_lin = 0UL;
    if (!is_hdr)
    {
        off_lin = alloc_data(&data_pos, 256U * 2U);
        for (uint16_t i = 0; i < 256U; i++)
        {
            wr16(out, off_lin + (uint32_t)i * 2U, inv_gamma_12[i]);
        }
    }

    /* ---- Write IFD0: 160x120 RGB Embedded Preview (tags strictly ascending) ---- */
    uint32_t p = ifd0_off;
    wr16(out, p, ifd0_cnt);
    p += 2U;

    wr_entry(out, &p, 0x00FEU, TIFF_LONG,      1U, 1U);                     /* NewSubfileType: Preview */
    wr_entry(out, &p, 0x0100U, TIFF_LONG,      1U, C3M1_DNG_THUMB_W);       /* ImageWidth = 160 */
    wr_entry(out, &p, 0x0101U, TIFF_LONG,      1U, C3M1_DNG_THUMB_H);       /* ImageLength = 120 */
    wr_entry(out, &p, 0x0102U, TIFF_SHORT,     3U, off_bps_rgb);            /* BitsPerSample = 8,8,8 */
    wr_entry(out, &p, 0x0103U, TIFF_SHORT,     1U, 1U);                     /* Compression = None */
    wr_entry(out, &p, 0x0106U, TIFF_SHORT,     1U, 2U);                     /* Photometric = RGB */
    if (has_desc)
    {
        wr_entry(out, &p, 0x010EU, TIFF_ASCII, desc_len, off_desc);         /* ImageDescription (B&W mode) */
    }
    wr_entry(out, &p, 0x010FU, TIFF_ASCII,     sizeof(s_make), off_make);   /* Make */
    wr_entry(out, &p, 0x0110U, TIFF_ASCII,     sizeof(s_model), off_model); /* Model */
    wr_entry(out, &p, 0x0111U, TIFF_LONG,      1U, C3M1_DNG_THUMB_OFFSET);  /* StripOffsets */
    wr_entry(out, &p, 0x0112U, TIFF_SHORT,     1U, 1U);                     /* Orientation = Upright */
    wr_entry(out, &p, 0x0115U, TIFF_SHORT,     1U, 3U);                     /* SamplesPerPixel = 3 */
    wr_entry(out, &p, 0x0116U, TIFF_LONG,      1U, C3M1_DNG_THUMB_H);       /* RowsPerStrip = 120 */
    wr_entry(out, &p, 0x0117U, TIFF_LONG,      1U, C3M1_DNG_THUMB_BYTES);   /* StripByteCounts = 57600 */
    wr_entry(out, &p, 0x011AU, TIFF_RATIONAL,  1U, off_res);                /* XResolution = 72 */
    wr_entry(out, &p, 0x011BU, TIFF_RATIONAL,  1U, off_res);                /* YResolution = 72 */
    wr_entry(out, &p, 0x011CU, TIFF_SHORT,     1U, 1U);                     /* PlanarConfiguration = 1 */
    wr_entry(out, &p, 0x0128U, TIFF_SHORT,     1U, 2U);                     /* ResolutionUnit = inch */
    wr_entry(out, &p, 0x0132U, TIFF_ASCII,     sizeof(s_dt), off_dt);       /* DateTime */
    wr_entry(out, &p, 0x014AU, TIFF_LONG,      1U, subifd_off);             /* SubIFDs -> RAW IFD */
    wr_entry(out, &p, 0x8769U, TIFF_LONG,      1U, exififd_off);            /* ExifIFD -> Exposure/ISO/EV */
    wr_entry(out, &p, 0x9216U, TIFF_BYTE,      4U, 0x00000001UL);           /* TIFF/EPStandardID 1.0.0.0 */
    wr_entry(out, &p, 0xC612U, TIFF_BYTE,      4U, 0x00000401UL);           /* DNGVersion 1.4.0.0 */
    wr_entry(out, &p, 0xC613U, TIFF_BYTE,      4U, 0x00000101UL);           /* DNGBackwardVersion 1.1.0.0 */
    wr_entry(out, &p, 0xC614U, TIFF_ASCII,     sizeof(s_unique), off_unique); /* UniqueCameraModel */
    wr_entry(out, &p, 0xC621U, TIFF_SRATIONAL, 9U, off_cm1);                  /* ColorMatrix1 (StdA) */
    wr_entry(out, &p, 0xC622U, TIFF_SRATIONAL, 9U, off_cm2);                  /* ColorMatrix2 (D65) */
    wr_entry(out, &p, 0xC628U, TIFF_RATIONAL,  3U, off_asn);                  /* AsShotNeutral (AWB) */
    if (is_hdr)
    {
        wr_entry(out, &p, 0xC62AU, TIFF_SRATIONAL, 1U, off_bev);              /* BaselineExposure */
    }
    if (has_look)
    {
        wr_entry(out, &p, 0xC634U, TIFF_BYTE, look_ly.priv_len, look_ly.off_priv); /* DNGPrivateData (C3PL) */
    }
    wr_entry(out, &p, 0xC65AU, TIFF_SHORT,     1U, 17U);                      /* CalibrationIlluminant1 = StdA */
    wr_entry(out, &p, 0xC65BU, TIFF_SHORT,     1U, 21U);                      /* CalibrationIlluminant2 = D65 */
    if (has_look)
    {
        wr_entry(out, &p, 0xC6F8U, TIFF_ASCII, look_ly.pname_len, look_ly.off_pname);  /* ProfileName */
        wr_entry(out, &p, 0xC6FCU, TIFF_FLOAT, look_ly.ptc_count, look_ly.off_ptc);    /* ProfileToneCurve */
        wr_entry(out, &p, 0xC725U, TIFF_LONG,  3U,                look_ly.off_lt_dims);/* ProfileLookTableDims */
        wr_entry(out, &p, 0xC726U, TIFF_FLOAT, look_ly.lt_count,  look_ly.off_lt_data);/* ProfileLookTableData */
        wr_entry(out, &p, 0xC7A4U, TIFF_LONG,  1U,                1UL);                /* ProfileLookTableEncoding = sRGB */
    }
    wr32(out, p, 0U); /* Next IFD = 0 */

    /* ---- Write SubIFD: Full-Resolution 644x480 GRBG Bayer RAW (tags strictly ascending) ---- */
    p = subifd_off;
    wr16(out, p, subifd_cnt);
    p += 2U;

    wr_entry(out, &p, 0x00FEU, TIFF_LONG,      1U, 0U);                     /* NewSubfileType: Full-res */
    wr_entry(out, &p, 0x0100U, TIFF_LONG,      1U, C3M1_DNG_RAW_W);         /* ImageWidth = 644 */
    wr_entry(out, &p, 0x0101U, TIFF_LONG,      1U, C3M1_DNG_RAW_H);         /* ImageLength = 480 */
    wr_entry(out, &p, 0x0102U, TIFF_SHORT,     1U, is_hdr ? 16U : 8U);      /* BitsPerSample */
    wr_entry(out, &p, 0x0103U, TIFF_SHORT,     1U, 1U);                     /* Compression = None */
    wr_entry(out, &p, 0x0106U, TIFF_SHORT,     1U, 32803U);                 /* Photometric = CFA */
    wr_entry(out, &p, 0x0111U, TIFF_LONG,      1U, C3M1_DNG_RAW_OFFSET);    /* StripOffsets */
    wr_entry(out, &p, 0x0115U, TIFF_SHORT,     1U, 1U);                     /* SamplesPerPixel = 1 */
    wr_entry(out, &p, 0x0116U, TIFF_LONG,      1U, C3M1_DNG_RAW_H);         /* RowsPerStrip = 480 */
    wr_entry(out, &p, 0x0117U, TIFF_LONG,      1U, is_hdr ? C3M1_DNG_HDR_RAW_BYTES : C3M1_DNG_RAW_BYTES);
    wr_entry(out, &p, 0x011CU, TIFF_SHORT,     1U, 1U);                     /* PlanarConfiguration = 1 */
    wr_entry(out, &p, 0x828DU, TIFF_SHORT,     2U, 0x00020002UL);           /* CFARepeatPatternDim 2x2 */
    wr_entry(out, &p, 0x828EU, TIFF_BYTE,      4U, 0x01020001UL);           /* CFAPattern GRBG */
    wr_entry(out, &p, 0xC616U, TIFF_BYTE,      3U, 0x00020100UL);           /* CFAPlaneColor RGB */
    wr_entry(out, &p, 0xC617U, TIFF_SHORT,     1U, 1U);                     /* CFALayout = Rectangular */
    if (!is_hdr)
    {
        wr_entry(out, &p, 0xC618U, TIFF_SHORT, 256U, off_lin);              /* LinearizationTable */
    }
    wr_entry(out, &p, 0xC619U, TIFF_SHORT,     2U, 0x00020002UL);           /* BlackLevelRepeatDim 2x2 */
    wr_entry(out, &p, 0xC61AU, TIFF_SHORT,     4U, off_bl);                 /* BlackLevel GRBG */
    wr_entry(out, &p, 0xC61DU, TIFF_LONG,      1U, is_hdr ? (uint32_t)white_level : 4064UL); /* WhiteLevel */
    wr_entry(out, &p, 0xC61EU, TIFF_RATIONAL,  2U, off_scale);              /* DefaultScale 1/1, 1/1 */
    wr_entry(out, &p, 0xC61FU, TIFF_SHORT,     2U, 0x00000000UL);           /* DefaultCropOrigin 0,0 */
    wr_entry(out, &p, 0xC620U, TIFF_SHORT,     2U, 0x01E00280UL);           /* DefaultCropSize 640x480 */
    wr_entry(out, &p, 0xC68DU, TIFF_LONG,      4U, off_active);             /* ActiveArea 0,0,480,640 */
    if (has_op3)
    {
        wr_entry(out, &p, 0xC74EU, TIFF_UNDEFINED, op3_len, off_op3);       /* OpcodeList3 (Lens Corr) */
    }
    wr_entry(out, &p, 0xC761U, TIFF_DOUBLE,    6U, off_noise);              /* NoiseProfile */
    wr32(out, p, 0U); /* Next IFD = 0 */

    write_exif_ifd(out, exififd_off, off_dt, off_exp, off_fnum, off_ev, off_focal, off_lm, lm_len, exif);
}

void c3m1_dng_build_header(uint8_t *out,
                           const uint16_t inv_gamma_12[256],
                           const uint16_t bl4[4],
                           uint16_t wb_r_q8,
                           uint16_t wb_b_q8,
                           const c3m1_dng_exif_t *exif,
                           const c3m1_dng_lens_t *lens,
                           const c3m1_dng_look_t *look)
{
    dng_build_header_common(out, 0U, inv_gamma_12, bl4, 4064U, 0L, wb_r_q8, wb_b_q8, exif, lens, look);
}

void c3m1_dng_build_hdr_header(uint8_t *out,
                               uint16_t white_level,
                               int32_t baseline_ev_x100,
                               uint16_t wb_r_q8,
                               uint16_t wb_b_q8,
                               const c3m1_dng_exif_t *exif,
                               const c3m1_dng_lens_t *lens,
                               const c3m1_dng_look_t *look)
{
    dng_build_header_common(out, 1U, NULL, NULL, white_level, baseline_ev_x100, wb_r_q8, wb_b_q8, exif, lens, look);
}

/* Invert monotonic 33-point tone_y[0..32] (sampled at x=0,8,...,248,255) -> input x in Q8 [0..65280]. */
static uint32_t dng_tone_invert_q8(const uint8_t tone_y[33], uint8_t y_target)
{
    if (tone_y[32] <= tone_y[0])
    {
        return (uint32_t)y_target << 8;
    }
    if (y_target <= tone_y[0])
    {
        return 0UL;
    }
    if (y_target >= tone_y[32])
    {
        for (uint8_t k = 0U; k < 32U; k++)
        {
            if (tone_y[k] >= tone_y[32])
            {
                return ((uint32_t)k * 8UL) << 8;
            }
        }
        return 255UL << 8;
    }
    for (uint8_t k = 0U; k < 32U; k++)
    {
        uint8_t y0 = tone_y[k];
        uint8_t y1 = tone_y[k + 1U];
        if (y_target >= y0 && y_target <= y1 && y1 > y0)
        {
            uint32_t x0 = (uint32_t)k * 8UL;
            uint32_t x1 = (k == 31U) ? 255UL : ((uint32_t)(k + 1U) * 8UL);
            uint32_t dy = (uint32_t)(y1 - y0);
            return (x0 << 8) + ((((uint32_t)(y_target - y0) * ((x1 - x0) << 8)) + (dy >> 1)) / dy);
        }
    }
    return (uint32_t)y_target << 8;
}

static void dng_build_look_table_mono(uint8_t *dst, const c3m1_dng_look_t *look)
{
    /* 12 HSV hues (every 30 deg) at S=1, V=1 converted to linear RGB Q8 (sRGB 0.5 -> 0.2140 = 55/256) */
    static const uint16_t k_hue12_lin[12][3] = {
        { 256U,   0U,   0U }, /*   0 deg Red     */
        { 256U,  55U,   0U }, /*  30 deg Orange  */
        { 256U, 256U,   0U }, /*  60 deg Yellow  */
        {  55U, 256U,   0U }, /*  90 deg Chartr  */
        {   0U, 256U,   0U }, /* 120 deg Green   */
        {   0U, 256U,  55U }, /* 150 deg Spring  */
        {   0U, 256U, 256U }, /* 180 deg Cyan    */
        {   0U,  55U, 256U }, /* 210 deg Azure   */
        {   0U,   0U, 256U }, /* 240 deg Blue    */
        {  55U,   0U, 256U }, /* 270 deg Violet  */
        { 256U,   0U, 256U }, /* 300 deg Magenta */
        { 256U,   0U,  55U }, /* 330 deg Rose    */
    };

    uint32_t off = 0UL;
    for (uint8_t h = 0U; h < 12U; h++)
    {
        /* s_idx = 0 (neutral): identical across all hues per DNG 1.4 invariant -> (0.0, 0.0, 1.0) */
        wr_f32_rat_le(dst, off + 0UL, 0, 1UL);
        wr_f32_rat_le(dst, off + 4UL, 0, 1UL);
        wr_f32_rat_le(dst, off + 8UL, 1, 1UL);
        off += 12UL;

        /* s_idx = 1 (saturated): desaturate to 0 and scale V by monochrome channel mixer */
        uint32_t y_lin_q16 = (uint32_t)look->mono_wr * k_hue12_lin[h][0]
                           + (uint32_t)look->mono_wg * k_hue12_lin[h][1]
                           + (uint32_t)look->mono_wb * k_hue12_lin[h][2];
        uint16_t val_q12 = dng_lin_q16_to_srgb_q12(y_lin_q16);
        if (val_q12 < 41U)
        {
            val_q12 = 41U; /* Floor at 0.01 so ValScale stays strictly positive even if wb == 0 */
        }
        wr_f32_rat_le(dst, off + 0UL, 0, 1UL);
        wr_f32_rat_le(dst, off + 4UL, 0, 1UL);
        wr_f32_rat_le(dst, off + 8UL, (int32_t)val_q12, 4096UL);
        off += 12UL;
    }
}

static void dng_build_look_table_color3d(uint8_t *dst, const c3m1_dng_look_t *look, const uint8_t tone_y[33])
{
    static const uint8_t k_v_probe[4] = { 32U, 85U, 170U, 255U };
    static const uint8_t k_s_grid[4]  = {  0U, 85U, 170U, 255U };
    const uint8_t str = (look->strength_idx <= 3U) ? look->strength_idx : 0U;

    uint32_t off = 0UL;
    for (uint8_t vi = 0U; vi < 4U; vi++)
    {
        uint32_t vp = (uint32_t)k_v_probe[vi];
        for (uint8_t hi = 0U; hi < 12U; hi++)
        {
            for (uint8_t si = 0U; si < 4U; si++)
            {
                if (si == 0U)
                {
                    /* s_idx = 0 (neutral): exact identity (0.0, 1.0, 1.0) across all hues per DNG 1.4 spec */
                    wr_f32_rat_le(dst, off + 0UL, 0, 1UL);
                    wr_f32_rat_le(dst, off + 4UL, 1, 1UL);
                    wr_f32_rat_le(dst, off + 8UL, 1, 1UL);
                    off += 12UL;
                    continue;
                }

                uint32_t s_in = (uint32_t)k_s_grid[si];
                uint32_t c    = (vp * s_in + 127UL) / 255UL;
                uint32_t m    = vp - c;
                uint32_t mid  = m + ((c + 1UL) >> 1);
                uint8_t  r, g, b;

                switch (hi)
                {
                    case 0U:  r = (uint8_t)vp;  g = (uint8_t)m;   b = (uint8_t)m;   break;
                    case 1U:  r = (uint8_t)vp;  g = (uint8_t)mid; b = (uint8_t)m;   break;
                    case 2U:  r = (uint8_t)vp;  g = (uint8_t)vp;  b = (uint8_t)m;   break;
                    case 3U:  r = (uint8_t)mid; g = (uint8_t)vp;  b = (uint8_t)m;   break;
                    case 4U:  r = (uint8_t)m;   g = (uint8_t)vp;  b = (uint8_t)m;   break;
                    case 5U:  r = (uint8_t)m;   g = (uint8_t)vp;  b = (uint8_t)mid; break;
                    case 6U:  r = (uint8_t)m;   g = (uint8_t)vp;  b = (uint8_t)vp;  break;
                    case 7U:  r = (uint8_t)m;   g = (uint8_t)mid; b = (uint8_t)vp;  break;
                    case 8U:  r = (uint8_t)m;   g = (uint8_t)m;   b = (uint8_t)vp;  break;
                    case 9U:  r = (uint8_t)mid; g = (uint8_t)m;   b = (uint8_t)vp;  break;
                    case 10U: r = (uint8_t)vp;  g = (uint8_t)m;   b = (uint8_t)vp;  break;
                    default:  r = (uint8_t)vp;  g = (uint8_t)m;   b = (uint8_t)mid; break;
                }

                c3m1_lut_eval_table_rgb8(look->color_lut2187, &r, &g, &b, str);

                uint8_t cmax = r;
                if (g > cmax) cmax = g;
                if (b > cmax) cmax = b;
                uint8_t cmin = r;
                if (g < cmin) cmin = g;
                if (b < cmin) cmin = b;
                uint8_t delta = (uint8_t)(cmax - cmin);

                int32_t  dhue_x64      = 0;
                uint32_t sat_scale_q12 = 4096UL;
                if (cmax > 0U)
                {
                    uint32_t s_out_q12 = ((uint32_t)delta * 4096UL + ((uint32_t)cmax >> 1)) / (uint32_t)cmax;
                    uint32_t s_in_q12  = (s_in * 4096UL + 127UL) / 255UL;
                    sat_scale_q12 = (s_out_q12 * 4096UL + (s_in_q12 >> 1)) / s_in_q12;
                    if (sat_scale_q12 > 16384UL) sat_scale_q12 = 16384UL;

                    if (delta > 2U)
                    {
                        int32_t h_out_x64;
                        if (cmax == r)
                        {
                            h_out_x64 = ((int32_t)((int32_t)g - (int32_t)b) * 3840) / (int32_t)delta;
                            if (h_out_x64 < 0) h_out_x64 += 23040;
                        }
                        else if (cmax == g)
                        {
                            h_out_x64 = 7680 + ((int32_t)((int32_t)b - (int32_t)r) * 3840) / (int32_t)delta;
                        }
                        else
                        {
                            h_out_x64 = 15360 + ((int32_t)((int32_t)r - (int32_t)g) * 3840) / (int32_t)delta;
                        }
                        dhue_x64 = h_out_x64 - (int32_t)hi * 1920;
                        if (dhue_x64 >  11520) dhue_x64 -= 23040;
                        if (dhue_x64 < -11520) dhue_x64 += 23040;
                    }
                }

                uint32_t v_mid_q8      = dng_tone_invert_q8(tone_y, cmax);
                uint32_t val_scale_q12 = (v_mid_q8 * 16UL + (vp >> 1)) / vp;
                if (val_scale_q12 < 205UL)   val_scale_q12 = 205UL;   /* >= 0.05 */
                if (val_scale_q12 > 16384UL) val_scale_q12 = 16384UL; /* <= 4.00 */

                wr_f32_rat_le(dst, off + 0UL, dhue_x64, 64UL);
                wr_f32_rat_le(dst, off + 4UL, (int32_t)sat_scale_q12, 4096UL);
                wr_f32_rat_le(dst, off + 8UL, (int32_t)val_scale_q12, 4096UL);
                off += 12UL;
            }
        }
    }
}

uint8_t c3m1_dng_write_look_tail(const c3m1_dng_look_t *look,
                                 uint8_t *io_buf,
                                 uint32_t io_cap,
                                 c3m1_dng_write_fn write_cb,
                                 void *write_ctx)
{
    dng_look_layout_t ly;
    dng_compute_look_layout(look, 0UL, &ly);
    if (!ly.valid)
    {
        return 1U; /* Plain color DNG: 0 tail bytes */
    }
    if (io_buf == NULL || write_cb == NULL || io_cap < ly.off_lt_data || io_cap < (ly.lt_count * 4UL))
    {
        return 0U;
    }

    /* Chunk 1: DNGPrivateData + ProfileName + ProfileToneCurve + ProfileLookTableDims */
    memset(io_buf, 0, ly.off_lt_data);

    /* 1. DNGPrivateData ("CAYE C3M1\0" + "C3PL" + ver/kind/str/flags/rsv + payload) */
    memcpy(&io_buf[ly.off_priv], C3M1_DNG_PRIV_PREFIX, sizeof(C3M1_DNG_PRIV_PREFIX));
    wr32(io_buf, ly.off_priv + 10UL, C3M1_DNG_PRIV_MAGIC);
    io_buf[ly.off_priv + 14UL] = C3M1_DNG_PRIV_VERSION;
    io_buf[ly.off_priv + 15UL] = look->mode;
    io_buf[ly.off_priv + 16UL] = (look->strength_idx <= 3U) ? look->strength_idx : 0U;
    if (look->mode == C3M1_DNG_LOOK_MONO)
    {
        wr16(io_buf, ly.off_priv + 20UL, look->mono_wr);
        wr16(io_buf, ly.off_priv + 22UL, look->mono_wg);
        wr16(io_buf, ly.off_priv + 24UL, look->mono_wb);
        wr16(io_buf, ly.off_priv + 26UL, 0U);
        memcpy(&io_buf[ly.off_priv + 28UL], look->mono_tone256, 256U);
    }
    else
    {
        memcpy(&io_buf[ly.off_priv + 20UL], look->color_lut2187, C3M1_LUT_DATA_BYTES);
    }

    /* 2. ProfileName */
    memcpy(&io_buf[ly.off_pname], ly.pname_str, ly.pname_len - 1UL);
    io_buf[ly.off_pname + ly.pname_len - 1UL] = '\0';

    /* 3. ProfileToneCurve (33 monotonic points in [0, 1]) */
    uint8_t tone_y[33];
    const uint8_t str = (look->strength_idx <= 3U) ? look->strength_idx : 0U;
    for (uint8_t k = 0U; k < 33U; k++)
    {
        uint8_t x = (k < 32U) ? (uint8_t)(k * 8U) : 255U;
        uint8_t y;
        if (look->mode == C3M1_DNG_LOOK_MONO)
        {
            y = look->mono_tone256[x];
        }
        else
        {
            uint8_t r = x, g = x, b = x;
            c3m1_lut_eval_table_rgb8(look->color_lut2187, &r, &g, &b, str);
            y = (uint8_t)(((uint32_t)r * 77UL + (uint32_t)g * 150UL + (uint32_t)b * 29UL + 128UL) >> 8);
        }
        if (k > 0U && y < tone_y[k - 1U])
        {
            y = tone_y[k - 1U]; /* Guarantee DNG monotonic non-decreasing ProfileToneCurve */
        }
        tone_y[k] = y;
        wr_f32_rat_le(io_buf, ly.off_ptc + (uint32_t)k * 8UL + 0UL, (int32_t)x, 255UL);
        wr_f32_rat_le(io_buf, ly.off_ptc + (uint32_t)k * 8UL + 4UL, (int32_t)y, 255UL);
    }

    /* 4. ProfileLookTableDims */
    wr32(io_buf, ly.off_lt_dims + 0UL, ly.lt_h);
    wr32(io_buf, ly.off_lt_dims + 4UL, ly.lt_s);
    wr32(io_buf, ly.off_lt_dims + 8UL, ly.lt_v);

    if (!write_cb(write_ctx, io_buf, ly.off_lt_data))
    {
        return 0U;
    }

    /* Chunk 2: ProfileLookTableData (288 B Mono or 2,304 B Color 3D) */
    uint32_t lt_bytes = ly.lt_count * 4UL;
    if (look->mode == C3M1_DNG_LOOK_MONO)
    {
        dng_build_look_table_mono(io_buf, look);
    }
    else
    {
        dng_build_look_table_color3d(io_buf, look, tone_y);
    }

    return write_cb(write_ctx, io_buf, lt_bytes);
}
