/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_dng.h
 * @brief       DNG 1.4 (TIFF/EP) header builder with IFD0 160x120 RGB embedded preview
 *              and SubIFD 644x480 10-bit Gamma-companded GRBG Bayer RAW.
 */

#ifndef C3M1_DNG_H_
#define C3M1_DNG_H_

#include <stdint.h>

#define C3M1_DNG_HEADER_SIZE    2048U
#define C3M1_DNG_THUMB_W        160U
#define C3M1_DNG_THUMB_H        120U
#define C3M1_DNG_THUMB_BYTES    (C3M1_DNG_THUMB_W * C3M1_DNG_THUMB_H * 3U) /* 57,600 B */
#define C3M1_DNG_RAW_W          644U
#define C3M1_DNG_RAW_H          480U
#define C3M1_DNG_RAW_BYTES      (C3M1_DNG_RAW_W * C3M1_DNG_RAW_H)          /* 309,120 B */
#define C3M1_DNG_HDR_RAW_BYTES  (C3M1_DNG_RAW_W * C3M1_DNG_RAW_H * 2U)     /* 618,240 B (16-bit LE) */
#define C3M1_DNG_THUMB_OFFSET   C3M1_DNG_HEADER_SIZE
#define C3M1_DNG_RAW_OFFSET     (C3M1_DNG_THUMB_OFFSET + C3M1_DNG_THUMB_BYTES)

typedef struct
{
    uint32_t exp_num;       /* EXIF ExposureTime numerator (seconds), e.g. 1 or 2 */
    uint32_t exp_den;       /* EXIF ExposureTime denominator, e.g. 100 (1/100s) or 1 (2s) */
    uint16_t iso;           /* EXIF ISOSpeedRatings (100..3200) */
    int32_t  ev_num;        /* EXIF ExposureBiasValue numerator (1/ev_den EV steps) */
    int32_t  ev_den;        /* EXIF ExposureBiasValue denominator (e.g. 3) */
    uint16_t fnum_x10;      /* EXIF FNumber * 10 (0.1 step), 0 = write 0/1 (F0) */
    uint16_t focal_x10;     /* EXIF FocalLength * 10 (0.1mm), 0 = omit focal tags */
    uint16_t focal_eq35;    /* EXIF FocalLengthIn35mmFilm (mm), 0 = omit */
    const char *lens_model; /* Optional EXIF LensModel (0xA434) ASCII string (NULL/empty = omit) */
    uint8_t     color_mode; /* 0:COLOR (omit 0x010E), 1:B&W, 2:B&W HI, 3:B&W RED, 4:CANDY, 5:CANDY 2, 6:CLEAR */
    uint8_t     exp_program;/* EXIF ExposureProgram (0x8822): 1=M, 2=P, 3=A, 4=S (0=omit) */
} c3m1_dng_exif_t;

typedef struct
{
    int8_t  distort;        /* -100..+100 -> WarpRectilinear kr1 = distort * 0.002 (0=OFF) */
    uint8_t vignette;       /*    0..50   -> FixVignetteRadial k0 = vignette * 0.05 (0=OFF) */
    int8_t  cx_off;         /* -120..+120 -> optical center X = (320 + cx_off) / 640 (0=0.5) */
    int8_t  cy_off;         /* -120..+120 -> optical center Y = (240 + cy_off) / 480 (0=0.5) */
} c3m1_dng_lens_t;

/* Non-destructive DNG 1.4 embedded camera look (ProfileToneCurve + ProfileLookTable + DNGPrivateData) */
#define C3M1_DNG_LOOK_NONE       0U
#define C3M1_DNG_LOOK_MONO       1U  /* Monochrome 1D (built-in B&W / B&W HC / B&W RED / Dedicated Mono .c3f) */
#define C3M1_DNG_LOOK_COLOR3D    2U  /* Color 3D 9x9x9 LUT (built-in Candy / external Color 3D .c3f) */

