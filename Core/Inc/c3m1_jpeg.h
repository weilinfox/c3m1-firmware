/**
 * @file        c3m1_jpeg.h
 * @brief       Streaming pure-integer Baseline JPEG encoder (640x480 YCbCr 4:2:2, Q=96 Super Fine)
 *              with 3x3 bilinear GRBG Bayer demosaic, 12-bit linearization, per-channel
 *              BlackLevel subtraction, Gray-World AWB, and calibrated sRGB color matrix.
 */

#ifndef C3M1_JPEG_H_
#define C3M1_JPEG_H_

#include <stdint.h>

typedef struct
{
    const uint16_t *inv_gamma_12;   /* 256-entry 12-bit LinearizationTable (0..4064) */
    const uint8_t  *srgb_lut;       /* 256-entry IEC 61966-2-1 sRGB OETF table */
    uint16_t        bl4[4];         /* 12-bit per-channel BlackLevel in GRBG order: {G0, R, B, G1} */
    uint16_t        wb_r_q8;        /* Gray-World R gain (Q8, 256 = 1.0) */
    uint16_t        wb_b_q8;        /* Gray-World B gain (Q8, 256 = 1.0) */
    uint32_t        exp_num;        /* EXIF ExposureTime numerator (seconds) */
    uint32_t        exp_den;        /* EXIF ExposureTime denominator */
    uint16_t        iso;            /* EXIF ISOSpeedRatings */
    int32_t         ev_num;         /* EXIF ExposureBiasValue numerator */
    int32_t         ev_den;         /* EXIF ExposureBiasValue denominator */
    uint16_t        fnum_x10;       /* EXIF FNumber * 10 (0.1 step), 0 = write 0/1 (F0) */
    uint16_t        focal_x10;      /* EXIF FocalLength * 10 (0.1mm), 0 = omit */
    uint16_t        focal_eq35;     /* EXIF FocalLengthIn35mmFilm (mm), 0 = omit */
    const char     *lens_model;     /* Optional EXIF LensModel (0xA434) ASCII string */
    int8_t          lens_distort;   /* -100..+100 -> WarpRectilinear kr1 = val * 0.002 (0=OFF) */
    uint8_t         lens_vignette;  /* 0..50 -> g(r) = 1 + (val*0.05)*r^2 (0=OFF) */
    int8_t          lens_cx_off;    /* -64..+64 -> optical center X = 320 + cx_off (0=centered) */
    int8_t          lens_cy_off;    /* -64..+64 -> optical center Y = 240 + cy_off (0=centered) */
    uint8_t         anti_alias;     /* 1: Malvar-He-Cutler 5x5 demosaic (unwarped), 0: 3x3 bilinear */
    uint8_t         high_iso_nr;    /* 1: ISO-adaptive 3-stage NR (ISO > 200), 0: OFF */
    uint8_t         color_mode;     /* 0:COLOR (4:2:2), 1:B&W, 2:B&W HI, 3:B&W RED (Grayscale Nf=1) */
    uint8_t         lut_enable;     /* 1: apply active SD 3D LUT in COLOR mode, 0: OFF */
    uint8_t         lut_strength;   /* 0:100%, 1:75%, 2:50%, 3:25% */
    uint8_t         exp_program;    /* EXIF ExposureProgram (0x8822): 1=M, 2=P, 3=A, 4=S (0=omit) */
    uint8_t        *out_buf;        /* Caller-owned I/O buffer (e.g. 4096 B) */
    uint16_t        out_buf_size;
    void          (*read_row_fn)(void *user, uint8_t *row644);
    uint8_t       (*write_fn)(void *user, const uint8_t *data, uint32_t len);
    void           *user;
} c3m1_jpeg_ctx_t;

typedef struct
{
    int32_t  kr0_q16;       /* Max-FOV inscribed zero-black-border scale (Q16) */
    int32_t  kr1_q16;       /* WarpRectilinear kr1 = distort * 0.002 (Q16) */
    uint32_t inv_m2_q31;    /* round(2^31 / m^2), m^2 = (320+|cx_off|)^2 + (240+|cy_off|)^2 */
    int16_t  cx;            /* Optical center X in VGA pixels: 320 + cx_off (256..384) */
    int16_t  cy;            /* Optical center Y in VGA pixels: 240 + cy_off (176..304) */
} c3m1_lens_warp_t;

