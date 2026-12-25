/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_cfg.h
 * @brief       Persistent binary configuration stored on SD card at 0:CAYE_CFG/c3m1.cfg
 *              with magic, schema, firmware-version, CRC-32, and field-range validation.
 */

#ifndef C3M1_CFG_H_
#define C3M1_CFG_H_

#include <stdint.h>

#define C3M1_CFG_DIR            "0:CAYE_CFG"
#define C3M1_CFG_PATH           "0:CAYE_CFG/c3m1.cfg"
#define C3M1_CFG_MAGIC          0x314D3343UL    /* "C3M1" little-endian */
#define C3M1_CFG_SCHEMA         24U

/* SD external 3D LUT strength enum */
#define C3M1_LUT_STRENGTH_100   0U  /* 100% (default) */
#define C3M1_LUT_STRENGTH_75    1U  /* 75% */
#define C3M1_LUT_STRENGTH_50    2U  /* 50% */
#define C3M1_LUT_STRENGTH_25    3U  /* 25% */
#define C3M1_LUT_STRENGTH_COUNT 4U
#define C3M1_LUT_VF_ON          0U  /* Live viewfinder 3D LUT monitoring ON (default, matches v24 0-init) */
#define C3M1_LUT_VF_OFF         1U  /* Live viewfinder 3D LUT monitoring OFF (clean VF; LUT still baked into JPEG/thumb) */
#define C3M1_LUT_VF_COUNT       2U
#define C3M1_LUT_FILE_MAX       16U /* 15 ASCII chars + NUL (filename inside 0:/LUTS/) */

/* UI language enum */
#define C3M1_LANG_EN            0U  /* English (default) */
#define C3M1_LANG_ZH_CN         1U  /* Simplified Chinese */
#define C3M1_LANG_ZH_HK         2U  /* Hong Kong Traditional Chinese */
#define C3M1_LANG_JA            3U  /* Japanese */
#define C3M1_LANG_COUNT         4U

/* Exposure mode enum (P/A/S/M; A = native dial-driven default since C3M1 has no motorized aperture) */
#define C3M1_EXP_P              0U  /* Program AE: Auto Shutter + Auto ISO; dial = EV comp */
#define C3M1_EXP_A              1U  /* Auto/Native (default): dial 0..15 (AUTO or manual) + ASA AUTO/100..1600 */
#define C3M1_EXP_S              2U  /* Shutter Priority: Manual Shutter (0..14) + Auto ISO */
#define C3M1_EXP_M              3U  /* Manual: Manual Shutter (0..14) + Manual ISO (100..1600) */
#define C3M1_EXP_MODE_COUNT     4U

/* Color / Film mode enum (keep 0..5 stable for backward-compatible c3m1.cfg; menu order: COLOR->CANDY->CANDY 2->CLEAR->B&W->...) */
#define C3M1_COLOR_COLOR        0U  /* Default full color */
#define C3M1_COLOR_BW           1U  /* Standard B&W (G-heavy linear mix + natural S-curve) */
#define C3M1_COLOR_BW_HI        2U  /* High-contrast B&W (deep blacks + punchy midtones) */
#define C3M1_COLOR_BW_RED       3U  /* Red-filter B&W (#25A dark sky + crisp contrast) */
#define C3M1_COLOR_CANDY        4U  /* Built-in Candy 9x9x9 3D LUT (luts/candy_2.c3f, skin-protected v2) */
#define C3M1_COLOR_CANDY2       5U  /* Built-in Candy 2 9x9x9 3D LUT (luts/candy.c3f, classic original v1) */
#define C3M1_COLOR_CLEAR        6U  /* Built-in Clear 9x9x9 3D LUT (luts/clear_s.c3f, airy translucent) */
#define C3M1_COLOR_MODE_COUNT   7U
#define C3M1_COLOR_IS_BW(m)          ((m) >= C3M1_COLOR_BW && (m) <= C3M1_COLOR_BW_RED)
#define C3M1_COLOR_IS_BUILTIN_LUT(m) ((m) >= C3M1_COLOR_CANDY && (m) <= C3M1_COLOR_CLEAR)

/* Save format enum */
#define C3M1_SAVE_DNG           0U
#define C3M1_SAVE_DNG_JPG       1U
#define C3M1_SAVE_JPG           2U

/* White balance mode enum (sorted ascending by Kelvin) */
#define C3M1_WB_AUTO            0U  /* Live Gray-World AWB */
#define C3M1_WB_3200K           1U  /* Tungsten film (3200K) */
#define C3M1_WB_5500K           2U  /* Standard film (5500K) */
#define C3M1_WB_6500K           3U  /* Daylight film (6500K) */