#define C3M1_DNG_PRIV_PREFIX     "CAYE C3M1"
#define C3M1_DNG_PRIV_MAGIC      0x4C503343UL /* "C3PL" little-endian */
#define C3M1_DNG_PRIV_VERSION    1U
#define C3M1_DNG_PRIV_HDR_BYTES  20U          /* 10B prefix + 4B magic + 1B ver + 1B kind + 1B str + 1B flags + 2B rsv */
#define C3M1_DNG_PRIV_MONO_BYTES (C3M1_DNG_PRIV_HDR_BYTES + 8U + 256U)  /* 284 B */
#define C3M1_DNG_PRIV_LUT_BYTES  (C3M1_DNG_PRIV_HDR_BYTES + 2187U + 1U) /* 2208 B */

typedef struct
{
    uint8_t        mode;             /* C3M1_DNG_LOOK_* */
    uint8_t        strength_idx;     /* 0=100%, 1=75%, 2=50%, 3=25% */
    uint16_t       mono_wr;          /* MONO: linear R weight (wr + wg + wb == 256) */
    uint16_t       mono_wg;          /* MONO: linear G weight */
    uint16_t       mono_wb;          /* MONO: linear B weight */
    const uint8_t *mono_tone256;     /* MONO: 256-entry sRGB8 tone curve (already strength-blended) */
    const uint8_t *color_lut2187;    /* COLOR3D: 2,187-byte 9x9x9 RGB8 3D LUT */
    char           profile_name[28]; /* NUL-terminated DNG ProfileName (e.g. "C3M1 INK-BW", "C3M1 Candy") */
} c3m1_dng_look_t;

typedef uint8_t (*c3m1_dng_write_fn)(void *ctx, const uint8_t *data, uint32_t len);

/**
 * @brief  Build complete 2,048-byte DNG 1.4 header (IFD0 160x120 RGB preview + SubIFD RAW + ExifIFD).
 * @param  out          Output buffer of at least C3M1_DNG_HEADER_SIZE (2048) bytes.
 * @param  inv_gamma_12 256-entry 12-bit LinearizationTable (0..4064).
 * @param  bl4          12-bit per-channel BlackLevel in GRBG order: {G0, R, B, G1}.
 * @param  wb_r_q8      Capture AWB Red gain (Q8, 256 = 1.0) -> written as AsShotNeutral (0xC628).
 * @param  wb_b_q8      Capture AWB Blue gain (Q8, 256 = 1.0) -> written as AsShotNeutral (0xC628).
 * @param  exif         Optional EXIF exposure parameters (ExposureTime, ISO, ExposureBiasValue).
 * @param  lens         Optional lens correction params -> written as DNG 1.4 OpcodeList3 (0xC74E).
 * @param  look         Optional non-destructive embedded look -> IFD0 tags pointing to tail appendix.
 */
void c3m1_dng_build_header(uint8_t *out,
                           const uint16_t inv_gamma_12[256],
                           const uint16_t bl4[4],
                           uint16_t wb_r_q8,
                           uint16_t wb_b_q8,
                           const c3m1_dng_exif_t *exif,
                           const c3m1_dng_lens_t *lens,
                           const c3m1_dng_look_t *look);

/**
 * @brief  Build 2,048-byte DNG 1.4 header for merged 12/14/16-bit linear HDR RAW.
 *         BlackLevel is 0 (already subtracted prior to HDR fusion); BaselineExposure (0xC62A)
 *         aligns Lightroom/ACR default brightness to the user's metered base exposure.
 */
void c3m1_dng_build_hdr_header(uint8_t *out,
                               uint16_t white_level,
                               int32_t baseline_ev_x100,
                               uint16_t wb_r_q8,
                               uint16_t wb_b_q8,
                               const c3m1_dng_exif_t *exif,
                               const c3m1_dng_lens_t *lens,
                               const c3m1_dng_look_t *look);

/**
 * @brief  Stream the non-destructive DNG 1.4 embedded look tail appendix right after the RAW strip.
 *         Writes 0 bytes and returns 1 when look is NULL or C3M1_DNG_LOOK_NONE.
 *         Uses io_buf (must be >= 2560 B, e.g. s_sd_io_buf[4096]) with 0 B extra .bss and 0 soft-float.
 */
uint8_t c3m1_dng_write_look_tail(const c3m1_dng_look_t *look,
                                 uint8_t *io_buf,
                                 uint32_t io_cap,
                                 c3m1_dng_write_fn write_cb,
                                 void *write_ctx);

#endif /* C3M1_DNG_H_ */