static inline int8_t c3m1_lens_clamp_ctr_off(int8_t off)
{
    if (off < -64) return -64;
    if (off >  64) return  64;
    return off;
}

static inline uint32_t c3m1_lens_m2_vga(int8_t cx_off, int8_t cy_off)
{
    cx_off = c3m1_lens_clamp_ctr_off(cx_off);
    cy_off = c3m1_lens_clamp_ctr_off(cy_off);
    uint32_t dx_max = 320UL + (uint32_t)((cx_off < 0) ? -cx_off : cx_off);
    uint32_t dy_max = 240UL + (uint32_t)((cy_off < 0) ? -cy_off : cy_off);
    return dx_max * dx_max + dy_max * dy_max;
}

/*
 * Decoupled fixed-point mirror of DNG FixVignetteRadial referenced to fixed m0=400 px (m0^2 = 160,000):
 *   g(x, y) = 1 + (vig_steps*0.05) * (d^2 / 160,000) == 1 + k0_dng * (d^2 / m^2), independent of (cx, cy).
 */
static inline uint32_t c3m1_lens_vig_scale_q16_ex(uint8_t vig_steps, int8_t cx_off, int8_t cy_off)
{
    (void)cx_off;
    (void)cy_off;
    return (vig_steps > 0U) ? (((uint32_t)vig_steps * 16384UL + 1562UL) / 3125UL) : 0UL;
}

static inline uint32_t c3m1_lens_vig_scale_q16(uint8_t vig_steps)
{
    return c3m1_lens_vig_scale_q16_ex(vig_steps, 0, 0);
}

static inline __attribute__((always_inline)) uint32_t c3m1_lens_vig_gain_q8_ex(
    uint16_t x, uint16_t y, int16_t cx, int16_t cy, uint32_t scale_q16)
{
    int32_t  dx = (int32_t)x - (int32_t)cx;
    int32_t  dy = (int32_t)y - (int32_t)cy;
    uint32_t d2 = (uint32_t)(dx * dx + dy * dy);
    return 256UL + ((d2 * scale_q16 + 32768UL) >> 16);
}

static inline __attribute__((always_inline)) uint32_t c3m1_lens_vig_gain_q8(uint16_t x, uint16_t y, uint32_t scale_q16)
{
    return c3m1_lens_vig_gain_q8_ex(x, y, 320, 240, scale_q16);
}

/*
 * Exact fixed-point mirror of DNG WarpRectilinear with lens distortion decoupled from camera center offset:
 *   distort is referenced to fixed m0=400 px (kr1_400 = distort/500), converted to DNG kr1 = kr1_400*(m^2/160,000)
 *   and capped at |kr1| <= 0.200 to strictly preserve <= 49-row Bayer ring bounds across all (cx, cy).
 */