/* Metering mode enum */
#define C3M1_METER_STD          0U  /* Multi-zone average 18% gray */
#define C3M1_METER_CENTER       1U  /* Center-weighted (3x inner 50% box) */
#define C3M1_METER_ETTR         2U  /* Highlight-priority Expose To The Right */

/* Field option counts */
#define C3M1_MAX_ISO_COUNT      4U  /* 0:400, 1:800, 2:1600, 3:3200 */
#define C3M1_MIN_SHT_COUNT      5U  /* 0:1/100, 1:1/50, 2:1/25, 3:1/15, 4:1/8 */
#define C3M1_FLICKER_COUNT      3U  /* 0:50HZ, 1:60HZ, 2:OFF */
#define C3M1_BAT_DISP_COUNT     2U  /* 0:VOLT, 1:PCT */
#define C3M1_FILM_LEVER_COUNT   2U  /* 0:OFF, 1:ON */
#define C3M1_HIST_COUNT         2U  /* 0:OFF, 1:ON */
#define C3M1_PEAK_COLOR_COUNT   4U  /* 0:RED, 1:YELLOW, 2:WHITE, 3:BLUE */
#define C3M1_FOCUS_AID_PEAKING    0U /* Full-frame 1px focus peaking (default) */
#define C3M1_FOCUS_AID_PRISM_S    1U /* Classic SLR center microprism (48x47 px, R=22.5/23.5) */
#define C3M1_FOCUS_AID_PRISM_L    2U /* Large SLR center microprism   (78x77 px, R=37.5/38.5) */
#define C3M1_FOCUS_AID_OFF        3U /* Unobstructed viewfinder */
#define C3M1_FOCUS_AID_COUNT      4U
#define C3M1_FOCUS_AID_IS_PRISM(m) ((m) == C3M1_FOCUS_AID_PRISM_S || (m) == C3M1_FOCUS_AID_PRISM_L)
#define C3M1_GRID_COUNT         2U  /* 0:OFF, 1:ON */
#define C3M1_SAVE_MODE_COUNT    3U  /* 0:DNG, 1:DNG+JPG, 2:JPG */
#define C3M1_WB_MODE_COUNT      4U  /* 0:AUTO, 1:3200K, 2:5500K, 3:6500K */
#define C3M1_DEBUG_INFO_COUNT   2U  /* 0:OFF, 1:ON */
#define C3M1_EV_COMP_COUNT      13U /* 0:-2.0EV .. 6:0.0EV .. 12:+2.0EV (1/3 EV step) */
#define C3M1_EV_COMP_ZERO       6U
#define C3M1_METER_MODE_COUNT   3U  /* 0:STD, 1:CENTER, 2:ETTR */
#define C3M1_AUTO_SLEEP_COUNT   6U  /* 0:5M, 1:10M (def), 2:15M, 3:20M, 4:25M, 5:OFF */
#define C3M1_AUTO_SLEEP_DEFAULT 1U  /* 10 minutes */
#define C3M1_AUTO_SLEEP_OFF     5U
#define C3M1_BOOT_CLOCK_COUNT   2U  /* 0:OFF, 1:ON (def) */
#define C3M1_PB_SKIP_BRK_COUNT  2U  /* 0:OFF (def), 1:ON */
#define C3M1_DEL_HDR_BRK_COUNT  2U  /* 0:OFF (def), 1:ON (delete _0.._3 after merge) */
#define C3M1_LENS_FOCAL_COUNT   39U    /* 0:OFF, 1..38: nominal lens focal length 4mm..500mm */
#define C3M1_LENS_FOCAL_DEFAULT 6U     /* Default 6mm stock M12 lens (EQ 54mm @ 9x crop) */
#define C3M1_LENS_FOCAL_MAX_MM  500U   /* Raw nominal focal length (mm), 0=OFF, max 500mm */
#define C3M1_LENS_FNUM_MAX_X10  320U   /* Raw f-number * 10 (0.1 step), 0=F0, max 320 (F32.0) */
#define C3M1_LENS_DIST_MIN      (-100) /* WarpRectilinear kr1 = val * 0.002 (-0.200..+0.200, 0=OFF) */
#define C3M1_LENS_DIST_MAX      100
#define C3M1_LENS_VIG_MAX       50U    /* FixVignetteRadial k0 = val * 0.05 (0.00..+2.50, 0=OFF) */
#define C3M1_LENS_CTR_MIN       (-120) /* Optical center offset in VGA px (-120..+120, 2 px step, 0=centered) */
#define C3M1_LENS_CTR_MAX       120
#define C3M1_LENS_CTR_STEP      2
#define C3M1_LENS_DIST_INCAM_CNT 2U    /* 0:OFF (DNG metadata only, def), 1:ON (VF+JPEG+thumb warp) */
#define C3M1_HIGH_ISO_NR_COUNT   2U    /* 0:OFF, 1:ON (def, reserved for JPEG high-ISO NR) */
#define C3M1_ANTI_ALIAS_COUNT    2U    /* 0:OFF, 1:ON (def, VF U1 + DNG 4x4 thumb + JPEG Malvar) */
#define C3M1_DIAL_MODE_MARKED    0U    /* Follow physical shutter dial silkscreen markings (0..15) */
#define C3M1_DIAL_MODE_RELATIVE  1U    /* Ignore silkscreen markings; relative +/-1 command dial */
#define C3M1_DIAL_MODE_COUNT     2U

