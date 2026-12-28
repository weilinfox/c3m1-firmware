/**
 * @file        main.c
 * @brief       C3M1 (C3MarkI) Digital RAW Camera Firmware
 *              MCU: STM32F103ZET6 | CMOS: OV7725 + AL422B | LCD: 2.0" ST7789V3 (8-bit FSMC)
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0
 *
 * SystemClock_Config() and Error_Handler() retain standard STM32CubeMX HAL
 * initialization sequences (Copyright (c) STMicroelectronics, BSD-3-Clause).
 */

#include <string.h>

#include "main.h"
#include "adc.h"
#include "boot_anim.h"
#include "c3m1_cfg.h"
#include "c3m1_clock.h"
#include "c3m1_dng.h"
#include "c3m1_i18n.h"
#include "c3m1_jpeg.h"
#include "c3m1_log.h"
#include "c3m1_lut.h"
#include "c3m1_opt_rx.h"
#include "c3m1_rtt.h"
#include "c3m1_trng_qr.h"
#include "c3m1_ui_text.h"
#include "fatfs.h"
#include "fw_version.h"
#include "menu.h"
#include "playback.h"
#include "sdio.h"
#include "tim.h"
#include "usart.h"
#include "gpio.h"
#include "fsmc.h"

#include "../../BSP/LED/led.h"
#include "../../BSP/KEY/key.h"
#include "../../BSP/LCD/lcd.h"
#include "../../BSP/OV7725/ov7725.h"
#include "../../BSP/EXTI/exti.h"
#include "../../SYSTEM/delay/delay.h"
#include "../../BSP/STMFLASH/stmflash.h"
#if defined(C3M1_APP_BUILD)
#include "c3m1_bl_api.h"
void c3m1_app_check_bl_abi(void);
void c3m1_app_init_bl_bridge(void);
void c3m1_app_sync_bl_clock(uint32_t hclk_hz);
void __attribute__((noreturn)) c3m1_app_reboot_to_sd_update(void);
#endif

/* ======================== Configuration ======================== */
#define FLASH_SAVE_ADDR             0x08070000UL    /* ShutterCount persistent page */
#define C3M1_PHOTO_DIR              "0:CAYE_CAM"    /* Directory for all saved DNG photos */
#define CFG_SAVE_DEBOUNCE_MS        1200U           /* Delay before persisting ISO changes to SD */
#define VIEWFINDER_HEIGHT           240U            /* Full 4:3 320x240 uncropped live view; bottom 20px translucent HUD */
#define OSD_BAR_Y                   220U
#define OSD_BAR_H                   20U
#define BAT_POLL_INTERVAL_MS        2000U
#define BAT_LOW_WARN_MV             3450U           /* Red voltage warning (~16% loaded) */
#define BAT_MID_WARN_MV             3520U           /* Yellow heads-up warning (~25% loaded) */
#define BAT_CUTOFF_MV               3250U           /* Lock SD writes below 3.25V (if real battery >= 2.0V) */
#define BAT_SLEEP_MV                3200U           /* Force low-power sleep below 3.20V (if real battery >= 2.0V) */
#define BAT_SLEEP_LIGHT_MV          3300U           /* Light-load < 3.30V (0% / ~3.20V loaded rebound) -> silent low-bat sleep */
#define BAT_RECOVER_PCT             25U             /* Light-load % to auto-switch low-bat sleep -> normal sleep */
#define SLEEP_SHALLOW_DURATION_SEC  300U            /* 5 min shallow breathing sleep before 500 kHz / 20 Hz deep sleep */
#define BAT_PRESENT_MIN_MV          2000U           /* Ignore cutoff when bench-powered via ST-Link only */
#define SD_POLL_INTERVAL_MS         500U
#define TOAST_DURATION_MS           1000U
#define HDR_SHUTTER_DELAY_MS        3000UL          /* Tripod self-timer before HDR bracket capture */
#define C3M1_CAPTURE_SENSOR_TIMEOUT 0xFDU
#define C3M1_CAPTURE_CANCELLED      0xFEU

/* ======================== Global State ======================== */
volatile uint16_t ShutterCount = 0;

FRESULT res;
FATFS   fs;
FIL     file;

static uint8_t  g_sd_ready             = 0;
static uint8_t  g_sd_last_pin          = 0;
static uint32_t g_sd_free_kb           = 0UL;
static uint8_t  g_clock_valid          = 0U; /* 1 once seeded from user boot-clock UI or SD saved_epoch */
#define DIAL_POS_AUTO           15U /* OV7725_DIAL_IS_AUTO(pos): pos >= 15U */
#define DIAL_POS_DEFAULT_MANUAL 6U  /* 1/150s default manual shutter fallback in S/M */

static uint8_t  g_dial_pos             = DIAL_POS_AUTO;
static uint8_t  g_phys_dial_last       = 0;
static uint8_t  g_last_manual_dial     = DIAL_POS_DEFAULT_MANUAL;
static uint8_t  g_iso_idx              = 0;
static uint8_t  g_zoom_4x              = 0;
static uint8_t  g_drive_mode           = C3M1_DRIVE_SINGLE; /* Volatile runtime-only drive mode */
static uint8_t  g_hdr_mode             = C3M1_HDR_OFF;      /* Volatile runtime-only HDR merge mode */
static uint8_t  g_jsr_mode             = C3M1_JSR_OFF;      /* Volatile runtime-only JSR burst mode */
static uint8_t  g_shutter_cocked       = 1;
static uint16_t g_bat_mv               = 4000U;
static uint8_t  g_osd_dirty            = 1;
static uint8_t  g_wind_box_drawn       = 0;
static uint32_t g_last_activity_tick   = 0;
static uint32_t g_toast_until          = 0;
static uint32_t g_cfg_save_due         = 0;
static uint8_t  g_pending_btn_evts     = BTN_EVT_NONE; /* Captured mid-frame so 88-140ms paints never drop taps */

/* Shared 4 KB 8-byte-aligned buffer for DNG/JPEG streaming DMA2 writes, RTT FILINFO, and menu f_mkfs() */
static uint8_t  s_sd_io_buf[4096] __attribute__((aligned(8)));

/* Always-RAW live viewfinder AE / AWB / LUT state */
static uint16_t g_auto_aec             = 77U;  /* ~1/100s initial auto shutter @7,653 lines/s */
static uint16_t g_auto_gain_q4         = 16U;  /* 16 = 1.0x (ISO 100) .. 256 = 16.0x (ISO 1600) */
static uint16_t g_wb_r_q8              = 290U; /* 1.13x OV7725 5500K daylight R gain */
static uint16_t g_wb_b_q8              = 444U; /* 1.73x OV7725 5500K daylight B gain */
static uint32_t s_awb_n_sum_r          = 0UL;  /* Neutral-corridor AWB sums (reset each VF frame) */
static uint32_t s_awb_n_sum_g          = 0UL;
static uint32_t s_awb_n_sum_b          = 0UL;
static uint32_t s_awb_n_cnt            = 0UL;
static uint16_t g_last_wb_kelvin       = 0U;   /* Cached OSD WB Kelvin (100K steps) */
static uint16_t g_lut_last_r_q8        = 0U;
static uint16_t g_lut_last_b_q8        = 0U;
static uint16_t g_lut_last_boost_q8    = 0U;
static uint8_t  g_lut_last_gain_x      = 1U;   /* Active hardware gain_x (1..32) for per-channel 12-bit BlackLevel */
static uint16_t g_lut_last_aec         = 500U; /* Active fast-shutter AEC lines (1..500) for incomplete-reset LUT */
static uint16_t g_lut_last_gain_q4     = 16U;  /* Active sensor analog gain in Q4 (16..496) */
static uint16_t g_preview_boost_q8     = 256U; /* 256 = 1.0x digital boost for extreme slow shutters */
static uint8_t  g_ae_settle_frames     = 0U;   /* Skip 1 frame after SCCB write so new exposure settles */
static uint8_t  g_pending_ae_apply     = 0U;   /* Applied atomically right after VSYNC (g_vsync_state==1) */
static uint8_t  g_exposure_dirty_frames = 1U;  /* >0 right after dial/ISO/AE change */
static char     g_last_auto_s_label[10] = "";
static char     g_last_auto_i_label[8]  = "";
static uint16_t g_meter_eff_q4         = 736U; /* Filtered linear green mean Q4 (736 = 46*16 = 0.0 EV) */
static int8_t   g_meter_ev_x10         = 0;    /* Live exposure meter in 0.1 EV (-50..+30) */
static uint8_t  g_vf_fps               = 0U;
static uint8_t  g_cmos_inited          = 0U;   /* Set 1 once ov7725_RAW_init() succeeds */
static uint16_t g_vf_frame_cnt         = 0U;
static uint32_t g_vf_fps_tick          = 0U;
static uint32_t g_vf_paint_ms_sum      = 0U;
static uint16_t g_vf_paint_ms_avg      = 0U;
static uint16_t g_vf_last_paint_ms     = 0U;

/* Filmic S-curve sRGB OETF table (256 B Flash): linear 0..255 -> sRGB 0..255 with crisp IPS contrast */
static const uint8_t s_srgb_lut[256] = {
      0,   9,  16,  21,  25,  29,  32,  35,  38,  41,  44,  47,  49,  52,  54,  57,
     59,  61,  64,  66,  68,  70,  72,  74,  76,  78,  80,  82,  84,  86,  88,  90,
     92,  93,  95,  97,  99, 100, 102, 104, 105, 107, 109, 110, 112, 113, 115, 116,
    118, 119, 121, 122, 124, 125, 127, 128, 129, 131, 132, 134, 135, 136, 137, 139,
    140, 141, 143, 144, 145, 146, 147, 149, 150, 151, 152, 153, 154, 155, 157, 158,
    159, 160, 161, 162, 163, 164, 165, 166, 167, 168, 169, 170, 171, 172, 173, 174,
    175, 176, 176, 177, 178, 179, 180, 181, 182, 183, 183, 184, 185, 186, 187, 187,
    188, 189, 190, 190, 191, 192, 193, 193, 194, 195, 196, 196, 197, 198, 198, 199,
    200, 200, 201, 202, 202, 203, 204, 204, 205, 206, 206, 207, 207, 208, 209, 209,
    210, 210, 211, 212, 212, 213, 213, 214, 214, 215, 215, 216, 216, 217, 218, 218,
    219, 219, 220, 220, 221, 221, 222, 222, 223, 223, 223, 224, 224, 225, 225, 226,
    226, 227, 227, 228, 228, 228, 229, 229, 230, 230, 231, 231, 231, 232, 232, 233,
    233, 233, 234, 234, 235, 235, 235, 236, 236, 237, 237, 237, 238, 238, 239, 239,
    239, 240, 240, 240, 241, 241, 241, 242, 242, 243, 243, 243, 244, 244, 244, 245,
    245, 245, 246, 246, 246, 247, 247, 247, 248, 248, 248, 249, 249, 249, 250, 250,
    250, 251, 251, 251, 252, 252, 252, 252, 253, 253, 253, 254, 254, 254, 255, 255,
};

/* Zero-wait-state SRAM 6-bit sRGB LUTs (768 B contiguous for single-base indexing), 644 B RAW row buf, dual 640 B DMA line bufs */
static uint8_t  s_lut_rgb6[3][256] __attribute__((aligned(4)));
#define s_lut_r6 (s_lut_rgb6[0])
#define s_lut_g6 (s_lut_rgb6[1]) /* Shared by demosaic + zero-unpack focus peaking */
#define s_lut_b6 (s_lut_rgb6[2])
static uint8_t  s_raw_row_buf[648] __attribute__((aligned(4)));
static uint8_t  s_line_buf[2][640] __attribute__((aligned(4)));

/* 256-entry 12-bit inverse LUT for OV7725 GAM1..GAM15 (0..4064, 0.25-LSB precision; shared by DNG 0xC618, LCD LUT & JPEG) */
static const uint16_t s_inv_gamma_12[256] = {
       0,    5,   11,   16,   21,   27,   32,   37,   43,   48,   53,   59,   64,   70,   77,   83,
      90,   96,  102,  109,  115,  122,  128,  134,  141,  147,  154,  160,  166,  173,  179,  186,
     192,  198,  205,  211,  218,  224,  230,  237,  243,  250,  256,  263,  270,  277,  284,  292,
     299,  306,  313,  320,  327,  334,  341,  348,  356,  363,  370,  377,  384,  391,  398,  405,
     412,  420,  427,  434,  441,  448,  455,  462,  469,  476,  484,  491,  498,  505,  512,  519,
     525,  532,  539,  546,  552,  559,  566,  573,  579,  586,  593,  600,  606,  613,  620,  627,
     633,  640,  649,  658,  667,  677,  686,  695,  704,  713,  722,  731,  741,  750,  759,  768,
     779,  789,  800,  811,  821,  832,  843,  853,  864,  875,  885,  896,  908,  919,  931,  943,
     954,  966,  977,  989, 1001, 1012, 1024, 1040, 1056, 1072, 1088, 1104, 1120, 1136, 1152, 1166,
    1180, 1195, 1209, 1223, 1237, 1252, 1266, 1280, 1300, 1319, 1339, 1359, 1378, 1398, 1418, 1438,
    1457, 1477, 1497, 1516, 1536, 1559, 1583, 1606, 1629, 1652, 1676, 1699, 1722, 1745, 1769, 1792,
    1815, 1839, 1862, 1885, 1908, 1932, 1955, 1978, 2001, 2025, 2048, 2071, 2095, 2118, 2141, 2164,
    2188, 2211, 2234, 2257, 2281, 2304, 2332, 2361, 2389, 2418, 2446, 2475, 2503, 2532, 2560, 2588,
    2617, 2645, 2674, 2702, 2731, 2759, 2788, 2816, 2846, 2876, 2906, 2936, 2967, 2997, 3027, 3057,
    3087, 3117, 3147, 3177, 3208, 3238, 3268, 3298, 3328, 3360, 3392, 3424, 3456, 3488, 3520, 3552,
    3584, 3616, 3648, 3680, 3712, 3744, 3776, 3808, 3840, 3872, 3904, 3936, 3968, 4000, 4032, 4064,
};

void SystemClock_Config(void);

/* ======================== Flash Counter & SD Helpers ======================== */
static uint16_t shutter_count_add(uint16_t base, uint16_t delta)
{
    /* Keep valid shutter numbers in 1..65534 (reserve 0xFFFF strictly as erased Flash sentinel) */
    uint32_t s = (uint32_t)base + (uint32_t)delta;
    while (s > (uint32_t)STMFLASH_CNT_MAX_VAL)
    {
        s -= (uint32_t)STMFLASH_CNT_MAX_VAL;
    }
    return (uint16_t)s;
}

static uint16_t shutter_count_load(void)
{
    uint16_t val = 0U;
    (void)stmflash_counter_load(FLASH_SAVE_ADDR, &val, NULL, NULL);
    ShutterCount = val;
    return val;
}

static void shutter_count_save(uint16_t val)
{
    if (!stmflash_counter_save(FLASH_SAVE_ADDR, val))
    {
        C3M1_LOG("FLASH cnt save err (#%u)\r\n", (unsigned int)val);
    }
}

static uint8_t shutter_cnt_get_mode(void)
{
    return stmflash_counter_detect_mode(FLASH_SAVE_ADDR);
}

static uint16_t shutter_cnt_get_slots(void)
{
    uint16_t val   = 0U;
    uint16_t slots = 0U;
    (void)stmflash_counter_load(FLASH_SAVE_ADDR, &val, NULL, &slots);
    return slots;
}

static uint8_t shutter_cnt_set_mode(uint8_t mode)
{
    uint16_t cur = ShutterCount;
    if (!stmflash_counter_set_mode(FLASH_SAVE_ADDR, mode, cur))
    {
        C3M1_LOG("FLASH cnt mode err (%u)\r\n", (unsigned int)mode);
        return 0U;
    }
    uint8_t  det_mode = 0U;
    uint16_t det_slot = 0U;
    uint16_t det_val  = 0U;
    (void)stmflash_counter_load(FLASH_SAVE_ADDR, &det_val, &det_mode, &det_slot);
    ShutterCount = det_val;
    C3M1_LOG("FLASH cnt -> %s (#%u, slot %u)\r\n",
           (det_mode != 0U) ? "WEAR-LVL" : "STOCK",
           (unsigned int)det_val, (unsigned int)det_slot);
    return (det_mode == mode) ? 1U : 0U;
}

static uint8_t sd_ensure_photo_dir(void)
{
    FRESULT dres = f_mkdir(C3M1_PHOTO_DIR);
    if (dres == FR_OK || dres == FR_EXIST)
    {
        return 1U;
    }
    C3M1_LOG("SD mkdir err:%d (%s)\r\n", dres, C3M1_PHOTO_DIR);
    return 0U;
}

static uint8_t sd_ensure_photo_day_dir(const c3m1_datetime_t *dt, char *out_dir, size_t out_sz)
{
    if (!sd_ensure_photo_dir())
    {
        return 0U;
    }
    snprintf(out_dir, out_sz, "%s/%04u%02u%02u",
             C3M1_PHOTO_DIR,
             (unsigned int)dt->year,
             (unsigned int)dt->month,
             (unsigned int)dt->day);
    FRESULT dres = f_mkdir(out_dir);
    if (dres == FR_OK || dres == FR_EXIST)
    {
        return 1U;
    }
    C3M1_LOG("SD mkdir err:%d (%s)\r\n", dres, out_dir);
    return 0U;
}

static uint8_t battery_is_cutoff_low(void)
{
    g_bat_mv = adc_battery_get_mv();
    return (g_bat_mv >= BAT_PRESENT_MIN_MV && g_bat_mv < BAT_CUTOFF_MV) ? 1U : 0U;
}

static void raw_preview_rebuild_luts(uint16_t wb_r_q8, uint16_t wb_b_q8, uint16_t boost_q8,
                                     uint8_t gain_x, uint16_t aec_fast, uint16_t gain_q4);

static int8_t meter_eff_q4_to_ev_x10(uint32_t eff_q4)
{
    /* lut[k] = round(256 * log2(1 + k/16)) for k = 0..16 */
    static const uint16_t log2_lut[17] = {
        0U, 22U, 43U, 64U, 82U, 100U, 117U, 134U, 150U,
        165U, 180U, 194U, 207U, 220U, 233U, 245U, 256U,
    };
    if (eff_q4 <= 23UL) return -50; /* <= -5.0 EV */

    uint32_t msb  = 31UL - (uint32_t)__builtin_clz(eff_q4);
    uint32_t m_q8 = (msb >= 8UL) ? (eff_q4 >> (msb - 8UL)) : (eff_q4 << (8UL - msb));
    uint32_t idx  = (m_q8 - 256UL) >> 4;
    uint32_t rem  = (m_q8 - 256UL) & 0x0FUL;
    if (idx > 15UL) { idx = 15UL; rem = 16UL; }

    uint32_t frac_q8  = log2_lut[idx] + (((log2_lut[idx + 1UL] - log2_lut[idx]) * rem + 8UL) >> 4);
    int32_t  log2_q8  = (int32_t)((msb << 8) + frac_q8);
    int32_t  ev_q8    = log2_q8 - 2438; /* 2438 = round(256 * log2(46 * 16)) -> 18% linear gray = 0.0 EV */
    int32_t  ev_x10   = (ev_q8 >= 0) ? ((ev_q8 * 10 + 128) >> 8) : -(((-ev_q8) * 10 + 128) >> 8);
    if (ev_x10 < -50) ev_x10 = -50;
    if (ev_x10 >  30) ev_x10 =  30;
    return (int8_t)ev_x10;
}

static int8_t main_dial_wrap_delta(uint8_t prev, uint8_t now)
{
    int8_t d = (int8_t)((now - prev) & 0x0FU);
    if (d > 8)
    {
        d -= 16;
    }
    return d;
}

static uint8_t camera_exp_program_exif(void)
{
    switch (g_cfg.exp_mode)
    {
        case C3M1_EXP_P: return 2U; /* Normal Program */
        case C3M1_EXP_S: return 4U; /* Shutter Priority */
        case C3M1_EXP_M: return 1U; /* Manual */
        case C3M1_EXP_A:
        default:
        {
            uint8_t auto_s = ov7725_is_auto_shutter(g_dial_pos) ? 1U : 0U;
            uint8_t auto_i = (g_iso_idx == 0U) ? 1U : 0U;
            if (auto_s && auto_i) return 2U;
            if (auto_s)           return 3U;
            if (auto_i)           return 4U;
            return 1U;
        }
    }
}

static uint8_t camera_nearest_manual_dial(uint16_t aec_fast)
{
    uint8_t  best = DIAL_POS_DEFAULT_MANUAL;
    uint32_t best_diff = 0xFFFFFFFFUL;
    for (uint8_t i = 0U; i < DIAL_POS_AUTO; i++)
    {
        uint32_t m_aec = ov7725_get_manual_aec_fast(i);
        uint32_t d = (m_aec > (uint32_t)aec_fast) ? (m_aec - (uint32_t)aec_fast) : ((uint32_t)aec_fast - m_aec);
        if (d < best_diff)
        {
            best_diff = d;
            best = i;
        }
    }
    return best;
}

static uint8_t *camera_mode_manual_dial_slot(void)
{
    return (g_cfg.exp_mode == C3M1_EXP_S) ? &g_cfg.s_dial_pos : &g_cfg.m_dial_pos;
}

static uint8_t camera_last_manual_dial(void)
{
    uint8_t saved = *camera_mode_manual_dial_slot();
    if (saved < DIAL_POS_AUTO)
    {
        return saved;
    }
    if (g_last_manual_dial < DIAL_POS_AUTO)
    {
        return g_last_manual_dial;
    }
    return DIAL_POS_DEFAULT_MANUAL;
}

static uint8_t camera_sync_dial_on_resume(void)
{
    uint8_t phys = key_read_shutter_dial();
    g_phys_dial_last = phys;
    if (g_cfg.exp_mode == C3M1_EXP_P)
    {
        return DIAL_POS_AUTO;
    }
    if (g_cfg.exp_mode == C3M1_EXP_A)
    {
        if (g_cfg.shutter_dial == C3M1_DIAL_MODE_RELATIVE)
        {
            uint8_t pos = (g_cfg.rel_dial_pos <= DIAL_POS_AUTO) ? g_cfg.rel_dial_pos : DIAL_POS_AUTO;
            if (pos < DIAL_POS_AUTO) g_last_manual_dial = pos;
            return pos;
        }
        if (phys < DIAL_POS_AUTO) g_last_manual_dial = phys;
        return phys;
    }
    /* S / M: independent per-mode remembered manual shutter (0..14) */
    uint8_t *slot      = camera_mode_manual_dial_slot();
    uint8_t  prev_slot = *slot;
    uint8_t  res;
    if (g_cfg.shutter_dial == C3M1_DIAL_MODE_RELATIVE)
    {
        if (*slot >= DIAL_POS_AUTO)
        {
            *slot = (!ov7725_is_auto_shutter(g_dial_pos)) ? g_dial_pos : camera_nearest_manual_dial(g_auto_aec);
        }
        res = *slot;
    }
    else if (phys < DIAL_POS_AUTO)
    {
        *slot = phys;
        res   = phys;
    }
    else
    {
        if (*slot >= DIAL_POS_AUTO)
        {
            *slot = (!ov7725_is_auto_shutter(g_dial_pos)) ? g_dial_pos : camera_nearest_manual_dial(g_auto_aec);
        }
        res = *slot;
    }
    if (*slot != prev_slot && g_sd_ready)
    {
        uint32_t due = HAL_GetTick() + CFG_SAVE_DEBOUNCE_MS;
        g_cfg_save_due = (due == 0U) ? 1U : due;
    }
    g_last_manual_dial = res;
    return res;
}

static uint8_t camera_poll_dial_pos(uint32_t now, uint8_t *ev_changed)
{
    if (ev_changed != NULL)
    {
        *ev_changed = 0U;
    }
    uint8_t phys = key_read_shutter_dial();
    if (g_cfg.exp_mode == C3M1_EXP_P)
    {
        int8_t dd = main_dial_wrap_delta(g_phys_dial_last, phys);
        g_phys_dial_last = phys;
        if (dd != 0)
        {
            int16_t cur = (g_cfg.ev_comp < C3M1_EV_COMP_COUNT) ? (int16_t)g_cfg.ev_comp : (int16_t)C3M1_EV_COMP_ZERO;
            int16_t nv  = cur + (int16_t)dd;
            if (nv < 0) nv = 0;
            if (nv >= (int16_t)C3M1_EV_COMP_COUNT) nv = (int16_t)(C3M1_EV_COMP_COUNT - 1U);
            if ((uint8_t)nv != g_cfg.ev_comp)
            {
                g_cfg.ev_comp                    = (uint8_t)nv;
                g_cfg.mode_ev_comp[C3M1_EXP_P]   = (uint8_t)nv;
                g_ae_settle_frames               = 0U;
                if (g_sd_ready)
                {
                    g_cfg_save_due = now + CFG_SAVE_DEBOUNCE_MS;
                    if (g_cfg_save_due == 0U) g_cfg_save_due = 1U;
                }
                if (ev_changed != NULL)
                {
                    *ev_changed = 1U;
                }
            }
        }
        return DIAL_POS_AUTO;
    }
    if (g_cfg.exp_mode == C3M1_EXP_A)
    {
        if (g_cfg.shutter_dial == C3M1_DIAL_MODE_RELATIVE)
        {
            int8_t dd = main_dial_wrap_delta(g_phys_dial_last, phys);
            g_phys_dial_last = phys;
            if (dd != 0)
            {
                uint8_t next = (uint8_t)(((int16_t)g_dial_pos + (int16_t)dd) & 0x0FU);
                g_cfg.rel_dial_pos = next;
                if (next < DIAL_POS_AUTO) g_last_manual_dial = next;
                if (g_sd_ready)
                {
                    g_cfg_save_due = now + CFG_SAVE_DEBOUNCE_MS;
                    if (g_cfg_save_due == 0U) g_cfg_save_due = 1U;
                }
                return next;
            }
            return g_dial_pos;
        }
        g_phys_dial_last = phys;
        if (phys < DIAL_POS_AUTO) g_last_manual_dial = phys;
        return phys;
    }
    /* S / M: independent per-mode manual shutter only (0..14) */
    uint8_t *slot = camera_mode_manual_dial_slot();
    if (g_cfg.shutter_dial == C3M1_DIAL_MODE_RELATIVE)
    {
        int8_t dd = main_dial_wrap_delta(g_phys_dial_last, phys);
        g_phys_dial_last = phys;
        if (dd != 0)
        {
            int16_t cur  = (g_dial_pos < DIAL_POS_AUTO) ? (int16_t)g_dial_pos : (int16_t)camera_last_manual_dial();
            int16_t next = (cur + (int16_t)dd) % (int16_t)DIAL_POS_AUTO;
            if (next < 0) next += (int16_t)DIAL_POS_AUTO;
            *slot              = (uint8_t)next;
            g_last_manual_dial = (uint8_t)next;
            if (g_sd_ready)
            {
                g_cfg_save_due = now + CFG_SAVE_DEBOUNCE_MS;
                if (g_cfg_save_due == 0U) g_cfg_save_due = 1U;
            }
            return (uint8_t)next;
        }
        return (g_dial_pos < DIAL_POS_AUTO) ? g_dial_pos : camera_last_manual_dial();
    }
    g_phys_dial_last = phys;
    if (phys < DIAL_POS_AUTO)
    {
        if (*slot != phys)
        {
            *slot = phys;
            if (g_sd_ready)
            {
                g_cfg_save_due = now + CFG_SAVE_DEBOUNCE_MS;
                if (g_cfg_save_due == 0U) g_cfg_save_due = 1U;
            }
        }
        g_last_manual_dial = phys;
        return phys;
    }
    return (g_dial_pos < DIAL_POS_AUTO) ? g_dial_pos : camera_last_manual_dial();
}

static void cfg_apply_to_runtime(void)
{
    if (g_cfg.exp_mode >= C3M1_EXP_MODE_COUNT)
    {
        g_cfg.exp_mode = C3M1_EXP_A;
    }
    if (g_cfg.mode_ev_comp[g_cfg.exp_mode] < C3M1_EV_COMP_COUNT)
    {
        g_cfg.ev_comp = g_cfg.mode_ev_comp[g_cfg.exp_mode];
    }
    if (g_cfg.iso_idx >= OV7725_ISO_COUNT)
    {
        g_cfg.iso_idx = 0U;
    }
    if (g_cfg.man_iso_idx < 1U || g_cfg.man_iso_idx >= OV7725_ISO_COUNT)
    {
        g_cfg.man_iso_idx = 1U;
    }
    if (g_cfg.exp_mode == C3M1_EXP_P || g_cfg.exp_mode == C3M1_EXP_S)
    {
        g_iso_idx = 0U;
    }
    else if (g_cfg.exp_mode == C3M1_EXP_M)
    {
        g_iso_idx = g_cfg.man_iso_idx;
    }
    else
    {
        g_iso_idx = g_cfg.iso_idx;
    }
    uint16_t max_gain = c3m1_cfg_max_auto_gain_q4(&g_cfg);
    uint16_t max_aec  = c3m1_cfg_min_auto_aec(&g_cfg);
    if (g_auto_gain_q4 > max_gain) g_auto_gain_q4 = max_gain;
    if (g_auto_aec > max_aec)      g_auto_aec     = max_aec;

    uint16_t wbr = 0U, wbb = 0U;
    if (c3m1_cfg_wb_gains(&g_cfg, &wbr, &wbb))
    {
        g_wb_r_q8 = wbr;
        g_wb_b_q8 = wbb;
        raw_preview_rebuild_luts(g_wb_r_q8, g_wb_b_q8, g_preview_boost_q8,
                                 g_lut_last_gain_x, g_lut_last_aec, g_lut_last_gain_q4);
    }

    if (!g_cfg.film_lever)
    {
        g_shutter_cocked = 1U;
        g_wind_box_drawn = 0U;
    }
    g_last_auto_s_label[0] = '\0';
    g_last_auto_i_label[0] = '\0';
    g_last_wb_kelvin       = 0U;
}

static void sd_refresh_free_kb(void)
{
    if (!g_sd_ready)
    {
        g_sd_free_kb = 0UL;
        return;
    }

    DWORD  fre_clust = 0UL;
    FATFS *pfs       = NULL;
    if (f_getfree("0:", &fre_clust, &pfs) == FR_OK && pfs != NULL)
    {
        uint64_t free_kb = ((uint64_t)fre_clust * (uint64_t)pfs->csize) >> 1; /* 512 B/sector -> KB */
        g_sd_free_kb = (free_kb > 0xFFFFFFFFULL) ? 0xFFFFFFFFUL : (uint32_t)free_kb;
    }
}

static void darkcal_sync_sensor_tgt(void)
{
    if (g_cmos_inited != 0U)
    {
        ov7725_set_blc_target((g_darkcal_valid != 0U) ? g_darkcal.tgt_reg : C3M1_DARKCAL_TGT_DEF);
        g_lut_last_r_q8 = 0U;
        if (g_exposure_dirty_frames < 4U)
        {
            g_exposure_dirty_frames = 4U;
        }
    }
}

static void darkcal_clear_to_default(void)
{
    g_darkcal_valid = 0U;
    darkcal_sync_sensor_tgt();
}

static uint8_t sd_try_mount(void)
{
#if C3M1_DEBUG_LOG
    static const char *const fs_names[] = { "NONE", "FAT12", "FAT16", "FAT32", "exFAT" };
#endif

    g_sd_last_pin = sd_card_is_present();
    if (!g_sd_last_pin)
    {
        MX_SDIO_SD_DeInit();
        g_sd_ready   = 0;
        g_sd_free_kb = 0UL;
        darkcal_clear_to_default();
        C3M1_LOG("NO_SD_CARD\r\n");
        return 0;
    }
    if (MX_SDIO_SD_Init() != 0)
    {
        MX_SDIO_SD_DeInit();
        g_sd_ready   = 0;
        g_sd_free_kb = 0UL;
        darkcal_clear_to_default();
        C3M1_LOG("SDIO init failed\r\n");
        return 0;
    }
    res = f_mount(&fs, "0:", 1);
    if (res == FR_OK)
    {
#if C3M1_DEBUG_LOG
        const char *fs_str = (fs.fs_type <= FS_EXFAT) ? fs_names[fs.fs_type] : "UNK";
#endif
        g_sd_ready = 1;
        sd_ensure_photo_dir();
        (void)f_mkdir(C3M1_LUT_DIR);
        C3M1_LOG("SD_Mounted: %s (%lu MB)\r\n", fs_str, (unsigned long)sd_get_total_mb());
        c3m1_cfg_status_t cst = c3m1_cfg_load(&g_cfg);
        if (cst == CFG_LOAD_IO_ERR)
        {
            delay_ms(20);
            cst = c3m1_cfg_load(&g_cfg);
        }
        if ((cst == CFG_LOAD_OK || cst == CFG_LOAD_RECOVERED_TMP) &&
            !g_clock_valid && g_cfg.saved_epoch != 0UL)
        {
            /* Restore persisted SD clock when booting without prompt or hot-inserting SD after cardless boot */
            c3m1_clock_set_epoch(g_cfg.saved_epoch);
            g_clock_valid = 1U;
        }
        if (cst == CFG_LOAD_RECOVERED_TMP && !battery_is_cutoff_low())
        {
            (void)c3m1_cfg_heal_tmp();
        }
        else if (cst != CFG_LOAD_OK && cst != CFG_LOAD_RECOVERED_TMP &&
                 cst != CFG_LOAD_IO_ERR && !battery_is_cutoff_low())
        {
            if (c3m1_cfg_save(&g_cfg))
            {
                g_cfg_save_due = 0U;
            }
        }
        if (C3M1_COLOR_IS_BUILTIN_LUT(g_cfg.color_mode))
        {
            c3m1_lut_load_builtin_for_mode(g_cfg.color_mode);
        }
        else if (g_cfg.color_mode == C3M1_COLOR_COLOR && g_cfg.lut_file[0] != '\0')
        {
            if (!c3m1_lut_load_file(g_cfg.lut_file))
            {
                c3m1_lut_unload();
            }
        }
        else
        {
            c3m1_lut_unload();
        }
        g_darkcal_valid = c3m1_darkcal_load(&g_darkcal, !battery_is_cutoff_low());
        darkcal_sync_sensor_tgt();
        cfg_apply_to_runtime();
        sd_refresh_free_kb();
        return 1;
    }
    MX_SDIO_SD_DeInit();
    g_sd_ready   = 0;
    g_sd_free_kb = 0UL;
    darkcal_clear_to_default();
    C3M1_LOG("SD_ERR:%d\r\n", res);
    return 0;
}

static uint8_t sd_prepare_for_format(void)
{
    if (!sd_card_is_present())
    {
        return 0U;
    }
    if (!g_sd_ready)
    {
        MX_SDIO_SD_DeInit();
        if (MX_SDIO_SD_Init() != 0)
        {
            MX_SDIO_SD_DeInit();
            return 0U;
        }
    }
    return 1U;
}

static uint8_t sd_remount_after_format(void)
{
    g_sd_last_pin = sd_card_is_present();
    res = f_mount(&fs, "0:", 1);
    if (res == FR_OK)
    {
        g_sd_ready = 1;
        sd_ensure_photo_dir();
        (void)f_mkdir(C3M1_LUT_DIR);
        sd_refresh_free_kb();
        return 1;
    }
    g_sd_ready   = 0;
    g_sd_free_kb = 0UL;
    darkcal_clear_to_default();
    return 0;
}

/* ======================== OSD Status Bar & Toast ======================== */
/* Unified centered modal prompt box (same style as NO SD CARD!) */
#define PROMPT_BOX_X0       24U
#define PROMPT_BOX_Y0       92U
#define PROMPT_BOX_X1       295U
#define PROMPT_BOX_Y1       132U

static void osd_draw_center_box(const char *msg, uint16_t color)
{
    size_t   len   = strlen(msg);
    uint16_t box_w = (PROMPT_BOX_X1 - PROMPT_BOX_X0 + 1U);
    uint16_t txt_w = (uint16_t)(len * 8U); /* 16px font = 8px per char */
    uint16_t tx    = (txt_w < box_w) ? (uint16_t)(PROMPT_BOX_X0 + (box_w - txt_w) / 2U)
                                     : (uint16_t)(PROMPT_BOX_X0 + 4U);

    g_back_color = BLACK;
    lcd_fill(PROMPT_BOX_X0, PROMPT_BOX_Y0, PROMPT_BOX_X1, PROMPT_BOX_Y1, BLACK);
    lcd_draw_rectangle(PROMPT_BOX_X0, PROMPT_BOX_Y0, PROMPT_BOX_X1, PROMPT_BOX_Y1, color);
    lcd_show_string(tx, PROMPT_BOX_Y0 + 12U, box_w - 8U, 16, 16, msg, color);
}

/* Inline translucent bottom HUD buffer: 320x12 @ 4-bit palette index (1,920 B .bss, 0=translucent bg) */
static uint8_t  s_osd_bar_buf[12][160];

/* Transparent top-left mirrorless HUD (remaining shots + shooting mode, NO background shadow) */
#define TOP_HUD_X0          4U
#define TOP_HUD_Y0          4U      /* Pair-aligned even..odd (4..15 = 12px font height) */
#define TOP_HUD_Y1          15U
#define TOP_HUD_W           124U    /* Up to 20 chars x 6px = 120px (P/A/S/M + >99999 + H16x30/D+J + CND2) */
static uint8_t  s_top_hud_buf[12][TOP_HUD_W / 2U];

enum
{
    OSD_COL_BG     = 0U,
    OSD_COL_WHITE  = 1U,
    OSD_COL_YELLOW = 2U,
    OSD_COL_CYAN   = 3U,
    OSD_COL_GREEN  = 4U,
    OSD_COL_RED    = 5U,
    OSD_COL_ORANGE = 6U,
    OSD_COL_GRAY   = 7U,
};

static const uint16_t s_osd_pal[8] = {
    BLACK, WHITE, YELLOW, CYAN, GREEN, RED, ORANGE, GRAY,
};

static uint8_t osd_rgb565_to_idx(uint16_t c)
{
    switch (c)
    {
        case WHITE:  return OSD_COL_WHITE;
        case YELLOW: return OSD_COL_YELLOW;
        case CYAN:   return OSD_COL_CYAN;
        case GREEN:  return OSD_COL_GREEN;
        case RED:    return OSD_COL_RED;
        case ORANGE: return OSD_COL_ORANGE;
        case GRAY:   return OSD_COL_GRAY;
        default:     return OSD_COL_WHITE;
    }
}

static void osd_put_str_4bit(uint8_t *buf, uint16_t row_bytes, uint16_t buf_w,
                             uint16_t x, uint16_t max_w, const char *s, uint8_t col_idx)
{
    uint16_t xmax = (uint16_t)(x + max_w);
    if (xmax > buf_w) xmax = buf_w;
    while (*s != '\0' && (x + 6U) <= xmax)
    {
        const uint8_t *glyph = lcd_get_font12(*s++);
        for (uint8_t cx = 0U; cx < 6U; cx++)
        {
            uint16_t px = (uint16_t)(x + cx);
            uint8_t  b0 = glyph[cx * 2U];
            uint8_t  b1 = glyph[cx * 2U + 1U];
            uint16_t bi = (uint16_t)(px >> 1);
            uint8_t  hi = (uint8_t)(px & 1U);
            for (uint8_t r = 0U; r < 8U; r++)
            {
                if (b0 & (0x80U >> r))
                {
                    uint8_t *cell = &buf[(uint16_t)r * row_bytes + bi];
                    if (hi) *cell = (uint8_t)((*cell & 0x0FU) | (col_idx << 4));
                    else    *cell = (uint8_t)((*cell & 0xF0U) | col_idx);
                }
            }
            for (uint8_t r = 0U; r < 4U; r++)
            {
                if (b1 & (0x80U >> r))
                {
                    uint8_t *cell = &buf[(uint16_t)(8U + r) * row_bytes + bi];
                    if (hi) *cell = (uint8_t)((*cell & 0x0FU) | (col_idx << 4));
                    else    *cell = (uint8_t)((*cell & 0xF0U) | col_idx);
                }
            }
        }
        x = (uint16_t)(x + 6U);
    }
}

static void osd_bar_put_str(uint16_t x, uint16_t max_w, const char *s, uint8_t col_idx)
{
    osd_put_str_4bit(&s_osd_bar_buf[0][0], 160U, 320U, x, max_w, s, col_idx);
}

static uint8_t jsr_frame_count(uint8_t jsr_mode)
{
    if (jsr_mode == C3M1_JSR_30F) return 30U;
    if (jsr_mode == C3M1_JSR_14F) return 14U;
    if (jsr_mode == C3M1_JSR_7F)  return 7U;
    return 0U;
}

static uint32_t camera_est_shot_kb(void)
{
    uint32_t hdr_nf = (g_hdr_mode == C3M1_HDR_16B_4F) ? 4UL
                    : ((g_hdr_mode == C3M1_HDR_14B_3F) ? 3UL
                    : ((g_hdr_mode == C3M1_HDR_12B_2F) ? 2UL : 0UL));
    if (g_jsr_mode != C3M1_JSR_OFF)
    {
        uint32_t total_sets = (uint32_t)jsr_frame_count(g_jsr_mode) + 1UL; /* N light + 1 dark */
        uint32_t per_set_kb = (hdr_nf > 0UL)
                            ? (g_cfg.del_hdr_brk ? 704UL : (hdr_nf * 384UL + 704UL))
                            : 384UL;
        return total_sets * per_set_kb;
    }
    if (hdr_nf > 0UL)
    {
        return g_cfg.del_hdr_brk ? 704UL : (hdr_nf * 384UL + 672UL);
    }
    uint32_t single_kb = (g_cfg.save_mode == C3M1_SAVE_DNG_JPG) ? 560UL
                       : ((g_cfg.save_mode == C3M1_SAVE_JPG) ? 176UL : 384UL);
    if (g_drive_mode == C3M1_DRIVE_AEB)
    {
        return 3UL * single_kb; /* 3 independent bracketed frames (no HDR merge) */
    }
    return single_kb;
}

static void osd_rebuild_top_hud_buf(void)
{
    char    cnt_str[10];
    char    mode_buf[10];
    uint8_t cnt_col = OSD_COL_WHITE;

    memset(s_top_hud_buf, 0, sizeof(s_top_hud_buf));

    static const char    *const s_exp_badge[C3M1_EXP_MODE_COUNT] = { "P", "A", "S", "M" };
    static const uint8_t        s_exp_col[C3M1_EXP_MODE_COUNT]   = { OSD_COL_GREEN, OSD_COL_CYAN, OSD_COL_YELLOW, OSD_COL_ORANGE };
    uint8_t em = (g_cfg.exp_mode < C3M1_EXP_MODE_COUNT) ? g_cfg.exp_mode : C3M1_EXP_A;
    osd_put_str_4bit(&s_top_hud_buf[0][0], TOP_HUD_W / 2U, TOP_HUD_W, 0U, 6U, s_exp_badge[em], s_exp_col[em]);

    if (!g_sd_ready)
    {
        snprintf(cnt_str, sizeof(cnt_str), "----");
        cnt_col = OSD_COL_RED;
    }
    else
    {
        uint32_t shot_kb = camera_est_shot_kb();
        uint32_t rem     = g_sd_free_kb / shot_kb;
        if (rem > 99999UL)
        {
            snprintf(cnt_str, sizeof(cnt_str), ">99999");
        }
        else
        {
            snprintf(cnt_str, sizeof(cnt_str), "%lu", (unsigned long)rem);
            if (rem == 0UL)       cnt_col = OSD_COL_RED;
            else if (rem < 50UL)  cnt_col = OSD_COL_YELLOW;
        }
    }

    uint16_t cnt_x = 10U;
    uint16_t cnt_w = (uint16_t)(strlen(cnt_str) * 6U);
    osd_put_str_4bit(&s_top_hud_buf[0][0], TOP_HUD_W / 2U, TOP_HUD_W, cnt_x, cnt_w, cnt_str, cnt_col);

    const char *mode_str;
    uint8_t     mode_col;
    if (g_jsr_mode != C3M1_JSR_OFF)
    {
        uint8_t n = jsr_frame_count(g_jsr_mode);
        if (g_hdr_mode == C3M1_HDR_16B_4F)
        {
            snprintf(mode_buf, sizeof(mode_buf), "H16x%u", (unsigned int)n);
        }
        else if (g_hdr_mode == C3M1_HDR_14B_3F)
        {
            snprintf(mode_buf, sizeof(mode_buf), "H14x%u", (unsigned int)n);
        }
        else if (g_hdr_mode == C3M1_HDR_12B_2F)
        {
            snprintf(mode_buf, sizeof(mode_buf), "H12x%u", (unsigned int)n);
        }
        else
        {
            snprintf(mode_buf, sizeof(mode_buf), "JSR%u", (unsigned int)n);
        }
        mode_str = mode_buf;
        mode_col = OSD_COL_CYAN;
    }
    else if (g_hdr_mode == C3M1_HDR_16B_4F)
    {
        mode_str = "H16";
        mode_col = OSD_COL_CYAN;
    }
    else if (g_hdr_mode == C3M1_HDR_14B_3F)
    {
        mode_str = "H14";
        mode_col = OSD_COL_CYAN;
    }
    else if (g_hdr_mode == C3M1_HDR_12B_2F)
    {
        mode_str = "H12";
        mode_col = OSD_COL_CYAN;
    }
    else if (g_drive_mode == C3M1_DRIVE_AEB)
    {
        if (g_cfg.save_mode == C3M1_SAVE_DNG_JPG)      mode_str = "AEB+J";
        else if (g_cfg.save_mode == C3M1_SAVE_JPG)     mode_str = "AEBJ";
        else                                           mode_str = "AEB";
        mode_col = OSD_COL_ORANGE;
    }
    else if (g_drive_mode == C3M1_DRIVE_BURST)
    {
        if (g_cfg.save_mode == C3M1_SAVE_DNG_JPG)
        {
            mode_str = "B:D+J";
            mode_col = OSD_COL_YELLOW;
        }
        else if (g_cfg.save_mode == C3M1_SAVE_JPG)
        {
            mode_str = "B:JPG";
            mode_col = OSD_COL_GREEN;
        }
        else
        {
            mode_str = "B:DNG";
            mode_col = OSD_COL_CYAN;
        }
    }
    else if (g_cfg.save_mode == C3M1_SAVE_DNG_JPG)
    {
        mode_str = "D+J";
        mode_col = OSD_COL_YELLOW;
    }
    else if (g_cfg.save_mode == C3M1_SAVE_JPG)
    {
        mode_str = "JPG";
        mode_col = OSD_COL_GREEN;
    }
    else
    {
        mode_str = "DNG";
        mode_col = OSD_COL_CYAN;
    }

    uint16_t mode_x = (uint16_t)(cnt_x + cnt_w + 6U);
    osd_put_str_4bit(&s_top_hud_buf[0][0], TOP_HUD_W / 2U, TOP_HUD_W,
                     mode_x, (uint16_t)(TOP_HUD_W - mode_x), mode_str, mode_col);

    if (C3M1_COLOR_IS_BUILTIN_LUT(g_cfg.color_mode))
    {
        const char *c_str = (g_cfg.color_mode == C3M1_COLOR_CANDY2) ? "CND2"
                          : ((g_cfg.color_mode == C3M1_COLOR_CLEAR) ? "CLR" : "CND");
        uint16_t    cx    = (uint16_t)(mode_x + (uint16_t)strlen(mode_str) * 6U + 4U);
        uint16_t    cw    = (uint16_t)(strlen(c_str) * 6U);
        if ((uint16_t)(cx + cw) <= TOP_HUD_W)
        {
            osd_put_str_4bit(&s_top_hud_buf[0][0], TOP_HUD_W / 2U, TOP_HUD_W, cx, cw, c_str, OSD_COL_CYAN);
        }
    }
    else if (C3M1_COLOR_IS_BW(g_cfg.color_mode))
    {
        const char *bw_str = (g_cfg.color_mode == C3M1_COLOR_BW_RED) ? "BWR"
                           : ((g_cfg.color_mode == C3M1_COLOR_BW_HI) ? "BW+" : "BW");
        uint8_t     bw_col = (g_cfg.color_mode == C3M1_COLOR_BW_RED) ? OSD_COL_RED
                           : ((g_cfg.color_mode == C3M1_COLOR_BW_HI) ? OSD_COL_YELLOW : OSD_COL_WHITE);
        uint16_t    bw_x   = (uint16_t)(mode_x + (uint16_t)strlen(mode_str) * 6U + 4U);
        uint16_t    bw_w   = (uint16_t)(strlen(bw_str) * 6U);
        if ((uint16_t)(bw_x + bw_w) <= TOP_HUD_W)
        {
            osd_put_str_4bit(&s_top_hud_buf[0][0], TOP_HUD_W / 2U, TOP_HUD_W, bw_x, bw_w, bw_str, bw_col);
        }
    }
    else if (c3m1_lut_is_active())
    {
        uint16_t lx = (uint16_t)(mode_x + (uint16_t)strlen(mode_str) * 6U + 4U);
        if ((uint16_t)(lx + 18U) <= TOP_HUD_W)
        {
            uint8_t lut_col = (g_cfg.lut_vf_mode == C3M1_LUT_VF_ON) ? OSD_COL_CYAN : OSD_COL_WHITE;
            osd_put_str_4bit(&s_top_hud_buf[0][0], TOP_HUD_W / 2U, TOP_HUD_W, lx, 18U, "LUT", lut_col);
        }
    }
}

static void osd_rebuild_bar_buf(const char *status_override, uint16_t status_color)
{
    char line[48];
    const char *st_text;
    uint8_t st_col;
    uint8_t bat_col = OSD_COL_GREEN;
    if (g_bat_mv >= BAT_PRESENT_MIN_MV && g_bat_mv < BAT_LOW_WARN_MV)
    {
        bat_col = OSD_COL_RED;
    }
    else if (g_bat_mv >= BAT_PRESENT_MIN_MV && g_bat_mv < BAT_MID_WARN_MV)
    {
        bat_col = OSD_COL_YELLOW;
    }

    memset(s_osd_bar_buf, 0, sizeof(s_osd_bar_buf));

    char shutter_str[10];
    char iso_str[8];
    ov7725_format_shutter_value(g_dial_pos, g_auto_aec, shutter_str, sizeof(shutter_str));
    ov7725_format_iso_value(g_iso_idx, g_auto_gain_q4, iso_str, sizeof(iso_str));

    snprintf(line, sizeof(line), "%s%-7s",
             ov7725_is_auto_shutter(g_dial_pos) ? "SA:" : "S:",
             shutter_str);
    uint8_t s_col = (g_cfg.exp_mode != C3M1_EXP_P && g_cfg.shutter_dial == C3M1_DIAL_MODE_RELATIVE)
                  ? OSD_COL_CYAN : OSD_COL_WHITE;
    osd_bar_put_str(2U, 60U, line, s_col);

    snprintf(line, sizeof(line), "%s%-4s",
             (g_iso_idx == 0U) ? "IA:" : "I:",
             iso_str);
    osd_bar_put_str(68U, 42U, line, OSD_COL_WHITE);

    {
        int8_t  ev     = g_meter_ev_x10;
        uint8_t ev_abs = (ev < 0) ? (uint8_t)(-ev) : (uint8_t)ev;
        char    ev_sgn = (ev < 0) ? '-' : '+';
        uint8_t auto_active = (ov7725_is_auto_shutter(g_dial_pos) || g_iso_idx == 0U) ? 1U : 0U;
        uint8_t ev_col;
        if (auto_active && g_cfg.ev_comp != C3M1_EV_COMP_ZERO)
        {
            int32_t target_x10 = ((int32_t)g_cfg.ev_comp - (int32_t)C3M1_EV_COMP_ZERO) * 10 / 3;
            int32_t err_x10    = (int32_t)ev - target_x10;
            if (err_x10 < 0) err_x10 = -err_x10;
            ev_col = (err_x10 <= 4) ? OSD_COL_CYAN : ((err_x10 <= 13) ? OSD_COL_YELLOW : OSD_COL_RED);
        }
        else
        {
            ev_col = (ev_abs <= 3U) ? OSD_COL_WHITE : ((ev_abs <= 13U) ? OSD_COL_YELLOW : OSD_COL_RED);
        }
        snprintf(line, sizeof(line), "%c%u.%uEV", ev_sgn, (unsigned int)(ev_abs / 10U), (unsigned int)(ev_abs % 10U));
        osd_bar_put_str(116U, 36U, line, ev_col);
    }

    uint16_t wb_k = c3m1_wb_gains_to_kelvin(g_wb_r_q8, g_wb_b_q8);
    if (g_cfg.wb_mode == C3M1_WB_AUTO)
    {
        snprintf(line, sizeof(line), "A%uK", (unsigned int)wb_k);
        osd_bar_put_str(158U, 36U, line, OSD_COL_WHITE);
    }
    else
    {
        static const uint16_t k_preset[C3M1_WB_MODE_COUNT] = { 5500U, 3200U, 5500U, 6500U };
        uint16_t pk = (g_cfg.wb_mode < C3M1_WB_MODE_COUNT) ? k_preset[g_cfg.wb_mode] : 5500U;
        snprintf(line, sizeof(line), "%uK", (unsigned int)pk);
        osd_bar_put_str(158U, 36U, line, OSD_COL_YELLOW);
    }
    g_last_wb_kelvin = wb_k;

    if (g_zoom_4x)
    {
        osd_bar_put_str(200U, 12U, "4X", OSD_COL_YELLOW);
    }

    if (status_override != NULL)
    {
        st_text = status_override;
        st_col  = osd_rgb565_to_idx(status_color);
    }
    else if (!g_sd_ready)
    {
        st_text = "NOSD";
        st_col  = OSD_COL_RED;
    }
    else if (g_cfg.film_lever && !g_shutter_cocked)
    {
        st_text = "WIND";
        st_col  = OSD_COL_ORANGE;
    }
    else
    {
        st_text = "RDY ";
        st_col  = OSD_COL_GREEN;
    }
    osd_bar_put_str(260U, 24U, st_text, st_col);

    if (g_cfg.bat_disp == 1U)
    {
        snprintf(line, sizeof(line), " %3u%%", (unsigned int)adc_mv_to_percent(g_bat_mv));
    }
    else
    {
        snprintf(line, sizeof(line), "%u.%02uV",
                 (unsigned int)(g_bat_mv / 1000U),
                 (unsigned int)((g_bat_mv % 1000U) / 10U));
    }
    osd_bar_put_str(288U, 30U, line, bat_col);

    /* Unified centered WIND prompt box whenever film advance lever needs cocking (draw once, no flicker) */
    if (status_override == NULL && g_toast_until == 0 && g_cfg.film_lever && !g_shutter_cocked)
    {
        if (!g_wind_box_drawn)
        {
            osd_draw_center_box("WIND FILM LEVER", ORANGE);
            g_wind_box_drawn = 1U;
        }
    }
    else if (g_shutter_cocked)
    {
        g_wind_box_drawn = 0U;
    }

    osd_rebuild_top_hud_buf();
    g_osd_dirty = 0;
}

/* Direct solid-black bar paint (used at boot & during EXP/SAVE when live DMA is paused) */
static void osd_draw_bar(const char *status_override, uint16_t status_color)
{
    osd_rebuild_bar_buf(status_override, status_color);

    lcd_set_window(0U, OSD_BAR_Y, 320U, OSD_BAR_H);
    lcd_write_ram_prepare();
    for (uint16_t y = OSD_BAR_Y; y < (OSD_BAR_Y + OSD_BAR_H); y++)
    {
        if (y >= (OSD_BAR_Y + 4U) && y < (OSD_BAR_Y + 16U))
        {
            const uint8_t *row = s_osd_bar_buf[y - (OSD_BAR_Y + 4U)];
            for (uint16_t i = 0U; i < 160U; i++)
            {
                uint8_t b = row[i];
                lcd_wr_pixel(s_osd_pal[b & 0x0FU]);
                lcd_wr_pixel(s_osd_pal[b >> 4]);
            }
        }
        else
        {
            for (uint16_t x = 0U; x < 320U; x++) lcd_wr_pixel(BLACK);
        }
    }
}

static void osd_show_toast(const char *msg, uint16_t color, uint32_t duration_ms)
{
    g_wind_box_drawn = 0U;
    osd_draw_center_box(msg, color);
    uint32_t until = HAL_GetTick() + duration_ms;
    g_toast_until = (until == 0U) ? 1U : until;
}

/* ======================== Always-RAW LUT / AE / AWB ======================== */
/* Active 4-channel 12-bit GRBG BlackLevel {G0, R, B, G1}:
 *   - Calibrated (0:CAYE_CFG/BL<6HEX>.BIN loaded, TGT_* = 0x90): 4-anchor measured interpolation
 *   - Default    (no body calibration file, TGT_* = 0x80 default): universal neutral 12 MHz fallback
 */
static inline void c3m1_black_level_grbg12(uint8_t gain_x, uint16_t bl4[4])
{
    c3m1_darkcal_eval_bl(gain_x, bl4);
}

static inline uint8_t linear12_to_srgb8(uint32_t v12)
{
    if (v12 >= 4064UL)
    {
        return 255U;
    }
    /* Interpolate s_srgb_lut[256] using low 4 fractional bits -> smooth 12-bit shadow preview */
    uint32_t idx  = v12 >> 4;
    uint32_t frac = v12 & 15UL;
    uint32_t s0   = s_srgb_lut[idx];
    uint32_t s1   = s_srgb_lut[idx + 1U];
    return (uint8_t)(s0 + (((s1 - s0) * frac + 8UL) >> 4));
}

static void raw_preview_rebuild_luts(uint16_t wb_r_q8, uint16_t wb_b_q8, uint16_t boost_q8,
                                     uint8_t gain_x, uint16_t aec_fast, uint16_t gain_q4)
{
    /* Normalize whitepoint by min(wb_r, 1.0, wb_b) so clipped warm-WB/3200K highlights stay neutral white */
    uint32_t min_wb = 256UL;
    if ((uint32_t)wb_r_q8 < min_wb) min_wb = (uint32_t)wb_r_q8;
    if ((uint32_t)wb_b_q8 < min_wb) min_wb = (uint32_t)wb_b_q8;
    uint32_t scale_r, scale_g, scale_b;
    if (min_wb < 256UL && min_wb > 0UL)
    {
        scale_r = ((uint32_t)wb_r_q8 * (uint32_t)boost_q8 + (min_wb >> 1)) / min_wb;
        scale_g = (256UL             * (uint32_t)boost_q8 + (min_wb >> 1)) / min_wb;
        scale_b = ((uint32_t)wb_b_q8 * (uint32_t)boost_q8 + (min_wb >> 1)) / min_wb;
    }
    else
    {
        scale_r = ((uint32_t)wb_r_q8 * (uint32_t)boost_q8) >> 8;
        scale_g = (uint32_t)boost_q8;
        scale_b = ((uint32_t)wb_b_q8 * (uint32_t)boost_q8) >> 8;
    }
    uint16_t bl4[4];
    c3m1_black_level_grbg12(gain_x, bl4);
    const uint16_t bl_r12 = bl4[1];
    const uint16_t bl_g12 = bl4[3]; /* 1x viewfinder samples odd-row G1 */
    const uint16_t bl_b12 = bl4[2];

    /* Normalize whitepoint by 4064 / (4064 - BL_c) so saturated 4064 maps to 4064 even at elevated TGT_* */
    {
        uint32_t span_r = (bl_r12 < 3584U) ? (4064UL - (uint32_t)bl_r12) : 480UL;
        uint32_t span_g = (bl_g12 < 3584U) ? (4064UL - (uint32_t)bl_g12) : 480UL;
        uint32_t span_b = (bl_b12 < 3584U) ? (4064UL - (uint32_t)bl_b12) : 480UL;
        scale_r = (scale_r * 4064UL + (span_r >> 1)) / span_r;
        scale_g = (scale_g * 4064UL + (span_g >> 1)) / span_g;
        scale_b = (scale_b * 4064UL + (span_b >> 1)) / span_b;
    }

    uint32_t wp_max = 1UL, wp_un = 1UL;
    if (aec_fast < C3M1_OV7725_UNSTEP_MAX_AEC)
    {
        wp_max = (s_inv_gamma_12[255] > bl_g12) ? (uint32_t)(s_inv_gamma_12[255] - bl_g12) : 1UL;
        wp_un  = (uint32_t)c3m1_ov7725_unstep_12((uint16_t)wp_max, aec_fast, gain_q4, C3M1_OV7725_QMID_G);
        if (wp_un < 256UL)
        {
            wp_un = 256UL;
        }
    }

    for (uint16_t i = 0; i < 256U; i++)
    {
        uint16_t v12   = s_inv_gamma_12[i];
        uint32_t lin_r = (v12 > bl_r12) ? (uint32_t)(v12 - bl_r12) : 0UL;
        uint32_t lin_g = (v12 > bl_g12) ? (uint32_t)(v12 - bl_g12) : 0UL;
        uint32_t lin_b = (v12 > bl_b12) ? (uint32_t)(v12 - bl_b12) : 0UL;

        if (aec_fast < C3M1_OV7725_UNSTEP_MAX_AEC)
        {
            if (lin_r > 0UL)
            {
                lin_r = (uint32_t)c3m1_ov7725_unstep_12((uint16_t)lin_r, aec_fast, gain_q4, C3M1_OV7725_QMID_R);
                lin_r = (lin_r * wp_max + (wp_un >> 1)) / wp_un;
                if (lin_r > 4064UL) lin_r = 4064UL;
            }
            if (lin_g > 0UL)
            {
                lin_g = (uint32_t)c3m1_ov7725_unstep_12((uint16_t)lin_g, aec_fast, gain_q4, C3M1_OV7725_QMID_G);
                lin_g = (lin_g * wp_max + (wp_un >> 1)) / wp_un;
                if (lin_g > 4064UL) lin_g = 4064UL;
            }
            if (lin_b > 0UL)
            {
                lin_b = (uint32_t)c3m1_ov7725_unstep_12((uint16_t)lin_b, aec_fast, gain_q4, C3M1_OV7725_QMID_B);
                lin_b = (lin_b * wp_max + (wp_un >> 1)) / wp_un;
                if (lin_b > 4064UL) lin_b = 4064UL;
            }
        }

        s_lut_r6[i] = (uint8_t)(linear12_to_srgb8((lin_r * scale_r) >> 8) >> 2);
        s_lut_g6[i] = (uint8_t)(linear12_to_srgb8((lin_g * scale_g) >> 8) >> 2);
        s_lut_b6[i] = (uint8_t)(linear12_to_srgb8((lin_b * scale_b) >> 8) >> 2);
    }

    g_lut_last_r_q8     = wb_r_q8;
    g_lut_last_b_q8     = wb_b_q8;
    g_lut_last_boost_q8 = boost_q8;
    g_lut_last_gain_x   = gain_x;
    g_lut_last_aec      = aec_fast;
    g_lut_last_gain_q4  = gain_q4;
}

/*
 * Map an exposure-value product (ev = aec_lines * gain_q4 @7,653 lines/s) onto the
 * configurable 4-zone anti-flicker P-curve:
 *   Zone 1 (Bright): ISO 100, shutter 1/7653..z1_aec (1/100 @50Hz, 1/120 @60Hz)
 *   Zone 2 (Indoor): diagonal ramp z1_aec..z2_aec & ISO 100..z2_gain
 *   Zone 3 (Dim):    hold z2_aec (1/50 @50Hz, 1/60 @60Hz), ramp ISO -> max_gain_q4
 *   Zone 4 (Dark):   if MIN AUTO SHT allows > z2_aec, extend shutter -> max_aec @ max_gain_q4
 */
static void ae_apply_p_curve_ev(uint32_t new_ev, uint32_t ratio_q8)
{
    uint16_t max_gain_q4 = c3m1_cfg_max_auto_gain_q4(&g_cfg);
    uint16_t max_aec     = c3m1_cfg_min_auto_aec(&g_cfg);
    uint16_t z1_aec      = (g_cfg.flicker_mode == 1U) ? 64U : 77U;   /* 1/120 @60Hz, 1/100 @50Hz/OFF */
    uint16_t z2_aec      = (g_cfg.flicker_mode == 1U) ? 128U : 153U; /* 1/60  @60Hz, 1/50  @50Hz/OFF */
    if (z1_aec > max_aec) z1_aec = max_aec;
    if (z2_aec > max_aec) z2_aec = max_aec;
    uint16_t z2_gain_q4 = (max_gain_q4 < 64U) ? max_gain_q4 : 64U;

    const uint32_t ev_min = (uint32_t)OV7725_AUTO_MIN_AEC * 16UL;
    const uint32_t ev_z1  = (uint32_t)z1_aec * 16UL;
    const uint32_t ev_z2  = (uint32_t)z2_aec * (uint32_t)z2_gain_q4;
    const uint32_t ev_z3  = (uint32_t)z2_aec * (uint32_t)max_gain_q4;
    const uint32_t ev_max = (uint32_t)max_aec * (uint32_t)max_gain_q4;

    if (new_ev < ev_min) new_ev = ev_min;
    if (new_ev > ev_max) new_ev = ev_max;

    if (new_ev <= ev_z1)
    {
        g_auto_gain_q4 = 16U;
        uint16_t next_aec = (uint16_t)((new_ev + 8UL) / 16UL);
        if (next_aec == g_auto_aec)
        {
            if (ratio_q8 < 256UL && next_aec > OV7725_AUTO_MIN_AEC) next_aec--;
            else if (ratio_q8 > 256UL && next_aec < z1_aec) next_aec++;
        }
        g_auto_aec = next_aec;
    }
    else if (new_ev <= ev_z2 && ev_z2 > ev_z1)
    {
        uint32_t t_q8 = ((new_ev - ev_z1) * 256UL) / (ev_z2 - ev_z1);
        uint32_t aec_target = (uint32_t)z1_aec + (((uint32_t)(z2_aec - z1_aec) * t_q8) >> 8);
        g_auto_aec = (uint16_t)aec_target;
        g_auto_gain_q4 = (uint16_t)((new_ev + (aec_target >> 1)) / aec_target);
    }
    else if (new_ev <= ev_z3)
    {
        g_auto_aec = z2_aec;
        g_auto_gain_q4 = (uint16_t)((new_ev + (z2_aec >> 1)) / z2_aec);
    }
    else
    {
        g_auto_gain_q4 = max_gain_q4;
        g_auto_aec = (uint16_t)((new_ev + (max_gain_q4 >> 1)) / max_gain_q4);
    }
    if (g_auto_aec < OV7725_AUTO_MIN_AEC) g_auto_aec = OV7725_AUTO_MIN_AEC;
    if (g_auto_aec > max_aec)             g_auto_aec = max_aec;
    if (g_auto_gain_q4 < 16U)             g_auto_gain_q4 = 16U;
    if (g_auto_gain_q4 > max_gain_q4)     g_auto_gain_q4 = max_gain_q4;
}

/*
 * Seed AUTO shutter/ISO state from the current physical exposure when switching from a
 * manual shutter or fixed ISO into AUTO, preventing stale-AEC + pegged-ISO exposure spikes
 * (e.g., 1/8000s @ AUTO ISO 1600 -> AUTO shutter flashing white and rebounding to 1/7653s).
 */
static void ae_seed_on_mode_transition(uint8_t prev_dial, uint8_t prev_iso)
{
    uint16_t max_gain_q4 = c3m1_cfg_max_auto_gain_q4(&g_cfg);
    uint16_t max_aec     = c3m1_cfg_min_auto_aec(&g_cfg);
    uint8_t  entered_auto_s = (ov7725_is_auto_shutter(g_dial_pos) && !ov7725_is_auto_shutter(prev_dial)) ? 1U : 0U;
    uint8_t  entered_auto_i = (g_iso_idx == 0U && prev_iso != 0U) ? 1U : 0U;

    if (entered_auto_s)
    {
        uint32_t prev_aec  = ov7725_get_manual_aec_fast(prev_dial);
        uint16_t prev_gain = ov7725_get_iso_gain_q4(prev_iso, g_auto_gain_q4);
        if (g_iso_idx == 0U)
        {
            ae_apply_p_curve_ev(prev_aec * (uint32_t)prev_gain, 256UL);
        }
        else
        {
            if (prev_aec < OV7725_AUTO_MIN_AEC) prev_aec = OV7725_AUTO_MIN_AEC;
            if (prev_aec > max_aec)             prev_aec = max_aec;
            g_auto_aec = (uint16_t)prev_aec;
        }
    }
    else if (entered_auto_i)
    {
        uint16_t prev_gain = ov7725_get_iso_gain_q4(prev_iso, g_auto_gain_q4);
        if (ov7725_is_auto_shutter(g_dial_pos))
        {
            ae_apply_p_curve_ev((uint32_t)g_auto_aec * (uint32_t)prev_gain, 256UL);
        }
        else
        {
            if (prev_gain < 16U)         prev_gain = 16U;
            if (prev_gain > max_gain_q4) prev_gain = max_gain_q4;
            g_auto_gain_q4 = prev_gain;
        }
    }
}

static void raw_apply_preview_exposure(uint8_t mark_dirty)
{
    uint8_t auto_gain_reg = ov7725_gain_q4_to_reg(g_auto_gain_q4);
    uint16_t boost    = ov7725_apply_always_raw_preview(g_dial_pos, g_iso_idx, g_auto_aec, auto_gain_reg);
    uint8_t  gain_x   = ov7725_get_active_gain_x();
    uint16_t aec_fast = ov7725_get_active_aec_fast();
    uint16_t gain_q4  = ov7725_get_active_gain_q4();
    g_preview_boost_q8 = boost;
    uint8_t aec_dirty = 0U;
    if (aec_fast < C3M1_OV7725_UNSTEP_MAX_AEC || g_lut_last_aec < C3M1_OV7725_UNSTEP_MAX_AEC)
    {
        uint16_t da    = (aec_fast > g_lut_last_aec) ? (uint16_t)(aec_fast - g_lut_last_aec)
                                                     : (uint16_t)(g_lut_last_aec - aec_fast);
        uint16_t dg    = (gain_q4  > g_lut_last_gain_q4) ? (uint16_t)(gain_q4 - g_lut_last_gain_q4)
                                                         : (uint16_t)(g_lut_last_gain_q4 - gain_q4);
        uint16_t thr_a = (uint16_t)((aec_fast >> 4) + 1U);
        if ((aec_fast < C3M1_OV7725_UNSTEP_MAX_AEC) != (g_lut_last_aec < C3M1_OV7725_UNSTEP_MAX_AEC) ||
            da >= thr_a || dg >= 4U)
        {
            aec_dirty = 1U;
        }
    }
    if (boost != g_lut_last_boost_q8 || gain_x != g_lut_last_gain_x || aec_dirty ||
        g_wb_r_q8 != g_lut_last_r_q8 || g_wb_b_q8 != g_lut_last_b_q8)
    {
        raw_preview_rebuild_luts(g_wb_r_q8, g_wb_b_q8, boost, gain_x, aec_fast, gain_q4);
    }
    if (mark_dirty)
    {
        if (g_exposure_dirty_frames < 2U)
        {
            g_exposure_dirty_frames = 2U;
        }
        g_ae_settle_frames = 0U;
    }
    if (ov7725_is_auto_shutter(g_dial_pos))
    {
        char cur_s[10];
        ov7725_format_shutter_value(g_dial_pos, g_auto_aec, cur_s, sizeof(cur_s));
        if (strcmp(cur_s, g_last_auto_s_label) != 0)
        {
            snprintf(g_last_auto_s_label, sizeof(g_last_auto_s_label), "%s", cur_s);
            g_osd_dirty = 1;
        }
    }
    if (g_iso_idx == 0U)
    {
        char cur_i[8];
        ov7725_format_iso_value(g_iso_idx, g_auto_gain_q4, cur_i, sizeof(cur_i));
        if (strcmp(cur_i, g_last_auto_i_label) != 0)
        {
            snprintf(g_last_auto_i_label, sizeof(g_last_auto_i_label), "%s", cur_i);
            g_osd_dirty = 1;
        }
    }
}

static inline uint8_t awb_pixel_is_neutral(uint16_t rl, uint16_t gl, uint16_t bl)
{
    if (gl < 32U) return 0U;
    uint32_t rb_sum = (uint32_t)rl + (uint32_t)bl;
    return (((uint32_t)bl * 9UL) >= ((uint32_t)gl << 1) &&   /* B/G >= 2/9: reject sat yellow/orange/red, keep >=2500K */
            ((uint32_t)bl << 4) <= ((uint32_t)rl * 17UL) &&  /* B/R <= 17/16: reject blue sky/cyan */
            (rb_sum << 3) >= ((uint32_t)gl * 9UL) &&         /* (R+B)/G >= 9/8: reject green foliage/desks */
            (rb_sum << 3) <= ((uint32_t)gl * 15UL) &&        /* (R+B)/G <= 15/8: reject magenta/purple */
            ((uint32_t)rl << 1) <= ((uint32_t)gl * 3UL))     /* R/G <= 3/2: reject saturated red */
           ? 1U : 0U;
}

static void raw_preview_update_ae_awb(uint32_t wb_sum_r, uint32_t wb_sum_g, uint32_t wb_sum_b,
                                      uint32_t wb_cnt, uint8_t is_zoom_4x,
                                      uint32_t ae_sum_g, uint32_t ae_cnt,
                                      uint32_t hi_cnt, const uint16_t lin_bins[16],
                                      uint32_t lin_total)
{
    /* 1. Planckian neutral-corridor AWB with smooth full-frame Gray-World blend
     *    (rejects blue sky, green tables/foliage, and saturated yellow/orange/red at ISO <= 800;
     *    smoothly blends into unbiased full-frame sums across [6.25%, 12.5%] neutral coverage
     *    and falls back to full-frame in high-ISO/low-light so zero-mean read noise cancels). */
    if (g_cfg.wb_mode == C3M1_WB_AUTO && g_exposure_dirty_frames == 0U && g_ae_settle_frames == 0U && wb_cnt >= 128UL)
    {
        uint16_t bl4[4];
        c3m1_black_level_grbg12(g_lut_last_gain_x, bl4);
        uint32_t bl_r = bl4[1];
        uint32_t bl_g = is_zoom_4x ? (((uint32_t)bl4[0] + (uint32_t)bl4[3] + 1UL) >> 1) : (uint32_t)bl4[3];
        uint32_t bl_b = bl4[2];

        int32_t  f_r   = (int32_t)wb_sum_r - (int32_t)(wb_cnt * bl_r);
        int32_t  f_g   = (int32_t)wb_sum_g - (int32_t)(wb_cnt * bl_g);
        int32_t  f_b   = (int32_t)wb_sum_b - (int32_t)(wb_cnt * bl_b);
        uint32_t fr_q4 = (f_r > 0L) ? (((uint32_t)f_r << 4) / wb_cnt) : 0UL;
        uint32_t fg_q4 = (f_g > 0L) ? (((uint32_t)f_g << 4) / wb_cnt) : 0UL;
        uint32_t fb_q4 = (f_b > 0L) ? (((uint32_t)f_b << 4) / wb_cnt) : 0UL;

        uint32_t r_q4 = fr_q4, g_q4 = fg_q4, b_q4 = fb_q4;
        uint32_t min_n  = wb_cnt >> 4; /* 6.25% neutral coverage (75 in 1X, 150 in 4X) */
        uint32_t full_n = wb_cnt >> 3; /* 12.5% neutral coverage (150 in 1X, 300 in 4X) */
        if (g_lut_last_gain_x <= 8U && s_awb_n_cnt > min_n)
        {
            int32_t n_r = (int32_t)s_awb_n_sum_r - (int32_t)(s_awb_n_cnt * bl_r);
            int32_t n_g = (int32_t)s_awb_n_sum_g - (int32_t)(s_awb_n_cnt * bl_g);
            int32_t n_b = (int32_t)s_awb_n_sum_b - (int32_t)(s_awb_n_cnt * bl_b);
            if (n_r > 0L && n_g > 0L && n_b > 0L)
            {
                uint32_t nr_q4 = ((uint32_t)n_r << 4) / s_awb_n_cnt;
                uint32_t ng_q4 = ((uint32_t)n_g << 4) / s_awb_n_cnt;
                uint32_t nb_q4 = ((uint32_t)n_b << 4) / s_awb_n_cnt;
                if (s_awb_n_cnt >= full_n)
                {
                    r_q4 = nr_q4;
                    g_q4 = ng_q4;
                    b_q4 = nb_q4;
                }
                else
                {
                    uint32_t w  = ((s_awb_n_cnt - min_n) << 8) / (full_n - min_n);
                    uint32_t iw = 256UL - w;
                    r_q4 = (nr_q4 * w + fr_q4 * iw + 128UL) >> 8;
                    g_q4 = (ng_q4 * w + fg_q4 * iw + 128UL) >> 8;
                    b_q4 = (nb_q4 * w + fb_q4 * iw + 128UL) >> 8;
                }
            }
        }

        uint32_t avg_r = r_q4 >> 4;
        uint32_t avg_g = g_q4 >> 4;
        uint32_t avg_b = b_q4 >> 4;
        if (avg_r >= 48UL && avg_g >= 48UL && avg_b >= 32UL)
        {
            uint32_t tr, tb;
            uint16_t aec_fast = ov7725_get_active_aec_fast();
            uint8_t  used_unstep = 0U;
            if (aec_fast < C3M1_OV7725_UNSTEP_MAX_AEC)
            {
                uint16_t gain_q4 = ov7725_get_active_gain_q4();
                uint32_t cr = c3m1_ov7725_unstep_12((uint16_t)((avg_r > 4064UL) ? 4064UL : avg_r),
                                                    aec_fast, gain_q4, C3M1_OV7725_QMID_R);
                uint32_t cg = c3m1_ov7725_unstep_12((uint16_t)((avg_g > 4064UL) ? 4064UL : avg_g),
                                                    aec_fast, gain_q4, C3M1_OV7725_QMID_G);
                uint32_t cb = c3m1_ov7725_unstep_12((uint16_t)((avg_b > 4064UL) ? 4064UL : avg_b),
                                                    aec_fast, gain_q4, C3M1_OV7725_QMID_B);
                if ((cr != avg_r || cg != avg_g || cb != avg_b) &&
                    cr >= 24UL && cg >= 24UL && cb >= 16UL)
                {
                    tr = (cg * 256UL + (cr >> 1)) / cr;
                    tb = (cg * 256UL + (cb >> 1)) / cb;
                    used_unstep = 1U;
                }
            }
            if (!used_unstep)
            {
                /* g_q4 <= 65520 -> g_q4 * 256 <= 1.68e7 << UINT32_MAX with pure 32-bit UDIV */
                tr = (g_q4 * 256UL + (r_q4 >> 1)) / r_q4;
                tb = (g_q4 * 256UL + (b_q4 >> 1)) / b_q4;
            }
            /* Match downstream white-point normalization (v - BL_c) / (4064 - BL_c) across VF/DNG/JPEG/PB */
            uint32_t span_r = (4064UL > bl_r + 480UL) ? (4064UL - bl_r) : 480UL;
            uint32_t span_g = (4064UL > bl_g + 480UL) ? (4064UL - bl_g) : 480UL;
            uint32_t span_b = (4064UL > bl_b + 480UL) ? (4064UL - bl_b) : 480UL;
            tr = (tr * span_r + (span_g >> 1)) / span_g;
            tb = (tb * span_b + (span_g >> 1)) / span_g;
            if (tr < 150UL)  tr = 150UL;
            if (tr > 560UL)  tr = 560UL;
            if (tb < 180UL)  tb = 180UL;
            if (tb > 1152UL) tb = 1152UL; /* Up to 4.5x blue gain for warm ~2500-2800K indoor lighting */

            /* Bright outdoor daylight ceiling guard (AEC <= 8 @7,653 lines/s ~1/957s, ISO 100-125):
             * softly compress sky-dominated high-CCT (> 6500K, ratio > 198) while preserving G-M balance */
            if (aec_fast <= 8U && g_lut_last_gain_x <= 1U)
            {
                uint32_t ratio = (tr * 256UL + (tb >> 1)) / tb;
                if (ratio > 198UL)
                {
                    uint32_t target_r = 198UL + ((ratio - 198UL) >> 2);
                    uint32_t num      = ratio + target_r;
                    uint32_t den      = ratio << 1;
                    tr = (tr * num + (den >> 1)) / den;
                    tb = (tb * den + (num >> 1)) / num;
                    if (tr < 150UL)  tr = 150UL;
                    if (tb > 1152UL) tb = 1152UL;
                }
            }

            /* Adaptive IIR: 50% fast slew on large scene/AE jumps, 25% smooth lock when settled */
            int32_t er = (int32_t)tr - (int32_t)g_wb_r_q8;
            int32_t eb = (int32_t)tb - (int32_t)g_wb_b_q8;
            if (er < 0) er = -er;
            if (eb < 0) eb = -eb;
            if (er >= 24L || eb >= 32L)
            {
                g_wb_r_q8 = (uint16_t)(((uint32_t)g_wb_r_q8 + tr + 1UL) >> 1);
                g_wb_b_q8 = (uint16_t)(((uint32_t)g_wb_b_q8 + tb + 1UL) >> 1);
            }
            else
            {
                g_wb_r_q8 = (uint16_t)((3UL * g_wb_r_q8 + tr + 2UL) >> 2);
                g_wb_b_q8 = (uint16_t)((3UL * g_wb_b_q8 + tb + 2UL) >> 2);
            }

            int32_t dr = (int32_t)g_wb_r_q8 - (int32_t)g_lut_last_r_q8;
            int32_t db = (int32_t)g_wb_b_q8 - (int32_t)g_lut_last_b_q8;
            if (dr < 0) dr = -dr;
            if (db < 0) db = -db;
            if (dr >= 4 || db >= 4 || g_preview_boost_q8 != g_lut_last_boost_q8)
            {
                raw_preview_rebuild_luts(g_wb_r_q8, g_wb_b_q8, g_preview_boost_q8,
                                         g_lut_last_gain_x, g_lut_last_aec, g_lut_last_gain_q4);
            }

            uint16_t cur_k = c3m1_wb_gains_to_kelvin(g_wb_r_q8, g_wb_b_q8);
            if (cur_k != g_last_wb_kelvin)
            {
                g_last_wb_kelvin = cur_k;
                g_osd_dirty = 1;
            }
        }
    }

    /* 2. Live exposure meter (runs in BOTH Manual and Auto modes once exposure settles) */
    if (ae_cnt > 0UL && g_exposure_dirty_frames == 0U)
    {
        uint32_t raw_eff_q4 = ((ae_sum_g * (uint32_t)g_preview_boost_q8) >> 4) / ae_cnt;
        if (raw_eff_q4 > 4080UL) raw_eff_q4 = 4080UL;
        g_meter_eff_q4 = (uint16_t)((3UL * g_meter_eff_q4 + raw_eff_q4 + 2UL) >> 2);
        int8_t new_ev = meter_eff_q4_to_ev_x10(g_meter_eff_q4);
        if (new_ev != g_meter_ev_x10)
        {
            g_meter_ev_x10 = new_ev;
            g_osd_dirty = 1;
        }
    }

    /* 3. Software closed-loop AE (waits for dirty dial/ISO frames and 1 settle frame after SCCB) */
    uint8_t auto_s = ov7725_is_auto_shutter(g_dial_pos);
    uint8_t auto_i = (g_iso_idx == 0U) ? 1U : 0U;
    if ((!auto_s && !auto_i) || ae_cnt == 0UL)
    {
        return;
    }

    if (g_exposure_dirty_frames > 0U)
    {
        return;
    }

    if (g_ae_settle_frames > 0U)
    {
        g_ae_settle_frames--;
        return;
    }

    /* Account for digital LUT boost on extreme slow shutters when ISO is AUTO (Q4 precision) */
    uint32_t eff_q4    = ((ae_sum_g * (uint32_t)g_preview_boost_q8) >> 4) / ae_cnt;
    uint32_t target_q4 = (uint32_t)c3m1_cfg_ae_target_q4(&g_cfg);
    uint32_t hi_pct    = (hi_cnt * 100UL) / ((lin_total > 0UL) ? lin_total : ae_cnt);

    uint32_t ratio_q8 = 256UL;
    if (g_cfg.meter_mode == C3M1_METER_ETTR && lin_total >= 64UL)
    {
        /*
         * ETTR (Expose To The Right): place 98th-percentile highlight at ~85% linear (3456 Q4)
         * scaled by EXP COMP; use fast hi_pct pull-down when clipped so bright jumps converge fast.
         */
        uint32_t top2_thresh = (lin_total + 25UL) / 50UL;
        uint32_t acc = 0UL;
        uint32_t p98_lin = 12UL;
        for (int32_t b = 15; b >= 0; b--)
        {
            acc += lin_bins[b];
            if (acc >= top2_thresh)
            {
                p98_lin = (uint32_t)b * 16UL + 8UL;
                break;
            }
        }
        uint32_t p98_q4 = (p98_lin * (uint32_t)g_preview_boost_q8) >> 4;
        uint32_t ettr_target_q4 = (3456UL * target_q4) / 736UL;
        if (ettr_target_q4 < 384UL)  ettr_target_q4 = 384UL;
        if (ettr_target_q4 > 3920UL) ettr_target_q4 = 3920UL;

        uint32_t dead_lo = (ettr_target_q4 * 14UL) >> 4;
        uint32_t dead_hi = (ettr_target_q4 * 18UL) >> 4;
        if (hi_pct >= 35UL)
        {
            ratio_q8 = 90UL;  /* Heavy clipping -> fast -1.5 EV pull-down */
        }
        else if (hi_pct >= 12UL)
        {
            ratio_q8 = 128UL; /* Moderate clipping -> fast -1.0 EV pull-down */
        }
        else if (hi_pct >= 4UL && p98_q4 > dead_hi)
        {
            ratio_q8 = 180UL; /* Light clipping -> crisp -0.5 EV pull-down */
        }
        else if (p98_q4 >= dead_lo && p98_q4 <= dead_hi)
        {
            return;
        }
        else
        {
            uint32_t denom = (p98_q4 < 48UL) ? 48UL : p98_q4;
            uint32_t raw_ratio = (ettr_target_q4 * 256UL) / denom;
            if (p98_q4 < (ettr_target_q4 >> 1) || p98_q4 > ((ettr_target_q4 * 28UL) >> 4))
            {
                ratio_q8 = (256UL + 6UL * raw_ratio) / 7UL;
                if (ratio_q8 < 64UL)   ratio_q8 = 64UL;
                if (ratio_q8 > 1024UL) ratio_q8 = 1024UL;
            }
            else
            {
                ratio_q8 = (256UL + 2UL * raw_ratio) / 3UL;
                if (ratio_q8 < 144UL) ratio_q8 = 144UL;
                if (ratio_q8 > 448UL) ratio_q8 = 448UL;
            }
        }
    }
    else
    {
        /*
         * Fast dual-speed mirrorless AE (STD multi-zone or CENTER 3x weighted):
         *   - Large error (< 0.5x or > 1.75x target): 85% slew [0.25x..4.0x] (+-2.0 EV/step)
         *   - Moderate error: 67% damping [0.56x..1.75x] (+-0.8 EV/step)
         *   - Deadband +-12.5% [14/16..18/16] (~+-0.18 EV < 1/3 EV step)
         */
        uint32_t fast_lo  = (target_q4 * 8UL) >> 4;
        uint32_t fast_hi  = (target_q4 * 28UL) >> 4;
        uint32_t dead_lo  = (target_q4 * 14UL) >> 4;
        uint32_t dead_hi  = (target_q4 * 18UL) >> 4;
        if (eff_q4 < fast_lo || eff_q4 > fast_hi)
        {
            uint32_t denom = (eff_q4 < 24UL) ? 24UL : eff_q4;
            uint32_t raw_ratio = (target_q4 * 256UL) / denom;
            ratio_q8 = (256UL + 6UL * raw_ratio) / 7UL;
            if (ratio_q8 < 64UL)   ratio_q8 = 64UL;   /* 0.25x min (-2.0 EV/step) */
            if (ratio_q8 > 1024UL) ratio_q8 = 1024UL; /* 4.00x max (+2.0 EV/step) */
        }
        else if (g_cfg.meter_mode == C3M1_METER_STD && g_cfg.ev_comp <= C3M1_EV_COMP_ZERO && hi_pct >= 12UL && eff_q4 > ((target_q4 * 10UL) >> 4))
        {
            ratio_q8 = (hi_pct >= 30UL) ? 144UL : 192UL;
        }
        else if (g_cfg.meter_mode == C3M1_METER_STD && g_cfg.ev_comp <= C3M1_EV_COMP_ZERO && hi_pct >= 8UL && eff_q4 >= ((target_q4 * 8UL) >> 4))
        {
            return;
        }
        else if (eff_q4 >= dead_lo && eff_q4 <= dead_hi)
        {
            return;
        }
        else
        {
            uint32_t denom = (eff_q4 < 16UL) ? 16UL : eff_q4;
            uint32_t raw_ratio = (target_q4 * 256UL) / denom;
            ratio_q8 = (256UL + 2UL * raw_ratio) / 3UL;
            if (ratio_q8 < 144UL) ratio_q8 = 144UL; /* 0.56x min (-0.8 EV/step) */
            if (ratio_q8 > 448UL) ratio_q8 = 448UL; /* 1.75x max (+0.8 EV/step) */
        }
    }

    uint16_t old_aec = g_auto_aec;
    uint8_t  old_gain_reg = ov7725_gain_q4_to_reg(g_auto_gain_q4);
    uint16_t max_gain_q4 = c3m1_cfg_max_auto_gain_q4(&g_cfg);
    uint16_t max_aec     = c3m1_cfg_min_auto_aec(&g_cfg);

    if (auto_s && auto_i)
    {
        uint32_t ev     = (uint32_t)g_auto_aec * (uint32_t)g_auto_gain_q4;
        uint32_t new_ev = (ev * ratio_q8 + 128UL) >> 8;
        ae_apply_p_curve_ev(new_ev, ratio_q8);
    }
    else if (auto_s)
    {
        uint32_t new_aec = ((uint32_t)g_auto_aec * ratio_q8 + 128UL) >> 8;
        if (new_aec == g_auto_aec)
        {
            if (ratio_q8 > 256UL) new_aec++;
            else if (ratio_q8 < 256UL && new_aec > OV7725_AUTO_MIN_AEC) new_aec--;
        }
        if (new_aec < OV7725_AUTO_MIN_AEC) new_aec = OV7725_AUTO_MIN_AEC;
        if (new_aec > max_aec)             new_aec = max_aec;
        g_auto_aec = (uint16_t)new_aec;
    }
    else
    {
        uint32_t new_gain = ((uint32_t)g_auto_gain_q4 * ratio_q8 + 128UL) >> 8;
        if (new_gain == g_auto_gain_q4)
        {
            if (ratio_q8 > 256UL) new_gain++;
            else if (ratio_q8 < 256UL && new_gain > 16UL) new_gain--;
        }
        if (new_gain < 16UL)        new_gain = 16UL;
        if (new_gain > max_gain_q4) new_gain = max_gain_q4;
        g_auto_gain_q4 = (uint16_t)new_gain;
    }

    if (g_auto_aec != old_aec || ov7725_gain_q4_to_reg(g_auto_gain_q4) != old_gain_reg)
    {
        /* Defer SCCB write to VBLANK right after next VSYNC; skip 1 frame for sensor settle */
        g_pending_ae_apply = 1U;
        g_ae_settle_frames = 1U;
    }
}

/* ======================== DMA1 FSMC Pipelining & Viewfinder Refresh ======================== */
static void lcd_dma_init(void)
{
    __HAL_RCC_DMA1_CLK_ENABLE();
    DMA1_Channel1->CCR  = 0U;
    DMA1_Channel1->CPAR = (uint32_t)&LCD->LCD_RAM;
}

static inline void lcd_dma_wait(void)
{
    if (DMA1_Channel1->CCR & DMA_CCR_EN)
    {
        while ((DMA1->ISR & DMA_ISR_TCIF1) == 0U)
        {
        }
        DMA1_Channel1->CCR = 0U;
    }
}

static inline void lcd_dma_send(const uint8_t *src, uint16_t len)
{
    lcd_dma_wait();
    DMA1->IFCR           = DMA_IFCR_CGIF1;
    DMA1_Channel1->CMAR  = (uint32_t)src;
    DMA1_Channel1->CNDTR = len;
    /* MEM2MEM=1, DIR=1 (CMAR->CPAR), MINC=1, PINC=0, 8-bit, HIGH priority */
    DMA1_Channel1->CCR   = DMA_CCR_MEM2MEM | DMA_CCR_DIR | DMA_CCR_MINC | DMA_CCR_PL_1 | DMA_CCR_EN;
}

static void fifo_prepare_read(void)
{
    /*
     * Strict write-then-read: always clear WEN=0 and read only after g_vsync_state==2.
     * Hardware testing on C3M1 confirmed that AL422B simultaneous Read-While-Write
     * (WCK=18 MHz + RCLK + FSMC DMA) causes occasional DRAM write/pointer glitches
     * (single-frame blue color-shift patches / lower-screen shifts).
     */
    OV7725_WEN(0);
    OV7725_OE(0);
    __NOP();

    OV7725_RRST(0);
    OV7725_RCLK(0);
    OV7725_RCLK(1);
    OV7725_RCLK(0);
    OV7725_RRST(1);
    OV7725_RCLK(1);
}

/*
 * AL422B RCLK spec: t_RL >= 7ns, t_RH >= 7ns, t_RC >= 20ns (50 MHz max).
 * At 72 MHz HCLK, consecutive APB2 STR to BRR/BSRR takes >= 2 HCLK (27.8ns) each
 * (~18 MHz, 4x timing margin, verified clean on C3M1 hardware in Experiment 4).
 */
#define FIFO_SKIP_1(port, pin) do { \
    (port)->BRR  = (pin);           \
    (port)->BSRR = (pin);           \
} while (0)

static inline __attribute__((always_inline)) void fifo_skip_4(void)
{
    GPIO_TypeDef *const port = OV7725_RCLK_GPIO_Port;
    const uint32_t      pin  = OV7725_RCLK_Pin;
    FIFO_SKIP_1(port, pin);
    FIFO_SKIP_1(port, pin);
    FIFO_SKIP_1(port, pin);
    FIFO_SKIP_1(port, pin);
}

static void __attribute__((optimize("O2"))) fifo_skip_bytes(uint32_t n)
{
    GPIO_TypeDef *const port = OV7725_RCLK_GPIO_Port;
    const uint32_t      pin  = OV7725_RCLK_Pin;
    uint32_t blocks = n >> 4;
    while (blocks--)
    {
        FIFO_SKIP_1(port, pin); FIFO_SKIP_1(port, pin);
        FIFO_SKIP_1(port, pin); FIFO_SKIP_1(port, pin);
        FIFO_SKIP_1(port, pin); FIFO_SKIP_1(port, pin);
        FIFO_SKIP_1(port, pin); FIFO_SKIP_1(port, pin);
        FIFO_SKIP_1(port, pin); FIFO_SKIP_1(port, pin);
        FIFO_SKIP_1(port, pin); FIFO_SKIP_1(port, pin);
        FIFO_SKIP_1(port, pin); FIFO_SKIP_1(port, pin);
        FIFO_SKIP_1(port, pin); FIFO_SKIP_1(port, pin);
    }
    uint32_t rem = n & 15UL;
    while (rem--)
    {
        FIFO_SKIP_1(port, pin);
    }
}

static void __attribute__((optimize("O3"))) fifo_read_bytes(uint8_t *dst, uint16_t count)
{
    GPIO_TypeDef *const rclk_port = OV7725_RCLK_GPIO_Port;
    const uint32_t      rclk_pin  = OV7725_RCLK_Pin;
    GPIO_TypeDef *const data_port = GPIOG;

    if ((((uintptr_t)dst) & 3U) == 0U)
    {
        uint32_t *dst32 = (uint32_t *)dst;
        uint32_t  words = (uint32_t)count >> 2;
        while (words--)
        {
            rclk_port->BRR  = rclk_pin;
            uint32_t b0     = (data_port->IDR >> 1) & 0xFFUL;
            rclk_port->BSRR = rclk_pin;

            rclk_port->BRR  = rclk_pin;
            uint32_t b1     = (data_port->IDR >> 1) & 0xFFUL;
            rclk_port->BSRR = rclk_pin;

            rclk_port->BRR  = rclk_pin;
            uint32_t b2     = (data_port->IDR >> 1) & 0xFFUL;
            rclk_port->BSRR = rclk_pin;

            rclk_port->BRR  = rclk_pin;
            uint32_t b3     = (data_port->IDR >> 1) & 0xFFUL;
            rclk_port->BSRR = rclk_pin;

            *dst32++ = b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
        }
        dst    = (uint8_t *)dst32;
        count &= 3U;
    }

    while (count--)
    {
        rclk_port->BRR  = rclk_pin;
        uint8_t px      = (uint8_t)(data_port->IDR >> 1);
        rclk_port->BSRR = rclk_pin;
        *dst++ = px;
    }
}

/* Read only the 320 R bytes from a 640-byte even GRBG row (4x unrolled, 32-bit packed store) */
static void __attribute__((optimize("O3"))) fifo_read_r_320(uint8_t *dst)
{
    GPIO_TypeDef *const rclk_port = OV7725_RCLK_GPIO_Port;
    const uint32_t      rclk_pin  = OV7725_RCLK_Pin;
    GPIO_TypeDef *const data_port = GPIOG;
    uint32_t           *dst32     = (uint32_t *)dst;

#if defined(__thumb2__)
    _Static_assert(offsetof(GPIO_TypeDef, IDR)  == 8U,  "GPIO_TypeDef.IDR offset mismatch");
    _Static_assert(offsetof(GPIO_TypeDef, BSRR) == 16U, "GPIO_TypeDef.BSRR offset mismatch");
    _Static_assert(offsetof(GPIO_TypeDef, BRR)  == 20U, "GPIO_TypeDef.BRR offset mismatch");
    uint32_t *const end = dst32 + 80U; /* 80 x 4 = 320 R bytes */
    uint32_t t0, t1, acc;

    /* Interleave ubfx/orr packing into APB2 RCLK write-buffer slots (compiler-invariant GCC 13/15) */
    __asm__ volatile (
        "1:\n\t"
        "str   %[pin], [%[rclk], #20]\n\t"
        "str   %[pin], [%[rclk], #16]\n\t"
        "str   %[pin], [%[rclk], #20]\n\t"
        "ldr   %[t0],  [%[data], #8]\n\t"
        "str   %[pin], [%[rclk], #16]\n\t"
        "ubfx  %[acc], %[t0], #1, #8\n\t"

        "str   %[pin], [%[rclk], #20]\n\t"
        "str   %[pin], [%[rclk], #16]\n\t"
        "str   %[pin], [%[rclk], #20]\n\t"
        "ldr   %[t0],  [%[data], #8]\n\t"
        "str   %[pin], [%[rclk], #16]\n\t"
        "ubfx  %[t0],  %[t0], #1, #8\n\t"

        "str   %[pin], [%[rclk], #20]\n\t"
        "orr   %[acc], %[acc], %[t0], lsl #8\n\t"
        "str   %[pin], [%[rclk], #16]\n\t"
        "str   %[pin], [%[rclk], #20]\n\t"
        "ldr   %[t0],  [%[data], #8]\n\t"
        "str   %[pin], [%[rclk], #16]\n\t"
        "ubfx  %[t0],  %[t0], #1, #8\n\t"

        "str   %[pin], [%[rclk], #20]\n\t"
        "orr   %[acc], %[acc], %[t0], lsl #16\n\t"
        "str   %[pin], [%[rclk], #16]\n\t"
        "str   %[pin], [%[rclk], #20]\n\t"
        "ldr   %[t1],  [%[data], #8]\n\t"
        "str   %[pin], [%[rclk], #16]\n\t"
        "ubfx  %[t1],  %[t1], #1, #8\n\t"
        "orr   %[acc], %[acc], %[t1], lsl #24\n\t"

        "str   %[acc], [%[d]], #4\n\t"
        "cmp   %[d],   %[end]\n\t"
        "bne   1b\n\t"
        : [d] "+l"(dst32), [t0] "=&l"(t0), [t1] "=&l"(t1), [acc] "=&l"(acc)
        : [end] "r"(end), [rclk] "l"(rclk_port), [data] "l"(data_port), [pin] "l"(rclk_pin)
        : "cc", "memory"
    );
#else
    uint32_t            n         = 80U; /* 80 x 4 = 320 R bytes */

    do
    {
        rclk_port->BRR  = rclk_pin;
        rclk_port->BSRR = rclk_pin;
        rclk_port->BRR  = rclk_pin;
        uint32_t r0     = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;

        rclk_port->BRR  = rclk_pin;
        rclk_port->BSRR = rclk_pin;
        rclk_port->BRR  = rclk_pin;
        uint32_t r1     = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;

        rclk_port->BRR  = rclk_pin;
        rclk_port->BSRR = rclk_pin;
        rclk_port->BRR  = rclk_pin;
        uint32_t r2     = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;

        rclk_port->BRR  = rclk_pin;
        rclk_port->BSRR = rclk_pin;
        rclk_port->BRR  = rclk_pin;
        uint32_t r3     = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;

        *dst32++ = r0 | (r1 << 8) | (r2 << 16) | (r3 << 24);
    } while (--n != 0U);
#endif
}

/* Single-cycle Cortex-M3 fused arithmetic-right-shift + unsigned saturate: USAT Rd, #sat, Rn, ASR #shift */
#define C3M1_USAT_ASR(val, sat, shift) __extension__ ({ \
    uint32_t _res; \
    __asm__("usat %0, #" #sat ", %1, asr #" #shift : "=r"(_res) : "r"((int32_t)(val))); \
    _res; \
})

/* Strictly neutral RGB565 (R5 == G6/2 == B5, zero green cast) viewfinder B&W S-curve LUTs in Flash (.rodata) */
static const uint16_t s_vf_bw_rgb565_le[3][64] = {
    {
        0x0000U, 0x0000U, 0x0000U, 0x0841U, 0x0841U, 0x1082U, 0x1082U, 0x1082U,
        0x18C3U, 0x18C3U, 0x2104U, 0x2104U, 0x2945U, 0x2945U, 0x3186U, 0x3186U,
        0x39C7U, 0x39C7U, 0x4208U, 0x4A49U, 0x4A49U, 0x528AU, 0x528AU, 0x5ACBU,
        0x5ACBU, 0x630CU, 0x6B4DU, 0x6B4DU, 0x738EU, 0x738EU, 0x7BCFU, 0x8410U,
        0x8410U, 0x8C51U, 0x8C51U, 0x9492U, 0x9CD3U, 0x9CD3U, 0xA514U, 0xA514U,
        0xAD55U, 0xB596U, 0xB596U, 0xBDD7U, 0xBDD7U, 0xC618U, 0xC618U, 0xCE59U,
        0xCE59U, 0xD69AU, 0xD69AU, 0xDEDBU, 0xDEDBU, 0xE71CU, 0xE71CU, 0xEF5DU,
        0xEF5DU, 0xF79EU, 0xF79EU, 0xF79EU, 0xFFDFU, 0xFFDFU, 0xFFDFU, 0xFFDFU,
    },
    {
        0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0000U,
        0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0841U, 0x0841U, 0x0841U, 0x1082U,
        0x1082U, 0x1082U, 0x18C3U, 0x18C3U, 0x2104U, 0x2104U, 0x2945U, 0x3186U,
        0x39C7U, 0x39C7U, 0x4208U, 0x4A49U, 0x528AU, 0x5ACBU, 0x630CU, 0x6B4DU,
        0x738EU, 0x8410U, 0x8C51U, 0x9492U, 0x9CD3U, 0xA514U, 0xAD55U, 0xB596U,
        0xBDD7U, 0xC618U, 0xCE59U, 0xCE59U, 0xD69AU, 0xDEDBU, 0xDEDBU, 0xE71CU,
        0xE71CU, 0xEF5DU, 0xEF5DU, 0xF79EU, 0xF79EU, 0xFFDFU, 0xFFDFU, 0xFFDFU,
        0xFFDFU, 0xFFDFU, 0xFFDFU, 0xFFDFU, 0xFFDFU, 0xFFDFU, 0xFFDFU, 0xFFDFU,
    },
    {
        0x0000U, 0x0000U, 0x0000U, 0x0000U, 0x0841U, 0x0841U, 0x0841U, 0x1082U,
        0x1082U, 0x18C3U, 0x18C3U, 0x2104U, 0x2104U, 0x2945U, 0x2945U, 0x3186U,
        0x3186U, 0x39C7U, 0x39C7U, 0x4208U, 0x4A49U, 0x4A49U, 0x528AU, 0x528AU,
        0x5ACBU, 0x630CU, 0x630CU, 0x6B4DU, 0x738EU, 0x738EU, 0x7BCFU, 0x7BCFU,
        0x8410U, 0x8C51U, 0x9492U, 0x9492U, 0x9CD3U, 0xA514U, 0xA514U, 0xAD55U,
        0xAD55U, 0xB596U, 0xBDD7U, 0xBDD7U, 0xC618U, 0xC618U, 0xCE59U, 0xCE59U,
        0xD69AU, 0xDEDBU, 0xDEDBU, 0xDEDBU, 0xE71CU, 0xE71CU, 0xEF5DU, 0xEF5DU,
        0xF79EU, 0xF79EU, 0xF79EU, 0xFFDFU, 0xFFDFU, 0xFFDFU, 0xFFDFU, 0xFFDFU,
    },
};

/* 64-step radial sRGB vignette gain LUT (Q8: 256=1.00x .. 400=1.56x) + 20-span horizontal dx^2 */
static uint16_t s_vf_vig_lut[65];
static uint8_t  s_vf_vig_lut_val = 0xFFU;
static int8_t   s_vf_vig_lut_cx  = 127;
static int8_t   s_vf_vig_lut_cy  = 127;
static int32_t  s_vf_vig_cy      = 120L;
static uint32_t s_vf_vig_idx_mul = 105UL;
static uint16_t s_vf_vig_dx2[20] = {
    23104U, 18496U, 14400U, 10816U, 7744U, 5184U, 3136U, 1600U, 576U, 64U,
       64U,   576U,  1600U,  3136U, 5184U, 7744U, 10816U, 14400U, 18496U, 23104U
};

/* Active 16x32x16 LE RGB565 live-viewfinder 3D LUT pointer (NULL when OFF or B&W); backed by idle s_bayer_strip tail */
static const uint16_t *s_vf_lut3d = NULL;

static inline const uint16_t *vf_lut3d_get_active(void)
{
    if (((g_cfg.color_mode == C3M1_COLOR_COLOR && g_cfg.lut_vf_mode == C3M1_LUT_VF_ON) ||
         C3M1_COLOR_IS_BUILTIN_LUT(g_cfg.color_mode)) &&
        c3m1_lut_is_active())
    {
        return c3m1_lut_vf3d_prepare(g_cfg.lut_strength);
    }
    return NULL;
}

/*
 * Single-LDRH 16(R) x 32(G) x 16(B) LE RGB565 3D LUT lookup with 2x2 Bayer ordered dithering (d4 in 0..3).
 * Exact 0..63 -> 0..15 / 0..31 range mapping via (c6 - (c6 >> 4/5) + d) >> (2/1): zero overflow, zero USAT.
 */
static inline __attribute__((always_inline)) uint32_t vf_lut3d_pack_rgb565(
    const uint16_t *lut3d, uint32_t r6, uint32_t g6, uint32_t b6, uint32_t d4)
{
    uint32_t r4 = (r6 - (r6 >> 4) + d4) >> 2;
    uint32_t g5 = (g6 - (g6 >> 5) + (d4 >> 1)) >> 1;
    uint32_t b4 = (b6 - (b6 >> 4) + d4) >> 2;
    return (uint32_t)lut3d[(r4 << 9) | (g5 << 4) | b4];
}

static inline __attribute__((always_inline)) uint32_t vf_lut3d_vig_pack_rgb565_pre(
    const uint16_t *lut3d, uint32_t r6, uint32_t g6, uint32_t b6,
    uint32_t g4, uint32_t g5, uint32_t d_rb, uint32_t d_g)
{
    uint32_t r4  = C3M1_USAT_ASR((int32_t)(r6 * g4 + d_rb), 4, 10);
    uint32_t g5i = C3M1_USAT_ASR((int32_t)(g6 * g5 + d_g),  5,  9);
    uint32_t b4  = C3M1_USAT_ASR((int32_t)(b6 * g4 + d_rb), 4, 10);
    return (uint32_t)lut3d[(r4 << 9) | (g5i << 4) | b4];
}

static inline __attribute__((always_inline)) uint32_t vf_lut3d_vig_pack_rgb565(
    const uint16_t *lut3d, uint32_t r6, uint32_t g6, uint32_t b6, int32_t g_q8, uint32_t d4)
{
    uint32_t g4 = (uint32_t)((g_q8 * 61L + 32L) >> 6);
    uint32_t g5 = (uint32_t)((g_q8 * 63L + 32L) >> 6);
    return vf_lut3d_vig_pack_rgb565_pre(lut3d, r6, g6, b6, g4, g5, (d4 << 8) + 128UL, ((d4 >> 1) << 8) + 128UL);
}

/* bw_mix: 0=B&W (r+2g+b)/4, 1=B&W HC ink_bw (7r+9g)/16, 2=B&W RED (3r+g)/4 */
static inline __attribute__((always_inline)) uint32_t vf_bw_pack_rgb565(
    const uint16_t *bwlut, uint8_t bw_mix, uint32_t r6, uint32_t g6, uint32_t b6)
{
    uint32_t y6 = (bw_mix == 0U) ? ((r6 + (g6 << 1) + b6) >> 2)
                : ((bw_mix == 1U) ? ((((r6 << 3) - r6) + ((g6 << 3) + g6)) >> 4)
                                  : (((r6 << 1) + r6 + g6) >> 2));
    return (uint32_t)bwlut[y6];
}

static inline __attribute__((always_inline)) uint32_t vf_bw_vig_pack_rgb565(
    const uint16_t *bwlut, uint8_t bw_mix, uint32_t r6, uint32_t g6, uint32_t b6, int32_t g_q8)
{
    uint32_t y6 = (bw_mix == 0U) ? ((r6 + (g6 << 1) + b6) >> 2)
                : ((bw_mix == 1U) ? ((((r6 << 3) - r6) + ((g6 << 3) + g6)) >> 4)
                                  : (((r6 << 1) + r6 + g6) >> 2));
    uint32_t yv = C3M1_USAT_ASR((int32_t)(y6 * (uint32_t)g_q8 + 128UL), 6, 8);
    return (uint32_t)bwlut[yv];
}

/*
 * Fast Cortex-M3 1.75x sRGB chroma expansion (bit-exact algebraic form, zero mul/div/literal load):
 *   c_out = c + 3/4 * (c - y) = (7*c - 3*y) / 4, directly fused into 5/6/5-bit USAT+ASR.
 * Compensates OV7725 Bayer filter crosstalk (~35% spectral overlap) while keeping neutral grays invariant.
 */
static inline __attribute__((always_inline)) uint32_t vf_chroma_pack_rgb565(int32_t r6, int32_t g6, int32_t b6)
{
    int32_t  y  = (r6 + (g6 << 1) + b6) >> 2;
    int32_t  y3 = y + (y << 1);
    uint32_t ro = C3M1_USAT_ASR(((r6 << 3) - r6) - y3, 5, 3);
    uint32_t go = C3M1_USAT_ASR(((g6 << 3) - g6) - y3, 6, 2);
    uint32_t bo = C3M1_USAT_ASR(((b6 << 3) - b6) - y3, 5, 3);
    return (ro << 11) | (go << 5) | bo;
}

/*
 * Zero-overhead fused 1.75x chroma + radial vignette gain (Q8):
 *   ((7*c - 3*y) * g_q8) >> (11/10) with single-cycle USAT+ASR.
 * Bit-exact to (c*(7*g_q8) - y*(3*g_q8)) while using only 1 register (g_q8) -> eliminates inner-loop spills.
 */
static inline __attribute__((always_inline)) uint32_t vf_chroma_vig_pack_rgb565(
    int32_t r6, int32_t g6, int32_t b6, int32_t g_q8)
{
    int32_t  y  = (r6 + (g6 << 1) + b6) >> 2;
    int32_t  y3 = y + (y << 1);
    uint32_t ro = C3M1_USAT_ASR((((r6 << 3) - r6) - y3) * g_q8, 5, 11);
    uint32_t go = C3M1_USAT_ASR((((g6 << 3) - g6) - y3) * g_q8, 6, 10);
    uint32_t bo = C3M1_USAT_ASR((((b6 << 3) - b6) - y3) * g_q8, 5, 11);
    return (ro << 11) | (go << 5) | bo;
}

/* Pre-multiplied MLA form (bit-exact to vf_chroma_vig_pack_rgb565): g7 = 7*g_q8, ng3 = -3*g_q8 */
static inline __attribute__((always_inline)) uint32_t vf_chroma_vig_pack_rgb565_pre(
    int32_t r6, int32_t g6, int32_t b6, int32_t g7, int32_t ng3)
{
    int32_t  y  = (r6 + (g6 << 1) + b6) >> 2;
    int32_t  yg = y * ng3;
    uint32_t ro = C3M1_USAT_ASR(r6 * g7 + yg, 5, 11);
    uint32_t go = C3M1_USAT_ASR(g6 * g7 + yg, 6, 10);
    uint32_t bo = C3M1_USAT_ASR(b6 * g7 + yg, 5, 11);
    return (ro << 11) | (go << 5) | bo;
}

#if defined(__thumb2__)
/*
 * APB2-pipelined 16-pixel Thumb-2 color demosaic + fused 1.75x chroma + vignette into LE RGB565 ring.
 * Uses exactly 12 register operands (zero register pressure across GCC 12..15) + 4x unroll with r_end in memory.
 */
#define VF_DEMOSAIC_VIG_RING_PX_ASM \
    "str   %[pin], [%[rclk], #20]\n\t" \
    "ldrb  %[r],   [%[rp]], #1\n\t" \
    "ldr   %[b],   [%[data], #8]\n\t" \
    "str   %[pin], [%[rclk], #16]\n\t" \
    "ldrb  %[r],   [%[lut], %[r]]\n\t" \
    "ubfx  %[b],   %[b], #1, #8\n\t" \
    "str   %[pin], [%[rclk], #20]\n\t" \
    "orr   %[b],   %[b], #512\n\t" \
    "ldrb  %[b],   [%[lut], %[b]]\n\t" \
    "ldr   %[g],   [%[data], #8]\n\t" \
    "str   %[pin], [%[rclk], #16]\n\t" \
    "ubfx  %[g],   %[g], #1, #8\n\t" \
    "orr   %[g],   %[g], #256\n\t" \
    "ldrb  %[g],   [%[lut], %[g]]\n\t" \
    "add   %[y],   %[r], %[b]\n\t" \
    "add   %[y],   %[y], %[g], lsl #1\n\t" \
    "asr   %[y],   %[y], #2\n\t" \
    "mul   %[y],   %[ng3], %[y]\n\t" \
    "mla   %[r],   %[g7], %[r], %[y]\n\t" \
    "mla   %[g],   %[g7], %[g], %[y]\n\t" \
    "mla   %[b],   %[g7], %[b], %[y]\n\t" \
    "usat  %[r],   #5, %[r], asr #11\n\t" \
    "usat  %[g],   #6, %[g], asr #10\n\t" \
    "usat  %[b],   #5, %[b], asr #11\n\t" \
    "orr   %[b],   %[b], %[g], lsl #5\n\t" \
    "orr   %[b],   %[b], %[r], lsl #11\n\t" \
    "strh  %[b],   [%[dst]], #2\n\t"

static void __attribute__((optimize("O3"), noinline)) raw_demosaic_320_to_ring_vig_color(
    const uint8_t *r_row, uint8_t *dst, uint32_t dy2)
{
    GPIO_TypeDef *const  rclk_port = OV7725_RCLK_GPIO_Port;
    const uint32_t       rclk_pin  = OV7725_RCLK_Pin;
    GPIO_TypeDef *const  data_port = GPIOG;
    const uint8_t *const lut       = s_lut_rgb6[0];
    const uint8_t       *rp        = r_row;
    uint8_t             *dp        = dst;

    for (uint32_t bx = 0U; bx < 20U; bx++)
    {
        uint32_t idx  = (((uint32_t)s_vf_vig_dx2[bx] + dy2) * s_vf_vig_idx_mul) >> 16;
        if (idx > 63UL) idx = 63UL;
        int32_t  g_q8 = (int32_t)s_vf_vig_lut[idx];
        int32_t  g7   = g_q8 * 7L;
        int32_t  ng3  = -g_q8 * 3L;
        const uint8_t *const r_end = rp + 16U;
        uint32_t r, g, b, y;

        __asm__ volatile (
            "1:\n\t"
            VF_DEMOSAIC_VIG_RING_PX_ASM
            VF_DEMOSAIC_VIG_RING_PX_ASM
            VF_DEMOSAIC_VIG_RING_PX_ASM
            VF_DEMOSAIC_VIG_RING_PX_ASM
            "ldr   %[y], %[rend]\n\t"
            "cmp   %[rp], %[y]\n\t"
            "bne   1b\n\t"
            : [rp] "+r"(rp), [dst] "+r"(dp),
              [r] "=&l"(r), [g] "=&l"(g), [b] "=&l"(b), [y] "=&r"(y)
            : [rclk] "l"(rclk_port), [data] "l"(data_port), [pin] "l"(rclk_pin),
              [lut] "l"(lut), [g7] "r"(g7), [ng3] "r"(ng3), [rend] "m"(r_end)
            : "cc", "memory"
        );
    }
}
#endif

/* Demosaic 320 odd-row (B, G1) pairs + R-row into LE warp ring with fused 64-step vignette */
static void __attribute__((optimize("O3"), noinline)) raw_demosaic_320_to_ring_vig(
    const uint8_t *r_row, uint8_t *dst, uint16_t yp)
{
    int32_t       dy  = (int32_t)yp * 2L - s_vf_vig_cy;
    uint32_t      dy2 = (uint32_t)(dy * dy);
    const uint8_t cm  = g_cfg.color_mode;
    const uint8_t is_bw = C3M1_COLOR_IS_BW(cm) ? 1U : 0U;
    const uint16_t *const lut3d = (!is_bw) ? s_vf_lut3d : NULL;

#if defined(__thumb2__)
    if (__builtin_expect(!is_bw && lut3d == NULL, 1))
    {
        raw_demosaic_320_to_ring_vig_color(r_row, dst, dy2);
        return;
    }
#endif

    GPIO_TypeDef *const   rclk_port = OV7725_RCLK_GPIO_Port;
    const uint32_t        rclk_pin  = OV7725_RCLK_Pin;
    GPIO_TypeDef *const   data_port = GPIOG;
    const uint8_t *const  lut       = s_lut_rgb6[0];
    const uint16_t       *r16       = (const uint16_t *)r_row;
    uint32_t             *dst32     = (uint32_t *)dst;

    if (lut3d != NULL)
    {
        const uint8_t odd = (uint8_t)(yp & 1U);
        for (uint32_t bx = 0U; bx < 20U; bx++)
        {
            uint32_t idx  = (((uint32_t)s_vf_vig_dx2[bx] + dy2) * s_vf_vig_idx_mul) >> 16;
            if (idx > 63UL) idx = 63UL;
            int32_t  g_q8 = (int32_t)s_vf_vig_lut[idx];
            uint32_t g4   = (uint32_t)((g_q8 * 61L + 32L) >> 6);
            uint32_t g5   = (uint32_t)((g_q8 * 63L + 32L) >> 6);
            uint32_t k    = 8U;
            if (odd)
            {
                #pragma GCC unroll 1
                do
                {
                    uint32_t r01 = *r16++;
                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_b0 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t r0_6   = lut[r01 & 0xFFU];
                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_g0 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t g0_6   = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
                    uint32_t b0_6   = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
                    uint32_t px0    = vf_lut3d_vig_pack_rgb565_pre(lut3d, r0_6, g0_6, b0_6, g4, g5, 896UL, 384UL);
                    __asm__ volatile("" : "+r"(px0));

                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_b1 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t r1_6   = lut[r01 >> 8];
                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_g1 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t g1_6   = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
                    uint32_t b1_6   = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
                    uint32_t px1    = vf_lut3d_vig_pack_rgb565_pre(lut3d, r1_6, g1_6, b1_6, g4, g5, 384UL, 128UL);

                    *dst32++ = px0 | (px1 << 16);
                } while (--k != 0U);
            }
            else
            {
                #pragma GCC unroll 1
                do
                {
                    uint32_t r01 = *r16++;
                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_b0 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t r0_6   = lut[r01 & 0xFFU];
                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_g0 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t g0_6   = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
                    uint32_t b0_6   = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
                    uint32_t px0    = vf_lut3d_vig_pack_rgb565_pre(lut3d, r0_6, g0_6, b0_6, g4, g5, 128UL, 128UL);
                    __asm__ volatile("" : "+r"(px0));

                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_b1 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t r1_6   = lut[r01 >> 8];
                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_g1 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t g1_6   = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
                    uint32_t b1_6   = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
                    uint32_t px1    = vf_lut3d_vig_pack_rgb565_pre(lut3d, r1_6, g1_6, b1_6, g4, g5, 640UL, 384UL);

                    *dst32++ = px0 | (px1 << 16);
                } while (--k != 0U);
            }
        }
        return;
    }

    if (C3M1_COLOR_IS_BW(cm))
    {
        const uint16_t *const bwlut  = s_vf_bw_rgb565_le[cm - 1U];
        const uint8_t         is_red = (cm == C3M1_COLOR_BW_RED) ? 2U : ((cm == C3M1_COLOR_BW_HI) ? 1U : 0U);
        for (uint32_t bx = 0U; bx < 20U; bx++)
        {
            uint32_t idx  = (((uint32_t)s_vf_vig_dx2[bx] + dy2) * s_vf_vig_idx_mul) >> 16;
            if (idx > 63UL) idx = 63UL;
            int32_t  g_q8 = (int32_t)s_vf_vig_lut[idx];
            uint32_t k    = 8U;
            #pragma GCC unroll 1
            do
            {
                uint32_t r01 = *r16++;
                rclk_port->BRR  = rclk_pin;
                uint32_t idr_b0 = data_port->IDR;
                rclk_port->BSRR = rclk_pin;
                uint32_t r0_6   = lut[r01 & 0xFFU];
                rclk_port->BRR  = rclk_pin;
                uint32_t idr_g0 = data_port->IDR;
                rclk_port->BSRR = rclk_pin;
                uint32_t g0_6   = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
                uint32_t b0_6   = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
                uint32_t px0    = vf_bw_vig_pack_rgb565(bwlut, is_red, r0_6, g0_6, b0_6, g_q8);
                __asm__ volatile("" : "+r"(px0));

                rclk_port->BRR  = rclk_pin;
                uint32_t idr_b1 = data_port->IDR;
                rclk_port->BSRR = rclk_pin;
                uint32_t r1_6   = lut[r01 >> 8];
                rclk_port->BRR  = rclk_pin;
                uint32_t idr_g1 = data_port->IDR;
                rclk_port->BSRR = rclk_pin;
                uint32_t g1_6   = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
                uint32_t b1_6   = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
                uint32_t px1    = vf_bw_vig_pack_rgb565(bwlut, is_red, r1_6, g1_6, b1_6, g_q8);

                *dst32++ = px0 | (px1 << 16);
            } while (--k != 0U);
        }
        return;
    }

    for (uint32_t bx = 0U; bx < 20U; bx++)
    {
        uint32_t idx  = (((uint32_t)s_vf_vig_dx2[bx] + dy2) * s_vf_vig_idx_mul) >> 16;
        if (idx > 63UL) idx = 63UL;
        int32_t  g_q8 = (int32_t)s_vf_vig_lut[idx];
        int32_t  g7   = g_q8 * 7L;
        int32_t  ng3  = -g_q8 * 3L;
        uint32_t k    = 8U;
        #pragma GCC unroll 1
        do
        {
            uint32_t r01 = *r16++;
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_b0 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t r0_6   = lut[r01 & 0xFFU];
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_g0 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t g0_6   = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
            uint32_t b0_6   = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
            uint32_t px0    = vf_chroma_vig_pack_rgb565_pre((int32_t)r0_6, (int32_t)g0_6, (int32_t)b0_6, g7, ng3);
            __asm__ volatile("" : "+r"(px0));

            rclk_port->BRR  = rclk_pin;
            uint32_t idr_b1 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t r1_6   = lut[r01 >> 8];
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_g1 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t g1_6   = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
            uint32_t b1_6   = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
            uint32_t px1    = vf_chroma_vig_pack_rgb565_pre((int32_t)r1_6, (int32_t)g1_6, (int32_t)b1_6, g7, ng3);

            *dst32++ = px0 | (px1 << 16);
        } while (--k != 0U);
    }
}

/* Demosaic 320 odd-row (B, G1) pairs + R-row into BE RGB565 buffer + G6 row with fused 64-step vignette */
static void __attribute__((optimize("O3"), noinline)) raw_demosaic_320_to_buf_vig(
    const uint8_t *r_row, uint8_t *dst, uint8_t *g_dst, uint16_t yp)
{
    GPIO_TypeDef *const   rclk_port = OV7725_RCLK_GPIO_Port;
    const uint32_t        rclk_pin  = OV7725_RCLK_Pin;
    GPIO_TypeDef *const   data_port = GPIOG;
    const uint8_t *const  lut       = s_lut_rgb6[0];
    const uint16_t       *r16       = (const uint16_t *)r_row;
    uint32_t             *dst32     = (uint32_t *)dst;
    uint16_t             *g16       = (uint16_t *)g_dst;
    int32_t               dy        = (int32_t)yp * 2L - s_vf_vig_cy;
    uint32_t              dy2       = (uint32_t)(dy * dy);
    const uint8_t         cm        = g_cfg.color_mode;
    const uint16_t *const lut3d     = (!C3M1_COLOR_IS_BW(cm)) ? s_vf_lut3d : NULL;

    if (lut3d != NULL)
    {
        const uint8_t odd = (uint8_t)(yp & 1U);
        for (uint32_t bx = 0U; bx < 20U; bx++)
        {
            uint32_t idx  = (((uint32_t)s_vf_vig_dx2[bx] + dy2) * s_vf_vig_idx_mul) >> 16;
            if (idx > 63UL) idx = 63UL;
            int32_t  g_q8 = (int32_t)s_vf_vig_lut[idx];
            uint32_t g4   = (uint32_t)((g_q8 * 61L + 32L) >> 6);
            uint32_t g5   = (uint32_t)((g_q8 * 63L + 32L) >> 6);
            uint32_t k    = 8U;
            if (odd)
            {
                #pragma GCC unroll 1
                do
                {
                    uint32_t r01 = *r16++;
                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_b0 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t r0_6   = lut[r01 & 0xFFU];
                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_g0 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t g0_6   = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
                    uint32_t b0_6   = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
                    uint32_t px0    = vf_lut3d_vig_pack_rgb565_pre(lut3d, r0_6, g0_6, b0_6, g4, g5, 896UL, 384UL);
                    __asm__ volatile("" : "+r"(px0), "+r"(g0_6));

                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_b1 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t r1_6   = lut[r01 >> 8];
                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_g1 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t g1_6   = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
                    uint32_t b1_6   = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
                    uint32_t px1    = vf_lut3d_vig_pack_rgb565_pre(lut3d, r1_6, g1_6, b1_6, g4, g5, 384UL, 128UL);

                    *g16++   = (uint16_t)(g0_6 | (g1_6 << 8));
                    *dst32++ = __REV16(px0 | (px1 << 16));
                } while (--k != 0U);
            }
            else
            {
                #pragma GCC unroll 1
                do
                {
                    uint32_t r01 = *r16++;
                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_b0 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t r0_6   = lut[r01 & 0xFFU];
                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_g0 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t g0_6   = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
                    uint32_t b0_6   = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
                    uint32_t px0    = vf_lut3d_vig_pack_rgb565_pre(lut3d, r0_6, g0_6, b0_6, g4, g5, 128UL, 128UL);
                    __asm__ volatile("" : "+r"(px0), "+r"(g0_6));

                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_b1 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t r1_6   = lut[r01 >> 8];
                    rclk_port->BRR  = rclk_pin;
                    uint32_t idr_g1 = data_port->IDR;
                    rclk_port->BSRR = rclk_pin;
                    uint32_t g1_6   = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
                    uint32_t b1_6   = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
                    uint32_t px1    = vf_lut3d_vig_pack_rgb565_pre(lut3d, r1_6, g1_6, b1_6, g4, g5, 640UL, 384UL);

                    *g16++   = (uint16_t)(g0_6 | (g1_6 << 8));
                    *dst32++ = __REV16(px0 | (px1 << 16));
                } while (--k != 0U);
            }
        }
        return;
    }

    if (C3M1_COLOR_IS_BW(cm))
    {
        const uint16_t *const bwlut  = s_vf_bw_rgb565_le[cm - 1U];
        const uint8_t         is_red = (cm == C3M1_COLOR_BW_RED) ? 2U : ((cm == C3M1_COLOR_BW_HI) ? 1U : 0U);
        for (uint32_t bx = 0U; bx < 20U; bx++)
        {
            uint32_t idx  = (((uint32_t)s_vf_vig_dx2[bx] + dy2) * s_vf_vig_idx_mul) >> 16;
            if (idx > 63UL) idx = 63UL;
            int32_t  g_q8 = (int32_t)s_vf_vig_lut[idx];
            uint32_t k    = 8U;
            #pragma GCC unroll 1
            do
            {
                uint32_t r01 = *r16++;
                rclk_port->BRR  = rclk_pin;
                uint32_t idr_b0 = data_port->IDR;
                rclk_port->BSRR = rclk_pin;
                uint32_t r0_6   = lut[r01 & 0xFFU];
                rclk_port->BRR  = rclk_pin;
                uint32_t idr_g0 = data_port->IDR;
                rclk_port->BSRR = rclk_pin;
                uint32_t g0_6   = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
                uint32_t b0_6   = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
                uint32_t px0    = vf_bw_vig_pack_rgb565(bwlut, is_red, r0_6, g0_6, b0_6, g_q8);
                __asm__ volatile("" : "+r"(px0), "+r"(g0_6));

                rclk_port->BRR  = rclk_pin;
                uint32_t idr_b1 = data_port->IDR;
                rclk_port->BSRR = rclk_pin;
                uint32_t r1_6   = lut[r01 >> 8];
                rclk_port->BRR  = rclk_pin;
                uint32_t idr_g1 = data_port->IDR;
                rclk_port->BSRR = rclk_pin;
                uint32_t g1_6   = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
                uint32_t b1_6   = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
                uint32_t px1    = vf_bw_vig_pack_rgb565(bwlut, is_red, r1_6, g1_6, b1_6, g_q8);

                *g16++   = (uint16_t)(g0_6 | (g1_6 << 8));
                *dst32++ = __REV16(px0 | (px1 << 16));
            } while (--k != 0U);
        }
        return;
    }

    for (uint32_t bx = 0U; bx < 20U; bx++)
    {
        uint32_t idx  = (((uint32_t)s_vf_vig_dx2[bx] + dy2) * s_vf_vig_idx_mul) >> 16;
        if (idx > 63UL) idx = 63UL;
        int32_t  g_q8 = (int32_t)s_vf_vig_lut[idx];
        int32_t  g7   = g_q8 * 7L;
        int32_t  ng3  = -g_q8 * 3L;
        uint32_t k    = 8U;
        #pragma GCC unroll 1
        do
        {
            uint32_t r01 = *r16++;
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_b0 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t r0_6   = lut[r01 & 0xFFU];
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_g0 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t g0_6   = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
            uint32_t b0_6   = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
            uint32_t px0    = vf_chroma_vig_pack_rgb565_pre((int32_t)r0_6, (int32_t)g0_6, (int32_t)b0_6, g7, ng3);
            __asm__ volatile("" : "+r"(px0), "+r"(g0_6));

            rclk_port->BRR  = rclk_pin;
            uint32_t idr_b1 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t r1_6   = lut[r01 >> 8];
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_g1 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t g1_6   = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
            uint32_t b1_6   = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
            uint32_t px1    = vf_chroma_vig_pack_rgb565_pre((int32_t)r1_6, (int32_t)g1_6, (int32_t)b1_6, g7, ng3);

            *g16++   = (uint16_t)(g0_6 | (g1_6 << 8));
            *dst32++ = __REV16(px0 | (px1 << 16));
        } while (--k != 0U);
    }
}

/* Demosaic 320 odd-row (B, G1) pairs + R-row into little-endian RGB565 warp ring (zero g_dst, zero REV16) */
static void __attribute__((optimize("O3"))) raw_demosaic_320_to_ring(const uint8_t *r_row,
                                                                     uint8_t *dst,
                                                                     uint16_t yp)
{
    GPIO_TypeDef *const   rclk_port = OV7725_RCLK_GPIO_Port;
    const uint32_t        rclk_pin  = OV7725_RCLK_Pin;
    GPIO_TypeDef *const   data_port = GPIOG;
    const uint8_t *const  lut       = s_lut_rgb6[0];
    const uint16_t       *r16       = (const uint16_t *)r_row;
    uint32_t             *dst32     = (uint32_t *)dst;
    uint32_t              n         = 160U;
    const uint8_t         cm        = g_cfg.color_mode;
    const uint16_t *const lut3d     = (!C3M1_COLOR_IS_BW(cm)) ? s_vf_lut3d : NULL;

    if (lut3d != NULL)
    {
        const uint32_t d0 = (yp & 1U) ? 3UL : 0UL;
        const uint32_t d1 = (yp & 1U) ? 1UL : 2UL;
        do
        {
            uint32_t r01 = *r16++;
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_b0 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t r0_6   = lut[r01 & 0xFFU];
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_g0 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t g0_6   = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
            uint32_t b0_6   = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
            uint32_t px0    = vf_lut3d_pack_rgb565(lut3d, r0_6, g0_6, b0_6, d0);
            __asm__ volatile("" : "+r"(px0));

            rclk_port->BRR  = rclk_pin;
            uint32_t idr_b1 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t r1_6   = lut[r01 >> 8];
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_g1 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t g1_6   = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
            uint32_t b1_6   = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
            uint32_t px1    = vf_lut3d_pack_rgb565(lut3d, r1_6, g1_6, b1_6, d1);
            *dst32++        = px0 | (px1 << 16);
        } while (--n != 0U);
        return;
    }

    if (C3M1_COLOR_IS_BW(cm))
    {
        const uint16_t *const bwlut  = s_vf_bw_rgb565_le[cm - 1U];
        const uint8_t         is_red = (cm == C3M1_COLOR_BW_RED) ? 2U : ((cm == C3M1_COLOR_BW_HI) ? 1U : 0U);
        do
        {
            uint32_t r01 = *r16++;
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_b0 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t r0_6   = lut[r01 & 0xFFU];
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_g0 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t g0_6   = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
            uint32_t b0_6   = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
            uint32_t px0    = vf_bw_pack_rgb565(bwlut, is_red, r0_6, g0_6, b0_6);
            __asm__ volatile("" : "+r"(px0));

            rclk_port->BRR  = rclk_pin;
            uint32_t idr_b1 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t r1_6   = lut[r01 >> 8];
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_g1 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t g1_6   = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
            uint32_t b1_6   = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
            uint32_t px1    = vf_bw_pack_rgb565(bwlut, is_red, r1_6, g1_6, b1_6);
            *dst32++        = px0 | (px1 << 16);
        } while (--n != 0U);
        return;
    }

    do
    {
        uint32_t r01 = *r16++;

        rclk_port->BRR  = rclk_pin;
        uint32_t idr_b0 = data_port->IDR;
        rclk_port->BSRR = rclk_pin;

        uint32_t r0_6 = lut[r01 & 0xFFU];

        rclk_port->BRR  = rclk_pin;
        uint32_t idr_g0 = data_port->IDR;
        rclk_port->BSRR = rclk_pin;

        uint32_t g0_6 = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
        uint32_t b0_6 = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
        uint32_t px0  = vf_chroma_pack_rgb565((int32_t)r0_6, (int32_t)g0_6, (int32_t)b0_6);
        __asm__ volatile("" : "+r"(px0));

        rclk_port->BRR  = rclk_pin;
        uint32_t idr_b1 = data_port->IDR;
        rclk_port->BSRR = rclk_pin;

        uint32_t r1_6 = lut[r01 >> 8];

        rclk_port->BRR  = rclk_pin;
        uint32_t idr_g1 = data_port->IDR;
        rclk_port->BSRR = rclk_pin;

        uint32_t g1_6 = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
        uint32_t b1_6 = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
        uint32_t px1  = vf_chroma_pack_rgb565((int32_t)r1_6, (int32_t)g1_6, (int32_t)b1_6);

        *dst32++ = px0 | (px1 << 16);
    } while (--n != 0U);
}

/* Demosaic 320 odd-row (B, G1) pairs + R-row into big-endian RGB565 SRAM buffer + G6 row (2x unrolled, single-base LUT, zero spills) */
static void __attribute__((optimize("O3"))) raw_demosaic_320_to_buf(const uint8_t *r_row,
                                                                    uint8_t *dst,
                                                                    uint8_t *g_dst,
                                                                    uint16_t yp)
{
    GPIO_TypeDef *const   rclk_port = OV7725_RCLK_GPIO_Port;
    const uint32_t        rclk_pin  = OV7725_RCLK_Pin;
    GPIO_TypeDef *const   data_port = GPIOG;
    const uint8_t *const  lut       = s_lut_rgb6[0]; /* [0..255]=R6, [256..511]=G6, [512..767]=B6 */
    const uint16_t       *r16       = (const uint16_t *)r_row;
    uint32_t             *dst32     = (uint32_t *)dst;
    uint16_t             *g16       = (uint16_t *)g_dst;
    uint32_t              n         = 160U;
    const uint8_t         cm        = g_cfg.color_mode;
    const uint16_t *const lut3d     = (!C3M1_COLOR_IS_BW(cm)) ? s_vf_lut3d : NULL;

    if (lut3d != NULL)
    {
        const uint32_t d0 = (yp & 1U) ? 3UL : 0UL;
        const uint32_t d1 = (yp & 1U) ? 1UL : 2UL;
        do
        {
            uint32_t r01 = *r16++;
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_b0 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t r0_6   = lut[r01 & 0xFFU];
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_g0 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t g0_6   = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
            uint32_t b0_6   = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
            uint32_t px0    = vf_lut3d_pack_rgb565(lut3d, r0_6, g0_6, b0_6, d0);
            __asm__ volatile("" : "+r"(px0), "+r"(g0_6));

            rclk_port->BRR  = rclk_pin;
            uint32_t idr_b1 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t r1_6   = lut[r01 >> 8];
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_g1 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t g1_6   = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
            uint32_t b1_6   = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
            uint32_t px1    = vf_lut3d_pack_rgb565(lut3d, r1_6, g1_6, b1_6, d1);

            *g16++   = (uint16_t)(g0_6 | (g1_6 << 8));
            *dst32++ = __REV16(px0 | (px1 << 16));
        } while (--n != 0U);
        return;
    }

    if (C3M1_COLOR_IS_BW(cm))
    {
        const uint16_t *const bwlut  = s_vf_bw_rgb565_le[cm - 1U];
        const uint8_t         is_red = (cm == C3M1_COLOR_BW_RED) ? 2U : ((cm == C3M1_COLOR_BW_HI) ? 1U : 0U);
        do
        {
            uint32_t r01 = *r16++;
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_b0 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t r0_6   = lut[r01 & 0xFFU];
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_g0 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t g0_6   = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
            uint32_t b0_6   = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
            uint32_t px0    = vf_bw_pack_rgb565(bwlut, is_red, r0_6, g0_6, b0_6);
            __asm__ volatile("" : "+r"(px0), "+r"(g0_6));

            rclk_port->BRR  = rclk_pin;
            uint32_t idr_b1 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t r1_6   = lut[r01 >> 8];
            rclk_port->BRR  = rclk_pin;
            uint32_t idr_g1 = data_port->IDR;
            rclk_port->BSRR = rclk_pin;
            uint32_t g1_6   = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
            uint32_t b1_6   = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
            uint32_t px1    = vf_bw_pack_rgb565(bwlut, is_red, r1_6, g1_6, b1_6);

            *g16++   = (uint16_t)(g0_6 | (g1_6 << 8));
            *dst32++ = __REV16(px0 | (px1 << 16));
        } while (--n != 0U);
        return;
    }

    do
    {
        uint32_t r01 = *r16++;

        rclk_port->BRR  = rclk_pin;
        uint32_t idr_b0 = data_port->IDR;
        rclk_port->BSRR = rclk_pin;

        uint32_t r0_6 = lut[r01 & 0xFFU];

        rclk_port->BRR  = rclk_pin;
        uint32_t idr_g0 = data_port->IDR;
        rclk_port->BSRR = rclk_pin;

        uint32_t g0_6 = lut[((idr_g0 >> 1) & 0xFFU) | 0x100U];
        uint32_t b0_6 = lut[((idr_b0 >> 1) & 0xFFU) | 0x200U];
        uint32_t px0  = vf_chroma_pack_rgb565((int32_t)r0_6, (int32_t)g0_6, (int32_t)b0_6);
        __asm__ volatile("" : "+r"(px0), "+r"(g0_6));

        rclk_port->BRR  = rclk_pin;
        uint32_t idr_b1 = data_port->IDR;
        rclk_port->BSRR = rclk_pin;

        uint32_t r1_6 = lut[r01 >> 8];

        rclk_port->BRR  = rclk_pin;
        uint32_t idr_g1 = data_port->IDR;
        rclk_port->BSRR = rclk_pin;

        uint32_t g1_6 = lut[((idr_g1 >> 1) & 0xFFU) | 0x100U];
        uint32_t b1_6 = lut[((idr_b1 >> 1) & 0xFFU) | 0x200U];
        uint32_t px1  = vf_chroma_pack_rgb565((int32_t)r1_6, (int32_t)g1_6, (int32_t)b1_6);

        *g16++   = (uint16_t)(g0_6 | (g1_6 << 8));
        *dst32++ = __REV16(px0 | (px1 << 16));
    } while (--n != 0U);
}

/* Accumulate 80-pixel AE/AWB/ETTR/CENTER stats from buffered raw R + (B,G1) samples (zero spills) */
static void __attribute__((optimize("O3"), noinline)) vf_accumulate_row_stats(
    const uint8_t *r_row, const uint16_t samp_bg[80],
    uint8_t in_center_y, uint8_t center_weight,
    uint32_t *wb_sum_r, uint32_t *wb_sum_g, uint32_t *wb_sum_b, uint32_t *wb_cnt,
    uint32_t *ae_sum_g, uint32_t *ae_cnt, uint32_t *hi_cnt,
    uint16_t lin_bins[16], uint32_t *lin_total)
{
    uint16_t bl4[4];
    c3m1_black_level_grbg12(g_lut_last_gain_x, bl4);
    const uint16_t bl_r   = bl4[1];
    const uint16_t bl_g   = bl4[3]; /* Odd-row G1 sampled below */
    const uint16_t bl_b   = bl4[2];
    const uint32_t span_r = (bl_r < 3584U) ? (4064UL - (uint32_t)bl_r) : 480UL;
    const uint32_t span_g = (bl_g < 3584U) ? (4064UL - (uint32_t)bl_g) : 480UL;
    const uint32_t span_b = (bl_b < 3584U) ? (4064UL - (uint32_t)bl_b) : 480UL;
    const uint32_t norm_r = (4064UL * 256UL + (span_r >> 1)) / span_r;
    const uint32_t norm_g = (4064UL * 256UL + (span_g >> 1)) / span_g;
    const uint32_t norm_b = (4064UL * 256UL + (span_b >> 1)) / span_b;
    const uint8_t  cw_row = (center_weight && in_center_y) ? 1U : 0U;

    uint32_t sr = 0UL, sg = 0UL, sb = 0UL, wc = 0UL, ag = 0UL, ac = 0UL, hc = 0UL;
    uint32_t nr = 0UL, ng = 0UL, nb = 0UL, nc = 0UL;

    for (uint32_t q = 0U; q < 80U; q++)
    {
        uint32_t bg  = samp_bg[q];
        uint16_t r12 = s_inv_gamma_12[r_row[q << 2]];
        uint16_t g12 = s_inv_gamma_12[bg >> 8];
        uint16_t b12 = s_inv_gamma_12[bg & 0xFFU];
        uint32_t rn  = (r12 > bl_r) ? ((((uint32_t)(r12 - bl_r) * norm_r) + 128UL) >> 8) : 0UL;
        uint32_t gn  = (g12 > bl_g) ? ((((uint32_t)(g12 - bl_g) * norm_g) + 128UL) >> 8) : 0UL;
        uint32_t bn  = (b12 > bl_b) ? ((((uint32_t)(b12 - bl_b) * norm_b) + 128UL) >> 8) : 0UL;
        if (rn > 4064UL) rn = 4064UL;
        if (gn > 4064UL) gn = 4064UL;
        if (bn > 4064UL) bn = 4064UL;
        uint8_t  rl  = (uint8_t)(rn >> 4);
        uint8_t  gl  = (uint8_t)(gn >> 4);
        uint8_t  bl  = (uint8_t)(bn >> 4);
        uint8_t  mx  = rl;
        if (gl > mx) mx = gl;
        if (bl > mx) mx = bl;
        lin_bins[mx >> 4]++;

        uint32_t w = (cw_row && q >= 20U && q < 60U) ? 6UL : 1UL;
        ag += (uint32_t)gl * w;
        ac += w;
        if (r12 >= 3920U || g12 >= 3920U || b12 >= 3920U)
        {
            hc++;
        }
        else
        {
            sr += r12;
            sg += g12;
            sb += b12;
            wc++;
            if (awb_pixel_is_neutral(rl, gl, bl))
            {
                nr += r12;
                ng += g12;
                nb += b12;
                nc++;
            }
        }
    }

    *wb_sum_r     += sr;
    *wb_sum_g     += sg;
    *wb_sum_b     += sb;
    *wb_cnt       += wc;
    s_awb_n_sum_r += nr;
    s_awb_n_sum_g += ng;
    s_awb_n_sum_b += nb;
    s_awb_n_cnt   += nc;
    *ae_sum_g     += ag;
    *ae_cnt       += ac;
    *hi_cnt       += hc;
    *lin_total    += 80UL;
}

#if defined(__thumb2__)
static void __attribute__((optimize("O3"), noinline)) raw_demosaic_320_sampled_ring_color(
    const uint8_t *r_row, uint8_t *dst, uint16_t samp_bg[80], int16_t vig_yp)
{
    GPIO_TypeDef *const  rclk_port = OV7725_RCLK_GPIO_Port;
    const uint32_t       rclk_pin  = OV7725_RCLK_Pin;
    GPIO_TypeDef *const  data_port = GPIOG;
    const uint8_t *const lut       = s_lut_rgb6[0];
    const uint8_t       *rp        = r_row;
    uint8_t             *dp        = dst;
    uint32_t             dy2       = 0UL;
    if (vig_yp >= 0)
    {
        int32_t dy = (int32_t)vig_yp * 2L - s_vf_vig_cy;
        dy2 = (uint32_t)(dy * dy);
    }

    for (uint32_t bx = 0U; bx < 20U; bx++)
    {
        int32_t g_q8 = 256L;
        if (vig_yp >= 0)
        {
            uint32_t idx = (((uint32_t)s_vf_vig_dx2[bx] + dy2) * s_vf_vig_idx_mul) >> 16;
            if (idx > 63UL) idx = 63UL;
            g_q8 = (int32_t)s_vf_vig_lut[idx];
        }
        int32_t   g7  = g_q8 * 7L;
        int32_t   ng3 = -g_q8 * 3L;
        uint16_t *sp  = &samp_bg[bx << 2];

        for (uint32_t q = 0U; q < 4U; q++)
        {
            uint32_t r0 = *rp++;
            rclk_port->BRR  = rclk_pin;
            uint32_t b0     = (data_port->IDR >> 1) & 0xFFUL;
            rclk_port->BSRR = rclk_pin;
            rclk_port->BRR  = rclk_pin;
            uint32_t g0     = (data_port->IDR >> 1) & 0xFFUL;
            rclk_port->BSRR = rclk_pin;
            *sp++ = (uint16_t)(b0 | (g0 << 8));
            *(uint16_t *)dp = (uint16_t)vf_chroma_vig_pack_rgb565_pre(
                (int32_t)lut[r0], (int32_t)lut[g0 | 0x100U], (int32_t)lut[b0 | 0x200U], g7, ng3);
            dp += 2U;

            uint32_t r, g, b, y;
            __asm__ volatile (
                VF_DEMOSAIC_VIG_RING_PX_ASM
                VF_DEMOSAIC_VIG_RING_PX_ASM
                VF_DEMOSAIC_VIG_RING_PX_ASM
                : [rp] "+r"(rp), [dst] "+r"(dp),
                  [r] "=&l"(r), [g] "=&l"(g), [b] "=&l"(b), [y] "=&r"(y)
                : [rclk] "l"(rclk_port), [data] "l"(data_port), [pin] "l"(rclk_pin),
                  [lut] "l"(lut), [g7] "r"(g7), [ng3] "r"(ng3)
                : "cc", "memory"
            );
        }
    }
}
#endif

/* Same as above, also sampling every 4th pixel for AE/AWB/ETTR/CENTER stats (split demosaic + stats -> zero spills) */
static void __attribute__((optimize("O3"), noinline)) raw_demosaic_320_sampled(
    const uint8_t *r_row, uint8_t *dst, uint8_t *g_dst, uint8_t is_le_ring,
    int16_t vig_yp, uint8_t in_center_y, uint8_t center_weight,
    uint32_t *wb_sum_r, uint32_t *wb_sum_g, uint32_t *wb_sum_b, uint32_t *wb_cnt,
    uint32_t *ae_sum_g, uint32_t *ae_cnt, uint32_t *hi_cnt,
    uint16_t lin_bins[16], uint32_t *lin_total)
{
    uint16_t      samp_bg[80];
    const uint8_t cm = g_cfg.color_mode;
    const uint8_t is_bw = C3M1_COLOR_IS_BW(cm) ? 1U : 0U;
    const uint16_t *const lut3d = (!is_bw) ? s_vf_lut3d : NULL;

#if defined(__thumb2__)
    if (is_le_ring && !is_bw && lut3d == NULL)
    {
        raw_demosaic_320_sampled_ring_color(r_row, dst, samp_bg, vig_yp);
        vf_accumulate_row_stats(r_row, samp_bg, in_center_y, center_weight,
                                wb_sum_r, wb_sum_g, wb_sum_b, wb_cnt,
                                ae_sum_g, ae_cnt, hi_cnt, lin_bins, lin_total);
        return;
    }
#endif

    GPIO_TypeDef *const   rclk_port = OV7725_RCLK_GPIO_Port;
    const uint32_t        rclk_pin  = OV7725_RCLK_Pin;
    GPIO_TypeDef *const   data_port = GPIOG;
    const uint8_t *const  lut       = s_lut_rgb6[0];
    const uint32_t       *r32       = (const uint32_t *)r_row;
    uint32_t             *dst32     = (uint32_t *)dst;
    uint32_t             *g32       = (uint32_t *)g_dst;
    const uint16_t *const bwlut     = is_bw ? s_vf_bw_rgb565_le[cm - 1U] : NULL;
    const uint8_t         is_red    = (cm == C3M1_COLOR_BW_RED) ? 2U : ((cm == C3M1_COLOR_BW_HI) ? 1U : 0U);
    uint32_t              dy2       = 0UL;
    if (vig_yp >= 0)
    {
        int32_t dy = (int32_t)vig_yp * 2L - s_vf_vig_cy;
        dy2 = (uint32_t)(dy * dy);
    }
    int32_t g_q8 = 256L;
    int32_t g7   = 256L * 7L;
    int32_t ng3  = -256L * 3L;

    for (uint32_t q = 0U; q < 80U; q++)
    {
        if (vig_yp >= 0 && (q & 3U) == 0U)
        {
            uint32_t idx = (((uint32_t)s_vf_vig_dx2[q >> 2] + dy2) * s_vf_vig_idx_mul) >> 16;
            if (idx > 63UL) idx = 63UL;
            g_q8 = (int32_t)s_vf_vig_lut[idx];
            g7   = g_q8 * 7L;
            ng3  = -g_q8 * 3L;
        }
        uint32_t r0123 = *r32++;

        /* Pixel 0 (x = 4*q, even x, sampled rows always even yp -> d4 = 0) */
        rclk_port->BRR  = rclk_pin;
        uint32_t b0     = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;
        uint32_t r0     = r0123 & 0xFFUL;
        rclk_port->BRR  = rclk_pin;
        uint32_t g0     = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;
        samp_bg[q]      = (uint16_t)(b0 | (g0 << 8));

        uint32_t g0_6   = lut[g0 + 256U];
        uint32_t px0    = (lut3d != NULL)
                          ? ((vig_yp >= 0) ? vf_lut3d_vig_pack_rgb565(lut3d, lut[r0], g0_6, lut[b0 + 512U], g_q8, 0UL)
                                           : vf_lut3d_pack_rgb565(lut3d, lut[r0], g0_6, lut[b0 + 512U], 0UL))
                          : ((bwlut != NULL)
                             ? vf_bw_vig_pack_rgb565(bwlut, is_red, lut[r0], g0_6, lut[b0 + 512U], g_q8)
                             : vf_chroma_vig_pack_rgb565_pre((int32_t)lut[r0], (int32_t)g0_6, (int32_t)lut[b0 + 512U], g7, ng3));

        /* Pixel 1 (odd x -> d4 = 2) */
        rclk_port->BRR  = rclk_pin;
        uint32_t b1     = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;
        rclk_port->BRR  = rclk_pin;
        uint32_t g1     = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;
        uint32_t g1_6   = lut[g1 + 256U];
        uint32_t r1_6   = lut[(r0123 >> 8) & 0xFFUL];
        uint32_t px1    = (lut3d != NULL)
                          ? ((vig_yp >= 0) ? vf_lut3d_vig_pack_rgb565(lut3d, r1_6, g1_6, lut[b1 + 512U], g_q8, 2UL)
                                           : vf_lut3d_pack_rgb565(lut3d, r1_6, g1_6, lut[b1 + 512U], 2UL))
                          : ((bwlut != NULL)
                             ? vf_bw_vig_pack_rgb565(bwlut, is_red, r1_6, g1_6, lut[b1 + 512U], g_q8)
                             : vf_chroma_vig_pack_rgb565_pre((int32_t)r1_6, (int32_t)g1_6, (int32_t)lut[b1 + 512U], g7, ng3));
        uint32_t w01    = px0 | (px1 << 16);
        *dst32++        = is_le_ring ? w01 : __REV16(w01);

        /* Pixel 2 (even x -> d4 = 0) */
        rclk_port->BRR  = rclk_pin;
        uint32_t b2     = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;
        rclk_port->BRR  = rclk_pin;
        uint32_t g2     = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;
        uint32_t g2_6   = lut[g2 + 256U];
        uint32_t r2_6   = lut[(r0123 >> 16) & 0xFFUL];
        uint32_t px2    = (lut3d != NULL)
                          ? ((vig_yp >= 0) ? vf_lut3d_vig_pack_rgb565(lut3d, r2_6, g2_6, lut[b2 + 512U], g_q8, 0UL)
                                           : vf_lut3d_pack_rgb565(lut3d, r2_6, g2_6, lut[b2 + 512U], 0UL))
                          : ((bwlut != NULL)
                             ? vf_bw_vig_pack_rgb565(bwlut, is_red, r2_6, g2_6, lut[b2 + 512U], g_q8)
                             : vf_chroma_vig_pack_rgb565_pre((int32_t)r2_6, (int32_t)g2_6, (int32_t)lut[b2 + 512U], g7, ng3));

        /* Pixel 3 (odd x -> d4 = 2) */
        rclk_port->BRR  = rclk_pin;
        uint32_t b3     = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;
        rclk_port->BRR  = rclk_pin;
        uint32_t g3     = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;
        uint32_t g3_6   = lut[g3 + 256U];
        uint32_t r3_6   = lut[r0123 >> 24];
        uint32_t px3    = (lut3d != NULL)
                          ? ((vig_yp >= 0) ? vf_lut3d_vig_pack_rgb565(lut3d, r3_6, g3_6, lut[b3 + 512U], g_q8, 2UL)
                                           : vf_lut3d_pack_rgb565(lut3d, r3_6, g3_6, lut[b3 + 512U], 2UL))
                          : ((bwlut != NULL)
                             ? vf_bw_vig_pack_rgb565(bwlut, is_red, r3_6, g3_6, lut[b3 + 512U], g_q8)
                             : vf_chroma_vig_pack_rgb565_pre((int32_t)r3_6, (int32_t)g3_6, (int32_t)lut[b3 + 512U], g7, ng3));
        uint32_t w23    = px2 | (px3 << 16);
        *dst32++        = is_le_ring ? w23 : __REV16(w23);

        if (!is_le_ring)
        {
            *g32++ = g0_6 | (g1_6 << 8) | (g2_6 << 16) | (g3_6 << 24);
        }
    }

    vf_accumulate_row_stats(r_row, samp_bg, in_center_y, center_weight,
                            wb_sum_r, wb_sum_g, wb_sum_b, wb_cnt,
                            ae_sum_g, ae_cnt, hi_cnt, lin_bins, lin_total);
}

/* 2x unrolled 1:1 GRBG demosaic using 16-bit pair reads and zero register spills on Cortex-M3 */
static void __attribute__((optimize("O3"), noinline)) raw_demosaic_1x1_to_buf(
    const uint8_t *even_row, const uint8_t *odd_row, uint8_t *dst, uint8_t *g_dst, uint16_t y)
{
    const uint8_t  *const lut   = s_lut_rgb6[0];
    const uint16_t       *ev16  = (const uint16_t *)even_row;
    const uint16_t       *od16  = (const uint16_t *)odd_row;
    uint32_t             *dst32 = (uint32_t *)dst;
    uint16_t             *g16   = (uint16_t *)g_dst;

    uint32_t e_cur = *ev16++;
    uint32_t o_cur = *od16++;
    uint32_t b0_6  = lut[(o_cur & 0xFFU) | 0x200U];
    uint32_t n     = 160U; /* 160 x 2 = 320 pixels */
    const uint8_t cm = g_cfg.color_mode;
    const uint16_t *const lut3d = (!C3M1_COLOR_IS_BW(cm)) ? s_vf_lut3d : NULL;

    if (lut3d != NULL)
    {
        const uint32_t d0 = (y & 1U) ? 3UL : 0UL;
        const uint32_t d1 = (y & 1U) ? 1UL : 2UL;
        do
        {
            uint32_t r0_6 = lut[e_cur >> 8];
            uint32_t g1   = o_cur >> 8;
            uint32_t gm0  = lut[(((e_cur & 0xFFU) + g1) >> 1) | 0x100U];
            uint32_t px0  = vf_lut3d_pack_rgb565(lut3d, r0_6, gm0, b0_6, d0);
            __asm__ volatile("" : "+r"(px0), "+r"(gm0));

            e_cur         = *ev16++;
            o_cur         = *od16++;
            uint32_t b1_6 = lut[(o_cur & 0xFFU) | 0x200U];
            uint32_t gm1  = lut[(((e_cur & 0xFFU) + g1) >> 1) | 0x100U];
            uint32_t px1  = vf_lut3d_pack_rgb565(lut3d, r0_6, gm1, b1_6, d1);

            *g16++   = (uint16_t)(gm0 | (gm1 << 8));
            *dst32++ = __REV16(px0 | (px1 << 16));
            b0_6     = b1_6;
        } while (--n != 0U);
        return;
    }

    if (C3M1_COLOR_IS_BW(cm))
    {
        const uint16_t *const bwlut  = s_vf_bw_rgb565_le[cm - 1U];
        const uint8_t         is_red = (cm == C3M1_COLOR_BW_RED) ? 2U : ((cm == C3M1_COLOR_BW_HI) ? 1U : 0U);
        do
        {
            uint32_t r0_6 = lut[e_cur >> 8];
            uint32_t g1   = o_cur >> 8;
            uint32_t gm0  = lut[(((e_cur & 0xFFU) + g1) >> 1) | 0x100U];
            uint32_t px0  = vf_bw_pack_rgb565(bwlut, is_red, r0_6, gm0, b0_6);
            __asm__ volatile("" : "+r"(px0), "+r"(gm0));

            e_cur         = *ev16++;
            o_cur         = *od16++;
            uint32_t b1_6 = lut[(o_cur & 0xFFU) | 0x200U];
            uint32_t gm1  = lut[(((e_cur & 0xFFU) + g1) >> 1) | 0x100U];
            uint32_t px1  = vf_bw_pack_rgb565(bwlut, is_red, r0_6, gm1, b1_6);

            *g16++   = (uint16_t)(gm0 | (gm1 << 8));
            *dst32++ = __REV16(px0 | (px1 << 16));
            b0_6     = b1_6;
        } while (--n != 0U);
        return;
    }

    do
    {
        uint32_t r0_6 = lut[e_cur >> 8];
        uint32_t g1   = o_cur >> 8;
        uint32_t gm0  = lut[(((e_cur & 0xFFU) + g1) >> 1) | 0x100U];
        uint32_t px0  = vf_chroma_pack_rgb565((int32_t)r0_6, (int32_t)gm0, (int32_t)b0_6);
        __asm__ volatile("" : "+r"(px0), "+r"(gm0));

        e_cur         = *ev16++;
        o_cur         = *od16++;
        uint32_t b1_6 = lut[(o_cur & 0xFFU) | 0x200U];
        uint32_t gm1  = lut[(((e_cur & 0xFFU) + g1) >> 1) | 0x100U];
        uint32_t px1  = vf_chroma_pack_rgb565((int32_t)r0_6, (int32_t)gm1, (int32_t)b1_6);

        *g16++   = (uint16_t)(gm0 | (gm1 << 8));
        *dst32++ = __REV16(px0 | (px1 << 16));
        b0_6     = b1_6;
    } while (--n != 0U);
}

static void lcd_send_wind_strips(const uint8_t *line_rgb, uint16_t y)
{
    const uint16_t right_x = PROMPT_BOX_X1 + 1U;
    const uint16_t right_w = 320U - right_x;

    lcd_dma_wait();
    lcd_set_window(0, y, PROMPT_BOX_X0, 1);
    lcd_write_ram_prepare();
    lcd_dma_send(line_rgb, (uint16_t)(PROMPT_BOX_X0 * 2U));

    lcd_dma_wait();
    lcd_set_window(right_x, y, right_w, 1);
    lcd_write_ram_prepare();
    lcd_dma_send(line_rgb + (right_x * 2U), (uint16_t)(right_w * 2U));
    lcd_dma_wait();
}

/* ======================== Viewfinder Overlays (Histogram / Peaking / Grid) ======================== */
#define HIST_X0                     250U    /* 66px wide: 1px border + 64 bins + 1px border (250..315) */
#define HIST_Y0                     192U    /* Pair-aligned even..odd (192..217 = 26px: 1+24+1) */
#define HIST_Y1                     217U
#define HIST_BAR_MAX                22U

#define DBG_X0                      250U    /* Aligned right above histogram (250..315 = 66px) */
#define DBG_Y0                      162U    /* Pair-aligned even..odd (162..189 = 28px: 1+12+2+12+1) */
#define DBG_Y1                      189U
#define DBG_INNER_H                 26U

static uint64_t s_dbg_mask[DBG_INNER_H];
static uint8_t  s_dbg_mask_fps = 0xFFU;
static uint16_t s_dbg_mask_ms  = 0xFFFFU;
static uint16_t s_dbg_mask_cnt = 0xFFFFU;

static uint8_t  s_peak_g[2][320] __attribute__((aligned(4))); /* Ping-pong G6 rows: zero memcpy */
static uint16_t s_hist_bins[64];
static uint8_t  s_hist_bar_h[64];
static uint8_t  s_hist_clipped = 0U;

static void __attribute__((optimize("O3"))) vf_hist_sample_row(const uint8_t *line,
                                                               uint16_t *bins,
                                                               uint32_t *clip_cnt,
                                                               uint32_t *sample_cnt)
{
    const uint16_t *line16 = (const uint16_t *)line;
    uint32_t clip = 0UL;

    for (uint32_t x = 0U; x < 320U; x += 4U)
    {
        uint32_t px  = __REV16((uint32_t)line16[x]);
        uint32_t r5  = px >> 11;
        uint32_t g6  = (px >> 5) & 0x3FUL;
        uint32_t b5  = px & 0x1FUL;
        uint32_t r6  = (r5 << 1) | (r5 >> 4); /* 0..31 -> 0..63 */
        uint32_t b6  = (b5 << 1) | (b5 >> 4); /* 0..31 -> 0..63 */
        uint32_t bin = (r6 + (g6 << 1) + b6) >> 2;
        bins[bin]++;
        if (r5 >= 30U || g6 >= 61U || b5 >= 30U)
        {
            clip++;
        }
    }

    *clip_cnt   += clip;
    *sample_cnt += 80UL;
}

static void vf_hist_finalize(const uint16_t *bins, uint32_t clip_cnt, uint32_t sample_cnt)
{
    uint16_t max_bin = (uint16_t)(sample_cnt / 24U);
    if (max_bin < 1U) max_bin = 1U;
    for (uint8_t i = 0; i < 64U; i++)
    {
        if (bins[i] > max_bin) max_bin = bins[i];
    }
    for (uint8_t i = 0; i < 64U; i++)
    {
        uint32_t h = ((uint32_t)bins[i] * HIST_BAR_MAX + (max_bin >> 1)) / max_bin;
        if (h > HIST_BAR_MAX) h = HIST_BAR_MAX;
        s_hist_bar_h[i] = (uint8_t)h;
    }
    s_hist_clipped = (sample_cnt > 0U && (clip_cnt * 50U) >= sample_cnt) ? 1U : 0U;
}

static inline int32_t vf_iabs32(int32_t v)
{
    int32_t m = v >> 31;
    return (v ^ m) - m;
}

static void __attribute__((optimize("O3"), noinline)) vf_peak_slow4(
    uint16_t *lp16, const uint8_t *cg, const uint8_t *pg, const uint8_t *ng,
    int32_t thresh_x, int32_t ty_m1, uint32_t ty_hi, uint16_t peak_be, intptr_t d1)
{
    int32_t g_cur   = cg[0];
    int32_t gx_prev = vf_iabs32((int32_t)cg[-1] - (int32_t)cg[-2]);
    int32_t gx_cur  = vf_iabs32(g_cur - (int32_t)cg[-1]);

    for (uint32_t k = 0U; k < 4U; k++)
    {
        int32_t  gn   = cg[k + 1U];
        int32_t  gxn  = vf_iabs32(gn - g_cur);
        int32_t  u    = g_cur - (int32_t)pg[k];
        uint32_t dv_u = (uint32_t)(u + ty_m1);

        if (__builtin_expect(gx_cur >= thresh_x && gx_cur > gx_prev && gx_cur >= gxn, 0))
        {
            int32_t dv = vf_iabs32(u);
            if (ng != NULL)
            {
                if ((gx_cur * 2 + 2) >= dv)
                {
                    /* 1X AA diagonal y1 shift using only 2 loads (ng[k-1], ng[k]), zero abs */
                    int32_t cm1 = (int32_t)cg[(int32_t)k - 1];
                    int32_t sL  = (int32_t)ng[(int32_t)k - 1] - cm1;
                    int32_t sR  = g_cur - (int32_t)ng[k];
                    if (g_cur < cm1)
                    {
                        sL = -sL;
                        sR = -sR;
                    }
                    int32_t   thr = (gx_cur * 3) >> 2;
                    uint16_t *lp1 = (uint16_t *)((uint8_t *)&lp16[k] + d1);
                    lp16[k] = peak_be;
                    if (sL > thr && sL >= sR)      lp1[-1] = peak_be;
                    else if (sR > thr && sR > sL)  lp1[1]  = peak_be;
                    else                           lp1[0]  = peak_be;
                }
            }
            else if (gx_cur >= dv)
            {
                lp16[k] = peak_be;
                *(uint16_t *)((uint8_t *)&lp16[k] + d1) = peak_be;
            }
        }
        else if (__builtin_expect(dv_u >= ty_hi, 0))
        {
            int32_t dv    = vf_iabs32(u);
            int32_t p0    = (int32_t)pg[k];
            int32_t pgx_l = vf_iabs32(p0 - (int32_t)pg[(int32_t)k - 1]);
            int32_t pgx_r = vf_iabs32((int32_t)pg[k + 1U] - p0);
            int32_t mgx   = (gx_cur > gxn) ? gx_cur : gxn;
            if (pgx_l > mgx) mgx = pgx_l;
            if (pgx_r > mgx) mgx = pgx_r;

            if (ng != NULL)
            {
                if (dv > (mgx * 2 + 2))
                {
                    if ((gx_cur + gxn) >= 3)
                    {
                        int32_t d  = (int32_t)ng[k] - g_cur;
                        int32_t ad = vf_iabs32(d);
                        if (((u > 0 && d > 0) || (u < 0 && d < 0)) && (ad * 2 >= dv))
                        {
                            *(uint16_t *)((uint8_t *)&lp16[k] + d1) = peak_be;
                        }
                        else
                        {
                            lp16[k] = peak_be;
                        }
                    }
                    else
                    {
                        lp16[k] = peak_be;
                    }
                }
            }
            else if (dv > mgx)
            {
                lp16[k] = peak_be;
            }
        }

        g_cur   = gn;
        gx_prev = gx_cur;
        gx_cur  = gxn;
    }
}

static void __attribute__((optimize("O3"))) vf_apply_focus_peaking(uint8_t *line,
                                                                   uint8_t *line1,
                                                                   const uint8_t *cur_g,
                                                                   const uint8_t *prev_g,
                                                                   const uint8_t *next_g,
                                                                   uint8_t has_prev,
                                                                   uint8_t is_4x,
                                                                   uint8_t is_warped,
                                                                   uint16_t peak_col)
{
    /*
     * Zero-state single-pass 1px focus peaking with 4-pixel SWAR flat-region skip:
     *  - cur_g/prev_g/next_g hold 6-bit sRGB G6 (0..63, top 2 bits always 0), 4-byte aligned
     *  - SWAR loop tests ONLY |dx| < thresh_x AND |dy| < thresh_y across 4 pixels (bit-identical
     *    to v0.2.5 flat-region skip, zero state array, never loads next_g on flat words)
     *  - On rare edge hits (~1%), uses zero-state directional dominance (suppressing diagonal v#vv
     *    sawtooth in 1X/4X) and 2-load diagonal slope y1 shift in 1X AA (next_g != NULL)
     */
    static const uint8_t s_peak_bump_1x[32] = {
        0, 0, 1, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 4, 5,
        5, 5, 5, 5, 5, 6, 6, 6, 6, 6, 6, 6, 7, 7, 7, 7,
    };
    static const uint8_t s_peak_bump_4x[32] = {
        0, 0, 1, 1, 1, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3,
        3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5,
    };

    uint8_t gx_idx   = (g_lut_last_gain_x <= 31U) ? g_lut_last_gain_x : 31U;
    int32_t thresh_x = is_4x ? (int32_t)(6U  + s_peak_bump_4x[gx_idx])
                             : (int32_t)(11U + s_peak_bump_1x[gx_idx]);
    if (is_warped)
    {
        if (g_cfg.color_mode == C3M1_COLOR_BW_HI) thresh_x += 3;
        if (g_cfg.lens_vignette >= 15U)           thresh_x += 1;
    }
    int32_t thresh_y = is_4x ? (thresh_x + 1) : (thresh_x + 4);
    if (thresh_x > 26) thresh_x = 26;
    if (thresh_y > 30) thresh_y = 30;

    const uint16_t peak_be = (uint16_t)__REV16((uint32_t)peak_col);
    const intptr_t d1      = (line1 != NULL) ? ((intptr_t)line1 - (intptr_t)line) : 0;
    const uint8_t *ng_eff  = (line1 != NULL) ? next_g : NULL;

    const uint8_t *cg   = cur_g + 1;
    uint16_t      *lp16 = (uint16_t *)line + 1;
    int32_t g_cur   = cg[0];
    int32_t gx_prev = 0;
    int32_t gx_cur  = vf_iabs32(g_cur - (int32_t)cur_g[0]);

    if (!has_prev)
    {
        for (uint32_t n = 318U; n != 0U; n--)
        {
            int32_t g_next  = *++cg;
            int32_t gx_next = vf_iabs32(g_next - g_cur);

            if (__builtin_expect(gx_cur >= thresh_x && gx_cur > gx_prev && gx_cur >= gx_next, 0))
            {
                *lp16 = peak_be;
                *(uint16_t *)((uint8_t *)lp16 + d1) = peak_be;
            }
            lp16++;
            g_cur   = g_next;
            gx_prev = gx_cur;
            gx_cur  = gx_next;
        }
        return;
    }

    const uint8_t  *pg    = prev_g + 1;
    const int32_t   ty_m1 = thresh_y - 1;
    const uint32_t  ty_hi = (uint32_t)(thresh_y * 2 - 1);

#define PEAK_STEP_2D(idx) do { \
        int32_t  _gn  = cg[(idx) + 1U]; \
        int32_t  _gxn = vf_iabs32(_gn - g_cur); \
        uint32_t _dv  = (uint32_t)((g_cur - (int32_t)pg[idx]) + ty_m1); \
        if (__builtin_expect(gx_cur >= thresh_x && gx_cur > gx_prev && gx_cur >= _gxn, 0)) \
        { \
            lp16[idx] = peak_be; \
            *(uint16_t *)((uint8_t *)&lp16[idx] + d1) = peak_be; \
        } \
        else if (__builtin_expect(_dv >= ty_hi, 0)) \
        { \
            lp16[idx] = peak_be; \
        } \
        g_cur   = _gn; \
        gx_prev = gx_cur; \
        gx_cur  = _gxn; \
    } while (0)

    /* Leading 3 interior pixels: x = 1, 2, 3 */
    PEAK_STEP_2D(0U);
    PEAK_STEP_2D(1U);
    PEAK_STEP_2D(2U);

    /* Aligned 78 x 4 = 312 interior pixels (x = 4..315) with SWAR 4-pixel flat-region skip */
    const uint32_t  cx     = (uint32_t)(128L - thresh_x) * 0x01010101UL;
    const uint32_t  cy     = (uint32_t)(128L - thresh_y) * 0x01010101UL;
    const uint32_t *cg32   = (const uint32_t *)(cur_g + 4U);
    const uint32_t *pg32   = (const uint32_t *)(prev_g + 4U);
    const intptr_t  ng_off = (ng_eff != NULL) ? ((intptr_t)ng_eff - (intptr_t)cur_g) : 0;
    uint32_t        last_g = (uint32_t)cur_g[3];
    uint16_t       *lp4    = (uint16_t *)line + 4U;

    #pragma GCC unroll 1
    for (uint32_t w = 78U; w != 0U; w--)
    {
        uint32_t c0 = *cg32++;
        uint32_t p0 = *pg32++;
        uint32_t cp = (c0 << 8) | last_g;
        uint32_t d  = ((c0 + cx) - cp) | ((cp + cx) - c0) |
                      ((c0 + cy) - p0) | ((p0 + cy) - c0);
        last_g = c0 >> 24;
        if (__builtin_expect((d & 0x80808080UL) != 0UL, 0))
        {
            const uint8_t *cg_w = (const uint8_t *)(cg32 - 1);
            vf_peak_slow4(lp4, cg_w, (const uint8_t *)(pg32 - 1),
                          (ng_off != 0) ? (cg_w + ng_off) : NULL,
                          thresh_x, ty_m1, ty_hi, peak_be, d1);
        }
        lp4 += 4U;
    }

    /* Trailing 3 interior pixels: x = 316, 317, 318 */
    cg      = cur_g + 316U;
    pg      = prev_g + 316U;
    lp16    = (uint16_t *)line + 316U;
    g_cur   = cg[0];
    gx_prev = vf_iabs32((int32_t)cg[-1] - (int32_t)cg[-2]);
    gx_cur  = vf_iabs32(g_cur - (int32_t)cg[-1]);
    PEAK_STEP_2D(0U);
    PEAK_STEP_2D(1U);
    PEAK_STEP_2D(2U);

#undef PEAK_STEP_2D
}

static inline void vf_blend_grid_px(uint8_t *p)
{
    uint16_t px = (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
    px = (uint16_t)(((px & 0xF7DEU) >> 1) + 0x528AU);
    p[0] = (uint8_t)(px >> 8);
    p[1] = (uint8_t)px;
}

static void __attribute__((optimize("O2"))) vf_overlay_grid_v(uint8_t *line)
{
    vf_blend_grid_px(&line[106U * 2U]);
    vf_blend_grid_px(&line[213U * 2U]);
}

static void __attribute__((optimize("O2"))) vf_overlay_grid_h(uint8_t *line)
{
    for (uint16_t x = 0; x < 320U; x++)
    {
        vf_blend_grid_px(&line[x * 2U]);
    }
}

/* 75% translucent crisp white pixel for center-weighted metering reticle */
static inline void vf_blend_reticle_px(uint8_t *p)
{
    uint16_t c = (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
    c = (uint16_t)(((c >> 2) & 0x39E7U) + 0xC618U);
    p[0] = (uint8_t)(c >> 8);
    p[1] = (uint8_t)c;
}

/* Vertical arms of CENTER metering zone (x=80..239, y=61..179) + center crosshair vertical */
static void __attribute__((optimize("O2"))) vf_overlay_center_v(uint8_t *line, uint16_t y)
{
    if ((y >= 62U && y <= 75U) || (y >= 164U && y <= 178U))
    {
        vf_blend_reticle_px(&line[80U * 2U]);
        vf_blend_reticle_px(&line[239U * 2U]);
    }
    if (y >= 116U && y <= 123U)
    {
        vf_blend_reticle_px(&line[160U * 2U]);
    }
}

/* 1px horizontal arms of CENTER metering zone (y=61, y=179) + center crosshair horizontal (y=119) */
static void __attribute__((optimize("O2"))) vf_overlay_center_h(uint8_t *line, uint16_t y)
{
    if (y == 61U || y == 179U)
    {
        for (uint16_t x = 80U; x <= 95U; x++)   vf_blend_reticle_px(&line[x * 2U]);
        for (uint16_t x = 224U; x <= 239U; x++) vf_blend_reticle_px(&line[x * 2U]);
    }
    else if (y == 119U)
    {
        for (uint16_t x = 156U; x <= 164U; x++) vf_blend_reticle_px(&line[x * 2U]);
    }
}

/* ======================== SLR 1:1 Simulated Microprism Focusing Screen ======================== */
/* Centered at (159.5, 119.0) — exact pixel-symmetric center of 320x240 and 3x3 grid (106/213, 79/159) */
#define MP_CX_L       159U
#define MP_CX_R       160U
#define MP_CY         119U
#define MP_S_R_IN     22U
#define MP_S_R_OUT    23U
#define MP_L_R_IN     37U
#define MP_L_R_OUT    38U
#define MP_L_STRIP_W  ((MP_L_R_OUT + 1U) * 2U) /* 78 px max strip width (121..198) */
#define MP_HIST_X0    120U                     /* Covers x=120..199 (80 px) for both S and L */
#define MP_HIST_W     80U

static const uint8_t s_mp_s_in_rx[] = {
    22U, 21U, 21U, 21U, 21U, 21U, 21U, 20U,
    20U, 20U, 19U, 19U, 18U, 17U, 17U, 16U,
    15U, 14U, 13U, 11U,  9U,  7U,  4U,
};

static const uint8_t s_mp_s_out_rx[] = {
    23U, 22U, 22U, 22U, 22U, 22U, 22U, 21U,
    21U, 21U, 20U, 20U, 19U, 19U, 18U, 17U,
    16U, 15U, 14U, 13U, 11U, 10U,  7U,  4U,
};

static const uint8_t s_mp_l_in_rx[] = {
    37U, 36U, 36U, 36U, 36U, 36U, 36U, 36U,
    36U, 35U, 35U, 35U, 35U, 34U, 34U, 33U,
    33U, 32U, 32U, 31U, 31U, 30U, 29U, 29U,
    28U, 27U, 26U, 25U, 24U, 23U, 22U, 20U,
    19U, 17U, 15U, 12U, 10U,  5U,
};

static const uint8_t s_mp_l_out_rx[] = {
    38U, 37U, 37U, 37U, 37U, 37U, 37U, 37U,
    37U, 36U, 36U, 36U, 36U, 35U, 35U, 34U,
    34U, 34U, 33U, 32U, 32U, 31U, 31U, 30U,
    29U, 28U, 27U, 26U, 25U, 24U, 23U, 22U,
    20U, 19U, 17U, 15U, 13U, 10U,  5U,
};

_Static_assert(sizeof(s_mp_s_in_rx)  == (MP_S_R_IN  + 1U), "s_mp_s_in_rx size mismatch");
_Static_assert(sizeof(s_mp_s_out_rx) == (MP_S_R_OUT + 1U), "s_mp_s_out_rx size mismatch");
_Static_assert(sizeof(s_mp_l_in_rx)  == (MP_L_R_IN  + 1U), "s_mp_l_in_rx size mismatch");
_Static_assert(sizeof(s_mp_l_out_rx) == (MP_L_R_OUT + 1U), "s_mp_l_out_rx size mismatch");

typedef struct
{
    const uint8_t *in_rx;
    const uint8_t *out_rx;
    uint16_t       y0;
    uint16_t       y1;
    uint16_t       x0;
    uint16_t       strip_w;
    uint16_t       yp_min;
    uint16_t       yp_max;
    uint8_t        r_in;
    uint8_t        r_out;
} vf_mp_geom_t;

static inline void vf_mp_get_geom(uint8_t focus_aid, vf_mp_geom_t *g)
{
    if (focus_aid == C3M1_FOCUS_AID_PRISM_L)
    {
        g->in_rx   = s_mp_l_in_rx;
        g->out_rx  = s_mp_l_out_rx;
        g->r_in    = MP_L_R_IN;
        g->r_out   = MP_L_R_OUT;
        g->y0      = (uint16_t)(MP_CY - MP_L_R_OUT);   /* 81 (1px clear of y=79 grid) */
        g->y1      = (uint16_t)(MP_CY + MP_L_R_OUT);   /* 157 (1px clear of y=159 grid) */
        g->x0      = (uint16_t)(MP_CX_L - MP_L_R_OUT); /* 121 (14px clear of x=106 grid) */
        g->strip_w = (uint16_t)((MP_L_R_OUT + 1U) * 2U); /* 78 (121..198, 14px clear of x=213) */
        g->yp_min  = 41U; /* y0 = 82 */
        g->yp_max  = 78U; /* y0 = 156 */
    }
    else
    {
        g->in_rx   = s_mp_s_in_rx;
        g->out_rx  = s_mp_s_out_rx;
        g->r_in    = MP_S_R_IN;
        g->r_out   = MP_S_R_OUT;
        g->y0      = (uint16_t)(MP_CY - MP_S_R_OUT);   /* 96 (16px clear of y=79 grid) */
        g->y1      = (uint16_t)(MP_CY + MP_S_R_OUT);   /* 142 (16px clear of y=159 grid) */
        g->x0      = (uint16_t)(MP_CX_L - MP_S_R_OUT); /* 136 (29px clear of x=106 grid) */
        g->strip_w = (uint16_t)((MP_S_R_OUT + 1U) * 2U); /* 48 (136..183, 29px clear of x=213) */
        g->yp_min  = 49U; /* y0 = 98 (dy <= 21) */
        g->yp_max  = 70U; /* y0 = 140 (dy <= 21) */
    }
}

typedef struct
{
    uint32_t peak_tick;
    uint32_t last_tick;
    uint16_t s_smooth;
    uint16_t s_peak;
    uint8_t  quad_luma[4];
    uint8_t  quad_valid;
    uint8_t  defocus_lvl; /* 0 (crystal-clear lock / flat) .. 16 (strong microprism fracture) */
    uint8_t  locked;      /* 1 = focus confirmed on textured subject */
    uint8_t  lock_pulse;  /* 6..0 frame countdown for brief mirrorless lock gleam */
    uint8_t  frame_phase; /* 0/1 alternating frame phase for optical shimmer */
    uint8_t  last_aid;    /* Last active focus_aid to auto-reset on S<->L switch */
} vf_microprism_state_t;

static vf_microprism_state_t s_mp_state;

static void vf_microprism_reset(void)
{
    memset(&s_mp_state, 0, sizeof(s_mp_state));
}

static void vf_microprism_pre_frame(uint8_t focus_aid, uint32_t now_tick)
{
    if ((s_mp_state.last_tick != 0UL && (now_tick - s_mp_state.last_tick) > 400UL) ||
        (s_mp_state.last_aid != 0U && s_mp_state.last_aid != focus_aid))
    {
        vf_microprism_reset();
    }
}

static inline uint16_t vf_mp_blend_rgb565_25(uint16_t bg, uint16_t fg)
{
    uint32_t r = ((((uint32_t)(bg >> 11) & 0x1FUL) * 3UL + ((uint32_t)(fg >> 11) & 0x1FUL) + 2UL) >> 2);
    uint32_t g = ((((uint32_t)(bg >> 5)  & 0x3FUL) * 3UL + ((uint32_t)(fg >> 5)  & 0x3FUL) + 2UL) >> 2);
    uint32_t b = ((((uint32_t)bg         & 0x1FUL) * 3UL + ((uint32_t)fg         & 0x1FUL) + 2UL) >> 2);
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static inline uint16_t vf_mp_blend_rgb565_50(uint16_t bg, uint16_t fg)
{
    return (uint16_t)(((bg & 0xF7DEU) >> 1) + ((fg & 0xF7DEU) >> 1) + (bg & fg & 0x0821U));
}

static inline uint16_t vf_mp_blend_rgb565_75(uint16_t bg, uint16_t fg)
{
    uint32_t r = ((((uint32_t)(bg >> 11) & 0x1FUL) + ((uint32_t)(fg >> 11) & 0x1FUL) * 3UL + 2UL) >> 2);
    uint32_t g = ((((uint32_t)(bg >> 5)  & 0x3FUL) + ((uint32_t)(fg >> 5)  & 0x3FUL) * 3UL + 2UL) >> 2);
    uint32_t b = ((((uint32_t)bg         & 0x1FUL) + ((uint32_t)fg         & 0x1FUL) * 3UL + 2UL) >> 2);
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static inline uint16_t vf_mp_nudge_rgb565(uint16_t c, int32_t delta)
{
    int32_t r = (int32_t)((c >> 11) & 0x1FU) + delta;
    int32_t g = (int32_t)((c >> 5)  & 0x3FU) + (delta * 2);
    int32_t b = (int32_t)( c        & 0x1FU) + delta;
    if (r < 0) r = 0; else if (r > 31) r = 31;
    if (g < 0) g = 0; else if (g > 63) g = 63;
    if (b < 0) b = 0; else if (b > 31) b = 31;
    return (uint16_t)(((uint32_t)r << 11) | ((uint32_t)g << 5) | (uint32_t)b);
}

static void __attribute__((optimize("O3"))) vf_overlay_microprism_row(uint8_t *line_be,
                                                                      uint16_t y,
                                                                      const uint8_t *g_row,
                                                                      const vf_mp_geom_t *geom)
{
    uint16_t dy = (y >= MP_CY) ? (uint16_t)(y - MP_CY) : (uint16_t)(MP_CY - y);
    if (dy > geom->r_out)
    {
        return;
    }

    const uint8_t defocus    = s_mp_state.defocus_lvl;
    const uint8_t locked     = s_mp_state.locked;
    const uint8_t lock_pulse = s_mp_state.lock_pulse;
    const uint8_t phase      = s_mp_state.frame_phase;

    /* 1. Inner microprism optical field (only active when defocused; 0 overhead when sharp) */
    if (dy <= geom->r_in && defocus > 0U && g_row != NULL)
    {
        uint16_t rx = geom->in_rx[dy];
        uint16_t x0 = (uint16_t)(MP_CX_L - rx);
        uint16_t x1 = (uint16_t)(MP_CX_R + rx);
        uint16_t w  = (uint16_t)(x1 - x0 + 1U);

        /* Snapshot scanline slice (+1 px guard on each side) for refractive facet offset */
        uint16_t src[MP_L_STRIP_W + 2U];
        const uint8_t *sp = &line_be[(x0 - 1U) * 2U];
        for (uint16_t i = 0U; i < (uint16_t)(w + 2U); i++)
        {
            src[i] = (uint16_t)(((uint16_t)sp[0] << 8) | sp[1]);
            sp += 2;
        }

        uint8_t *dp = &line_be[x0 * 2U];
        for (uint16_t i = 0U; i < w; i++)
        {
            uint16_t x    = (uint16_t)(x0 + i);
            int32_t  edge = vf_iabs32((int32_t)g_row[x + 1U] - (int32_t)g_row[x - 1U]);
            uint16_t px;

            if (defocus >= 10U)
            {
                /* Strong defocus: 2x2 diamond micro-facet +/-1 px refractive shift */
                uint8_t facet = (uint8_t)((((x >> 1) ^ (y >> 1)) ^ phase) & 1U);
                px = facet ? src[i + 2U] : src[i];
            }
            else if (defocus >= 5U && edge >= 3)
            {
                /* Moderate defocus: refractive fracture concentrated on object edges */
                uint8_t facet = (uint8_t)((x ^ y ^ phase) & 1U);
                px = facet ? src[i + 2U] : src[i];
            }
            else
            {
                px = src[i + 1U];
            }

            if (edge > 14) edge = 14;
            int32_t mag = (int32_t)(((uint32_t)defocus * (uint32_t)(2 + edge) + 16UL) >> 5);
            if (mag > 0)
            {
                int32_t delta = (((x ^ y ^ phase) & 1U) != 0U) ? mag : -mag;
                px = vf_mp_nudge_rgb565(px, delta);
            }
            dp[0] = (uint8_t)(px >> 8);
            dp[1] = (uint8_t)px;
            dp += 2;
        }
    }

    /* 2. Brief inner-edge gleam on the exact lock snap (first 3 frames of lock_pulse) */
    if (locked && lock_pulse >= 4U && dy <= geom->r_in)
    {
        const uint16_t gleam_col = 0x9FFAU; /* Luminous pale emerald-white */
        uint16_t rx = geom->in_rx[dy];
        uint16_t xl = (uint16_t)(MP_CX_L - rx);
        uint16_t xr = (uint16_t)(MP_CX_R + rx);
        uint8_t *pl = &line_be[xl * 2U];
        uint16_t cl = vf_mp_blend_rgb565_25((uint16_t)(((uint16_t)pl[0] << 8) | pl[1]), gleam_col);
        pl[0] = (uint8_t)(cl >> 8);
        pl[1] = (uint8_t)cl;
        uint8_t *pr = &line_be[xr * 2U];
        uint16_t cr = vf_mp_blend_rgb565_25((uint16_t)(((uint16_t)pr[0] << 8) | pr[1]), gleam_col);
        pr[0] = (uint8_t)(cr >> 8);
        pr[1] = (uint8_t)cr;
    }

    /* 3. Watertight 1px outer optical boundary ring symmetric around (159.5, 119.0) */
    uint16_t out_rx  = geom->out_rx[dy];
    uint16_t r_start = (dy == geom->r_out) ? 0U : (uint16_t)(geom->in_rx[dy] + 1U);
    for (uint16_t dx = r_start; dx <= out_rx; dx++)
    {
        uint16_t xs[2] = { (uint16_t)(MP_CX_L - dx), (uint16_t)(MP_CX_R + dx) };
        for (uint8_t k = 0U; k < 2U; k++)
        {
            uint8_t *p = &line_be[xs[k] * 2U];
            uint16_t c = (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
            if (locked)
            {
                if (lock_pulse > 0U)
                {
                    c = vf_mp_blend_rgb565_75(c, 0x9FFAU); /* Brief bright focus-lock gleam */
                }
                else
                {
                    c = vf_mp_blend_rgb565_75(c, 0x37E6U); /* Calm mirrorless emerald lock ring */
                }
            }
            else
            {
                c = vf_mp_blend_rgb565_50(c, 0xB596U);     /* Subtle SLR etched-glass neutral ring */
            }
            p[0] = (uint8_t)(c >> 8);
            p[1] = (uint8_t)c;
        }
    }
}

static void __attribute__((optimize("O2"))) vf_overlay_hist_row(uint8_t *line, uint16_t y)
{
    uint8_t *p = &line[HIST_X0 * 2U];

    if (y == HIST_Y0 || y == HIST_Y1)
    {
        for (uint16_t i = 0; i < 66U; i++)
        {
            *p++ = 0x63U;
            *p++ = 0x0CU;
        }
        return;
    }

    /* Left border */
    *p++ = 0x63U;
    *p++ = 0x0CU;

    uint8_t row_from_bot = (uint8_t)((HIST_Y1 - 1U) - y);
    for (uint8_t b = 0; b < 64U; b++)
    {
        if (row_from_bot < s_hist_bar_h[b])
        {
            if (s_hist_clipped && b >= 62U)
            {
                *p++ = 0xF8U; *p++ = 0x00U; /* Red highlight clipping bar */
            }
            else
            {
                *p++ = 0xFFU; *p++ = 0xFFU; /* Crisp white histogram bar */
            }
        }
        else if (b == 16U || b == 32U || b == 48U)
        {
            *p++ = 0x21U; *p++ = 0x04U;     /* Subtle quarter-stop vertical guide */
        }
        else
        {
            *p++ = 0x10U; *p++ = 0x82U;     /* Dark charcoal chart background */
        }
    }

    /* Right border (turns bright RED when >2% highlight clipping detected) */
    if (s_hist_clipped)
    {
        *p++ = 0xF8U;
        *p++ = 0x00U;
    }
    else
    {
        *p++ = 0x63U;
        *p++ = 0x0CU;
    }
}

static void vf_dbg_draw_mask_line(const char *txt, uint8_t row_off, uint8_t col_off)
{
    for (uint8_t ci = 0U; txt[ci] != '\0'; ci++)
    {
        const uint8_t *glyph = lcd_get_font12(txt[ci]);
        uint8_t base_x = (uint8_t)(col_off + ci * 6U);
        if ((uint8_t)(base_x + 6U) > 64U)
        {
            break;
        }
        for (uint8_t cx = 0U; cx < 6U; cx++)
        {
            uint8_t  b0  = glyph[cx * 2U];
            uint8_t  b1  = glyph[cx * 2U + 1U];
            uint64_t bit = 1ULL << (base_x + cx);
            for (uint8_t r = 0U; r < 8U; r++)
            {
                if (b0 & (0x80U >> r)) s_dbg_mask[row_off + r] |= bit;
            }
            for (uint8_t r = 0U; r < 4U; r++)
            {
                if (b1 & (0x80U >> r)) s_dbg_mask[row_off + 8U + r] |= bit;
            }
        }
    }
}

static void vf_dbg_rebuild_mask(uint8_t fps, uint16_t paint_ms, uint16_t disp_cnt)
{
    char line0[12];
    char line1[12];
    uint16_t ms = (paint_ms > 999U) ? 999U : paint_ms;
    if (fps == 0U)
    {
        snprintf(line0, sizeof(line0), "--F  %3ums", (unsigned int)ms);
    }
    else
    {
        snprintf(line0, sizeof(line0), "%2uF  %3ums", (unsigned int)fps, (unsigned int)ms);
    }
    snprintf(line1, sizeof(line1), "SHT: %05u", (unsigned int)disp_cnt);

    memset(s_dbg_mask, 0, sizeof(s_dbg_mask));
    /* 10 chars = 60 px inside 64 px inner width -> 2 px padding on left & right */
    vf_dbg_draw_mask_line(line0, 0U,  2U);
    vf_dbg_draw_mask_line(line1, 14U, 2U);
    s_dbg_mask_fps = fps;
    s_dbg_mask_ms  = paint_ms;
    s_dbg_mask_cnt = disp_cnt;
}

static void __attribute__((optimize("O3"))) vf_overlay_dbg_row(uint8_t *line, uint16_t y)
{
    uint16_t *p16 = (uint16_t *)(line + DBG_X0 * 2U);
    const uint16_t brd_be = 0x0C63U; /* Big-endian 0x630C */
    const uint16_t bg_be  = 0x8210U; /* Big-endian 0x1082 */

    if (y == DBG_Y0 || y == DBG_Y1)
    {
        for (uint32_t i = 0U; i < 66U; i++)
        {
            *p16++ = brd_be;
        }
        return;
    }

    *p16++ = brd_be;

    uint8_t  inner_y  = (uint8_t)(y - (DBG_Y0 + 1U));
    uint64_t row_bits = s_dbg_mask[inner_y];
    uint32_t lo       = (uint32_t)row_bits;
    uint32_t hi       = (uint32_t)(row_bits >> 32);
    /* Line 0 (FPS): GREEN 0x07E0 -> BE 0xE007; Line 1 (SHT): CYAN 0x07FF -> BE 0xFF07 */
    uint16_t fg_be    = (inner_y < 13U) ? 0xE007U : 0xFF07U;

    for (uint32_t col = 0U; col < 32U; col++)
    {
        *p16++ = (lo & 1UL) ? fg_be : bg_be;
        lo >>= 1;
    }
    for (uint32_t col = 0U; col < 32U; col++)
    {
        *p16++ = (hi & 1UL) ? fg_be : bg_be;
        hi >>= 1;
    }

    *p16++ = brd_be;
}

static void __attribute__((optimize("O2"))) vf_overlay_top_hud_row(uint8_t *line, uint16_t y)
{
    uint8_t       *p   = &line[TOP_HUD_X0 * 2U];
    const uint8_t *row = s_top_hud_buf[y - TOP_HUD_Y0];

    for (uint16_t i = 0U; i < (TOP_HUD_W / 2U); i++)
    {
        uint8_t b  = row[i];
        uint8_t c0 = (uint8_t)(b & 0x0FU);
        uint8_t c1 = (uint8_t)(b >> 4);
        if (c0 != 0U)
        {
            uint16_t col = s_osd_pal[c0];
            p[0] = (uint8_t)(col >> 8);
            p[1] = (uint8_t)col;
        }
        p += 2U;

        if (c1 != 0U)
        {
            uint16_t col = s_osd_pal[c1];
            p[0] = (uint8_t)(col >> 8);
            p[1] = (uint8_t)col;
        }
        p += 2U;
    }
}

static void __attribute__((optimize("O3"))) vf_overlay_osd_row(uint8_t *line, uint16_t y)
{
    uint32_t *p32 = (uint32_t *)line;

    /* 50% translucent dark tint (keeps 50% RGB565 background brightness, no top border line) */
    if (y < (OSD_BAR_Y + 4U) || y >= (OSD_BAR_Y + 16U))
    {
        for (uint32_t i = 0U; i < 160U; i++)
        {
            uint32_t w = __REV16(*p32);
            *p32++ = __REV16((w >> 1) & 0x7BEF7BEFUL);
        }
        return;
    }

    const uint8_t *row = s_osd_bar_buf[y - (OSD_BAR_Y + 4U)];
    for (uint32_t i = 0U; i < 160U; i++)
    {
        uint8_t b = row[i];
        if (__builtin_expect(b == 0U, 1))
        {
            uint32_t w = __REV16(*p32);
            *p32++ = __REV16((w >> 1) & 0x7BEF7BEFUL);
        }
        else
        {
            uint32_t w  = __REV16(*p32);
            uint8_t  c0 = (uint8_t)(b & 0x0FU);
            uint8_t  c1 = (uint8_t)(b >> 4);
            uint32_t p0 = (c0 != 0U) ? (uint32_t)s_osd_pal[c0] : ((w >> 1) & 0x7BEFUL);
            uint32_t p1 = (c1 != 0U) ? (uint32_t)s_osd_pal[c1] : ((w >> 17) & 0x7BEFUL);
            *p32++ = __REV16(p0 | (p1 << 16));
        }
    }
}

static uint32_t u32_isqrt(uint32_t x)
{
    uint32_t res = 0UL;
    uint32_t bit = 1UL << 30;
    while (bit > x) bit >>= 2;
    while (bit != 0UL)
    {
        if (x >= res + bit)
        {
            x   -= res + bit;
            res  = (res >> 1) + bit;
        }
        else
        {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static void vf_vig_rebuild_lut(uint8_t vig_steps, int8_t cx_off, int8_t cy_off)
{
    cx_off = c3m1_lens_clamp_ctr_off(cx_off);
    cy_off = c3m1_lens_clamp_ctr_off(cy_off);
    if (s_vf_vig_lut_val == vig_steps && s_vf_vig_lut_cx == cx_off && s_vf_vig_lut_cy == cy_off) return;
    s_vf_vig_lut_val = vig_steps;
    s_vf_vig_lut_cx  = cx_off;
    s_vf_vig_lut_cy  = cy_off;

    int32_t  cx_vf = 160L + ((int32_t)cx_off / 2L);
    int32_t  cy_vf = 120L + ((int32_t)cy_off / 2L);
    uint32_t m2    = c3m1_lens_m2_vga(cx_off, cy_off);
    uint32_t m_vf2 = m2 >> 2;
    s_vf_vig_cy      = cy_vf;
    s_vf_vig_idx_mul = (4194304UL + (m_vf2 >> 1)) / m_vf2;
    for (uint32_t bx = 0U; bx < 20U; bx++)
    {
        int32_t dx = (int32_t)(bx * 16U + 8U) - cx_vf;
        s_vf_vig_dx2[bx] = (uint16_t)(dx * dx);
    }

    /* Decoupled vignette at farthest corner r=1: k0_dng = (vig_steps / 20) * (m^2 / 160,000) */
    uint64_t k0_q16_max = ((uint64_t)vig_steps * 65536ULL * (uint64_t)m2 + 1600000ULL) / 3200000ULL;
    for (uint32_t i = 0UL; i <= 64UL; i++)
    {
        if (vig_steps == 0U)
        {
            s_vf_vig_lut[i] = 256U;
        }
        else
        {
            /* Linear gain g = 1 + k0_dng*(i/64) in Q16 -> sRGB gain g^(1/2.2) in Q8 via isqrt + Pade(1,1) */
            uint32_t g_q16 = 65536UL + (uint32_t)((k0_q16_max * (uint64_t)i + 32ULL) >> 6);
            uint32_t s_q8  = u32_isqrt(g_q16);
            uint32_t d     = (s_q8 > 256UL) ? (s_q8 - 256UL) : 0UL;
            uint32_t num   = 11UL * 256UL + 5UL * d;
            uint32_t den   = 11UL * 256UL + 6UL * d;
            uint32_t g_srgb = (s_q8 * num + (den >> 1)) / den;
            if (g_srgb < 256UL) g_srgb = 256UL;
            s_vf_vig_lut[i] = (uint16_t)g_srgb;
        }
    }
}

static uint16_t vf_req_max_src_yp(uint16_t yp, const c3m1_lens_warp_t *w)
{
    const int32_t  cx_vf = (int32_t)(w->cx >> 1);
    const int32_t  cy_vf = (int32_t)(w->cy >> 1);
    const int32_t  dy    = (int32_t)yp * 2L - cy_vf;
    const uint32_t dy2   = (uint32_t)(dy * dy);
    const uint32_t inv_m2_vf = w->inv_m2_q31 << 2;
    const int32_t  chk_dx[3] = { -cx_vf, 0L, 320L - cx_vf };
    int32_t req = 0L;

    /* Radial scale is monotonic in r^2: extrema occur at optical center and left/right borders */
    for (uint8_t k = 0U; k < 3U; k++)
    {
        uint32_t d2    = (uint32_t)(chk_dx[k] * chk_dx[k]) + dy2;
        uint32_t r2    = (d2 * inv_m2_vf) >> 15;
        int32_t  s_q16 = w->kr0_q16 + ((w->kr1_q16 * (int32_t)r2) >> 16);
        int32_t  syp   = (((cy_vf << 15) + ((dy * s_q16) >> 1)) + 32768L) >> 16;
        if (syp > req) req = syp;
    }
    if (req < 0L)   req = 0L;
    if (req > 119L) req = 119L;
    return (uint16_t)req;
}

/* Zero-spill Thumb-2 pair-run helpers for vf_warp_row_1x (compiler-invariant GCC 13/15) */
static inline __attribute__((always_inline)) void vf_warp_pairs_g(
    uint32_t **dst32_p, uint16_t **g16_p, const uint16_t *srow,
    int32_t *cx_p, int32_t dsx, uint32_t pairs)
{
    uint32_t *dst = *dst32_p;
    uint16_t *g16 = *g16_p;
    int32_t   cx  = *cx_p;
#if defined(__thumb2__)
    uint32_t n = pairs;
    uint32_t t0, t1, t2, t3;
    __asm__ volatile (
        "1:\n\t"
        "lsr   %[t0], %[cx], #16\n\t"
        "add   %[cx], %[cx], %[dsx]\n\t"
        "ldrh  %[t0], [%[sr], %[t0], lsl #1]\n\t"
        "lsr   %[t1], %[cx], #16\n\t"
        "add   %[cx], %[cx], %[dsx]\n\t"
        "ldrh  %[t1], [%[sr], %[t1], lsl #1]\n\t"
        "ubfx  %[t3], %[t0], #5, #6\n\t"
        "orr   %[t2], %[t0], %[t1], lsl #16\n\t"
        "ubfx  %[t1], %[t1], #5, #6\n\t"
        "rev16 %[t2], %[t2]\n\t"
        "orr   %[t3], %[t3], %[t1], lsl #8\n\t"
        "str   %[t2], [%[dst]], #4\n\t"
        "strh  %[t3], [%[g]], #2\n\t"
        "subs  %[n],  %[n], #1\n\t"
        "bne   1b\n\t"
        : [dst] "+r"(dst), [g] "+r"(g16), [cx] "+l"(cx), [n] "+l"(n),
          [t0] "=&l"(t0), [t1] "=&l"(t1), [t2] "=&l"(t2), [t3] "=&l"(t3)
        : [sr] "l"(srow), [dsx] "r"(dsx)
        : "cc", "memory"
    );
#else
    do
    {
        uint32_t px0 = srow[(uint32_t)cx >> 16]; cx += dsx;
        uint32_t px1 = srow[(uint32_t)cx >> 16]; cx += dsx;
        *dst++ = __REV16(px0 | (px1 << 16));
        *g16++ = (uint16_t)(((px0 >> 5) & 0x3FU) | (((px1 >> 5) & 0x3FU) << 8));
    } while (--pairs != 0U);
#endif
    *dst32_p = dst;
    *g16_p   = g16;
    *cx_p    = cx;
}

static inline __attribute__((always_inline)) void vf_warp_pairs_nog(
    uint32_t **dst32_p, const uint16_t *srow, int32_t *cx_p, int32_t dsx, uint32_t pairs)
{
    uint32_t *dst = *dst32_p;
    int32_t   cx  = *cx_p;
#if defined(__thumb2__)
    uint32_t n = pairs;
    uint32_t t0, t1, t2;
    __asm__ volatile (
        "1:\n\t"
        "lsr   %[t0], %[cx], #16\n\t"
        "add   %[cx], %[cx], %[dsx]\n\t"
        "ldrh  %[t0], [%[sr], %[t0], lsl #1]\n\t"
        "lsr   %[t1], %[cx], #16\n\t"
        "add   %[cx], %[cx], %[dsx]\n\t"
        "ldrh  %[t1], [%[sr], %[t1], lsl #1]\n\t"
        "orr   %[t2], %[t0], %[t1], lsl #16\n\t"
        "rev16 %[t2], %[t2]\n\t"
        "str   %[t2], [%[dst]], #4\n\t"
        "subs  %[n],  %[n], #1\n\t"
        "bne   1b\n\t"
        : [dst] "+r"(dst), [cx] "+l"(cx), [n] "+l"(n),
          [t0] "=&l"(t0), [t1] "=&l"(t1), [t2] "=&l"(t2)
        : [sr] "l"(srow), [dsx] "r"(dsx)
        : "cc", "memory"
    );
#else
    do
    {
        uint32_t px0 = srow[(uint32_t)cx >> 16]; cx += dsx;
        uint32_t px1 = srow[(uint32_t)cx >> 16]; cx += dsx;
        *dst++ = __REV16(px0 | (px1 << 16));
    } while (--pairs != 0U);
#endif
    *dst32_p = dst;
    *cx_p    = cx;
}

static void __attribute__((optimize("O3"), noinline)) vf_warp_split16_g(
    uint32_t *dst32, uint16_t *g16,
    const uint16_t *srow0, const uint16_t *srow1,
    int32_t cx, int32_t dsx, uint32_t sp)
{
    uint32_t n0 = sp >> 1;
    if (n0 != 0U)
    {
        vf_warp_pairs_g(&dst32, &g16, srow0, &cx, dsx, n0);
    }
    if ((sp & 1U) != 0U)
    {
        uint32_t px0 = srow0[(uint32_t)cx >> 16]; cx += dsx;
        uint32_t px1 = srow1[(uint32_t)cx >> 16]; cx += dsx;
        *dst32++ = __REV16(px0 | (px1 << 16));
        *g16++   = (uint16_t)(((px0 >> 5) & 0x3FU) | (((px1 >> 5) & 0x3FU) << 8));
    }
    uint32_t n1 = (16U - sp) >> 1;
    if (n1 != 0U)
    {
        vf_warp_pairs_g(&dst32, &g16, srow1, &cx, dsx, n1);
    }
}

static void __attribute__((optimize("O3"), noinline)) vf_warp_split16_nog(
    uint32_t *dst32,
    const uint16_t *srow0, const uint16_t *srow1,
    int32_t cx, int32_t dsx, uint32_t sp)
{
    uint32_t n0 = sp >> 1;
    if (n0 != 0U)
    {
        vf_warp_pairs_nog(&dst32, srow0, &cx, dsx, n0);
    }
    if ((sp & 1U) != 0U)
    {
        uint32_t px0 = srow0[(uint32_t)cx >> 16]; cx += dsx;
        uint32_t px1 = srow1[(uint32_t)cx >> 16]; cx += dsx;
        *dst32++ = __REV16(px0 | (px1 << 16));
    }
    uint32_t n1 = (16U - sp) >> 1;
    if (n1 != 0U)
    {
        vf_warp_pairs_nog(&dst32, srow1, &cx, dsx, n1);
    }
}

/*
 * Fast 1X row warp (-O3, zero-spill): 20 piecewise-linear 16-pixel spans (<0.04 px err at |kr1|<=0.200)
 * supporting arbitrary optical center (cx, cy) + zero-spill Thumb-2 pair runs
 * for both constant-row (iy0==iy1) and single-crossing (|iy1-iy0|==1) spans.
 */
static void __attribute__((optimize("O3"))) vf_warp_row_1x(uint8_t *dst_line, uint8_t *dst_g,
                                                           const uint16_t *const ring_rows[16],
                                                           uint16_t yp,
                                                           const c3m1_lens_warp_t *w)
{
    const int32_t  cx_vf     = (int32_t)(w->cx >> 1);
    const int32_t  cy_vf     = (int32_t)(w->cy >> 1);
    const int32_t  dy        = (int32_t)yp * 2L - cy_vf;
    const uint32_t dy2       = (uint32_t)(dy * dy);
    const uint32_t inv_m2_vf = w->inv_m2_q31 << 2;
    const int32_t  kr0_q16   = w->kr0_q16;
    const int32_t  kr1_q16   = w->kr1_q16;
    const int32_t  cx_q16    = cx_vf << 16;
    const int32_t  cy_q15    = cy_vf << 15;

    /* Compute 21 knots (x = 0, 16, ..., 320) around optical center (cx_vf, cy_vf) */
    int32_t sx_k[21];
    int32_t sy_k[21];
    #pragma GCC unroll 1
    for (int32_t j = 0; j <= 20; j++)
    {
        int32_t  dx     = j * 16L - cx_vf;
        uint32_t d2     = (uint32_t)(dx * dx) + dy2;
        uint32_t r2_q16 = (d2 * inv_m2_vf) >> 15;
        int32_t  s_q16  = kr0_q16 + ((kr1_q16 * (int32_t)r2_q16) >> 16);
        int32_t  sx     = cx_q16 + dx * s_q16;
        int32_t  syp    = cy_q15 + ((dy * s_q16) >> 1);
        if (sx  < 0L)           sx  = 0L;
        if (sx  > (319L << 16)) sx  = (319L << 16);
        if (syp < 0L)           syp = 0L;
        if (syp > (119L << 16)) syp = (119L << 16);
        sx_k[j] = sx;
        sy_k[j] = syp;
    }

    uint32_t *dst32 = (uint32_t *)dst_line;

    if (dst_g != NULL)
    {
        uint16_t *g16 = (uint16_t *)dst_g;
        #pragma GCC unroll 1
        for (uint32_t k = 0U; k < 20U; k++)
        {
            int32_t  sx0 = sx_k[k];
            int32_t  sy0 = sy_k[k];
            int32_t  dsx = (sx_k[k + 1U] - sx0) >> 4;
            int32_t  dsy = (sy_k[k + 1U] - sy0) >> 4;
            int32_t  cx  = sx0 + 32768L;
            int32_t  cy  = sy0 + 32768L;
            uint32_t iy0 = (uint32_t)cy >> 16;
            uint32_t iy1 = (uint32_t)(cy + dsy * 15L) >> 16;

            if (__builtin_expect(iy0 == iy1, 1))
            {
                vf_warp_pairs_g(&dst32, &g16, ring_rows[iy0 & 15U], &cx, dsx, 8U);
            }
            else if (__builtin_expect(iy1 == iy0 + 1U || iy0 == iy1 + 1U, 1))
            {
                uint32_t sp = 0U;
                int32_t  ct = cy;
                if (((uint32_t)(ct + dsy * 8L) >> 16) == iy0) { ct += dsy * 8L; sp += 8U; }
                if (((uint32_t)(ct + dsy * 4L) >> 16) == iy0) { ct += dsy * 4L; sp += 4U; }
                if (((uint32_t)(ct + dsy * 2L) >> 16) == iy0) { ct += dsy * 2L; sp += 2U; }
                if (((uint32_t)(ct + dsy)      >> 16) == iy0) { sp += 1U; }
                sp++;
                vf_warp_split16_g(dst32, g16, ring_rows[iy0 & 15U], ring_rows[iy1 & 15U], cx, dsx, sp);
                dst32 += 8U;
                g16   += 8U;
            }
            else
            {
                uint32_t i = 8U;
                #pragma GCC unroll 1
                do
                {
                    uint32_t px0 = ring_rows[((uint32_t)cy >> 16) & 15U][(uint32_t)cx >> 16];
                    cx += dsx; cy += dsy;
                    uint32_t px1 = ring_rows[((uint32_t)cy >> 16) & 15U][(uint32_t)cx >> 16];
                    cx += dsx; cy += dsy;
                    *dst32++ = __REV16(px0 | (px1 << 16));
                    *g16++   = (uint16_t)(((px0 >> 5) & 0x3FU) | (((px1 >> 5) & 0x3FU) << 8));
                } while (--i != 0U);
            }
        }
    }
    else
    {
        #pragma GCC unroll 1
        for (uint32_t k = 0U; k < 20U; k++)
        {
            int32_t  sx0 = sx_k[k];
            int32_t  sy0 = sy_k[k];
            int32_t  dsx = (sx_k[k + 1U] - sx0) >> 4;
            int32_t  dsy = (sy_k[k + 1U] - sy0) >> 4;
            int32_t  cx  = sx0 + 32768L;
            int32_t  cy  = sy0 + 32768L;
            uint32_t iy0 = (uint32_t)cy >> 16;
            uint32_t iy1 = (uint32_t)(cy + dsy * 15L) >> 16;

            if (__builtin_expect(iy0 == iy1, 1))
            {
                vf_warp_pairs_nog(&dst32, ring_rows[iy0 & 15U], &cx, dsx, 8U);
            }
            else if (__builtin_expect(iy1 == iy0 + 1U || iy0 == iy1 + 1U, 1))
            {
                uint32_t sp = 0U;
                int32_t  ct = cy;
                if (((uint32_t)(ct + dsy * 8L) >> 16) == iy0) { ct += dsy * 8L; sp += 8U; }
                if (((uint32_t)(ct + dsy * 4L) >> 16) == iy0) { ct += dsy * 4L; sp += 4U; }
                if (((uint32_t)(ct + dsy * 2L) >> 16) == iy0) { ct += dsy * 2L; sp += 2U; }
                if (((uint32_t)(ct + dsy)      >> 16) == iy0) { sp += 1U; }
                sp++;
                vf_warp_split16_nog(dst32, ring_rows[iy0 & 15U], ring_rows[iy1 & 15U], cx, dsx, sp);
                dst32 += 8U;
            }
            else
            {
                uint32_t i = 8U;
                #pragma GCC unroll 1
                do
                {
                    uint32_t px0 = ring_rows[((uint32_t)cy >> 16) & 15U][(uint32_t)cx >> 16];
                    cx += dsx; cy += dsy;
                    uint32_t px1 = ring_rows[((uint32_t)cy >> 16) & 15U][(uint32_t)cx >> 16];
                    cx += dsx; cy += dsy;
                    *dst32++ = __REV16(px0 | (px1 << 16));
                } while (--i != 0U);
            }
        }
    }
}

/* Fast Thumb-2 LDRD/STRD 32-bit SWAR 50/50 average on big-endian RGB565 rows (8 px/iter, ~2.9 ms / 110 rows) */
static void __attribute__((optimize("O3"))) vf_avg_row_be(uint8_t *__restrict dst,
                                                          const uint8_t *__restrict row0,
                                                          const uint8_t *__restrict row1)
{
#if defined(__thumb2__)
    uint32_t *d = (uint32_t *)dst;
    const uint32_t *a = (const uint32_t *)row0;
    const uint32_t *b = (const uint32_t *)row1;
    uint32_t n = 40U; /* 40 x 4 words = 160 words = 320 pixels */
    const uint32_t mask = 0x7BEF7BEFUL;
    uint32_t a0, a1, b0, b1, t;

    __asm__ volatile (
        "1:\n\t"
        "ldrd  %[a0], %[a1], [%[a]], #8\n\t"
        "ldrd  %[b0], %[b1], [%[b]], #8\n\t"
        "rev16 %[a0], %[a0]\n\t"
        "rev16 %[b0], %[b0]\n\t"
        "eor   %[t],  %[a0], %[b0]\n\t"
        "and   %[a0], %[a0], %[b0]\n\t"
        "and   %[t],  %[m],  %[t], lsr #1\n\t"
        "add   %[a0], %[a0], %[t]\n\t"
        "rev16 %[a0], %[a0]\n\t"
        "rev16 %[a1], %[a1]\n\t"
        "rev16 %[b1], %[b1]\n\t"
        "eor   %[t],  %[a1], %[b1]\n\t"
        "and   %[a1], %[a1], %[b1]\n\t"
        "and   %[t],  %[m],  %[t], lsr #1\n\t"
        "add   %[a1], %[a1], %[t]\n\t"
        "rev16 %[a1], %[a1]\n\t"
        "strd  %[a0], %[a1], [%[d]], #8\n\t"
        "ldrd  %[a0], %[a1], [%[a]], #8\n\t"
        "ldrd  %[b0], %[b1], [%[b]], #8\n\t"
        "rev16 %[a0], %[a0]\n\t"
        "rev16 %[b0], %[b0]\n\t"
        "eor   %[t],  %[a0], %[b0]\n\t"
        "and   %[a0], %[a0], %[b0]\n\t"
        "and   %[t],  %[m],  %[t], lsr #1\n\t"
        "add   %[a0], %[a0], %[t]\n\t"
        "rev16 %[a0], %[a0]\n\t"
        "rev16 %[a1], %[a1]\n\t"
        "rev16 %[b1], %[b1]\n\t"
        "eor   %[t],  %[a1], %[b1]\n\t"
        "and   %[a1], %[a1], %[b1]\n\t"
        "and   %[t],  %[m],  %[t], lsr #1\n\t"
        "add   %[a1], %[a1], %[t]\n\t"
        "rev16 %[a1], %[a1]\n\t"
        "strd  %[a0], %[a1], [%[d]], #8\n\t"
        "subs  %[n],  %[n],  #1\n\t"
        "bne   1b\n\t"
        : [d] "+r"(d), [a] "+r"(a), [b] "+r"(b), [n] "+r"(n),
          [a0] "=&r"(a0), [a1] "=&r"(a1), [b0] "=&r"(b0), [b1] "=&r"(b1), [t] "=&r"(t)
        : [m] "r"(mask)
        : "cc", "memory"
    );
#else
    uint32_t       *d32 = (uint32_t *)dst;
    const uint32_t *a32 = (const uint32_t *)row0;
    const uint32_t *b32 = (const uint32_t *)row1;
    uint32_t        n   = 80U;

    do
    {
        uint32_t a0 = __REV16(a32[0]);
        uint32_t b0 = __REV16(b32[0]);
        uint32_t a1 = __REV16(a32[1]);
        uint32_t b1 = __REV16(b32[1]);
        uint32_t m0 = (a0 & b0) + (((a0 ^ b0) & 0xF7DEF7DEUL) >> 1);
        uint32_t m1 = (a1 & b1) + (((a1 ^ b1) & 0xF7DEF7DEUL) >> 1);
        d32[0] = __REV16(m0);
        d32[1] = __REV16(m1);
        a32 += 2U;
        b32 += 2U;
        d32 += 2U;
    } while (--n != 0U);
#endif
}

static void __attribute__((optimize("O2"))) vf_prefetch_src_pairs(
    uint8_t *vf_ring, uint16_t req, uint16_t pair_cnt, uint16_t *next_src_yp,
    uint8_t vf_vig, uint8_t center_weight,
    uint32_t *wb_sum_r, uint32_t *wb_sum_g, uint32_t *wb_sum_b, uint32_t *wb_cnt,
    uint32_t *ae_sum_g, uint32_t *ae_cnt, uint32_t *hi_cnt,
    uint16_t lin_bins[16], uint32_t *lin_total)
{
    uint16_t s = *next_src_yp;
    while (s <= req && s < pair_cnt)
    {
        uint8_t *dst_src = vf_ring + (uint32_t)(s & 15U) * 640UL;
        fifo_read_r_320(s_raw_row_buf);
        fifo_skip_4();
        if ((s & 7U) == 0U)
        {
            uint8_t in_center_y = (s >= 30U && s < 90U) ? 1U : 0U;
            raw_demosaic_320_sampled(s_raw_row_buf, dst_src, NULL, 1U,
                                     (vf_vig > 0U) ? (int16_t)s : -1,
                                     in_center_y, center_weight,
                                     wb_sum_r, wb_sum_g, wb_sum_b, wb_cnt,
                                     ae_sum_g, ae_cnt, hi_cnt,
                                     lin_bins, lin_total);
        }
        else if (vf_vig > 0U)
        {
            raw_demosaic_320_to_ring_vig(s_raw_row_buf, dst_src, s);
        }
        else
        {
            raw_demosaic_320_to_ring(s_raw_row_buf, dst_src, s);
        }
        fifo_skip_4();
        if (s + 1U < pair_cnt)
        {
            fifo_skip_bytes(2UL * 644UL);
        }
        s++;
    }
    *next_src_yp = s;
}

static inline void vsync_reset_idle(void)
{
    __disable_irq();
    OV7725_WEN(0);
    g_vsync_state = 0U;
    __enable_irq();
}

static uint8_t wait_vsync_state(uint8_t target, uint32_t timeout_ms)
{
    uint32_t t0 = HAL_GetTick();
    while (g_vsync_state != target)
    {
        if ((HAL_GetTick() - t0) >= timeout_ms)
        {
            __disable_irq();
            OV7725_WEN(0);
            g_vsync_state = 0U;
            __enable_irq();
            return 0U;
        }
    }
    return 1U;
}

typedef struct
{
    uint32_t wb_sum_r, wb_sum_g, wb_sum_b, wb_cnt;
    uint32_t ae_sum_g, ae_cnt, hi_cnt, lin_total;
    uint16_t lin_bins[16];
    uint32_t hist_clip, hist_samples;
    uint32_t mp_e_high, mp_e_low;
    uint32_t mp_q_sum[4];
    uint16_t mp_q_cnt[4];
    uint8_t  mp_hist_g[2][MP_HIST_W]; /* Rolling yp-2 center strip (x=120..199) for vertical macro span */
    uint8_t  mp_hist_cnt;
    uint8_t  mp_max_grad;             /* Peak single-pixel noise-gated gradient inside microprism spot */
    uint16_t peak_col;
    uint8_t  focus_aid;
    uint8_t  keep_wind_box;
    uint8_t  hist_en;
    uint8_t  grid_en;
    uint8_t  dbg_en;
    uint8_t  center_weight;
} vf_frame_ctx_t;

/* Multi-scale contrast accumulator inside center microprism spot (S or L, 0 soft-float) */
static void __attribute__((optimize("O3"))) vf_microprism_accum_pair(vf_frame_ctx_t *ctx,
                                                                     uint16_t yp,
                                                                     const uint8_t *cur_g,
                                                                     const uint8_t *prev_g,
                                                                     const vf_mp_geom_t *geom)
{
    if (yp < geom->yp_min || yp > geom->yp_max)
    {
        return;
    }

    uint16_t y0 = (uint16_t)(yp * 2U);
    uint16_t dy = (y0 >= MP_CY) ? (uint16_t)(y0 - MP_CY) : (uint16_t)(MP_CY - y0);
    if (dy > geom->r_in)
    {
        return;
    }

    uint16_t rx = geom->in_rx[dy];
    if (rx < 2U)
    {
        memcpy(ctx->mp_hist_g[yp & 1U], &cur_g[MP_HIST_X0], MP_HIST_W);
        if (ctx->mp_hist_cnt < 2U) ctx->mp_hist_cnt++;
        return;
    }

    /* ISO-adaptive G6 (0..63) noise deadzone to reject high-ISO grain */
    int32_t dz = 1;
    if (g_lut_last_gain_x >= 16U)      dz = 4;
    else if (g_lut_last_gain_x >= 7U)  dz = 3;
    else if (g_lut_last_gain_x >= 3U)  dz = 2;

    const uint8_t  has_prev2 = (ctx->mp_hist_cnt >= 2U) ? 1U : 0U;
    const uint8_t *prev2_g   = ctx->mp_hist_g[yp & 1U];
    const uint8_t  q_row_bit = (y0 >= MP_CY) ? 2U : 0U;
    const uint16_t x_start   = (uint16_t)(MP_CX_L - rx);
    const uint16_t x_end     = (uint16_t)(MP_CX_R + rx);

    uint32_t eh = 0UL;
    uint32_t el = 0UL;
    uint8_t  mg = ctx->mp_max_grad;
    for (uint16_t x = x_start; x <= x_end; x++)
    {
        int32_t g0 = (int32_t)cur_g[x];
        uint8_t qi = (uint8_t)(q_row_bit | ((x >= MP_CX_R) ? 1U : 0U));
        ctx->mp_q_sum[qi] += (uint32_t)g0;
        ctx->mp_q_cnt[qi]++;

        int32_t dh = vf_iabs32((int32_t)cur_g[x + 1U] - g0) - dz;
        if (dh > 0)
        {
            eh += (uint32_t)(dh * dh);
            if ((uint32_t)dh > (uint32_t)mg) mg = (uint8_t)dh;
        }

        if (yp > geom->yp_min)
        {
            int32_t dv = vf_iabs32(g0 - (int32_t)prev_g[x]) - dz;
            if (dv > 0)
            {
                eh += (uint32_t)(dv * dv);
                if ((uint32_t)dv > (uint32_t)mg) mg = (uint8_t)dv;
            }
        }

        int32_t dlh = vf_iabs32((int32_t)cur_g[x + 4U] - (int32_t)cur_g[x - 4U]) - dz;
        if (dlh > 0) el += (uint32_t)(dlh * dlh);

        if (has_prev2)
        {
            int32_t dlv = vf_iabs32(g0 - (int32_t)prev2_g[x - MP_HIST_X0]) - dz;
            if (dlv > 0) el += (uint32_t)(dlv * dlv);
        }
    }

    ctx->mp_e_high  += eh;
    ctx->mp_e_low   += el;
    ctx->mp_max_grad = mg;

    memcpy(ctx->mp_hist_g[yp & 1U], &cur_g[MP_HIST_X0], MP_HIST_W);
    if (ctx->mp_hist_cnt < 2U) ctx->mp_hist_cnt++;
}

static void vf_microprism_commit_frame(const vf_frame_ctx_t *ctx, uint32_t now_tick)
{
    if ((s_mp_state.last_tick != 0UL && (now_tick - s_mp_state.last_tick) > 400UL) ||
        s_mp_state.last_aid != ctx->focus_aid)
    {
        vf_microprism_reset();
    }
    s_mp_state.last_tick   = now_tick;
    s_mp_state.last_aid    = ctx->focus_aid;
    s_mp_state.frame_phase ^= 1U;

    /* 4-quadrant mean G6 scene-change / recomposition detector + sampled area count */
    uint8_t  q_new[4] = { 0U, 0U, 0U, 0U };
    uint32_t q_diff   = 0UL;
    uint32_t pix_cnt  = 0UL;
    for (uint8_t i = 0U; i < 4U; i++)
    {
        pix_cnt += (uint32_t)ctx->mp_q_cnt[i];
        if (ctx->mp_q_cnt[i] > 0U)
        {
            q_new[i] = (uint8_t)((ctx->mp_q_sum[i] + (uint32_t)(ctx->mp_q_cnt[i] >> 1)) / ctx->mp_q_cnt[i]);
        }
        if (s_mp_state.quad_valid)
        {
            q_diff += (uint32_t)vf_iabs32((int32_t)q_new[i] - (int32_t)s_mp_state.quad_luma[i]);
        }
    }

    /* Area-normalized flat / untextured target guard (identical feel for PRISM S and PRISM L) */
    if (pix_cnt == 0UL || ctx->mp_e_low < pix_cnt)
    {
        for (uint8_t i = 0U; i < 4U; i++) s_mp_state.quad_luma[i] = q_new[i];
        s_mp_state.quad_valid  = 1U;
        s_mp_state.s_smooth    = 0U;
        s_mp_state.s_peak      = 0U;
        s_mp_state.defocus_lvl = 0U;
        s_mp_state.locked      = 0U;
        s_mp_state.lock_pulse  = 0U;
        return;
    }

    /* Area-, contrast- & exposure-invariant sharpness ratio S = (E_high * 1024) / (E_low + pix_cnt/2) */
    uint32_t eh   = ctx->mp_e_high;
    uint32_t el   = ctx->mp_e_low;
    uint32_t damp = (pix_cnt >> 1);
    if (damp < 128UL) damp = 128UL;
    while (eh > 0x003FFFFFUL)
    {
        eh   >>= 1;
        el   >>= 1;
        damp >>= 1;
    }
    uint32_t s_cur32 = (eh * 1024UL) / (el + damp);
    if (s_cur32 > 1024UL) s_cur32 = 1024UL;
    uint16_t s_cur = (uint16_t)s_cur32;

    const uint8_t was_locked = s_mp_state.locked;
    uint8_t       reanchored = 0U;

    if (!s_mp_state.quad_valid || q_diff >= 18UL || s_mp_state.s_peak == 0U)
    {
        /* Recomposition or first textured frame: re-anchor tracker (never trigger lock snap gleam) */
        reanchored = 1U;
        for (uint8_t i = 0U; i < 4U; i++) s_mp_state.quad_luma[i] = q_new[i];
        s_mp_state.quad_valid = 1U;
        s_mp_state.s_smooth   = s_cur;
        s_mp_state.s_peak     = s_cur;
        s_mp_state.peak_tick  = now_tick;
    }
    else
    {
        for (uint8_t i = 0U; i < 4U; i++)
        {
            s_mp_state.quad_luma[i] = (uint8_t)(((uint16_t)s_mp_state.quad_luma[i] * 3U + q_new[i] + 2U) >> 2);
        }
        s_mp_state.s_smooth = (uint16_t)((s_mp_state.s_smooth + s_cur + 1U) >> 1);
        if (s_mp_state.s_smooth >= s_mp_state.s_peak)
        {
            s_mp_state.s_peak    = s_mp_state.s_smooth;
            s_mp_state.peak_tick = now_tick;
        }
        else if ((now_tick - s_mp_state.peak_tick) > 2500UL)
        {
            /* Gentle peak decay after 2.5s idle off-peak to avoid stale peak lock-out */
            uint16_t step = (uint16_t)((s_mp_state.s_peak - s_mp_state.s_smooth + 15U) >> 4);
            if (step < 1U) step = 1U;
            s_mp_state.s_peak = (uint16_t)(s_mp_state.s_peak - step);
        }
    }

    /* Anchor 1: relative ratio vs tracked focus peak (Q8: 0..256) */
    uint32_t rel_q8  = (s_mp_state.s_peak > 0U)
                     ? (((uint32_t)s_mp_state.s_smooth * 256UL) / (uint32_t)s_mp_state.s_peak)
                     : 256UL;
    uint8_t  def_rel = 0U;
    if (rel_q8 <= 128UL)      def_rel = 16U;
    else if (rel_q8 < 230UL)  def_rel = (uint8_t)(((230UL - rel_q8) * 16UL + 51UL) / 102UL);

    /* Anchor 2: cold-start absolute blur floor (sharpness ratio + peak 1px gradient guard) */
    uint8_t def_abs = 0U;
    if (s_mp_state.s_smooth <= 14U)      def_abs = 14U;
    else if (s_mp_state.s_smooth < 44U)  def_abs = (uint8_t)(((44U - s_mp_state.s_smooth) * 14U + 15U) / 30U);

    uint8_t def_grad = 0U;
    if (ctx->mp_max_grad <= 2U)          def_grad = 12U;
    else if (ctx->mp_max_grad < 8U)      def_grad = (uint8_t)(((8U - ctx->mp_max_grad) * 12U + 3U) / 6U);
    if (def_grad > def_abs)              def_abs = def_grad;

    uint8_t defocus = (def_rel > def_abs) ? def_rel : def_abs;

    /* Hysteresis around focus-lock transition; lock_pulse fires only on steady-scene convergence */
    if (reanchored)
    {
        s_mp_state.lock_pulse  = 0U;
        s_mp_state.locked      = (defocus == 0U) ? 1U : 0U;
        s_mp_state.defocus_lvl = defocus;
    }
    else if (!was_locked)
    {
        if (defocus == 0U)
        {
            s_mp_state.locked      = 1U;
            s_mp_state.lock_pulse  = 6U; /* ~0.4 s luminous outer-ring snap cue */
            s_mp_state.defocus_lvl = 0U;
        }
        else
        {
            s_mp_state.defocus_lvl = defocus;
        }
    }
    else
    {
        if (defocus >= 3U)
        {
            s_mp_state.locked      = 0U;
            s_mp_state.lock_pulse  = 0U;
            s_mp_state.defocus_lvl = defocus;
        }
        else
        {
            s_mp_state.defocus_lvl = 0U;
            if (s_mp_state.lock_pulse > 0U)
            {
                s_mp_state.lock_pulse--;
            }
        }
    }
}

static inline uint8_t vf_poll_shutter_abort(uint8_t keep_wind_box)
{
    if (!keep_wind_box && key_is_shot_pressed())
    {
        uint8_t se = key_poll_events();
        g_pending_btn_evts |= se;
        if (se & BTN_EVT_SHOT)
        {
            __disable_irq();
            if (g_vsync_state == 2U)
            {
                g_vsync_state = 0U;
            }
            __enable_irq();
            lcd_dma_wait();
            return 1U;
        }
    }
    return 0U;
}

static uint8_t __attribute__((noinline, optimize("O2"))) vf_render_1x_aa(
    vf_frame_ctx_t *ctx, uint8_t *scratch, uint8_t *vf_ring, const uint16_t *const *vf_ring_rows,
    uint16_t *next_src_yp, const c3m1_lens_warp_t *vf_warp, uint8_t vf_vig)
{
    const uint16_t pair_cnt      = VIEWFINDER_HEIGHT / 2U;
    const uint8_t  keep_wind_box = ctx->keep_wind_box;
    const uint8_t  hist_en       = ctx->hist_en;
    const uint8_t  grid_en       = ctx->grid_en;
    const uint8_t  dbg_en        = ctx->dbg_en;
    const uint8_t  center_weight = ctx->center_weight;
    const uint16_t peak_col      = ctx->peak_col;
    const uint8_t  focus_aid     = ctx->focus_aid;
    const uint8_t  prism_en      = (!keep_wind_box && C3M1_FOCUS_AID_IS_PRISM(focus_aid)) ? 1U : 0U;
    vf_mp_geom_t   mp_geom;
    if (prism_en) vf_mp_get_geom(focus_aid, &mp_geom);
    const uint8_t  is_warped     = (vf_ring != NULL) ? 1U : 0U;

    uint8_t *aa_clean[2] = { scratch + (16UL * 640UL), scratch + (17UL * 640UL) };
    uint8_t *peak_g[3]   = { s_peak_g[0], s_peak_g[1], scratch + (18UL * 640UL) };
    uint8_t *line1       = s_line_buf[1];
    uint8_t  g_prev      = 2U;
    uint8_t  g_cur       = 0U;
    uint8_t  g_next      = 1U;

    /* Produce clean row yp=0 into aa_clean[0] + peak_g[0], then prefetch FIFO for yp=1 */
    if (vf_ring != NULL)
    {
        vf_warp_row_1x(aa_clean[0], peak_g[0], vf_ring_rows, 0U, vf_warp);
        vf_prefetch_src_pairs(vf_ring, vf_req_max_src_yp(1U, vf_warp),
                              pair_cnt, next_src_yp, vf_vig, center_weight,
                              &ctx->wb_sum_r, &ctx->wb_sum_g, &ctx->wb_sum_b, &ctx->wb_cnt,
                              &ctx->ae_sum_g, &ctx->ae_cnt, &ctx->hi_cnt, ctx->lin_bins, &ctx->lin_total);
    }
    else
    {
        raw_demosaic_320_sampled(s_raw_row_buf, aa_clean[0], peak_g[0], 0U,
                                 (vf_vig > 0U) ? 0 : -1,
                                 0U, center_weight,
                                 &ctx->wb_sum_r, &ctx->wb_sum_g, &ctx->wb_sum_b, &ctx->wb_cnt,
                                 &ctx->ae_sum_g, &ctx->ae_cnt, &ctx->hi_cnt,
                                 ctx->lin_bins, &ctx->lin_total);
        fifo_skip_4();
        fifo_skip_bytes(2UL * 644UL);
        fifo_read_r_320(s_raw_row_buf);
        fifo_skip_4();
    }
    if (hist_en)
    {
        vf_hist_sample_row(aa_clean[0], s_hist_bins, &ctx->hist_clip, &ctx->hist_samples);
    }

    for (uint16_t yp = 0U; yp < pair_cnt; yp++)
    {
        uint16_t y0         = (uint16_t)(yp * 2U);
        uint16_t y1         = (uint16_t)(y0 + 1U);
        uint8_t *cur_clean  = aa_clean[yp & 1U];
        uint8_t *next_clean = aa_clean[(yp ^ 1U) & 1U];

        uint8_t in_top_hud = (y0 >= TOP_HUD_Y0 && y1 <= TOP_HUD_Y1) ? 1U : 0U;
        uint8_t in_hist    = (hist_en && y0 >= HIST_Y0 && y1 <= HIST_Y1) ? 1U : 0U;
        uint8_t in_dbg     = (dbg_en  && y0 >= DBG_Y0  && y1 <= DBG_Y1)  ? 1U : 0U;
        uint8_t need_hgrid = (grid_en && (y1 == 79U || y1 == 159U)) ? 1U : 0U;
        uint8_t need_ch    = (center_weight && (y1 == 61U || y1 == 119U || y1 == 179U)) ? 1U : 0U;
        uint8_t in_wind    = (keep_wind_box && y1 >= PROMPT_BOX_Y0 && y0 <= PROMPT_BOX_Y1) ? 1U : 0U;

        /* Step A (runs IN PARALLEL with prev y1 DMA in line1): produce clean row yp+1 into next_clean */
        if (yp + 1U < pair_cnt)
        {
            uint16_t nyp = (uint16_t)(yp + 1U);
            if (vf_ring != NULL)
            {
                vf_warp_row_1x(next_clean, ((uint16_t)(nyp * 2U) <= OSD_BAR_Y) ? peak_g[g_next] : NULL,
                               vf_ring_rows, nyp, vf_warp);
            }
            else
            {
                if ((nyp & 7U) == 0U)
                {
                    uint8_t in_center_y = (nyp >= 30U && nyp < 90U) ? 1U : 0U;
                    raw_demosaic_320_sampled(s_raw_row_buf, next_clean, peak_g[g_next], 0U,
                                             (vf_vig > 0U) ? (int16_t)nyp : -1,
                                             in_center_y, center_weight,
                                             &ctx->wb_sum_r, &ctx->wb_sum_g, &ctx->wb_sum_b, &ctx->wb_cnt,
                                             &ctx->ae_sum_g, &ctx->ae_cnt, &ctx->hi_cnt,
                                             ctx->lin_bins, &ctx->lin_total);
                }
                else if (vf_vig > 0U)
                {
                    raw_demosaic_320_to_buf_vig(s_raw_row_buf, next_clean, peak_g[g_next], nyp);
                }
                else
                {
                    raw_demosaic_320_to_buf(s_raw_row_buf, next_clean, peak_g[g_next], nyp);
                }
                fifo_skip_4();
            }
            if (hist_en && (nyp & 7U) == 0U)
            {
                vf_hist_sample_row(next_clean, s_hist_bins, &ctx->hist_clip, &ctx->hist_samples);
            }
        }

        /* Blend y1 into line1 BEFORE cur_clean is overlaid in-place (prev y1 DMA already finished) */
        lcd_dma_wait();
        if ((yp + 1U) < pair_cnt)
        {
            vf_avg_row_be(line1, cur_clean, next_clean);
        }
        else
        {
            memcpy(line1, cur_clean, 640U);
        }

        /* Overlay y0 IN-PLACE on cur_clean (ZERO memcpy!) and launch y0 DMA directly from cur_clean */
        if (y0 < OSD_BAR_Y)
        {
            if (focus_aid == C3M1_FOCUS_AID_PEAKING)
            {
                const uint8_t *ng = ((yp + 1U) < pair_cnt) ? peak_g[g_next] : NULL;
                vf_apply_focus_peaking(cur_clean, line1, peak_g[g_cur], peak_g[g_prev], ng,
                                       (yp > 0U) ? 1U : 0U, 0U, is_warped, peak_col);
            }
            else if (prism_en)
            {
                vf_microprism_accum_pair(ctx, yp, peak_g[g_cur], peak_g[g_prev], &mp_geom);
                if (y0 >= mp_geom.y0 && y0 <= mp_geom.y1)
                {
                    vf_overlay_microprism_row(cur_clean, y0, peak_g[g_cur], &mp_geom);
                }
            }
            if (grid_en)       vf_overlay_grid_v(cur_clean);
            if (center_weight) vf_overlay_center_v(cur_clean, y0);
            if (in_top_hud)    vf_overlay_top_hud_row(cur_clean, y0);
            if (in_hist)       vf_overlay_hist_row(cur_clean, y0);
            if (in_dbg)        vf_overlay_dbg_row(cur_clean, y0);
        }
        else
        {
            if (grid_en)       vf_overlay_grid_v(cur_clean);
            vf_overlay_osd_row(cur_clean, y0);
        }

        if (in_wind)
        {
            if (y0 >= PROMPT_BOX_Y0 && y0 <= PROMPT_BOX_Y1)
            {
                lcd_send_wind_strips(cur_clean, y0);
            }
            else
            {
                lcd_dma_send(cur_clean, 640U);
                lcd_dma_wait();
            }
        }
        else
        {
            lcd_dma_send(cur_clean, 640U);
        }

        /* Step B (runs IN PARALLEL with y0 DMA in cur_clean): y1 overlays + FIFO prefetch for yp+2 */
        if (y0 < OSD_BAR_Y)
        {
            if (prism_en && y1 >= mp_geom.y0 && y1 <= mp_geom.y1)
            {
                vf_overlay_microprism_row(line1, y1, peak_g[g_cur], &mp_geom);
            }
            if (grid_en)       vf_overlay_grid_v(line1);
            if (need_hgrid)    vf_overlay_grid_h(line1);
            if (center_weight) vf_overlay_center_v(line1, y1);
            if (need_ch)       vf_overlay_center_h(line1, y1);
            if (in_top_hud)    vf_overlay_top_hud_row(line1, y1);
            if (in_hist)       vf_overlay_hist_row(line1, y1);
            if (in_dbg)        vf_overlay_dbg_row(line1, y1);
        }
        else
        {
            if (grid_en)       vf_overlay_grid_v(line1);
            vf_overlay_osd_row(line1, y1);
        }

        if ((yp + 2U) < pair_cnt)
        {
            if (vf_ring != NULL)
            {
                vf_prefetch_src_pairs(vf_ring,
                                      vf_req_max_src_yp((uint16_t)(yp + 2U), vf_warp),
                                      pair_cnt, next_src_yp, vf_vig, center_weight,
                                      &ctx->wb_sum_r, &ctx->wb_sum_g, &ctx->wb_sum_b, &ctx->wb_cnt,
                                      &ctx->ae_sum_g, &ctx->ae_cnt, &ctx->hi_cnt, ctx->lin_bins, &ctx->lin_total);
            }
            else
            {
                fifo_skip_bytes(2UL * 644UL);
                fifo_read_r_320(s_raw_row_buf);
                fifo_skip_4();
            }
        }

        if (in_wind)
        {
            if (y1 >= PROMPT_BOX_Y0 && y1 <= PROMPT_BOX_Y1)
            {
                lcd_send_wind_strips(line1, y1);
            }
            else
            {
                lcd_dma_wait();
                lcd_set_window(0, y1, 320, VIEWFINDER_HEIGHT - y1);
                lcd_write_ram_prepare();
                lcd_dma_send(line1, 640U);
            }
        }
        else
        {
            lcd_dma_send(line1, 640U);
        }

        /* Rotate 3-slot peaking G6 indices (zero modulo) */
        g_prev = g_cur;
        g_cur  = g_next;
        g_next = (g_next == 2U) ? 0U : (uint8_t)(g_next + 1U);

        if ((yp & 3U) == 3U && vf_poll_shutter_abort(keep_wind_box))
        {
            return 0U;
        }
        if ((yp & 15U) == 15U)
        {
            g_pending_btn_evts |= key_poll_events();
            (void)key_read_shutter_dial();
        }
    }
    lcd_dma_wait();
    return 1U;
}

static uint8_t __attribute__((noinline, optimize("O2"))) vf_render_1x_raw(
    vf_frame_ctx_t *ctx, uint8_t *vf_ring, const uint16_t *const *vf_ring_rows,
    uint16_t *next_src_yp, const c3m1_lens_warp_t *vf_warp, uint8_t vf_vig)
{
    const uint16_t pair_cnt      = VIEWFINDER_HEIGHT / 2U;
    const uint8_t  keep_wind_box = ctx->keep_wind_box;
    const uint8_t  hist_en       = ctx->hist_en;
    const uint8_t  grid_en       = ctx->grid_en;
    const uint8_t  dbg_en        = ctx->dbg_en;
    const uint8_t  center_weight = ctx->center_weight;
    const uint16_t peak_col      = ctx->peak_col;
    const uint8_t  focus_aid     = ctx->focus_aid;
    const uint8_t  prism_en      = (!keep_wind_box && C3M1_FOCUS_AID_IS_PRISM(focus_aid)) ? 1U : 0U;
    vf_mp_geom_t   mp_geom;
    if (prism_en) vf_mp_get_geom(focus_aid, &mp_geom);
    const uint8_t  is_warped     = (vf_ring != NULL) ? 1U : 0U;
    uint8_t        buf_idx       = 0U;

    for (uint16_t yp = 0U; yp < pair_cnt; yp++)
    {
        uint16_t y0 = (uint16_t)(yp * 2U);
        uint16_t y1 = (uint16_t)(y0 + 1U);
        uint8_t *cur_line = s_line_buf[buf_idx];

        uint8_t *cur_g  = s_peak_g[yp & 1U];
        uint8_t *prev_g = s_peak_g[(yp ^ 1U) & 1U];

        if (vf_ring != NULL)
        {
            vf_warp_row_1x(cur_line, (y0 < OSD_BAR_Y) ? cur_g : NULL,
                           vf_ring_rows, yp, vf_warp);
            if (hist_en && (yp & 7U) == 0U)
            {
                vf_hist_sample_row(cur_line, s_hist_bins, &ctx->hist_clip, &ctx->hist_samples);
            }
        }
        else
        {
            if ((yp & 7U) == 0U)
            {
                uint8_t in_center_y = (yp >= 30U && yp < 90U) ? 1U : 0U;
                raw_demosaic_320_sampled(s_raw_row_buf, cur_line, cur_g, 0U,
                                         (vf_vig > 0U) ? (int16_t)yp : -1,
                                         in_center_y, center_weight,
                                         &ctx->wb_sum_r, &ctx->wb_sum_g, &ctx->wb_sum_b, &ctx->wb_cnt,
                                         &ctx->ae_sum_g, &ctx->ae_cnt, &ctx->hi_cnt,
                                         ctx->lin_bins, &ctx->lin_total);
            }
            else if (vf_vig > 0U)
            {
                raw_demosaic_320_to_buf_vig(s_raw_row_buf, cur_line, cur_g, yp);
            }
            else
            {
                raw_demosaic_320_to_buf(s_raw_row_buf, cur_line, cur_g, yp);
            }
            fifo_skip_4();
            if (hist_en && (yp & 7U) == 0U)
            {
                vf_hist_sample_row(cur_line, s_hist_bins, &ctx->hist_clip, &ctx->hist_samples);
            }
        }

        if (y0 < OSD_BAR_Y)
        {
            if (focus_aid == C3M1_FOCUS_AID_PEAKING)
            {
                vf_apply_focus_peaking(cur_line, NULL, cur_g, prev_g, NULL,
                                       (yp > 0U) ? 1U : 0U, 0U, is_warped, peak_col);
            }
            else if (prism_en)
            {
                vf_microprism_accum_pair(ctx, yp, cur_g, prev_g, &mp_geom);
            }
            if (grid_en)       vf_overlay_grid_v(cur_line);
            if (center_weight && !prism_en) vf_overlay_center_v(cur_line, y0);
        }

        if (y0 >= OSD_BAR_Y)
        {
            uint8_t *alt_line = s_line_buf[buf_idx ^ 1U];
            if (grid_en) vf_overlay_grid_v(cur_line);
            lcd_dma_wait();
            memcpy(alt_line, cur_line, 640U);
            vf_overlay_osd_row(cur_line, y0);
            lcd_dma_send(cur_line, 640U);
            vf_overlay_osd_row(alt_line, y1);
            if (yp + 1U < pair_cnt)
            {
                if (vf_ring != NULL)
                {
                    vf_prefetch_src_pairs(vf_ring,
                                          vf_req_max_src_yp((uint16_t)(yp + 1U), vf_warp),
                                          pair_cnt, next_src_yp, vf_vig, center_weight,
                                          &ctx->wb_sum_r, &ctx->wb_sum_g, &ctx->wb_sum_b, &ctx->wb_cnt,
                                          &ctx->ae_sum_g, &ctx->ae_cnt, &ctx->hi_cnt, ctx->lin_bins, &ctx->lin_total);
                }
                else
                {
                    fifo_skip_bytes(2UL * 644UL);
                    fifo_read_r_320(s_raw_row_buf);
                    fifo_skip_4();
                }
            }
            lcd_dma_send(alt_line, 640U);
        }
        else if (!keep_wind_box || y1 < PROMPT_BOX_Y0 || y0 > PROMPT_BOX_Y1)
        {
            uint8_t in_top_hud = (y0 >= TOP_HUD_Y0 && y1 <= TOP_HUD_Y1) ? 1U : 0U;
            uint8_t in_hist    = (hist_en && y0 >= HIST_Y0 && y1 <= HIST_Y1) ? 1U : 0U;
            uint8_t in_dbg     = (dbg_en  && y0 >= DBG_Y0  && y1 <= DBG_Y1)  ? 1U : 0U;
            uint8_t in_mp      = (prism_en && y1 >= mp_geom.y0 && y0 <= mp_geom.y1) ? 1U : 0U;
            uint8_t need_hgrid = (grid_en && (y1 == 79U || y1 == 159U)) ? 1U : 0U;
            uint8_t need_ch    = (center_weight && (y1 == 61U || y1 == 119U || y1 == 179U)) ? 1U : 0U;
            union {
                uint8_t top[TOP_HUD_W * 2U];
                uint8_t mp[MP_L_STRIP_W * 2U];
            } strip_save;

            if (in_top_hud)
            {
                memcpy(strip_save.top, &cur_line[TOP_HUD_X0 * 2U], sizeof(strip_save.top));
                vf_overlay_top_hud_row(cur_line, y0);
            }
            if (in_mp)
            {
                memcpy(strip_save.mp, &cur_line[mp_geom.x0 * 2U], (size_t)mp_geom.strip_w * 2U);
                if (y0 >= mp_geom.y0 && y0 <= mp_geom.y1)
                {
                    vf_overlay_microprism_row(cur_line, y0, cur_g, &mp_geom);
                }
            }
            if (center_weight && prism_en) vf_overlay_center_v(cur_line, y0);
            if (in_hist) vf_overlay_hist_row(cur_line, y0);
            if (in_dbg)  vf_overlay_dbg_row(cur_line, y0);

            lcd_dma_send(cur_line, 640U);
            if (yp + 1U < pair_cnt)
            {
                if (vf_ring != NULL)
                {
                    vf_prefetch_src_pairs(vf_ring,
                                          vf_req_max_src_yp((uint16_t)(yp + 1U), vf_warp),
                                          pair_cnt, next_src_yp, vf_vig, center_weight,
                                          &ctx->wb_sum_r, &ctx->wb_sum_g, &ctx->wb_sum_b, &ctx->wb_cnt,
                                          &ctx->ae_sum_g, &ctx->ae_cnt, &ctx->hi_cnt, ctx->lin_bins, &ctx->lin_total);
                }
                else
                {
                    fifo_skip_bytes(2UL * 644UL);
                    fifo_read_r_320(s_raw_row_buf);
                    fifo_skip_4();
                }
            }
            if (in_top_hud || in_mp || need_hgrid || need_ch || in_hist || in_dbg)
            {
                lcd_dma_wait();
                if (in_top_hud)
                {
                    memcpy(&cur_line[TOP_HUD_X0 * 2U], strip_save.top, sizeof(strip_save.top));
                    vf_overlay_top_hud_row(cur_line, y1);
                }
                if (in_mp)
                {
                    memcpy(&cur_line[mp_geom.x0 * 2U], strip_save.mp, (size_t)mp_geom.strip_w * 2U);
                    if (y1 >= mp_geom.y0 && y1 <= mp_geom.y1)
                    {
                        vf_overlay_microprism_row(cur_line, y1, cur_g, &mp_geom);
                    }
                    if (center_weight) vf_overlay_center_v(cur_line, y1);
                }
                if (need_hgrid) vf_overlay_grid_h(cur_line);
                if (need_ch)    vf_overlay_center_h(cur_line, y1);
                if (in_hist)    vf_overlay_hist_row(cur_line, y1);
                if (in_dbg)     vf_overlay_dbg_row(cur_line, y1);
            }
            lcd_dma_send(cur_line, 640U);
            buf_idx ^= 1U;
        }
        else
        {
            if (y0 >= PROMPT_BOX_Y0 && y0 <= PROMPT_BOX_Y1)
            {
                lcd_send_wind_strips(cur_line, y0);
            }
            else
            {
                lcd_dma_send(cur_line, 640U);
                lcd_dma_wait();
            }

            if (y1 >= PROMPT_BOX_Y0 && y1 <= PROMPT_BOX_Y1)
            {
                lcd_send_wind_strips(cur_line, y1);
            }
            else
            {
                lcd_dma_wait();
                lcd_set_window(0, y1, 320, VIEWFINDER_HEIGHT - y1);
                lcd_write_ram_prepare();
                lcd_dma_send(cur_line, 640U);
            }

            if (yp + 1U < pair_cnt)
            {
                if (vf_ring != NULL)
                {
                    vf_prefetch_src_pairs(vf_ring,
                                          vf_req_max_src_yp((uint16_t)(yp + 1U), vf_warp),
                                          pair_cnt, next_src_yp, vf_vig, center_weight,
                                          &ctx->wb_sum_r, &ctx->wb_sum_g, &ctx->wb_sum_b, &ctx->wb_cnt,
                                          &ctx->ae_sum_g, &ctx->ae_cnt, &ctx->hi_cnt, ctx->lin_bins, &ctx->lin_total);
                }
                else
                {
                    fifo_skip_bytes(2UL * 644UL);
                    fifo_read_r_320(s_raw_row_buf);
                    fifo_skip_4();
                }
            }
            buf_idx ^= 1U;
        }

        if ((yp & 3U) == 3U && vf_poll_shutter_abort(keep_wind_box))
        {
            return 0U;
        }
        if ((yp & 15U) == 15U)
        {
            g_pending_btn_evts |= key_poll_events();
            (void)key_read_shutter_dial();
        }
    }
    lcd_dma_wait();
    return 1U;
}

static uint8_t __attribute__((noinline, optimize("O2"))) vf_render_4x(vf_frame_ctx_t *ctx)
{
    const uint8_t  keep_wind_box = ctx->keep_wind_box;
    const uint8_t  hist_en       = ctx->hist_en;
    const uint8_t  dbg_en        = ctx->dbg_en;
    const uint8_t  center_weight = ctx->center_weight;
    const uint16_t peak_col      = ctx->peak_col;
    uint8_t        buf_idx       = 0U;

    /* 4X focus magnify: native 1:1 center 320x240 crop (160..479, 120..359), DMA-pipelined */
    uint8_t *row_a = s_raw_row_buf;         /* 322 bytes (4-byte aligned, 324B stride) */
    uint8_t *row_b = s_raw_row_buf + 324U;  /* 322 bytes (4-byte aligned, 324B stride) */

    fifo_skip_bytes(120UL * 644UL + 160UL);
    fifo_read_bytes(row_a, 322U);

    if (!keep_wind_box)
    {
        lcd_set_window(0, 0, 320, VIEWFINDER_HEIGHT);
        lcd_write_ram_prepare();
    }
    else
    {
        lcd_set_window(0, 0, 320, PROMPT_BOX_Y0);
        lcd_write_ram_prepare();
    }

    for (uint16_t y = 0; y < VIEWFINDER_HEIGHT; y++)
    {
        uint8_t *next_buf       = (y & 1U) ? row_a : row_b;
        const uint8_t *even_row = (y & 1U) ? next_buf : row_a;
        const uint8_t *odd_row  = (y & 1U) ? row_b    : next_buf;
        uint8_t *cur_line       = s_line_buf[buf_idx];

        fifo_skip_bytes(322UL);
        fifo_read_bytes(next_buf, 322U);

        if ((y & 7U) == 0U)
        {
            uint16_t bl4[4];
            c3m1_black_level_grbg12(g_lut_last_gain_x, bl4);
            uint16_t bl_g = (uint16_t)(((uint32_t)bl4[0] + bl4[3] + 1UL) >> 1);
            uint16_t bl_r = bl4[1];
            uint16_t bl_b = bl4[2];
            uint32_t span_r = (bl_r < 3584U) ? (4064UL - (uint32_t)bl_r) : 480UL;
            uint32_t span_g = (bl_g < 3584U) ? (4064UL - (uint32_t)bl_g) : 480UL;
            uint32_t span_b = (bl_b < 3584U) ? (4064UL - (uint32_t)bl_b) : 480UL;
            uint32_t norm_r = (4064UL * 256UL + (span_r >> 1)) / span_r;
            uint32_t norm_g = (4064UL * 256UL + (span_g >> 1)) / span_g;
            uint32_t norm_b = (4064UL * 256UL + (span_b >> 1)) / span_b;
            uint8_t in_cy  = (y >= 60U && y < 180U) ? 1U : 0U;
            for (uint16_t x = 0; x < 320U; x += 4U)
            {
                uint16_t g12 = (uint16_t)(((uint32_t)s_inv_gamma_12[even_row[x]] +
                                           (uint32_t)s_inv_gamma_12[odd_row[x + 1U]]) >> 1);
                uint16_t r12 = s_inv_gamma_12[even_row[x + 1U]];
                uint16_t b12 = s_inv_gamma_12[odd_row[x]];
                uint32_t gn  = (g12 > bl_g) ? ((((uint32_t)(g12 - bl_g) * norm_g) + 128UL) >> 8) : 0UL;
                uint32_t rn  = (r12 > bl_r) ? ((((uint32_t)(r12 - bl_r) * norm_r) + 128UL) >> 8) : 0UL;
                uint32_t bn  = (b12 > bl_b) ? ((((uint32_t)(b12 - bl_b) * norm_b) + 128UL) >> 8) : 0UL;
                if (gn > 4064UL) gn = 4064UL;
                if (rn > 4064UL) rn = 4064UL;
                if (bn > 4064UL) bn = 4064UL;
                uint8_t gl = (uint8_t)(gn >> 4);
                uint8_t rl = (uint8_t)(rn >> 4);
                uint8_t bl = (uint8_t)(bn >> 4);
                uint8_t mx = rl;
                if (gl > mx) mx = gl;
                if (bl > mx) mx = bl;
                ctx->lin_bins[mx >> 4]++;
                ctx->lin_total++;

                uint32_t w = (center_weight && in_cy && x >= 80U && x < 240U) ? 6UL : 1UL;
                ctx->ae_sum_g += (uint32_t)gl * w;
                ctx->ae_cnt   += w;
                if (r12 >= 3920U || g12 >= 3920U || b12 >= 3920U)
                {
                    ctx->hi_cnt++;
                }
                else
                {
                    ctx->wb_sum_r += r12;
                    ctx->wb_sum_g += g12;
                    ctx->wb_sum_b += b12;
                    ctx->wb_cnt++;
                    if (awb_pixel_is_neutral(rl, gl, bl))
                    {
                        s_awb_n_sum_r += r12;
                        s_awb_n_sum_g += g12;
                        s_awb_n_sum_b += b12;
                        s_awb_n_cnt++;
                    }
                }
            }
        }

        uint8_t *cur_g  = s_peak_g[y & 1U];
        uint8_t *prev_g = s_peak_g[(y ^ 1U) & 1U];
        raw_demosaic_1x1_to_buf(even_row, odd_row, cur_line, cur_g, y);
        if (hist_en && (y & 7U) == 0U)
        {
            vf_hist_sample_row(cur_line, s_hist_bins, &ctx->hist_clip, &ctx->hist_samples);
        }
        if (y < OSD_BAR_Y)
        {
            if (ctx->focus_aid == C3M1_FOCUS_AID_PEAKING)
            {
                vf_apply_focus_peaking(cur_line, NULL, cur_g, prev_g, NULL,
                                       (y > 0U) ? 1U : 0U, 1U, 0U, peak_col);
            }
            if (center_weight)
            {
                vf_overlay_center_v(cur_line, y);
                vf_overlay_center_h(cur_line, y);
            }
        }
        if (y >= TOP_HUD_Y0 && y <= TOP_HUD_Y1)
        {
            vf_overlay_top_hud_row(cur_line, y);
        }
        if (hist_en && y >= HIST_Y0 && y <= HIST_Y1)
        {
            vf_overlay_hist_row(cur_line, y);
        }
        if (dbg_en && y >= DBG_Y0 && y <= DBG_Y1)
        {
            vf_overlay_dbg_row(cur_line, y);
        }
        if (y >= OSD_BAR_Y)
        {
            vf_overlay_osd_row(cur_line, y);
        }

        if (keep_wind_box && y >= PROMPT_BOX_Y0 && y <= PROMPT_BOX_Y1)
        {
            lcd_send_wind_strips(cur_line, y);
        }
        else
        {
            if (keep_wind_box && y == (PROMPT_BOX_Y1 + 1U))
            {
                lcd_dma_wait();
                lcd_set_window(0, y, 320, VIEWFINDER_HEIGHT - y);
                lcd_write_ram_prepare();
            }
            lcd_dma_send(cur_line, 640U);
        }

        buf_idx ^= 1U;
        if ((y & 7U) == 7U && vf_poll_shutter_abort(keep_wind_box))
        {
            return 0U;
        }
        if ((y & 15U) == 15U)
        {
            g_pending_btn_evts |= key_poll_events();
            (void)key_read_shutter_dial();
        }
    }
    lcd_dma_wait();
    return 1U;
}

static void __attribute__((optimize("O2"))) ov7725_camera_refresh(void)
{
    if (g_vsync_state != 2U)
    {
        return;
    }

    /* Hold screen briefly while toast message is visible, keep FIFO cycling */
    if (g_toast_until != 0)
    {
        if ((int32_t)(HAL_GetTick() - g_toast_until) < 0)
        {
            vsync_reset_idle();
            return;
        }
        g_toast_until = 0;
        if (g_cfg.film_lever && !g_shutter_cocked)
        {
            osd_draw_center_box("WIND FILM LEVER", ORANGE);
            g_wind_box_drawn = 1U;
        }
    }

    uint32_t t_paint_start = HAL_GetTick();
    vf_frame_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    s_awb_n_sum_r = 0UL;
    s_awb_n_sum_g = 0UL;
    s_awb_n_sum_b = 0UL;
    s_awb_n_cnt   = 0UL;
    ctx.keep_wind_box = (g_cfg.film_lever && !g_shutter_cocked) ? 1U : 0U;
    ctx.hist_en       = g_cfg.hist_en;
    ctx.grid_en       = g_cfg.grid_en;
    ctx.dbg_en        = g_cfg.debug_info;
    ctx.center_weight = (g_cfg.meter_mode == C3M1_METER_CENTER) ? 1U : 0U;
    ctx.peak_col      = c3m1_cfg_peak_rgb565(&g_cfg);
    ctx.focus_aid     = g_cfg.focus_aid;
    if (!g_zoom_4x && !ctx.keep_wind_box && C3M1_FOCUS_AID_IS_PRISM(ctx.focus_aid))
    {
        vf_microprism_pre_frame(ctx.focus_aid, t_paint_start);
    }

    if (ctx.hist_en)
    {
        memset(s_hist_bins, 0, sizeof(s_hist_bins));
    }
    if (ctx.dbg_en)
    {
        uint16_t dbg_cnt = g_shutter_cocked ? shutter_count_add(ShutterCount, 1U) : ShutterCount;
        if (s_dbg_mask_fps != g_vf_fps || s_dbg_mask_ms != g_vf_paint_ms_avg || s_dbg_mask_cnt != dbg_cnt)
        {
            vf_dbg_rebuild_mask(g_vf_fps, g_vf_paint_ms_avg, dbg_cnt);
        }
    }

    s_vf_lut3d = vf_lut3d_get_active();

    fifo_prepare_read();

    uint8_t completed = 1U;
    if (!g_zoom_4x)
    {
        if (!ctx.keep_wind_box)
        {
            lcd_set_window(0, 0, 320, VIEWFINDER_HEIGHT);
            lcd_write_ram_prepare();
        }
        else
        {
            lcd_set_window(0, 0, 320, PROMPT_BOX_Y0);
            lcd_write_ram_prepare();
        }

        const uint16_t pair_cnt = VIEWFINDER_HEIGHT / 2U;
        const int8_t   vf_dist  = g_cfg.lens_dist_incam ? g_cfg.lens_distort : 0;
        const uint8_t  vf_vig   = g_cfg.lens_vignette;
        if (vf_vig > 0U)
        {
            vf_vig_rebuild_lut(vf_vig, g_cfg.lens_cx_off, g_cfg.lens_cy_off);
        }

        uint32_t scratch_sz = 0UL;
        uint8_t *scratch    = c3m1_jpeg_get_vf_scratch_buf(&scratch_sz);
        c3m1_lens_warp_t vf_warp;
        uint8_t *vf_ring    = NULL;
        const uint16_t *vf_ring_rows[16];
        uint16_t next_src_yp = 0U;
        if (vf_dist != 0 && scratch != NULL && scratch_sz >= (16UL * 640UL))
        {
            vf_ring = scratch;
            for (uint8_t i = 0U; i < 16U; i++)
            {
                vf_ring_rows[i] = (const uint16_t *)(vf_ring + (uint32_t)i * 640UL);
            }
            c3m1_lens_warp_init(&vf_warp, vf_dist, g_cfg.lens_cx_off, g_cfg.lens_cy_off);
            vf_prefetch_src_pairs(vf_ring, vf_req_max_src_yp(0U, &vf_warp),
                                  pair_cnt, &next_src_yp, vf_vig, ctx.center_weight,
                                  &ctx.wb_sum_r, &ctx.wb_sum_g, &ctx.wb_sum_b, &ctx.wb_cnt,
                                  &ctx.ae_sum_g, &ctx.ae_cnt, &ctx.hi_cnt, ctx.lin_bins, &ctx.lin_total);
        }
        else
        {
            fifo_read_r_320(s_raw_row_buf);
            fifo_skip_4();
        }

        const uint8_t aa_en = (g_cfg.anti_alias && scratch != NULL &&
                               scratch_sz >= (18UL * 640UL + 320UL)) ? 1U : 0U;
        if (aa_en)
        {
            completed = vf_render_1x_aa(&ctx, scratch, vf_ring, vf_ring_rows,
                                        &next_src_yp, &vf_warp, vf_vig);
        }
        else
        {
            completed = vf_render_1x_raw(&ctx, vf_ring, vf_ring_rows,
                                         &next_src_yp, &vf_warp, vf_vig);
        }
    }
    else
    {
        completed = vf_render_4x(&ctx);
    }

    if (!completed)
    {
        return;
    }

    if (ctx.hist_en)
    {
        vf_hist_finalize(s_hist_bins, ctx.hist_clip, ctx.hist_samples);
    }

    /* Run AWB/AE BEFORE releasing g_vsync_state so SCCB writes never collide with active FIFO recording */
    raw_preview_update_ae_awb(ctx.wb_sum_r, ctx.wb_sum_g, ctx.wb_sum_b, ctx.wb_cnt, g_zoom_4x,
                              ctx.ae_sum_g, ctx.ae_cnt, ctx.hi_cnt, ctx.lin_bins, ctx.lin_total);

    vsync_reset_idle();
    uint32_t now_tick = HAL_GetTick();
    if (!g_zoom_4x && !ctx.keep_wind_box && C3M1_FOCUS_AID_IS_PRISM(ctx.focus_aid))
    {
        vf_microprism_commit_frame(&ctx, now_tick);
    }
    g_vf_last_paint_ms = (uint16_t)(now_tick - t_paint_start);

    if (g_exposure_dirty_frames > 0U)
    {
        g_exposure_dirty_frames--;
    }

    /* Measure real live viewfinder FPS and 1s average paint time once per second */
    g_vf_frame_cnt++;
    g_vf_paint_ms_sum += g_vf_last_paint_ms;
    if (g_vf_fps_tick == 0U)
    {
        g_vf_fps_tick     = now_tick;
        g_vf_paint_ms_avg = g_vf_last_paint_ms;
    }
    else if ((now_tick - g_vf_fps_tick) >= 1000U)
    {
        uint8_t  new_fps = (g_vf_frame_cnt > 99U) ? 99U : (uint8_t)g_vf_frame_cnt;
        uint32_t avg_ms  = (g_vf_paint_ms_sum + (uint32_t)(g_vf_frame_cnt >> 1)) / (uint32_t)g_vf_frame_cnt;
        if (avg_ms > 999UL) avg_ms = 999UL;
        g_vf_frame_cnt    = 0U;
        g_vf_paint_ms_sum = 0UL;
        g_vf_fps_tick     = now_tick;
        g_vf_fps          = new_fps;
        g_vf_paint_ms_avg = (uint16_t)avg_ms;
#ifdef C3M1_VF_UART_LOG
        C3M1_LOG("VF:%ufps paint:%ums aec:%u wb:%u/%u\r\n",
               (unsigned int)g_vf_fps, (unsigned int)g_vf_paint_ms_avg,
               (unsigned int)g_auto_aec, (unsigned int)g_wb_r_q8, (unsigned int)g_wb_b_q8);
#endif
    }
}

/* ======================== RAW DNG Capture ======================== */
static void wait_skip_frames(uint8_t count)
{
    for (uint8_t skipped = 0U; skipped < count; skipped++)
    {
        if (!wait_vsync_state(2U, 300UL))
        {
            vsync_reset_idle();
            break;
        }
        vsync_reset_idle();
    }
}

static void led1_blink_error(void)
{
    for (uint8_t k = 0; k < 3U; k++)
    {
        LED1(0);
        delay_ms(80);
        LED1(1);
        delay_ms(80);
    }
}

typedef struct
{
    FIL      *fp;
    uint32_t *last_led_tick;
} jpg_sd_io_t;

static void jpg_fifo_read_row(void *user, uint8_t *row644)
{
    (void)user;
    fifo_read_bytes(row644, 644U);
}

static uint8_t jpg_sd_write(void *user, const uint8_t *data, uint32_t len)
{
    jpg_sd_io_t *io = (jpg_sd_io_t *)user;
    UINT written = 0;
    FRESULT fres = f_write(io->fp, data, (UINT)len, &written);
    if (fres != FR_OK || written != (UINT)len)
    {
        C3M1_LOG("JPG write err:%d\r\n", fres);
        return 0U;
    }
    if ((HAL_GetTick() - *io->last_led_tick) >= 80U)
    {
        LED1_TOGGLE();
        *io->last_led_tick = HAL_GetTick();
    }
    return 1U;
}

static void camera_lines_to_exp_rational(uint32_t fast_lines, uint32_t *out_num, uint32_t *out_den)
{
    if (fast_lines < 1UL) fast_lines = 1UL;
    if (fast_lines >= OV7725_LINES_PER_SEC)
    {
        uint32_t tenths = (fast_lines * 10UL + (OV7725_LINES_PER_SEC >> 1)) / OV7725_LINES_PER_SEC;
        if ((tenths % 10UL) == 0UL)
        {
            *out_num = tenths / 10UL;
            *out_den = 1UL;
        }
        else
        {
            *out_num = tenths;
            *out_den = 10UL;
        }
        return;
    }

    *out_num = 1UL;
    if (fast_lines == 1UL)
    {
        *out_den = 7600UL;
        return;
    }
    if (fast_lines == 2UL)
    {
        *out_den = 3800UL;
        return;
    }
    uint32_t denom = (OV7725_LINES_PER_SEC + (fast_lines >> 1)) / fast_lines;
    if (denom >= 1000UL)     denom = ((denom + 50UL) / 100UL) * 100UL;
    else if (denom >= 100UL) denom = ((denom + 5UL) / 10UL) * 10UL;
    if (denom < 1UL) denom = 1UL;
    *out_den = denom;
}

static uint16_t camera_get_capture_iso(void)
{
    if (g_iso_idx > 0U && g_iso_idx < OV7725_ISO_COUNT)
    {
        return (uint16_t)(100U << (g_iso_idx - 1U));
    }
    return ov7725_snap_iso(g_auto_gain_q4);
}

static void camera_build_capture_exif(uint32_t exact_fast_lines, c3m1_dng_exif_t *out)
{
    static const uint16_t s_man_num[15] = {
        1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 1U, 2U
    };
    static const uint16_t s_man_den[15] = {
        8000U, 4000U, 2000U, 1000U, 500U, 300U, 150U, 100U,
        50U, 25U, 8U, 4U, 2U, 1U, 1U
    };

    if (exact_fast_lines > 0UL)
    {
        camera_lines_to_exp_rational(exact_fast_lines, &out->exp_num, &out->exp_den);
    }
    else if (!ov7725_is_auto_shutter(g_dial_pos) && g_dial_pos < 15U)
    {
        out->exp_num = s_man_num[g_dial_pos];
        out->exp_den = s_man_den[g_dial_pos];
    }
    else
    {
        camera_lines_to_exp_rational((uint32_t)g_auto_aec, &out->exp_num, &out->exp_den);
    }

    uint8_t auto_active = (ov7725_is_auto_shutter(g_dial_pos) || g_iso_idx == 0U) ? 1U : 0U;
    out->iso         = camera_get_capture_iso();
    out->ev_num      = auto_active ? ((int32_t)g_cfg.ev_comp - (int32_t)C3M1_EV_COMP_ZERO) : 0;
    out->ev_den      = 3;
    out->fnum_x10   = g_cfg.lens_fnum_x10;
    out->focal_x10  = (uint16_t)(g_cfg.lens_focal_mm * 10U);
    out->focal_eq35 = c3m1_cfg_lens_focal_eq35(g_cfg.lens_focal_mm);
    out->lens_model  = c3m1_cfg_lens_profile_exif_name(g_cfg.lens_profile);
    out->color_mode  = g_cfg.color_mode;
    out->exp_program = camera_exp_program_exif();
}

static void camera_get_dng_lens(c3m1_dng_lens_t *out)
{
    out->distort  = g_cfg.lens_distort;
    out->vignette = g_cfg.lens_vignette;
    out->cx_off   = g_cfg.lens_cx_off;
    out->cy_off   = g_cfg.lens_cy_off;
}

static uint16_t thumb_req_max_src_ty(uint16_t ty, const c3m1_lens_warp_t *w)
{
    const uint16_t chk_x[3] = { 2U, (uint16_t)w->cx, 638U };
    uint16_t py = (uint16_t)(ty * 4U + 2U);
    uint16_t req = 0U;
    for (uint8_t k = 0U; k < 3U; k++)
    {
        uint16_t sx_q4, sy_q4;
        c3m1_lens_warp_vga_q4_ex(chk_x[k], py, w, &sx_q4, &sy_q4);
        uint16_t sty0 = (uint16_t)(sy_q4 >> 6);
        if (sty0 >= C3M1_DNG_THUMB_H) sty0 = C3M1_DNG_THUMB_H - 1U;
        uint16_t sty1 = (sty0 + 1U < C3M1_DNG_THUMB_H) ? (uint16_t)(sty0 + 1U) : sty0;
        if (sty1 > req) req = sty1;
    }
    return req;
}

static void __attribute__((optimize("O2"))) thumb_warp_row_rgb888(uint8_t *dst_rgb480, const uint8_t *ring16,
                                                                  uint16_t ty, const c3m1_lens_warp_t *w)
{
    uint16_t py = (uint16_t)(ty * 4U + 2U);
    for (uint16_t tx = 0U; tx < C3M1_DNG_THUMB_W; tx++)
    {
        uint16_t sx_q4, sy_q4;
        c3m1_lens_warp_vga_q4_ex((uint16_t)(tx * 4U + 2U), py, w, &sx_q4, &sy_q4);
        uint16_t stx_q4 = (uint16_t)(sx_q4 >> 2);
        uint16_t sty_q4 = (uint16_t)(sy_q4 >> 2);
        uint16_t stx0 = (uint16_t)(stx_q4 >> 4);
        uint16_t sty0 = (uint16_t)(sty_q4 >> 4);
        if (stx0 >= C3M1_DNG_THUMB_W) stx0 = C3M1_DNG_THUMB_W - 1U;
        if (sty0 >= C3M1_DNG_THUMB_H) sty0 = C3M1_DNG_THUMB_H - 1U;
        uint16_t stx1 = (stx0 + 1U < C3M1_DNG_THUMB_W) ? (uint16_t)(stx0 + 1U) : stx0;
        uint16_t sty1 = (sty0 + 1U < C3M1_DNG_THUMB_H) ? (uint16_t)(sty0 + 1U) : sty0;
        uint8_t  fx   = (uint8_t)(stx_q4 & 0x0FU);
        uint8_t  fy   = (uint8_t)(sty_q4 & 0x0FU);

        uint32_t w00 = (uint32_t)(16U - fx) * (uint32_t)(16U - fy);
        uint32_t w10 = (uint32_t)fx         * (uint32_t)(16U - fy);
        uint32_t w01 = (uint32_t)(16U - fx) * (uint32_t)fy;
        uint32_t w11 = (uint32_t)fx         * (uint32_t)fy;

        const uint8_t *r0  = ring16 + (uint32_t)(sty0 & 15U) * (C3M1_DNG_THUMB_W * 3U);
        const uint8_t *r1  = ring16 + (uint32_t)(sty1 & 15U) * (C3M1_DNG_THUMB_W * 3U);
        const uint8_t *p00 = &r0[stx0 * 3U];
        const uint8_t *p10 = &r0[stx1 * 3U];
        const uint8_t *p01 = &r1[stx0 * 3U];
        const uint8_t *p11 = &r1[stx1 * 3U];

        dst_rgb480[tx * 3U + 0U] = (uint8_t)((w00 * p00[0] + w10 * p10[0] + w01 * p01[0] + w11 * p11[0] + 128UL) >> 8);
        dst_rgb480[tx * 3U + 1U] = (uint8_t)((w00 * p00[1] + w10 * p10[1] + w01 * p01[1] + w11 * p11[1] + 128UL) >> 8);
        dst_rgb480[tx * 3U + 2U] = (uint8_t)((w00 * p00[2] + w10 * p10[2] + w01 * p01[2] + w11 * p11[2] + 128UL) >> 8);
    }
}

typedef struct
{
    const uint16_t *lin;
    const uint8_t  *bw_tone;
    uint16_t        bl_r;
    uint16_t        bl_g_avg;
    uint16_t        bl_b;
    uint32_t        norm_r_q8;
    uint32_t        norm_g_q8;
    uint32_t        norm_b_q8;
    uint16_t        wbr_n;
    uint16_t        wbg_n;
    uint16_t        wbb_n;
    c3m1_ccm_q8_t   ccm;
    uint16_t        bw_wr;
    uint16_t        bw_wg;
    uint16_t        bw_wb;
    int16_t         vig_cx;
    int16_t         vig_cy;
    uint32_t        vig_scale;
    uint8_t         lut_active;
} dng_thumb_ctx_t;

static void __attribute__((optimize("O2"))) dng_decode_thumb_src_row(uint8_t *dst_rgb480, uint16_t src_ty,
                                                                     uint8_t *even_row0, uint8_t *odd_row0,
                                                                     uint8_t *even_row1, uint8_t *odd_row1,
                                                                     const dng_thumb_ctx_t *ctx)
{
    const uint8_t         use_box4 = (even_row1 != NULL && odd_row1 != NULL) ? 1U : 0U;
    const uint16_t *const lin      = ctx->lin;
    fifo_read_bytes(even_row0, 644U);
    fifo_read_bytes(odd_row0,  644U);
    if (use_box4)
    {
        fifo_read_bytes(even_row1, 644U);
        fifo_read_bytes(odd_row1,  644U);
    }
    else if (src_ty + 1U < C3M1_DNG_THUMB_H)
    {
        fifo_skip_bytes(2UL * 644UL);
    }

    const uint16_t       py        = (uint16_t)(src_ty * 4U + (use_box4 ? 2U : 0U));
    const uint8_t *const bw_tone   = ctx->bw_tone;
    const uint16_t       bl_r      = ctx->bl_r;
    const uint16_t       bl_g_avg  = ctx->bl_g_avg;
    const uint16_t       bl_b      = ctx->bl_b;
    const uint32_t       norm_r_q8 = ctx->norm_r_q8;
    const uint32_t       norm_g_q8 = ctx->norm_g_q8;
    const uint32_t       norm_b_q8 = ctx->norm_b_q8;
    const int16_t        vig_cx    = ctx->vig_cx;
    const int16_t        vig_cy    = ctx->vig_cy;
    const uint32_t       vig_scale = ctx->vig_scale;

    for (uint16_t tx = 0U; tx < C3M1_DNG_THUMB_W; tx++)
    {
        uint16_t x = (uint16_t)(tx * 4U);
        uint16_t r12, g12, b12;
        if (use_box4)
        {
            /* Full 4x4 linear-light box average (4R + 8G + 4B GRBG quads): eliminates 1X playback moire & aliasing */
            r12 = (uint16_t)(((uint32_t)lin[even_row0[x + 1U]] +
                              (uint32_t)lin[even_row0[x + 3U]] +
                              (uint32_t)lin[even_row1[x + 1U]] +
                              (uint32_t)lin[even_row1[x + 3U]] + 2UL) >> 2);
            b12 = (uint16_t)(((uint32_t)lin[odd_row0[x + 0U]] +
                              (uint32_t)lin[odd_row0[x + 2U]] +
                              (uint32_t)lin[odd_row1[x + 0U]] +
                              (uint32_t)lin[odd_row1[x + 2U]] + 2UL) >> 2);
            g12 = (uint16_t)(((uint32_t)lin[even_row0[x + 0U]] +
                              (uint32_t)lin[even_row0[x + 2U]] +
                              (uint32_t)lin[odd_row0[x + 1U]]  +
                              (uint32_t)lin[odd_row0[x + 3U]]  +
                              (uint32_t)lin[even_row1[x + 0U]] +
                              (uint32_t)lin[even_row1[x + 2U]] +
                              (uint32_t)lin[odd_row1[x + 1U]]  +
                              (uint32_t)lin[odd_row1[x + 3U]]  + 4UL) >> 3);
        }
        else
        {
            g12 = (uint16_t)(((uint32_t)lin[even_row0[x]] +
                              (uint32_t)lin[odd_row0[x + 1U]]) >> 1);
            r12 = lin[even_row0[x + 1U]];
            b12 = lin[odd_row0[x]];
        }

        uint16_t rl = (r12 > bl_r)     ? (uint16_t)((((uint32_t)(r12 - bl_r)     * norm_r_q8) + 128UL) >> 8) : 0U;
        uint16_t gl = (g12 > bl_g_avg) ? (uint16_t)((((uint32_t)(g12 - bl_g_avg) * norm_g_q8) + 128UL) >> 8) : 0U;
        uint16_t bl = (b12 > bl_b)     ? (uint16_t)((((uint32_t)(b12 - bl_b)     * norm_b_q8) + 128UL) >> 8) : 0U;
        if (vig_scale != 0UL)
        {
            uint32_t gq8 = c3m1_lens_vig_gain_q8_ex((uint16_t)(x + (use_box4 ? 2U : 0U)), py, vig_cx, vig_cy, vig_scale);
            uint32_t rr  = ((uint32_t)rl * gq8 + 128UL) >> 8;
            uint32_t gg  = ((uint32_t)gl * gq8 + 128UL) >> 8;
            uint32_t bb  = ((uint32_t)bl * gq8 + 128UL) >> 8;
            rl = (rr > 16383UL) ? 16383U : (uint16_t)rr;
            gl = (gg > 16383UL) ? 16383U : (uint16_t)gg;
            bl = (bb > 16383UL) ? 16383U : (uint16_t)bb;
        }

        uint8_t sr, sg, sb;
        if (bw_tone != NULL)
        {
            uint8_t y8 = c3m1_color_bw_cam12_to_y8_w(rl, gl, bl, g_wb_r_q8, g_wb_b_q8,
                                                     ctx->bw_wr, ctx->bw_wg, ctx->bw_wb, s_srgb_lut);
            sr = bw_tone[y8];
            sg = sr;
            sb = sr;
        }
        else
        {
            c3m1_color_cam12_to_srgb8_norm(rl, gl, bl, ctx->wbr_n, ctx->wbg_n, ctx->wbb_n,
                                           &ctx->ccm, s_srgb_lut, &sr, &sg, &sb);
            if (ctx->lut_active)
            {
                c3m1_lut_apply_rgb8(&sr, &sg, &sb, g_cfg.lut_strength);
            }
        }
        dst_rgb480[tx * 3U + 0U] = sr;
        dst_rgb480[tx * 3U + 1U] = sg;
        dst_rgb480[tx * 3U + 2U] = sb;
    }
}

static uint8_t dng_sd_write_cb(void *ctx, const uint8_t *data, uint32_t len)
{
    FIL *fp = (FIL *)ctx;
    UINT written = 0U;
    return (f_write(fp, data, (UINT)len, &written) == FR_OK && written == (UINT)len) ? 1U : 0U;
}

static const c3m1_dng_look_t *dng_fill_active_look(c3m1_dng_look_t *look)
{
    static const char *const k_str_sfx[4] = { "", " 75%", " 50%", " 25%" };
    memset(look, 0, sizeof(*look));

    if (C3M1_COLOR_IS_BW(g_cfg.color_mode))
    {
        look->mode         = C3M1_DNG_LOOK_MONO;
        look->strength_idx = 0U;
        c3m1_color_bw_weights(g_cfg.color_mode, &look->mono_wr, &look->mono_wg, &look->mono_wb);
        look->mono_tone256 = c3m1_color_bw_tone_lut(g_cfg.color_mode);
        const char *tag = (g_cfg.color_mode == C3M1_COLOR_BW_HI)  ? "C3M1 B&W HC"  :
                          (g_cfg.color_mode == C3M1_COLOR_BW_RED) ? "C3M1 B&W RED" : "C3M1 B&W";
        snprintf(look->profile_name, sizeof(look->profile_name), "%s", tag);
        return look;
    }

    uint8_t str = (g_cfg.lut_strength <= 3U) ? g_cfg.lut_strength : 0U;
    if (C3M1_COLOR_IS_BUILTIN_LUT(g_cfg.color_mode))
    {
        const char *tag     = (g_cfg.color_mode == C3M1_COLOR_CANDY2) ? "C3M1 Candy 2"
                            : ((g_cfg.color_mode == C3M1_COLOR_CLEAR) ? "C3M1 Clear" : "C3M1 Candy");
        look->mode          = C3M1_DNG_LOOK_COLOR3D;
        look->strength_idx  = str;
        look->color_lut2187 = c3m1_lut_get_builtin_table(g_cfg.color_mode);
        snprintf(look->profile_name, sizeof(look->profile_name), "%s%s", tag, k_str_sfx[str]);
        return look;
    }

    if (c3m1_lut_is_mono_dedic())
    {
        if (c3m1_lut_get_mono_params(str, &look->mono_wr, &look->mono_wg, &look->mono_wb, &look->mono_tone256))
        {
            const char *disp = c3m1_lut_display_name();
            look->mode         = C3M1_DNG_LOOK_MONO;
            look->strength_idx = str;
            snprintf(look->profile_name, sizeof(look->profile_name), "C3M1 %s%s",
                     (disp != NULL && disp[0] != '\0') ? disp : "Mono", k_str_sfx[str]);
            return look;
        }
    }
    else if (c3m1_lut_is_active())
    {
        const uint8_t *tbl = c3m1_lut_get_active_table();
        if (tbl != NULL)
        {
            const char *disp = c3m1_lut_display_name();
            look->mode          = C3M1_DNG_LOOK_COLOR3D;
            look->strength_idx  = str;
            look->color_lut2187 = tbl;
            snprintf(look->profile_name, sizeof(look->profile_name), "C3M1 %s%s",
                     (disp != NULL && disp[0] != '\0') ? disp : "LUT", k_str_sfx[str]);
            return look;
        }
    }

    return NULL; /* Plain COLOR DNG: 0 extra tail bytes */
}

static uint8_t save_dng_from_fifo(FIL *fp, const uint16_t bl4[4],
                                  const c3m1_dng_exif_t *exif,
                                  const c3m1_dng_lens_t *lens,
                                  uint32_t *last_led_tick)
{
    uint8_t *const buf     = s_sd_io_buf;
    const uint16_t buf_cap = (uint16_t)sizeof(s_sd_io_buf);
    const int8_t   cx_off  = (lens != NULL) ? c3m1_lens_clamp_ctr_off(lens->cx_off) : 0;
    const int8_t   cy_off  = (lens != NULL) ? c3m1_lens_clamp_ctr_off(lens->cy_off) : 0;
    const int16_t  vig_cx  = (int16_t)(320 + (int16_t)cx_off);
    const int16_t  vig_cy  = (int16_t)(240 + (int16_t)cy_off);
    const uint32_t vig_scale = (lens != NULL) ? c3m1_lens_vig_scale_q16_ex(lens->vignette, cx_off, cy_off) : 0UL;
    const int8_t   distort   = (lens != NULL && g_cfg.lens_dist_incam) ? lens->distort : 0;
    c3m1_dng_look_t look_storage;
    const c3m1_dng_look_t *look = dng_fill_active_look(&look_storage);
    UINT written = 0;
    FRESULT fres;

    /* 1. Write 2,048-byte multi-IFD DNG 1.4 header (IFD0 preview + SubIFD RAW + ExifIFD + OpcodeList3 + Look) */
    uint32_t scratch_sz = 0UL;
    uint8_t *scratch    = c3m1_jpeg_get_scratch_buf(&scratch_sz);
    uint16_t *lin_dng   = (scratch != NULL && scratch_sz >= (7680UL + 1288UL + 512UL))
                        ? (uint16_t *)(void *)(scratch + 7680UL + 1288UL)
                        : (uint16_t *)(void *)&buf[2048];
    c3m1_ov7725_build_lin_dng(lin_dng, s_inv_gamma_12, bl4,
                              (exif != NULL) ? exif->exp_num : 1UL,
                              (exif != NULL) ? exif->exp_den : 100UL,
                              (exif != NULL) ? exif->iso     : 100U);
    const uint16_t *thumb_lin = (lin_dng != (uint16_t *)(void *)&buf[2048]) ? lin_dng : s_inv_gamma_12;

    c3m1_dng_build_header(buf, lin_dng, bl4, g_wb_r_q8, g_wb_b_q8, exif, lens, look);
    fres = f_write(fp, buf, C3M1_DNG_HEADER_SIZE, &written);
    if (fres != FR_OK || written != C3M1_DNG_HEADER_SIZE)
    {
        C3M1_LOG("DNG hdr err:%d\r\n", fres);
        return 0U;
    }

    /* 2. Pass 1: Stream 160x120 RGB embedded preview thumbnail (57,600 B) from AL422B */
    fifo_prepare_read();
    uint8_t *const even_row0 = s_raw_row_buf;         /* 648 B, 4B aligned */
    uint8_t *const odd_row0  = (uint8_t *)s_line_buf; /* 644 B inside contiguous 1,280 B s_line_buf */
    /* Borrow 2x644 B (4B aligned) past ring16 (7,680 B) for 4x4 box AA when anti_alias=ON (0 B .bss) */
    uint8_t *const even_row1 = (g_cfg.anti_alias && scratch != NULL && scratch_sz >= (7680UL + 1288UL))
                             ? (scratch + 7680UL) : NULL;
    uint8_t *const odd_row1  = (even_row1 != NULL) ? (scratch + 7680UL + 644UL) : NULL;
    uint16_t buf_idx = 0U;

    c3m1_lens_warp_t thumb_warp;
    uint8_t *ring16  = NULL;
    uint16_t next_src_ty = 0U;
    if (distort != 0 && scratch != NULL && scratch_sz >= (16UL * C3M1_DNG_THUMB_W * 3UL))
    {
        ring16 = scratch;
        c3m1_lens_warp_init(&thumb_warp, distort, cx_off, cy_off);
    }

    dng_thumb_ctx_t tctx;
    tctx.lin        = thumb_lin;
    tctx.bl_r       = bl4[1];
    tctx.bl_g_avg   = (uint16_t)(((uint32_t)bl4[0] + bl4[3] + 1UL) >> 1);
    tctx.bl_b       = bl4[2];
    {
        uint32_t span_r = (tctx.bl_r     < 3584U) ? (4064UL - (uint32_t)tctx.bl_r)     : 480UL;
        uint32_t span_g = (tctx.bl_g_avg < 3584U) ? (4064UL - (uint32_t)tctx.bl_g_avg) : 480UL;
        uint32_t span_b = (tctx.bl_b     < 3584U) ? (4064UL - (uint32_t)tctx.bl_b)     : 480UL;
        tctx.norm_r_q8  = (4064UL * 256UL + (span_r >> 1)) / span_r;
        tctx.norm_g_q8  = (4064UL * 256UL + (span_g >> 1)) / span_g;
        tctx.norm_b_q8  = (4064UL * 256UL + (span_b >> 1)) / span_b;
    }
    {
        uint32_t min_wb = 256UL;
        if ((uint32_t)g_wb_r_q8 < min_wb) min_wb = (uint32_t)g_wb_r_q8;
        if ((uint32_t)g_wb_b_q8 < min_wb) min_wb = (uint32_t)g_wb_b_q8;
        if (min_wb < 256UL && min_wb > 0UL)
        {
            tctx.wbr_n = (uint16_t)(((uint32_t)g_wb_r_q8 * 256UL + (min_wb >> 1)) / min_wb);
            tctx.wbg_n = (uint16_t)((65536UL + (min_wb >> 1)) / min_wb);
            tctx.wbb_n = (uint16_t)(((uint32_t)g_wb_b_q8 * 256UL + (min_wb >> 1)) / min_wb);
        }
        else
        {
            tctx.wbr_n = g_wb_r_q8;
            tctx.wbg_n = 256U;
            tctx.wbb_n = g_wb_b_q8;
        }
    }
    {
        uint16_t thumb_iso = (exif != NULL && exif->iso > 0U) ? exif->iso : 100U;
        c3m1_ccm_from_wb_iso(g_wb_r_q8, g_wb_b_q8, thumb_iso, &tctx.ccm);
    }
    tctx.bw_wr   = 64U;
    tctx.bw_wg   = 174U;
    tctx.bw_wb   = 18U;
    tctx.bw_tone = c3m1_color_bw_tone_lut(g_cfg.color_mode);
    if (tctx.bw_tone != NULL)
    {
        c3m1_color_bw_weights(g_cfg.color_mode, &tctx.bw_wr, &tctx.bw_wg, &tctx.bw_wb);
    }
    else if (c3m1_lut_is_mono_dedic())
    {
        (void)c3m1_lut_get_mono_params(g_cfg.lut_strength, &tctx.bw_wr, &tctx.bw_wg, &tctx.bw_wb, &tctx.bw_tone);
    }
    tctx.vig_cx     = vig_cx;
    tctx.vig_cy     = vig_cy;
    tctx.vig_scale  = vig_scale;
    tctx.lut_active = (tctx.bw_tone == NULL && c3m1_lut_is_active()) ? 1U : 0U;

    for (uint16_t ty = 0; ty < C3M1_DNG_THUMB_H; ty++)
    {
        uint8_t thumb_row[C3M1_DNG_THUMB_W * 3U];
        uint8_t *row_dst = ((uint32_t)buf_idx + (C3M1_DNG_THUMB_W * 3U) <= buf_cap)
                         ? &buf[buf_idx]
                         : thumb_row;
        if (ring16 != NULL)
        {
            uint16_t req = thumb_req_max_src_ty(ty, &thumb_warp);
            while (next_src_ty <= req && next_src_ty < C3M1_DNG_THUMB_H)
            {
                dng_decode_thumb_src_row(ring16 + (uint32_t)(next_src_ty & 15U) * (C3M1_DNG_THUMB_W * 3U),
                                         next_src_ty, even_row0, odd_row0, even_row1, odd_row1,
                                         &tctx);
                next_src_ty++;
            }
            thumb_warp_row_rgb888(row_dst, ring16, ty, &thumb_warp);
        }
        else
        {
            dng_decode_thumb_src_row(row_dst, ty, even_row0, odd_row0, even_row1, odd_row1,
                                     &tctx);
        }

        if (row_dst == &buf[buf_idx])
        {
            buf_idx = (uint16_t)(buf_idx + C3M1_DNG_THUMB_W * 3U);
            if (buf_idx >= buf_cap)
            {
                fres = f_write(fp, buf, buf_cap, &written);
                if (fres != FR_OK || written != buf_cap)
                {
                    C3M1_LOG("DNG thumb err:%d\r\n", fres);
                    return 0U;
                }
                buf_idx = 0U;
                if ((HAL_GetTick() - *last_led_tick) >= 80U)
                {
                    LED1_TOGGLE();
                    *last_led_tick = HAL_GetTick();
                }
            }
        }
        else
        {
            /* Split across exact 4,096 B (8-sector aligned) boundary to avoid FatFs partial-sector writes */
            uint16_t first = (uint16_t)(buf_cap - buf_idx);
            uint16_t rem   = (uint16_t)((C3M1_DNG_THUMB_W * 3U) - first);
            memcpy(&buf[buf_idx], thumb_row, first);
            fres = f_write(fp, buf, buf_cap, &written);
            if (fres != FR_OK || written != buf_cap)
            {
                C3M1_LOG("DNG thumb err:%d\r\n", fres);
                return 0U;
            }
            memcpy(buf, &thumb_row[first], rem);
            buf_idx = rem;
            if ((HAL_GetTick() - *last_led_tick) >= 80U)
            {
                LED1_TOGGLE();
                *last_led_tick = HAL_GetTick();
            }
        }
    }

    /* 3. Pass 2: Reset AL422B read pointer and stream full 644x480 companded Bayer RAW (309,120 B) */
    fifo_prepare_read();
    uint8_t *raw_buf = scratch;
    const uint32_t raw_chunk = 30720UL; /* 60 full 512 B sectors; raw_chunk + 644 = 31,364 <= 32,200 B */

    if (raw_buf != NULL && scratch_sz >= (raw_chunk + C3M1_DNG_RAW_W))
    {
        /* Carry Pass 1's 256 B tail into raw_buf[0..255] so every 30 KB write stays 512 B sector-aligned */
        uint32_t raw_pos = buf_idx;
        if (raw_pos > 0UL)
        {
            memcpy(raw_buf, buf, raw_pos);
        }
        for (uint16_t row = 0; row < C3M1_DNG_RAW_H; row++)
        {
            fifo_read_bytes(&raw_buf[raw_pos], C3M1_DNG_RAW_W);
            raw_pos += C3M1_DNG_RAW_W;
            if (raw_pos >= raw_chunk)
            {
                fres = f_write(fp, raw_buf, (UINT)raw_chunk, &written);
                if (fres != FR_OK || written != (UINT)raw_chunk)
                {
                    C3M1_LOG("DNG raw err:%d\r\n", fres);
                    return 0U;
                }
                uint32_t rem = raw_pos - raw_chunk;
                if (rem > 0UL)
                {
                    memcpy(raw_buf, raw_buf + raw_chunk, rem);
                }
                raw_pos = rem;
                if ((HAL_GetTick() - *last_led_tick) >= 80U)
                {
                    LED1_TOGGLE();
                    *last_led_tick = HAL_GetTick();
                }
            }
        }
        if (raw_pos > 0UL)
        {
            fres = f_write(fp, raw_buf, (UINT)raw_pos, &written);
            if (fres != FR_OK || written != (UINT)raw_pos)
            {
                C3M1_LOG("DNG tail err:%d\r\n", fres);
                return 0U;
            }
        }
    }
    else
    {
        for (uint16_t row = 0; row < C3M1_DNG_RAW_H; row++)
        {
            fifo_read_bytes(even_row0, 644U);
            uint16_t src_pos = 0U;
            while (src_pos < 644U)
            {
                uint16_t space = (uint16_t)(buf_cap - buf_idx);
                uint16_t take  = (uint16_t)(644U - src_pos);
                if (take > space) take = space;
                memcpy(&buf[buf_idx], &even_row0[src_pos], take);
                buf_idx = (uint16_t)(buf_idx + take);
                src_pos = (uint16_t)(src_pos + take);
                if (buf_idx >= buf_cap)
                {
                    fres = f_write(fp, buf, buf_cap, &written);
                    buf_idx = 0U;
                    if (fres != FR_OK || written != buf_cap)
                    {
                        C3M1_LOG("DNG raw err:%d\r\n", fres);
                        return 0U;
                    }
                    if ((HAL_GetTick() - *last_led_tick) >= 80U)
                    {
                        LED1_TOGGLE();
                        *last_led_tick = HAL_GetTick();
                    }
                }
            }
        }

        if (buf_idx > 0U)
        {
            fres = f_write(fp, buf, buf_idx, &written);
            if (fres != FR_OK || written != buf_idx)
            {
                C3M1_LOG("DNG tail err:%d\r\n", fres);
                return 0U;
            }
        }
    }

    /* 4. Optional non-destructive DNG 1.4 embedded look tail appendix (0 B for plain COLOR) */
    if (!c3m1_dng_write_look_tail(look, buf, buf_cap, dng_sd_write_cb, fp))
    {
        C3M1_LOG("DNG look tail err\r\n");
        return 0U;
    }
    return 1U;
}

static uint8_t save_jpg_from_fifo(FIL *fp, const uint16_t bl4[4],
                                  const c3m1_dng_exif_t *exif,
                                  uint32_t *last_led_tick, uint32_t *out_bytes)
{
    jpg_sd_io_t io = { .fp = fp, .last_led_tick = last_led_tick };
    c3m1_jpeg_ctx_t jctx = {
        .inv_gamma_12 = s_inv_gamma_12,
        .srgb_lut     = s_srgb_lut,
        .bl4          = { bl4[0], bl4[1], bl4[2], bl4[3] },
        .wb_r_q8      = g_wb_r_q8,
        .wb_b_q8      = g_wb_b_q8,
        .exp_num      = (exif != NULL) ? exif->exp_num : 1UL,
        .exp_den      = (exif != NULL) ? exif->exp_den : 100UL,
        .iso          = (exif != NULL) ? exif->iso     : 100U,
        .ev_num       = (exif != NULL) ? exif->ev_num  : 0,
        .ev_den       = (exif != NULL) ? exif->ev_den  : 3,
        .fnum_x10     = (exif != NULL) ? exif->fnum_x10   : 0U,
        .focal_x10    = (exif != NULL) ? exif->focal_x10  : 0U,
        .focal_eq35    = (exif != NULL) ? exif->focal_eq35 : 0U,
        .lens_model    = (exif != NULL) ? exif->lens_model : NULL,
        .lens_distort  = g_cfg.lens_dist_incam ? g_cfg.lens_distort : 0,
        .lens_vignette = g_cfg.lens_vignette,
        .lens_cx_off   = g_cfg.lens_cx_off,
        .lens_cy_off   = g_cfg.lens_cy_off,
        .anti_alias    = g_cfg.anti_alias,
        .high_iso_nr   = g_cfg.high_iso_nr,
        .color_mode    = g_cfg.color_mode,
        .lut_enable    = ((g_cfg.color_mode == C3M1_COLOR_COLOR || C3M1_COLOR_IS_BUILTIN_LUT(g_cfg.color_mode)) &&
                          c3m1_lut_is_active()) ? 1U : 0U,
        .lut_strength  = g_cfg.lut_strength,
        .exp_program   = (exif != NULL) ? exif->exp_program : 0U,
        .out_buf      = s_sd_io_buf,
        .out_buf_size = (uint16_t)sizeof(s_sd_io_buf),
        .read_row_fn  = jpg_fifo_read_row,
        .write_fn     = jpg_sd_write,
        .user         = &io,
    };
    fifo_prepare_read();
    return c3m1_jpeg_encode_bayer_vga(&jctx, out_bytes);
}

static uint8_t ov7725_camera_output_ex(uint16_t *io_count, uint8_t commit_flash)
{
    uint16_t        count_tmp = (io_count != NULL) ? *io_count : shutter_count_load();
    FRESULT         fres;
    char            day_dir[24];
    char            filename[48];
    uint32_t        last_led_tick;
    c3m1_datetime_t cap_dt;

    /*
     * CRITICAL: Latch one complete 644x480 raw frame into AL422B (FIFO_WEN=0)
     * BEFORE running f_open(), f_write(), or stmflash_write() (which stalls
     * STM32F103 CPU/IRQs for 20-40ms). FIFO stays locked across DNG preview,
     * DNG full RAW, and VGA JPEG passes via AL422B /RRST pointer reset.
     */
    if (!wait_vsync_state(2U, 500UL))
    {
        vsync_reset_idle();
        led1_blink_error();
        return C3M1_CAPTURE_SENSOR_TIMEOUT;
    }

    uint32_t t0 = HAL_GetTick();
    LED1_TOGGLE(); /* Begin blinking to indicate SD write phase */
    last_led_tick = t0;

    c3m1_clock_get_datetime(&cap_dt);
    if (!sd_ensure_photo_day_dir(&cap_dt, day_dir, sizeof(day_dir)))
    {
        vsync_reset_idle();
        led1_blink_error();
        return 1;
    }

    count_tmp = shutter_count_add(count_tmp, 1U);

    uint8_t cap_gain_x = (g_iso_idx == 0U)
                       ? (uint8_t)((g_auto_gain_q4 + 8U) >> 4)
                       : (uint8_t)(1U << (g_iso_idx - 1U));
    if (cap_gain_x < 1U) cap_gain_x = 1U;
    uint16_t bl4[4];
    c3m1_black_level_grbg12(cap_gain_x, bl4);
    c3m1_dng_exif_t cap_exif;
    camera_build_capture_exif(0UL, &cap_exif);

    uint8_t want_dng      = (g_cfg.save_mode != C3M1_SAVE_JPG) ? 1U : 0U;
    uint8_t want_jpg      = (g_cfg.save_mode != C3M1_SAVE_DNG) ? 1U : 0U;
    uint8_t flash_written = 0U;
    uint8_t count_bumped  = 0U;
    uint8_t err           = 0U;

    if (want_dng)
    {
        snprintf(filename, sizeof(filename), "%s/CDI%05u.dng", day_dir, (unsigned int)count_tmp);
        fres = f_open(&file, filename, FA_CREATE_ALWAYS | FA_WRITE);
        if (fres != FR_OK)
        {
            C3M1_LOG("SD open err:%d (%s)\r\n", fres, filename);
            err = 1U;
        }
        else
        {
            c3m1_dng_lens_t cap_lens;
            camera_get_dng_lens(&cap_lens);
            uint8_t ok = save_dng_from_fifo(&file, bl4, &cap_exif, &cap_lens, &last_led_tick);
            FRESULT cres = f_close(&file);
            if (!ok || cres != FR_OK)
            {
                (void)f_unlink(filename);
                err = 2U;
            }
            else
            {
                ShutterCount = count_tmp;
                if (io_count != NULL) *io_count = count_tmp;
                count_bumped = 1U;
                if (commit_flash)
                {
                    shutter_count_save(count_tmp);
                    flash_written = 1U;
                }
                C3M1_LOG("Saved %s (368KB, %lums)\r\n", filename, (unsigned long)(HAL_GetTick() - t0));
            }
        }
    }

    if (err == 0U && want_jpg)
    {
        uint32_t tj = HAL_GetTick();
        uint32_t jpg_bytes = 0UL;
        (void)tj;
        snprintf(filename, sizeof(filename), "%s/CDI%05u.jpg", day_dir, (unsigned int)count_tmp);
        fres = f_open(&file, filename, FA_CREATE_ALWAYS | FA_WRITE);
        if (fres != FR_OK)
        {
            C3M1_LOG("SD open err:%d (%s)\r\n", fres, filename);
            err = 3U;
        }
        else
        {
            uint8_t ok = save_jpg_from_fifo(&file, bl4, &cap_exif, &last_led_tick, &jpg_bytes);
            FRESULT cres = f_close(&file);
            if (!ok || cres != FR_OK)
            {
                (void)f_unlink(filename);
                err = 4U;
            }
            else
            {
                if (!count_bumped)
                {
                    ShutterCount = count_tmp;
                    if (io_count != NULL) *io_count = count_tmp;
                    count_bumped = 1U;
                }
                if (commit_flash && !flash_written)
                {
                    shutter_count_save(count_tmp);
                    flash_written = 1U;
                }
                C3M1_LOG("Saved %s (%luB, %lums)\r\n",
                         filename, (unsigned long)jpg_bytes, (unsigned long)(HAL_GetTick() - tj));
            }
        }
    }
    (void)t0;

    vsync_reset_idle();

    if (err != 0U)
    {
        led1_blink_error();
        return err;
    }

    LED1(1); /* OFF on clean completion */
    return 0;
}

static uint8_t ov7725_camera_output(void)
{
    return ov7725_camera_output_ex(NULL, 1U);
}

/* ======================== In-Camera 12-bit (2F) / 14-bit (3F) HDR Merge ======================== */
#define C3M1_HDR_BLEND_LO       195U    /* 8-bit Gamma-companded raw: ~53% full well */
#define C3M1_HDR_BLEND_HI       235U    /* 8-bit Gamma-companded raw: ~83% full well */
#define C3M1_HDR_BLEND_SPAN     40U
#define C3M1_HDR_ACTIVE_W       640U
#define C3M1_HDR_SAMPLE_STEP    20U
#define C3M1_HDR_SAMPLE_BYTES   (4U * (C3M1_HDR_ACTIVE_W / C3M1_HDR_SAMPLE_STEP) * \
                                 (C3M1_DNG_RAW_H / C3M1_HDR_SAMPLE_STEP)) /* 3,072 B */
#define C3M1_HDR_FAST_SETTLE_MAX 1531UL /* <= 200ms/frame @7,653 lines/s: wait extra settle VSYNC for exact OV7725 AEC */

static int32_t hdr_ratio_to_ev_x100(uint32_t num, uint32_t den)
{
    static const uint16_t log2_lut[17] = {
        0U, 22U, 43U, 64U, 82U, 100U, 117U, 134U, 150U,
        165U, 180U, 194U, 207U, 220U, 233U, 245U, 256U,
    };
    if (num == 0UL || den == 0UL) return 0;

    int32_t sign = 1;
    if (num < den)
    {
        uint32_t t = num;
        num = den;
        den = t;
        sign = -1;
    }

    uint32_t q8   = (uint32_t)(((uint64_t)num * 256ULL + (den >> 1)) / den);
    if (q8 < 256UL) q8 = 256UL;
    uint32_t msb  = 31UL - (uint32_t)__builtin_clz(q8);
    uint32_t m_q8 = (msb >= 8UL) ? (q8 >> (msb - 8UL)) : (q8 << (8UL - msb));
    uint32_t idx  = (m_q8 - 256UL) >> 4;
    uint32_t rem  = (m_q8 - 256UL) & 0x0FUL;
    if (idx > 15UL) { idx = 15UL; rem = 16UL; }

    uint32_t frac_q8 = log2_lut[idx] + (((log2_lut[idx + 1UL] - log2_lut[idx]) * rem + 8UL) >> 4);
    int32_t  ev_q8   = (int32_t)(((msb - 8UL) << 8) + frac_q8);
    int32_t  ev_x100 = (ev_q8 * 100 + 128) >> 8;
    ev_x100 *= sign;
    if (ev_x100 < -700) ev_x100 = -700;
    if (ev_x100 >  700) ev_x100 =  700;
    return ev_x100;
}

static uint8_t camera_needs_slow_capture(void)
{
    return (ov7725_is_slow_shutter(g_dial_pos) ||
            (ov7725_is_auto_shutter(g_dial_pos) && g_auto_aec > OV7725_PREVIEW_SLOW_AEC)) ? 1U : 0U;
}

/* Switch sensor from 15fps preview into exact slow-shutter exposure and latch 1 frame into AL422B */
static uint8_t camera_capture_slow_to_fifo(void)
{
    uint8_t ok = 1U;

    /* Sync to start of a preview frame so all SCCB writes complete before VSYNC_A */
    vsync_reset_idle();
    if (!wait_vsync_state(1U, 300UL))
    {
        ok = 0U;
    }

    if (ok)
    {
        ov7725_apply_raw_exposure(g_dial_pos, g_iso_idx, g_auto_aec,
                                  ov7725_gain_q4_to_reg(g_auto_gain_q4));

        /* Wait for VSYNC_A (new DM_LN/AEC/GAIN latch into OV7725; 2600ms covers same-frame 2s DM_LN latch) */
        vsync_reset_idle();
        ok = wait_vsync_state(1U, 2600UL);
    }

    if (ok)
    {
        /* Disarm transition frame; arm AL422B to capture VSYNC_B (true long-exposure frame) */
        vsync_reset_idle();
        ok = wait_vsync_state(1U, 2600UL);
    }

    if (ok)
    {
        /*
         * Wait for EXTI VSYNC ISR (case 1 -> WEN=0, g_vsync_state=2) to finish latching all
         * DM_LN dummy lines + 480 active rows. OV7725 inserts DM_LN before active HREF, so
         * locking early on a fixed 80ms timer truncates slow frames before Row 0 arrives.
         */
        ok = wait_vsync_state(2U, 2600UL);
    }
    __disable_irq();
    OV7725_WEN(0);
    g_vsync_state = 2;
    __enable_irq();
    return ok;
}

/* Capture the metered 0 EV frame using the exact single-shot capture path */
static uint8_t hdr_capture_metered_frame(void)
{
    if (camera_needs_slow_capture())
    {
        return camera_capture_slow_to_fifo();
    }

    vsync_reset_idle();
    if (g_exposure_dirty_frames > 0U)
    {
        wait_skip_frames(1U);
        g_exposure_dirty_frames = 0U;
    }
    uint8_t ok = wait_vsync_state(2U, 500UL);
    if (!ok)
    {
        __disable_irq();
        OV7725_WEN(0);
        g_vsync_state = 2;
        __enable_irq();
    }
    return ok;
}

/* Apply exact bracket exposure lines and latch one fully settled frame into AL422B FIFO */
static uint8_t hdr_capture_frame_to_fifo(uint32_t fast_lines, uint8_t gain_reg, uint32_t *out_actual_lines)
{
    uint8_t is_slow_clk = 0U;
    uint8_t ok          = 1U;

    /* Sync to start of current VSYNC so all SCCB writes land before next VSYNC */
    vsync_reset_idle();
    if (!wait_vsync_state(1U, 2600UL))
    {
        ok = 0U;
    }

    uint32_t actual = ov7725_apply_exact_lines(fast_lines, gain_reg, &is_slow_clk);
    if (out_actual_lines != NULL)
    {
        *out_actual_lines = actual;
    }

    (void)is_slow_clk;
    uint32_t frame_lines = (actual > 490UL) ? (actual + 50UL) : 510UL;
    uint32_t max_wait_ms = (frame_lines * 1000UL) / OV7725_LINES_PER_SEC + 500UL;

    /* VSYNC_A: new AEC/DM_LN/GAIN registers latch into OV7725 */
    if (ok)
    {
        vsync_reset_idle();
        ok = wait_vsync_state(1U, 2600UL);
    }

    /* VSYNC_B: discard first post-latch frame */
    if (ok)
    {
        vsync_reset_idle();
        ok = wait_vsync_state(1U, max_wait_ms);
    }

    /*
     * OV7725 upward-AEC settle: when AEC increases with DM_LN=0, the frame after
     * VSYNC_A misses its rolling-shutter reset match and exposes a full 510-line frame.
     * Wait one extra VSYNC (VSYNC_C, +67ms at <=490 lines) for all fast/mid frames
     * (<=200ms) so AL422B latches a 100% settled exact-line exposure.
     */
    if (ok && actual <= C3M1_HDR_FAST_SETTLE_MAX)
    {
        vsync_reset_idle();
        ok = wait_vsync_state(1U, max_wait_ms);
    }

    /*
     * Wait for the next VSYNC (EXTI ISR case 1 -> WEN=0, g_vsync_state=2) so all DM_LN
     * dummy lines + 480 active rows finish writing into AL422B.
     */
    if (ok)
    {
        ok = wait_vsync_state(2U, max_wait_ms);
    }

    __disable_irq();
    OV7725_WEN(0);
    g_vsync_state = 2;
    __enable_irq();
    return ok;
}

static uint8_t hdr_save_frame_dng(const char *path, const uint16_t bl4[4],
                                  uint32_t frame_fast_lines, uint32_t base_lines,
                                  const c3m1_dng_lens_t *lens,
                                  uint32_t *last_led_tick)
{
    FRESULT fres = f_open(&file, path, FA_CREATE_ALWAYS | FA_WRITE);
    if (fres != FR_OK)
    {
        C3M1_LOG("HDR frame open err:%d (%s)\r\n", fres, path);
        return 0U;
    }

    c3m1_dng_exif_t fexif;
    camera_build_capture_exif((frame_fast_lines == base_lines) ? 0UL : frame_fast_lines, &fexif);
    int32_t brk_ev_x100 = hdr_ratio_to_ev_x100(frame_fast_lines, base_lines);
    int32_t brk_thirds  = (brk_ev_x100 >= 0) ? ((brk_ev_x100 * 3 + 50) / 100)
                                             : ((brk_ev_x100 * 3 - 50) / 100);
    fexif.ev_num += brk_thirds;
    uint8_t ok   = save_dng_from_fifo(&file, bl4, &fexif, lens, last_led_tick);
    FRESULT cres = f_close(&file);
    if (!ok || cres != FR_OK)
    {
        (void)f_unlink(path);
        return 0U;
    }
    return 1U;
}

static inline uint32_t hdr_lin_sub(const uint16_t lin[256], uint8_t raw8, uint16_t bl12)
{
    uint16_t v = lin[raw8];
    return (v > bl12) ? (uint32_t)(v - bl12) : 0UL;
}

/* Subsample 2x2 GRBG blocks on a 20px grid (3,072 B) from a saved single-frame DNG */
static uint8_t hdr_read_samples(const char *path, uint8_t *samples)
{
    if (f_open(&file, path, FA_READ) != FR_OK)
    {
        return 0U;
    }

    uint8_t ok = 1U;
    for (uint32_t row = 0UL; row < C3M1_DNG_RAW_H; row += C3M1_HDR_SAMPLE_STEP)
    {
        UINT bytes_read = 0U;
        if (f_lseek(&file, C3M1_DNG_RAW_OFFSET + row * C3M1_DNG_RAW_W) != FR_OK ||
            f_read(&file, s_sd_io_buf, 2U * C3M1_DNG_RAW_W, &bytes_read) != FR_OK ||
            bytes_read != (2U * C3M1_DNG_RAW_W))
        {
            ok = 0U;
            break;
        }
        for (uint32_t col = 0UL; col < C3M1_HDR_ACTIVE_W; col += C3M1_HDR_SAMPLE_STEP)
        {
            *samples++ = s_sd_io_buf[col];
            *samples++ = s_sd_io_buf[col + 1UL];
            *samples++ = s_sd_io_buf[C3M1_DNG_RAW_W + col];
            *samples++ = s_sd_io_buf[C3M1_DNG_RAW_W + col + 1UL];
        }
    }

    return (f_close(&file) == FR_OK && ok) ? 1U : 0U;
}

/*
 * Empirical Q8 signal-ratio refinement between two adjacent bracket frames using a
 * two-pass coarse/fine histogram median. Rejects noisy/sparse estimates or ratios
 * outside [0.65x..1.55x] of the nominal exposure-line ratio so dark/high-ISO frames
 * fall back cleanly to exact line ratios.
 */
static uint32_t hdr_measure_ratio_q8(const uint8_t *shorter, const uint8_t *longer,
                                     const uint16_t lin_short[256], const uint16_t lin_long[256],
                                     const uint16_t bl4[4],
                                     uint32_t nominal_q8, uint16_t *bins)
{
    uint32_t count = 0UL, median_rank = 0UL, median_bin = 0UL, consistent = 0UL;
    memset(bins, 0, 256U * sizeof(uint16_t));

    for (uint8_t pass = 0U; pass < 2U; pass++)
    {
        for (uint32_t idx = 0UL; idx < C3M1_HDR_SAMPLE_BYTES; idx++)
        {
            uint8_t low  = shorter[idx];
            uint8_t high = longer[idx];
            if (low < 30U || low > 180U || high < 60U || high > 180U)
            {
                continue;
            }
            uint32_t phase  = idx & 3UL;
            uint16_t black  = bl4[phase];
            uint32_t signal = hdr_lin_sub(lin_short, low, black);
            if (signal == 0UL)
            {
                continue;
            }
            uint32_t ratio = (hdr_lin_sub(lin_long, high, black) * 256UL + (signal >> 1)) / signal;
            uint32_t bin   = ratio >> 5;
            if (pass == 0U)
            {
                bins[(bin < 255UL) ? bin : 255UL]++;
                count++;
            }
            else
            {
                uint32_t center = median_bin * 32UL + 16UL;
                if (ratio >= (center - (center >> 2)) && ratio <= (center + (center >> 2)))
                {
                    consistent++;
                }
                if (bin == median_bin)
                {
                    bins[ratio & 31UL]++;
                }
            }
        }

        if (pass == 0U)
        {
            if (count < 64UL)
            {
                return 0UL;
            }
            median_rank = count >> 1;
            while (median_bin < 255UL && median_rank >= (uint32_t)bins[median_bin])
            {
                median_rank -= (uint32_t)bins[median_bin];
                median_bin++;
            }
            if (median_bin < 8UL || median_bin >= 255UL)
            {
                return 0UL;
            }
            memset(bins, 0, 32U * sizeof(uint16_t));
        }
    }

    if ((consistent * 4UL) < (count * 3UL))
    {
        return 0UL;
    }

    uint32_t fine_bin = 0UL;
    while (fine_bin < 31UL && median_rank >= (uint32_t)bins[fine_bin])
    {
        median_rank -= (uint32_t)bins[fine_bin];
        fine_bin++;
    }

    uint32_t est_q8 = median_bin * 32UL + fine_bin;
    uint32_t min_ok = (nominal_q8 * 166UL) >> 8; /* 0.65x nominal */
    uint32_t max_ok = (nominal_q8 * 397UL) >> 8; /* 1.55x nominal */
    if (est_q8 < min_ok || est_q8 > max_ok)
    {
        return 0UL;
    }
    return est_q8;
}

/* Compute one shared blend weight [0..C3M1_HDR_BLEND_SPAN] for a 2x2 GRBG block from its brightest pixel */
static inline uint32_t hdr_block_weight(const uint8_t *block)
{
    uint8_t peak = (block[0] > block[1]) ? block[0] : block[1];
    if (block[C3M1_DNG_RAW_W] > peak)
    {
        peak = block[C3M1_DNG_RAW_W];
    }
    if (block[C3M1_DNG_RAW_W + 1U] > peak)
    {
        peak = block[C3M1_DNG_RAW_W + 1U];
    }
    if (peak <= C3M1_HDR_BLEND_LO)
    {
        return 0UL;
    }
    if (peak >= C3M1_HDR_BLEND_HI)
    {
        return C3M1_HDR_BLEND_SPAN;
    }
    return (uint32_t)(peak - C3M1_HDR_BLEND_LO);
}

static inline uint32_t hdr_blend(uint32_t signal, const uint16_t lin_short[256], uint8_t shorter,
                                 uint16_t black, uint32_t ratio_q8, uint32_t weight)
{
    if (weight == 0UL)
    {
        return signal;
    }
    uint32_t scaled = (hdr_lin_sub(lin_short, shorter, black) * ratio_q8 + 128UL) >> 8;
    return ((C3M1_HDR_BLEND_SPAN - weight) * signal + weight * scaled + (C3M1_HDR_BLEND_SPAN >> 1)) /
           C3M1_HDR_BLEND_SPAN;
}

/* Merge one 2x2 GRBG block across 2..4 frames with synchronized channel weights */
static inline void hdr_merge_block(const uint8_t *const frames[4], const uint16_t *const lin_f[4],
                                   uint8_t nf, const uint32_t ratio_q8[4],
                                   const uint16_t bl4[4],
                                   uint16_t white_level, uint16_t result[4])
{
    uint32_t w[4];
    for (uint8_t f = 1U; f < nf; f++)
    {
        w[f] = hdr_block_weight(frames[f]);
    }

    for (uint8_t phase = 0U; phase < 4U; phase++)
    {
        uint32_t offset = (uint32_t)(phase >> 1) * C3M1_DNG_RAW_W + (uint32_t)(phase & 1U);
        uint16_t black  = bl4[phase];
        uint32_t signal = hdr_lin_sub(lin_f[nf - 1U], frames[nf - 1U][offset], black);
        for (int8_t f = (int8_t)(nf - 2U); f >= 0; f--)
        {
            signal = hdr_blend(signal, lin_f[f], frames[f][offset], black, ratio_q8[f], w[f + 1]);
        }
        signal = (signal + 2UL) >> 2;
        result[phase] = (signal > (uint32_t)white_level) ? white_level : (uint16_t)signal;
    }
}

typedef struct
{
    uint8_t  valid;
    uint32_t ratio_q8[4];
    uint32_t ref_white;
    uint16_t wl;
    int32_t  bev_x100;
} hdr_lock_t;

static void hdr_build_bracket(uint8_t nf, uint32_t base_lines, uint32_t e_req[4])
{
    e_req[0] = 1UL;
    e_req[1] = 4UL;
    e_req[2] = 16UL;
    e_req[3] = 64UL;

    if (nf == 2U)
    {
        /* 12-bit 2F symmetric bracket: -1 / +1 EV (span 4x = +2 EV over 10-bit -> 12-bit) */
        e_req[0] = (base_lines >= 2UL) ? (base_lines >> 1) : 1UL;
        e_req[1] = e_req[0] * 4UL;
        if (e_req[1] > OV7725_MAX_FAST_LINES)
        {
            e_req[1] = OV7725_MAX_FAST_LINES;
            e_req[0] = e_req[1] >> 2;
        }
    }
    else if (nf == 3U)
    {
        /*
         * 14-bit 3F bracket: keep _1 at exact metered 0 EV across [2..15305] lines;
         * shift cleanly only at the two hardware limits (1 line or 2.0s) so all 3
         * frames stay strictly distinct (e_req[0] < e_req[1] < e_req[2]).
         */
        if (base_lines <= 1UL)
        {
            e_req[0] = 1UL;
            e_req[1] = 4UL;
            e_req[2] = 16UL;
        }
        else if (base_lines >= OV7725_MAX_FAST_LINES)
        {
            e_req[2] = OV7725_MAX_FAST_LINES;
            e_req[1] = e_req[2] >> 2;
            e_req[0] = e_req[1] >> 2;
        }
        else
        {
            e_req[0] = (base_lines + 2UL) / 4UL;
            if (e_req[0] < 1UL) e_req[0] = 1UL;
            e_req[1] = base_lines;
            e_req[2] = base_lines * 4UL;
            if (e_req[2] > OV7725_MAX_FAST_LINES) e_req[2] = OV7725_MAX_FAST_LINES;
        }
    }
    else
    {
        /* 16-bit 4F symmetric bracket: -3 / -1 / +1 / +3 EV (1:4:16:64 = +6 EV -> true 16-bit) */
        uint32_t s0 = (base_lines >= 8UL) ? ((base_lines + 4UL) >> 3) : 1UL;
        if (s0 * 64UL > OV7725_MAX_FAST_LINES)
        {
            s0 = OV7725_MAX_FAST_LINES >> 6; /* 239 lines -> 15,296 lines (<= 2.0s) */
        }
        e_req[0] = s0;
        e_req[1] = s0 * 4UL;
        e_req[2] = s0 * 16UL;
        e_req[3] = s0 * 64UL;
    }
}

/*
 * Capture nf bracketed frames (sub_paths[0..nf-1]) and stream-merge into one 16-bit Linear HDR DNG.
 *   - standalone == 1: standalone HDR restores preview right after frame nf-1 and uses 3F metered-first order.
 *   - standalone == 0: JSR + HDR captures ascending 0..nf-1 and locks ratio_q8/wl/ref_white/bev_x100
 *     on the first frame into *lock, reusing them across all subsequent light frames + dark frame.
 *   - Bracket sub-frames are kept intact here; caller deletes them after completion if g_cfg.del_hdr_brk is ON.
 */
static uint8_t __attribute__((optimize("O2"))) hdr_capture_and_merge_one(
    uint8_t nf, const uint32_t e_req[4], uint32_t base_lines,
    uint8_t cap_gain_reg, const uint16_t bl4[4],
    const char sub_paths[4][64], const char *path_out,
    uint8_t standalone, hdr_lock_t *lock, const c3m1_dng_lens_t *lens,
    const char *ui_prefix, uint16_t *shots_fired, uint32_t *last_led_tick)
{
    uint32_t t_all = HAL_GetTick();
    (void)t_all;
    uint32_t e_act[4] = { 1UL, 4UL, 16UL, 64UL };
    uint8_t  err = 0U;
    const c3m1_dng_lens_t *sub_lens = lens;
    char     step_msg[28];

    if (standalone && nf == 3U)
    {
        /* Standalone 3F captures metered 0 EV frame _1 first, then shortest _0, then longest _2 */
        snprintf(step_msg, sizeof(step_msg), "%s 1/3...", ui_prefix);
        osd_draw_center_box(step_msg, YELLOW);
        uint8_t cap_ok;
        if (e_req[1] == base_lines && !camera_needs_slow_capture())
        {
            cap_ok   = hdr_capture_metered_frame();
            e_act[1] = base_lines;
        }
        else
        {
            cap_ok = hdr_capture_frame_to_fifo(e_req[1], cap_gain_reg, &e_act[1]);
        }
        if (!cap_ok)
        {
            err = C3M1_CAPTURE_SENSOR_TIMEOUT;
        }
        else
        {
            (*shots_fired)++;
            if (!hdr_save_frame_dng(sub_paths[1], bl4, e_act[1], base_lines, sub_lens, last_led_tick))
            {
                err = 2U;
            }
        }
        if (err == 0U)
        {
            snprintf(step_msg, sizeof(step_msg), "%s 2/3...", ui_prefix);
            osd_draw_center_box(step_msg, YELLOW);
            if (!hdr_capture_frame_to_fifo(e_req[0], cap_gain_reg, &e_act[0]))
            {
                err = C3M1_CAPTURE_SENSOR_TIMEOUT;
            }
            else
            {
                (*shots_fired)++;
                if (!hdr_save_frame_dng(sub_paths[0], bl4, e_act[0], base_lines, sub_lens, last_led_tick))
                {
                    err = 1U;
                }
            }
        }
    }
    else
    {
        /* Capture shorter frames _0 .. _(nf-2) in ascending exposure order */
        for (uint8_t f = 0U; f + 1U < nf && err == 0U; f++)
        {
            snprintf(step_msg, sizeof(step_msg), "%s %u/%u...",
                     ui_prefix, (unsigned int)(f + 1U), (unsigned int)nf);
            osd_draw_center_box(step_msg, YELLOW);
            if (!hdr_capture_frame_to_fifo(e_req[f], cap_gain_reg, &e_act[f]))
            {
                err = C3M1_CAPTURE_SENSOR_TIMEOUT;
                break;
            }
            (*shots_fired)++;
            if (!hdr_save_frame_dng(sub_paths[f], bl4, e_act[f], base_lines, sub_lens, last_led_tick))
            {
                err = (uint8_t)(f + 1U);
            }
        }
    }

    /* Final frame (longest) -> latch in AL422B FIFO for zero-SD-reread HDR merge */
    if (err == 0U)
    {
        snprintf(step_msg, sizeof(step_msg), "%s %u/%u...", ui_prefix, (unsigned int)nf, (unsigned int)nf);
        osd_draw_center_box(step_msg, YELLOW);
        if (!hdr_capture_frame_to_fifo(e_req[nf - 1U], cap_gain_reg, &e_act[nf - 1U]))
        {
            err = C3M1_CAPTURE_SENSOR_TIMEOUT;
        }
        else
        {
            (*shots_fired)++;
        }
    }

    if (standalone)
    {
        /* Restore normal viewfinder exposure while AL422B holds the locked final frame */
        raw_apply_preview_exposure(1U);
    }

    if (err == 0U)
    {
        if (!hdr_save_frame_dng(sub_paths[nf - 1U], bl4, e_act[nf - 1U], base_lines, sub_lens, last_led_tick))
        {
            err = 3U;
        }
    }

    if (err != 0U)
    {
        return err;
    }

    if (standalone)
    {
        osd_draw_bar("MRG ", CYAN);
        osd_draw_center_box("MERGING...", CYAN);
    }
    else
    {
        snprintf(step_msg, sizeof(step_msg), "%s MRG...", ui_prefix);
        osd_draw_center_box(step_msg, CYAN);
    }

    uint32_t ratio_q8[4] = { 256UL, 256UL, 256UL, 256UL };
    uint32_t ref_white;
    uint16_t wl;
    int32_t  bev_x100;

    uint32_t scratch_sz = 0UL;
    uint8_t *scratch = c3m1_jpeg_get_scratch_buf(&scratch_sz);
    const uint32_t tf_bytes      = (uint32_t)(3U * sizeof(FIL));
    const uint32_t lin_hdr_bytes = (uint32_t)(4U * 256U * sizeof(uint16_t)); /* 2,048 B per-frame unstep LUTs */
    const uint32_t tail_bytes    = ((tf_bytes + 7UL) & ~7UL) + lin_hdr_bytes;
    uint32_t work_scratch_sz = 0UL;
    FIL *tf = NULL;
    const uint16_t *lin_f[4] = { s_inv_gamma_12, s_inv_gamma_12, s_inv_gamma_12, s_inv_gamma_12 };
    uint16_t hdr_iso = camera_get_capture_iso();
    if (scratch == NULL || scratch_sz < (12U * C3M1_DNG_RAW_W + tail_bytes + 8UL))
    {
        err = 4U;
    }
    else
    {
        /* Place per-frame unstep LUTs (2,048 B) + 3x FIL (1,776 B) at 8-byte-aligned tail of scratch (0 B .bss) */
        work_scratch_sz = (scratch_sz - tail_bytes) & ~7UL;
        uint16_t (*lin_hdr)[256] = (uint16_t (*)[256])(void *)(scratch + work_scratch_sz);
        tf = (FIL *)(void *)(scratch + work_scratch_sz + lin_hdr_bytes);
        for (uint8_t f = 0U; f < nf; f++)
        {
            if (e_act[f] < C3M1_OV7725_UNSTEP_MAX_AEC)
            {
                uint32_t f_num = 1UL, f_den = 100UL;
                camera_lines_to_exp_rational(e_act[f], &f_num, &f_den);
                c3m1_ov7725_build_lin_dng(lin_hdr[f], s_inv_gamma_12, bl4, f_num, f_den, hdr_iso);
                lin_f[f] = lin_hdr[f];
            }
        }
    }

    if (err == 0U && lock != NULL && lock->valid)
    {
        for (uint8_t f = 0U; f < 4U; f++) ratio_q8[f] = lock->ratio_q8[f];
        wl        = lock->wl;
        ref_white = lock->ref_white;
        bev_x100  = lock->bev_x100;
    }
    else if (err == 0U)
    {
        uint32_t e_last = e_act[nf - 1U];
        uint32_t adj_nom_q8[3] = { 256UL, 256UL, 256UL };
        for (uint8_t f = 0U; f + 1U < nf; f++)
        {
            ratio_q8[f]   = (uint32_t)(((uint64_t)e_last * 256ULL + (e_act[f] >> 1)) / e_act[f]);
            adj_nom_q8[f] = (uint32_t)(((uint64_t)e_act[f + 1U] * 256ULL + (e_act[f] >> 1)) / e_act[f]);
        }

        if (work_scratch_sz >= (2U * C3M1_HDR_SAMPLE_BYTES + 256U * sizeof(uint16_t)))
        {
            uint8_t  *samp_a = scratch;
            uint8_t  *samp_b = scratch + C3M1_HDR_SAMPLE_BYTES;
            uint16_t *bins   = (uint16_t *)(scratch + 2U * C3M1_HDR_SAMPLE_BYTES);
            uint32_t  adj_scale[3];
            uint8_t   any_est = 0U;
            for (uint8_t f = 0U; f + 1U < nf; f++)
            {
                adj_scale[f] = adj_nom_q8[f];
            }
            if (hdr_read_samples(sub_paths[0], samp_a))
            {
                uint8_t *prev_s = samp_a;
                uint8_t *curr_s = samp_b;
                for (uint8_t f = 0U; f + 1U < nf; f++)
                {
                    if (!hdr_read_samples(sub_paths[f + 1U], curr_s))
                    {
                        break;
                    }
                    uint32_t est = hdr_measure_ratio_q8(prev_s, curr_s, lin_f[f], lin_f[f + 1U],
                                                        bl4, adj_nom_q8[f], bins);
                    if (est != 0UL)
                    {
                        adj_scale[f] = est;
                        any_est = 1U;
                    }
                    uint8_t *tmp = prev_s;
                    prev_s = curr_s;
                    curr_s = tmp;
                }
            }
            if (any_est)
            {
                uint32_t cand_q8[4] = { 256UL, 256UL, 256UL, 256UL };
                uint32_t acc = 256UL;
                for (int8_t f = (int8_t)(nf - 2U); f >= 0; f--)
                {
                    acc = (uint32_t)(((uint64_t)acc * (uint64_t)adj_scale[f] + 128ULL) >> 8);
                    cand_q8[f] = acc;
                }
                uint32_t max_span = ((nf == 4U) ? 128UL : 32UL) * 256UL;
                if (cand_q8[0] >= 256UL && cand_q8[0] <= max_span)
                {
                    for (uint8_t f = 0U; f < nf; f++)
                    {
                        ratio_q8[f] = cand_q8[f];
                    }
                }
            }
        }

        uint32_t bl_max = bl4[0];
        for (uint8_t k = 1U; k < 4U; k++)
        {
            if (bl4[k] > bl_max) bl_max = bl4[k];
        }
        uint32_t max_10 = (4064UL > bl_max) ? ((4064UL - bl_max) >> 2) : 960UL;
        uint32_t wl32   = (uint32_t)(((uint64_t)max_10 * ratio_q8[0] + 128ULL) >> 8);
        if (wl32 < max_10)     wl32 = max_10;
        if (wl32 > UINT16_MAX) wl32 = UINT16_MAX;
        wl = (uint16_t)wl32;

        if (nf >= 3U)
        {
            uint32_t mid_white = (uint32_t)(((uint64_t)max_10 * ratio_q8[1] + 128ULL) >> 8);
            ref_white = (uint32_t)(((uint64_t)mid_white * e_act[1] + (base_lines >> 1)) / base_lines);
        }
        else
        {
            ref_white = (uint32_t)(((uint64_t)wl * e_act[0] + (base_lines >> 1)) / base_lines);
        }
        if (ref_white < 256UL) ref_white = 256UL;
        bev_x100 = hdr_ratio_to_ev_x100(wl, ref_white);

        if (lock != NULL)
        {
            for (uint8_t f = 0U; f < 4U; f++) lock->ratio_q8[f] = ratio_q8[f];
            lock->wl        = wl;
            lock->ref_white = ref_white;
            lock->bev_x100  = bev_x100;
            lock->valid     = 1U;
        }
    }
    else
    {
        wl        = 4064U;
        ref_white = 1000UL;
        bev_x100  = 0;
    }

    /* Open saved individual DNG frames _0 .. _(nf-2) for raw read-back + output merged DNG */
    uint8_t tf_open[3] = { 0U, 0U, 0U };
    uint8_t out_open   = 0U;

    for (uint8_t f = 0U; f + 1U < nf && err == 0U; f++)
    {
        if (f_open(&tf[f], sub_paths[f], FA_READ) == FR_OK)
        {
            tf_open[f] = 1U;
        }
        else
        {
            err = (uint8_t)(5U + f);
        }
    }

    if (err == 0U)
    {
        if (f_open(&file, path_out, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK)
        {
            out_open = 1U;
        }
        else
        {
            err = 8U;
        }
    }

    /* 1. Write 2,048-byte 16-bit Linear HDR DNG 1.4 header (with base exposure EXIF + OpcodeList3 + Look) */
    c3m1_dng_look_t hdr_look_storage;
    const c3m1_dng_look_t *hdr_look = dng_fill_active_look(&hdr_look_storage);
    if (err == 0U)
    {
        UINT written = 0U;
        c3m1_dng_exif_t hdr_exif;
        camera_build_capture_exif(0UL, &hdr_exif);
        hdr_iso = hdr_exif.iso;
        c3m1_dng_build_hdr_header(s_sd_io_buf, wl, bev_x100, g_wb_r_q8, g_wb_b_q8, &hdr_exif, lens, hdr_look);
        if (f_write(&file, s_sd_io_buf, C3M1_DNG_HEADER_SIZE, &written) != FR_OK ||
            written != C3M1_DNG_HEADER_SIZE)
        {
            err = 9U;
        }
    }

    /* 2. Pass 1: Stream tone-mapped 160x120 RGB embedded preview (57,600 B, 4,096 B sector-aligned + 256 B carry) */
    uint16_t hdr_io_idx = 0U;
    const uint16_t hdr_io_cap = (uint16_t)sizeof(s_sd_io_buf); /* 4,096 B */
    if (err == 0U)
    {
        c3m1_ccm_q8_t  hdr_ccm;
        c3m1_ccm_from_wb_iso(g_wb_r_q8, g_wb_b_q8, hdr_iso, &hdr_ccm);
        const int8_t   cx_off    = (lens != NULL) ? c3m1_lens_clamp_ctr_off(lens->cx_off) : 0;
        const int8_t   cy_off    = (lens != NULL) ? c3m1_lens_clamp_ctr_off(lens->cy_off) : 0;
        const int16_t  vig_cx    = (int16_t)(320 + (int16_t)cx_off);
        const int16_t  vig_cy    = (int16_t)(240 + (int16_t)cy_off);
        const uint32_t vig_scale = (lens != NULL) ? c3m1_lens_vig_scale_q16_ex(lens->vignette, cx_off, cy_off) : 0UL;
        const int8_t   distort   = (lens != NULL && g_cfg.lens_dist_incam) ? lens->distort : 0;
        const uint8_t  aa_en     = g_cfg.anti_alias ? 1U : 0U;
        uint16_t       bw_wr     = 64U, bw_wg = 174U, bw_wb = 18U;
        const uint8_t *bw_tone   = c3m1_color_bw_tone_lut(g_cfg.color_mode);
        if (bw_tone != NULL)
        {
            c3m1_color_bw_weights(g_cfg.color_mode, &bw_wr, &bw_wg, &bw_wb);
        }
        else if (c3m1_lut_is_mono_dedic())
        {
            (void)c3m1_lut_get_mono_params(g_cfg.lut_strength, &bw_wr, &bw_wg, &bw_wb, &bw_tone);
        }
        uint8_t *fb[4];
        for (uint8_t f = 0U; f < nf; f++)
        {
            fb[f] = scratch + (uint32_t)(f * 2U) * C3M1_DNG_RAW_W;
        }
        c3m1_lens_warp_t hdr_warp;
        uint8_t *ring16  = NULL;
        uint16_t next_src_ty = 0U;
        uint32_t fb_end  = (uint32_t)nf * 2UL * C3M1_DNG_RAW_W;
        if (distort != 0 && work_scratch_sz >= (fb_end + 17UL * C3M1_DNG_THUMB_W * 3UL))
        {
            ring16 = scratch + fb_end;
            c3m1_lens_warp_init(&hdr_warp, distort, cx_off, cy_off);
        }
        uint8_t *row_stage = scratch + fb_end + ((ring16 != NULL) ? (16UL * C3M1_DNG_THUMB_W * 3UL) : 0UL);

        fifo_prepare_read();

        for (uint16_t ty = 0U; ty < C3M1_DNG_THUMB_H; ty++)
        {
            uint16_t req = (ring16 != NULL) ? thumb_req_max_src_ty(ty, &hdr_warp) : ty;
            while (next_src_ty <= req && next_src_ty < C3M1_DNG_THUMB_H)
            {
                uint32_t row_off = C3M1_DNG_RAW_OFFSET + (uint32_t)next_src_ty * 4UL * C3M1_DNG_RAW_W;
                for (uint8_t f = 0U; f + 1U < nf; f++)
                {
                    UINT br = 0U;
                    if (f_lseek(&tf[f], row_off) != FR_OK ||
                        f_read(&tf[f], fb[f], C3M1_DNG_RAW_W * 2U, &br) != FR_OK ||
                        br != (C3M1_DNG_RAW_W * 2U))
                    {
                        err = 10U;
                        break;
                    }
                }
                if (err != 0U) break;

                fifo_read_bytes(fb[nf - 1U], C3M1_DNG_RAW_W * 2U);
                if (next_src_ty + 1U < C3M1_DNG_THUMB_H)
                {
                    fifo_skip_bytes(2UL * C3M1_DNG_RAW_W);
                }

                uint8_t *dst_row = (ring16 != NULL)
                                 ? (ring16 + (uint32_t)(next_src_ty & 15U) * (C3M1_DNG_THUMB_W * 3U))
                                 : row_stage;
                uint16_t py = (uint16_t)(next_src_ty * 4U);
                for (uint16_t tx = 0U; tx < C3M1_DNG_THUMB_W; tx++)
                {
                    uint16_t x = (uint16_t)(tx * 4U);
                    const uint8_t *fptrs[4];
                    for (uint8_t f = 0U; f < nf; f++) fptrs[f] = fb[f] + x;
                    uint16_t block[4];
                    hdr_merge_block(fptrs, lin_f, nf, ratio_q8, bl4, wl, block);
                    uint32_t r16 = block[1];
                    uint32_t g16 = ((uint32_t)block[0] + (uint32_t)block[3] + 1UL) >> 1;
                    uint32_t b16 = block[2];
                    if (aa_en)
                    {
                        /* Free horizontal AA: average right-half 2x2 block (already in SRAM, 0 extra I/O) */
                        for (uint8_t f = 0U; f < nf; f++) fptrs[f] = fb[f] + x + 2U;
                        uint16_t block2[4];
                        hdr_merge_block(fptrs, lin_f, nf, ratio_q8, bl4, wl, block2);
                        r16 = (r16 + (uint32_t)block2[1] + 1UL) >> 1;
                        g16 = (g16 + (((uint32_t)block2[0] + (uint32_t)block2[3] + 1UL) >> 1) + 1UL) >> 1;
                        b16 = (b16 + (uint32_t)block2[2] + 1UL) >> 1;
                    }
                    uint8_t sr, sg, sb;
                    if (vig_scale != 0UL)
                    {
                        uint32_t gq8 = c3m1_lens_vig_gain_q8_ex((uint16_t)(x + 1U), py, vig_cx, vig_cy, vig_scale);
                        r16 = (r16 * gq8 + 128UL) >> 8;
                        g16 = (g16 * gq8 + 128UL) >> 8;
                        b16 = (b16 * gq8 + 128UL) >> 8;
                        if (r16 > wl) r16 = wl;
                        if (g16 > wl) g16 = wl;
                        if (b16 > wl) b16 = wl;
                    }
                    if (bw_tone != NULL)
                    {
                        uint8_t y8 = c3m1_color_hdr_to_bw_y8_w((uint16_t)r16, (uint16_t)g16, (uint16_t)b16,
                                                               g_wb_r_q8, g_wb_b_q8, ref_white, (uint32_t)wl,
                                                               bw_wr, bw_wg, bw_wb, s_srgb_lut);
                        sr = bw_tone[y8];
                        sg = sr;
                        sb = sr;
                    }
                    else
                    {
                        c3m1_color_hdr_to_srgb8_ccm((uint16_t)r16, (uint16_t)g16, (uint16_t)b16,
                                                    g_wb_r_q8, g_wb_b_q8, ref_white, (uint32_t)wl,
                                                    &hdr_ccm, s_srgb_lut, &sr, &sg, &sb);
                        if (c3m1_lut_is_active())
                        {
                            c3m1_lut_apply_rgb8(&sr, &sg, &sb, g_cfg.lut_strength);
                        }
                    }
                    dst_row[tx * 3U + 0U] = sr;
                    dst_row[tx * 3U + 1U] = sg;
                    dst_row[tx * 3U + 2U] = sb;
                }
                next_src_ty++;
            }
            if (err != 0U) break;

            if (ring16 != NULL)
            {
                thumb_warp_row_rgb888(row_stage, ring16, ty, &hdr_warp);
            }

            uint16_t src = 0U;
            const uint16_t row_bytes = C3M1_DNG_THUMB_W * 3U; /* 480 B */
            while (src < row_bytes)
            {
                uint16_t take = (uint16_t)(row_bytes - src);
                uint16_t room = (uint16_t)(hdr_io_cap - hdr_io_idx);
                if (take > room) take = room;
                memcpy(&s_sd_io_buf[hdr_io_idx], &row_stage[src], take);
                hdr_io_idx = (uint16_t)(hdr_io_idx + take);
                src        = (uint16_t)(src + take);
                if (hdr_io_idx == hdr_io_cap)
                {
                    UINT written = 0U;
                    if (f_write(&file, s_sd_io_buf, hdr_io_cap, &written) != FR_OK || written != hdr_io_cap)
                    {
                        err = 11U;
                        break;
                    }
                    hdr_io_idx = 0U;
                    if ((HAL_GetTick() - *last_led_tick) >= 80UL)
                    {
                        LED1_TOGGLE();
                        *last_led_tick = HAL_GetTick();
                    }
                }
            }
            if (err != 0U) break;
        }
    }

    /* 3. Pass 2: Stream full 644x480 16-bit LE merged linear Bayer RAW with multi-pair SD batch reads */
    if (err == 0U)
    {
        const uint16_t pair_in_bytes  = 2U * C3M1_DNG_RAW_W; /* 1,288 B */
        const uint16_t pair_out_bytes = 4U * C3M1_DNG_RAW_W; /* 2,576 B */
        uint16_t batch_pairs = (uint16_t)((work_scratch_sz - pair_out_bytes) / ((uint32_t)nf * pair_in_bytes));
        if (batch_pairs < 1U) batch_pairs = 1U;
        if (batch_pairs > 8U) batch_pairs = 8U;
        const uint32_t batch_stride = (uint32_t)batch_pairs * pair_in_bytes;

        uint8_t *rb[4];
        for (uint8_t f = 0U; f < nf; f++)
        {
            rb[f] = scratch + (uint32_t)f * batch_stride;
        }
        uint8_t *pair_stage = scratch + (uint32_t)nf * batch_stride; /* 2,576 B */

        for (uint8_t f = 0U; f + 1U < nf; f++)
        {
            if (f_lseek(&tf[f], C3M1_DNG_RAW_OFFSET) != FR_OK)
            {
                err = 12U;
                break;
            }
        }
        if (err == 0U)
        {
            fifo_prepare_read();
            uint16_t io_idx = hdr_io_idx; /* Carry Pass 1 256 B tail -> exact 165 x 4,096 B writes */

            for (uint16_t row = 0U; row < C3M1_DNG_RAW_H; )
            {
                uint16_t rem_pairs = (uint16_t)((C3M1_DNG_RAW_H - row) >> 1);
                uint16_t cur_pairs = (rem_pairs < batch_pairs) ? rem_pairs : batch_pairs;
                uint32_t chunk_in  = (uint32_t)cur_pairs * pair_in_bytes;

                for (uint8_t f = 0U; f + 1U < nf; f++)
                {
                    UINT bytes = 0U;
                    if (f_read(&tf[f], rb[f], chunk_in, &bytes) != FR_OK || bytes != chunk_in)
                    {
                        err = 13U;
                        break;
                    }
                }
                if (err != 0U) break;
                fifo_read_bytes(rb[nf - 1U], chunk_in);

                for (uint16_t p = 0U; p < cur_pairs; p++)
                {
                    uint32_t p_off = (uint32_t)p * pair_in_bytes;
                    for (uint16_t col = 0U; col < C3M1_DNG_RAW_W; col += 2U)
                    {
                        const uint8_t *fptrs[4];
                        for (uint8_t f = 0U; f < nf; f++) fptrs[f] = rb[f] + p_off + col;
                        uint16_t block[4];
                        hdr_merge_block(fptrs, lin_f, nf, ratio_q8, bl4, wl, block);
                        for (uint8_t phase = 0U; phase < 4U; phase++)
                        {
                            uint16_t dst = (uint16_t)(2U * (col + (phase & 1U)) +
                                                      (uint16_t)(phase >> 1) * pair_in_bytes);
                            pair_stage[dst]      = (uint8_t)(block[phase] & 0xFFU);
                            pair_stage[dst + 1U] = (uint8_t)(block[phase] >> 8);
                        }
                    }

                    uint16_t src = 0U;
                    while (src < pair_out_bytes)
                    {
                        uint16_t take = (uint16_t)(pair_out_bytes - src);
                        uint16_t room = (uint16_t)(hdr_io_cap - io_idx);
                        if (take > room) take = room;
                        memcpy(&s_sd_io_buf[io_idx], &pair_stage[src], take);
                        io_idx = (uint16_t)(io_idx + take);
                        src    = (uint16_t)(src + take);
                        if (io_idx == hdr_io_cap)
                        {
                            UINT written = 0U;
                            if (f_write(&file, s_sd_io_buf, hdr_io_cap, &written) != FR_OK || written != hdr_io_cap)
                            {
                                err = 15U;
                                break;
                            }
                            io_idx = 0U;
                            if ((HAL_GetTick() - *last_led_tick) >= 80UL)
                            {
                                LED1_TOGGLE();
                                *last_led_tick = HAL_GetTick();
                            }
                        }
                    }
                    if (err != 0U) break;
                }
                if (err != 0U) break;
                row = (uint16_t)(row + cur_pairs * 2U);
            }

            if (err == 0U && io_idx > 0U)
            {
                UINT written = 0U;
                if (f_write(&file, s_sd_io_buf, io_idx, &written) != FR_OK || written != io_idx)
                {
                    err = 15U;
                }
            }
            if (err == 0U && !c3m1_dng_write_look_tail(hdr_look, s_sd_io_buf, hdr_io_cap, dng_sd_write_cb, &file))
            {
                err = 15U;
            }
        }
    }

    if (out_open && f_close(&file) != FR_OK && err == 0U) err = 16U;
    if (out_open && err != 0U)
    {
        (void)f_unlink(path_out);
    }
    if (tf != NULL)
    {
        for (uint8_t f = 0U; f < 3U; f++)
        {
            if (tf_open[f]) (void)f_close(&tf[f]);
        }
    }

    if (err == 0U)
    {
        C3M1_LOG("Saved HDR%u %s (+%uF, Q8=%lu/%lu/%lu, WL=%u, BEV=%+ld.%02ldEV, %lums)\r\n",
               (unsigned int)(8U + 2U * nf), path_out, (unsigned int)nf,
               (unsigned long)ratio_q8[0], (unsigned long)ratio_q8[1], (unsigned long)ratio_q8[2],
               (unsigned int)wl,
               (long)(bev_x100 / 100), (long)((bev_x100 < 0 ? -bev_x100 : bev_x100) % 100),
               (unsigned long)(HAL_GetTick() - t_all));
    }
    return err;
}

static uint8_t __attribute__((optimize("O2"))) camera_take_hdr_photo(void)
{
    const uint8_t nf = (g_hdr_mode == C3M1_HDR_16B_4F) ? 4U
                     : ((g_hdr_mode == C3M1_HDR_14B_3F) ? 3U : 2U);
    uint32_t last_led_tick = HAL_GetTick();

    /* Respect exact current ISO, shutter (manual or AUTO + EXP COMP + METER MODE), and WB */
    uint8_t  cap_gain_reg = (g_iso_idx == 0U)
                          ? ov7725_gain_q4_to_reg(g_auto_gain_q4)
                          : ov7725_iso_to_gain_reg(g_iso_idx);
    uint8_t  cap_gain_x   = (g_iso_idx == 0U)
                          ? (uint8_t)((g_auto_gain_q4 + 8U) >> 4)
                          : (uint8_t)(1U << (g_iso_idx - 1U));
    if (cap_gain_x < 1U) cap_gain_x = 1U;
    uint16_t bl4[4];
    c3m1_black_level_grbg12(cap_gain_x, bl4);

    uint32_t base_lines = ov7725_is_auto_shutter(g_dial_pos)
                        ? (uint32_t)g_auto_aec
                        : ov7725_get_manual_aec_fast(g_dial_pos);
    if (base_lines < 1UL) base_lines = 1UL;

    uint32_t e_req[4];
    hdr_build_bracket(nf, base_lines, e_req);

    c3m1_datetime_t cap_dt;
    char day_dir[24];
    char paths[4][64];
    char path_out[64];
    c3m1_clock_get_datetime(&cap_dt);
    if (!sd_ensure_photo_day_dir(&cap_dt, day_dir, sizeof(day_dir)))
    {
        led1_blink_error();
        return 1U;
    }

    uint16_t prev_count  = shutter_count_load();
    uint16_t count_tmp   = shutter_count_add(prev_count, 1U);
    uint16_t shots_fired = 0U;

    for (uint8_t f = 0U; f < nf; f++)
    {
        snprintf(paths[f], sizeof(paths[f]), "%s/CDI%05u_%u.dng",
                 day_dir, (unsigned int)count_tmp, (unsigned int)f);
    }
    snprintf(path_out, sizeof(path_out), "%s/CDI%05u_hdr.dng", day_dir, (unsigned int)count_tmp);

    c3m1_dng_lens_t cap_lens;
    camera_get_dng_lens(&cap_lens);

    osd_draw_bar("HDR ", YELLOW);
    uint8_t err = hdr_capture_and_merge_one(nf, e_req, base_lines, cap_gain_reg, bl4,
                                            paths, path_out, 1U, NULL, &cap_lens, "HDR",
                                            &shots_fired, &last_led_tick);

    if (err == 0U && g_cfg.del_hdr_brk)
    {
        for (uint8_t f = 0U; f < nf; f++)
        {
            (void)f_unlink(paths[f]);
        }
    }

    if (shots_fired > 0U)
    {
        uint16_t new_count = shutter_count_add(prev_count, shots_fired);
        ShutterCount = new_count;
        shutter_count_save(new_count);
    }

    vsync_reset_idle();

    if (err != 0U)
    {
        C3M1_LOG("HDR err:%u\r\n", (unsigned int)err);
        led1_blink_error();
        return err;
    }

    LED1(1);
    return 0U;
}

/* ======================== 3-Frame AEB (0 / -2 / +2 EV, No HDR Merge) ======================== */
static uint8_t aeb_save_frame(const char *stem, const uint16_t bl4[4],
                              uint32_t frame_fast_lines, uint32_t base_lines,
                              const c3m1_dng_lens_t *lens, uint32_t *last_led_tick)
{
    c3m1_dng_exif_t fexif;
    camera_build_capture_exif((frame_fast_lines == base_lines) ? 0UL : frame_fast_lines, &fexif);
    int32_t brk_ev_x100 = hdr_ratio_to_ev_x100(frame_fast_lines, base_lines);
    int32_t brk_thirds  = (brk_ev_x100 >= 0) ? ((brk_ev_x100 * 3 + 50) / 100)
                                             : ((brk_ev_x100 * 3 - 50) / 100);
    fexif.ev_num += brk_thirds;

    uint8_t want_dng = (g_cfg.save_mode != C3M1_SAVE_JPG) ? 1U : 0U;
    uint8_t want_jpg = (g_cfg.save_mode != C3M1_SAVE_DNG) ? 1U : 0U;
    char    path[64];

    if (want_dng)
    {
        snprintf(path, sizeof(path), "%s.dng", stem);
        FRESULT fres = f_open(&file, path, FA_CREATE_ALWAYS | FA_WRITE);
        if (fres != FR_OK)
        {
            C3M1_LOG("AEB DNG open err:%d (%s)\r\n", fres, path);
            return 0U;
        }
        uint8_t ok   = save_dng_from_fifo(&file, bl4, &fexif, lens, last_led_tick);
        FRESULT cres = f_close(&file);
        if (!ok || cres != FR_OK)
        {
            (void)f_unlink(path);
            return 0U;
        }
    }

    if (want_jpg)
    {
        uint32_t jpg_bytes = 0UL;
        snprintf(path, sizeof(path), "%s.jpg", stem);
        FRESULT fres = f_open(&file, path, FA_CREATE_ALWAYS | FA_WRITE);
        if (fres != FR_OK)
        {
            C3M1_LOG("AEB JPG open err:%d (%s)\r\n", fres, path);
            return 0U;
        }
        uint8_t ok   = save_jpg_from_fifo(&file, bl4, &fexif, last_led_tick, &jpg_bytes);
        FRESULT cres = f_close(&file);
        if (!ok || cres != FR_OK)
        {
            (void)f_unlink(path);
            return 0U;
        }
    }

    return 1U;
}

static uint8_t __attribute__((optimize("O2"))) camera_take_aeb_photo(void)
{
    uint32_t t_all = HAL_GetTick();
    (void)t_all;
    uint32_t last_led_tick = t_all;

    /* Respect exact current ISO, shutter (manual or AUTO + EXP COMP + METER MODE), and WB */
    uint8_t  cap_gain_reg = (g_iso_idx == 0U)
                          ? ov7725_gain_q4_to_reg(g_auto_gain_q4)
                          : ov7725_iso_to_gain_reg(g_iso_idx);
    uint8_t  cap_gain_x   = (g_iso_idx == 0U)
                          ? (uint8_t)((g_auto_gain_q4 + 8U) >> 4)
                          : (uint8_t)(1U << (g_iso_idx - 1U));
    if (cap_gain_x < 1U) cap_gain_x = 1U;
    uint16_t bl4[4];
    c3m1_black_level_grbg12(cap_gain_x, bl4);

    uint32_t base_lines = ov7725_is_auto_shutter(g_dial_pos)
                        ? (uint32_t)g_auto_aec
                        : ov7725_get_manual_aec_fast(g_dial_pos);
    if (base_lines < 1UL) base_lines = 1UL;

    uint32_t e_req[4];
    uint32_t e_act[3] = { 1UL, 4UL, 16UL };
    hdr_build_bracket(3U, base_lines, e_req);

    c3m1_datetime_t cap_dt;
    char day_dir[24];
    char stems[3][56];
    c3m1_clock_get_datetime(&cap_dt);
    if (!sd_ensure_photo_day_dir(&cap_dt, day_dir, sizeof(day_dir)))
    {
        led1_blink_error();
        return 1U;
    }

    uint16_t prev_count  = shutter_count_load();
    uint16_t count_tmp   = shutter_count_add(prev_count, 1U);
    uint16_t shots_fired = 0U;
    uint8_t  err         = 0U;

    /* Same filename numbering as HDR (_0 = -2EV, _1 = 0EV, _2 = +2EV), without _hdr merge */
    for (uint8_t f = 0U; f < 3U; f++)
    {
        snprintf(stems[f], sizeof(stems[f]), "%s/CDI%05u_%u",
                 day_dir, (unsigned int)count_tmp, (unsigned int)f);
    }

    c3m1_dng_lens_t cap_lens;
    camera_get_dng_lens(&cap_lens);

    osd_draw_bar("AEB ", YELLOW);

    /* Frame 1/3: metered 0 EV (_1) first for minimal lag */
    osd_draw_center_box("AEB 1/3...", YELLOW);
    uint8_t aeb_ok;
    if (e_req[1] == base_lines && !camera_needs_slow_capture())
    {
        aeb_ok   = hdr_capture_metered_frame();
        e_act[1] = base_lines;
    }
    else
    {
        aeb_ok = hdr_capture_frame_to_fifo(e_req[1], cap_gain_reg, &e_act[1]);
    }
    if (!aeb_ok)
    {
        err = C3M1_CAPTURE_SENSOR_TIMEOUT;
    }
    else
    {
        shots_fired++;
        if (!aeb_save_frame(stems[1], bl4, e_act[1], base_lines, &cap_lens, &last_led_tick))
        {
            err = 1U;
        }
    }

    /* Frame 2/3: underexposed -2 EV (_0) */
    if (err == 0U)
    {
        osd_draw_center_box("AEB 2/3...", YELLOW);
        if (!hdr_capture_frame_to_fifo(e_req[0], cap_gain_reg, &e_act[0]))
        {
            err = C3M1_CAPTURE_SENSOR_TIMEOUT;
        }
        else
        {
            shots_fired++;
            if (!aeb_save_frame(stems[0], bl4, e_act[0], base_lines, &cap_lens, &last_led_tick))
            {
                err = 2U;
            }
        }
    }

    /* Frame 3/3: overexposed +2 EV (_2) */
    if (err == 0U)
    {
        osd_draw_center_box("AEB 3/3...", YELLOW);
        if (!hdr_capture_frame_to_fifo(e_req[2], cap_gain_reg, &e_act[2]))
        {
            err = C3M1_CAPTURE_SENSOR_TIMEOUT;
        }
        else
        {
            shots_fired++;
        }
    }

    /* Restore normal viewfinder exposure while AL422B holds frame 3 (or on early error) */
    raw_apply_preview_exposure(1U);

    if (err == 0U)
    {
        if (!aeb_save_frame(stems[2], bl4, e_act[2], base_lines, &cap_lens, &last_led_tick))
        {
            err = 3U;
        }
    }

    if (shots_fired > 0U)
    {
        uint16_t new_count = shutter_count_add(prev_count, shots_fired);
        ShutterCount = new_count;
        shutter_count_save(new_count);
    }

    vsync_reset_idle();

    if (err != 0U)
    {
        C3M1_LOG("AEB err:%u\r\n", (unsigned int)err);
        led1_blink_error();
        return err;
    }

    C3M1_LOG("Saved AEB3 %s/CDI%05u_0..2 (+3F, %lums)\r\n",
           day_dir, (unsigned int)count_tmp, (unsigned long)(HAL_GetTick() - t_all));
    LED1(1);
    return 0U;
}

/* ======================== JSR Super-Resolution Burst (+ Dark Frame) ======================== */
static uint8_t jsr_latch_next_frame(uint32_t actual_lines)
{
    vsync_reset_idle();

    uint32_t frame_lines = (actual_lines > 490UL) ? (actual_lines + 50UL) : 510UL;
    uint32_t max_wait_ms = (frame_lines * 2000UL) / OV7725_LINES_PER_SEC + 600UL;
    if (!wait_vsync_state(2U, max_wait_ms))
    {
        vsync_reset_idle();
        return 0U;
    }

    __disable_irq();
    OV7725_WEN(0);
    g_vsync_state = 2;
    __enable_irq();
    return 1U;
}

/*
 * Modal prompt after N light frames finish: instructs user to completely cover the lens
 * and press SHOT for the matched-exposure dark frame (or ASA to skip).
 * Returns 1 = capture dark frame, 0 = user skipped, 2 = SD removed.
 */
static uint8_t jsr_wait_dark_frame_prompt(uint8_t saved_lights, uint8_t total_lights)
{
    char done_msg[36];
    snprintf(done_msg, sizeof(done_msg), "Saved %u/%u light frames",
             (unsigned int)saved_lights, (unsigned int)total_lights);

    g_back_color = BLACK;
    lcd_fill(14, 42, 305, 198, BLACK);
    lcd_draw_rectangle(14, 42, 305, 198, YELLOW);
    lcd_draw_hline(15, 70, 290, CYAN);
    lcd_show_string(104, 48, 160, 16, 16, "JSR DARK FRAME", CYAN);
    lcd_show_string(76,  80, 180, 16, 16, "COVER LENS COMPLETELY", RED);
    lcd_show_string(67, 106, 200, 12, 12, "Block all light before shooting", YELLOW);
    lcd_show_string(67, 130, 200, 12, 12, "SHOT : Capture final dark frame", WHITE);
    lcd_show_string(94, 148, 160, 12, 12, "ASA  : Skip dark frame", GRAY);
    lcd_show_string((uint16_t)(160U - strlen(done_msg) * 3U), 174, 240, 12, 12, done_msg, GREEN);
    osd_draw_bar("DARK", YELLOW);

    key_init_state();
    uint32_t last_led_tick = HAL_GetTick();
    LED1(0);

    for (;;)
    {
        if (!sd_card_is_present())
        {
            LED1(1);
            g_sd_ready = 0;
            lcd_fill(14, 42, 305, 198, BLACK);
            osd_show_toast("NO SD CARD!", RED, TOAST_DURATION_MS);
            return 2U;
        }

        uint32_t now = HAL_GetTick();
        g_last_activity_tick = now; /* Never auto-sleep while user is covering lens */

        uint8_t evts = key_poll_events();
        if (evts & BTN_EVT_SHOT)
        {
            key_init_state();
            LED1(0);
            lcd_fill(14, 42, 305, 198, BLACK);
            return 1U;
        }
        if (evts & (BTN_EVT_ISO | BTN_EVT_ISO_LONG))
        {
            key_init_state();
            LED1(1);
            lcd_fill(14, 42, 305, 198, BLACK);
            return 0U;
        }

        if ((now - last_led_tick) >= 500UL)
        {
            LED1_TOGGLE();
            last_led_tick = now;
        }

        delay_ms(20);
    }
}

static uint8_t __attribute__((optimize("O2"))) camera_take_jsr_burst(void)
{
    const uint8_t n_lights = jsr_frame_count(g_jsr_mode);
    const uint8_t use_hdr  = (g_hdr_mode != C3M1_HDR_OFF) ? 1U : 0U;
    const uint8_t hdr_nf   = (g_hdr_mode == C3M1_HDR_16B_4F) ? 4U
                           : ((g_hdr_mode == C3M1_HDR_14B_3F) ? 3U : 2U);
    uint32_t t_all         = HAL_GetTick();
    uint32_t last_led_tick = t_all;

    /* Lock ISO, shutter lines, black levels, and AWB gains ONCE for the entire burst + dark frame */
    uint8_t  cap_gain_reg = (g_iso_idx == 0U)
                          ? ov7725_gain_q4_to_reg(g_auto_gain_q4)
                          : ov7725_iso_to_gain_reg(g_iso_idx);
    uint8_t  cap_gain_x   = (g_iso_idx == 0U)
                          ? (uint8_t)((g_auto_gain_q4 + 8U) >> 4)
                          : (uint8_t)(1U << (g_iso_idx - 1U));
    if (cap_gain_x < 1U) cap_gain_x = 1U;
    uint16_t bl4[4];
    c3m1_black_level_grbg12(cap_gain_x, bl4);

    uint32_t base_lines = ov7725_is_auto_shutter(g_dial_pos)
                        ? (uint32_t)g_auto_aec
                        : ov7725_get_manual_aec_fast(g_dial_pos);
    if (base_lines < 1UL) base_lines = 1UL;

    uint32_t e_req[4];
    if (use_hdr)
    {
        hdr_build_bracket(hdr_nf, base_lines, e_req);
    }

    c3m1_datetime_t cap_dt;
    char day_dir[24];
    char jsr_dir[40];
    char path_out[64];
    char sub_paths[4][64];

    c3m1_clock_get_datetime(&cap_dt);
    if (!sd_ensure_photo_day_dir(&cap_dt, day_dir, sizeof(day_dir)))
    {
        led1_blink_error();
        return 1U;
    }

    uint16_t prev_count  = shutter_count_load();
    uint16_t first_id    = shutter_count_add(prev_count, 1U);
    uint16_t cur_id      = first_id;
    uint16_t shots_fired = 0U;

    /* Folder named after the first frame + burst count suffix: CDIxxxxx_7 / _14 / _30 */
    snprintf(jsr_dir, sizeof(jsr_dir), "%s/CDI%05u_%u",
             day_dir, (unsigned int)first_id, (unsigned int)n_lights);
    FRESULT dres = f_mkdir(jsr_dir);
    if (dres != FR_OK && dres != FR_EXIST)
    {
        C3M1_LOG("JSR mkdir err:%d (%s)\r\n", dres, jsr_dir);
        led1_blink_error();
        return 1U;
    }

    c3m1_dng_lens_t cap_lens;
    camera_get_dng_lens(&cap_lens);

    hdr_lock_t hdr_lock;
    memset(&hdr_lock, 0, sizeof(hdr_lock));

    uint16_t hdr_set_ids[31]; /* Track completed HDR set IDs (<=30 light + 1 dark) for post-burst cleanup */
    uint8_t  hdr_set_cnt   = 0U;
    uint32_t locked_actual = base_lines;
    uint8_t  saved_lights  = 0U;
    uint8_t  err           = 0U;
    uint8_t  cancelled     = 0U;
    char     step_msg[24];

    osd_draw_bar("JSR ", CYAN);
    key_init_state();

    /* 1. Capture N locked-exposure light frames inside CDIxxxxx_<N>/ (identical naming to normal / HDR) */
    for (uint8_t i = 0U; i < n_lights; i++)
    {
        if (!sd_card_is_present())
        {
            g_sd_ready = 0;
            err = 1U;
            break;
        }
        if (i > 0U && (key_poll_events() & (BTN_EVT_ISO | BTN_EVT_ISO_LONG)))
        {
            cancelled = 1U;
            break;
        }

        g_last_activity_tick = HAL_GetTick();

        if (use_hdr)
        {
            char prefix[16];
            snprintf(prefix, sizeof(prefix), "J%u/%u", (unsigned int)(i + 1U), (unsigned int)n_lights);
            for (uint8_t f = 0U; f < hdr_nf; f++)
            {
                snprintf(sub_paths[f], sizeof(sub_paths[f]), "%s/CDI%05u_%u.dng",
                         jsr_dir, (unsigned int)cur_id, (unsigned int)f);
            }
            snprintf(path_out, sizeof(path_out), "%s/CDI%05u_hdr.dng", jsr_dir, (unsigned int)cur_id);
            err = hdr_capture_and_merge_one(hdr_nf, e_req, base_lines, cap_gain_reg, bl4,
                                            sub_paths, path_out, 0U, &hdr_lock, &cap_lens, prefix,
                                            &shots_fired, &last_led_tick);
            if (err != 0U)
            {
                break;
            }
            if (hdr_set_cnt < 31U)
            {
                hdr_set_ids[hdr_set_cnt++] = cur_id;
            }
            cur_id = shutter_count_add(cur_id, hdr_nf);
        }
        else
        {
            snprintf(step_msg, sizeof(step_msg), "JSR %u/%u...",
                     (unsigned int)(i + 1U), (unsigned int)n_lights);
            osd_draw_center_box(step_msg, YELLOW);
            snprintf(path_out, sizeof(path_out), "%s/CDI%05u.dng", jsr_dir, (unsigned int)cur_id);

            if (i == 0U)
            {
                if (!hdr_capture_frame_to_fifo(base_lines, cap_gain_reg, &locked_actual))
                {
                    err = C3M1_CAPTURE_SENSOR_TIMEOUT;
                    break;
                }
            }
            else
            {
                if (!jsr_latch_next_frame(locked_actual))
                {
                    err = C3M1_CAPTURE_SENSOR_TIMEOUT;
                    break;
                }
            }
            shots_fired++;

            if (!hdr_save_frame_dng(path_out, bl4, locked_actual, base_lines, &cap_lens, &last_led_tick))
            {
                err = 2U;
                break;
            }
            cur_id = shutter_count_add(cur_id, 1U);
        }
        saved_lights++;
    }

    /* 2. Prompt user to cover lens completely and press SHOT for matched dark frame (CDIxxxxx_dark.dng, no lens opcodes) */
    uint8_t dark_saved = 0U;
    if (err == 0U && !cancelled)
    {
        uint8_t choice = jsr_wait_dark_frame_prompt(saved_lights, n_lights);
        if (choice == 2U)
        {
            err = 1U;
        }
        else if (choice == 1U)
        {
            snprintf(path_out, sizeof(path_out), "%s/CDI%05u_dark.dng", jsr_dir, (unsigned int)cur_id);
            osd_draw_bar("DARK", YELLOW);
            if (use_hdr)
            {
                for (uint8_t f = 0U; f < hdr_nf; f++)
                {
                    snprintf(sub_paths[f], sizeof(sub_paths[f]), "%s/CDI%05u_%u.dng",
                             jsr_dir, (unsigned int)cur_id, (unsigned int)f);
                }
                err = hdr_capture_and_merge_one(hdr_nf, e_req, base_lines, cap_gain_reg, bl4,
                                                sub_paths, path_out, 0U, &hdr_lock, NULL, "DARK",
                                                &shots_fired, &last_led_tick);
                if (err == 0U && hdr_set_cnt < 31U)
                {
                    hdr_set_ids[hdr_set_cnt++] = cur_id;
                    cur_id = shutter_count_add(cur_id, hdr_nf);
                }
            }
            else
            {
                osd_draw_center_box("DARK FRAME...", YELLOW);
                if (!hdr_capture_frame_to_fifo(base_lines, cap_gain_reg, &locked_actual))
                {
                    err = C3M1_CAPTURE_SENSOR_TIMEOUT;
                }
                else
                {
                    shots_fired++;
                    if (!hdr_save_frame_dng(path_out, bl4, locked_actual, base_lines, NULL, &last_led_tick))
                    {
                        err = 3U;
                    }
                    else
                    {
                        cur_id = shutter_count_add(cur_id, 1U);
                    }
                }
            }
            if (err == 0U)
            {
                dark_saved = 1U;
            }
        }
    }

    /* 3. After ALL frames & merges finish, optionally delete HDR bracket sub-frames (_0.._(nf-1)) */
    if (use_hdr && g_cfg.del_hdr_brk && hdr_set_cnt > 0U && sd_card_is_present())
    {
        osd_draw_center_box("CLEANING...", CYAN);
        for (uint8_t k = 0U; k < hdr_set_cnt; k++)
        {
            for (uint8_t f = 0U; f < hdr_nf; f++)
            {
                snprintf(path_out, sizeof(path_out), "%s/CDI%05u_%u.dng",
                         jsr_dir, (unsigned int)hdr_set_ids[k], (unsigned int)f);
                (void)f_unlink(path_out);
            }
        }
    }

    /* Restore normal viewfinder exposure & persist exact exposed frame count in one Flash write */
    raw_apply_preview_exposure(1U);
    if (shots_fired > 0U)
    {
        uint16_t new_count = shutter_count_add(prev_count, shots_fired);
        ShutterCount = new_count;
        shutter_count_save(new_count);
    }

    vsync_reset_idle();

    if (cancelled)
    {
        LED1(1);
        snprintf(step_msg, sizeof(step_msg), "JSR STOP (%uF)", (unsigned int)saved_lights);
        osd_show_toast(step_msg, ORANGE, 1200U);
        C3M1_LOG("JSR cancelled at %u/%u frames (%s)\r\n",
               (unsigned int)saved_lights, (unsigned int)n_lights, jsr_dir);
        return C3M1_CAPTURE_CANCELLED;
    }

    if (err != 0U)
    {
        C3M1_LOG("JSR err:%u after %u/%u frames (%s)\r\n",
               (unsigned int)err, (unsigned int)saved_lights, (unsigned int)n_lights, jsr_dir);
        led1_blink_error();
        return err;
    }

    LED1(1);
    if (dark_saved)
    {
        snprintf(step_msg, sizeof(step_msg), "JSR %uF+DARK OK", (unsigned int)saved_lights);
    }
    else
    {
        snprintf(step_msg, sizeof(step_msg), "JSR %uF (NO DARK)", (unsigned int)saved_lights);
    }
    osd_show_toast(step_msg, GREEN, 1500U);
    C3M1_LOG("Saved JSR %s (%u light%s, HDR=%u, ISO=%ux, %lums)\r\n",
           jsr_dir, (unsigned int)saved_lights, dark_saved ? "+1 dark" : " (no dark)",
           (unsigned int)(use_hdr ? (8U + 2U * hdr_nf) : 10U),
           (unsigned int)cap_gain_x, (unsigned long)(HAL_GetTick() - t_all));
    return 0U;
}

/*
 * Non-blocking 3-second tripod self-timer before HDR / JSR capture:
 *   - Displays "<TAG> DELAY 3s/2s/1s" with classic self-timer LED1 blink cadence
 *     (slow 2 Hz on 3s/2s, fast 5 Hz on final 1s).
 *   - Pressing ASA, FILM lever, or 4X cancels cleanly without tripping shutter.
 *   - Returns 1 when countdown finishes, 0 if cancelled or SD removed.
 */
static uint8_t hdr_wait_shutter_delay(const char *tag)
{
    uint32_t start_tick    = HAL_GetTick();
    uint32_t last_led_tick = start_tick;
    uint32_t last_sec      = 0UL;

    key_init_state();
    osd_draw_bar("DLY ", YELLOW);
    LED1(0); /* Start ON */

    for (;;)
    {
        if (!sd_card_is_present())
        {
            LED1(1);
            g_sd_ready = 0;
            osd_show_toast("NO SD CARD!", RED, TOAST_DURATION_MS);
            return 0U;
        }

        uint8_t evts = key_poll_events();
        if (evts & (BTN_EVT_ISO | BTN_EVT_ISO_LONG |
                    BTN_EVT_FILM | BTN_EVT_FILM_LONG |
                    BTN_EVT_4X | BTN_EVT_4X_LONG))
        {
            char cmsg[24];
            LED1(1);
            key_init_state();
            snprintf(cmsg, sizeof(cmsg), "%s CANCELLED", tag);
            osd_show_toast(cmsg, ORANGE, 800U);
            return 0U;
        }

        uint32_t now     = HAL_GetTick();
        uint32_t elapsed = now - start_tick;
        if (elapsed >= HDR_SHUTTER_DELAY_MS)
        {
            break;
        }

        uint32_t rem_ms  = HDR_SHUTTER_DELAY_MS - elapsed;
        uint32_t sec_rem = (rem_ms + 999UL) / 1000UL;
        if (sec_rem != last_sec)
        {
            char msg[24];
            last_sec = sec_rem;
            snprintf(msg, sizeof(msg), "%s DELAY %lus", tag, (unsigned long)sec_rem);
            osd_draw_center_box(msg, YELLOW);
        }

        uint32_t blink_ms = (rem_ms <= 1000UL) ? 100UL : 250UL;
        if ((now - last_led_tick) >= blink_ms)
        {
            LED1_TOGGLE();
            last_led_tick = now;
        }

        delay_ms(10);
    }

    key_init_state();
    LED1(0); /* Solid ON as capture begins */
    return 1U;
}

/* Paint full 320x240 latched capture preview with 50% translucent bottom status HUD + 3x3 grid (~25-45 ms),
 * applying the same 1X lens distortion warp, vignette LUT, and U1 AA as the live viewfinder. */
static void __attribute__((noinline, optimize("O2"))) camera_show_latched_preview(
    const char *status_label, uint16_t status_color)
{
    uint16_t prev_boost = g_lut_last_boost_q8;
    uint8_t  prev_gx    = g_lut_last_gain_x;
    uint16_t prev_aec   = g_lut_last_aec;
    uint16_t prev_gq4   = g_lut_last_gain_q4;
    uint8_t  cap_gx     = (uint8_t)((camera_get_capture_iso() + 50U) / 100U);
    if (cap_gx < 1U) cap_gx = 1U;
    uint16_t cap_aec    = camera_needs_slow_capture() ? 500U : ov7725_get_active_aec_fast();
    uint16_t cap_gq4    = camera_needs_slow_capture() ? 16U  : ov7725_get_active_gain_q4();

    osd_rebuild_bar_buf(status_label, status_color);
    raw_preview_rebuild_luts(g_wb_r_q8, g_wb_b_q8, 256U, cap_gx, cap_aec, cap_gq4);
    s_vf_lut3d = vf_lut3d_get_active();

    const uint16_t pair_cnt = VIEWFINDER_HEIGHT / 2U; /* 120 full pairs = full 320x240 */
    const int8_t   vf_dist  = g_cfg.lens_dist_incam ? g_cfg.lens_distort : 0;
    const uint8_t  vf_vig   = g_cfg.lens_vignette;
    const uint8_t  grid_en  = g_cfg.grid_en;
    if (vf_vig > 0U)
    {
        vf_vig_rebuild_lut(vf_vig, g_cfg.lens_cx_off, g_cfg.lens_cy_off);
    }

    uint32_t scratch_sz = 0UL;
    uint8_t *scratch    = c3m1_jpeg_get_vf_scratch_buf(&scratch_sz);
    c3m1_lens_warp_t vf_warp;
    uint8_t *vf_ring    = NULL;
    const uint16_t *vf_ring_rows[16];
    uint16_t next_src_yp = 0U;
    if (vf_dist != 0 && scratch != NULL && scratch_sz >= (16UL * 640UL))
    {
        vf_ring = scratch;
        for (uint8_t i = 0U; i < 16U; i++)
        {
            vf_ring_rows[i] = (const uint16_t *)(vf_ring + (uint32_t)i * 640UL);
        }
        c3m1_lens_warp_init(&vf_warp, vf_dist, g_cfg.lens_cx_off, g_cfg.lens_cy_off);
    }

    const uint8_t aa_en = (g_cfg.anti_alias && scratch != NULL &&
                           scratch_sz >= (16UL * 640UL + 2UL * 640UL)) ? 1U : 0U;

    fifo_prepare_read();
    lcd_set_window(0U, 0U, 320U, VIEWFINDER_HEIGHT);
    lcd_write_ram_prepare();

    if (aa_en)
    {
        uint8_t *aa_clean[2] = { scratch + (16UL * 640UL), scratch + (17UL * 640UL) };
        uint8_t *line1       = s_line_buf[1];

        /* Produce yp = 0 clean row into aa_clean[0] */
        if (vf_ring != NULL)
        {
            uint16_t req = vf_req_max_src_yp(0U, &vf_warp);
            while (next_src_yp <= req && next_src_yp < pair_cnt)
            {
                uint8_t *dst_src = vf_ring + (uint32_t)(next_src_yp & 15U) * 640UL;
                fifo_read_r_320(s_raw_row_buf);
                fifo_skip_4();
                if (vf_vig > 0U) raw_demosaic_320_to_ring_vig(s_raw_row_buf, dst_src, next_src_yp);
                else             raw_demosaic_320_to_ring(s_raw_row_buf, dst_src, next_src_yp);
                fifo_skip_4();
                if (next_src_yp + 1U < pair_cnt) fifo_skip_bytes(2UL * 644UL);
                next_src_yp++;
            }
            vf_warp_row_1x(aa_clean[0], NULL, vf_ring_rows, 0U, &vf_warp);
        }
        else
        {
            fifo_read_r_320(s_raw_row_buf);
            fifo_skip_4();
            if (vf_vig > 0U) raw_demosaic_320_to_buf_vig(s_raw_row_buf, aa_clean[0], s_peak_g[0], 0U);
            else             raw_demosaic_320_to_buf(s_raw_row_buf, aa_clean[0], s_peak_g[0], 0U);
            fifo_skip_4();
            fifo_skip_bytes(2UL * 644UL);
        }

        for (uint16_t yp = 0U; yp < pair_cnt; yp++)
        {
            uint16_t y0         = (uint16_t)(yp * 2U);
            uint16_t y1         = (uint16_t)(y0 + 1U);
            uint8_t *cur_clean  = aa_clean[yp & 1U];
            uint8_t *next_clean = aa_clean[(yp ^ 1U) & 1U];
            uint16_t nyp        = (uint16_t)(yp + 1U);

            if (nyp < pair_cnt)
            {
                if (vf_ring != NULL)
                {
                    uint16_t req = vf_req_max_src_yp(nyp, &vf_warp);
                    while (next_src_yp <= req && next_src_yp < pair_cnt)
                    {
                        uint8_t *dst_src = vf_ring + (uint32_t)(next_src_yp & 15U) * 640UL;
                        fifo_read_r_320(s_raw_row_buf);
                        fifo_skip_4();
                        if (vf_vig > 0U) raw_demosaic_320_to_ring_vig(s_raw_row_buf, dst_src, next_src_yp);
                        else             raw_demosaic_320_to_ring(s_raw_row_buf, dst_src, next_src_yp);
                        fifo_skip_4();
                        if (next_src_yp + 1U < pair_cnt) fifo_skip_bytes(2UL * 644UL);
                        next_src_yp++;
                    }
                    vf_warp_row_1x(next_clean, NULL, vf_ring_rows, nyp, &vf_warp);
                }
                else
                {
                    fifo_read_r_320(s_raw_row_buf);
                    fifo_skip_4();
                    if (vf_vig > 0U) raw_demosaic_320_to_buf_vig(s_raw_row_buf, next_clean, s_peak_g[0], nyp);
                    else             raw_demosaic_320_to_buf(s_raw_row_buf, next_clean, s_peak_g[0], nyp);
                    fifo_skip_4();
                    if (nyp + 1U < pair_cnt) fifo_skip_bytes(2UL * 644UL);
                }
            }

            lcd_dma_wait();
            if (nyp < pair_cnt) vf_avg_row_be(line1, cur_clean, next_clean);
            else                memcpy(line1, cur_clean, 640U);

            if (grid_en) vf_overlay_grid_v(cur_clean);
            if (y0 >= OSD_BAR_Y) vf_overlay_osd_row(cur_clean, y0);
            lcd_dma_send(cur_clean, 640U);

            if (grid_en)
            {
                vf_overlay_grid_v(line1);
                if (y1 == 79U || y1 == 159U) vf_overlay_grid_h(line1);
            }
            if (y1 >= OSD_BAR_Y) vf_overlay_osd_row(line1, y1);
            lcd_dma_send(line1, 640U);
        }
    }
    else
    {
        uint8_t buf_idx = 0U;
        for (uint16_t yp = 0U; yp < pair_cnt; yp++)
        {
            uint16_t y0       = (uint16_t)(yp * 2U);
            uint16_t y1       = (uint16_t)(y0 + 1U);
            uint8_t *cur_line = s_line_buf[buf_idx];

            if (vf_ring != NULL)
            {
                uint16_t req = vf_req_max_src_yp(yp, &vf_warp);
                while (next_src_yp <= req && next_src_yp < pair_cnt)
                {
                    uint8_t *dst_src = vf_ring + (uint32_t)(next_src_yp & 15U) * 640UL;
                    fifo_read_r_320(s_raw_row_buf);
                    fifo_skip_4();
                    if (vf_vig > 0U) raw_demosaic_320_to_ring_vig(s_raw_row_buf, dst_src, next_src_yp);
                    else             raw_demosaic_320_to_ring(s_raw_row_buf, dst_src, next_src_yp);
                    fifo_skip_4();
                    if (next_src_yp + 1U < pair_cnt) fifo_skip_bytes(2UL * 644UL);
                    next_src_yp++;
                }
                vf_warp_row_1x(cur_line, NULL, vf_ring_rows, yp, &vf_warp);
            }
            else
            {
                fifo_read_r_320(s_raw_row_buf);
                fifo_skip_4();
                if (vf_vig > 0U) raw_demosaic_320_to_buf_vig(s_raw_row_buf, cur_line, s_peak_g[0], yp);
                else             raw_demosaic_320_to_buf(s_raw_row_buf, cur_line, s_peak_g[0], yp);
                fifo_skip_4();
                if (yp + 1U < pair_cnt) fifo_skip_bytes(2UL * 644UL);
            }

            if (grid_en) vf_overlay_grid_v(cur_line);
            if (y0 >= OSD_BAR_Y)
            {
                uint8_t *alt_line = s_line_buf[buf_idx ^ 1U];
                lcd_dma_wait();
                memcpy(alt_line, cur_line, 640U);
                vf_overlay_osd_row(cur_line, y0);
                lcd_dma_send(cur_line, 640U);
                vf_overlay_osd_row(alt_line, y1);
                lcd_dma_send(alt_line, 640U);
            }
            else
            {
                lcd_dma_send(cur_line, 640U);
                if (grid_en && (y1 == 79U || y1 == 159U))
                {
                    lcd_dma_wait();
                    vf_overlay_grid_h(cur_line);
                }
                lcd_dma_send(cur_line, 640U);
                buf_idx ^= 1U;
            }
        }
    }
    lcd_dma_wait();

    raw_preview_rebuild_luts(g_wb_r_q8, g_wb_b_q8, prev_boost, prev_gx, prev_aec, prev_gq4);
}

static uint8_t camera_capture_one_to_fifo(uint8_t is_first_frame, const char *save_bar_label)
{
    if (camera_needs_slow_capture())
    {
        /*
         * Slow shutter (1/8..2s or AUTO >490 lines): preview was capped at 490 lines for live viewing.
         * Write the true DM_LN/AEC/GAIN registers atomically right after a VSYNC (NO sensor reset!),
         * integrate one exact slow-shutter frame, latch its 480 active rows inside VBLANK,
         * and restore live preview registers in parallel with SD write.
         */
        uint8_t show_exposing = (!ov7725_is_auto_shutter(g_dial_pos) && g_dial_pos >= 10U) ? 1U : 0U;
        if (show_exposing)
        {
            osd_draw_bar("EXP ", YELLOW);
            osd_draw_center_box("EXPOSING...", YELLOW);
        }

        uint8_t ok = camera_capture_slow_to_fifo();

        /* Begin switching sensor back to preview while AL422B holds the latched frame */
        raw_apply_preview_exposure(1U);
        if (!ok)
        {
            return 0U;
        }
        /* Paint full 320x240 latched capture with 50% translucent SAVE bar (~25 ms) */
        camera_show_latched_preview(save_bar_label, YELLOW);
        return 1U;
    }
    else
    {
        /*
         * Fast shutters (1/8000..1/25) & AUTO <= 490 lines: OV7725 is ALREADY running in 644x480 GRBG RAW
         * at the exact physical capture exposure -> true zero-shutter-lag (0..67ms)!
         * Latch g_vsync_state == 2 first, then paint full 320x240 locked frame + translucent SAVE bar.
         */
        if (is_first_frame)
        {
            if (g_exposure_dirty_frames > 0U)
            {
                vsync_reset_idle();
                wait_skip_frames(1U);
                g_exposure_dirty_frames = 0U;
            }
        }
        else
        {
            /* Subsequent continuous burst shots must latch a brand-new frame */
            vsync_reset_idle();
        }

        if (!wait_vsync_state(2U, 500UL))
        {
            return 0U;
        }
        camera_show_latched_preview(save_bar_label, YELLOW);
        return 1U;
    }
}

static uint8_t camera_take_burst_photo(void)
{
    uint16_t prev_count  = shutter_count_load();
    uint16_t burst_count = prev_count;
    uint16_t burst_idx   = 0U;
    uint8_t  err         = 0U;

    for (;;)
    {
        char bar_lbl[8];
        burst_idx++;
        uint16_t disp_n = (burst_idx > 999U) ? 999U : burst_idx;
        snprintf(bar_lbl, sizeof(bar_lbl), "B%03u", (unsigned int)disp_n);

        LED1(0);
        if (!camera_capture_one_to_fifo((burst_idx == 1U) ? 1U : 0U, bar_lbl))
        {
            vsync_reset_idle();
            led1_blink_error();
            err = C3M1_CAPTURE_SENSOR_TIMEOUT;
            break;
        }
        err = ov7725_camera_output_ex(&burst_count, 0U);
        if (err != 0U)
        {
            break;
        }

        if (!key_is_shot_pressed())
        {
            break;
        }
        if (!sd_card_is_present())
        {
            g_sd_ready = 0;
            break;
        }
        if ((burst_idx & 3U) == 0U)
        {
            g_bat_mv = adc_battery_get_mv();
            if (battery_is_cutoff_low())
            {
                break;
            }
        }
    }

    if (burst_count != prev_count)
    {
        ShutterCount = burst_count;
        shutter_count_save(burst_count);
    }

    /* Sync debounced key state cleanly (avoids ghost re-trigger if stopped early while still held) */
    key_init_state();

    if (err == 0U)
    {
        LED1(1);
    }
    return err;
}

static void camera_take_photo(void)
{
    /* Completely ignore shutter presses while film advance lever is uncocked (no stutter) */
    if (g_cfg.film_lever && !g_shutter_cocked)
    {
        return;
    }

    /* Protect SD card from mid-write brownout when real Li-ion battery is critically low */
    if (battery_is_cutoff_low())
    {
        osd_show_toast("LOW BATTERY!", RED, TOAST_DURATION_MS);
        g_osd_dirty = 1;
        return;
    }

    if (!g_sd_ready || !sd_card_is_present())
    {
        uint8_t prev_dial = g_dial_pos;
        uint8_t prev_iso  = g_iso_idx;
        g_sd_ready = 0;
        if (!sd_try_mount())
        {
            osd_show_toast("NO SD CARD!", RED, TOAST_DURATION_MS);
            g_osd_dirty = 1;
            return;
        }
        g_dial_pos = camera_sync_dial_on_resume();
        ae_seed_on_mode_transition(prev_dial, prev_iso);
        g_last_auto_s_label[0] = '\0';
        g_last_auto_i_label[0] = '\0';
        g_pending_ae_apply     = 0U;
        raw_apply_preview_exposure(1U);
        g_osd_dirty = 1;
    }

    /* Sync any just-changed shutter dial (skip P mode so pre-capture EV nudge cannot desync EXIF) */
    uint8_t dial_now = (g_cfg.exp_mode != C3M1_EXP_P) ? camera_poll_dial_pos(HAL_GetTick(), NULL) : g_dial_pos;
    if (dial_now != g_dial_pos)
    {
        uint8_t prev_dial = g_dial_pos;
        g_dial_pos = dial_now;
        ae_seed_on_mode_transition(prev_dial, g_iso_idx);
        g_last_auto_s_label[0] = '\0';
        g_last_auto_i_label[0] = '\0';
        g_pending_ae_apply = 0U;
        raw_apply_preview_exposure(1U);
        g_osd_dirty = 1;
    }
    else if (g_pending_ae_apply != 0U)
    {
        g_pending_ae_apply = 0U;
        raw_apply_preview_exposure(1U);
    }

    LED1(0); /* Solid ON during exposure / frame latching (defer pending cfg save until after capture) */

    uint8_t err;
    if (g_jsr_mode != C3M1_JSR_OFF)
    {
        if (!hdr_wait_shutter_delay("JSR"))
        {
            vsync_reset_idle();
            g_osd_dirty = 1;
            return;
        }
        err = camera_take_jsr_burst();
    }
    else if (g_hdr_mode != C3M1_HDR_OFF)
    {
        if (!hdr_wait_shutter_delay("HDR"))
        {
            vsync_reset_idle();
            g_osd_dirty = 1;
            return;
        }
        err = camera_take_hdr_photo();
    }
    else if (g_drive_mode == C3M1_DRIVE_AEB)
    {
        err = camera_take_aeb_photo();
    }
    else if (g_drive_mode == C3M1_DRIVE_BURST)
    {
        err = camera_take_burst_photo();
    }
    else
    {
        if (!camera_capture_one_to_fifo(1U, "SAVE"))
        {
            vsync_reset_idle();
            led1_blink_error();
            err = C3M1_CAPTURE_SENSOR_TIMEOUT;
        }
        else
        {
            err = ov7725_camera_output();
        }
    }
    if (err == 0)
    {
        if (g_cfg.film_lever)
        {
            g_shutter_cocked = 0;
            g_wind_box_drawn = 0;
        }
        /* Refresh SD-persisted clock timestamp after each capture (guards against sudden SW4 switch-off) */
        if (g_sd_ready && sd_card_is_present() && !battery_is_cutoff_low())
        {
            g_cfg_save_due = 0U;
            c3m1_cfg_save(&g_cfg);
        }
    }
    else if (err == C3M1_CAPTURE_SENSOR_TIMEOUT)
    {
        osd_show_toast("SENSOR TIMEOUT!", RED, TOAST_DURATION_MS);
    }
    else if (err != C3M1_CAPTURE_CANCELLED)
    {
        osd_show_toast("SD WRITE ERROR!", RED, TOAST_DURATION_MS);
    }

    if (g_sd_ready && sd_card_is_present())
    {
        sd_refresh_free_kb();
    }

    g_pending_btn_evts = BTN_EVT_NONE;
    vsync_reset_idle();
    g_osd_dirty = 1;
}

static void swd_link_run_modal(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick);
static void trng_qr_run_modal(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick);
static void dark_cal_run_modal(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick);
#if defined(C3M1_APP_BUILD)
static void fw_update_run_modal(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick);
#endif

static void camera_open_menu(void)
{
    /* Flush any pending ISO save before entering menu */
    if (g_cfg_save_due != 0U)
    {
        g_cfg_save_due = 0U;
        if (g_sd_ready && sd_card_is_present() && !battery_is_cutoff_low())
        {
            c3m1_cfg_save(&g_cfg);
        }
    }

    /* Freeze FIFO recording cleanly while Menu owns LCD and SDIO */
    __disable_irq();
    OV7725_WEN(0);
    g_vsync_state = 2;
    __enable_irq();

    c3m1_menu_ctx_t mctx = {
        .cfg                = &g_cfg,
        .drive_mode         = &g_drive_mode,
        .hdr_mode           = &g_hdr_mode,
        .jsr_mode           = &g_jsr_mode,
        .cur_dial_pos       = g_dial_pos,
        .cur_exp_mode       = g_cfg.exp_mode,
        .fs                 = &fs,
        .work_buf           = s_sd_io_buf,
        .work_buf_size      = (uint16_t)sizeof(s_sd_io_buf),
        .shutter_count      = &ShutterCount,
        .prepare_format_fn  = sd_prepare_for_format,
        .remount_sd_fn      = sd_remount_after_format,
        .is_low_bat_fn      = battery_is_cutoff_low,
        .is_sd_present_fn   = sd_card_is_present,
        .get_cnt_mode_fn    = shutter_cnt_get_mode,
        .get_cnt_slots_fn   = shutter_cnt_get_slots,
        .set_cnt_mode_fn    = shutter_cnt_set_mode,
        .run_swd_link_fn    = swd_link_run_modal,
#if defined(C3M1_APP_BUILD)
        .run_fw_update_fn   = fw_update_run_modal,
#else
        .run_fw_update_fn   = NULL,
#endif
        .run_trng_qr_fn     = trng_qr_run_modal,
        .run_dark_cal_fn    = dark_cal_run_modal,
        .sd_ready           = (g_sd_ready && sd_card_is_present()) ? 1U : 0U,
        .sd_removed_in_menu = 0U,
        .woke_from_sleep    = 0U,
    };
    uint8_t prev_dc_valid = g_darkcal_valid;
    c3m1_menu_run(&mctx);
    vf_microprism_reset();

    if (mctx.sd_removed_in_menu)
    {
        f_mount(NULL, "0:", 0);
        MX_SDIO_SD_DeInit();
        g_sd_ready    = 0;
        g_sd_last_pin = 0;
        g_sd_free_kb  = 0UL;
        darkcal_clear_to_default();
        osd_show_toast("SD REMOVED", ORANGE, 800);
    }
    else
    {
        if (g_sd_ready && sd_card_is_present())
        {
            sd_refresh_free_kb();
        }
        if (g_darkcal_valid != prev_dc_valid)
        {
            darkcal_sync_sensor_tgt();
        }
    }

    uint8_t prev_dial = g_dial_pos;
    uint8_t prev_iso  = g_iso_idx;
    cfg_apply_to_runtime();
    g_dial_pos = camera_sync_dial_on_resume();
    ae_seed_on_mode_transition(prev_dial, prev_iso);
    g_pending_ae_apply = 0U;
    raw_apply_preview_exposure(1U);
    g_wind_box_drawn = 0U;

    g_pending_btn_evts = BTN_EVT_NONE;
    vsync_reset_idle();
    g_osd_dirty = 1;
}

static void camera_open_playback(void)
{
    if (!g_sd_ready || !sd_card_is_present())
    {
        osd_show_toast("NO SD CARD!", RED, TOAST_DURATION_MS);
        g_osd_dirty = 1;
        return;
    }

    /* Flush any pending ISO save before entering playback */
    if (g_cfg_save_due != 0U)
    {
        g_cfg_save_due = 0U;
        if (!battery_is_cutoff_low())
        {
            c3m1_cfg_save(&g_cfg);
        }
    }

    /* Freeze FIFO recording cleanly while Playback owns LCD and SDIO */
    __disable_irq();
    OV7725_WEN(0);
    g_vsync_state = 2;
    __enable_irq();

    c3m1_pb_ctx_t pctx = {
        .photo_dir        = C3M1_PHOTO_DIR,
        .srgb_lut         = s_srgb_lut,
        .work_buf         = s_sd_io_buf,
        .work_buf_size    = (uint16_t)sizeof(s_sd_io_buf),
        .bar_buf          = s_osd_bar_buf,
        .is_low_bat_fn    = battery_is_cutoff_low,
        .is_sd_present_fn = sd_card_is_present,
        .skip_hdr_brk     = g_cfg.pb_skip_brk,
        .high_iso_nr      = g_cfg.high_iso_nr,
        .sd_removed_in_pb = 0U,
    };
    c3m1_pb_run(&pctx);

    if (pctx.sd_removed_in_pb)
    {
        f_mount(NULL, "0:", 0);
        MX_SDIO_SD_DeInit();
        g_sd_ready    = 0;
        g_sd_last_pin = 0;
        g_sd_free_kb  = 0UL;
        darkcal_clear_to_default();
        osd_show_toast("SD REMOVED", ORANGE, 800);
    }
    else if (g_sd_ready && sd_card_is_present())
    {
        sd_refresh_free_kb();
    }

    /* Restore active shooting LUT if Playback borrowed idle s_lut.lut for embedded DNG rendering */
    if (c3m1_lut_pb_clear_borrowed())
    {
        if (C3M1_COLOR_IS_BUILTIN_LUT(g_cfg.color_mode))
        {
            c3m1_lut_load_builtin_for_mode(g_cfg.color_mode);
        }
        else if (g_cfg.color_mode == C3M1_COLOR_COLOR && g_cfg.lut_file[0] != '\0' && g_sd_ready)
        {
            if (!c3m1_lut_load_file(g_cfg.lut_file))
            {
                c3m1_lut_unload();
            }
        }
        else
        {
            c3m1_lut_unload();
        }
    }

    uint8_t prev_dial = g_dial_pos;
    g_dial_pos = camera_sync_dial_on_resume();
    ae_seed_on_mode_transition(prev_dial, g_iso_idx);
    g_pending_ae_apply = 0U;
    raw_apply_preview_exposure(1U);
    g_wind_box_drawn = 0U;

    g_pending_btn_evts = BTN_EVT_NONE;
    osd_rebuild_bar_buf(NULL, WHITE); /* Restore viewfinder HUD before first post-playback frame */
    vsync_reset_idle();
    g_osd_dirty = 1;
}

static void sleep_sd_shutdown(void)
{
    f_mount(NULL, "0:", 0);
    MX_SDIO_SD_DeInit();
    g_sd_ready    = 0;
    g_sd_last_pin = 0;
    g_sd_free_kb  = 0UL;
}

static void sleep_gpio_park(void)
{
    GPIO_InitTypeDef gi = {0};
    gi.Mode = GPIO_MODE_ANALOG;
    gi.Pull = GPIO_NOPULL;

    /* Disconnect Schmitt triggers on tri-stated OV7725 D0..D7, VSYNC & 3.3V-pulled shutter dial */
    gi.Pin = GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_4
           | GPIO_PIN_5 | GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8;
    HAL_GPIO_Init(GPIOG, &gi);

    gi.Pin = TSR1_Pin | TSR2_Pin | TSR4_Pin | TSR8_Pin;
    HAL_GPIO_Init(GPIOF, &gi);

    gi.Pin = OV7725_VSYNC_Pin;
    HAL_GPIO_Init(OV7725_VSYNC_GPIO_Port, &gi);
}

static void sleep_gpio_unpark(void)
{
    GPIO_InitTypeDef gi = {0};

    gi.Pin  = GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_4
            | GPIO_PIN_5 | GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8;
    gi.Mode = GPIO_MODE_INPUT;
    gi.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOG, &gi);

    gi.Pin  = TSR1_Pin | TSR2_Pin | TSR4_Pin | TSR8_Pin;
    gi.Mode = GPIO_MODE_INPUT;
    gi.Pull = GPIO_PULLDOWN;
    HAL_GPIO_Init(GPIOF, &gi);

    gi.Pin  = OV7725_VSYNC_Pin;
    gi.Mode = GPIO_MODE_IT_RISING;
    gi.Pull = GPIO_PULLDOWN;
    HAL_GPIO_Init(OV7725_VSYNC_GPIO_Port, &gi);
}

static void sleep_periph_clocks_off(void)
{
    /* Gate unused AHB/APB2 clocks; keep ONLY GPIOD (LED1), GPIOF (buttons), TIM6, PWR, SRAM, FLITF */
    RCC->AHBENR  &= ~(RCC_AHBENR_FSMCEN | RCC_AHBENR_DMA1EN);
    RCC->APB2ENR &= ~(RCC_APB2ENR_ADC1EN | RCC_APB2ENR_USART1EN | RCC_APB2ENR_AFIOEN
                    | RCC_APB2ENR_IOPAEN | RCC_APB2ENR_IOPBEN   | RCC_APB2ENR_IOPCEN
                    | RCC_APB2ENR_IOPEEN | RCC_APB2ENR_IOPGEN);
    __DSB();
}

static void sleep_periph_clocks_on(void)
{
    RCC->AHBENR  |= (RCC_AHBENR_FSMCEN | RCC_AHBENR_DMA1EN);
    RCC->APB2ENR |= (RCC_APB2ENR_AFIOEN | RCC_APB2ENR_IOPAEN | RCC_APB2ENR_IOPBEN
                   | RCC_APB2ENR_IOPCEN | RCC_APB2ENR_IOPDEN | RCC_APB2ENR_IOPEEN
                   | RCC_APB2ENR_IOPFEN | RCC_APB2ENR_IOPGEN);
#if C3M1_DEBUG_LOG
    RCC->APB2ENR |= RCC_APB2ENR_USART1EN;
#endif
    __DSB();
}

static void sysclk_enter_low_power(uint32_t ahb_div)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};

    osc.OscillatorType      = RCC_OSCILLATORTYPE_HSI;
    osc.HSIState            = RCC_HSI_ON;
    osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    osc.PLL.PLLState        = RCC_PLL_NONE;
    (void)HAL_RCC_OscConfig(&osc);

    clk.ClockType      = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource   = RCC_SYSCLKSOURCE_HSI;
    clk.AHBCLKDivider  = ahb_div;
    clk.APB1CLKDivider = RCC_HCLK_DIV1;
    clk.APB2CLKDivider = RCC_HCLK_DIV1;
    (void)HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_0);

    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState       = RCC_HSE_OFF;
    osc.PLL.PLLState   = RCC_PLL_OFF;
    (void)HAL_RCC_OscConfig(&osc);

    /* Keep FLASH_ACR_PRFTBE=1 per STM32F103 RM0008 s3.3.3 / PM0075 s2.3.1 (required when HPRE != DIV1) */
    HAL_SuspendTick(); /* Must follow HAL_RCC_ClockConfig so only TIM6 wakes __WFI() */
    CLEAR_BIT(SCB->SCR, SCB_SCR_SLEEPDEEP_Msk);
}

static void sysclk_restore_72mhz(void)
{
    /* Restore 8 MHz HSI (DIV1) before HSE/PLL spin-up so SysTick timeouts stay accurate */
    MODIFY_REG(RCC->CFGR, RCC_CFGR_HPRE, RCC_CFGR_HPRE_DIV1);
    __DSB();
    SystemCoreClock = 8000000UL;
    (void)HAL_InitTick(TICK_INT_PRIORITY);
    HAL_ResumeTick();
    SystemClock_Config();
    delay_init(72);
#if defined(C3M1_APP_BUILD)
    c3m1_app_sync_bl_clock(72000000UL);
#endif
}

/* Stage 1 (shallow breathing): HCLK = 1.000 MHz (HSI/8), TIM6 = 4,000 Hz (250 us exact) */
static void sleep_arm_tim6_shallow(void)
{
    TIM6->CR1  = 0U;
    TIM6->DIER = 0U;
    MODIFY_REG(RCC->CFGR, RCC_CFGR_HPRE, RCC_CFGR_HPRE_DIV8);
    __DSB();
    TIM6->PSC  = 0U;    /* 1 MHz / 1 = 1 MHz */
    TIM6->ARR  = 249U;  /* 250 us per tick -> 40 slots = 10.000 ms (0 ppm) */
    TIM6->EGR  = TIM_EGR_UG;
    TIM6->SR   = 0U;
    TIM6->DIER = TIM_DIER_UIE;
    TIM6->CR1  = TIM_CR1_CEN;
}

/* Stage 2 (deep / low-bat): HCLK = 500 kHz (HSI/16), TIM6 = 20.000 Hz (50.000 ms exact, 0 ppm) */
static void sleep_arm_tim6_deep(void)
{
    TIM6->CR1  = 0U;
    TIM6->DIER = 0U;
    MODIFY_REG(RCC->CFGR, RCC_CFGR_HPRE, RCC_CFGR_HPRE_DIV16);
    __DSB();
    TIM6->PSC  = 499U;  /* 500 kHz / 500 = 1 kHz */
    TIM6->ARR  = 49U;   /* 50.000 ms per tick -> 20 ticks = 1.000 s (0 ppm) */
    TIM6->EGR  = TIM_EGR_UG;
    TIM6->SR   = 0U;
    TIM6->DIER = TIM_DIER_UIE;
    TIM6->CR1  = TIM_CR1_CEN;
}

/* Pause TIM6 during the 1.1 ms 8 MHz HSI ADC burst so temporary HPRE=DIV1 does not skew TIM6 */
static uint16_t sleep_sample_bat_lp_mv(void)
{
    TIM6->CR1 &= ~TIM_CR1_CEN;
    uint16_t mv = adc_battery_sample_hsi8_mv();
    TIM6->CR1 |= TIM_CR1_CEN;
    return mv;
}

static void low_bat_draw_warning(uint16_t mv)
{
    lcd_clear(BLACK);
    lcd_draw_rectangle(20U, 62U, 299U, 174U, RED);
    lcd_draw_rectangle(21U, 63U, 298U, 173U, RED);
    g_back_color = BLACK;
    lcd_show_string(112U, 76U, 104U, 16U, 16U, "LOW BATTERY!", RED);

    char vline[32];
    snprintf(vline, sizeof(vline), "%u.%02uV - SLEEPING (NOT OFF)",
             (unsigned int)(mv / 1000U), (unsigned int)((mv % 1000U) / 10U));
    size_t vlen = strlen(vline);
    uint16_t vx = (vlen * 6U < 272U) ? (uint16_t)(24U + (272U - vlen * 6U) / 2U) : 24U;
    lcd_show_string(vx, 108U, 272U, 12U, 12U, vline, YELLOW);

    const char *hint = "SWITCH OFF TO CHARGE";
    size_t hlen = strlen(hint);
    uint16_t hx = (hlen * 6U < 272U) ? (uint16_t)(24U + (272U - hlen * 6U) / 2U) : 24U;
    lcd_show_string(hx, 132U, 272U, 12U, 12U, hint, WHITE);

    const char *led_hint = "LED BLINK = POWER STILL ON";
    size_t llen = strlen(led_hint);
    uint16_t lx = (llen * 6U < 272U) ? (uint16_t)(24U + (272U - llen * 6U) / 2U) : 24U;
    lcd_show_string(lx, 152U, 272U, 12U, 12U, led_hint, ORANGE);
    LCD_BL(1);
}

/*
 * Critical low-battery forced sleep (< 3.20V loaded or < 3.30V light-load overnight):
 *   - already_asleep_lp = 0: shows 15.0 s warning box, shuts down SD/LCD/OV7725/periph clocks,
 *     parks GPIOs to Analog, and drops to 500 kHz (HSI/16) + 20.000 Hz TIM6 (0 ppm).
 *   - already_asleep_lp = 1: silent bedroom-friendly transition from Stage 2 deep sleep
 *     (hardware already screen-off & parked at 500 kHz -> zero screen flash).
 *   - Emits a distinctive 3.00 s double-blink (50ms ON / 100ms OFF / 50ms ON, 3.3% duty),
 *     keeps soft clock advancing, and polls light-load battery every 3.00 s (~1.1 ms burst).
 *   - Once light-load battery stays >= 25% (BAT_RECOVER_PCT) for 2 consecutive checks (6 s),
 *     returns 1 while staying in 500 kHz parked screen-off state for seamless handoff to deep sleep.
 */
static uint8_t camera_enter_low_bat_sleep_ex(uint16_t mv, uint8_t already_asleep_lp)
{
    if (!already_asleep_lp)
    {
        C3M1_LOG("BAT: critical %umV (<%umV), entering low-bat sleep\r\n",
               (unsigned int)mv, (unsigned int)BAT_SLEEP_MV);

        /* 1. Freeze FIFO & VSYNC cleanly and shut down SD card */
        __disable_irq();
        OV7725_WEN(0);
        g_vsync_state = 2;
        __enable_irq();
        HAL_NVIC_DisableIRQ(EXTI9_5_IRQn);
        FIFO_WE_BUF_DISABLE();
        OV7725_OE(1);
        sleep_sd_shutdown();

        /* 2. Show 15.0 s warning modal and power down OV7725 immediately */
        low_bat_draw_warning(mv);
        ov7725_set_sleep(1U);
        delay_ms(15000);
    }

    /* 3. Enter ultra-low-power 500 kHz (HSI/16) 20 Hz sleep loop with clock keeping & recovery poll */
    uint8_t first_pass_lp = already_asleep_lp;
    for (;;)
    {
        if (!first_pass_lp)
        {
            /* Flush elapsed SysTick ms into soft clock BEFORE suspending SysTick */
            (void)c3m1_clock_get_epoch();
            lcd_sleep_enter();

            ADC1->CR2 &= ~(ADC_CR2_ADON | ADC_CR2_TSVREFE);
            RCC->APB2ENR &= ~RCC_APB2ENR_ADC1EN;

            HAL_TIM_Base_Stop_IT(&htim6);
            sleep_gpio_park();
            sleep_periph_clocks_off();
            sysclk_enter_low_power(RCC_SYSCLK_DIV16);
        }
        first_pass_lp = 0U;

        sleep_arm_tim6_deep();

        uint8_t tick        = 0U; /* 0..59 = 3.00 s cycle @ 20 Hz */
        uint8_t subsec      = 0U; /* 0..19 = 1.00 s soft clock accumulator */
        uint8_t recover_cnt = 0U; /* Consecutive 3 s checks >= BAT_RECOVER_PCT */
        uint8_t seen_rel    = 0U;
        uint8_t rel_cnt     = 0U;
        uint8_t press_cnt   = 0U;
        LED1(1);

        for (;;)
        {
            g_tim6_sleep_tick = 0U;
            __DSB();
            __WFI();
            if (!g_tim6_sleep_tick)
            {
                continue;
            }

            /* Double-blink every 3.00 s @ 20 Hz: 50ms ON, 100ms OFF, 50ms ON, 2800ms OFF (3.3% duty) */
            if (tick == 0U || tick == 3U)
            {
                LED1(0); /* Active LOW = ON */
            }
            else
            {
                LED1(1); /* Open-Drain Hi-Z = OFF */
            }

            subsec++;
            if (subsec >= 20U)
            {
                subsec = 0U;
                c3m1_clock_advance_sec(1U);
            }

            tick++;
            if (tick >= 60U)
            {
                tick = 0U;
                /* Ultra-low-power ~1.1 ms 8 MHz HSI battery poll (LED OFF, screen OFF, no PLL) */
                uint16_t cur_mv = sleep_sample_bat_lp_mv();
                if (cur_mv >= BAT_PRESENT_MIN_MV &&
                    adc_mv_to_percent_light(cur_mv) >= BAT_RECOVER_PCT)
                {
                    recover_cnt++;
                    if (recover_cnt >= 2U)
                    {
                        LED1(1);
                        TIM6->CR1  = 0U;
                        TIM6->DIER = 0U;
                        TIM6->SR   = 0U;
                        return 1U;
                    }
                }
                else
                {
                    recover_cnt = 0U;
                }
            }

            /* Poll any top button: require 100 ms (2 ticks) release first, then 100 ms press */
            if (key_any_top_button_pressed())
            {
                rel_cnt = 0U;
                if (seen_rel)
                {
                    press_cnt++;
                    if (press_cnt >= 2U)
                    {
                        break;
                    }
                }
            }
            else
            {
                press_cnt = 0U;
                if (!seen_rel)
                {
                    rel_cnt++;
                    if (rel_cnt >= 2U)
                    {
                        seen_rel = 1U;
                    }
                }
            }
        }

        /* Briefly wake LCD to remind user that power switch is still ON & battery is critically low */
        LED1(1);
        TIM6->CR1  = 0U;
        TIM6->DIER = 0U;
        TIM6->SR   = 0U;

        sleep_periph_clocks_on();
        sysclk_restore_72mhz();
        c3m1_clock_resync_tick();
        MX_ADC1_Init();
        mv = adc_battery_get_mv();

        if (mv >= BAT_PRESENT_MIN_MV && adc_mv_to_percent_light(mv) >= BAT_RECOVER_PCT)
        {
            /* Already recovered >= 25% light-load -> drop straight back to 500 kHz deep sleep */
            (void)c3m1_clock_get_epoch();
            ADC1->CR2 &= ~(ADC_CR2_ADON | ADC_CR2_TSVREFE);
            RCC->APB2ENR &= ~RCC_APB2ENR_ADC1EN;
            sleep_periph_clocks_off();
            sysclk_enter_low_power(RCC_SYSCLK_DIV16);
            return 1U;
        }

        lcd_sleep_exit();
        low_bat_draw_warning(mv);
        delay_ms(5000);
    }
}

static uint8_t camera_enter_low_bat_sleep(uint16_t mv)
{
    return camera_enter_low_bat_sleep_ex(mv, 0U);
}

static uint8_t sleep_non_wake_btn_pressed(void)
{
    if (HAL_GPIO_ReadPin(KEYSHOT_GPIO_Port, KEYSHOT_Pin) == GPIO_PIN_RESET) return 1U;
    if (HAL_GPIO_ReadPin(KEY4X_GPIO_Port,   KEY4X_Pin)   == GPIO_PIN_RESET) return 1U;
    if (HAL_GPIO_ReadPin(FILMKEY_GPIO_Port, FILMKEY_Pin) == GPIO_PIN_RESET) return 1U;
    return 0U;
}

/*
 * Brief battery-peek overlay during normal/deep sleep (triggered by SHOT / 4X / FILM):
 *   - Samples ADC1 BEFORE waking LCD backlight (with OV7725 still in Soft Sleep) to report
 *     the true lightest-load battery voltage alongside its percentage.
 *   - Displays "%u.%02uV %3u%%" in the bottom-right corner on a black screen for 3.0 s;
 *     pressing ASA during the peek wakes immediately.
 *   - Zero SD polling during peek (SD stays powered down until full wake).
 *   - Returns 1 if ASA wake was pressed during the peek (72 MHz & periph clocks left ON),
 *     0 to return cleanly to Stage 1 (1 MHz) or Stage 2 (500 kHz) sleep.
 */
static uint8_t sleep_show_battery_peek(uint8_t deep_mode, uint32_t *out_elapsed_ms)
{
    LED1(1);
    TIM6->CR1  = 0U;
    TIM6->DIER = 0U;
    TIM6->SR   = 0U;

    sleep_periph_clocks_on();
    sysclk_restore_72mhz();

    uint32_t t0 = HAL_GetTick();

    /* Sample lightest-load voltage BEFORE waking ST7789 / backlight (OV7725 remains asleep) */
    MX_ADC1_Init();
    uint16_t mv  = adc_battery_get_mv();
    uint8_t  pct = adc_mv_to_percent_light(mv);
    ADC1->CR2 &= ~(ADC_CR2_ADON | ADC_CR2_TSVREFE);
    RCC->APB2ENR &= ~RCC_APB2ENR_ADC1EN;

    uint16_t bat_col = GREEN;
    if (mv >= BAT_PRESENT_MIN_MV && pct <= 16U)
    {
        bat_col = RED;
    }
    else if (mv >= BAT_PRESENT_MIN_MV && pct <= 25U)
    {
        bat_col = YELLOW;
    }

    char bat_str[16];
    snprintf(bat_str, sizeof(bat_str), "%u.%02uV %3u%%",
             (unsigned int)(mv / 1000U), (unsigned int)((mv % 1000U) / 10U),
             (unsigned int)pct);

    lcd_sleep_exit();
    lcd_clear(BLACK);
    g_back_color = BLACK;
    lcd_show_string(258U, (uint16_t)(OSD_BAR_Y + 4U), 62U, 12U, 12U, bat_str, bat_col);
    delay_ms(20); /* Let ST7789 scan out 1 full refresh frame before enabling backlight */
    LCD_BL(1);

    uint8_t  wake_req    = 0U;
    uint8_t  asa_low_cnt = 0U;
    uint32_t show_t0     = HAL_GetTick();
    while ((uint32_t)(HAL_GetTick() - show_t0) < 3000U)
    {
        if (HAL_GPIO_ReadPin(KEYISO_GPIO_Port, KEYISO_Pin) == GPIO_PIN_RESET)
        {
            asa_low_cnt++;
            if (asa_low_cnt >= 3U)
            {
                wake_req = 1U;
                break;
            }
        }
        else
        {
            asa_low_cnt = 0U;
        }
        delay_ms(10);
    }

    if (out_elapsed_ms != NULL)
    {
        *out_elapsed_ms = (uint32_t)(HAL_GetTick() - t0);
    }

    if (wake_req)
    {
        LCD_BL(0);
    }
    else
    {
        lcd_sleep_enter();
        sleep_periph_clocks_off();
        sysclk_enter_low_power(deep_mode ? RCC_SYSCLK_DIV16 : RCC_SYSCLK_DIV8);
        if (deep_mode)
        {
            sleep_arm_tim6_deep();
        }
        else
        {
            sleep_arm_tim6_shallow();
        }
    }
    return wake_req;
}

/*
 * Two-stage low-power auto-sleep with full SD shutdown during sleep:
 *   - Always persists config/clock then unmounts & powers down SD (CMD0 + DeInit + Analog pins),
 *     eliminating all SD polling during sleep; on wake, sd_try_mount() cleanly refreshes SD state.
 *   - Stage 1 (first 5 min): 1.0 MHz HSI/8, unused peripheral/GPIO clocks gated, Analog pin park,
 *     silky 100 Hz gamma-2.0 LED1 breathing pulse (3.0 s cycle).
 *   - Stage 2 (after 5 min, or handed off from low-bat sleep): seamless zero-flicker drop to
 *     500 kHz HSI/16 + 20.000 Hz TIM6 (0 ppm), ultra-low-duty single 50 ms heartbeat blink every
 *     4.00 s (1.25% duty), and 60 s light-load battery guard (silent low-bat handoff if < 3.30V).
 *   - Short-press ASA (KEYISO / PF1) wakes immediately from either stage; SHOT/4X/FILM peeks battery.
 */
static void camera_enter_sleep_ex(uint8_t already_asleep_lp, uint8_t early_boot)
{
    uint8_t had_sd_before_sleep = 0U;

    for (;;)
    {
        uint8_t deep_mode = already_asleep_lp ? 1U : 0U;

        if (!already_asleep_lp)
        {
            had_sd_before_sleep = g_sd_ready ? 1U : 0U;
            /* Always persist latest running clock & any pending config to SD before powering down SD */
            g_cfg_save_due = 0U;
            if (!early_boot && g_sd_ready && sd_card_is_present() && !battery_is_cutoff_low())
            {
                c3m1_cfg_save(&g_cfg);
            }

            C3M1_LOG("SLEEP: enter\r\n");
            g_toast_until = 0U;

            /* 1. Freeze FIFO & VSYNC, shut down SD (CMD0 + DeInit), LCD, OV7725 (PLL off), ADC1 */
            __disable_irq();
            OV7725_WEN(0);
            g_vsync_state = 2;
            __enable_irq();
            HAL_NVIC_DisableIRQ(EXTI9_5_IRQn);
            FIFO_WE_BUF_DISABLE();
            OV7725_OE(1);

            sleep_sd_shutdown();
            lcd_sleep_enter();
            ov7725_set_sleep(1U);

            ADC1->CR2 &= ~(ADC_CR2_ADON | ADC_CR2_TSVREFE);
            RCC->APB2ENR &= ~RCC_APB2ENR_ADC1EN;

            HAL_TIM_Base_Stop_IT(&htim6);
            /* Flush awake elapsed ticks into in-RAM soft clock before suspending SysTick */
            (void)c3m1_clock_get_epoch();
            sleep_gpio_park();
            sleep_periph_clocks_off();
            sysclk_enter_low_power(RCC_SYSCLK_DIV8); /* 1 MHz for Stage 1 shallow sleep */
        }

        if (deep_mode)
        {
            sleep_arm_tim6_deep();
        }
        else
        {
            sleep_arm_tim6_shallow();
        }

        uint8_t  slot            = 0U;
        uint16_t phase           = 0U; /* Stage 1: 0..299 = 3.00 s cycle @ 100 Hz */
        uint8_t  duty            = 0U; /* Stage 1: 0..36 out of 40 */
        uint8_t  sleep_10ms      = 0U; /* Stage 1: 100 x 10 ms = 1.00 s */
        uint16_t shallow_sec     = 0U; /* Stage 1 -> Stage 2 transition at 300 s (5 min) */
        uint8_t  deep_tick       = 0U; /* Stage 2: 0..79 = 4.00 s heartbeat cycle @ 20 Hz */
        uint8_t  deep_subsec     = 0U; /* Stage 2: 0..19 = 1.00 s */
        uint8_t  deep_bat_sec    = 0U; /* Stage 2: 60 s light-load low-bat guard */
        uint8_t  deep_low_cnt    = 0U;
        uint8_t  asa_seen_high   = 0U;
        uint8_t  asa_high_cnt    = 0U;
        uint8_t  asa_low_cnt     = 0U;
        uint8_t  other_seen_high = 0U;
        uint8_t  other_high_cnt  = 0U;
        uint8_t  other_low_cnt   = 0U;
        uint8_t  woke_from_peek  = 0U;
        LED1(1);                       /* Open-Drain Hi-Z = OFF */

        while (1)
        {
            g_tim6_sleep_tick = 0U;
            __DSB();
            __WFI();
            if (!g_tim6_sleep_tick)
            {
                continue;
            }

            if (!deep_mode)
            {
                /* -------- Stage 1: Shallow Sleep (1 MHz, 4 kHz PWM, silky breathing LED) -------- */
                if (slot < duty)
                {
                    LED1(0); /* Active LOW = ON */
                }
                else
                {
                    LED1(1); /* Open-Drain Hi-Z = OFF */
                }

                slot++;
                if (slot < 40U)
                {
                    continue;
                }
                slot = 0U;

                sleep_10ms++;
                if (sleep_10ms >= 100U)
                {
                    sleep_10ms = 0U;
                    c3m1_clock_advance_sec(1U);
                    shallow_sec++;
                    if (shallow_sec >= SLEEP_SHALLOW_DURATION_SEC)
                    {
                        /* Seamless zero-flicker drop into Stage 2 (500 kHz / 20 Hz deep sleep) */
                        LED1(1);
                        deep_mode     = 1U;
                        deep_tick     = 0U;
                        deep_subsec   = 0U;
                        deep_bat_sec  = 0U;
                        deep_low_cnt  = 0U;
                        asa_high_cnt  = 0U;
                        asa_low_cnt   = 0U;
                        other_high_cnt = 0U;
                        other_low_cnt  = 0U;
                        sleep_arm_tim6_deep();
                        continue;
                    }
                }

                /* Poll ASA (KEYISO / PF1, active LOW): 30 ms release then 30 ms press to wake */
                if (HAL_GPIO_ReadPin(KEYISO_GPIO_Port, KEYISO_Pin) == GPIO_PIN_RESET)
                {
                    asa_high_cnt = 0U;
                    if (asa_seen_high)
                    {
                        asa_low_cnt++;
                        if (asa_low_cnt >= 3U)
                        {
                            break;
                        }
                    }
                }
                else
                {
                    asa_low_cnt = 0U;
                    if (!asa_seen_high)
                    {
                        asa_high_cnt++;
                        if (asa_high_cnt >= 3U)
                        {
                            asa_seen_high = 1U;
                        }
                    }
                }

                /* Poll non-wake buttons (SHOT / 4X / FILM): 3 s lightest-load battery peek */
                if (sleep_non_wake_btn_pressed())
                {
                    other_high_cnt = 0U;
                    if (other_seen_high)
                    {
                        other_low_cnt++;
                        if (other_low_cnt >= 3U)
                        {
                            uint32_t peek_ms = 0UL;
                            uint8_t  wake    = sleep_show_battery_peek(0U, &peek_ms);
                            uint32_t add_10ms = (uint32_t)sleep_10ms + ((peek_ms + 5UL) / 10UL);
                            if (add_10ms >= 100UL)
                            {
                                uint32_t add_s = add_10ms / 100UL;
                                c3m1_clock_advance_sec(add_s);
                                shallow_sec = (uint16_t)(shallow_sec + add_s);
                            }
                            sleep_10ms = (uint8_t)(add_10ms % 100UL);
                            if (wake)
                            {
                                woke_from_peek = 1U;
                                break;
                            }
                            other_seen_high = 0U;
                            other_high_cnt  = 0U;
                            other_low_cnt   = 0U;
                            asa_seen_high   = 1U;
                            asa_low_cnt     = 0U;
                        }
                    }
                }
                else
                {
                    other_low_cnt = 0U;
                    if (!other_seen_high)
                    {
                        other_high_cnt++;
                        if (other_high_cnt >= 3U)
                        {
                            other_seen_high = 1U;
                        }
                    }
                }

                /* Gamma-2.0 breathing pulse: 1.28 s inhale, 1.28 s exhale, 0.44 s gentle pause */
                phase++;
                if (phase >= 300U)
                {
                    phase = 0U;
                }
                uint32_t tri = 0UL;
                if (phase < 128U)
                {
                    tri = phase;
                }
                else if (phase < 256U)
                {
                    tri = 255U - phase;
                }
                duty = (uint8_t)(((tri * tri * 36UL) + 8064UL) / 16129UL);
            }
            else
            {
                /* -------- Stage 2: Deep Sleep (500 kHz, 20 Hz, 1.25% duty single heartbeat) -------- */
                if (deep_tick == 0U)
                {
                    LED1(0); /* 50 ms gentle pulse every 4.00 s (distinct from low-bat double-blink) */
                }
                else
                {
                    LED1(1); /* Open-Drain Hi-Z = OFF */
                }

                deep_tick++;
                if (deep_tick >= 80U)
                {
                    deep_tick = 0U;
                }

                deep_subsec++;
                if (deep_subsec >= 20U)
                {
                    deep_subsec = 0U;
                    c3m1_clock_advance_sec(1U);
                    deep_bat_sec++;
                    if (deep_bat_sec >= 60U)
                    {
                        deep_bat_sec = 0U;
                        uint16_t cur_mv = sleep_sample_bat_lp_mv();
                        if (cur_mv >= BAT_PRESENT_MIN_MV && cur_mv < BAT_SLEEP_LIGHT_MV)
                        {
                            deep_low_cnt++;
                            if (deep_low_cnt >= 2U)
                            {
                                /* Silent overnight handoff to low-bat double-blink sleep (0 screen flash) */
                                LED1(1);
                                TIM6->CR1  = 0U;
                                TIM6->DIER = 0U;
                                TIM6->SR   = 0U;
                                (void)camera_enter_low_bat_sleep_ex(cur_mv, 1U);
                                /* Battery recovered >= 25%: resume Stage 2 deep sleep seamlessly */
                                deep_tick       = 0U;
                                deep_subsec     = 0U;
                                deep_bat_sec    = 0U;
                                deep_low_cnt    = 0U;
                                asa_seen_high   = 0U;
                                asa_high_cnt    = 0U;
                                asa_low_cnt     = 0U;
                                other_seen_high = 0U;
                                other_high_cnt  = 0U;
                                other_low_cnt   = 0U;
                                sleep_arm_tim6_deep();
                                continue;
                            }
                        }
                        else
                        {
                            deep_low_cnt = 0U;
                        }
                    }
                }

                /* Poll ASA @ 20 Hz: 100 ms release then 50 ms press to wake immediately */
                if (HAL_GPIO_ReadPin(KEYISO_GPIO_Port, KEYISO_Pin) == GPIO_PIN_RESET)
                {
                    asa_high_cnt = 0U;
                    if (asa_seen_high)
                    {
                        asa_low_cnt++;
                        if (asa_low_cnt >= 1U)
                        {
                            break;
                        }
                    }
                }
                else
                {
                    asa_low_cnt = 0U;
                    if (!asa_seen_high)
                    {
                        asa_high_cnt++;
                        if (asa_high_cnt >= 2U)
                        {
                            asa_seen_high = 1U;
                        }
                    }
                }

                /* Poll non-wake buttons @ 20 Hz: 100 ms release then 100 ms press for 3 s battery peek */
                if (sleep_non_wake_btn_pressed())
                {
                    other_high_cnt = 0U;
                    if (other_seen_high)
                    {
                        other_low_cnt++;
                        if (other_low_cnt >= 2U)
                        {
                            uint32_t peek_ms = 0UL;
                            uint8_t  wake    = sleep_show_battery_peek(1U, &peek_ms);
                            uint32_t add_50ms = (uint32_t)deep_subsec + ((peek_ms + 25UL) / 50UL);
                            if (add_50ms >= 20UL)
                            {
                                c3m1_clock_advance_sec(add_50ms / 20UL);
                            }
                            deep_subsec = (uint8_t)(add_50ms % 20UL);
                            if (wake)
                            {
                                woke_from_peek = 1U;
                                break;
                            }
                            other_seen_high = 0U;
                            other_high_cnt  = 0U;
                            other_low_cnt   = 0U;
                            asa_seen_high   = 1U;
                            asa_low_cnt     = 0U;
                        }
                    }
                }
                else
                {
                    other_low_cnt = 0U;
                    if (!other_seen_high)
                    {
                        other_high_cnt++;
                        if (other_high_cnt >= 2U)
                        {
                            other_seen_high = 1U;
                        }
                    }
                }
            }
        }

        /* 3. Wake up: LED OFF, restore peripheral clocks, 72 MHz PLL & parked GPIOs */
        LED1(1);
        TIM6->CR1  = 0U;
        TIM6->DIER = 0U;
        TIM6->SR   = 0U;

        if (!woke_from_peek)
        {
            sleep_periph_clocks_on();
            sysclk_restore_72mhz();
        }
        sleep_gpio_unpark();
        c3m1_clock_resync_tick();
        MX_TIM6_Init();
        MX_ADC1_Init();

        if (early_boot)
        {
            if (!woke_from_peek)
            {
                lcd_sleep_exit();
            }
            g_bat_mv = adc_battery_get_mv();
            if (g_bat_mv >= BAT_PRESENT_MIN_MV && g_bat_mv < BAT_SLEEP_MV)
            {
                (void)camera_enter_low_bat_sleep(g_bat_mv);
                already_asleep_lp = 1U;
                continue;
            }
            OV7725_OE(0);
            FIFO_WE_BUF_ENABLE();
            g_vsync_state = 0;
            __HAL_GPIO_EXTI_CLEAR_IT(OV7725_VSYNC_Pin);
            HAL_NVIC_EnableIRQ(EXTI9_5_IRQn);
            LCD_BL(1);
            C3M1_LOG("SLEEP: wake (boot)\r\n");
            return;
        }

        /* 4. Wake OV7725 PLL first (warms up during SD remount + LCD settle), then remount SD cleanly */
        ov7725_set_sleep(0U);

        /* Re-probe & remount SD card fresh on wake (covers same card, swapped card, or removed card) */
        uint8_t  prev_dial  = g_dial_pos;
        uint8_t  prev_iso   = g_iso_idx;
        uint32_t wake_epoch = c3m1_clock_get_epoch();
        uint8_t  sd_mounted = sd_try_mount(); /* Syncs g_darkcal + TGT_* on both mount and cardless/error paths */
        if (sd_mounted)
        {
            /* Guard against clock rollback when g_clock_valid==0 (e.g. new card auto-slept in boot clock);
             * only adopt card's saved_epoch if sleeping cardless and a newer card was inserted during sleep. */
            if (had_sd_before_sleep || c3m1_clock_get_epoch() < wake_epoch)
            {
                c3m1_clock_set_epoch(wake_epoch);
            }
        }

        OV7725_OE(0);
        FIFO_WE_BUF_ENABLE();
        g_vsync_state = 0;
        __HAL_GPIO_EXTI_CLEAR_IT(OV7725_VSYNC_Pin);
        HAL_NVIC_EnableIRQ(EXTI9_5_IRQn);

        key_init_state(); /* long_fired = pressed -> swallows current ASA press cleanly */
        g_dial_pos = camera_sync_dial_on_resume();
        if (sd_mounted && !battery_is_cutoff_low())
        {
            g_cfg_save_due = 0U;
            c3m1_cfg_save(&g_cfg);
        }
        ae_seed_on_mode_transition(prev_dial, prev_iso);
        g_last_auto_s_label[0] = '\0';
        g_last_auto_i_label[0] = '\0';
        g_pending_ae_apply     = 0U;
        g_wind_box_drawn       = 0U;
        raw_apply_preview_exposure(1U);
        g_exposure_dirty_frames = 4U; /* Guard instant post-wake capture while PLL/ABLC settles */

        /* 5. Wake ST7789 (120 ms settle overlaps sensor warm-up; skip if already awake from peek) */
        if (!woke_from_peek)
        {
            lcd_sleep_exit();
        }
        g_bat_mv = adc_battery_get_mv();
        if (g_bat_mv >= BAT_PRESENT_MIN_MV && g_bat_mv < BAT_SLEEP_MV)
        {
            (void)camera_enter_low_bat_sleep(g_bat_mv);
            already_asleep_lp = 1U;
            continue;
        }

        osd_rebuild_bar_buf(NULL, WHITE);

        vsync_reset_idle(); /* Discard any early post-sleep frame; capture 1 fully settled fresh frame */
        if (wait_vsync_state(2U, 350UL))
        {
            ov7725_camera_refresh();
        }
        else
        {
            lcd_clear(BLACK);
            osd_draw_bar(NULL, WHITE);
        }

        LCD_BL(1);
        g_pending_btn_evts = BTN_EVT_NONE;
        g_osd_dirty = 1;
        C3M1_LOG("SLEEP: wake\r\n");
        return;
    }
}

static void camera_enter_sleep(void)
{
    camera_enter_sleep_ex(0U, 0U);
}

/*
 * Modal power watchdog shared by boot clock setup, menu, and playback loops (M3):
 *   - Polls battery every BAT_POLL_INTERVAL_MS (2s); 2 consecutive samples < 3.20V trigger low-bat sleep.
 *   - Enforces configured AUTO SLEEP inactivity timeout so idle modal UI never drains battery to cutoff.
 *   - Returns 1 if the camera entered sleep and subsequently woke up (caller should exit modal cleanly).
 */
uint8_t c3m1_power_service_modal(uint32_t *last_act_tick)
{
    static uint32_t s_modal_bat_tick = 0UL;
    static uint8_t  s_modal_low_cnt  = 0U;

    uint32_t now = HAL_GetTick();
    if (s_modal_bat_tick == 0UL || (uint32_t)(now - s_modal_bat_tick) >= BAT_POLL_INTERVAL_MS)
    {
        s_modal_bat_tick = now;
        uint16_t mv = adc_battery_get_mv();
        int32_t diff = (int32_t)mv - (int32_t)g_bat_mv;
        if (diff < 0) diff = -diff;
        if (diff >= 20L)
        {
            g_bat_mv = mv;
            g_osd_dirty = 1;
        }
        if (mv >= BAT_PRESENT_MIN_MV && mv < BAT_SLEEP_MV)
        {
            s_modal_low_cnt++;
            if (s_modal_low_cnt >= 2U)
            {
                g_bat_mv        = mv;
                s_modal_low_cnt = 0U;
                if (camera_enter_low_bat_sleep(mv))
                {
                    camera_enter_sleep_ex(1U, 0U);
                }
                uint32_t wake_tick = HAL_GetTick();
                s_modal_bat_tick = wake_tick;
                if (last_act_tick != NULL) *last_act_tick = wake_tick;
                return 1U;
            }
        }
        else
        {
            s_modal_low_cnt = 0U;
        }
    }

    uint32_t sleep_ms = c3m1_cfg_auto_sleep_ms(&g_cfg);
    if (sleep_ms > 0UL && last_act_tick != NULL && (uint32_t)(now - *last_act_tick) >= sleep_ms)
    {
        s_modal_low_cnt = 0U;
        camera_enter_sleep();
        uint32_t wake_tick = HAL_GetTick();
        s_modal_bat_tick = wake_tick;
        *last_act_tick   = wake_tick;
        return 1U;
    }
    return 0U;
}

/* ======================== ST-Link SWD RTT Host Bridge ======================== */
static uint8_t swd_parse_u16_n(const char *s, uint8_t n, uint16_t *out)
{
    uint16_t v = 0U;
    for (uint8_t i = 0U; i < n; i++)
    {
        char c = s[i];
        if (c < '0' || c > '9') return 0U;
        v = (uint16_t)(v * 10U + (uint16_t)(c - '0'));
    }
    *out = v;
    return 1U;
}

#define SWD_COL_HEADER_BG    0x0128U
#define SWD_COL_DIVIDER      0x4208U
#define SWD_COL_DIM          0x9CD3U

typedef struct
{
    uint32_t *last_act_tick;
    uint8_t   had_sd;
    uint8_t   log_en;
    uint8_t   abort_exit;
} swd_modal_state_t;

static void swd_ui_draw_row(uint16_t y, const char *text, uint16_t color)
{
    lcd_fill(12U, y, 314U, (uint16_t)(y + 15U), BLACK);
    g_back_color = BLACK;
    lcd_show_string(14U, y, 298U, 16U, 16U, text, color);
}

static void swd_ui_set_state(const char *state, uint16_t col)
{
    char line[40];
    snprintf(line, sizeof(line), "STATE : %-28.28s", state);
    swd_ui_draw_row(74U, line, col);
}

static void swd_ui_set_cmd(const char *cmd, uint16_t col)
{
    char line[40];
    snprintf(line, sizeof(line), "CMD   : %-28.28s", cmd);
    swd_ui_draw_row(98U, line, col);
}

static void swd_ui_draw_progress(uint32_t done, uint32_t total, const char *done_msg)
{
    if (total == 0UL)
    {
        lcd_fill(12U, 192U, 314U, 211U, BLACK);
        if (done_msg != NULL && done_msg[0] != '\0')
        {
            g_back_color = BLACK;
            lcd_show_string(14U, 194U, 298U, 16U, 16U, done_msg, GREEN);
        }
        return;
    }

    const uint16_t bx0 = 14U;
    const uint16_t bx1 = 246U;
    const uint16_t by0 = 193U;
    const uint16_t by1 = 209U;
    uint16_t inner_w   = (uint16_t)(bx1 - bx0 - 3U);
    uint32_t pct       = (done >= total) ? 100UL : ((uint32_t)(((uint64_t)done * 100ULL) / (uint64_t)total));
    uint16_t fill_w    = (uint16_t)(((uint32_t)inner_w * pct) / 100UL);

    lcd_draw_rectangle(bx0, by0, bx1, by1, CYAN);
    if (fill_w > 0U)
    {
        lcd_fill((uint16_t)(bx0 + 2U), (uint16_t)(by0 + 2U),
                 (uint16_t)(bx0 + 1U + fill_w), (uint16_t)(by1 - 2U), CYAN);
    }
    if (fill_w < inner_w)
    {
        lcd_fill((uint16_t)(bx0 + 2U + fill_w), (uint16_t)(by0 + 2U),
                 (uint16_t)(bx1 - 2U), (uint16_t)(by1 - 2U), BLACK);
    }

    char pbuf[8];
    snprintf(pbuf, sizeof(pbuf), "%3lu%%", (unsigned long)pct);
    lcd_fill(252U, 193U, 314U, 209U, BLACK);
    g_back_color = BLACK;
    lcd_show_string(254U, 193U, 56U, 16U, 16U, pbuf, YELLOW);
}

static void swd_ui_draw_footer(const char *right_msg, uint16_t right_col)
{
    char ver_line[44];
    lcd_fill(0U, 218U, 319U, 239U, BLACK);
    lcd_draw_hline(0U, 218U, 320U, SWD_COL_DIVIDER);
    g_back_color = BLACK;
    snprintf(ver_line, sizeof(ver_line), "%s (%s)", FW_VERSION_STR, FW_GIT_HASH_STR);
    lcd_show_string(6U, 223U, 230U, 12U, 12U, ver_line, SWD_COL_DIM);
    if (right_msg != NULL)
    {
        size_t slen = strlen(right_msg);
        uint16_t sw = (uint16_t)(slen * 6U);
        uint16_t sx = (sw < 100U) ? (uint16_t)(314U - sw) : 214U;
        lcd_show_string(sx, 223U, (uint16_t)(318U - sx), 12U, 12U, right_msg, right_col);
    }
}

static void swd_ui_draw_static(void)
{
    lcd_fill(0U, 0U, 319U, 23U, SWD_COL_HEADER_BG);
    lcd_draw_hline(0U, 24U, 320U, CYAN);
    g_back_color = SWD_COL_HEADER_BG;
    lcd_show_string(8U, 4U, 160U, 16U, 16U, "PC LINK", WHITE);
    lcd_show_string(248U, 6U, 66U, 12U, 12U, "ASA:EXIT", CYAN);

    lcd_fill(0U, 25U, 319U, 217U, BLACK);
    g_back_color = BLACK;
    lcd_show_string(14U, 31U, 296U, 12U, 12U, "3-WIRE SWD ONLY (NO 3.3V WIRE!)", YELLOW);
    lcd_show_string(14U, 47U, 296U, 12U, 12U, "SWDIO + SWCLK + GND -> c3m1_swd.py", SWD_COL_DIM);
    lcd_draw_hline(12U, 64U, 296U, SWD_COL_DIVIDER);
#if defined(C3M1_APP_BUILD)
    swd_ui_draw_footer("LEVER:OPT RX", CYAN);
#else
    swd_ui_draw_footer(NULL, SWD_COL_DIM);
#endif
}

static void swd_ui_refresh_live(const c3m1_menu_ctx_t *ctx, uint8_t had_sd)
{
    char line[40];

    if (ctx->sd_ready && sd_card_is_present())
    {
        snprintf(line, sizeof(line), "SD    : READY (%lu MB)", (unsigned long)(g_sd_free_kb >> 10));
        swd_ui_draw_row(122U, line, GREEN);
    }
    else if (sd_card_is_present())
    {
        swd_ui_draw_row(122U, had_sd ? "SD    : UNFORMATTED" : "SD    : EXIT TO MOUNT", ORANGE);
    }
    else
    {
        swd_ui_draw_row(122U, "SD    : NO CARD", RED);
    }

    c3m1_datetime_t dt;
    c3m1_clock_get_datetime(&dt);
    snprintf(line, sizeof(line), "TIME  : %04u-%02u-%02u %02u:%02u:%02u",
             (unsigned int)dt.year, (unsigned int)dt.month, (unsigned int)dt.day,
             (unsigned int)dt.hour, (unsigned int)dt.min, (unsigned int)dt.sec);
    swd_ui_draw_row(146U, line, WHITE);

    g_bat_mv = adc_battery_get_mv();
    uint8_t pct = adc_mv_to_percent(g_bat_mv);
    snprintf(line, sizeof(line), "BAT   : %u.%02uV (%u%%)",
             (unsigned int)(g_bat_mv / 1000U), (unsigned int)((g_bat_mv % 1000U) / 10U),
             (unsigned int)pct);
    swd_ui_draw_row(170U, line, (pct <= 15U) ? RED : YELLOW);
}

typedef struct
{
    swd_modal_state_t *st;
    uint32_t           led_tick;
} swd_xfer_ui_t;

static uint8_t swd_app_should_abort(void *user)
{
    swd_xfer_ui_t *u = (swd_xfer_ui_t *)user;
    if (key_poll_events() & (BTN_EVT_ISO | BTN_EVT_ISO_LONG))
    {
        u->st->abort_exit = 1U;
        return 1U;
    }
    uint32_t now_t = HAL_GetTick();
    *u->st->last_act_tick = now_t;
    if ((now_t - u->led_tick) >= 80UL)
    {
        LED1_TOGGLE();
        u->led_tick = now_t;
    }
    return 0U;
}

static void swd_app_on_progress(void *user, const char *stage, uint32_t done, uint32_t total)
{
    swd_xfer_ui_t *u = (swd_xfer_ui_t *)user;
    (void)stage;
    *u->st->last_act_tick = HAL_GetTick();
    swd_ui_draw_progress(done, total, NULL);
}

static void __attribute__((noinline)) swd_link_exec(c3m1_menu_ctx_t *ctx, const char *cmd, swd_modal_state_t *st)
{
    *st->last_act_tick   = HAL_GetTick();
    g_last_activity_tick = *st->last_act_tick;

    if (strcmp(cmd, "ping") == 0)
    {
        swd_ui_set_cmd("ping", CYAN);
        c3m1_rtt_printf_blocking(500U, "OK PONG\n");
        swd_ui_set_state("CONNECTED", GREEN);
        return;
    }
    if (strcmp(cmd, "help") == 0)
    {
        swd_ui_set_cmd("help", CYAN);
        c3m1_rtt_printf_blocking(500U, "OK CMDS: ping status time sync ls get put log\n");
        return;
    }
    if (strcmp(cmd, "status") == 0)
    {
        swd_ui_set_cmd("status", CYAN);
        uint32_t div     = sdio_get_active_clkdiv();
        uint32_t mhz_x10 = (ctx->sd_ready != 0U) ? ((720UL + (div + 2UL) / 2UL) / (div + 2UL)) : 0UL;
        uint16_t bl4[4];
        c3m1_black_level_grbg12(g_lut_last_gain_x, bl4);
        c3m1_rtt_printf_blocking(
            500U,
            "OK FW=%s(%s) BAT=%umV(%u%%) VF=%uF/%ums SHT=%u GX=%u WB=%u/%u(%uK) BL=%u,%u,%u,%u SD=%u BUS=%lu.%luMHz FREE=%luKB\n",
            FW_VERSION_STR, FW_GIT_HASH_STR,
            (unsigned int)g_bat_mv, (unsigned int)adc_mv_to_percent(g_bat_mv),
            (unsigned int)g_vf_fps, (unsigned int)g_vf_paint_ms_avg,
            (unsigned int)ShutterCount, (unsigned int)g_lut_last_gain_x,
            (unsigned int)g_wb_r_q8, (unsigned int)g_wb_b_q8,
            (unsigned int)c3m1_wb_gains_to_kelvin(g_wb_r_q8, g_wb_b_q8),
            (unsigned int)bl4[0], (unsigned int)bl4[1], (unsigned int)bl4[2], (unsigned int)bl4[3],
            (unsigned int)ctx->sd_ready,
            (unsigned long)(mhz_x10 / 10UL), (unsigned long)(mhz_x10 % 10UL),
            (unsigned long)g_sd_free_kb);
        swd_ui_set_state("CONNECTED", GREEN);
        return;
    }
    if (strcmp(cmd, "time") == 0)
    {
        swd_ui_set_cmd("time", CYAN);
        c3m1_datetime_t dt;
        c3m1_clock_get_datetime(&dt);
        c3m1_rtt_printf_blocking(500U, "OK TIME=%04u-%02u-%02u %02u:%02u:%02u\n",
                                 (unsigned int)dt.year, (unsigned int)dt.month, (unsigned int)dt.day,
                                 (unsigned int)dt.hour, (unsigned int)dt.min, (unsigned int)dt.sec);
        swd_ui_set_state("CONNECTED", GREEN);
        return;
    }
    if (strncmp(cmd, "sync ", 5U) == 0)
    {
        /* Format: sync YYYY-MM-DD HH:MM:SS (19 chars after "sync ") */
        const char *p = cmd + 5;
        uint16_t yr, mo, dy, hr, mn, sc;
        if (strlen(p) != 19U || p[4] != '-' || p[7] != '-' || p[10] != ' ' || p[13] != ':' || p[16] != ':' ||
            !swd_parse_u16_n(p + 0, 4U, &yr) || !swd_parse_u16_n(p + 5, 2U, &mo) ||
            !swd_parse_u16_n(p + 8, 2U, &dy) || !swd_parse_u16_n(p + 11, 2U, &hr) ||
            !swd_parse_u16_n(p + 14, 2U, &mn) || !swd_parse_u16_n(p + 17, 2U, &sc) ||
            yr < C3M1_CLOCK_YEAR_MIN || yr > C3M1_CLOCK_YEAR_MAX ||
            mo < 1U || mo > 12U || dy < 1U || dy > c3m1_clock_days_in_month(yr, (uint8_t)mo) ||
            hr > 23U || mn > 59U || sc > 59U)
        {
            swd_ui_set_cmd("sync (BAD TIME)", RED);
            c3m1_rtt_printf_blocking(500U, "ERR BAD_TIME\n");
            return;
        }
        c3m1_datetime_t dt = { yr, (uint8_t)mo, (uint8_t)dy, (uint8_t)hr, (uint8_t)mn, (uint8_t)sc };
        c3m1_clock_set_datetime(&dt);
        g_clock_valid = 1U;
        if (ctx->sd_ready && sd_card_is_present() && !battery_is_cutoff_low())
        {
            (void)c3m1_cfg_save(&g_cfg);
        }
        swd_ui_set_cmd("sync-time OK", GREEN);
        swd_ui_set_state("CONNECTED", GREEN);
        swd_ui_refresh_live(ctx, st->had_sd);
        c3m1_rtt_printf_blocking(500U, "OK SYNC %04u-%02u-%02u %02u:%02u:%02u\n",
                                 (unsigned int)dt.year, (unsigned int)dt.month, (unsigned int)dt.day,
                                 (unsigned int)dt.hour, (unsigned int)dt.min, (unsigned int)dt.sec);
        return;
    }
    if (strcmp(cmd, "log 1") == 0)
    {
        st->log_en = 1U;
        swd_ui_set_cmd("log 1 (STREAMING)", CYAN);
        swd_ui_set_state("LOGGING 1Hz", CYAN);
        c3m1_rtt_printf_blocking(500U, "OK LOG=1\n");
        return;
    }
    if (strcmp(cmd, "log 0") == 0)
    {
        st->log_en = 0U;
        swd_ui_set_cmd("log 0", CYAN);
        swd_ui_set_state("READY", GREEN);
        c3m1_rtt_printf_blocking(500U, "OK LOG=0\n");
        return;
    }
    if (strcmp(cmd, "ls") == 0 || strncmp(cmd, "ls ", 3U) == 0)
    {
        if (!ctx->sd_ready || !sd_card_is_present())
        {
            swd_ui_set_cmd("ls (NO SD)", ORANGE);
            swd_ui_set_state("NO SD CARD", RED);
            swd_ui_draw_progress(0UL, 0UL, NULL);
            c3m1_rtt_printf_blocking(500U, "ERR NO_SD\n");
            return;
        }
        swd_ui_set_cmd(cmd, CYAN);
        swd_ui_set_state("LISTING SD...", YELLOW);

        swd_xfer_ui_t xui = { st, HAL_GetTick() };
        c3m1_rtt_xfer_hooks_t hooks = {
            .fil          = &file,
            .io_buf       = s_sd_io_buf,
            .io_buf_size  = sizeof(s_sd_io_buf),
            .allow_write  = 0U,
            .should_abort = swd_app_should_abort,
            .on_progress  = NULL,
            .user         = &xui,
        };
        uint8_t res = C3M1_BL->rtt_cmd_ls((cmd[2] == ' ') ? (cmd + 3) : NULL, &hooks);
        LED1(1);
        *st->last_act_tick   = HAL_GetTick();
        g_last_activity_tick = *st->last_act_tick;
        if (res == C3M1_RTT_XFER_OK)
        {
            swd_ui_set_state("CONNECTED", GREEN);
        }
        else if (res != C3M1_RTT_XFER_ABORTED)
        {
            swd_ui_set_state("LS ERR", RED);
        }
        return;
    }
    if (strncmp(cmd, "get ", 4U) == 0)
    {
        if (!ctx->sd_ready || !sd_card_is_present())
        {
            swd_ui_set_cmd("get (NO SD)", ORANGE);
            swd_ui_set_state("NO SD CARD", RED);
            swd_ui_draw_progress(0UL, 0UL, NULL);
            c3m1_rtt_printf_blocking(500U, "ERR NO_SD\n");
            return;
        }
        const char *base = strrchr(cmd + 4, '/');
        const char *name = (base != NULL && base[1] != '\0') ? (base + 1) : (cmd + 4);
        char cdisp[32];
        snprintf(cdisp, sizeof(cdisp), "get %.24s", name);
        swd_ui_set_cmd(cdisp, CYAN);
        swd_ui_set_state("TRANSFERRING...", CYAN);
        swd_ui_draw_footer("ASA:ABORT", YELLOW);

        swd_xfer_ui_t xui = { st, HAL_GetTick() };
        c3m1_rtt_xfer_hooks_t hooks = {
            .fil          = &file,
            .io_buf       = s_sd_io_buf,
            .io_buf_size  = sizeof(s_sd_io_buf),
            .allow_write  = 0U,
            .should_abort = swd_app_should_abort,
            .on_progress  = swd_app_on_progress,
            .user         = &xui,
        };
        uint8_t res = C3M1_BL->rtt_cmd_get(cmd + 4, &hooks);
        LED1(1);
        *st->last_act_tick   = HAL_GetTick();
        g_last_activity_tick = *st->last_act_tick;
        swd_ui_draw_footer("ASA:EXIT", CYAN);
        if (res == C3M1_RTT_XFER_OK)
        {
            swd_ui_set_state("TRANSFER OK", GREEN);
            swd_ui_draw_progress(0UL, 0UL, "CRC32 VERIFIED");
        }
        else if (res != C3M1_RTT_XFER_ABORTED)
        {
            swd_ui_set_state("TRANSFER ERR", RED);
            swd_ui_draw_progress(0UL, 0UL, NULL);
        }
        return;
    }
    if (strncmp(cmd, "put ", 4U) == 0)
    {
        if (!ctx->sd_ready || !sd_card_is_present())
        {
            swd_ui_set_cmd("put (NO SD)", ORANGE);
            swd_ui_set_state("NO SD CARD", RED);
            swd_ui_draw_progress(0UL, 0UL, NULL);
            c3m1_rtt_printf_blocking(500U, "ERR NO_SD\n");
            return;
        }
        const char *base = strrchr(cmd + 4, '/');
        const char *name = (base != NULL && base[1] != '\0') ? (base + 1) : "file";
        char cdisp[32];
        snprintf(cdisp, sizeof(cdisp), "put %.24s", name);
        swd_ui_set_cmd(cdisp, CYAN);
        swd_ui_set_state("RECEIVING...", CYAN);
        swd_ui_draw_footer("ASA:ABORT", YELLOW);

        swd_xfer_ui_t xui = { st, HAL_GetTick() };
        c3m1_rtt_xfer_hooks_t hooks = {
            .fil          = &file,
            .io_buf       = s_sd_io_buf,
            .io_buf_size  = sizeof(s_sd_io_buf),
            .allow_write  = battery_is_cutoff_low() ? 0U : 1U,
            .should_abort = swd_app_should_abort,
            .on_progress  = swd_app_on_progress,
            .user         = &xui,
        };
        uint8_t res = C3M1_BL->rtt_cmd_put(cmd + 4, &hooks);
        LED1(1);
        *st->last_act_tick   = HAL_GetTick();
        g_last_activity_tick = *st->last_act_tick;
        swd_ui_draw_footer("ASA:EXIT", CYAN);
        if (res == C3M1_RTT_XFER_OK)
        {
            sd_refresh_free_kb();
            swd_ui_refresh_live(ctx, st->had_sd);
            swd_ui_set_state("UPLOAD OK", GREEN);
            swd_ui_draw_progress(0UL, 0UL, "CRC32 VERIFIED");
        }
        else if (res != C3M1_RTT_XFER_ABORTED)
        {
            swd_ui_set_state("UPLOAD ERR", RED);
            swd_ui_draw_progress(0UL, 0UL, NULL);
        }
        return;
    }

    swd_ui_set_cmd("ERR UNKNOWN", ORANGE);
    c3m1_rtt_printf_blocking(500U, "ERR UNKNOWN\n");
}

#if defined(C3M1_APP_BUILD)
static uint8_t opt_rx_run_modal(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick,
                                c3m1_datetime_t *time_out);
static void    fw_update_run_modal(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick);
#endif

static void __attribute__((noinline)) swd_link_run_modal(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    /* Wait for opening SHOT press release so no stray event leaks into modal */
    uint32_t t0 = HAL_GetTick();
    while (key_any_top_button_pressed() && (HAL_GetTick() - t0) < 400UL)
    {
        delay_ms(10);
    }
    key_init_state();

    /* Drain any stale RTT Down bytes queued before entering SWD PC LINK */
    char drain_buf[32];
    while (c3m1_rtt_read(drain_buf, sizeof(drain_buf)) > 0UL) {}

    swd_ui_draw_static();
    swd_ui_set_state("READY", GREEN);
    swd_ui_set_cmd("WAITING HOST...", SWD_COL_DIM);
    swd_ui_draw_progress(0UL, 0UL, NULL);
    swd_ui_refresh_live(ctx, had_sd);

    swd_modal_state_t st = {
        .last_act_tick = last_act_tick,
        .had_sd        = had_sd,
        .log_en        = 0U,
        .abort_exit    = 0U,
    };
    char    cmd_buf[96];
    uint8_t cmd_len      = 0U;
    uint8_t cmd_ovf      = 0U;
    uint32_t last_ui_tick = HAL_GetTick();

    while (!st.abort_exit)
    {
        if (had_sd && !ctx->is_sd_present_fn())
        {
            ctx->sd_removed_in_menu = 1U;
            break;
        }
        if (c3m1_power_service_modal(last_act_tick))
        {
            ctx->woke_from_sleep = 1U;
            break;
        }

        /* 1. Service incoming RTT commands at ~1 ms latency (1 byte at a time so binary put payloads stay aligned) */
        char ch;
        while (!st.abort_exit && c3m1_rtt_read(&ch, 1UL) == 1UL)
        {
            if (ch == '\r')
            {
                continue;
            }
            if (ch == '\n')
            {
                if (cmd_ovf != 0U)
                {
                    cmd_len = 0U;
                    cmd_ovf = 0U;
                    c3m1_rtt_printf_blocking(500U, "ERR TOO_LONG\n");
                }
                else if (cmd_len > 0U)
                {
                    cmd_buf[cmd_len] = '\0';
                    cmd_len          = 0U;
                    swd_link_exec(ctx, cmd_buf, &st);
                }
            }
            else if (cmd_len < (uint8_t)(sizeof(cmd_buf) - 1U))
            {
                cmd_buf[cmd_len++] = ch;
            }
            else
            {
                cmd_ovf = 1U;
            }
        }
        if (st.abort_exit)
        {
            break;
        }

        /* 2. Check ASA (KEYISO) to exit back to menu, or long film lever for Optical RX */
        uint8_t evts = key_poll_events();
        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            *last_act_tick = HAL_GetTick();
        }
        if (evts & (BTN_EVT_ISO | BTN_EVT_ISO_LONG))
        {
            break;
        }
#if defined(C3M1_APP_BUILD)
        if (evts & BTN_EVT_FILM_LONG)
        {
            if (!ctx->sd_ready || !sd_card_is_present())
            {
                swd_ui_set_state("NO SD CARD", RED);
                swd_ui_set_cmd("INSERT SD FOR OPT RX", ORANGE);
            }
            else
            {
                uint8_t rx = opt_rx_run_modal(ctx, had_sd, last_act_tick, NULL);
                if (ctx->sd_removed_in_menu || ctx->woke_from_sleep)
                {
                    break;
                }
                if (rx == 1U)
                {
                    fw_update_run_modal(ctx, had_sd, last_act_tick);
                    if (ctx->sd_removed_in_menu || ctx->woke_from_sleep)
                    {
                        break;
                    }
                }
                while (c3m1_rtt_read(drain_buf, sizeof(drain_buf)) > 0UL) {}
                swd_ui_draw_static();
                swd_ui_set_state("READY", GREEN);
                swd_ui_set_cmd((rx == 2U) ? "OPTICAL LUT SAVED" : "WAITING HOST...",
                               (rx == 2U) ? GREEN : SWD_COL_DIM);
                swd_ui_draw_progress(0UL, 0UL, NULL);
                swd_ui_refresh_live(ctx, had_sd);
                last_ui_tick = HAL_GetTick();
            }
        }
#endif

        /* 3. Refresh live clock/battery/SD rows (and optional 1 Hz RTT log) */
        uint32_t now = HAL_GetTick();
        if ((now - last_ui_tick) >= 1000UL)
        {
            last_ui_tick = now;
            swd_ui_refresh_live(ctx, had_sd);
            if (st.log_en != 0U)
            {
                c3m1_datetime_t dt;
                c3m1_clock_get_datetime(&dt);
                c3m1_rtt_printf_nonblock(
                    "LOG BAT=%umV(%u%%) SD=%u FREE=%luKB TIME=%04u-%02u-%02u_%02u:%02u:%02u\n",
                    (unsigned int)g_bat_mv, (unsigned int)adc_mv_to_percent(g_bat_mv),
                    (unsigned int)ctx->sd_ready, (unsigned long)g_sd_free_kb,
                    (unsigned int)dt.year, (unsigned int)dt.month, (unsigned int)dt.day,
                    (unsigned int)dt.hour, (unsigned int)dt.min, (unsigned int)dt.sec);
            }
        }

        delay_ms(1);
    }

    if (!ctx->woke_from_sleep)
    {
        /* Refresh body's BL<6HEX>.BIN in case PC LINK added/updated/deleted it */
        if (ctx->sd_ready && sd_card_is_present())
        {
            g_darkcal_valid = c3m1_darkcal_load(&g_darkcal, !battery_is_cutoff_low());
            darkcal_sync_sensor_tgt();
        }
        /* Wait for ASA release so exiting SWD PC LINK never leaks an ASA press into the parent menu */
        uint32_t tr = HAL_GetTick();
        while (key_any_top_button_pressed() && (HAL_GetTick() - tr) < 500UL)
        {
            delay_ms(10);
        }
        key_init_state();
    }
}

/* ======================== In-Camera Dark-Frame Black-Level Calibration Modal ======================== */
#define DARKCAL_COL_HDR_BG   0x0128U
#define DARKCAL_COL_DIVIDER  0x4208U
#define DARKCAL_COL_DIM      0x9CD3U

static void dark_cal_draw_screen(uint8_t lang)
{
    char line[64];
    lcd_clear(BLACK);
    lcd_fill(0U, 0U, 319U, 23U, DARKCAL_COL_HDR_BG);
    ui_draw_text(8U, 4U, 304U, 16U, c3m1_tr(lang, STR_ITEM_DARK_CAL), WHITE, DARKCAL_COL_HDR_BG, lang);
    lcd_draw_hline(0U, 24U, 320U, DARKCAL_COL_DIVIDER);

    g_back_color = BLACK;
    if (g_darkcal_valid != 0U)
    {
        snprintf(line, sizeof(line), "STATUS: CALIBRATED (TGT 0x%02X)", (unsigned int)g_darkcal.tgt_reg);
        lcd_show_string(14U, 34U, 292U, 16U, 16U, line, GREEN);

        snprintf(line, sizeof(line), "100:%3u/%3u/%3u/%3u  400:%3u/%3u/%3u/%3u",
                 (unsigned int)g_darkcal.bl[0][0], (unsigned int)g_darkcal.bl[0][1],
                 (unsigned int)g_darkcal.bl[0][2], (unsigned int)g_darkcal.bl[0][3],
                 (unsigned int)g_darkcal.bl[1][0], (unsigned int)g_darkcal.bl[1][1],
                 (unsigned int)g_darkcal.bl[1][2], (unsigned int)g_darkcal.bl[1][3]);
        lcd_show_string(14U, 58U, 296U, 12U, 12U, line, CYAN);

        snprintf(line, sizeof(line), "1600:%3u/%3u/%3u/%3u 3200:%3u/%3u/%3u/%3u",
                 (unsigned int)g_darkcal.bl[2][0], (unsigned int)g_darkcal.bl[2][1],
                 (unsigned int)g_darkcal.bl[2][2], (unsigned int)g_darkcal.bl[2][3],
                 (unsigned int)g_darkcal.bl[3][0], (unsigned int)g_darkcal.bl[3][1],
                 (unsigned int)g_darkcal.bl[3][2], (unsigned int)g_darkcal.bl[3][3]);
        lcd_show_string(14U, 74U, 296U, 12U, 12U, line, CYAN);
    }
    else
    {
        lcd_show_string(14U, 34U, 292U, 16U, 16U, "STATUS: DEFAULT (TGT 0x80)", DARKCAL_COL_DIM);
        lcd_show_string(14U, 58U, 296U, 12U, 12U, "Hardware ABLC default (no cal file)", DARKCAL_COL_DIM);
    }

    lcd_draw_hline(14U, 96U, 292U, DARKCAL_COL_DIVIDER);
    lcd_show_string(46U, 108U, 240U, 16U, 16U, "COVER LENS COMPLETELY!", RED);
    lcd_show_string(34U, 132U, 260U, 12U, 12U, "Block all light before starting (~3s)", YELLOW);

    lcd_show_string(28U, 158U, 272U, 12U, 12U, "SHOT : Calibrate & save to SD", WHITE);
    if (g_darkcal_valid != 0U)
    {
        lcd_show_string(28U, 176U, 272U, 12U, 12U, "FILM : Reset to default (delete file)", YELLOW);
    }
    lcd_show_string(28U, 194U, 272U, 12U, 12U, "ASA  : Back to menu", DARKCAL_COL_DIM);

    lcd_draw_hline(0U, 218U, 320U, DARKCAL_COL_DIVIDER);
    lcd_fill(0U, 219U, 319U, 239U, BLACK);
    c3m1_darkcal_get_path(line, (uint8_t)sizeof(line));
    lcd_show_string(10U, 224U, 300U, 12U, 12U, line, DARKCAL_COL_DIM);
}

static void dark_cal_draw_progress(uint8_t step_idx, uint16_t iso)
{
    char msg[40];
    lcd_fill(14U, 104U, 305U, 208U, BLACK);
    lcd_draw_rectangle(14U, 104U, 305U, 208U, CYAN);
    g_back_color = BLACK;
    snprintf(msg, sizeof(msg), "MEASURING ISO %u (%u/4)...",
             (unsigned int)iso, (unsigned int)(step_idx + 1U));
    lcd_show_string(52U, 124U, 224U, 16U, 16U, msg, YELLOW);
    lcd_show_string(68U, 148U, 200U, 12U, 12U, "Keep lens tightly covered", WHITE);

    /* Progress bar: x=40..280 (width=240), y=172..188 */
    lcd_draw_rectangle(40U, 172U, 280U, 188U, WHITE);
    uint16_t fill_w = (uint16_t)(((uint32_t)(step_idx + 1U) * 236UL) / 4UL);
    if (fill_w > 0U)
    {
        lcd_fill(42U, 174U, (uint16_t)(41U + fill_w), 186U, GREEN);
    }
}

/* Measure 4-channel GRBG 12-bit black level across 2 dark frames at one gain anchor.
 * Increments *shots_fired for each dark frame latched into FIFO.
 * out_err: 0=OK, 1=sensor timeout, 2=light leak / lens uncapped. */
static uint8_t __attribute__((optimize("O2"))) dark_cal_measure_anchor(
    uint8_t gain_reg, uint8_t settle_frames, uint16_t out_bl4[4], uint16_t *shots_fired, uint8_t *out_err)
{
    *out_err = 0U;
    ov7725_apply_exact_lines(153UL, gain_reg, NULL); /* 1/50s @7,653 lines/s, DM_LN=0 (15 fps) */

    /* Wait settle VSYNCs for OV7725 hardware ABLC (COM13=0xE6) to converge on TGT/GAIN */
    for (uint8_t s = 0U; s < settle_frames; s++)
    {
        vsync_reset_idle();
        if (!wait_vsync_state(1U, 500UL))
        {
            *out_err = 1U;
            return 0U;
        }
    }

    uint32_t sum[4]  = { 0UL, 0UL, 0UL, 0UL };
    uint32_t top_sum = 0UL;
    uint32_t bot_sum = 0UL;
    uint32_t hi_cnt  = 0UL;
    uint8_t *const even_row = s_sd_io_buf;          /* 644 B, 4B aligned */
    uint8_t *const odd_row  = s_sd_io_buf + 648U;   /* 644 B, 4B aligned (total 1292 <= 4096 B) */

    for (uint8_t f = 0U; f < 2U; f++)
    {
        vsync_reset_idle();
        if (!wait_vsync_state(2U, 600UL))
        {
            __disable_irq();
            OV7725_WEN(0);
            g_vsync_state = 2;
            __enable_irq();
            *out_err = 1U;
            return 0U;
        }

        __disable_irq();
        OV7725_WEN(0);
        g_vsync_state = 2;
        __enable_irq();

        if (shots_fired != NULL)
        {
            (*shots_fired)++;
        }

        fifo_prepare_read();
        for (uint16_t pair = 0U; pair < 240U; pair++)
        {
            fifo_read_bytes(even_row, 644U);
            fifo_read_bytes(odd_row,  644U);
            for (uint16_t x = 0U; x < 640U; x += 2U)
            {
                uint16_t g0 = s_inv_gamma_12[even_row[x]];
                uint16_t r  = s_inv_gamma_12[even_row[x + 1U]];
                uint16_t b  = s_inv_gamma_12[odd_row[x]];
                uint16_t g1 = s_inv_gamma_12[odd_row[x + 1U]];
                sum[0] += g0;
                sum[1] += r;
                sum[2] += b;
                sum[3] += g1;
                if (g0 > 1200U || r > 1200U || b > 1200U || g1 > 1200U)
                {
                    hi_cnt++;
                }
                if (pair < 60U)
                {
                    top_sum += g0;
                }
                else if (pair >= 180U)
                {
                    bot_sum += g0;
                }
            }
        }
        LED1_TOGGLE();
    }

    /* 2 frames * 240 * 320 = 153,600 samples/channel; top/bot each = 2 * 60 * 320 = 38,400 */
    for (uint8_t c = 0U; c < 4U; c++)
    {
        out_bl4[c] = (uint16_t)((sum[c] + 76800UL) / 153600UL);
        if (out_bl4[c] < 16U || out_bl4[c] > 650U)
        {
            *out_err = 2U;
            return 0U;
        }
    }
    uint32_t top_mean = (top_sum + 19200UL) / 38400UL;
    uint32_t bot_mean = (bot_sum + 19200UL) / 38400UL;
    uint32_t grad     = (top_mean > bot_mean) ? (top_mean - bot_mean) : (bot_mean - top_mean);
    if (hi_cnt > 3000UL || grad > 80UL)
    {
        *out_err = 2U;
        return 0U;
    }
    return 1U;
}

static void __attribute__((noinline)) dark_cal_run_modal(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    uint8_t lang = (ctx->cfg->language < C3M1_LANG_COUNT) ? ctx->cfg->language : C3M1_LANG_EN;

    /* Wait for opening SHOT release so no stray press starts calibration immediately */
    uint32_t t0 = HAL_GetTick();
    while (key_any_top_button_pressed() && (HAL_GetTick() - t0) < 400UL)
    {
        delay_ms(10);
    }
    key_init_state();

    if (!ctx->sd_ready)
    {
        lcd_clear(BLACK);
        g_back_color = BLACK;
        ui_draw_text_center(10U, 309U, 96U,  16U, c3m1_tr(lang, STR_DLG_NO_SD_TITLE), RED, BLACK, lang);
        ui_draw_text_center(10U, 309U, 122U, 12U, c3m1_tr(lang, STR_DLG_NO_SD_SUB),   WHITE, BLACK, lang);
        delay_ms(1200);
        return;
    }
    if (ctx->is_low_bat_fn())
    {
        lcd_clear(BLACK);
        g_back_color = BLACK;
        ui_draw_text_center(10U, 309U, 96U,  16U, c3m1_tr(lang, STR_DLG_LOW_BAT_TITLE), RED, BLACK, lang);
        ui_draw_text_center(10U, 309U, 122U, 12U, c3m1_tr(lang, STR_DLG_LOW_BAT_SUB),   WHITE, BLACK, lang);
        delay_ms(1200);
        return;
    }

    dark_cal_draw_screen(lang);

    for (;;)
    {
        if (had_sd && !ctx->is_sd_present_fn())
        {
            ctx->sd_removed_in_menu = 1U;
            break;
        }
        if (c3m1_power_service_modal(last_act_tick))
        {
            ctx->woke_from_sleep = 1U;
            break;
        }

        uint8_t evts = key_poll_events();
        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            *last_act_tick = HAL_GetTick();
        }
        if (evts & (BTN_EVT_ISO | BTN_EVT_ISO_LONG))
        {
            break;
        }
        if ((evts & BTN_EVT_FILM) && g_darkcal_valid != 0U)
        {
            lcd_fill(14U, 104U, 305U, 208U, BLACK);
            g_back_color = BLACK;
            g_bat_mv = adc_battery_get_mv();
            if (ctx->is_low_bat_fn())
            {
                lcd_draw_rectangle(14U, 104U, 305U, 208U, RED);
                lcd_show_string(92U, 146U, 140U, 16U, 16U, "LOW BATTERY!", RED);
            }
            else if (!c3m1_darkcal_delete())
            {
                lcd_draw_rectangle(14U, 104U, 305U, 208U, RED);
                lcd_show_string(82U, 146U, 160U, 16U, 16U, "SD DELETE ERR!", RED);
            }
            else
            {
                darkcal_clear_to_default();
                lcd_draw_rectangle(14U, 104U, 305U, 208U, GREEN);
                lcd_show_string(74U, 146U, 180U, 16U, 16U, "RESET TO DEFAULT", GREEN);
            }
            delay_ms(900);
            dark_cal_draw_screen(lang);
            key_init_state();
            continue;
        }
        if (evts & BTN_EVT_SHOT)
        {
            static const uint8_t  k_gain_regs[C3M1_DARKCAL_ANCHORS] = { 0x00U, 0x30U, 0xF0U, 0xFFU };
            static const uint16_t k_iso_lbl[C3M1_DARKCAL_ANCHORS]   = { 100U, 400U, 1600U, 3200U };

            c3m1_darkcal_t new_dc;
            memset(&new_dc, 0, sizeof(new_dc));
            new_dc.tgt_reg = C3M1_DARKCAL_TGT_CAL;

            uint8_t  cal_err     = 0U;
            uint16_t shots_fired = 0U;
            if (g_cmos_inited == 0U)
            {
                cal_err = 1U;
            }
            else
            {
                ov7725_set_blc_target(C3M1_DARKCAL_TGT_CAL);
                LED1(0);
                for (uint8_t k = 0U; k < C3M1_DARKCAL_ANCHORS; k++)
                {
                    if (had_sd && !ctx->is_sd_present_fn())
                    {
                        ctx->sd_removed_in_menu = 1U;
                        cal_err = 3U;
                        break;
                    }
                    *last_act_tick = HAL_GetTick();
                    dark_cal_draw_progress(k, k_iso_lbl[k]);
                    if (!dark_cal_measure_anchor(k_gain_regs[k], 8U, new_dc.bl[k], &shots_fired, &cal_err))
                    {
                        break;
                    }
                }
                LED1(1);
                __disable_irq();
                OV7725_WEN(0);
                g_vsync_state = 2;
                __enable_irq();
            }

            g_bat_mv = adc_battery_get_mv();
            if (shots_fired > 0U && !ctx->is_low_bat_fn())
            {
                uint16_t new_cnt = shutter_count_add(ShutterCount, shots_fired);
                ShutterCount = new_cnt;
                shutter_count_save(new_cnt);
            }

            if (ctx->sd_removed_in_menu)
            {
                darkcal_clear_to_default();
                break;
            }

            lcd_fill(14U, 104U, 305U, 208U, BLACK);
            g_back_color = BLACK;
            if (cal_err != 0U)
            {
                darkcal_sync_sensor_tgt();
                lcd_draw_rectangle(14U, 104U, 305U, 208U, RED);
                if (cal_err == 2U)
                {
                    lcd_show_string(52U, 134U, 224U, 16U, 16U, "TOO BRIGHT / LEAK!", RED);
                    lcd_show_string(46U, 160U, 232U, 12U, 12U, "Cover lens completely and retry", YELLOW);
                }
                else
                {
                    lcd_show_string(74U, 146U, 180U, 16U, 16U, "SENSOR TIMEOUT!", RED);
                }
                delay_ms(1600);
            }
            else if (ctx->is_low_bat_fn())
            {
                darkcal_sync_sensor_tgt();
                lcd_draw_rectangle(14U, 104U, 305U, 208U, RED);
                lcd_show_string(92U, 146U, 140U, 16U, 16U, "LOW BATTERY!", RED);
                delay_ms(1500);
            }
            else if (!c3m1_darkcal_save(&new_dc))
            {
                darkcal_sync_sensor_tgt();
                lcd_draw_rectangle(14U, 104U, 305U, 208U, RED);
                lcd_show_string(82U, 146U, 160U, 16U, 16U, "SD SAVE ERROR!", RED);
                delay_ms(1500);
            }
            else
            {
                c3m1_darkcal_t ver_dc;
                if (!c3m1_darkcal_load(&ver_dc, 0U))
                {
                    darkcal_sync_sensor_tgt();
                    lcd_draw_rectangle(14U, 104U, 305U, 208U, RED);
                    lcd_show_string(74U, 146U, 180U, 16U, 16U, "SD VERIFY ERR!", RED);
                    delay_ms(1500);
                }
                else
                {
                    g_darkcal       = ver_dc;
                    g_darkcal_valid = 1U;
                    darkcal_sync_sensor_tgt();
                    lcd_draw_rectangle(14U, 104U, 305U, 208U, GREEN);
                    lcd_show_string(74U, 134U, 180U, 16U, 16U, "CALIBRATION OK!", GREEN);
                    lcd_show_string(58U, 160U, 212U, 12U, 12U, "Saved per-body darkcal to SD", WHITE);
                    delay_ms(1400);
                }
            }

            *last_act_tick = HAL_GetTick();
            dark_cal_draw_screen(lang);
            key_init_state();
        }
        delay_ms(15);
    }

    LED1(1);
    __disable_irq();
    OV7725_WEN(0);
    g_vsync_state = 2;
    __enable_irq();

    if (!ctx->woke_from_sleep)
    {
        uint32_t tr = HAL_GetTick();
        while (key_any_top_button_pressed() && (HAL_GetTick() - tr) < 500UL)
        {
            delay_ms(10);
        }
        key_init_state();
    }
}

/* ======================== Hidden Offline CMOS TRNG 256-bit PSK QR Modal ======================== */
#define TRNG_COL_HEADER_BG   0x0128U /* Menu deep navy (header bar & sampling/error card bg) */
#define TRNG_COL_QR_BG       0x238EU /* Dim muted menu-cyan (#207173, ~13.5% LCD emission: prevents phone AE bloom) */
#define TRNG_COL_SEL_BG      0x194AU /* Menu steel-blue highlight */
#define TRNG_COL_DIVIDER     0x4208U /* Menu subtle dark gray divider */
#define TRNG_COL_DIM         0x9CD3U /* Menu muted light gray */
#define TRNG_SAMPLE_ROWS     48U     /* 48 rows (stride 9 -> y=4..427, all 4 Bayer channels) */
#define TRNG_ROW_BYTES       640U    /* 640 active pixels per row (skip 2B left + 2B right pad) */
#define TRNG_FRAME_BYTES     (TRNG_SAMPLE_ROWS * TRNG_ROW_BYTES) /* 30,720 B */
#define TRNG_SCRATCH_MIN     (TRNG_FRAME_BYTES + 2UL * TRNG_ROW_BYTES) /* 32,000 B <= 32,200 B */

/* Entropy health thresholds per frame pair (out of 30,720 sampled pixels across 48 rows) */
#define TRNG_MIN_ACTIVE_PX   6144UL  /* >= 20% unsaturated/non-zero pixels (rejects clipped frames) */
#define TRNG_MIN_DIR_DIFF    2048UL  /* >= 6.7% positive AND >= 6.7% negative diffs (blocks 50/60Hz flicker/drift) */
#define TRNG_ROW_MIN_DIR     16U     /* >= 16 pos AND >= 16 neg diffs per row to count as spatially active */
#define TRNG_MIN_ACTIVE_ROWS 24U     /* >= 50% of sampled rows must independently carry bidirectional noise */
#define TRNG_MIN_GOOD_PAIRS  2U      /* Minimum healthy frame pairs required */
#define TRNG_MAX_ATTEMPTS    4U      /* Max pair attempts per exposure tier (allows 1 retry + 1 top-up pair) */
#define TRNG_TARGET_DIR_SUM  6144UL  /* Cumulative pos & neg diff budget before finalizing (auto top-up if lower) */

#define TRNG_CAP_OK          0U
#define TRNG_CAP_ERR_SENSOR  1U
#define TRNG_CAP_ERR_ENTROPY 2U

static uint32_t s_trng_seq = 0UL; /* Monotonic in-RAM counter mixed with CMOS entropy */

static void trng_mix_aux(c3m1_sha256_ctx_t *sha)
{
    uint32_t aux[3];
    aux[0] = HAL_GetTick();
    aux[1] = SysTick->VAL;
    aux[2] = (uint32_t)adc_battery_get_mv();
    c3m1_sha256_update(sha, (const uint8_t *)aux, sizeof(aux));
}

static uint8_t trng_capture_cmos_key(uint8_t *scratch, uint32_t scratch_sz,
                                     uint8_t out_key[32], uint16_t *out_diff_pm, uint8_t *out_tier)
{
    /* 4 smooth exposure tiers covering dark cap through direct sunlight (@7,653 lines/s) */
    static const struct { uint32_t lines; uint8_t gain; } s_tiers[4] = {
        { 153UL, 0xFFU }, /* T0: 1/50s @ 31x analog gain (dark cap / dim indoor read noise) */
        {  15UL, 0x70U }, /* T1: 1/510s @ 8x gain (bright indoor / overcast) */
        {   2UL, 0x30U }, /* T2: 1/3827s @ 4x gain (daylight / bright window) */
        {   1UL, 0x00U }, /* T3: 1/7653s @ 1x gain (direct sun / bright lamp) */
    };
    static const char s_domain[] = "C3M1-CMOS-TRNG-V1";

    if (scratch == NULL || scratch_sz < TRNG_SCRATCH_MIN)
    {
        return TRNG_CAP_ERR_SENSOR;
    }

    uint8_t *const frame_a = scratch;
    uint8_t *const row_b   = scratch + TRNG_FRAME_BYTES;
    uint8_t *const row_d   = scratch + TRNG_FRAME_BYTES + TRNG_ROW_BYTES;
    c3m1_sha256_ctx_t sha;
    uint8_t status = TRNG_CAP_ERR_ENTROPY;

    for (uint8_t t = 0U; t < 4U; t++)
    {
        ov7725_apply_exact_lines(s_tiers[t].lines, s_tiers[t].gain, NULL);

        /* Discard settle frames so new AEC/GAIN registers latch cleanly on VSYNC */
        vsync_reset_idle();
        if (!wait_vsync_state(2U, 400UL))
        {
            status = TRNG_CAP_ERR_SENSOR;
            break;
        }

        c3m1_sha256_init(&sha);
        c3m1_sha256_update(&sha, (const uint8_t *)s_domain, sizeof(s_domain) - 1U);
        uint32_t seq = ++s_trng_seq;
        c3m1_sha256_update(&sha, (const uint8_t *)&seq, sizeof(seq));
        c3m1_sha256_update(&sha, &t, 1U);

        uint8_t  vsync_err  = 0U;
        uint8_t  good_pairs = 0U;
        uint8_t  bad_streak = 0U;
        uint32_t total_diff = 0UL;
        uint32_t total_pos  = 0UL;
        uint32_t total_neg  = 0UL;

        for (uint8_t attempt = 0U; attempt < TRNG_MAX_ATTEMPTS; attempt++)
        {
            /* Frame A */
            vsync_reset_idle();
            if (!wait_vsync_state(2U, 300UL))
            {
                vsync_err = 1U;
                break;
            }
            trng_mix_aux(&sha);

            fifo_prepare_read();
            fifo_skip_bytes(4UL * 644UL + 2UL);
            for (uint8_t r = 0U; r < TRNG_SAMPLE_ROWS; r++)
            {
                fifo_read_bytes(&frame_a[(uint32_t)r * TRNG_ROW_BYTES], TRNG_ROW_BYTES);
                if (r + 1U < TRNG_SAMPLE_ROWS)
                {
                    fifo_skip_bytes(8UL * 644UL + 4UL);
                }
            }

            /* Frame B (consecutive frame -> exact pixel-by-pixel temporal difference) */
            vsync_reset_idle();
            if (!wait_vsync_state(2U, 300UL))
            {
                vsync_err = 1U;
                break;
            }
            trng_mix_aux(&sha);

            uint32_t pair_active = 0UL;
            uint32_t pair_pos    = 0UL;
            uint32_t pair_neg    = 0UL;
            uint8_t  active_rows = 0U;

            fifo_prepare_read();
            fifo_skip_bytes(4UL * 644UL + 2UL);
            for (uint8_t r = 0U; r < TRNG_SAMPLE_ROWS; r++)
            {
                fifo_read_bytes(row_b, TRNG_ROW_BYTES);
                if (r + 1U < TRNG_SAMPLE_ROWS)
                {
                    fifo_skip_bytes(8UL * 644UL + 4UL);
                }

                uint16_t row_pos = 0U;
                uint16_t row_neg = 0U;
                const uint8_t *fa = &frame_a[(uint32_t)r * TRNG_ROW_BYTES];
                for (uint16_t x = 0U; x < TRNG_ROW_BYTES; x++)
                {
                    uint8_t a = fa[x];
                    uint8_t b = row_b[x];
                    uint8_t d = (uint8_t)(b - a);
                    row_d[x] = d;
                    if (!((a == 0U && b == 0U) || (a == 255U && b == 255U)))
                    {
                        pair_active++;
                    }
                    if (b > a)
                    {
                        row_pos++;
                    }
                    else if (b < a)
                    {
                        row_neg++;
                    }
                }
                pair_pos += row_pos;
                pair_neg += row_neg;
                if (row_pos >= TRNG_ROW_MIN_DIR && row_neg >= TRNG_ROW_MIN_DIR)
                {
                    active_rows++;
                }
                c3m1_sha256_update(&sha, fa,    TRNG_ROW_BYTES);
                c3m1_sha256_update(&sha, row_b, TRNG_ROW_BYTES);
                c3m1_sha256_update(&sha, row_d, TRNG_ROW_BYTES);
            }

            /*
             * Bidirectional + spatial health check:
             *   - Rejects clipped/stuck frames (<20% active pixels)
             *   - Rejects unidirectional flicker/ABLC drift (requires both pos and neg diffs >= 2048)
             *   - Rejects localized row/bus artifacts (requires >= 24/48 rows with bidirectional diffs)
             */
            if (pair_active >= TRNG_MIN_ACTIVE_PX &&
                pair_pos >= TRNG_MIN_DIR_DIFF &&
                pair_neg >= TRNG_MIN_DIR_DIFF &&
                active_rows >= TRNG_MIN_ACTIVE_ROWS)
            {
                good_pairs++;
                bad_streak  = 0U;
                total_pos  += pair_pos;
                total_neg  += pair_neg;
                total_diff += (pair_pos + pair_neg);

                if (good_pairs >= TRNG_MIN_GOOD_PAIRS &&
                    total_pos >= TRNG_TARGET_DIR_SUM &&
                    total_neg >= TRNG_TARGET_DIR_SUM)
                {
                    break;
                }
            }
            else
            {
                bad_streak++;
                /* Fast-fail immediately if the very first pair fails, or on 2 consecutive bad pairs */
                if (good_pairs == 0U || bad_streak >= 2U)
                {
                    break;
                }
            }
        }

        if (vsync_err != 0U)
        {
            c3m1_secure_zero(&sha, sizeof(sha));
            status = TRNG_CAP_ERR_SENSOR;
            break;
        }

        if (good_pairs >= TRNG_MIN_GOOD_PAIRS &&
            total_pos >= TRNG_TARGET_DIR_SUM &&
            total_neg >= TRNG_TARGET_DIR_SUM)
        {
            c3m1_sha256_final(&sha, out_key);
            if (out_diff_pm != NULL)
            {
                *out_diff_pm = (uint16_t)((total_diff * 1000UL) / ((uint32_t)good_pairs * TRNG_FRAME_BYTES));
            }
            if (out_tier != NULL)
            {
                *out_tier = t;
            }
            status = TRNG_CAP_OK;
            break;
        }
        c3m1_secure_zero(&sha, sizeof(sha));
    }

    c3m1_secure_zero(scratch, TRNG_SCRATCH_MIN);
    __disable_irq();
    OV7725_WEN(0);
    g_vsync_state = 2;
    __enable_irq();
    return status;
}

static void trng_qr_set_status(const char *msg, uint16_t col)
{
    lcd_fill(180U, 219U, 319U, 239U, BLACK);
    g_back_color = BLACK;
    uint16_t w = (uint16_t)(strlen(msg) * 6U);
    uint16_t x = (310U > w) ? (uint16_t)(310U - w) : 184U;
    lcd_show_string(x, 223U, w, 12U, 12U, msg, col);
}

static void trng_qr_draw_static(void)
{
    /* Header matching menu.c palette (zero pure white) */
    lcd_fill(0U, 0U, 319U, 23U, TRNG_COL_HEADER_BG);
    lcd_fill(0U, 24U, 319U, 24U, CYAN);
    g_back_color = TRNG_COL_HEADER_BG;
    lcd_show_string(10U, 4U, 120U, 16U, 16U, "CMOS TRNG 256B", YELLOW);
    lcd_show_string(210U, 6U, 108U, 12U, 12U, "SHOT:NEW ASA:EXIT", CYAN);

    /* Body background + subtle menu steel-blue QR card frame (no bright cyan bloom ring) */
    lcd_fill(0U, 25U, 319U, 217U, BLACK);
    lcd_draw_rectangle(10U, 37U, 177U, 204U, TRNG_COL_SEL_BG);
    lcd_fill(11U, 38U, 176U, 203U, TRNG_COL_HEADER_BG);

    /* Right panel header pill (selected menu-row style) & static metadata labels */
    lcd_fill(186U, 37U, 312U, 55U, TRNG_COL_SEL_BG);
    lcd_draw_rectangle(186U, 37U, 312U, 55U, CYAN);
    g_back_color = TRNG_COL_SEL_BG;
    lcd_show_string(213U, 40U, 78U, 12U, 12U, "BASE64 (44C)", YELLOW);

    lcd_fill(186U, 140U, 312U, 140U, TRNG_COL_DIVIDER);
    g_back_color = BLACK;
    lcd_show_string(190U, 148U, 122U, 12U, 12U, "SRC : OV7725 RAW", TRNG_COL_DIM);
    lcd_show_string(190U, 180U, 122U, 12U, 12U, "MEM : RAM ONLY", YELLOW);
    lcd_show_string(190U, 196U, 122U, 12U, 12U, "WIPE: ON EXIT", CYAN);

    /* Footer matching menu.c palette */
    lcd_fill(0U, 218U, 319U, 218U, TRNG_COL_DIVIDER);
    lcd_fill(0U, 219U, 319U, 239U, BLACK);
    g_back_color = BLACK;
    lcd_show_string(10U, 223U, 160U, 12U, 12U, "SHA-256 / QR V4-M", TRNG_COL_DIM);
}

static void trng_qr_draw_sampling(void)
{
    /* Clear any previous QR/Base64 immediately so stale keys cannot be scanned while re-sampling */
    lcd_fill(11U, 38U, 176U, 203U, TRNG_COL_HEADER_BG);
    g_back_color = TRNG_COL_HEADER_BG;
    lcd_show_string(50U, 112U, 96U, 16U, 16U, "SAMPLING...", YELLOW);
    lcd_fill(186U, 60U, 312U, 136U, BLACK);
    lcd_fill(186U, 164U, 312U, 176U, BLACK);
    g_back_color = BLACK;
    lcd_show_string(190U, 164U, 122U, 12U, 12U, "DIFF: ...", TRNG_COL_DIM);
    trng_qr_set_status("SAMPLING...", YELLOW);
}

static void trng_qr_draw_result(const c3m1_qr_v4_t *qr, const char b64[45],
                                uint16_t diff_pm, uint8_t tier, uint8_t cap_status)
{
    if (cap_status != TRNG_CAP_OK || qr == NULL)
    {
        const char *err_msg = (cap_status == TRNG_CAP_ERR_ENTROPY) ? "LOW ENTROPY" : "SENSOR ERR";
        uint16_t    err_col = (cap_status == TRNG_CAP_ERR_ENTROPY) ? ORANGE : RED;
        uint16_t    err_x   = (cap_status == TRNG_CAP_ERR_ENTROPY) ? 50U : 54U;
        lcd_fill(11U, 38U, 176U, 203U, TRNG_COL_HEADER_BG);
        g_back_color = TRNG_COL_HEADER_BG;
        lcd_show_string(err_x, 112U, 96U, 16U, 16U, err_msg, err_col);
        g_back_color = BLACK;
        lcd_fill(186U, 60U, 312U, 136U, BLACK);
        lcd_fill(186U, 164U, 312U, 176U, BLACK);
        lcd_show_string(190U, 164U, 122U, 12U, 12U, "DIFF: ---", err_col);
        trng_qr_set_status(err_msg, err_col);
        return;
    }

    /* ISO/IEC 18004 positive polarity tuned for 100%-backlight LCD: BLACK modules on dim menu-cyan (0x238E) quiet zone */
    lcd_fill(11U, 38U, 176U, 203U, TRNG_COL_QR_BG);
    lcd_set_window(28U, 55U, 132U, 132U);
    lcd_write_ram_prepare();
    for (uint8_t mr = 0U; mr < C3M1_QR_V4_SIZE; mr++)
    {
        for (uint8_t sy = 0U; sy < 4U; sy++)
        {
            for (uint8_t mc = 0U; mc < C3M1_QR_V4_SIZE; mc++)
            {
                uint16_t col = qr->modules[mr][mc] ? BLACK : TRNG_COL_QR_BG;
                lcd_wr_pixel(col);
                lcd_wr_pixel(col);
                lcd_wr_pixel(col);
                lcd_wr_pixel(col);
            }
        }
    }

    /* 44-char RFC 4648 Base64 split into 4 x 11-char crisp monospace rows in menu CYAN */
    lcd_fill(186U, 60U, 312U, 136U, BLACK);
    g_back_color = BLACK;
    char seg[12];
    for (uint8_t row = 0U; row < 4U; row++)
    {
        memcpy(seg, &b64[row * 11U], 11U);
        seg[11] = '\0';
        lcd_show_string(205U, (uint16_t)(62U + (uint16_t)row * 18U), 96U, 16U, 16U, seg, CYAN);
    }
    c3m1_secure_zero(seg, sizeof(seg));

    char meta[24];
    snprintf(meta, sizeof(meta), "DIFF: %u.%u%% (T%u)",
             (unsigned int)(diff_pm / 10U),
             (unsigned int)(diff_pm % 10U),
             (unsigned int)tier);
    lcd_fill(186U, 164U, 312U, 176U, BLACK);
    lcd_show_string(190U, 164U, 122U, 12U, 12U, meta, TRNG_COL_DIM);
    trng_qr_set_status("READY", GREEN);
}

static void __attribute__((noinline)) trng_qr_run_modal(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    uint32_t scratch_sz = 0UL;
    uint8_t *scratch    = c3m1_jpeg_get_scratch_buf(&scratch_sz);
    uint8_t  key[C3M1_TRNG_KEY_BYTES];
    char     b64[C3M1_TRNG_B64_LEN + 1U];
    uint16_t diff_pm    = 0U;
    uint8_t  tier       = 0U;

    memset(key, 0, sizeof(key));
    memset(b64, 0, sizeof(b64));

    trng_qr_draw_static();

    uint8_t need_gen   = 1U;
    uint8_t first_pass = 1U;

    while (1)
    {
        if (need_gen != 0U)
        {
            need_gen = 0U;
            trng_qr_draw_sampling();
            uint8_t cap_st = trng_capture_cmos_key(scratch, scratch_sz, key, &diff_pm, &tier);
            if (cap_st == TRNG_CAP_OK && scratch != NULL && scratch_sz >= sizeof(c3m1_qr_v4_t))
            {
                c3m1_base64_encode_32(key, b64);
                c3m1_secure_zero(key, sizeof(key));
                c3m1_qr_v4_t *qr = (c3m1_qr_v4_t *)(void *)scratch;
                uint8_t qr_ok = c3m1_qr_encode_v4m((const uint8_t *)b64, C3M1_TRNG_B64_LEN, qr);
                trng_qr_draw_result(qr_ok ? qr : NULL, b64, diff_pm, tier,
                                    qr_ok ? TRNG_CAP_OK : TRNG_CAP_ERR_SENSOR);
                c3m1_secure_zero(qr, sizeof(*qr));
                c3m1_secure_zero(b64, sizeof(b64));
            }
            else
            {
                c3m1_secure_zero(key, sizeof(key));
                trng_qr_draw_result(NULL, b64, 0U, 0U,
                                    (cap_st == TRNG_CAP_OK) ? TRNG_CAP_ERR_SENSOR : cap_st);
            }
            *last_act_tick = HAL_GetTick();

            if (first_pass != 0U)
            {
                first_pass = 0U;
                /* Wait for opening long film-lever release so no stray event leaks in */
                uint32_t t0 = HAL_GetTick();
                while (key_any_top_button_pressed() && (HAL_GetTick() - t0) < 600UL)
                {
                    delay_ms(10);
                }
                key_init_state();
            }
        }

        if (had_sd && !ctx->is_sd_present_fn())
        {
            ctx->sd_removed_in_menu = 1U;
            break;
        }
        if (c3m1_power_service_modal(last_act_tick))
        {
            ctx->woke_from_sleep = 1U;
            break;
        }

        uint8_t evts = key_poll_events();
        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            *last_act_tick = HAL_GetTick();
        }
        if (evts & BTN_EVT_SHOT)
        {
            need_gen = 1U;
            continue;
        }
        if (evts & (BTN_EVT_ISO | BTN_EVT_ISO_LONG))
        {
            break;
        }
        delay_ms(10);
    }

    /* Unconditionally wipe all secret/scratch RAM and restore sensor & FIFO state */
    c3m1_secure_zero(key, sizeof(key));
    c3m1_secure_zero(b64, sizeof(b64));
    if (scratch != NULL && scratch_sz > 0UL)
    {
        c3m1_secure_zero(scratch, scratch_sz);
    }
    raw_apply_preview_exposure(1U);
    __disable_irq();
    OV7725_WEN(0);
    g_vsync_state = 2;
    __enable_irq();

    if (!ctx->woke_from_sleep)
    {
        uint32_t tr = HAL_GetTick();
        while (key_any_top_button_pressed() && (HAL_GetTick() - tr) < 500UL)
        {
            delay_ms(10);
        }
        key_init_state();
    }
}

#if defined(C3M1_APP_BUILD)
static void fw_upd_draw_msg_box_hdr(const char *hdr, const char *title, const char *line1, const char *line2, uint16_t col)
{
    lcd_fill(0U, 0U, 319U, 23U, 0x0128U);
    g_back_color = 0x0128U;
    lcd_show_string(10U, 4U, 240U, 16U, 16U, (hdr != NULL) ? hdr : "FIRMWARE UPDATE", WHITE);
    lcd_fill(0U, 24U, 319U, 239U, BLACK);
    lcd_draw_rectangle(18U, 64U, 301U, 168U, col);
    lcd_draw_rectangle(19U, 65U, 300U, 167U, col);
    g_back_color = BLACK;
    if (title != NULL)
    {
        uint16_t w = (uint16_t)(strlen(title) * 8U);
        lcd_show_string((uint16_t)((320U > w) ? ((320U - w) / 2U) : 24U), 82U, w, 16U, 16U, title, col);
    }
    if (line1 != NULL)
    {
        uint16_t w = (uint16_t)(strlen(line1) * 6U);
        lcd_show_string((uint16_t)((320U > w) ? ((320U - w) / 2U) : 24U), 112U, w, 12U, 12U, line1, WHITE);
    }
    if (line2 != NULL)
    {
        uint16_t w = (uint16_t)(strlen(line2) * 6U);
        lcd_show_string((uint16_t)((320U > w) ? ((320U - w) / 2U) : 24U), 134U, w, 12U, 12U, line2, GRAY);
    }
}

static void fw_upd_draw_msg_box(const char *title, const char *line1, const char *line2, uint16_t col)
{
    fw_upd_draw_msg_box_hdr("FIRMWARE UPDATE", title, line1, line2, col);
}

/* ======================== Optical Firmware / LUT Receiver (C3OPT v1) ======================== */

#define OPT_RX_ST_DATA_OFF      0UL
#define OPT_RX_ST_PAR_OFF       8192UL  /* 4 * 512 B Cauchy parity cache */
#define OPT_RX_THUMB_OFF        10240UL /* 19,200 B time-shared: Pass-1 thumb / Pass-2 buckets+RGB */
#define OPT_RX_ROW0_OFF         29440UL /* 644 B even Bayer row */
#define OPT_RX_ROW1_OFF         30084UL /* 644 B odd Bayer row */
#define OPT_RX_RAW_OFF          30728UL /* 612 B unpacked frame bytes */
#define OPT_RX_MONO_LUT_OFF     31340UL /* 512 B 256x uint16_t BE RGB565 mono LUT (total 31,852 <= 32,200 B) */
#define OPT_RX_SCRATCH_MIN      31852UL
#define OPT_RX_FW_TMP_PATH      "0:CAYE_FW/c3m1_app.tmp"
#define OPT_RX_FW_OUT_PATH      "0:CAYE_FW/c3m1_app.dec"
#define OPT_RX_LUT_TMP_PATH     "0:LUTS/opt_rx.tmp"
#define OPT_RX_LUT_OUT_PATH     "0:LUTS/opt_rx.dec"

#define OPT_STRIPE_PENDING      0U
#define OPT_STRIPE_DATA_OK      1U      /* Completed purely from data blocks */
#define OPT_STRIPE_CAUCHY_OK    2U      /* Rescued via outer temporal Cauchy RS FEC */

typedef struct
{
    uint8_t  active;
    uint8_t  flags;
    uint8_t  session_id;
    uint32_t file_size;
    uint16_t total_blocks;
    uint16_t num_stripes;
    uint16_t done_blocks;
    uint16_t done_stripes;
    uint16_t cur_stripe;
    uint16_t max_stripe_seen;
    uint8_t  cur_k;
    uint16_t cur_data_mask;
    uint8_t  cur_par_cnt;
    uint8_t  cur_par_mask;
    uint8_t  cur_par_pidx[4];
    uint8_t  cur_cauchy_used;
    uint32_t total_rs_fixed;
    uint16_t rs_repaired_frames;
    uint16_t cauchy_stripes;
    uint16_t cauchy_blocks;
    uint32_t new_frames;
    uint32_t dup_frames;
    uint16_t fail_rs;
    uint16_t fail_cal;
    uint16_t last_rx_stripe;
    uint8_t  last_rx_sym;
    uint8_t  last_rx_k;
    uint8_t  last_was_dup;
    uint8_t  last_cauchy_n;
    uint8_t  stripe_done[C3OPT_MAX_STRIPES];
    uint16_t block_have[C3OPT_MAX_STRIPES];
    uint8_t  file_open;
} opt_rx_state_t;

static uint8_t opt_popcount16(uint16_t v)
{
    uint8_t c = 0U;
    while (v != 0U)
    {
        v &= (uint16_t)(v - 1U);
        c++;
    }
    return c;
}

static inline void opt_darken_span_50(uint8_t *line_be, uint16_t x0, uint16_t x1)
{
    if (x1 >= 320U) x1 = 319U;
    uint16_t x = x0;
    if ((x & 1U) != 0U && x <= x1)
    {
        uint16_t px = (uint16_t)(((uint16_t)line_be[x * 2U] << 8) | line_be[x * 2U + 1U]);
        px = (uint16_t)((px >> 1) & 0x7BEFU);
        line_be[x * 2U]      = (uint8_t)(px >> 8);
        line_be[x * 2U + 1U] = (uint8_t)(px & 0xFFU);
        x++;
    }
    if ((((uintptr_t)&line_be[x * 2U]) & 3U) == 0U)
    {
        uint32_t *p32 = (uint32_t *)(void *)&line_be[x * 2U];
        while (x + 1U <= x1)
        {
            uint32_t v = __REV16(*p32);
            v = (v >> 1) & 0x7BEF7BEFUL;
            *p32++ = __REV16(v);
            x += 2U;
        }
    }
    while (x <= x1)
    {
        uint16_t px = (uint16_t)(((uint16_t)line_be[x * 2U] << 8) | line_be[x * 2U + 1U]);
        px = (uint16_t)((px >> 1) & 0x7BEFU);
        line_be[x * 2U]      = (uint8_t)(px >> 8);
        line_be[x * 2U + 1U] = (uint8_t)(px & 0xFFU);
        x++;
    }
}

static inline void opt_blend_span_50(uint8_t *line_be, uint16_t x0, uint16_t x1, uint16_t col)
{
    uint16_t hc = (uint16_t)((col >> 1) & 0x7BEFU);
    uint32_t hc32 = (uint32_t)hc | ((uint32_t)hc << 16);
    if (x1 >= 320U) x1 = 319U;
    uint16_t x = x0;
    if ((x & 1U) != 0U && x <= x1)
    {
        uint16_t px = (uint16_t)(((uint16_t)line_be[x * 2U] << 8) | line_be[x * 2U + 1U]);
        px = (uint16_t)(((px >> 1) & 0x7BEFU) + hc);
        line_be[x * 2U]      = (uint8_t)(px >> 8);
        line_be[x * 2U + 1U] = (uint8_t)(px & 0xFFU);
        x++;
    }
    if ((((uintptr_t)&line_be[x * 2U]) & 3U) == 0U)
    {
        uint32_t *p32 = (uint32_t *)(void *)&line_be[x * 2U];
        while (x + 1U <= x1)
        {
            uint32_t v = __REV16(*p32);
            v = ((v >> 1) & 0x7BEF7BEFUL) + hc32;
            *p32++ = __REV16(v);
            x += 2U;
        }
    }
    while (x <= x1)
    {
        uint16_t px = (uint16_t)(((uint16_t)line_be[x * 2U] << 8) | line_be[x * 2U + 1U]);
        px = (uint16_t)(((px >> 1) & 0x7BEFU) + hc);
        line_be[x * 2U]      = (uint8_t)(px >> 8);
        line_be[x * 2U + 1U] = (uint8_t)(px & 0xFFU);
        x++;
    }
}

static inline void opt_put_px(uint8_t *line_be, uint16_t x, uint16_t col)
{
    if (x < 320U)
    {
        line_be[x * 2U]      = (uint8_t)(col >> 8);
        line_be[x * 2U + 1U] = (uint8_t)(col & 0xFFU);
    }
}

static void opt_overlay_text_row(uint8_t *line_be, uint16_t x0, uint8_t gr, const char *txt, uint16_t col)
{
    if (gr >= 12U || txt == NULL) return;
    uint8_t hi = (uint8_t)(col >> 8);
    uint8_t lo = (uint8_t)(col & 0xFFU);
    uint16_t x = x0;
    while (*txt != '\0' && (x + 6U) <= 320U)
    {
        const uint8_t *g = lcd_get_font12(*txt++);
        uint8_t mask = (gr < 8U) ? (uint8_t)(0x80U >> gr) : (uint8_t)(0x80U >> (gr - 8U));
        uint8_t off  = (gr < 8U) ? 0U : 1U;
        for (uint8_t cx = 0U; cx < 6U; cx++)
        {
            if (g[cx * 2U + off] & mask)
            {
                uint16_t px = (uint16_t)(x + cx);
                line_be[px * 2U]      = hi;
                line_be[px * 2U + 1U] = lo;
            }
        }
        x += 6U;
    }
}

static void opt_rx_flush_partial_stripe(opt_rx_state_t *st, const uint8_t *st_data)
{
    if (!st->file_open || st->cur_stripe >= st->num_stripes || st->stripe_done[st->cur_stripe] != OPT_STRIPE_PENDING)
    {
        return;
    }
    uint16_t new_mask = (uint16_t)(st->cur_data_mask & (uint16_t)~st->block_have[st->cur_stripe]);
    if (new_mask == 0U)
    {
        return;
    }
    for (uint8_t d = 0U; d < st->cur_k; d++)
    {
        if (new_mask & (uint16_t)(1U << d))
        {
            uint32_t ofs = ((uint32_t)st->cur_stripe * C3OPT_STRIPE_MAX_K + d) * C3OPT_BLOCK_BYTES;
            uint32_t wr_len = C3OPT_BLOCK_BYTES;
            if (ofs < st->file_size)
            {
                if (ofs + wr_len > st->file_size) wr_len = st->file_size - ofs;
                UINT bw = 0U;
                if (f_lseek(&file, ofs) == FR_OK &&
                    f_write(&file, &st_data[(uint32_t)d * C3OPT_BLOCK_BYTES], wr_len, &bw) == FR_OK &&
                    bw == wr_len)
                {
                    st->block_have[st->cur_stripe] |= (uint16_t)(1U << d);
                }
            }
        }
    }
}

static uint8_t opt_rx_load_stripe(opt_rx_state_t *st, uint16_t stripe_idx, uint8_t k_cur, uint8_t *st_data)
{
    st->cur_stripe      = stripe_idx;
    st->cur_k           = k_cur;
    st->cur_data_mask   = st->block_have[stripe_idx];
    st->cur_par_cnt     = 0U;
    st->cur_par_mask    = 0U;
    st->cur_cauchy_used = 0U;

    if (st->cur_data_mask == 0U || !st->file_open)
    {
        return 1U;
    }
    for (uint8_t d = 0U; d < k_cur; d++)
    {
        if (st->cur_data_mask & (uint16_t)(1U << d))
        {
            uint32_t ofs = ((uint32_t)stripe_idx * C3OPT_STRIPE_MAX_K + d) * C3OPT_BLOCK_BYTES;
            uint32_t rd_len = C3OPT_BLOCK_BYTES;
            uint8_t *dst = &st_data[(uint32_t)d * C3OPT_BLOCK_BYTES];
            memset(dst, 0, C3OPT_BLOCK_BYTES);
            if (ofs < st->file_size)
            {
                if (ofs + rd_len > st->file_size) rd_len = st->file_size - ofs;
                UINT br = 0U;
                if (f_lseek(&file, ofs) != FR_OK || f_read(&file, dst, rd_len, &br) != FR_OK || br != rd_len)
                {
                    st->cur_data_mask &= (uint16_t)~(1U << d);
                    st->block_have[stripe_idx] &= (uint16_t)~(1U << d);
                    if (st->done_blocks > 0U) st->done_blocks--;
                }
            }
        }
    }
    return 1U;
}

/* Process one CRC-verified C3OPT frame; returns 1 when entire file is complete! */
static uint8_t opt_rx_ingest_frame(opt_rx_state_t *st, const c3opt_frame_t *fr,
                                   uint8_t *st_data, uint8_t *st_par)
{
    st->last_cauchy_n = 0U;

    if (!st->active || st->session_id != fr->session_id ||
        st->file_size != fr->file_size || st->flags != fr->flags)
    {
        uint16_t keep_frs = st->fail_rs;
        uint16_t keep_fca = st->fail_cal;
        if (st->file_open)
        {
            f_close(&file);
            st->file_open = 0U;
        }
        memset(st, 0, sizeof(*st));
        st->fail_rs      = keep_frs;
        st->fail_cal     = keep_fca;
        st->active       = 1U;
        st->flags        = fr->flags;
        st->session_id   = fr->session_id;
        st->file_size    = fr->file_size;
        st->total_blocks = (uint16_t)((fr->file_size + C3OPT_BLOCK_BYTES - 1UL) / C3OPT_BLOCK_BYTES);
        st->num_stripes  = (uint16_t)((st->total_blocks + C3OPT_STRIPE_MAX_K - 1U) / C3OPT_STRIPE_MAX_K);
        st->cur_stripe   = 0xFFFFU;
        if (st->num_stripes == 0U || st->num_stripes > C3OPT_MAX_STRIPES)
        {
            st->active = 0U;
            return 0U;
        }
        const char *tmp_path = ((fr->flags & 7U) == C3OPT_TYPE_LUT) ? OPT_RX_LUT_TMP_PATH : OPT_RX_FW_TMP_PATH;
        (void)f_mkdir(((fr->flags & 7U) == C3OPT_TYPE_LUT) ? "0:LUTS" : "0:CAYE_FW");
        if (f_open(&file, tmp_path, FA_CREATE_ALWAYS | FA_WRITE | FA_READ) != FR_OK)
        {
            st->active = 0U;
            return 0U;
        }
        st->file_open = 1U;
    }

    if (fr->rs_fixed > 0U)
    {
        st->rs_repaired_frames++;
        st->total_rs_fixed += fr->rs_fixed;
    }
    st->last_rx_stripe = fr->stripe_idx;
    st->last_rx_sym    = fr->sym_idx;
    st->last_rx_k      = fr->k_cur;

    if (fr->stripe_idx >= st->num_stripes)
    {
        return 0U;
    }
    /* Verify k_cur matches expected block count for this stripe */
    uint16_t rem_blks = (uint16_t)(st->total_blocks - (uint16_t)(fr->stripe_idx * C3OPT_STRIPE_MAX_K));
    uint8_t  exp_k    = (rem_blks > C3OPT_STRIPE_MAX_K) ? (uint8_t)C3OPT_STRIPE_MAX_K : (uint8_t)rem_blks;
    if (fr->k_cur != exp_k)
    {
        return 0U;
    }
    if (fr->stripe_idx > st->max_stripe_seen)
    {
        st->max_stripe_seen = fr->stripe_idx;
    }

    if (st->stripe_done[fr->stripe_idx] != OPT_STRIPE_PENDING)
    {
        st->dup_frames++;
        st->last_was_dup = 1U;
        return 0U;
    }

    if (fr->stripe_idx != st->cur_stripe)
    {
        opt_rx_flush_partial_stripe(st, st_data);
        opt_rx_load_stripe(st, fr->stripe_idx, fr->k_cur, st_data);
    }

    uint8_t got_new = 0U;
    if (fr->sym_idx < st->cur_k)
    {
        uint16_t bit = (uint16_t)(1U << fr->sym_idx);
        if ((st->cur_data_mask & bit) == 0U)
        {
            memcpy(&st_data[(uint32_t)fr->sym_idx * C3OPT_BLOCK_BYTES], fr->payload, C3OPT_BLOCK_BYTES);
            st->cur_data_mask |= bit;
            st->done_blocks++;
            got_new = 1U;
        }
    }
    else
    {
        uint8_t pidx = (uint8_t)(fr->sym_idx - st->cur_k);
        if (pidx < C3OPT_STRIPE_MAX_M &&
            (st->cur_par_mask & (uint8_t)(1U << pidx)) == 0U &&
            st->cur_par_cnt < 4U)
        {
            memcpy(&st_par[(uint32_t)st->cur_par_cnt * C3OPT_BLOCK_BYTES], fr->payload, C3OPT_BLOCK_BYTES);
            st->cur_par_pidx[st->cur_par_cnt++] = pidx;
            st->cur_par_mask |= (uint8_t)(1U << pidx);
            got_new = 1U;
        }
    }

    if (got_new)
    {
        st->new_frames++;
        st->last_was_dup = 0U;
    }
    else
    {
        st->dup_frames++;
        st->last_was_dup = 1U;
    }

    uint8_t have_d = opt_popcount16(st->cur_data_mask);
    if ((uint8_t)(have_d + st->cur_par_cnt) >= st->cur_k)
    {
        uint8_t need_solve = (uint8_t)(st->cur_k - have_d);
        uint8_t solved_ok  = 1U;
        if (need_solve > 0U)
        {
            solved_ok = c3opt_cauchy_solve(st_data, st->cur_data_mask, st_par,
                                           st->cur_par_pidx, st->cur_par_cnt, st->cur_k);
            if (solved_ok)
            {
                /* Commit solved state IMMEDIATELY because c3opt_cauchy_solve mutates st_par in place */
                st->done_blocks     = (uint16_t)(st->done_blocks + need_solve);
                st->cur_data_mask   = (uint16_t)((1UL << st->cur_k) - 1UL);
                st->cur_par_cnt     = 0U;
                st->cur_par_mask    = 0U;
                st->cur_cauchy_used = 1U;
                st->cauchy_stripes++;
                st->cauchy_blocks   = (uint16_t)(st->cauchy_blocks + need_solve);
                st->last_cauchy_n   = need_solve;
            }
        }
        if (solved_ok)
        {
            uint32_t ofs    = (uint32_t)st->cur_stripe * C3OPT_STRIPE_MAX_K * C3OPT_BLOCK_BYTES;
            uint32_t wr_len = (uint32_t)st->cur_k * C3OPT_BLOCK_BYTES;
            if (ofs + wr_len > st->file_size) wr_len = st->file_size - ofs;
            UINT bw = 0U;
            if (f_lseek(&file, ofs) == FR_OK && f_write(&file, st_data, wr_len, &bw) == FR_OK && bw == wr_len)
            {
                st->block_have[st->cur_stripe]  = st->cur_data_mask;
                st->stripe_done[st->cur_stripe] = st->cur_cauchy_used ? OPT_STRIPE_CAUCHY_OK : OPT_STRIPE_DATA_OK;
                st->done_stripes++;
                if (st->done_stripes >= st->num_stripes)
                {
                    return 1U;
                }
            }
        }
    }
    return 0U;
}

/* Contrast-normalized center-ROI sharpness score (0..99, <0.15 ms) for manual-focus peaking */
static uint8_t __attribute__((optimize("O2"))) opt_rx_focus_score(const uint8_t *thumb)
{
    uint8_t  gmin  = 255U;
    uint8_t  gmax  = 0U;
    uint32_t sum_e = 0UL;
    uint32_t cnt   = 0UL;

    for (uint16_t y = 30U; y <= 88U; y += 2U)
    {
        const uint8_t *row  = &thumb[y * C3OPT_THUMB_W];
        const uint8_t *rown = &thumb[(uint16_t)(y + 1U) * C3OPT_THUMB_W];
        for (uint16_t x = 40U; x < 119U; x++)
        {
            uint8_t v  = row[x];
            if (v < gmin) gmin = v;
            if (v > gmax) gmax = v;
            int32_t dx = (int32_t)row[x + 1U] - (int32_t)v;
            int32_t dy = (int32_t)rown[x]     - (int32_t)v;
            sum_e += (uint32_t)(dx * dx + dy * dy);
            cnt++;
        }
    }
    uint32_t span = (gmax > gmin) ? (uint32_t)(gmax - gmin) : 0UL;
    if (span < 24UL || cnt == 0UL)
    {
        return 0U;
    }
    uint32_t mean_e = sum_e / cnt;
    uint32_t score  = (mean_e * 200UL) / (span * span);
    if (score > 99UL) score = 99UL;
    return (uint8_t)score;
}

/* Pre-formatted strings for zero-flicker 50% translucent inline HUD overlaid on full 320x240 VF */
typedef struct
{
    char     top_mid[24];
    char     top_foc[16];
    char     top_fps[12];
    char     dbg1[56];
    char     dbg2[56];
    char     bot_left[56];
    uint16_t top_mid_col;
    uint16_t top_foc_col;
    uint8_t  track_state; /* 0 = OPT RX (searching), 1 = TRACK (corners found), 2 = LOCKED (decoding OK) */
    uint8_t  dbg_en;
    uint8_t  exp_mode;
    uint8_t  time_mode;   /* 1 = single-frame Optical Time Sync mode (no stripe bar) */
} opt_rx_hud_t;

static void opt_rx_prepare_hud(opt_rx_hud_t *h, const opt_rx_state_t *st, uint8_t track_state, uint8_t dbg_en,
                               uint8_t exp_mode, uint8_t time_mode, uint8_t last_w, uint8_t last_dec_rc,
                               uint8_t last_fixed, uint16_t rx_fps_x10, int8_t cur_k1,
                               uint8_t foc_cur, uint8_t foc_peak,
                               uint16_t t_vf, uint16_t t_dec, uint16_t t_vs,
                               uint16_t fast_ok, uint16_t fast_tot, uint16_t vf_ok, uint16_t vf_tot)
{
    static const char *const s_exp_lbl[3] = { "AUTO", "60HZ", "50HZ" };
    h->track_state = track_state;
    h->dbg_en      = dbg_en;
    h->exp_mode    = exp_mode;
    h->time_mode   = time_mode;

    if (track_state == 0U)
    {
        snprintf(h->top_mid, sizeof(h->top_mid), "ALIGN W:%3u", (unsigned int)last_w);
        h->top_mid_col = CYAN;
    }
    else if (st->last_cauchy_n > 0U && last_dec_rc == 1U)
    {
        snprintf(h->top_mid, sizeof(h->top_mid), "C2+%u  W:%3u", (unsigned int)st->last_cauchy_n, (unsigned int)last_w);
        h->top_mid_col = CYAN;
    }
    else if (last_dec_rc == 1U)
    {
        snprintf(h->top_mid, sizeof(h->top_mid), "OK+%u%c W:%3u",
                 (unsigned int)last_fixed, st->last_was_dup ? '=' : ' ', (unsigned int)last_w);
        h->top_mid_col = GREEN;
    }
    else if (last_dec_rc == 0U)
    {
        snprintf(h->top_mid, sizeof(h->top_mid), "CAL?  W:%3u", (unsigned int)last_w);
        h->top_mid_col = ORANGE;
    }
    else
    {
        snprintf(h->top_mid, sizeof(h->top_mid), "%s  W:%3u",
                 (last_w >= 246U) ? "CLIP" : "RS? ", (unsigned int)last_w);
        h->top_mid_col = YELLOW;
    }

    snprintf(h->top_foc, sizeof(h->top_foc), "FOC:%2u/%2u",
             (unsigned int)foc_cur, (unsigned int)foc_peak);
    if (foc_cur >= 35U && (uint16_t)foc_cur * 10U >= (uint16_t)foc_peak * 8U)
    {
        h->top_foc_col = GREEN;
    }
    else if (foc_cur >= 20U)
    {
        h->top_foc_col = YELLOW;
    }
    else
    {
        h->top_foc_col = ORANGE;
    }

    snprintf(h->top_fps, sizeof(h->top_fps), "%2u.%uF",
             (unsigned int)(rx_fps_x10 / 10U), (unsigned int)(rx_fps_x10 % 10U));

    if (dbg_en)
    {
        snprintf(h->dbg1, sizeof(h->dbg1), "N:%lu D:%lu RS?:%u C?:%u K:%d TL:%u+%u+%u",
                 (unsigned long)st->new_frames, (unsigned long)st->dup_frames,
                 (unsigned int)st->fail_rs, (unsigned int)st->fail_cal, (int)cur_k1,
                 (unsigned int)(t_vf > 999U ? 999U : t_vf),
                 (unsigned int)(t_dec > 999U ? 999U : t_dec),
                 (unsigned int)(t_vs > 999U ? 999U : t_vs));
        snprintf(h->dbg2, sizeof(h->dbg2), "RS1:%u C2:%us/%ub F:%u/%u V:%u/%u",
                 (unsigned int)st->rs_repaired_frames,
                 (unsigned int)st->cauchy_stripes, (unsigned int)st->cauchy_blocks,
                 (unsigned int)fast_ok, (unsigned int)fast_tot,
                 (unsigned int)vf_ok, (unsigned int)vf_tot);
    }

    if (st->active && st->total_blocks > 0U)
    {
        uint32_t db = (st->done_blocks > st->total_blocks) ? st->total_blocks : st->done_blocks;
        uint16_t pct = (uint16_t)((db * 100UL) / st->total_blocks);

        uint16_t miss_cnt = 0U;
        char miss_buf[18];
        miss_buf[0] = '\0';
        size_t mp = 0U;
        uint16_t scan_lim = (st->num_stripes - st->done_stripes <= 6U)
                            ? st->num_stripes
                            : st->max_stripe_seen;
        for (uint16_t s = 0U; s < scan_lim; s++)
        {
            if (st->stripe_done[s] == OPT_STRIPE_PENDING && s != st->cur_stripe)
            {
                miss_cnt++;
                if (mp + 5U < sizeof(miss_buf))
                {
                    int n = snprintf(&miss_buf[mp], sizeof(miss_buf) - mp,
                                     (mp == 0U) ? "%u" : ",%u", (unsigned int)s);
                    if (n > 0) mp += (size_t)n;
                }
                else if (mp + 2U <= sizeof(miss_buf) && miss_buf[mp - 1U] != '+')
                {
                    miss_buf[mp++] = '+';
                    miss_buf[mp]   = '\0';
                }
            }
        }
        if (miss_cnt > 0U)
        {
            snprintf(h->bot_left, sizeof(h->bot_left), "%3u%% S%u/%u MISS:%s",
                     (unsigned int)pct, (unsigned int)st->done_stripes,
                     (unsigned int)st->num_stripes, miss_buf);
        }
        else
        {
            const char *unit = ((st->flags & C3OPT_FLAG_COMP_MASK) != C3OPT_COMP_NONE) ? "KZ" : "KB";
            snprintf(h->bot_left, sizeof(h->bot_left), "%3u%% %lu/%lu%s S%u/%u C:%u",
                     (unsigned int)pct,
                     (unsigned long)((db * 512UL + 511UL) / 1024UL),
                     (unsigned long)((st->file_size + 1023UL) / 1024UL),
                     unit,
                     (unsigned int)st->done_stripes,
                     (unsigned int)st->num_stripes,
                     (unsigned int)st->cauchy_stripes);
        }
    }
    else if (time_mode)
    {
        if (time_mode > 1U)
        {
            snprintf(h->bot_left, sizeof(h->bot_left), "SYNC %u/3  HOLD STEADY",
                     (unsigned int)(time_mode - 1U));
        }
        else
        {
            snprintf(h->bot_left, sizeof(h->bot_left), "AIM AT CLOCK  SHOT:%s", s_exp_lbl[exp_mode % 3U]);
        }
    }
    else
    {
        snprintf(h->bot_left, sizeof(h->bot_left), "WAIT SIGNAL  SHOT:%s", s_exp_lbl[exp_mode % 3U]);
    }
}

/* Inline 50% translucent overlay for any row y=0..239 (zero viewfinder obstruction, zero flicker) */
static void __attribute__((optimize("O2"))) opt_overlay_row_translucent(
    uint8_t *line, uint16_t y, const opt_rx_hud_t *h, const opt_rx_state_t *st,
    const c3opt_corners_t *last_c, const int16_t cx_lcd[4], const int16_t cy_lcd[4])
{
    static const char *const s_exp_lbl[3] = { "AUTO", "60HZ", "50HZ" };

    /* 1. Top 50% translucent status bar (y=0..19) + optional 50% translucent debug strip (y=20..47) */
    if (y < 20U)
    {
        opt_darken_span_50(line, 0U, 319U);
        if (y >= 4U && y < 16U)
        {
            uint8_t gr = (uint8_t)(y - 4U);
            const char *idle_lbl = h->time_mode ? "T-SYNC" : "OPT RX";
            const char *st_lbl   = (h->track_state == 2U) ? "LOCKED" : ((h->track_state == 1U) ? "TRACK " : idle_lbl);
            uint16_t    st_col   = (h->track_state == 2U) ? GREEN    : ((h->track_state == 1U) ? CYAN     : YELLOW);
            opt_overlay_text_row(line, 6U,   gr, st_lbl, st_col);
            opt_overlay_text_row(line, 52U,  gr, h->top_mid, h->top_mid_col);
            opt_overlay_text_row(line, 138U, gr, h->top_foc, h->top_foc_col);
            opt_overlay_text_row(line, 236U, gr, h->top_fps, CYAN);
            opt_overlay_text_row(line, 284U, gr, s_exp_lbl[h->exp_mode % 3U], 0x9CD3U);
        }
    }
    else if (h->dbg_en && y < 48U)
    {
        opt_darken_span_50(line, 0U, 319U);
        if (y >= 21U && y < 33U)
        {
            opt_overlay_text_row(line, 6U, (uint8_t)(y - 21U), h->dbg1, 0x9CD3U);
        }
        else if (y >= 34U && y < 46U)
        {
            opt_overlay_text_row(line, 6U, (uint8_t)(y - 34U), h->dbg2, CYAN);
        }
    }
    /* 2. Bottom 50% translucent HUD (time_mode: compact y=220..239; file mode: y=204..239 + stripe map) */
    else if (y >= (h->time_mode ? 220U : 204U))
    {
        opt_darken_span_50(line, 0U, 319U);
        if (!h->time_mode && y >= 206U && y <= 210U)
        {
            if (st->active && st->cur_stripe < st->num_stripes)
            {
                uint8_t k_cur = st->cur_k;
                uint8_t st_st = st->stripe_done[st->cur_stripe];
                for (uint8_t d = 0U; d < 16U; d++)
                {
                    if (d >= k_cur) break;
                    uint16_t x0 = (uint16_t)(10U + (uint16_t)d * 16U);
                    uint16_t col;
                    if (st_st == OPT_STRIPE_CAUCHY_OK) col = CYAN;
                    else if ((st->cur_data_mask & (uint16_t)(1U << d)) != 0U) col = GREEN;
                    else col = 0x2104U;
                    opt_blend_span_50(line, x0, (uint16_t)(x0 + 13U), col);
                }
                for (uint8_t p = 0U; p < 4U; p++)
                {
                    uint16_t x0 = (uint16_t)(274U + (uint16_t)p * 9U);
                    opt_blend_span_50(line, x0, (uint16_t)(x0 + 6U),
                                      (p < st->cur_par_cnt) ? YELLOW : 0x2104U);
                }
            }
        }
        else if (!h->time_mode && (y == 214U || y == 223U))
        {
            for (uint16_t x = 10U; x <= 309U; x++) opt_put_px(line, x, CYAN);
            if (st->active && st->num_stripes > 0U && st->cur_stripe < st->num_stripes)
            {
                uint16_t cx0 = (uint16_t)(11U + ((uint32_t)st->cur_stripe * 298UL) / st->num_stripes);
                uint16_t cx1 = (uint16_t)(11U + ((uint32_t)(st->cur_stripe + 1U) * 298UL) / st->num_stripes);
                if (cx1 > cx0) cx1--;
                if (cx1 > 308U) cx1 = 308U;
                for (uint16_t x = cx0; x <= cx1; x++) opt_put_px(line, x, WHITE);
            }
        }
        else if (!h->time_mode && y > 214U && y < 223U)
        {
            opt_put_px(line, 10U, CYAN);
            opt_put_px(line, 309U, CYAN);
            if (st->active && st->num_stripes > 0U)
            {
                for (uint16_t s = 0U; s < st->num_stripes; s++)
                {
                    uint16_t x0 = (uint16_t)(11U + ((uint32_t)s * 298UL) / st->num_stripes);
                    uint16_t x1 = (uint16_t)(11U + ((uint32_t)(s + 1U) * 298UL) / st->num_stripes);
                    if (x1 > x0) x1--;
                    if (x1 > 308U) x1 = 308U;
                    uint16_t scol = 0U;
                    if (st->stripe_done[s] == OPT_STRIPE_DATA_OK)        scol = GREEN;
                    else if (st->stripe_done[s] == OPT_STRIPE_CAUCHY_OK) scol = CYAN;
                    else if (st->block_have[s] != 0U || (s == st->cur_stripe && st->cur_data_mask != 0U)) scol = YELLOW;
                    else if (s < st->max_stripe_seen)                    scol = RED;
                    if (scol != 0U)
                    {
                        opt_blend_span_50(line, x0, x1, scol);
                    }
                }
            }
        }
        else if (y >= 226U && y < 238U)
        {
            uint8_t gr = (uint8_t)(y - 226U);
            opt_overlay_text_row(line, 10U,  gr, h->bot_left, st->active ? YELLOW : 0x9CD3U);
            opt_overlay_text_row(line, 264U, gr, "ASA:EXIT", CYAN);
        }
    }

    /* 3. Viewfinder framing brackets (always visible, full-screen) */
    if (y == 28U || y == 199U)
    {
        for (uint16_t x = 28U; x <= 42U; x++) opt_put_px(line, x, CYAN);
        for (uint16_t x = 277U; x <= 291U; x++) opt_put_px(line, x, CYAN);
    }
    else if ((y > 28U && y <= 42U) || (y >= 185U && y < 199U))
    {
        opt_put_px(line, 28U, CYAN);
        opt_put_px(line, 291U, CYAN);
    }

    /* 4. Live GREEN corner lock crosshairs (drawn across full 0..239 even under translucent HUD!) */
    for (uint8_t q = 0U; q < 4U; q++)
    {
        if ((last_c->found_mask & (1U << q)) == 0U) continue;
        int16_t dy = (int16_t)y - cy_lcd[q];
        if (dy == 0)
        {
            for (int16_t dx = -4; dx <= 4; dx++)
            {
                int16_t xx = cx_lcd[q] + dx;
                if (xx >= 0 && xx < 320) opt_put_px(line, (uint16_t)xx, GREEN);
            }
        }
        else if (dy >= -4 && dy <= 4)
        {
            if (cx_lcd[q] >= 0 && cx_lcd[q] < 320) opt_put_px(line, (uint16_t)cx_lcd[q], GREEN);
        }
    }
}

/*
 * Ultra-fast 160-px single-G Bayer row sampler + doubled 320-px monochrome RGB565 renderer:
 *   - Expects FIFO at byte 0 of an even GRBG row (644 B = 2 left pad + 640 active + 2 right pad).
 *   - Skips 4 bytes (2 pad + G0 + R0), then reads 160 G bytes at x = 2, 6, 10, ..., 638 (center of
 *     each 4-px cell!) while interleaving LUT lookup, 32-bit doubled LCD store, thumb[tx], and hist32
 *     into the 3 skipped RCLK pulses per sample -> exact 4 + 160*4 = 644 bytes in ~49 us/row!
 */
static void __attribute__((optimize("O3"))) opt_rx_read_g_160_mono(
    uint8_t *line_be, uint8_t *trow, uint16_t *hist32, const uint16_t *mono_be)
{
    GPIO_TypeDef *const rclk_port = OV7725_RCLK_GPIO_Port;
    const uint32_t      rclk_pin  = OV7725_RCLK_Pin;
    GPIO_TypeDef *const data_port = GPIOG;
    uint32_t           *dst32     = (uint32_t *)(void *)line_be;

    fifo_skip_4();
    for (uint16_t tx = 0U; tx < 160U; tx++)
    {
        rclk_port->BRR  = rclk_pin;
        uint32_t g      = (data_port->IDR >> 1) & 0xFFUL;
        rclk_port->BSRR = rclk_pin;

        uint32_t m      = (uint32_t)mono_be[g];
        rclk_port->BRR  = rclk_pin;
        uint32_t pair   = m | (m << 16);
        rclk_port->BSRR = rclk_pin;

        *dst32++        = pair;
        rclk_port->BRR  = rclk_pin;
        *trow++         = (uint8_t)g;
        rclk_port->BSRR = rclk_pin;

        hist32[g >> 3]++;
        rclk_port->BRR  = rclk_pin;
        rclk_port->BSRR = rclk_pin;
    }
}

/* Compute 4-byte-aligned horizontal Bayer byte span [lo..hi) covering every cell bucketed on row vy */
static inline void opt_rx_row_span(const c3opt_pass2_ws_t *ws, uint16_t vy, uint16_t *out_lo, uint16_t *out_hi)
{
    uint16_t idx    = ws->head[vy];
    uint16_t min_cx = 636U;
    uint16_t max_cx = 0U;
    while (idx != 0xFFFFU)
    {
        uint16_t cx = (uint16_t)(ws->cell_sx[idx] & ~1U);
        if (cx < min_cx) min_cx = cx;
        if (cx > max_cx) max_cx = cx;
        idx = ws->next[idx];
    }
    uint16_t lo = (uint16_t)((min_cx + 2U) & ~3U);
    uint16_t hi = (uint16_t)((max_cx + 7U) & ~3U);
    if (hi > 644U) hi = 644U;
    *out_lo = lo;
    *out_hi = hi;
}

/* Leading-edge instant short-press detector for ASA (KEYISO) inside Optical RX loop */
static inline uint8_t opt_rx_asa_pressed(void)
{
    if (HAL_GPIO_ReadPin(KEYISO_GPIO_Port, KEYISO_Pin) == GPIO_PIN_RESET)
    {
        for (volatile uint32_t d = 0U; d < 150U; d++) { __NOP(); }
        if (HAL_GPIO_ReadPin(KEYISO_GPIO_Port, KEYISO_Pin) == GPIO_PIN_RESET)
        {
            return 1U;
        }
    }
    return 0U;
}

/*
 * Fast Full-Screen 320x240 Monochrome Viewfinder Pass with inline 50% translucent HUD (~48 ms):
 *   - Proven Version-A single-G 160x120 reader directly into thumb[160x120] + P95 histogram.
 *   - Waits for previous line1 DMA before GPIOG read (zero FSMC/AL422B power-rail contention).
 *   - Checks ASA short-press every 16 rows (~6 ms) for instant zero-lag exit.
 */
static void __attribute__((optimize("O2"))) opt_rx_vf_pass_mono(
    uint8_t *thumb, const uint16_t *mono_be, const c3opt_corners_t *last_c,
    const opt_rx_hud_t *hud, const opt_rx_state_t *st, uint8_t *out_p95, uint8_t *out_asa)
{
    int16_t cx_lcd[4], cy_lcd[4];
    for (uint8_t q = 0U; q < 4U; q++)
    {
        cx_lcd[q] = (int16_t)(last_c->x_q4[q] >> 5);
        cy_lcd[q] = (int16_t)(last_c->y_q4[q] >> 5);
    }

    uint16_t hist32[32];
    memset(hist32, 0, sizeof(hist32));

    lcd_set_window(0U, 0U, 320U, 240U);
    lcd_write_ram_prepare();
    fifo_prepare_read();

    for (uint16_t vy = 0U; vy < 240U; vy += 2U)
    {
        uint8_t *line0 = s_line_buf[0];
        uint8_t *line1 = s_line_buf[1];
        lcd_dma_wait();
        if (out_asa != NULL && (vy & 30U) == 0U && opt_rx_asa_pressed())
        {
            *out_asa = 1U;
            return;
        }

        opt_rx_read_g_160_mono(line0, &thumb[(vy >> 1) * C3OPT_THUMB_W], hist32, mono_be);
        memcpy(line1, line0, 640U);
        opt_overlay_row_translucent(line0, vy, hud, st, last_c, cx_lcd, cy_lcd);
        lcd_dma_send(line0, 640U);

        /* Skip odd Bayer row + next odd VF pair (3 * 644 = 1,932 B) while line0 DMA runs! */
        if (vy < 238U)
        {
            fifo_skip_bytes(3UL * 644UL);
        }

        opt_overlay_row_translucent(line1, (uint16_t)(vy + 1U), hud, st, last_c, cx_lcd, cy_lcd);
        lcd_dma_wait();
        lcd_dma_send(line1, 640U);
    }
    lcd_dma_wait();

    if (out_p95 != NULL)
    {
        uint32_t acc = 0UL;
        uint8_t  p95 = 128U;
        for (int8_t b = 31; b >= 0; b--)
        {
            acc += hist32[b];
            if (acc >= 960UL)
            {
                p95 = (uint8_t)((uint8_t)b * 8U + 4U);
                break;
            }
        }
        *out_p95 = p95;
    }
}

/*
 * Fast Decode-Only Pass 1 (~15-18 ms, ZERO LCD/FSMC traffic!):
 *   - Populates ONLY the +/-14 thumb-row horizontal bands around prev_corners directly into thumb[160x120]
 *     using the exact same G(4*tx+2, 4*ty) sampling as opt_rx_read_g_160_mono(), skipping all other rows
 *     and stopping immediately after the lowest corner band!
 */
static void __attribute__((optimize("O3"))) opt_rx_sample_thumb_bands(
    uint8_t *thumb, const c3opt_corners_t *prev)
{
    GPIO_TypeDef *const rclk_port = OV7725_RCLK_GPIO_Port;
    const uint32_t      rclk_pin  = OV7725_RCLK_Pin;
    GPIO_TypeDef *const data_port = GPIOG;

    uint8_t row_need[C3OPT_THUMB_H];
    memset(row_need, 0, sizeof(row_need));
    for (uint8_t q = 0U; q < 4U; q++)
    {
        int16_t ty = (int16_t)(prev->y_q4[q] >> 6);
        int16_t y0 = ty - 14;
        int16_t y1 = ty + 14;
        if (y0 < 2)   y0 = 2;
        if (y1 > 117) y1 = 117;
        for (int16_t y = y0; y <= y1; y++)
        {
            row_need[(uint16_t)y] = 1U;
        }
    }

    fifo_prepare_read();
    uint32_t pending_skip = 0UL;
    for (uint16_t ty = 0U; ty < C3OPT_THUMB_H; ty++)
    {
        if (row_need[ty] == 0U)
        {
            pending_skip += 4UL * 644UL;
            continue;
        }
        if (pending_skip > 0UL)
        {
            fifo_skip_bytes(pending_skip);
        }
        fifo_skip_4();
        uint8_t *trow = &thumb[ty * C3OPT_THUMB_W];
        for (uint16_t tx = 0U; tx < C3OPT_THUMB_W; tx++)
        {
            rclk_port->BRR  = rclk_pin;
            uint8_t g       = (uint8_t)(data_port->IDR >> 1);
            rclk_port->BSRR = rclk_pin;
            *trow++         = g;
            FIFO_SKIP_1(rclk_port, rclk_pin);
            FIFO_SKIP_1(rclk_port, rclk_pin);
            FIFO_SKIP_1(rclk_port, rclk_pin);
        }
        pending_skip = 3UL * 644UL;
    }
}

/* Single-pass sparse FIFO sampler: skips all non-bucket rows AND horizontal margins outside [lo..hi] */
static void __attribute__((optimize("O2"))) opt_rx_sparse_sample(c3opt_pass2_ws_t *ws, uint8_t *row_e, uint8_t *row_o)
{
    fifo_prepare_read();
    uint32_t pending_skip = 0UL;
    for (uint16_t y = 0U; y < 480U; y += 2U)
    {
        uint16_t vy = (uint16_t)(y >> 1);
        if (ws->head[vy] == 0xFFFFU)
        {
            pending_skip += 2UL * 644UL;
            continue;
        }
        uint16_t lo, hi;
        opt_rx_row_span(ws, vy, &lo, &hi);
        uint16_t span = (uint16_t)(hi - lo);

        fifo_skip_bytes(pending_skip + (uint32_t)lo);
        fifo_read_bytes(&row_e[lo], span);
        fifo_skip_bytes((uint32_t)(644U - hi) + (uint32_t)lo);
        fifo_read_bytes(&row_o[lo], span);
        pending_skip = (uint32_t)(644U - hi);

        c3opt_sample_bayer_pair(y, row_e, row_o, ws);
    }
}

typedef struct
{
    FIL     *f_in;
    FIL     *f_out;
    uint8_t  last_pct;
} opt_rx_dec_io_t;

static uint32_t opt_rx_dec_read_cb(void *user, uint8_t *dst, uint32_t max_len)
{
    opt_rx_dec_io_t *io = (opt_rx_dec_io_t *)user;
    UINT br = 0U;
    if (f_read(io->f_in, dst, max_len, &br) != FR_OK)
    {
        return 0UL;
    }
    return (uint32_t)br;
}

static uint8_t opt_rx_dec_write_cb(void *user, const uint8_t *src, uint32_t len,
                                   uint32_t done, uint32_t total)
{
    opt_rx_dec_io_t *io = (opt_rx_dec_io_t *)user;
    UINT bw = 0U;
    if (f_write(io->f_out, src, len, &bw) != FR_OK || bw != len)
    {
        return 0U;
    }
    if (total > 0UL)
    {
        uint8_t pct = (uint8_t)((done >= total) ? 100U : ((done * 100UL) / total));
        if (pct == 100U || (uint8_t)(pct - io->last_pct) >= 4U)
        {
            io->last_pct = pct;
            uint16_t fill_w = (uint16_t)(((uint32_t)pct * 216UL) / 100UL);
            if (fill_w > 0U)
            {
                lcd_fill(52U, 152U, (uint16_t)(52U + fill_w - 1U), 163U, CYAN);
            }
            char ptxt[12];
            snprintf(ptxt, sizeof(ptxt), "%3u%%", (unsigned int)pct);
            g_back_color = 0x1082U;
            lcd_show_string(148U, 170U, 30U, 12U, 12U, ptxt, WHITE);
        }
    }
    return 1U;
}

/* Stream-decompress in_path -> out_path using caller scratch (0 B .bss), then replace in_path */
static uint8_t __attribute__((noinline)) opt_rx_decompress_sd_file(
    uint8_t *scratch, uint32_t scratch_sz,
    const char *in_path, const char *out_path, uint8_t use_bcj)
{
    if (scratch == NULL || scratch_sz < (C3OPT_LZMA_SCRATCH_MIN + (uint32_t)sizeof(FIL)))
    {
        return 0U;
    }

    fw_upd_draw_msg_box("DECOMPRESSING...",
                        use_bcj ? "LZMA1 + THUMB-2 BCJ" : "LZMA1 STREAM",
                        "PLEASE WAIT (DO NOT POWER OFF)", CYAN);
    lcd_draw_rectangle(50U, 150U, 269U, 165U, WHITE);
    lcd_fill(52U, 152U, 267U, 163U, BLACK);

    /* Place second FIL handle in idle tail of 32.2 KB scratch (offset 30320 + ~556 <= 32200) */
    FIL *f_out = (FIL *)(void *)(scratch + C3OPT_LZMA_SCRATCH_MIN);
    if (f_open(&file, in_path, FA_READ) != FR_OK)
    {
        return 0U;
    }
    if (f_open(f_out, out_path, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK)
    {
        f_close(&file);
        return 0U;
    }

    opt_rx_dec_io_t io = { .f_in = &file, .f_out = f_out, .last_pct = 0U };
    uint32_t orig_size = 0UL;
    uint8_t ok = c3opt_lzma_decompress(scratch, C3OPT_LZMA_SCRATCH_MIN, use_bcj,
                                       opt_rx_dec_read_cb, opt_rx_dec_write_cb, &io, &orig_size);
    FRESULT cr_out = f_close(f_out);
    f_close(&file);

    if (!ok || cr_out != FR_OK || orig_size == 0UL)
    {
        (void)f_unlink(in_path);
        (void)f_unlink(out_path);
        return 0U;
    }

    (void)f_unlink(in_path);
    if (f_rename(out_path, in_path) != FR_OK)
    {
        (void)f_unlink(out_path);
        return 0U;
    }
    return 1U;
}

/* Returns: 0 = cancelled/error, 1 = FW .c3fw saved, 2 = LUT .c3f saved, 3 = Time synced (*time_out set) */
static uint8_t __attribute__((noinline)) opt_rx_run_modal(
    c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick, c3m1_datetime_t *time_out)
{
    const uint8_t time_mode = (time_out != NULL) ? 1U : 0U;
    uint32_t scratch_sz = 0UL;
    uint8_t *scratch    = c3m1_jpeg_get_scratch_buf(&scratch_sz);
    if (scratch == NULL || scratch_sz < OPT_RX_SCRATCH_MIN)
    {
        return 0U;
    }

    /* Wait for opening long film-lever release */
    uint32_t t0 = HAL_GetTick();
    while (key_any_top_button_pressed() && (HAL_GetTick() - t0) < 600UL)
    {
        delay_ms(10);
    }
    key_init_state();

    /* Temporarily restore OV7725 TGT_* = 0x80 so Optical RX keeps full 8-bit raw8 contrast (~10..198 DN) */
    const uint8_t restore_tgt = (g_cmos_inited != 0U && g_darkcal_valid != 0U) ? 1U : 0U;
    if (restore_tgt)
    {
        ov7725_set_blc_target(C3M1_DARKCAL_TGT_DEF);
    }

    uint8_t *const  st_data = scratch + OPT_RX_ST_DATA_OFF;
    uint8_t *const  st_par  = scratch + OPT_RX_ST_PAR_OFF;
    uint8_t *const  thumb   = scratch + OPT_RX_THUMB_OFF;
    uint8_t *const  row_e   = scratch + OPT_RX_ROW0_OFF;
    uint8_t *const  row_o   = scratch + OPT_RX_ROW1_OFF;
    uint8_t *const  raw_buf = scratch + OPT_RX_RAW_OFF;
    uint16_t *const mono_be = (uint16_t *)(void *)(scratch + OPT_RX_MONO_LUT_OFF);
    c3opt_pass2_ws_t *const ws = (c3opt_pass2_ws_t *)(void *)(scratch + OPT_RX_THUMB_OFF);

    for (uint16_t i = 0U; i < 256U; i++)
    {
        uint32_t v12 = (s_inv_gamma_12[i] > 16U) ? (uint32_t)(s_inv_gamma_12[i] - 16U) : 0UL;
        uint16_t g6  = (uint16_t)(linear12_to_srgb8(v12) >> 2);
        uint16_t c   = (uint16_t)(((g6 & 0x3EU) << 10) | (g6 << 5) | (g6 >> 1));
        mono_be[i]   = (uint16_t)((c >> 8) | ((c & 0xFFU) << 8));
    }

    opt_rx_state_t st;
    memset(&st, 0, sizeof(st));
    st.cur_stripe = 0xFFFFU;

    c3opt_corners_t corners;
    c3opt_corners_t prev_corners;
    memset(&corners, 0, sizeof(corners));
    memset(&prev_corners, 0, sizeof(prev_corners));
    c3opt_frame_t rx_frame;
    opt_rx_hud_t  hud;

    /* Closed-loop screen exposure (@7,653 lines/s):
     *   exp_mode 0 = AUTO (AEC 1..153 lines + GAIN 1x..8x targeting white ~198 DN -> zero highlight clip!)
     *   exp_mode 1 = 60HZ (locked 1/60s=128 lines + GAIN)
     *   exp_mode 2 = 50HZ (locked 1/50s=153 lines + GAIN) */
    uint8_t  exp_mode    = 0U;
    uint32_t cur_aec     = 21UL;  /* Start near ~1/360s @ 1x gain (ideal for bright laptop/phone screens) */
    uint16_t cur_gain_q4 = 16U;   /* 1.0x gain */
    uint8_t  ae_settle   = 2U;    /* Skip 2 OV7725 latch frames after every AEC/GAIN write (zero hunting) */
    ov7725_apply_exact_lines(cur_aec, ov7725_gain_q4_to_reg(cur_gain_q4), NULL);
    vsync_reset_idle();
    (void)wait_vsync_state(2U, 400UL);

    /* Deduplicated barrel distortion candidates (uses configured lens_distort + calibrated optical center) */
    int8_t k1_first = (g_cfg.lens_distort != 0) ? g_cfg.lens_distort : (int8_t)-36;
    int8_t k1_candidates[3] = {
        k1_first,
        (k1_first != (int8_t)-36) ? (int8_t)-36 : (int8_t)-24,
        (int8_t)0
    };
    uint8_t k1_idx      = 0U;
    uint8_t k1_fails    = 0U;

    uint8_t  dbg_en      = (g_cfg.debug_info != 0U) ? 1U : 0U;
    uint8_t  track_state = 0U;
    uint8_t  vf_div      = 0U;
    uint8_t  vsync_armed = 0U;
    uint8_t  result      = 0U;
    uint8_t  last_w      = 128U;
    uint8_t  last_dec_rc = 2U;
    uint8_t  last_fixed  = 0U;

    uint16_t prof_vf_ms  = 0U;
    uint16_t prof_dec_ms = 0U;
    uint16_t prof_vs_ms  = 0U;
    uint16_t lock_vf_ms  = 0U;
    uint16_t lock_dec_ms = 0U;
    uint16_t lock_vs_ms  = 0U;
    uint16_t fast_ok     = 0U;
    uint16_t fast_tot    = 0U;
    uint16_t vf_ok       = 0U;
    uint16_t vf_tot      = 0U;
    uint8_t  foc_cur     = 0U;
    uint8_t  foc_peak    = 0U;
    uint32_t foc_decay_t = HAL_GetTick();

    uint32_t fps_t0      = HAL_GetTick();
    uint16_t fps_frames  = 0U;
    uint16_t rx_fps_x10  = 0U;

    /* 3-frame monotonic & HAL_GetTick()-consistency state for 4 Hz Optical Time Sync */
    uint8_t  ts_cnt        = 0U;
    uint8_t  ts_last_seq   = 0U;
    uint16_t ts_last_ms    = 0U;
    uint32_t ts_last_epoch = 0UL;
    uint32_t ts_last_tick  = 0UL;

    while (1)
    {
        if (had_sd && !sd_card_is_present())
        {
            ctx->sd_removed_in_menu = 1U;
            break;
        }
        if (c3m1_power_service_modal(last_act_tick))
        {
            ctx->woke_from_sleep = 1U;
            break;
        }

        uint8_t evts = key_poll_events();
        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            *last_act_tick = HAL_GetTick();
        }
        if ((evts & (BTN_EVT_ISO | BTN_EVT_ISO_LONG)) || opt_rx_asa_pressed())
        {
            break;
        }
        if (evts & BTN_EVT_SHOT)
        {
            exp_mode = (uint8_t)((exp_mode + 1U) % 3U);
            if (exp_mode == 1U)      { cur_aec = 128UL; cur_gain_q4 = 16U; }
            else if (exp_mode == 2U) { cur_aec = 153UL; cur_gain_q4 = 16U; }
            else                     { cur_aec = 21UL;  cur_gain_q4 = 16U; }
            ov7725_apply_exact_lines(cur_aec, ov7725_gain_q4_to_reg(cur_gain_q4), NULL);
            ae_settle = 2U;
            vf_div    = 0U; /* Immediately refresh HUD to show new exposure mode */
        }

        /* Pipelined VSYNC wait with instant short-press ASA polling */
        uint32_t t_vs0 = HAL_GetTick();
        if (!vsync_armed)
        {
            vsync_reset_idle();
        }
        vsync_armed = 0U;
        uint8_t asa_hit = 0U;
        uint8_t vs_ok   = 1U;
        while (g_vsync_state != 2U)
        {
            if (opt_rx_asa_pressed())
            {
                asa_hit = 1U;
                break;
            }
            if ((HAL_GetTick() - t_vs0) >= 350UL)
            {
                __disable_irq();
                OV7725_WEN(0);
                g_vsync_state = 0U;
                __enable_irq();
                vs_ok = 0U;
                break;
            }
        }
        if (asa_hit)
        {
            break;
        }
        if (!vs_ok)
        {
            continue;
        }
        prof_vs_ms = (uint16_t)(HAL_GetTick() - t_vs0);

        uint8_t w_meas  = last_w;
        uint8_t decoded = 0U;
        uint8_t drc     = 2U;

        /*
         * Proven Version-A Fresh-Corner Tracker + Decimated-VF Speedup (~6.5-7.5 FPS @15fps sensor):
         *   - Every decoded frame uses 100% FRESH SAME-FRAME corners via proven c3opt_track_corners().
         *   - When aiming (!prev_corners.valid): draws full 320x240 mono VF every frame + full search.
         *   - When locked (prev_corners.valid):
         *       * 3 of 4 frames (vf_div=1..3): ZERO LCD paint! Populates ONLY +/-14 thumb-row bands into
         *         thumb[160x120] (~15-18 ms) -> c3opt_track_corners(local) -> build ws -> sparse sample
         *         -> arm AL422B -> parallel decode + RS + Cauchy + SD write!
         *       * 1 of 4 frames (vf_div=0, ~3 Hz): refreshes full 320x240 mono VF + 50% translucent HUD +
         *         progress bar + green crosshairs while also decoding the same frame!
         */
        uint32_t t_vf0 = HAL_GetTick();
        uint32_t t_dec0;
        uint8_t  found_now   = 0U;
        uint8_t  did_full_vf = 1U;
        uint16_t show_vf     = (lock_dec_ms > 0U) ? lock_vf_ms  : prof_vf_ms;
        uint16_t show_dec    = (lock_dec_ms > 0U) ? lock_dec_ms : prof_dec_ms;
        uint16_t show_vs     = (lock_dec_ms > 0U) ? lock_vs_ms  : prof_vs_ms;

        if (prev_corners.valid)
        {
            did_full_vf = 0U;
            if (vf_div == 0U)
            {
                uint8_t hud_tm = time_mode ? (uint8_t)(1U + ts_cnt) : 0U;
                opt_rx_prepare_hud(&hud, &st, track_state, dbg_en, exp_mode, hud_tm, last_w, last_dec_rc,
                                   last_fixed, rx_fps_x10, k1_candidates[k1_idx], foc_cur, foc_peak,
                                   show_vf, show_dec, show_vs, fast_ok, fast_tot, vf_ok, vf_tot);
                opt_rx_vf_pass_mono(thumb, mono_be, &prev_corners, &hud, &st, &w_meas, &asa_hit);
                did_full_vf = 1U;
            }
            else
            {
                opt_rx_sample_thumb_bands(thumb, &prev_corners);
            }
            if (asa_hit || opt_rx_asa_pressed())
            {
                break;
            }
            vf_div = (uint8_t)((vf_div + 1U) & 3U);

            t_dec0     = HAL_GetTick();
            prof_vf_ms = (uint16_t)(t_dec0 - t_vf0);
            if (did_full_vf)
            {
                uint8_t raw_f = opt_rx_focus_score(thumb);
                foc_cur = (foc_cur == 0U) ? raw_f : (uint8_t)(((uint16_t)foc_cur + (uint16_t)raw_f + 1U) >> 1);
                if (foc_cur >= foc_peak) { foc_peak = foc_cur; foc_decay_t = t_dec0; }
                else if ((t_dec0 - foc_decay_t) >= 300UL)
                {
                    if (foc_peak > foc_cur) foc_peak--;
                    foc_decay_t = t_dec0;
                }
            }
            found_now  = c3opt_track_corners(thumb, &prev_corners, did_full_vf, &corners);
        }
        else
        {
            uint8_t hud_tm = time_mode ? (uint8_t)(1U + ts_cnt) : 0U;
            opt_rx_prepare_hud(&hud, &st, track_state, dbg_en, exp_mode, hud_tm, last_w, last_dec_rc,
                               last_fixed, rx_fps_x10, k1_candidates[k1_idx], foc_cur, foc_peak,
                               show_vf, show_dec, show_vs, fast_ok, fast_tot, vf_ok, vf_tot);
            opt_rx_vf_pass_mono(thumb, mono_be, &corners, &hud, &st, &w_meas, &asa_hit);
            if (asa_hit || opt_rx_asa_pressed())
            {
                break;
            }
            t_dec0     = HAL_GetTick();
            prof_vf_ms = (uint16_t)(t_dec0 - t_vf0);
            {
                uint8_t raw_f = opt_rx_focus_score(thumb);
                foc_cur = (foc_cur == 0U) ? raw_f : (uint8_t)(((uint16_t)foc_cur + (uint16_t)raw_f + 1U) >> 1);
                if (foc_cur >= foc_peak) { foc_peak = foc_cur; foc_decay_t = t_dec0; }
                else if ((t_dec0 - foc_decay_t) >= 250UL)
                {
                    uint8_t step = (foc_cur < 8U && foc_peak > 4U) ? 4U : 1U;
                    foc_peak = (foc_peak > foc_cur + step) ? (uint8_t)(foc_peak - step) : foc_cur;
                    foc_decay_t = t_dec0;
                }
            }
            found_now  = c3opt_find_corners(thumb, &corners);
            vf_div     = 1U; /* Next frame after fresh acquisition immediately takes fast decode path */
        }

        if (found_now &&
            c3opt_build_pass2_buckets(&corners, k1_candidates[k1_idx],
                                      g_cfg.lens_cx_off, g_cfg.lens_cy_off, ws))
        {
            prev_corners = corners;
            opt_rx_sparse_sample(ws, row_e, row_o);
            vsync_reset_idle();
            vsync_armed = 1U;
            if (opt_rx_asa_pressed())
            {
                break;
            }

            uint8_t w_cal = w_meas;
            drc = c3opt_decode_pass2(ws, raw_buf, &rx_frame, &w_cal);
            if (drc != 0U) w_meas = w_cal;
            decoded     = 1U;
            track_state = (drc == 1U) ? 2U : 1U;
            if (did_full_vf)
            {
                vf_tot++;
                if (drc == 1U) vf_ok++;
            }
            else
            {
                fast_tot++;
                if (drc == 1U) fast_ok++;
            }
            if (drc != 1U)
            {
                if (drc == 0U) st.fail_cal++;
                else           st.fail_rs++;
                /* Stay sticky on calibrated k1_candidates[0] once active; bounce quickly off fallback k1! */
                uint8_t k1_lim = (k1_idx == 0U && st.active) ? 12U : 2U;
                if (++k1_fails >= k1_lim)
                {
                    k1_fails = 0U;
                    k1_idx   = (uint8_t)((k1_idx + 1U) % 3U);
                }
            }
        }
        else
        {
            vsync_reset_idle();
            vsync_armed        = 1U;
            prev_corners.valid = 0U;
            track_state        = 0U;
            vf_div             = 0U; /* Lost corners: paint live VF immediately on next frame */
        }

        last_w = w_meas;

        /* Closed-loop screen AE targeting white = 198 DN with 2-frame OV7725 latch settle guard */
        if (ae_settle > 0U)
        {
            ae_settle--;
        }
        else if (w_meas < 176U || w_meas > 220U)
        {
            uint32_t cur_ev = cur_aec * (uint32_t)cur_gain_q4;
            uint32_t meas   = (w_meas < 16U) ? 16UL : (uint32_t)w_meas;
            uint32_t tgt_ev = (cur_ev * 198UL) / meas;
            uint32_t new_ev = (cur_ev + tgt_ev + 1UL) >> 1;
            if (w_meas >= 246U) new_ev = (cur_ev * 65UL) / 100UL;

            if (exp_mode == 0U)
            {
                if (new_ev < 1UL * 16UL)    new_ev = 1UL * 16UL;
                if (new_ev > 153UL * 128UL) new_ev = 153UL * 128UL;
                if (new_ev <= 153UL * 16UL)
                {
                    cur_gain_q4 = 16U;
                    cur_aec     = (new_ev + 8UL) >> 4;
                    if (cur_aec < 1UL) cur_aec = 1UL;
                }
                else
                {
                    cur_aec     = 153UL;
                    cur_gain_q4 = (uint16_t)((new_ev + 76UL) / 153UL);
                }
            }
            else
            {
                cur_aec = (exp_mode == 1U) ? 128UL : 153UL;
                uint32_t gq4 = (new_ev + (cur_aec >> 1)) / cur_aec;
                if (gq4 < 16UL)  gq4 = 16UL;
                if (gq4 > 128UL) gq4 = 128UL;
                cur_gain_q4 = (uint16_t)gq4;
            }
            ov7725_apply_exact_lines(cur_aec, ov7725_gain_q4_to_reg(cur_gain_q4), NULL);
            ae_settle = 2U;
        }

        if (decoded)
        {
            last_dec_rc = drc;
            if (drc == 1U)
            {
                k1_fails   = 0U;
                last_fixed = rx_frame.rs_fixed;
                *last_act_tick = HAL_GetTick();
                if (time_mode)
                {
                    if ((rx_frame.flags & 7U) == C3OPT_TYPE_TIME)
                    {
                        const uint8_t *p = rx_frame.payload;
                        uint32_t tmagic = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                                          ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
                        uint16_t yr = (uint16_t)((uint16_t)p[4] | ((uint16_t)p[5] << 8));
                        uint8_t  mo = p[6], dy = p[7], hh = p[8], mm = p[9], ss = p[10];
                        uint16_t ms = (uint16_t)((uint16_t)p[11] | ((uint16_t)p[12] << 8));
                        uint8_t  sq = p[13];
                        if (tmagic == C3OPT_TIME_MAGIC &&
                            yr >= C3M1_CLOCK_YEAR_MIN && yr <= C3M1_CLOCK_YEAR_MAX &&
                            mo >= 1U && mo <= 12U &&
                            dy >= 1U && dy <= c3m1_clock_days_in_month(yr, mo) &&
                            hh < 24U && mm < 60U && ss < 60U && ms < 1000U)
                        {
                            c3m1_datetime_t cand = { yr, mo, dy, hh, mm, ss };
                            uint32_t ep      = c3m1_clock_to_epoch(&cand);
                            uint32_t rx_tick = HAL_GetTick();
                            if (ts_cnt == 0U)
                            {
                                ts_cnt        = 1U;
                                ts_last_epoch = ep;
                                ts_last_ms    = ms;
                                ts_last_seq   = sq;
                                ts_last_tick  = rx_tick;
                                vf_div        = 0U; /* Refresh HUD immediately to show SYNC 1/3 */
                            }
                            else if (sq != ts_last_seq || ep != ts_last_epoch || ms != ts_last_ms)
                            {
                                /* Verify forward live tick consistent with STM32 HAL_GetTick() within +/-500 ms */
                                int32_t d_ep     = (int32_t)(ep - ts_last_epoch);
                                int32_t d_tx_ms  = (d_ep >= -10L && d_ep <= 10L)
                                                 ? (d_ep * 1000L + (int32_t)ms - (int32_t)ts_last_ms)
                                                 : -1L;
                                int32_t d_mcu_ms = (int32_t)(rx_tick - ts_last_tick);
                                int32_t err_ms   = d_tx_ms - d_mcu_ms;
                                if (err_ms < 0L) err_ms = -err_ms;

                                if (d_tx_ms >= 150L && d_tx_ms <= 3000L && err_ms <= 500L)
                                {
                                    ts_cnt++;
                                }
                                else
                                {
                                    ts_cnt = 1U; /* Paused/stale/jumped -> restart 3-frame lock cleanly */
                                }
                                ts_last_epoch = ep;
                                ts_last_ms    = ms;
                                ts_last_seq   = sq;
                                ts_last_tick  = rx_tick;
                                vf_div        = 0U;
                            }

                            if (ts_cnt >= 3U)
                            {
                                /* Align exit to exact integer-second boundary (~0.5-1.5 s confirmation banner) */
                                uint32_t base_ms = (uint32_t)ms + 125UL;
                                uint32_t rem_ms  = (1000UL - (base_ms % 1000UL)) % 1000UL;
                                uint32_t wait_ms = (rem_ms < 500UL) ? (rem_ms + 1000UL) : rem_ms;
                                uint32_t final_ep = ep + ((base_ms + wait_ms + 500UL) / 1000UL);
                                if (final_ep > C3M1_CLOCK_EPOCH_MAX) final_ep = C3M1_CLOCK_EPOCH_MAX;
                                c3m1_clock_from_epoch(final_ep, time_out);

                                char ts[28];
                                snprintf(ts, sizeof(ts), "%04u-%02u-%02u %02u:%02u:%02u",
                                         (unsigned int)time_out->year, (unsigned int)time_out->month,
                                         (unsigned int)time_out->day,  (unsigned int)time_out->hour,
                                         (unsigned int)time_out->min,  (unsigned int)time_out->sec);
                                fw_upd_draw_msg_box_hdr("OPTICAL TIME SYNC", "TIME SYNC OK! (3/3)", ts, "CLOCK UPDATED", GREEN);
                                uint32_t done_ms = HAL_GetTick() - rx_tick;
                                if (wait_ms > done_ms)
                                {
                                    delay_ms(wait_ms - done_ms);
                                }
                                result = 3U;
                                break;
                            }
                        }
                    }
                }
                else if ((rx_frame.flags & 7U) != C3OPT_TYPE_TIME &&
                         opt_rx_ingest_frame(&st, &rx_frame, st_data, st_par))
                {
                    /* Entire file completed! Decompress if compressed, then validate & rename */
                    f_close(&file);
                    st.file_open = 0U;
                    uint8_t comp_mode = (uint8_t)(st.flags & C3OPT_FLAG_COMP_MASK);
                    if (comp_mode != C3OPT_COMP_NONE)
                    {
                        const char *in_p  = ((st.flags & 7U) == C3OPT_TYPE_LUT) ? OPT_RX_LUT_TMP_PATH : OPT_RX_FW_TMP_PATH;
                        const char *out_p = ((st.flags & 7U) == C3OPT_TYPE_LUT) ? OPT_RX_LUT_OUT_PATH : OPT_RX_FW_OUT_PATH;
                        uint8_t dec_ok = 0U;
                        if (comp_mode == C3OPT_COMP_LZMA || comp_mode == C3OPT_COMP_BCJ_LZMA)
                        {
                            dec_ok = opt_rx_decompress_sd_file(scratch, scratch_sz, in_p, out_p,
                                                               (comp_mode == C3OPT_COMP_BCJ_LZMA) ? 1U : 0U);
                        }
                        else
                        {
                            (void)f_unlink(in_p);
                        }
                        if (!dec_ok)
                        {
                            fw_upd_draw_msg_box("DECOMPRESS ERROR!", "CORRUPT LZMA OR CRC FAIL", "EXISTING FW PRESERVED", RED);
                            delay_ms(1600);
                            break;
                        }
                        *last_act_tick = HAL_GetTick();
                    }
                    if ((st.flags & 7U) == C3OPT_TYPE_LUT)
                    {
                        /* Pre-validate C3F1 size, header, mono weight sum, and CRC-32 BEFORE unlinking any existing LUT */
                        char    dst_path[32] = "0:LUTS/OPTICAL.c3f";
                        uint8_t lut_valid    = 0U;
                        if (f_open(&file, OPT_RX_LUT_TMP_PATH, FA_READ) == FR_OK)
                        {
                            FSIZE_t  fsz         = f_size(&file);
                            uint32_t expected_sz = (fsz == (FSIZE_t)C3M1_C3F_FILE_SIZE ||
                                                    fsz == (FSIZE_t)C3M1_C3F_MONO_FILE_SIZE)
                                                 ? (uint32_t)fsz : 0UL;
                            UINT br = 0U;
                            if (expected_sz > 0UL && expected_sz <= sizeof(s_sd_io_buf) &&
                                f_read(&file, s_sd_io_buf, expected_sz, &br) == FR_OK && br == expected_sz)
                            {
                                c3m1_c3f_hdr_t c3h;
                                uint32_t       file_crc = 0UL;
                                memcpy(&c3h, s_sd_io_buf, sizeof(c3h));
                                memcpy(&file_crc, s_sd_io_buf + (expected_sz - 4UL), 4U);
                                uint32_t calc_crc = C3M1_BL->crc32_update(0UL, s_sd_io_buf, expected_sz - 4UL);
                                if (c3h.magic == C3M1_C3F_MAGIC && c3h.version == C3M1_C3F_VERSION &&
                                    file_crc == calc_crc)
                                {
                                    if (expected_sz == C3M1_C3F_FILE_SIZE && c3h.grid_size == C3M1_LUT_GRID)
                                    {
                                        lut_valid = 1U;
                                    }
                                    else if (expected_sz == C3M1_C3F_MONO_FILE_SIZE &&
                                             c3h.grid_size == C3M1_LUT_MONO_GRID &&
                                             (c3h.flags & C3M1_C3F_FLAG_MONO) != 0U &&
                                             ((uint32_t)c3h.ext.mono.wr + (uint32_t)c3h.ext.mono.wg +
                                              (uint32_t)c3h.ext.mono.wb) == 256UL)
                                    {
                                        lut_valid = 1U;
                                    }
                                }
                                if (lut_valid)
                                {
                                    char nm[9];
                                    uint8_t ni = 0U;
                                    for (uint8_t k = 0U; k < 16U && ni < 8U && c3h.name[k] != '\0'; k++)
                                    {
                                        char ch = c3h.name[k];
                                        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
                                            (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')
                                        {
                                            nm[ni++] = ch;
                                        }
                                    }
                                    if (ni > 0U)
                                    {
                                        nm[ni] = '\0';
                                        snprintf(dst_path, sizeof(dst_path), "0:LUTS/%s.c3f", nm);
                                    }
                                }
                            }
                            f_close(&file);
                        }
                        if (!lut_valid)
                        {
                            (void)f_unlink(OPT_RX_LUT_TMP_PATH);
                            fw_upd_draw_msg_box_hdr("OPTICAL RX", "INVALID C3F RX!", "CORRUPT OR BAD CRC32", "EXISTING LUTS PRESERVED", RED);
                            delay_ms(1600);
                        }
                        else
                        {
                            (void)f_unlink(dst_path);
                            if (f_rename(OPT_RX_LUT_TMP_PATH, dst_path) == FR_OK)
                            {
                                fw_upd_draw_msg_box_hdr("OPTICAL RX", "OPTICAL RX OK!", "SAVED LUT TO:", dst_path, GREEN);
                                delay_ms(1600);
                                result = 2U;
                            }
                            else
                            {
                                (void)f_unlink(OPT_RX_LUT_TMP_PATH);
                                fw_upd_draw_msg_box_hdr("OPTICAL RX", "SD SAVE ERROR!", "COULD NOT RENAME LUT", dst_path, RED);
                                delay_ms(1600);
                            }
                        }
                    }
                    else
                    {
                        /* Pre-validate C3FW header & size BEFORE removing any existing valid firmware package */
                        uint8_t fw_valid = 0U;
                        if (f_open(&file, OPT_RX_FW_TMP_PATH, FA_READ) == FR_OK)
                        {
                            c3m1_fw_pkg_hdr_t pkg_chk;
                            UINT br = 0U;
                            uint64_t tsz = (uint64_t)f_size(&file);
                            if (f_read(&file, &pkg_chk, sizeof(pkg_chk), &br) == FR_OK &&
                                br == sizeof(pkg_chk) &&
                                pkg_chk.magic == C3M1_FW_PKG_MAGIC &&
                                pkg_chk.pkg_version == C3M1_FW_PKG_VERSION &&
                                pkg_chk.target_addr == C3M1_FLASH_APP_BASE &&
                                c3m1_crc32_calc(0UL, (const uint8_t *)&pkg_chk, sizeof(pkg_chk) - 4U) == pkg_chk.hdr_crc32 &&
                                tsz == (uint64_t)sizeof(pkg_chk) + (uint64_t)pkg_chk.payload_size)
                            {
                                fw_valid = 1U;
                            }
                            f_close(&file);
                        }
                        if (!fw_valid)
                        {
                            (void)f_unlink(OPT_RX_FW_TMP_PATH);
                            fw_upd_draw_msg_box("INVALID C3FW RX!", "HEADER OR CRC MISMATCH", "EXISTING FW PRESERVED", RED);
                            delay_ms(1600);
                        }
                        else
                        {
                            (void)f_unlink(C3M1_FW_SD_PATH);
                            if (f_rename(OPT_RX_FW_TMP_PATH, C3M1_FW_SD_PATH) == FR_OK)
                            {
                                result = 1U;
                            }
                            else
                            {
                                (void)f_unlink(OPT_RX_FW_TMP_PATH);
                                fw_upd_draw_msg_box("SD SAVE ERROR!", "COULD NOT RENAME FW", C3M1_FW_SD_PATH, RED);
                                delay_ms(1600);
                            }
                        }
                    }
                    break;
                }
            }
        }

        /* Record non-VF decode/track/ingest duration and latch locked fast-frame timing */
        uint32_t now_ms = HAL_GetTick();
        prof_dec_ms = (uint16_t)(now_ms - t_dec0);
        if (decoded && !did_full_vf)
        {
            lock_vf_ms  = prof_vf_ms;
            lock_dec_ms = prof_dec_ms;
            lock_vs_ms  = prof_vs_ms;
        }
        fps_frames++;
        uint32_t dt_ms  = now_ms - fps_t0;
        if (dt_ms >= 500UL)
        {
            rx_fps_x10 = (uint16_t)(((uint32_t)fps_frames * 10000UL + (dt_ms >> 1)) / dt_ms);
            fps_frames = 0U;
            fps_t0     = now_ms;
        }
    }

    if (st.file_open)
    {
        f_close(&file);
        st.file_open = 0U;
        (void)f_unlink(((st.flags & 7U) == C3OPT_TYPE_LUT) ? OPT_RX_LUT_TMP_PATH : OPT_RX_FW_TMP_PATH);
    }

    /* Restore calibrated BLC target (if active), normal preview exposure, and refreeze AL422B FIFO for menu */
    if (restore_tgt && g_darkcal_valid != 0U)
    {
        darkcal_sync_sensor_tgt();
    }
    raw_apply_preview_exposure(1U);
    __disable_irq();
    OV7725_WEN(0);
    g_vsync_state = 2;
    __enable_irq();

    if (!ctx->woke_from_sleep)
    {
        uint32_t tr = HAL_GetTick();
        while (key_any_top_button_pressed() && (HAL_GetTick() - tr) < 500UL)
        {
            delay_ms(10);
        }
        key_init_state();
    }
    *last_act_tick = HAL_GetTick();
    return result;
}

static uint8_t opt_rx_time_sync_cb(c3m1_datetime_t *dt_out, uint32_t *last_act_tick)
{
    c3m1_menu_ctx_t tmp_ctx;
    memset(&tmp_ctx, 0, sizeof(tmp_ctx));
    uint8_t rc = opt_rx_run_modal(&tmp_ctx, 0U, last_act_tick, dt_out);
    if (tmp_ctx.woke_from_sleep)
    {
        return 2U;
    }
    return (rc == 3U) ? 1U : 0U;
}

static void fw_upd_wait_back(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    /* Wait on NO FILE / INVALID FILE screen until ASA or SHOT returns to menu */
    *last_act_tick = HAL_GetTick();
    for (;;)
    {
        if (had_sd && !sd_card_is_present())
        {
            ctx->sd_removed_in_menu = 1U;
            return;
        }
        if (c3m1_power_service_modal(last_act_tick))
        {
            ctx->woke_from_sleep = 1U;
            return;
        }
        uint8_t evts = key_poll_events();
        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            *last_act_tick = HAL_GetTick();
        }
        if (evts & (BTN_EVT_ISO | BTN_EVT_ISO_LONG | BTN_EVT_SHOT))
        {
            return;
        }
        delay_ms(10);
    }
}

static void __attribute__((noinline)) fw_update_run_modal(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    uint32_t t0 = HAL_GetTick();
    while (key_any_top_button_pressed() && (HAL_GetTick() - t0) < 400UL)
    {
        delay_ms(10);
    }
    key_init_state();

    if (!ctx->sd_ready || !sd_card_is_present())
    {
        fw_upd_draw_msg_box("NO SD CARD!", "INSERT SD CARD WITH", "/CAYE_FW/c3m1_app.c3fw", RED);
        delay_ms(1500);
        *last_act_tick = HAL_GetTick();
        return;
    }

    g_bat_mv = adc_battery_get_mv();
    if (g_bat_mv >= BAT_PRESENT_MIN_MV && g_bat_mv < C3M1_FW_MIN_BAT_MV)
    {
        char bmsg[32];
        snprintf(bmsg, sizeof(bmsg), "CURRENT: %u.%02uV (NEED >= 3.45V)",
                 (unsigned int)(g_bat_mv / 1000U), (unsigned int)((g_bat_mv % 1000U) / 10U));
        fw_upd_draw_msg_box("LOW BATTERY!", bmsg, "CHARGE BATTERY BEFORE UPDATE", RED);
        delay_ms(1600);
        *last_act_tick = HAL_GetTick();
        return;
    }

    FRESULT fr = f_open(&file, C3M1_FW_SD_PATH, FA_READ);
    if (fr != FR_OK)
    {
        fw_upd_draw_msg_box("NO UPDATE FILE", "PUT PACKAGE AT:", "/CAYE_FW/c3m1_app.c3fw", ORANGE);
        lcd_fill(0U, 218U, 319U, 239U, BLACK);
        lcd_draw_hline(0U, 218U, 320U, 0x4208U);
        g_back_color = BLACK;
        lcd_show_string(124U, 223U, 80U, 12U, 12U, "[ASA] BACK", CYAN);
        fw_upd_wait_back(ctx, had_sd, last_act_tick);
        return;
    }

    c3m1_fw_pkg_hdr_t pkg;
    UINT br = 0U;
    uint64_t fsz = (uint64_t)f_size(&file);
    fr = f_read(&file, &pkg, sizeof(pkg), &br);
    f_close(&file);

    uint8_t hdr_ok = 0U;
    const char *err_sub = "CORRUPT HEADER OR SIZE";
    if (fr == FR_OK && br == sizeof(pkg) &&
        pkg.magic == C3M1_FW_PKG_MAGIC &&
        pkg.pkg_version == C3M1_FW_PKG_VERSION &&
        pkg.target_addr == C3M1_FLASH_APP_BASE &&
        c3m1_crc32_calc(0UL, (const uint8_t *)&pkg, sizeof(pkg) - 4U) == pkg.hdr_crc32)
    {
        if (pkg.min_bl_abi_major != C3M1_BL->abi_major || pkg.min_bl_abi_minor > C3M1_BL->abi_minor)
        {
            err_sub = "BOOTLOADER TOO OLD";
        }
        else if (pkg.payload_size >= (C3M1_APP_HDR_OFFSET + sizeof(c3m1_app_hdr_t)) &&
                 pkg.payload_size <= C3M1_FLASH_APP_SIZE &&
                 (pkg.payload_size & 3UL) == 0UL &&
                 fsz == (uint64_t)sizeof(pkg) + (uint64_t)pkg.payload_size)
        {
            hdr_ok = 1U;
        }
    }

    if (!hdr_ok)
    {
        fw_upd_draw_msg_box("INVALID FW FILE", err_sub, "RE-DOWNLOAD & COPY AGAIN", RED);
        lcd_fill(0U, 218U, 319U, 239U, BLACK);
        lcd_draw_hline(0U, 218U, 320U, 0x4208U);
        g_back_color = BLACK;
        lcd_show_string(124U, 223U, 80U, 12U, 12U, "[ASA] BACK", CYAN);
        fw_upd_wait_back(ctx, had_sd, last_act_tick);
        return;
    }

    char pkg_ver[16];
    char pkg_hash[16];
    memcpy(pkg_ver, pkg.fw_version, sizeof(pkg_ver) - 1U);
    pkg_ver[sizeof(pkg_ver) - 1U] = '\0';
    memcpy(pkg_hash, pkg.git_hash, sizeof(pkg_hash) - 1U);
    pkg_hash[sizeof(pkg_hash) - 1U] = '\0';

    /* Confirmation screen */
    lcd_fill(0U, 0U, 319U, 23U, 0x0128U);
    g_back_color = 0x0128U;
    lcd_show_string(10U, 4U, 200U, 16U, 16U, "FIRMWARE UPDATE", WHITE);
    lcd_fill(0U, 24U, 319U, 239U, BLACK);
    g_back_color = BLACK;

    char line[48];
    snprintf(line, sizeof(line), "CURRENT: %s (%s)", FW_VERSION_STR, FW_GIT_HASH_STR);
    lcd_show_string(14U, 40U, 296U, 16U, 16U, line, GRAY);

    snprintf(line, sizeof(line), "PACKAGE: %s (%s)", pkg_ver, pkg_hash);
    lcd_show_string(14U, 66U, 296U, 16U, 16U, line, GREEN);

    if (g_bat_mv < BAT_PRESENT_MIN_MV)
    {
        snprintf(line, sizeof(line), "SIZE   : %lu KB  BAT: USB/SWD",
                 (unsigned long)((pkg.payload_size + 1023UL) / 1024UL));
    }
    else
    {
        snprintf(line, sizeof(line), "SIZE   : %lu KB  BAT: %u.%02uV",
                 (unsigned long)((pkg.payload_size + 1023UL) / 1024UL),
                 (unsigned int)(g_bat_mv / 1000U), (unsigned int)((g_bat_mv % 1000U) / 10U));
    }
    lcd_show_string(14U, 92U, 296U, 16U, 16U, line, WHITE);

    lcd_draw_hline(12U, 122U, 296U, 0x4208U);
    lcd_show_string(14U, 134U, 296U, 16U, 16U, "DO NOT POWER OFF!", YELLOW);
    lcd_show_string(14U, 158U, 296U, 12U, 12U, "Shutter count & photos are preserved.", GRAY);

    lcd_fill(0U, 218U, 319U, 239U, BLACK);
    lcd_draw_hline(0U, 218U, 320U, 0x4208U);
    lcd_show_string(28U, 223U, 270U, 12U, 12U, "[SHOT] START UPDATE    [ASA] CANCEL", CYAN);

    *last_act_tick = HAL_GetTick();
    for (;;)
    {
        if (had_sd && !sd_card_is_present())
        {
            ctx->sd_removed_in_menu = 1U;
            return;
        }
        if (c3m1_power_service_modal(last_act_tick))
        {
            ctx->woke_from_sleep = 1U;
            return;
        }
        uint8_t evts = key_poll_events();
        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            *last_act_tick = HAL_GetTick();
        }
        if (evts & (BTN_EVT_ISO | BTN_EVT_ISO_LONG))
        {
            return;
        }
        if (evts & BTN_EVT_SHOT)
        {
            fw_upd_draw_msg_box("REBOOTING...", "HANDING OFF TO BOOTLOADER", "DO NOT REMOVE SD OR POWER", CYAN);
            if (!battery_is_cutoff_low())
            {
                (void)c3m1_cfg_save(&g_cfg);
            }
            f_mount(NULL, "0:", 0);
            delay_ms(200);
            c3m1_app_reboot_to_sd_update();
        }
        delay_ms(10);
    }
}
#endif /* C3M1_APP_BUILD */

/* ======================== Main Entry ======================== */
int main(void)
{
    uint32_t last_bat_tick    = 0;
    uint32_t last_sd_tick     = 0;
    uint8_t  low_bat_sleep_cnt = 0;

#if defined(C3M1_APP_BUILD)
    /* Validate C3BL ABI before HAL_Init enables SysTick -> HAL_IncTick -> C3M1_BL->systick_isr */
    c3m1_app_check_bl_abi();
#endif
    HAL_Init();
    SystemClock_Config();
    delay_init(72);
#if defined(C3M1_APP_BUILD)
    c3m1_app_init_bl_bridge();
#endif
    c3m1_rtt_init();

    MX_GPIO_Init();
    MX_FSMC_Init();
#if C3M1_DEBUG_LOG
    MX_USART1_UART_Init();
#endif
    MX_ADC1_Init();
    MX_TIM6_Init();
    MX_FATFS_Init();

    C3M1_LOG("C3M1 Firmware %s (%s) Boot\r\n", FW_VERSION_STR, FW_GIT_HASH_STR);

    c3m1_cfg_set_defaults(&g_cfg);
    cfg_apply_to_runtime();

    lcd_init();
    lcd_dma_init();

    g_bat_mv = adc_battery_get_mv();
    if (g_bat_mv >= BAT_PRESENT_MIN_MV && g_bat_mv < BAT_SLEEP_MV)
    {
        if (camera_enter_low_bat_sleep(g_bat_mv))
        {
            camera_enter_sleep_ex(1U, 1U);
        }
        g_bat_mv = adc_battery_get_mv();
    }

    uint32_t boot_t0 = boot_anim_start();

    shutter_count_load();

    C3M1_LOG("BAT: %umV (%u%%) NUM:%u (%s)\r\n",
           (unsigned int)g_bat_mv, (unsigned int)adc_battery_get_percent(),
           (unsigned int)ShutterCount,
           (shutter_cnt_get_mode() != 0U) ? "WL" : "STOCK");

    uint8_t sd_ok = sd_try_mount();

    key_init_state();
    g_dial_pos = camera_sync_dial_on_resume();

    /* Probe & initialize OV7725 directly into 644x480 GRBG RAW mode (single reset, zero YUV overhead) */
    uint8_t cmos_err = ov7725_RAW_init();
    if (cmos_err == 0U)
    {
        g_cmos_inited = 1U;
        if (g_darkcal_valid != 0U)
        {
            ov7725_set_blc_target(g_darkcal.tgt_reg);
        }
        C3M1_LOG("CMOS_Init_Successfully\r\n");
    }
    else
    {
        C3M1_LOG("CMOS_Init_Failed (%u)\r\n", (unsigned int)cmos_err);
    }
    raw_preview_rebuild_luts(g_wb_r_q8, g_wb_b_q8, g_preview_boost_q8, 1U, 500U, 16U);
    raw_apply_preview_exposure(1U);
    g_exposure_dirty_frames = 2U; /* Guard instant post-boot capture while tS:REG settles */

    boot_anim_finish(boot_t0);

    if (cmos_err != 0U)
    {
        osd_show_toast("SENSOR ERR!", RED, 1500);
        delay_ms(1500);
        g_toast_until = 0;
        lcd_clear(BLACK);
    }

    if (!sd_ok)
    {
        osd_show_toast("NO SD CARD!", RED, 1200);
        delay_ms(1200);
        g_toast_until = 0;
        lcd_clear(BLACK);
    }

    uint32_t seed_epoch = (g_sd_ready && g_cfg.saved_epoch != 0UL)
                        ? g_cfg.saved_epoch
                        : c3m1_clock_get_build_epoch();
    if (!g_clock_valid)
    {
        c3m1_clock_set_epoch(seed_epoch);
    }

    uint8_t woke_in_boot_clock = 0U;
    if (g_cfg.boot_clock)
    {
        __disable_irq();
        OV7725_WEN(0);
        g_vsync_state = 2;
        __enable_irq();

        c3m1_datetime_t dt;
        c3m1_clock_from_epoch(seed_epoch, &dt);
#if defined(C3M1_APP_BUILD)
        c3m1_opt_time_sync_fn opt_sync_cb = opt_rx_time_sync_cb;
#else
        c3m1_opt_time_sync_fn opt_sync_cb = NULL;
#endif
        if (c3m1_menu_set_clock_ui(&dt, g_cfg.language, opt_sync_cb))
        {
            c3m1_clock_set_datetime(&dt);
            g_clock_valid = 1U;

            g_dial_pos = camera_sync_dial_on_resume();
            if (g_sd_ready && sd_card_is_present() && !battery_is_cutoff_low())
            {
                g_cfg_save_due = 0U;
                c3m1_cfg_save(&g_cfg);
            }
            raw_apply_preview_exposure(1U);
        }
        else
        {
            /* Exited via sleep wake: preserve sleep-elapsed clock and fresh post-wake viewfinder */
            woke_in_boot_clock = 1U;
            if (g_sd_ready && g_cfg.saved_epoch != 0UL)
            {
                g_clock_valid = 1U;
            }
        }
    }
    else if (g_sd_ready && g_cfg.saved_epoch != 0UL)
    {
        g_clock_valid = 1U;
    }

    vsync_reset_idle();
    if (!woke_in_boot_clock)
    {
        osd_draw_bar(NULL, WHITE);
    }
    g_last_activity_tick = HAL_GetTick();

    while (1)
    {
        uint32_t now = HAL_GetTick();

        /* 1. Poll top-board buttons FIRST so BTN_EVT_SHOT can grab an already-latched frame at 0ms lag */
        uint8_t evts = (uint8_t)(g_pending_btn_evts | key_poll_events());
        g_pending_btn_evts = BTN_EVT_NONE;
        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            g_last_activity_tick = now;
        }

        if (evts & BTN_EVT_4X_LONG)
        {
            camera_open_menu();
            g_last_activity_tick = HAL_GetTick();
            continue;
        }

        if (evts & BTN_EVT_ISO_LONG)
        {
            camera_enter_sleep();
            g_last_activity_tick = HAL_GetTick();
            last_bat_tick = g_last_activity_tick;
            last_sd_tick  = g_last_activity_tick;
            continue;
        }

        if (evts & BTN_EVT_FILM_LONG)
        {
            camera_open_playback();
            g_last_activity_tick = HAL_GetTick();
            continue;
        }

        if (evts & BTN_EVT_ISO)
        {
            if (g_cfg.exp_mode == C3M1_EXP_P || g_cfg.exp_mode == C3M1_EXP_S)
            {
                osd_show_toast((g_cfg.exp_mode == C3M1_EXP_P) ? "P: AUTO ISO" : "S: AUTO ISO", CYAN, 900);
                g_osd_dirty = 1;
            }
            else
            {
                uint8_t prev_iso = g_iso_idx;
                uint8_t next_iso;
                if (g_cfg.exp_mode == C3M1_EXP_M)
                {
                    next_iso = (g_iso_idx >= 1U && g_iso_idx < (OV7725_ISO_COUNT - 1U))
                             ? (uint8_t)(g_iso_idx + 1U) : 1U;
                    g_cfg.man_iso_idx = next_iso;
                }
                else
                {
                    next_iso = (uint8_t)((g_iso_idx + 1U) % OV7725_ISO_COUNT);
                    g_cfg.iso_idx = next_iso;
                }
                g_iso_idx = next_iso;
                if (g_sd_ready)
                {
                    g_cfg_save_due = now + CFG_SAVE_DEBOUNCE_MS;
                    if (g_cfg_save_due == 0U) g_cfg_save_due = 1U;
                }
                ae_seed_on_mode_transition(g_dial_pos, prev_iso);
                g_last_auto_s_label[0] = '\0';
                g_last_auto_i_label[0] = '\0';
                g_pending_ae_apply = 0U;
                raw_apply_preview_exposure(1U);
                g_osd_dirty = 1;
            }
        }

        if (evts & BTN_EVT_4X)
        {
            /* Instant 1:1 center 320x220 crop toggle: zero SCCB writes, zero dropped frames */
            g_zoom_4x = g_zoom_4x ? 0U : 1U;
            vf_microprism_reset();
            g_osd_dirty = 1;
        }

        if (evts & BTN_EVT_FILM)
        {
            g_shutter_cocked = 1;
            g_osd_dirty = 1;
        }

        if (evts & BTN_EVT_SHOT)
        {
            camera_take_photo();
            g_last_activity_tick = HAL_GetTick();
        }

        /* 2. Poll 16-position BCD dial (P: +/-1/3 EV comp; A: full 0..15; S/M: manual 0..14) */
        uint8_t ev_changed = 0U;
        uint8_t dial_now = camera_poll_dial_pos(now, &ev_changed);
        if (ev_changed)
        {
            char ev_msg[16];
            g_last_activity_tick = now;
            snprintf(ev_msg, sizeof(ev_msg), "EV %s", c3m1_cfg_ev_comp_label(g_cfg.ev_comp));
            osd_show_toast(ev_msg, CYAN, 250);
            g_osd_dirty = 1;
        }
        if (dial_now != g_dial_pos)
        {
            g_last_activity_tick = now;
            uint8_t prev_dial = g_dial_pos;
            g_dial_pos = dial_now;
            ae_seed_on_mode_transition(prev_dial, g_iso_idx);
            g_last_auto_s_label[0] = '\0';
            g_last_auto_i_label[0] = '\0';
            g_pending_ae_apply = 0U;
            raw_apply_preview_exposure(1U);
            g_osd_dirty = 1;
        }

        /* 3. Apply any pending AE register update atomically inside VBLANK (right after VSYNC) */
        if (g_pending_ae_apply && g_vsync_state == 1)
        {
            g_pending_ae_apply = 0U;
            raw_apply_preview_exposure(0U);
        }

        /* 4. Stream Always-RAW live viewfinder frame (real-time GRBG LUT demosaic) */
        ov7725_camera_refresh();

        /* 4b. Debounced persist of last ISO mode to 0:CAYE_CFG/c3m1.cfg */
        if (g_cfg_save_due != 0U && (int32_t)(now - g_cfg_save_due) >= 0)
        {
            g_cfg_save_due = 0U;
            if (g_sd_ready && sd_card_is_present() && !battery_is_cutoff_low())
            {
                c3m1_cfg_save(&g_cfg);
            }
        }

        /* 5. Periodic SD card hot-plug detection (clean DeInit on removal, debounced remount on insert) */
        if ((now - last_sd_tick) >= SD_POLL_INTERVAL_MS)
        {
            last_sd_tick = now;
            uint8_t present = sd_card_is_present();
            if (present != g_sd_last_pin)
            {
                if (present)
                {
                    delay_ms(150); /* Allow mechanical contacts & card VCC capacitor to settle */
                    if (sd_card_is_present())
                    {
                        /* Freeze FIFO recording cleanly while SDIO mounts & loads config */
                        __disable_irq();
                        OV7725_WEN(0);
                        g_vsync_state = 2;
                        __enable_irq();

                        uint8_t prev_dial = g_dial_pos;
                        uint8_t prev_iso  = g_iso_idx;
                        uint8_t mounted = sd_try_mount();
                        vsync_reset_idle();

                        if (mounted)
                        {
                            g_dial_pos = camera_sync_dial_on_resume();
                            ae_seed_on_mode_transition(prev_dial, prev_iso);
                            g_pending_ae_apply = 0U;
                            raw_apply_preview_exposure(1U);
                            osd_show_toast("SD CARD READY", GREEN, 800);
                        }
                        else
                        {
                            osd_show_toast("CARD ERROR!", RED, TOAST_DURATION_MS);
                        }
                    }
                }
                else
                {
                    f_mount(NULL, "0:", 0);
                    MX_SDIO_SD_DeInit();
                    g_sd_ready = 0;
                    g_sd_last_pin = 0;
                    g_sd_free_kb = 0UL;
                    g_cfg_save_due = 0;
                    darkcal_clear_to_default();
                    raw_apply_preview_exposure(1U);
                    osd_show_toast("SD REMOVED", ORANGE, 800);
                    C3M1_LOG("SD card removed\r\n");
                }
                g_osd_dirty = 1;
                g_last_activity_tick = HAL_GetTick();
            }
        }

        /* 6. Periodic VREFINT-calibrated battery voltage sampling (20mV hysteresis) */
        if ((now - last_bat_tick) >= BAT_POLL_INTERVAL_MS)
        {
            last_bat_tick = now;
            uint16_t mv = adc_battery_get_mv();
            int32_t diff = (int32_t)mv - (int32_t)g_bat_mv;
            if (diff < 0) diff = -diff;
            if (diff >= 20)
            {
                g_bat_mv = mv;
                g_osd_dirty = 1;
            }
            if (mv >= BAT_PRESENT_MIN_MV && mv < BAT_SLEEP_MV)
            {
                low_bat_sleep_cnt++;
                if (low_bat_sleep_cnt >= 2U)
                {
                    g_bat_mv = mv;
                    if (camera_enter_low_bat_sleep(mv))
                    {
                        camera_enter_sleep_ex(1U, 0U);
                    }
                    low_bat_sleep_cnt    = 0U;
                    g_last_activity_tick = HAL_GetTick();
                    last_bat_tick        = g_last_activity_tick;
                    last_sd_tick         = g_last_activity_tick;
                }
            }
            else
            {
                low_bat_sleep_cnt = 0U;
            }
        }

        /* 7. Refresh inline translucent HUD buffer whenever state changes (composited next DMA frame) */
        if (g_osd_dirty)
        {
            osd_rebuild_bar_buf(NULL, WHITE);
        }

        /* 8. Auto-sleep on sustained inactivity (breathing LED1, short-press ASA to wake) */
        uint32_t sleep_ms = c3m1_cfg_auto_sleep_ms(&g_cfg);
        if (sleep_ms > 0UL && (uint32_t)(HAL_GetTick() - g_last_activity_tick) >= sleep_ms)
        {
            camera_enter_sleep();
            g_last_activity_tick = HAL_GetTick();
            last_bat_tick = g_last_activity_tick;
            last_sd_tick  = g_last_activity_tick;
        }
    }
}

void SystemClock_Config(void)
{
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

    RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    RCC_OscInitStruct.HSEState = RCC_HSE_ON;
    RCC_OscInitStruct.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
    RCC_OscInitStruct.HSIState = RCC_HSI_ON;
    RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
    RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    RCC_OscInitStruct.PLL.PLLMUL = RCC_PLL_MUL9;
    if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
    {
        Error_Handler();
    }

    RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK
                                | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

    if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK)
    {
        Error_Handler();
    }
}

void Error_Handler(void)
{
    __disable_irq();
    while (1)
    {
    }
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
    (void)file;
    (void)line;
}
#endif