static inline void c3m1_lens_warp_init(c3m1_lens_warp_t *w, int8_t distort, int8_t cx_off, int8_t cy_off)
{
    if (distort < -100) distort = -100;
    if (distort >  100) distort =  100;
    cx_off = c3m1_lens_clamp_ctr_off(cx_off);
    cy_off = c3m1_lens_clamp_ctr_off(cy_off);

    uint32_t abs_cx = (uint32_t)((cx_off < 0) ? -cx_off : cx_off);
    uint32_t abs_cy = (uint32_t)((cy_off < 0) ? -cy_off : cy_off);
    uint32_t dx_max = 320UL + abs_cx;
    uint32_t dy_max = 240UL + abs_cy;
    uint32_t m2     = dx_max * dx_max + dy_max * dy_max;
    uint32_t dx_min = 320UL - abs_cx;
    uint32_t dy_min = 240UL - abs_cy;
    uint32_t d_min  = (dx_min < dy_min) ? dx_min : dy_min;
    uint32_t d_min2 = d_min * d_min;

    int32_t kr1_num = (int32_t)distort * (int32_t)m2; /* / 80,000,000 */
    uint8_t clamped = 0U;
    if (kr1_num < -16000000L) { kr1_num = -16000000L; clamped = 1U; }
    if (kr1_num >  16000000L) { kr1_num =  16000000L; clamped = 1U; }

    int64_t kr1_s = (int64_t)kr1_num * 65536LL;
    int32_t kr1   = (int32_t)((kr1_s + ((kr1_s >= 0LL) ? 40000000LL : -40000000LL)) / 80000000LL);
    int32_t kr0;
    if (kr1_num < 0L)
    {
        uint64_t num, den;
        if (clamped)
        {
            den = 5ULL * (uint64_t)m2;
            num = den + (uint64_t)d_min2;
        }
        else
        {
            den = 80000000ULL;
            num = den + (uint64_t)(uint32_t)(-distort) * (uint64_t)d_min2;
        }
        kr0 = (int32_t)(((num << 16) + (den >> 1)) / den);
    }
    else
    {
        kr0 = 65536L - kr1;
    }

    w->kr0_q16    = kr0;
    w->kr1_q16    = kr1;
    w->inv_m2_q31 = (uint32_t)((2147483648ULL + ((uint64_t)m2 >> 1)) / (uint64_t)m2);
    w->cx         = (int16_t)(320 + (int16_t)cx_off);
    w->cy         = (int16_t)(240 + (int16_t)cy_off);
}

/* Map output 640x480 pixel (x, y) to source 640x480 Q4 subpixel (sx_q4, sy_q4) */
static inline void c3m1_lens_warp_vga_q4_ex(uint16_t x, uint16_t y,
                                            const c3m1_lens_warp_t *w,
                                            uint16_t *out_sx_q4, uint16_t *out_sy_q4)
{
    int32_t  dx     = (int32_t)x - (int32_t)w->cx;
    int32_t  dy     = (int32_t)y - (int32_t)w->cy;
    uint32_t d2     = (uint32_t)(dx * dx + dy * dy);
    uint32_t r2_q16 = (d2 * w->inv_m2_q31) >> 15;
    int32_t  s_q16  = w->kr0_q16 + ((w->kr1_q16 * (int32_t)r2_q16) >> 16);
    int32_t  sx_q4  = ((int32_t)w->cx << 4) + ((dx * s_q16) >> 12);
    int32_t  sy_q4  = ((int32_t)w->cy << 4) + ((dy * s_q16) >> 12);
    if (sx_q4 < 0L) sx_q4 = 0L;
    if (sx_q4 > (639L << 4)) sx_q4 = (639L << 4);
    if (sy_q4 < 0L) sy_q4 = 0L;
    if (sy_q4 > (479L << 4)) sy_q4 = (479L << 4);
    *out_sx_q4 = (uint16_t)sx_q4;
    *out_sy_q4 = (uint16_t)sy_q4;
}

/**
 * @brief  Per-frame Q8 linear-light 3x3 CCM (row-major, each row strictly sums to 256).
 *         Interpolated once per frame from capture WB gains between 3200 K and 5600 K.
 */
typedef struct {
    int16_t m[9];
} c3m1_ccm_q8_t;

void c3m1_ccm_from_wb(uint16_t wb_r_q8, uint16_t wb_b_q8, c3m1_ccm_q8_t *out);
void c3m1_ccm_from_wb_iso(uint16_t wb_r_q8, uint16_t wb_b_q8, uint16_t iso, c3m1_ccm_q8_t *out);

/**
 * @brief  Convert 12-bit linear camera RGB (post-BlackLevel) with pre-normalized WB gains and
 *         precomputed CCM to calibrated 8-bit sRGB (includes chromaticity-preserving highlight rolloff).
 */