/* Lens profile list (selecting a preset auto-fills FOCAL, APERTURE, DIST, VIG and writes EXIF LensModel) */
#define C3M1_LENS_PROFILE_UNKNOWN   0U /* Unknown lens (default) */
#define C3M1_LENS_PROFILE_STOCK_6MM 1U /* Stock C3M1 ~54mm-eq lens: 6mm F1.6 (kr1=-0.072, k0=+1.15) */
#define C3M1_LENS_PROFILE_WIDE_4MM  2U /* Wide C3M1 ~36mm-eq lens: 4mm F2.1 (kr1=-0.100, k0=+1.30) */
#define C3M1_LENS_PROFILE_COUNT     3U

typedef struct
{
    const char *menu_label;     /* Short ASCII menu display label (<= 20 chars) */
    const char *exif_name;      /* EXIF LensModel (0xA434) string written to DNG & JPEG */
    uint16_t    focal_mm;       /* Nominal focal length (mm) */
    uint16_t    fnum_x10;       /* Max aperture f-number * 10 (0 = F0) */
    int8_t      distort;        /* WarpRectilinear kr1 / 0.002 */
    uint8_t     vignette;       /* FixVignetteRadial k0 / 0.05 */
} c3m1_lens_profile_t;

typedef enum
{
    CFG_LOAD_OK = 0,
    CFG_LOAD_RECOVERED_TMP,
    CFG_LOAD_MISSING,
    CFG_LOAD_IO_ERR,
    CFG_LOAD_BAD_SIZE,
    CFG_LOAD_BAD_MAGIC,
    CFG_LOAD_BAD_CRC,
} c3m1_cfg_status_t;