void c3m1_color_cam12_to_srgb8_norm(uint16_t r12, uint16_t g12, uint16_t b12,
                                    uint16_t wbr_n, uint16_t wbg_n, uint16_t wbb_n,
                                    const c3m1_ccm_q8_t *ccm,
                                    const uint8_t srgb_lut[256],
                                    uint8_t *out_r, uint8_t *out_g, uint8_t *out_b);

/**
 * @brief  Convert 12-bit linear camera RGB (post-BlackLevel) to calibrated 8-bit sRGB.
 *         Shared by DNG 160x120 embedded preview thumbnail and VGA JPEG encoder.
 */
void c3m1_color_cam12_to_srgb8(uint16_t r12, uint16_t g12, uint16_t b12,
                               uint16_t wb_r_q8, uint16_t wb_b_q8,
                               const uint8_t srgb_lut[256],
                               uint8_t *out_r, uint8_t *out_g, uint8_t *out_b);

/**
 * @brief  Convert merged linear HDR camera RGB into display sRGB 8-bit using a precomputed per-frame CCM.
 */
void c3m1_color_hdr_to_srgb8_ccm(uint16_t r16, uint16_t g16, uint16_t b16,
                                 uint16_t wb_r_q8, uint16_t wb_b_q8,
                                 uint32_t ref_white, uint32_t white_level,
                                 const c3m1_ccm_q8_t *ccm,
                                 const uint8_t srgb_lut[256],
                                 uint8_t *out_r, uint8_t *out_g, uint8_t *out_b);

/**
 * @brief  Convert merged linear HDR camera RGB into display sRGB 8-bit with hue-preserving
 *         Reinhard-with-white-point highlight rolloff (WB + CCM first, then shared RGB scale).
 * @param  r16, g16, b16  Black-subtracted merged linear RGB samples.
 * @param  wb_r_q8, wb_b_q8 Capture AWB gains in Q8 (256 = 1.0x).
 * @param  ref_white      Merged linear value corresponding to 0 EV diffuse white.
 * @param  white_level    Raw sensor saturation ceiling in the same linear domain as r16/g16/b16.
 */
void c3m1_color_hdr_to_srgb8(uint16_t r16, uint16_t g16, uint16_t b16,
                             uint16_t wb_r_q8, uint16_t wb_b_q8,
                             uint32_t ref_white, uint32_t white_level,
                             const uint8_t srgb_lut[256],
                             uint8_t *out_r, uint8_t *out_g, uint8_t *out_b);

/**
 * @brief  Return 256-entry Flash film S-curve LUT for B&W modes (1:B&W, 2:B&W HI, 3:B&W RED; NULL for COLOR).
 */
const uint8_t *c3m1_color_bw_tone_lut(uint8_t color_mode);

/**
 * @brief  Return built-in linear-light B&W channel weights (strictly summing to 256) for color_mode (1..3).
 */
void c3m1_color_bw_weights(uint8_t color_mode, uint16_t *out_wr, uint16_t *out_wg, uint16_t *out_wb);

/**
 * @brief  Convert 12-bit linear camera RGB (post-BlackLevel) directly to pre-tone sRGB luma (0..255)
 *         using explicit positive linear weights (wr+wg+wb == 256), skipping color CCM.
 */
uint8_t c3m1_color_bw_cam12_to_y8_w(uint16_t r12, uint16_t g12, uint16_t b12,
                                    uint16_t wb_r_q8, uint16_t wb_b_q8,
                                    uint16_t wr, uint16_t wg, uint16_t wb,
                                    const uint8_t srgb_lut[256]);

/**
 * @brief  Convert 12-bit linear camera RGB (post-BlackLevel) directly to pre-tone sRGB luma (0..255),
 *         skipping color CCM to avoid ~1.55x matrix noise amplification.
 */
uint8_t c3m1_color_bw_cam12_to_y8(uint16_t r12, uint16_t g12, uint16_t b12,
                                  uint16_t wb_r_q8, uint16_t wb_b_q8,
                                  uint8_t color_mode,
                                  const uint8_t srgb_lut[256]);

/* Map calibrated OV7725 AWB Q8 gains (wb_r, wb_b) to nearest 100 K CCT (2500..9900 K) */
uint16_t c3m1_wb_gains_to_kelvin(uint16_t wb_r_q8, uint16_t wb_b_q8);

/*
 * OV7725 fast-shutter (< 1/65 s, AEC < 350 lines @22,959 lines/s) incomplete-reset
 * residual-charge compensation (Experiment 8):
 *   Forward silicon law: y_meas = y_true + (76 * gain_q4 / 16) * sig((Q_idle - Q_mid) / 300)
 *   where Q_idle = y_true * (500 - AEC) * 16 / (AEC * gain_q4).
 *   Exact 32-bit integer monotone inverse; bit-exact identity for AEC >= 350 (dq == 0 for all AEC >= 347,
 *   completely bypassing indoor 50 Hz 1/50 s = 459 and 60 Hz 1/60 s = 383).
 */
#define C3M1_OV7725_UNSTEP_MAX_AEC  350U
#define C3M1_OV7725_QMID_R          4200U
#define C3M1_OV7725_QMID_G          4400U
#define C3M1_OV7725_QMID_B          3600U
#define C3M1_OV7725_QMID_SHARED     4000U

uint16_t c3m1_ov7725_aec_from_exp(uint32_t exp_num, uint32_t exp_den);
uint16_t c3m1_ov7725_gain_q4_from_iso(uint16_t iso);
uint16_t c3m1_ov7725_unstep_12(uint16_t y_meas, uint16_t aec_fast, uint16_t gain_q4, uint16_t q_mid);
void     c3m1_ov7725_build_lin_dng(uint16_t dst[256], const uint16_t src[256], const uint16_t bl4[4],
                                   uint32_t exp_num, uint32_t exp_den, uint16_t iso);

/**
 * @brief  Convert 16-bit linear HDR camera RGB directly to pre-tone sRGB luma (0..255)
 *         using explicit positive linear weights (wr+wg+wb == 256), skipping color CCM.
 */
uint8_t c3m1_color_hdr_to_bw_y8_w(uint16_t r16, uint16_t g16, uint16_t b16,
                                  uint16_t wb_r_q8, uint16_t wb_b_q8,
                                  uint32_t ref_white, uint32_t white_level,
                                  uint16_t wr, uint16_t wg, uint16_t wb,
                                  const uint8_t srgb_lut[256]);

/**
 * @brief  Convert 16-bit linear HDR camera RGB directly to pre-tone sRGB luma (0..255), skipping color CCM.
 */
uint8_t c3m1_color_hdr_to_bw_y8(uint16_t r16, uint16_t g16, uint16_t b16,
                                uint16_t wb_r_q8, uint16_t wb_b_q8,
                                uint32_t ref_white, uint32_t white_level,
                                uint8_t color_mode,
                                const uint8_t srgb_lut[256]);

/**
 * @brief  Encode a 644x480 GRBG 10-bit Gamma-companded Bayer frame into a 640x480 Baseline JPEG.
 * @return 1 on success, 0 on write error.
 */
uint8_t c3m1_jpeg_encode_bayer_vga(const c3m1_jpeg_ctx_t *ctx, uint32_t *out_total_bytes);

/**
 * @brief  Borrow the 31.4 KB 4-byte-aligned Bayer ring buffer when JPEG capture is idle
 *         (reused by Playback, DNG warped thumbnail, config I/O, and SD LUT I/O).
 *         Automatically invalidates any cached viewfinder 3D LUT stored in the tail of s_bayer_strip.
 */
uint8_t *c3m1_jpeg_get_scratch_buf(uint32_t *size_out);

/**
 * @brief  Borrow s_bayer_strip exclusively for live-viewfinder rendering (vf_ring + aa_clean + peak_g
 *         in [0 .. C3M1_VF_LUT3D_OFFSET), 16x32x16 3D LUT cache in [C3M1_VF_LUT3D_OFFSET .. +16384)).
 *         Does NOT invalidate the viewfinder 3D LUT cache.
 */
uint8_t *c3m1_jpeg_get_vf_scratch_buf(uint32_t *size_out);

#endif /* C3M1_JPEG_H_ */