typedef struct
{
    uint32_t magic;             /* C3M1_CFG_MAGIC */
    uint16_t schema_ver;        /* C3M1_CFG_SCHEMA */
    uint16_t struct_size;       /* sizeof(c3m1_cfg_t) == 80 */
    uint8_t  fw_major;          /* FW_VER_MAJOR */
    uint8_t  fw_minor;          /* FW_VER_MINOR */
    uint8_t  fw_patch;          /* FW_VER_PATCH */
    uint8_t  lens_dist_incam;   /* 0:OFF (def, DNG OpcodeList3 only), 1:ON (1X VF + JPEG + thumb) */

    /* Persisted camera settings */
    uint8_t  iso_idx;           /* A-mode ISO: 0:AUTO (def), 1:100, 2:200, 3:400, 4:800, 5:1600 */
    uint8_t  max_auto_iso;      /* 0:400, 1:800, 2:1600 (def), 3:3200 */
    uint8_t  min_auto_sht;      /* 0:1/100, 1:1/50 (def), 2:1/25, 3:1/15, 4:1/8 */
    uint8_t  flicker_mode;      /* 0:50HZ (def), 1:60HZ, 2:OFF */
    uint8_t  bat_disp;          /* 0:VOLT (def), 1:PCT */
    uint8_t  film_lever;        /* 1:ON (def), 0:OFF */
    uint8_t  hist_en;           /* 1:ON (def), 0:OFF */
    uint8_t  peak_color;        /* 0:RED (def), 1:YELLOW, 2:WHITE, 3:BLUE */
    uint8_t  grid_en;           /* 0:OFF (def), 1:ON */
    uint8_t  save_mode;         /* 0:DNG (def), 1:DNG+JPG, 2:JPG */
    uint8_t  wb_mode;           /* 0:AUTO (def), 1:3200K, 2:5500K, 3:6500K */
    uint8_t  debug_info;        /* 0:OFF (def), 1:ON (FPS badge above histogram) */
    uint8_t  ev_comp;           /* 0:-2.0EV .. 6:0.0EV (def) .. 12:+2.0EV (1/3 EV step) */
    uint8_t  meter_mode;        /* 0:STD (def), 1:CENTER, 2:ETTR */
    uint8_t  auto_sleep;        /* 0:5M, 1:10M (def), 2:15M, 3:20M, 4:25M, 5:OFF */
    uint8_t  boot_clock;        /* 0:OFF, 1:ON (def: prompt date/time on boot) */
    uint32_t saved_epoch;       /* Last persisted clock epoch since 2000-01-01 (0=unset) */
    uint8_t  pb_skip_brk;       /* 0:OFF (def), 1:ON (skip HDR _0/_1/_2 when _hdr exists) */
    uint8_t  del_hdr_brk;       /* 0:OFF (def), 1:ON (delete HDR _0.._3 after merge finishes) */
    int8_t   lens_distort;      /* -100..+100 -> WarpRectilinear kr1 = val * 0.002 (def 0=OFF) */
    uint8_t  lens_vignette;     /* 0..50    -> FixVignetteRadial k0 = val * 0.05 (def 0=OFF) */
    uint16_t lens_focal_mm;     /* Raw nominal lens focal length (mm), 0=OFF */
    uint16_t lens_fnum_x10;     /* Raw lens aperture f-number * 10 (0.1 step), 0=F0, max 320 */
    uint8_t  lens_profile;      /* Lens profile preset index (0=UNKNOWN def, 1=C3M1 6mm F1.6, 2=C3M1 4mm F2.1) */
    uint8_t  high_iso_nr;       /* 0:OFF, 1:ON (def, ISO-adaptive JPEG + DNG playback NR) */
    uint8_t  anti_alias;        /* 0:OFF, 1:ON (def, unified 1X VF U1 + DNG 4x4 thumb + JPEG 5x5) */
    uint8_t  color_mode;        /* 0:COLOR (def), 1:B&W, 2:B&W HI, 3:B&W RED, 4:CANDY, 5:CANDY 2, 6:CLEAR */
    int8_t   lens_cx_off;       /* -120..+120 (VGA px, def 0) -> optical center X = 320 + cx_off */
    int8_t   lens_cy_off;       /* -120..+120 (VGA px, def 0) -> optical center Y = 240 + cy_off */
    uint8_t  shutter_dial;      /* 0:MARKED (def, follow silkscreen), 1:RELATIVE (+/-1 command dial) */
    uint8_t  rel_dial_pos;      /* A-mode remembered RELATIVE dial pos: 0..15 (def 15=AUTO) */
    uint8_t  exp_mode;          /* 0:P, 1:A (def, native dial+ASA), 2:S, 3:M */
    uint8_t  man_iso_idx;       /* M-mode remembered manual ISO: 1:100 (def)..5:1600 */
    uint8_t  s_dial_pos;        /* S-mode remembered manual shutter: 0..14 (15=seed from live AE) */
    uint8_t  m_dial_pos;        /* M-mode remembered manual shutter: 0..14 (15=seed from live AE) */
    uint8_t  mode_ev_comp[C3M1_EXP_MODE_COUNT]; /* Per-mode remembered EV COMP (P/A/S/M), synced with ev_comp */
    uint8_t  language;          /* 0:EN (def), 1:ZH_CN, 2:ZH_HK, 3:JA */
    uint8_t  lut_strength;      /* 0:100% (def), 1:75%, 2:50%, 3:25% */
    uint8_t  lut_vf_mode;       /* 0:ON (def, 16x32x16 3D live monitor), 1:OFF (clean VF preview) */
    uint8_t  focus_aid;         /* 0:PEAKING (def), 1:PRISM S, 2:PRISM L, 3:OFF (reuses reserved_v24, 0-compat) */
    char     lut_file[C3M1_LUT_FILE_MAX]; /* Active SD LUT filename in 0:/LUTS/ ("" = OFF) */

    uint32_t crc32;             /* IEEE 802.3 CRC-32 of preceding 76 bytes */
} c3m1_cfg_t;

extern c3m1_cfg_t g_cfg;

void              c3m1_cfg_set_defaults(c3m1_cfg_t *cfg);
c3m1_cfg_status_t c3m1_cfg_load(c3m1_cfg_t *cfg);
uint8_t           c3m1_cfg_heal_tmp(void);
uint8_t           c3m1_cfg_save(const c3m1_cfg_t *cfg);

/* Helpers translating menu options to live AE/P-curve & viewfinder parameters */
uint16_t          c3m1_cfg_max_auto_gain_q4(const c3m1_cfg_t *cfg);
uint16_t          c3m1_cfg_min_auto_aec(const c3m1_cfg_t *cfg);
uint16_t          c3m1_cfg_peak_rgb565(const c3m1_cfg_t *cfg);
uint8_t           c3m1_cfg_wb_gains(const c3m1_cfg_t *cfg, uint16_t *wb_r_q8, uint16_t *wb_b_q8);
uint16_t          c3m1_cfg_ae_target_q4(const c3m1_cfg_t *cfg);
const char       *c3m1_cfg_ev_comp_label(uint8_t ev_comp_idx);
uint16_t          c3m1_cfg_lens_focal_preset_mm(uint8_t idx);
uint8_t           c3m1_cfg_lens_focal_find_idx(uint16_t focal_mm);
uint16_t          c3m1_cfg_lens_focal_eq35(uint16_t focal_mm);
void              c3m1_cfg_format_lens_focal(uint16_t focal_mm, char *out, uint8_t out_sz);
void              c3m1_cfg_format_lens_fnum(uint16_t fnum_x10, char *out, uint8_t out_sz);
void              c3m1_cfg_format_lens_dist(int8_t val, char *out, uint8_t out_sz);
void              c3m1_cfg_format_lens_vig(uint8_t val, char *out, uint8_t out_sz);
void              c3m1_cfg_format_lens_center(int8_t cx_off, int8_t cy_off, char *out, uint8_t out_sz);
const c3m1_lens_profile_t *c3m1_cfg_lens_profile_get(uint8_t idx);
const char       *c3m1_cfg_lens_profile_label(uint8_t idx);
const char       *c3m1_cfg_lens_profile_exif_name(uint8_t idx);
void              c3m1_cfg_apply_lens_profile(c3m1_cfg_t *cfg, uint8_t idx);
void              c3m1_cfg_switch_exp_mode(c3m1_cfg_t *cfg, uint8_t new_mode);
uint32_t          c3m1_cfg_auto_sleep_ms(const c3m1_cfg_t *cfg);

/* Independent per-body dark-frame black-level calibration file on SD card:
 *   0:CAYE_CFG/BL<6-hex-UID-hash>.BIN (strict 8.3 short filename, 24-bit CRC32 of 96-bit STM32 UID)
 * Completely decoupled from c3m1.cfg (zero menu schema change), and keyed by each body's
 * 96-bit STM32 UID hash so one SD card can store separate calibrations for multiple cameras
 * without overwriting or cross-applying:
 *   - Body's file present & CRC-valid -> OV7725 TGT_* = tgt_reg (0x90) + 4-anchor GRBG black levels
 *   - Body's file absent / cleared    -> OV7725 TGT_* = 0x80 (reset default) + universal 12 MHz neutral fallback
 */
#define C3M1_DARKCAL_MAGIC      0x43443343UL /* "C3DC" little-endian */
#define C3M1_DARKCAL_VERSION    1U
#define C3M1_DARKCAL_TGT_DEF    0x80U        /* OV7725 reset default (ABLC target = 0) */
#define C3M1_DARKCAL_TGT_CAL    0x90U        /* Calibrated digital pedestal (+16*16 = +256 ADU) */
#define C3M1_DARKCAL_ANCHORS    4U           /* Gain anchors: 1x, 4x, 16x, 31x (ISO 100/400/1600/3200) */
#define C3M1_DARKCAL_MAX_BL     1024U        /* Sanity ceiling for 12-bit black level */

typedef struct
{
    uint32_t magic;
    uint16_t version;
    uint8_t  tgt_reg;                       /* TGT_B/R/Gb/Gr written to OV7725 (0x80..0xBF) */
    uint8_t  reserved;                      /* 0 */
    uint16_t bl[C3M1_DARKCAL_ANCHORS][4];   /* {G0, R, B, G1} 12-bit black levels at [1x, 4x, 16x, 31x] */
    uint32_t crc32;                         /* IEEE 802.3 CRC-32 of preceding 40 bytes */
} c3m1_darkcal_t;

extern c3m1_darkcal_t g_darkcal;
extern uint8_t        g_darkcal_valid;

void    c3m1_darkcal_get_path(char *out, uint8_t out_sz);
uint8_t c3m1_darkcal_load(c3m1_darkcal_t *dc, uint8_t allow_heal);
uint8_t c3m1_darkcal_save(const c3m1_darkcal_t *dc);
uint8_t c3m1_darkcal_delete(void);
void    c3m1_darkcal_eval_bl(uint8_t gain_x, uint16_t bl4[4]);

#endif /* C3M1_CFG_H_ */
