/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        menu.c
 * @brief       4-language camera menu UI for C3M1 (320x240 ST7789V3: EN / zh-CN / zh-HK / ja).
 *              Navigation: 16-pos BCD dial (+/- wrap), SHOT=select/cycle, ASA=back/exit.
 */

#include <stdio.h>
#include <string.h>

#include "menu.h"
#include "c3m1_i18n.h"
#include "c3m1_lut.h"
#include "c3m1_ui_text.h"
#include "main.h"
#include "adc.h"
#include "fw_version.h"
#include "sdio.h"
#if defined(C3M1_APP_BUILD)
#include "c3m1_bl_api.h"
#endif
#include "../../BSP/KEY/key.h"
#include "../../BSP/LCD/lcd.h"
#include "../../SYSTEM/delay/delay.h"

/* RGB565 theme colors */
#define MENU_COL_HEADER_BG   0x0128U  /* Deep navy */
#define MENU_COL_SEL_BG      0x194AU  /* Highlight steel-blue */
#define MENU_COL_DIVIDER     0x4208U  /* Subtle dark gray */
#define MENU_COL_DIM         0x9CD3U  /* Muted light gray */

#define MENU_VISIBLE_ROWS    7U
#define MENU_ROW_Y0          28U
#define MENU_ROW_STEP        26U
#define MENU_ROW_H           24U

enum
{
    MITEM_EXP_MODE = 0,
    MITEM_COLOR_MODE,
    MITEM_SD_LUT,
    MITEM_LUT_STRENGTH,
    MITEM_DRIVE_MODE,
    MITEM_SAVE_MODE,
    MITEM_SHUTTER_DIAL,
    MITEM_HDR_MODE,
    MITEM_JSR_MODE,
    MITEM_WB_MODE,
    MITEM_EV_COMP,
    MITEM_METER_MODE,
    MITEM_MAX_ISO,
    MITEM_MIN_SHT,
    MITEM_LENS_PROFILE,
    MITEM_LENS_FOCAL,
    MITEM_LENS_APERTURE,
    MITEM_LENS_DIST,
    MITEM_LENS_VIG,
    MITEM_LENS_CENTER,
    MITEM_INCAM_DIST,
    MITEM_HIGH_ISO_NR,
    MITEM_ANTI_ALIAS,
    MITEM_FLICKER,
    MITEM_DARK_CAL,
    MITEM_FOCUS_AID,
    MITEM_PEAK_COLOR,
    MITEM_HISTOGRAM,
    MITEM_GRID,
    MITEM_LUT_PREVIEW,
    MITEM_LANGUAGE,
    MITEM_BAT_DISP,
    MITEM_FILM_LEVER,
    MITEM_AUTO_SLEEP,
    MITEM_BOOT_CLOCK,
    MITEM_PB_SKIP_BRK,
    MITEM_DEL_HDR_BRK,
    MITEM_FORMAT_SD,
    MITEM_CNT_FORMAT,
    MITEM_DEBUG_INFO,
    MITEM_SD_INFO,
#if defined(C3M1_APP_BUILD)
    MITEM_FW_UPDATE,
#endif
    MITEM_SWD_LINK,
    MITEM_SUB_HDR,
    MITEM_SUB_COLOR,
    MITEM_SUB_ISO,
    MITEM_SUB_LENS,
    MITEM_SUB_ASSIST,
    MITEM_SUB_CONTROL,
    MITEM_SUB_CAMERA,
    MITEM_EXIT,
    MITEM_COUNT
};

_Static_assert(STR_COUNT <= 255U, "c3m1_str_id_t must fit in uint8_t");

static const uint8_t s_item_str_ids[MITEM_COUNT] = {
    STR_ITEM_EXP_MODE,
    STR_ITEM_COLOR_MODE,
    STR_ITEM_SD_LUT,
    STR_ITEM_LUT_STRENGTH,
    STR_ITEM_DRIVE_MODE,
    STR_ITEM_SAVE_MODE,
    STR_ITEM_SHUTTER_DIAL,
    STR_ITEM_HDR_MODE,
    STR_ITEM_JSR_MODE,
    STR_ITEM_WB_MODE,
    STR_ITEM_EV_COMP,
    STR_ITEM_METER_MODE,
    STR_ITEM_MAX_ISO,
    STR_ITEM_MIN_SHT,
    STR_ITEM_LENS_PROFILE,
    STR_ITEM_LENS_FOCAL,
    STR_ITEM_LENS_APERTURE,
    STR_ITEM_LENS_DIST,
    STR_ITEM_LENS_VIG,
    STR_ITEM_LENS_CENTER,
    STR_ITEM_INCAM_DIST,
    STR_ITEM_HIGH_ISO_NR,
    STR_ITEM_ANTI_ALIAS,
    STR_ITEM_FLICKER,
    STR_ITEM_DARK_CAL,
    STR_ITEM_FOCUS_AID,
    STR_ITEM_PEAK_COLOR,
    STR_ITEM_HISTOGRAM,
    STR_ITEM_GRID,
    STR_ITEM_LUT_PREVIEW,
    STR_ITEM_LANGUAGE,
    STR_ITEM_BAT_DISP,
    STR_ITEM_FILM_LEVER,
    STR_ITEM_AUTO_SLEEP,
    STR_ITEM_BOOT_CLOCK,
    STR_ITEM_PB_SKIP_BRK,
    STR_ITEM_DEL_HDR_BRK,
    STR_ITEM_FORMAT_SD,
    STR_ITEM_CNT_FORMAT,
    STR_ITEM_DEBUG_INFO,
    STR_ITEM_SD_INFO,
#if defined(C3M1_APP_BUILD)
    STR_ITEM_FW_UPDATE,
#endif
    STR_ITEM_SWD_LINK,
    STR_ITEM_SUB_HDR,
    STR_ITEM_SUB_COLOR,
    STR_ITEM_SUB_ISO,
    STR_ITEM_SUB_LENS,
    STR_ITEM_SUB_ASSIST,
    STR_ITEM_SUB_CONTROL,
    STR_ITEM_SUB_CAMERA,
    STR_ITEM_EXIT,
};

enum
{
    MPAGE_MAIN = 0,
    MPAGE_HDR,
    MPAGE_COLOR,
    MPAGE_ISO,
    MPAGE_LENS,
    MPAGE_ASSIST,
    MPAGE_CONTROL,
    MPAGE_CAMERA,
    MPAGE_COUNT
};

typedef struct
{
    uint8_t        title_id;
    const uint8_t *items;
    uint8_t        count;
} menu_page_t;

static const uint8_t s_page_main_items[] = {
    MITEM_EXP_MODE,
    MITEM_DRIVE_MODE,
    MITEM_SUB_HDR,
    MITEM_SAVE_MODE,
    MITEM_SUB_COLOR,
    MITEM_WB_MODE,
    MITEM_EV_COMP,
    MITEM_METER_MODE,
    MITEM_SUB_ISO,
    MITEM_ANTI_ALIAS,
    MITEM_SUB_LENS,
    MITEM_SUB_ASSIST,
    MITEM_SUB_CONTROL,
    MITEM_SUB_CAMERA,
    MITEM_EXIT,
};

static const uint8_t s_page_hdr_items[] = {
    MITEM_HDR_MODE,
    MITEM_JSR_MODE,
    MITEM_PB_SKIP_BRK,
    MITEM_DEL_HDR_BRK,
};

static const uint8_t s_page_color_items[] = {
    MITEM_COLOR_MODE,
    MITEM_SD_LUT,
    MITEM_LUT_STRENGTH,
};

static const uint8_t s_page_iso_items[] = {
    MITEM_MAX_ISO,
    MITEM_MIN_SHT,
    MITEM_HIGH_ISO_NR,
};

static const uint8_t s_page_lens_items[] = {
    MITEM_LENS_PROFILE,
    MITEM_LENS_FOCAL,
    MITEM_LENS_APERTURE,
    MITEM_LENS_DIST,
    MITEM_LENS_VIG,
    MITEM_LENS_CENTER,
    MITEM_INCAM_DIST,
};

static const uint8_t s_page_assist_items[] = {
    MITEM_FOCUS_AID,
    MITEM_PEAK_COLOR,
    MITEM_HISTOGRAM,
    MITEM_GRID,
    MITEM_LUT_PREVIEW,
};

static const uint8_t s_page_control_items[] = {
    MITEM_SHUTTER_DIAL,
    MITEM_FILM_LEVER,
};

static const uint8_t s_page_camera_items[] = {
    MITEM_LANGUAGE,
    MITEM_BAT_DISP,
    MITEM_AUTO_SLEEP,
    MITEM_BOOT_CLOCK,
    MITEM_FLICKER,
    MITEM_DARK_CAL,
    MITEM_CNT_FORMAT,
    MITEM_SWD_LINK,
#if defined(C3M1_APP_BUILD)
    MITEM_FW_UPDATE,
#endif
    MITEM_FORMAT_SD,
    MITEM_SD_INFO,
    MITEM_DEBUG_INFO,
};

#define MENU_ARR_LEN(a) ((uint8_t)(sizeof(a) / sizeof((a)[0])))

static const menu_page_t s_pages[MPAGE_COUNT] = {
    { STR_TITLE_MAIN,    s_page_main_items,    MENU_ARR_LEN(s_page_main_items)    },
    { STR_TITLE_HDR,     s_page_hdr_items,     MENU_ARR_LEN(s_page_hdr_items)     },
    { STR_TITLE_COLOR,   s_page_color_items,   MENU_ARR_LEN(s_page_color_items)   },
    { STR_TITLE_ISO,     s_page_iso_items,     MENU_ARR_LEN(s_page_iso_items)     },
    { STR_TITLE_LENS,    s_page_lens_items,    MENU_ARR_LEN(s_page_lens_items)    },
    { STR_TITLE_ASSIST,  s_page_assist_items,  MENU_ARR_LEN(s_page_assist_items)  },
    { STR_TITLE_CONTROL, s_page_control_items, MENU_ARR_LEN(s_page_control_items) },
    { STR_TITLE_CAMERA,  s_page_camera_items,  MENU_ARR_LEN(s_page_camera_items)  },
};

static const char *const s_exp_mode_vals[C3M1_EXP_MODE_COUNT]       = { "P", "A", "S", "M" };
static const char *const s_lut_str_vals[C3M1_LUT_STRENGTH_COUNT]    = { "100%", "75%", "50%", "25%" };

typedef struct
{
    char    files[C3M1_LUT_SCAN_MAX][C3M1_LUT_NAME_MAX];
    uint8_t count;
} menu_lut_cache_t;

static int menu_strcasecmp_ascii(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0')
    {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'a' && ca <= 'z') ca = (unsigned char)(ca - 32U);
        if (cb >= 'a' && cb <= 'z') cb = (unsigned char)(cb - 32U);
        if (ca != cb) return (int)ca - (int)cb;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
static const char *const s_save_mode_vals[C3M1_SAVE_MODE_COUNT]     = { "DNG", "DNG+JPG", "JPG" };
static const char *const s_hdr_mode_vals[C3M1_HDR_MODE_COUNT]       = { "", "12B 2F", "14B 3F", "16B 4F" };
static const char *const s_jsr_mode_vals[C3M1_JSR_MODE_COUNT]       = { "", "7F", "14F", "30F" };
static const char *const s_wb_mode_vals[C3M1_WB_MODE_COUNT]         = { "", "3200K", "5500K", "6500K" };
static const char *const s_max_iso_vals[C3M1_MAX_ISO_COUNT]         = { "400", "800", "1600", "3200" };
static const char *const s_min_sht_vals[C3M1_MIN_SHT_COUNT]         = { "1/100", "1/50", "1/25", "1/15", "1/8" };
static const char *const s_flicker_vals[C3M1_FLICKER_COUNT]         = { "50HZ", "60HZ", "" };

static const uint8_t s_color_mode_ids[C3M1_COLOR_MODE_COUNT]        = { STR_VAL_COLOR, STR_VAL_BW, STR_VAL_BW_HC, STR_VAL_BW_RED, STR_VAL_CANDY, STR_VAL_CANDY2, STR_VAL_CLEAR };
static const uint8_t s_color_mode_order[C3M1_COLOR_MODE_COUNT]      = { C3M1_COLOR_COLOR, C3M1_COLOR_CANDY, C3M1_COLOR_CANDY2, C3M1_COLOR_CLEAR, C3M1_COLOR_BW, C3M1_COLOR_BW_HI, C3M1_COLOR_BW_RED };
static const uint8_t s_drive_mode_ids[C3M1_DRIVE_MODE_COUNT]        = { STR_VAL_SINGLE, STR_VAL_BURST, STR_VAL_AEB_3F };
static const uint8_t s_dial_mode_ids[C3M1_DIAL_MODE_COUNT]          = { STR_VAL_DIAL_MARKED, STR_VAL_DIAL_RELATIVE };
static const uint8_t s_meter_mode_ids[C3M1_METER_MODE_COUNT]        = { STR_VAL_METER_STD, STR_VAL_METER_CENTER, STR_VAL_METER_HIGHLIGHT };
static const uint8_t s_focus_aid_ids[C3M1_FOCUS_AID_COUNT]            = { STR_VAL_FOCUS_PEAKING, STR_VAL_FOCUS_PRISM_S, STR_VAL_FOCUS_PRISM_L, STR_VAL_OFF };
static const uint8_t s_peak_col_ids[C3M1_PEAK_COLOR_COUNT]          = { STR_VAL_PEAK_RED, STR_VAL_PEAK_YELLOW, STR_VAL_PEAK_WHITE, STR_VAL_PEAK_BLUE };
static const uint8_t s_on_off_ids[2]                                = { STR_VAL_OFF, STR_VAL_ON };
static const uint8_t s_bat_disp_ids[C3M1_BAT_DISP_COUNT]            = { STR_VAL_BAT_VOLTAGE, STR_VAL_BAT_PERCENT };
static const uint8_t s_auto_sleep_ids[C3M1_AUTO_SLEEP_COUNT]        = { STR_VAL_MIN_5, STR_VAL_MIN_10, STR_VAL_MIN_15, STR_VAL_MIN_20, STR_VAL_MIN_25, STR_VAL_OFF };
static const uint8_t s_cnt_fmt_ids[2]                               = { STR_VAL_CNT_STOCK, STR_VAL_CNT_WL };

static inline uint8_t menu_lang(const c3m1_menu_ctx_t *ctx)
{
    uint8_t l = (ctx != NULL && ctx->cfg != NULL) ? ctx->cfg->language : C3M1_LANG_EN;
    return (l < C3M1_LANG_COUNT) ? l : C3M1_LANG_EN;
}

static int8_t dial_wrap_delta(uint8_t prev, uint8_t now)
{
    int8_t d = (int8_t)((now - prev) & 0x0FU);
    if (d > 8)
    {
        d -= 16;
    }
    return d;
}

static void menu_draw_header(const char *title, const char *hint, uint8_t lang)
{
    lcd_fill(0, 0, 319, 23, MENU_COL_HEADER_BG);
    lcd_draw_hline(0, 24, 320, CYAN);
    uint16_t title_max = 304U;
    if (hint != NULL)
    {
        uint16_t hw = ui_text_width(hint, 12U);
        if (hw > 164U) hw = 164U;
        uint16_t hx = (uint16_t)(314U - hw);
        title_max = (hx > 16U) ? (uint16_t)(hx - 16U) : 0U;
        ui_draw_text_right(314, 6, 164, 12, hint, CYAN, MENU_COL_HEADER_BG, lang);
    }
    ui_draw_text(8, 4, title_max, 16, title, WHITE, MENU_COL_HEADER_BG, lang);
}

static void menu_draw_footer(const char *status_msg, uint16_t status_col, uint8_t lang)
{
    char ver_line[44];
    lcd_fill(0, 218, 319, 239, BLACK);
    lcd_draw_hline(0, 218, 320, MENU_COL_DIVIDER);
    g_back_color = BLACK;
    snprintf(ver_line, sizeof(ver_line), "%s (%s)", FW_VERSION_STR, FW_GIT_HASH_STR);
    lcd_show_string(6, 223, 196, 12, 12, ver_line, MENU_COL_DIM);
    if (status_msg != NULL)
    {
        ui_draw_text_right(314, 223, 108, 12, status_msg, status_col, BLACK, lang);
    }
}

static void menu_draw_idle_footer(const c3m1_menu_ctx_t *ctx)
{
    uint8_t lang = menu_lang(ctx);
    if (ctx->is_low_bat_fn())
    {
        menu_draw_footer(c3m1_tr(lang, STR_FT_LOW_BAT), RED, lang);
    }
    else if (ctx->sd_ready)
    {
        menu_draw_footer(c3m1_tr(lang, STR_FT_READY), GREEN, lang);
    }
    else if (ctx->is_sd_present_fn())
    {
        menu_draw_footer(c3m1_tr(lang, STR_FT_CARD_ERR), ORANGE, lang);
    }
    else
    {
        menu_draw_footer(c3m1_tr(lang, STR_FT_NO_SD), RED, lang);
    }
}

static uint8_t menu_check_sd_and_power(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    if (had_sd && !ctx->is_sd_present_fn())
    {
        ctx->sd_removed_in_menu = 1U;
        return 1U;
    }
    if (c3m1_power_service_modal(last_act_tick))
    {
        ctx->woke_from_sleep = 1U;
        return 1U;
    }
    return 0U;
}

static int16_t menu_accel_delta(int8_t dd, uint32_t now, uint32_t *last_tick, int8_t *last_dir)
{
    int8_t  dir  = (dd > 0) ? 1 : -1;
    int16_t step = (int16_t)dd;
    if (*last_dir == dir && *last_tick != 0UL && (uint32_t)(now - *last_tick) < 110UL)
    {
        step = (int16_t)(step * 5);
    }
    *last_tick = now;
    *last_dir  = dir;
    return step;
}

static const char *menu_item_value(const c3m1_menu_ctx_t *ctx, const menu_lut_cache_t *luts,
                                   uint8_t idx, char *out_buf, size_t out_sz)
{
    const c3m1_cfg_t *c = ctx->cfg;
    uint8_t lang = menu_lang(ctx);
    switch (idx)
    {
        case MITEM_EXP_MODE:
            return s_exp_mode_vals[c->exp_mode % C3M1_EXP_MODE_COUNT];
        case MITEM_COLOR_MODE:
            return c3m1_tr(lang, (c3m1_str_id_t)s_color_mode_ids[c->color_mode % C3M1_COLOR_MODE_COUNT]);
        case MITEM_SD_LUT:
            if (c->color_mode == C3M1_COLOR_COLOR && c3m1_lut_is_active())
            {
                return c3m1_lut_display_name();
            }
            if (luts == NULL || luts->count == 0U)
            {
                return c3m1_tr(lang, STR_VAL_NONE);
            }
            return c3m1_tr(lang, STR_VAL_OFF);
        case MITEM_LUT_STRENGTH:
            return s_lut_str_vals[c->lut_strength % C3M1_LUT_STRENGTH_COUNT];
        case MITEM_SAVE_MODE:
            return s_save_mode_vals[c->save_mode % C3M1_SAVE_MODE_COUNT];
        case MITEM_SHUTTER_DIAL:
            return c3m1_tr(lang, (c3m1_str_id_t)s_dial_mode_ids[c->shutter_dial % C3M1_DIAL_MODE_COUNT]);
        case MITEM_DRIVE_MODE:
        {
            uint8_t dm = (ctx->drive_mode != NULL) ? (*ctx->drive_mode % C3M1_DRIVE_MODE_COUNT) : 0U;
            return c3m1_tr(lang, (c3m1_str_id_t)s_drive_mode_ids[dm]);
        }
        case MITEM_HDR_MODE:
        {
            uint8_t hm = (ctx->hdr_mode != NULL) ? (*ctx->hdr_mode % C3M1_HDR_MODE_COUNT) : 0U;
            return (hm == C3M1_HDR_OFF) ? c3m1_tr(lang, STR_VAL_OFF) : s_hdr_mode_vals[hm];
        }
        case MITEM_JSR_MODE:
        {
            uint8_t jm = (ctx->jsr_mode != NULL) ? (*ctx->jsr_mode % C3M1_JSR_MODE_COUNT) : 0U;
            return (jm == C3M1_JSR_OFF) ? c3m1_tr(lang, STR_VAL_OFF) : s_jsr_mode_vals[jm];
        }
        case MITEM_WB_MODE:
        {
            uint8_t wb = c->wb_mode % C3M1_WB_MODE_COUNT;
            return (wb == C3M1_WB_AUTO) ? c3m1_tr(lang, STR_VAL_AUTO) : s_wb_mode_vals[wb];
        }
        case MITEM_EV_COMP:
            return c3m1_cfg_ev_comp_label(c->ev_comp);
        case MITEM_METER_MODE:
            return c3m1_tr(lang, (c3m1_str_id_t)s_meter_mode_ids[c->meter_mode % C3M1_METER_MODE_COUNT]);
        case MITEM_MAX_ISO:
            return s_max_iso_vals[c->max_auto_iso % C3M1_MAX_ISO_COUNT];
        case MITEM_LENS_PROFILE:
            if (c->lens_profile == C3M1_LENS_PROFILE_UNKNOWN || c->lens_profile >= C3M1_LENS_PROFILE_COUNT)
            {
                return c3m1_tr(lang, STR_VAL_CUSTOM);
            }
            return c3m1_cfg_lens_profile_label(c->lens_profile);
        case MITEM_MIN_SHT:
            return s_min_sht_vals[c->min_auto_sht % C3M1_MIN_SHT_COUNT];
        case MITEM_LENS_FOCAL:
            if (c->lens_focal_mm == 0U)
            {
                return c3m1_tr(lang, STR_VAL_OFF);
            }
            c3m1_cfg_format_lens_focal(c->lens_focal_mm, out_buf, (uint8_t)out_sz);
            return out_buf;
        case MITEM_LENS_APERTURE:
            c3m1_cfg_format_lens_fnum(c->lens_fnum_x10, out_buf, (uint8_t)out_sz);
            return out_buf;
        case MITEM_LENS_DIST:
            c3m1_cfg_format_lens_dist(c->lens_distort, out_buf, (uint8_t)out_sz);
            return out_buf;
        case MITEM_LENS_VIG:
            c3m1_cfg_format_lens_vig(c->lens_vignette, out_buf, (uint8_t)out_sz);
            return out_buf;
        case MITEM_LENS_CENTER:
            c3m1_cfg_format_lens_center(c->lens_cx_off, c->lens_cy_off, out_buf, (uint8_t)out_sz);
            return out_buf;
        case MITEM_INCAM_DIST:
            return c3m1_tr(lang, (c3m1_str_id_t)s_on_off_ids[c->lens_dist_incam & 1U]);
        case MITEM_HIGH_ISO_NR:
            return c3m1_tr(lang, (c3m1_str_id_t)s_on_off_ids[c->high_iso_nr & 1U]);
        case MITEM_ANTI_ALIAS:
            return c3m1_tr(lang, (c3m1_str_id_t)s_on_off_ids[c->anti_alias & 1U]);
        case MITEM_FLICKER:
        {
            uint8_t fl = c->flicker_mode % C3M1_FLICKER_COUNT;
            return (fl == 2U) ? c3m1_tr(lang, STR_VAL_OFF) : s_flicker_vals[fl];
        }
        case MITEM_FOCUS_AID:
            return c3m1_tr(lang, (c3m1_str_id_t)s_focus_aid_ids[c->focus_aid % C3M1_FOCUS_AID_COUNT]);
        case MITEM_PEAK_COLOR:
            return c3m1_tr(lang, (c3m1_str_id_t)s_peak_col_ids[c->peak_color % C3M1_PEAK_COLOR_COUNT]);
        case MITEM_HISTOGRAM:
            return c3m1_tr(lang, (c3m1_str_id_t)s_on_off_ids[c->hist_en & 1U]);
        case MITEM_GRID:
            return c3m1_tr(lang, (c3m1_str_id_t)s_on_off_ids[c->grid_en & 1U]);
        case MITEM_LUT_PREVIEW:
            return c3m1_tr(lang, (c->lut_vf_mode == C3M1_LUT_VF_ON) ? STR_VAL_ON : STR_VAL_OFF);
        case MITEM_LANGUAGE:
            return c3m1_lang_native_name(lang);
        case MITEM_BAT_DISP:
            return c3m1_tr(lang, (c3m1_str_id_t)s_bat_disp_ids[c->bat_disp % C3M1_BAT_DISP_COUNT]);
        case MITEM_FILM_LEVER:
            return c3m1_tr(lang, (c3m1_str_id_t)s_on_off_ids[c->film_lever & 1U]);
        case MITEM_AUTO_SLEEP:
            return c3m1_tr(lang, (c3m1_str_id_t)s_auto_sleep_ids[c->auto_sleep % C3M1_AUTO_SLEEP_COUNT]);
        case MITEM_BOOT_CLOCK:
            return c3m1_tr(lang, (c3m1_str_id_t)s_on_off_ids[c->boot_clock & 1U]);
        case MITEM_PB_SKIP_BRK:
            return c3m1_tr(lang, (c3m1_str_id_t)s_on_off_ids[c->pb_skip_brk & 1U]);
        case MITEM_DEL_HDR_BRK:
            return c3m1_tr(lang, (c3m1_str_id_t)s_on_off_ids[c->del_hdr_brk & 1U]);
        case MITEM_FORMAT_SD:
            return ">";
        case MITEM_CNT_FORMAT:
        {
            uint8_t m = (ctx->get_cnt_mode_fn != NULL) ? (ctx->get_cnt_mode_fn() & 1U) : 0U;
            return c3m1_tr(lang, (c3m1_str_id_t)s_cnt_fmt_ids[m]);
        }
        case MITEM_DEBUG_INFO:
            return c3m1_tr(lang, (c3m1_str_id_t)s_on_off_ids[c->debug_info & 1U]);
        case MITEM_SD_INFO:
            return ">";
#if defined(C3M1_APP_BUILD)
        case MITEM_FW_UPDATE:
            return ">";
#endif
        case MITEM_SWD_LINK:
            return ">";
        case MITEM_DARK_CAL:
            snprintf(out_buf, out_sz, "%s >", c3m1_tr(lang, (c3m1_str_id_t)s_on_off_ids[g_darkcal_valid & 1U]));
            return out_buf;
        case MITEM_SUB_HDR:
        {
            static const uint8_t s_hdr_bits[C3M1_HDR_MODE_COUNT] = { 0U, 12U, 14U, 16U };
            static const uint8_t s_jsr_cnt[C3M1_JSR_MODE_COUNT]  = { 0U, 7U, 14U, 30U };
            uint8_t hm = (ctx->hdr_mode != NULL) ? (*ctx->hdr_mode % C3M1_HDR_MODE_COUNT) : 0U;
            uint8_t jm = (ctx->jsr_mode != NULL) ? (*ctx->jsr_mode % C3M1_JSR_MODE_COUNT) : 0U;
            if (hm != C3M1_HDR_OFF && jm != C3M1_JSR_OFF)
            {
                snprintf(out_buf, out_sz, "H%ux%u >",
                         (unsigned int)s_hdr_bits[hm], (unsigned int)s_jsr_cnt[jm]);
                return out_buf;
            }
            if (hm != C3M1_HDR_OFF)
            {
                snprintf(out_buf, out_sz, "%s >", s_hdr_mode_vals[hm]);
                return out_buf;
            }
            if (jm != C3M1_JSR_OFF)
            {
                snprintf(out_buf, out_sz, "JSR%u >", (unsigned int)s_jsr_cnt[jm]);
                return out_buf;
            }
            snprintf(out_buf, out_sz, "%s >", c3m1_tr(lang, STR_VAL_OFF));
            return out_buf;
        }
        case MITEM_SUB_COLOR:
            if (c->color_mode == C3M1_COLOR_COLOR && c3m1_lut_is_active())
            {
                snprintf(out_buf, out_sz, "%s >", c3m1_lut_display_name());
            }
            else
            {
                snprintf(out_buf, out_sz, "%s >",
                         c3m1_tr(lang, (c3m1_str_id_t)s_color_mode_ids[c->color_mode % C3M1_COLOR_MODE_COUNT]));
            }
            return out_buf;
        case MITEM_SUB_ISO:
        case MITEM_SUB_LENS:
        case MITEM_SUB_ASSIST:
        case MITEM_SUB_CONTROL:
        case MITEM_SUB_CAMERA:
            return ">";
        case MITEM_EXIT:
            return c3m1_tr(lang, STR_VAL_BACK);
        default:
            return "";
    }
}

static void menu_draw_row(const c3m1_menu_ctx_t *ctx, const menu_lut_cache_t *luts,
                          uint8_t vis_row, uint8_t item_idx, uint8_t selected)
{
    uint8_t  lang = menu_lang(ctx);
    uint16_t y    = (uint16_t)(MENU_ROW_Y0 + vis_row * MENU_ROW_STEP);
    uint16_t bg   = selected ? MENU_COL_SEL_BG : BLACK;
    uint16_t fg   = selected ? WHITE : MENU_COL_DIM;
    uint16_t vc   = selected ? YELLOW : CYAN;
    if (item_idx == MITEM_PEAK_COLOR)
    {
        vc = c3m1_cfg_peak_rgb565(ctx->cfg);
    }
    char        val_buf[24];
    const char *val = menu_item_value(ctx, luts, item_idx, val_buf, sizeof(val_buf));

    lcd_fill(4, y, 311, (uint16_t)(y + MENU_ROW_H - 1U), bg);
    if (selected)
    {
        lcd_draw_rectangle(4, y, 311, (uint16_t)(y + MENU_ROW_H - 1U), CYAN);
    }

    g_back_color = bg;
    if (selected)
    {
        lcd_show_string(10, (uint16_t)(y + 4U), 12, 16, 16, ">", YELLOW);
    }
    ui_draw_text(24, (uint16_t)(y + 4U), 200, 16,
                 c3m1_tr(lang, (c3m1_str_id_t)s_item_str_ids[item_idx]), fg, bg, lang);
    ui_draw_text_right(304, (uint16_t)(y + 4U), 160, 16, val, vc, bg, lang);
}

static void menu_draw_scrollbar(uint8_t total_items, uint8_t scroll_top)
{
    const uint16_t x0 = 315U;
    const uint16_t y0 = MENU_ROW_Y0;
    const uint16_t track_h = (uint16_t)(MENU_VISIBLE_ROWS * MENU_ROW_STEP - 2U);
    lcd_fill(x0, y0, 318U, (uint16_t)(y0 + track_h), MENU_COL_DIVIDER);

    uint16_t thumb_h = (uint16_t)((track_h * MENU_VISIBLE_ROWS) / total_items);
    if (thumb_h < 24U) thumb_h = 24U;
    uint16_t max_scroll = (uint16_t)(total_items - MENU_VISIBLE_ROWS);
    uint16_t thumb_y = (max_scroll > 0U)
                     ? (uint16_t)(y0 + ((track_h - thumb_h) * scroll_top) / max_scroll)
                     : y0;
    lcd_fill(x0, thumb_y, 318U, (uint16_t)(thumb_y + thumb_h), CYAN);
}

static void menu_draw_list(const c3m1_menu_ctx_t *ctx, const menu_lut_cache_t *luts,
                           const menu_page_t *pg, uint8_t sel, uint8_t scroll_top)
{
    lcd_fill(0, 25, 319, 217, BLACK);
    for (uint8_t r = 0; r < MENU_VISIBLE_ROWS; r++)
    {
        uint8_t idx = (uint8_t)(scroll_top + r);
        if (idx < pg->count)
        {
            menu_draw_row(ctx, luts, r, pg->items[idx], (idx == sel) ? 1U : 0U);
        }
    }
    if (pg->count > MENU_VISIBLE_ROWS)
    {
        menu_draw_scrollbar(pg->count, scroll_top);
    }
}

static void menu_draw_page(const c3m1_menu_ctx_t *ctx, const menu_lut_cache_t *luts,
                           uint8_t page_id, uint8_t sel, uint8_t scroll_top)
{
    uint8_t lang = menu_lang(ctx);
    const menu_page_t *pg = &s_pages[page_id];
    menu_draw_header(c3m1_tr(lang, (c3m1_str_id_t)pg->title_id),
                     c3m1_tr(lang, STR_HINT_NAV), lang);
    menu_draw_list(ctx, luts, pg, sel, scroll_top);
}

static uint8_t menu_item_target_page(uint8_t item_id)
{
    switch (item_id)
    {
        case MITEM_SUB_HDR:     return MPAGE_HDR;
        case MITEM_SUB_COLOR:   return MPAGE_COLOR;
        case MITEM_SUB_ISO:     return MPAGE_ISO;
        case MITEM_SUB_LENS:    return MPAGE_LENS;
        case MITEM_SUB_ASSIST:  return MPAGE_ASSIST;
        case MITEM_SUB_CONTROL: return MPAGE_CONTROL;
        case MITEM_SUB_CAMERA:  return MPAGE_CAMERA;
        default:                return MPAGE_COUNT;
    }
}

static void menu_draw_modal_msg(const char *line1, const char *line2, uint16_t border_col, uint8_t lang)
{
    lcd_fill(24, 72, 295, 162, BLACK);
    lcd_draw_rectangle(24, 72, 295, 162, border_col);

    ui_draw_text_center(28, 291, 90, 16, line1, border_col, BLACK, lang);

    if (line2 != NULL && line2[0] != '\0')
    {
        ui_draw_text_center(28, 291, 122, 12, line2, WHITE, BLACK, lang);
    }
}

/* Modal NO/YES confirmation (defaults to NO; dial toggles, SHOT confirms, ASA cancels) */
static uint8_t menu_confirm_dialog(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick,
                                   const char *title, const char *sub, uint16_t col)
{
    uint8_t lang      = menu_lang(ctx);
    uint8_t choice    = 0U; /* 0 = NO, 1 = YES */
    uint8_t last_dial = key_read_shutter_dial();
    uint8_t need_redraw = 1U;

    while (1)
    {
        if (menu_check_sd_and_power(ctx, had_sd, last_act_tick))
        {
            return 0U;
        }

        if (need_redraw)
        {
            lcd_fill(24, 62, 295, 174, BLACK);
            lcd_draw_rectangle(24, 62, 295, 174, col);

            ui_draw_text_center(28, 291, 76, 16, title, col, BLACK, lang);

            if (sub != NULL)
            {
                ui_draw_text_center(28, 291, 100, 12, sub, MENU_COL_DIM, BLACK, lang);
            }

            /* NO button */
            uint16_t no_bg = (choice == 0U) ? MENU_COL_SEL_BG : BLACK;
            lcd_fill(58, 126, 140, 154, no_bg);
            lcd_draw_rectangle(58, 126, 140, 154, (choice == 0U) ? CYAN : MENU_COL_DIVIDER);
            ui_draw_text_center(58, 140, 132, 16, c3m1_tr(lang, STR_VAL_NO),
                                (choice == 0U) ? YELLOW : MENU_COL_DIM, no_bg, lang);

            /* YES button */
            uint16_t yes_bg = (choice == 1U) ? MENU_COL_SEL_BG : BLACK;
            lcd_fill(180, 126, 262, 154, yes_bg);
            lcd_draw_rectangle(180, 126, 262, 154, (choice == 1U) ? col : MENU_COL_DIVIDER);
            ui_draw_text_center(180, 262, 132, 16, c3m1_tr(lang, STR_VAL_YES),
                                (choice == 1U) ? col : MENU_COL_DIM, yes_bg, lang);

            need_redraw = 0U;
        }

        uint8_t evts = key_poll_events();
        uint8_t dial = key_read_shutter_dial();
        if (dial != last_dial)
        {
            last_dial = dial;
            *last_act_tick = HAL_GetTick();
            choice ^= 1U;
            need_redraw = 1U;
        }
        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            *last_act_tick = HAL_GetTick();
        }
        if (evts & (BTN_EVT_ISO | BTN_EVT_ISO_LONG))
        {
            return 0U;
        }
        if (evts & BTN_EVT_SHOT)
        {
            return choice;
        }
        delay_ms(10);
    }
}

static void menu_show_system_info(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    static const char *const fs_names[] = { "NONE", "FAT12", "FAT16", "FAT32", "exFAT" };
    char    line[64];
    uint8_t lang = menu_lang(ctx);

redraw_info:
    menu_draw_header(c3m1_tr(lang, STR_ITEM_SD_INFO), c3m1_tr(lang, STR_HINT_INFO_BACK), lang);
    lcd_fill(0, 25, 319, 217, BLACK);
    g_back_color = BLACK;

    const char *fs_str;
    uint32_t total_mb = 0UL;
    uint32_t free_mb  = 0UL;
    if (ctx->sd_ready)
    {
        fs_str = (ctx->fs->fs_type <= FS_EXFAT) ? fs_names[ctx->fs->fs_type] : "UNK";
        total_mb = sd_get_total_mb();
        DWORD fre_clust = 0UL;
        FATFS *pfs      = NULL;
        if (f_getfree("0:", &fre_clust, &pfs) == FR_OK && pfs != NULL)
        {
            uint64_t free_sectors = (uint64_t)fre_clust * (uint64_t)pfs->csize;
            free_mb = (uint32_t)(free_sectors >> 11); /* 512 B/sector -> >>11 = MB */
        }
    }
    else
    {
        fs_str = ctx->is_sd_present_fn() ? c3m1_tr(lang, STR_INFO_UNFORMATTED)
                                         : c3m1_tr(lang, STR_INFO_NO_SD);
    }

    uint16_t bat_mv  = adc_battery_get_mv();
    uint8_t  bat_pct = adc_mv_to_percent(bat_mv);

    uint16_t y = 32U;
    snprintf(line, sizeof(line), "%s %s", c3m1_tr(lang, STR_INFO_FS), fs_str);
    ui_draw_text(14, y, 296, 16, line, ctx->sd_ready ? WHITE : ORANGE, BLACK, lang); y += 22U;

    if (ctx->sd_ready || (sd_get_status() == 0U && ctx->is_sd_present_fn()))
    {
        uint32_t div     = sdio_get_active_clkdiv();
        uint32_t mhz_x10 = (720U + (div + 2U) / 2U) / (div + 2U);
        uint16_t bus_col = (div <= 1U) ? GREEN : ((div <= 4U) ? YELLOW : ORANGE);
        if (div <= 1U)
        {
            snprintf(line, sizeof(line), "%s %lu.%lu MHz 4b DMA2",
                     c3m1_tr(lang, STR_INFO_SD_BUS),
                     (unsigned long)(mhz_x10 / 10U), (unsigned long)(mhz_x10 % 10U));
        }
        else
        {
            snprintf(line, sizeof(line), "%s %lu.%lu MHz (FB) DMA2",
                     c3m1_tr(lang, STR_INFO_SD_BUS),
                     (unsigned long)(mhz_x10 / 10U), (unsigned long)(mhz_x10 % 10U));
        }
        ui_draw_text(14, y, 296, 16, line, bus_col, BLACK, lang);
    }
    else
    {
        snprintf(line, sizeof(line), "%s ---", c3m1_tr(lang, STR_INFO_SD_BUS));
        ui_draw_text(14, y, 296, 16, line, MENU_COL_DIM, BLACK, lang);
    }
    y += 22U;

    snprintf(line, sizeof(line), "%s %lu MB", c3m1_tr(lang, STR_INFO_SD_TOTAL), (unsigned long)total_mb);
    ui_draw_text(14, y, 296, 16, line, WHITE, BLACK, lang); y += 22U;

    snprintf(line, sizeof(line), "%s %lu MB", c3m1_tr(lang, STR_INFO_SD_FREE), (unsigned long)free_mb);
    ui_draw_text(14, y, 296, 16, line, ctx->sd_ready ? GREEN : MENU_COL_DIM, BLACK, lang); y += 22U;

    uint8_t  cmode = (ctx->get_cnt_mode_fn != NULL) ? ctx->get_cnt_mode_fn() : 0U;
    uint16_t cslot = (ctx->get_cnt_slots_fn != NULL) ? ctx->get_cnt_slots_fn() : 0U;
    if (cmode != 0U)
    {
        snprintf(line, sizeof(line), "%s #%05u (%s %u)",
                 c3m1_tr(lang, STR_INFO_SHUTTER),
                 (unsigned int)(*ctx->shutter_count),
                 c3m1_tr(lang, STR_VAL_CNT_WL),
                 (unsigned int)cslot);
    }
    else
    {
        snprintf(line, sizeof(line), "%s #%05u (%s)",
                 c3m1_tr(lang, STR_INFO_SHUTTER),
                 (unsigned int)(*ctx->shutter_count),
                 c3m1_tr(lang, STR_VAL_CNT_STOCK));
    }
    ui_draw_text(14, y, 296, 16, line, CYAN, BLACK, lang); y += 22U;

    snprintf(line, sizeof(line), "%s %u.%02uV (%u%%)",
             c3m1_tr(lang, STR_INFO_BATTERY),
             (unsigned int)(bat_mv / 1000U), (unsigned int)((bat_mv % 1000U) / 10U),
             (unsigned int)bat_pct);
    ui_draw_text(14, y, 296, 16, line, YELLOW, BLACK, lang); y += 26U;

    g_back_color = BLACK;
    snprintf(line, sizeof(line), "CFG: %s", C3M1_CFG_PATH);
    lcd_show_string(14, y, 296, 12, 12, line, MENU_COL_DIM); y += 16U;

    snprintf(line, sizeof(line), "FW : %s (%s)", FW_VERSION_STR, FW_GIT_HASH_STR);
    lcd_show_string(14, y, 296, 12, 12, line, CYAN);
#if defined(C3M1_APP_BUILD)
    y += 16U;
    snprintf(line, sizeof(line), "BL : %.15s (ABI %u.%u)",
             C3M1_BL->bl_version,
             (unsigned int)C3M1_BL->abi_major,
             (unsigned int)C3M1_BL->abi_minor);
    lcd_show_string(14, y, 296, 12, 12, line, GREEN);
#endif

    menu_draw_footer(c3m1_tr(lang, STR_FT_INFO), CYAN, lang);

    while (1)
    {
        if (menu_check_sd_and_power(ctx, had_sd, last_act_tick))
        {
            return;
        }
        uint8_t evts = key_poll_events();
        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            *last_act_tick = HAL_GetTick();
        }
        if (evts & BTN_EVT_FILM_LONG)
        {
            if (ctx->run_trng_qr_fn != NULL)
            {
                ctx->run_trng_qr_fn(ctx, had_sd, last_act_tick);
                if (ctx->sd_removed_in_menu || ctx->woke_from_sleep)
                {
                    return;
                }
                goto redraw_info;
            }
        }
        if (evts & (BTN_EVT_ISO | BTN_EVT_ISO_LONG | BTN_EVT_SHOT))
        {
            return;
        }
        delay_ms(10);
    }
}

static uint8_t menu_do_format_sd(c3m1_menu_ctx_t *ctx, menu_lut_cache_t *luts,
                                 uint8_t had_sd, uint32_t *last_act_tick)
{
    uint8_t lang = menu_lang(ctx);

    if (!ctx->is_sd_present_fn())
    {
        menu_draw_modal_msg(c3m1_tr(lang, STR_DLG_NO_SD_TITLE),
                            c3m1_tr(lang, STR_DLG_NO_SD_SUB), RED, lang);
        delay_ms(1200);
        return 0U;
    }

    if (ctx->is_low_bat_fn())
    {
        menu_draw_modal_msg(c3m1_tr(lang, STR_DLG_LOW_BAT_TITLE),
                            c3m1_tr(lang, STR_DLG_LOW_BAT_SUB), RED, lang);
        delay_ms(1200);
        return 0U;
    }

    if (!menu_confirm_dialog(ctx, had_sd, last_act_tick,
                             c3m1_tr(lang, STR_DLG_FMT_CONFIRM_TITLE),
                             c3m1_tr(lang, STR_DLG_FMT_CONFIRM_SUB), RED))
    {
        return 0U;
    }

    menu_draw_modal_msg(c3m1_tr(lang, STR_DLG_FMT_BUSY_TITLE),
                        c3m1_tr(lang, STR_DLG_FMT_BUSY_SUB), YELLOW, lang);
    menu_draw_footer(c3m1_tr(lang, STR_FT_BUSY), YELLOW, lang);

    if (ctx->prepare_format_fn != NULL && !ctx->prepare_format_fn())
    {
        menu_draw_modal_msg(c3m1_tr(lang, STR_DLG_FMT_INIT_ERR_TITLE),
                            c3m1_tr(lang, STR_DLG_FMT_INIT_ERR_SUB), RED, lang);
        menu_draw_footer(c3m1_tr(lang, STR_FT_FAIL), RED, lang);
        delay_ms(1500);
        return 0U;
    }

    /* Unmount, format with FM_ANY (FAT32 <=32GB / exFAT >=64GB), then remount & restore dirs/cfg */
    f_mount(NULL, "0:", 0);
    MKFS_PARM opt;
    memset(&opt, 0, sizeof(opt));
    opt.fmt = FM_ANY;

    FRESULT fres = f_mkfs("0:", &opt, ctx->work_buf, ctx->work_buf_size);
    *last_act_tick = HAL_GetTick();
    if (fres == FR_OK && ctx->remount_sd_fn())
    {
        ctx->sd_ready = 1U;
        ctx->cfg->lut_file[0] = '\0';
        if (C3M1_COLOR_IS_BUILTIN_LUT(ctx->cfg->color_mode))
        {
            c3m1_lut_load_builtin_for_mode(ctx->cfg->color_mode);
        }
        else
        {
            c3m1_lut_unload();
        }
        if (luts != NULL) luts->count = 0U;
        uint8_t dc_ok = 1U;
        if (g_darkcal_valid != 0U)
        {
            dc_ok = c3m1_darkcal_save(&g_darkcal);
            if (!dc_ok)
            {
                g_darkcal_valid = 0U;
            }
        }
        uint8_t cfg_ok = c3m1_cfg_save(ctx->cfg);
        if (dc_ok && cfg_ok)
        {
            menu_draw_modal_msg(c3m1_tr(lang, STR_DLG_FMT_OK_TITLE),
                                c3m1_tr(lang, STR_DLG_FMT_OK_SUB), GREEN, lang);
            menu_draw_footer(c3m1_tr(lang, STR_FT_DONE), GREEN, lang);
            delay_ms(1200);
            return 1U;
        }
        else
        {
            menu_draw_modal_msg(c3m1_tr(lang, STR_DLG_FMT_OK_TITLE),
                                c3m1_tr(lang, STR_DLG_FMT_SAVE_ERR_SUB), YELLOW, lang);
            menu_draw_footer(c3m1_tr(lang, STR_FT_SAVE_ERR), YELLOW, lang);
            delay_ms(1200);
            return 2U;
        }
    }

    char err_str[40];
    snprintf(err_str, sizeof(err_str), "%s (%d)", c3m1_tr(lang, STR_FT_CARD_ERR), (int)fres);
    menu_draw_modal_msg(c3m1_tr(lang, STR_DLG_FMT_FAIL_TITLE), err_str, RED, lang);
    menu_draw_footer(c3m1_tr(lang, STR_FT_FAIL), RED, lang);
    delay_ms(1500);
    ctx->sd_ready = ctx->remount_sd_fn() ? 1U : 0U;
    if (!ctx->sd_ready && !ctx->is_sd_present_fn())
    {
        ctx->sd_removed_in_menu = 1U;
    }
    return 0U;
}

static void menu_draw_ev_comp_popup(uint8_t val, uint8_t lang)
{
    static const char *const major_lbl[5] = { "-2", "-1", "0", "+1", "+2" };

    g_back_color = BLACK;
    lcd_fill(18U, 54U, 301U, 174U, BLACK);
    lcd_draw_rectangle(18U, 54U, 301U, 174U, CYAN);
    lcd_draw_rectangle(19U, 55U, 300U, 173U, CYAN);

    ui_draw_text_center(22U, 297U, 62U, 16U, c3m1_tr(lang, STR_ITEM_EV_COMP), WHITE, BLACK, lang);

    uint16_t vcol = (val == C3M1_EV_COMP_ZERO) ? GREEN : YELLOW;
    ui_draw_text_center(22U, 297U, 82U, 16U, c3m1_cfg_ev_comp_label(val), vcol, BLACK, lang);

    /* 13 ticks (0..12): x = 40 + i * 20 (0.0EV at exact center x = 160) */
    lcd_draw_hline(40U, 120U, 241U, MENU_COL_DIVIDER);
    for (uint8_t i = 0U; i < C3M1_EV_COMP_COUNT; i++)
    {
        uint16_t tx = (uint16_t)(40U + (uint16_t)i * 20U);
        if ((i % 3U) == 0U)
        {
            uint16_t tc = (i == C3M1_EV_COMP_ZERO) ? GREEN : WHITE;
            lcd_draw_line(tx, 112U, tx, 126U, tc);
            const char *lbl = major_lbl[i / 3U];
            uint16_t lx = (uint16_t)(tx - (strlen(lbl) * 3U));
            lcd_show_string(lx, 130U, 18U, 12U, 12U, lbl, tc);
        }
        else
        {
            lcd_draw_line(tx, 117U, tx, 124U, GRAY);
        }
    }

    /* Highlighted needle & top marker at current selection */
    uint16_t sel_x = (uint16_t)(40U + (uint16_t)val * 20U);
    lcd_fill((uint16_t)(sel_x - 3U), 104U, (uint16_t)(sel_x + 3U), 110U, YELLOW);
    lcd_draw_line(sel_x, 111U, sel_x, 126U, YELLOW);

    ui_draw_text_center(22U, 297U, 152U, 12U, c3m1_tr(lang, STR_HINT_ADJ_0), GRAY, BLACK, lang);
}

typedef void (*menu_slider_draw_fn)(int16_t val, uint8_t lang, const void *arg);

static uint8_t menu_run_slider_modal(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick,
                                     int16_t *io_val, int16_t vmin, int16_t vmax, int16_t def_val,
                                     uint8_t accel_en, menu_slider_draw_fn draw_fn, const void *draw_arg)
{
    uint8_t  lang      = menu_lang(ctx);
    int16_t  orig_val  = *io_val;
    int16_t  val       = orig_val;
    uint8_t  last_dial = key_read_shutter_dial();
    uint32_t accel_tk  = 0UL;
    int8_t   accel_dir = 0;

    draw_fn(val, lang, draw_arg);

    for (;;)
    {
        if (menu_check_sd_and_power(ctx, had_sd, last_act_tick))
        {
            return 0U;
        }

        uint8_t dial_now = key_read_shutter_dial();
        int8_t  dd       = dial_wrap_delta(last_dial, dial_now);
        if (dd != 0)
        {
            uint32_t now = HAL_GetTick();
            last_dial      = dial_now;
            *last_act_tick = now;
            int16_t step   = accel_en ? menu_accel_delta(dd, now, &accel_tk, &accel_dir) : (int16_t)dd;
            int16_t nv     = (int16_t)(val + step);
            if (nv < vmin) nv = vmin;
            if (nv > vmax) nv = vmax;
            if (nv != val)
            {
                val = nv;
                draw_fn(val, lang, draw_arg);
            }
        }

        uint8_t evts = key_poll_events();
        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            *last_act_tick = HAL_GetTick();
        }
        if (evts & BTN_EVT_4X)
        {
            if (val != def_val)
            {
                val = def_val;
                draw_fn(val, lang, draw_arg);
            }
        }
        else if (evts & (BTN_EVT_ISO | BTN_EVT_ISO_LONG))
        {
            return 0U;
        }
        else if (evts & BTN_EVT_SHOT)
        {
            *io_val = val;
            return (val != orig_val) ? 1U : 0U;
        }
        delay_ms(10);
    }
}

static void menu_ev_slider_draw(int16_t val, uint8_t lang, const void *arg)
{
    (void)arg;
    menu_draw_ev_comp_popup((uint8_t)val, lang);
}

static uint8_t menu_edit_ev_comp(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    int16_t val = (ctx->cfg->ev_comp < C3M1_EV_COMP_COUNT) ? (int16_t)ctx->cfg->ev_comp : (int16_t)C3M1_EV_COMP_ZERO;
    if (!menu_run_slider_modal(ctx, had_sd, last_act_tick, &val,
                               0, (int16_t)(C3M1_EV_COMP_COUNT - 1U), (int16_t)C3M1_EV_COMP_ZERO,
                               0U, menu_ev_slider_draw, NULL))
    {
        return 0U;
    }
    uint8_t em = (ctx->cfg->exp_mode < C3M1_EXP_MODE_COUNT) ? ctx->cfg->exp_mode : C3M1_EXP_A;
    ctx->cfg->ev_comp          = (uint8_t)val;
    ctx->cfg->mode_ev_comp[em] = (uint8_t)val;
    return 1U;
}

static void menu_draw_lens_popup(const char *title, const char *val_str,
                                 const char *min_lbl, const char *mid_lbl, const char *max_lbl,
                                 int16_t val, int16_t vmin, int16_t vmax,
                                 int16_t def_val, const char *hint, uint8_t lang)
{
    g_back_color = BLACK;
    lcd_fill(18U, 54U, 301U, 174U, BLACK);
    lcd_draw_rectangle(18U, 54U, 301U, 174U, CYAN);
    lcd_draw_rectangle(19U, 55U, 300U, 173U, CYAN);

    ui_draw_text_center(22U, 297U, 62U, 16U, title, WHITE, BLACK, lang);

    uint16_t vcol = (val == def_val) ? GREEN : YELLOW;
    ui_draw_text_center(22U, 297U, 82U, 16U, val_str, vcol, BLACK, lang);

    /* Horizontal ruler x = 40..280 (span 240 px) */
    lcd_draw_hline(40U, 120U, 241U, MENU_COL_DIVIDER);
    lcd_draw_line(40U,  113U, 40U,  126U, (vmin == def_val) ? GREEN : WHITE);
    lcd_draw_line(160U, 113U, 160U, 126U, (vmin < 0)        ? GREEN : WHITE);
    lcd_draw_line(280U, 113U, 280U, 126U, WHITE);

    uint16_t min_w = ui_text_width(min_lbl, 12U);
    uint16_t mid_w = ui_text_width(mid_lbl, 12U);
    uint16_t max_w = ui_text_width(max_lbl, 12U);
    uint16_t min_x = (40U > min_w / 2U) ? (uint16_t)(40U - min_w / 2U) : 22U;
    if (min_x < 22U) min_x = 22U;
    uint16_t mid_x = (uint16_t)(160U - mid_w / 2U);
    uint16_t max_x = (uint16_t)(280U - max_w / 2U);
    if ((uint16_t)(max_x + max_w) > 297U) max_x = (uint16_t)(297U - max_w);

    ui_draw_text(min_x, 130U, 48U, 12U, min_lbl, (vmin == def_val) ? GREEN : WHITE, BLACK, lang);
    ui_draw_text(mid_x, 130U, 48U, 12U, mid_lbl, (vmin < 0)        ? GREEN : WHITE, BLACK, lang);
    ui_draw_text(max_x, 130U, 48U, 12U, max_lbl, WHITE, BLACK, lang);

    int32_t span  = (int32_t)vmax - (int32_t)vmin;
    int32_t pos   = (span > 0) ? (((int32_t)(val - vmin) * 240L + (span / 2)) / span) : 0L;
    uint16_t sel_x = (uint16_t)(40L + pos);
    lcd_fill((uint16_t)(sel_x - 3U), 104U, (uint16_t)(sel_x + 3U), 110U, YELLOW);
    lcd_draw_line(sel_x, 111U, sel_x, 126U, YELLOW);

    ui_draw_text_center(22U, 297U, 152U, 12U, hint, GRAY, BLACK, lang);
}

typedef struct
{
    const char *title;
    const char *min_lbl;
    const char *mid_lbl;
    const char *max_lbl;
    const char *hint;
    int16_t     vmin;
    int16_t     vmax;
    int16_t     def_val;
    void      (*fmt_fn)(int16_t val, uint8_t lang, char *out, size_t out_sz);
} menu_lens_slider_spec_t;

static void menu_lens_slider_draw(int16_t val, uint8_t lang, const void *arg)
{
    const menu_lens_slider_spec_t *sp = (const menu_lens_slider_spec_t *)arg;
    char vbuf[28];
    sp->fmt_fn(val, lang, vbuf, sizeof(vbuf));
    menu_draw_lens_popup(sp->title, vbuf, sp->min_lbl, sp->mid_lbl, sp->max_lbl,
                         val, sp->vmin, sp->vmax, sp->def_val, sp->hint, lang);
}

static void menu_fmt_focal_idx(int16_t idx, uint8_t lang, char *out, size_t out_sz)
{
    uint16_t mm = c3m1_cfg_lens_focal_preset_mm((uint8_t)idx);
    if (mm == 0U)
    {
        snprintf(out, out_sz, "%s", c3m1_tr(lang, STR_VAL_OFF));
    }
    else
    {
        snprintf(out, out_sz, "%umm (EQ %umm)",
                 (unsigned int)mm, (unsigned int)c3m1_cfg_lens_focal_eq35(mm));
    }
}

static void menu_fmt_fnum(int16_t val, uint8_t lang, char *out, size_t out_sz)
{
    (void)lang;
    c3m1_cfg_format_lens_fnum((uint16_t)val, out, (uint8_t)out_sz);
}

static void menu_fmt_dist(int16_t val, uint8_t lang, char *out, size_t out_sz)
{
    (void)lang;
    c3m1_cfg_format_lens_dist((int8_t)val, out, (uint8_t)out_sz);
}

static void menu_fmt_vig(int16_t val, uint8_t lang, char *out, size_t out_sz)
{
    (void)lang;
    c3m1_cfg_format_lens_vig((uint8_t)val, out, (uint8_t)out_sz);
}

static uint8_t menu_edit_lens_focal(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    uint8_t  lang    = menu_lang(ctx);
    int16_t  def_idx = (int16_t)c3m1_cfg_lens_focal_find_idx(C3M1_LENS_FOCAL_DEFAULT);
    int16_t  idx     = (int16_t)c3m1_cfg_lens_focal_find_idx(ctx->cfg->lens_focal_mm);
    uint16_t orig_mm = ctx->cfg->lens_focal_mm;
    const menu_lens_slider_spec_t sp = {
        .title   = c3m1_tr(lang, STR_ITEM_LENS_FOCAL),
        .min_lbl = c3m1_tr(lang, STR_VAL_OFF),
        .mid_lbl = "45mm",
        .max_lbl = "500mm",
        .hint    = c3m1_tr(lang, STR_HINT_ADJ_6MM),
        .vmin    = 0,
        .vmax    = (int16_t)(C3M1_LENS_FOCAL_COUNT - 1U),
        .def_val = def_idx,
        .fmt_fn  = menu_fmt_focal_idx,
    };
    if (!menu_run_slider_modal(ctx, had_sd, last_act_tick, &idx, sp.vmin, sp.vmax, sp.def_val,
                               0U, menu_lens_slider_draw, &sp))
    {
        return 0U;
    }
    uint16_t new_focal = c3m1_cfg_lens_focal_preset_mm((uint8_t)idx);
    if (new_focal == orig_mm) return 0U;
    ctx->cfg->lens_focal_mm = new_focal;
    if (ctx->cfg->lens_profile != C3M1_LENS_PROFILE_UNKNOWN &&
        new_focal != c3m1_cfg_lens_profile_get(ctx->cfg->lens_profile)->focal_mm)
    {
        ctx->cfg->lens_profile = C3M1_LENS_PROFILE_UNKNOWN;
    }
    return 1U;
}

static uint8_t menu_edit_lens_aperture(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    uint8_t lang = menu_lang(ctx);
    int16_t val  = (ctx->cfg->lens_fnum_x10 <= C3M1_LENS_FNUM_MAX_X10) ? (int16_t)ctx->cfg->lens_fnum_x10 : 0;
    const menu_lens_slider_spec_t sp = {
        .title   = c3m1_tr(lang, STR_ITEM_LENS_APERTURE),
        .min_lbl = "F0",
        .mid_lbl = "F16",
        .max_lbl = "F32",
        .hint    = c3m1_tr(lang, STR_HINT_ADJ_F0),
        .vmin    = 0,
        .vmax    = (int16_t)C3M1_LENS_FNUM_MAX_X10,
        .def_val = 0,
        .fmt_fn  = menu_fmt_fnum,
    };
    if (!menu_run_slider_modal(ctx, had_sd, last_act_tick, &val, sp.vmin, sp.vmax, sp.def_val,
                               1U, menu_lens_slider_draw, &sp))
    {
        return 0U;
    }
    uint16_t new_fnum = (uint16_t)val;
    ctx->cfg->lens_fnum_x10 = new_fnum;
    if (ctx->cfg->lens_profile != C3M1_LENS_PROFILE_UNKNOWN &&
        new_fnum != c3m1_cfg_lens_profile_get(ctx->cfg->lens_profile)->fnum_x10)
    {
        ctx->cfg->lens_profile = C3M1_LENS_PROFILE_UNKNOWN;
    }
    return 1U;
}

static uint8_t menu_edit_lens_dist(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    uint8_t lang = menu_lang(ctx);
    int16_t val  = ctx->cfg->lens_distort;
    if (val < C3M1_LENS_DIST_MIN || val > C3M1_LENS_DIST_MAX) val = 0;
    const menu_lens_slider_spec_t sp = {
        .title   = c3m1_tr(lang, STR_ITEM_LENS_DIST),
        .min_lbl = "-0.20",
        .mid_lbl = "0",
        .max_lbl = "+0.20",
        .hint    = c3m1_tr(lang, STR_HINT_ADJ_0),
        .vmin    = C3M1_LENS_DIST_MIN,
        .vmax    = C3M1_LENS_DIST_MAX,
        .def_val = 0,
        .fmt_fn  = menu_fmt_dist,
    };
    if (!menu_run_slider_modal(ctx, had_sd, last_act_tick, &val, sp.vmin, sp.vmax, sp.def_val,
                               1U, menu_lens_slider_draw, &sp))
    {
        return 0U;
    }
    ctx->cfg->lens_distort = (int8_t)val;
    return 1U;
}

static uint8_t menu_edit_lens_vig(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    uint8_t lang = menu_lang(ctx);
    int16_t val  = (ctx->cfg->lens_vignette <= C3M1_LENS_VIG_MAX) ? (int16_t)ctx->cfg->lens_vignette : 0;
    const menu_lens_slider_spec_t sp = {
        .title   = c3m1_tr(lang, STR_ITEM_LENS_VIG),
        .min_lbl = "0",
        .mid_lbl = "+1.25",
        .max_lbl = "+2.50",
        .hint    = c3m1_tr(lang, STR_HINT_ADJ_0),
        .vmin    = 0,
        .vmax    = (int16_t)C3M1_LENS_VIG_MAX,
        .def_val = 0,
        .fmt_fn  = menu_fmt_vig,
    };
    if (!menu_run_slider_modal(ctx, had_sd, last_act_tick, &val, sp.vmin, sp.vmax, sp.def_val,
                               1U, menu_lens_slider_draw, &sp))
    {
        return 0U;
    }
    ctx->cfg->lens_vignette = (uint8_t)val;
    return 1U;
}

static void menu_draw_lens_center_popup(int16_t cx_off, int16_t cy_off, uint8_t axis, uint8_t lang)
{
    char buf[36];
    g_back_color = BLACK;
    lcd_fill(18U, 42U, 301U, 192U, BLACK);
    lcd_draw_rectangle(18U, 42U, 301U, 192U, CYAN);
    lcd_draw_rectangle(19U, 43U, 300U, 191U, CYAN);

    ui_draw_text_center(22U, 297U, 49U, 16U, c3m1_tr(lang, STR_ITEM_LENS_CENTER), WHITE, BLACK, lang);

    /* Two stacked axis rulers: 0 = CENTER X (horizontal), 1 = CENTER Y (vertical) */
    for (uint8_t a = 0U; a < 2U; a++)
    {
        int16_t  val    = (a == 0U) ? cx_off : cy_off;
        uint16_t y_lbl  = (a == 0U) ? 72U  : 120U;
        uint16_t y_bar  = (a == 0U) ? 102U : 150U;
        uint8_t  active = (axis == a) ? 1U : 0U;
        uint16_t lcol   = active ? CYAN : MENU_COL_DIM;
        uint16_t vcol   = active ? ((val == 0) ? GREEN : YELLOW) : GRAY;

        snprintf(buf, sizeof(buf), "%c %s: %+d px",
                 active ? '>' : ' ',
                 c3m1_tr(lang, (a == 0U) ? STR_CTR_AXIS_X : STR_CTR_AXIS_Y),
                 (int)val);
        ui_draw_text(36U, y_lbl, 248U, 16U, buf, active ? vcol : lcol, BLACK, lang);

        /* Ruler x = 40..280 (span 240 px covering -120..+120, exact 1:1 px) */
        lcd_draw_hline(40U, y_bar, 241U, active ? MENU_COL_DIVIDER : 0x2104U);
        lcd_draw_line(40U,  (uint16_t)(y_bar - 5U), 40U,  (uint16_t)(y_bar + 5U), lcol);
        lcd_draw_line(160U, (uint16_t)(y_bar - 6U), 160U, (uint16_t)(y_bar + 6U), active ? GREEN : MENU_COL_DIM);
        lcd_draw_line(280U, (uint16_t)(y_bar - 5U), 280U, (uint16_t)(y_bar + 5U), lcol);

        int32_t  span  = (int32_t)C3M1_LENS_CTR_MAX - (int32_t)C3M1_LENS_CTR_MIN;
        int32_t  pos   = (((int32_t)(val - C3M1_LENS_CTR_MIN) * 240L) + (span / 2L)) / span;
        uint16_t sel_x = (uint16_t)(40L + pos);
        uint16_t mcol  = active ? YELLOW : GRAY;
        lcd_fill((uint16_t)(sel_x - 3U), (uint16_t)(y_bar - 10U),
                 (uint16_t)(sel_x + 3U), (uint16_t)(y_bar - 4U), mcol);
        lcd_draw_line(sel_x, (uint16_t)(y_bar - 3U), sel_x, (uint16_t)(y_bar + 5U), mcol);
    }

    g_back_color = BLACK;
    lcd_show_string(28U,  158U, 24U, 12U, 12U, "-120", GRAY);
    lcd_show_string(157U, 158U, 12U, 12U, 12U, "0",    GREEN);
    lcd_show_string(268U, 158U, 24U, 12U, 12U, "+120", GRAY);
    const char *hint = c3m1_tr(lang, (axis == 0U) ? STR_HINT_CTR_X : STR_HINT_CTR_Y);
    ui_draw_text_center(22U, 297U, 174U, 12U, hint, GRAY, BLACK, lang);
}

static uint8_t menu_edit_lens_center(c3m1_menu_ctx_t *ctx, uint8_t had_sd, uint32_t *last_act_tick)
{
    uint8_t lang    = menu_lang(ctx);
    int16_t orig_cx = ctx->cfg->lens_cx_off;
    int16_t orig_cy = ctx->cfg->lens_cy_off;
    if (orig_cx < C3M1_LENS_CTR_MIN || orig_cx > C3M1_LENS_CTR_MAX) orig_cx = 0;
    if (orig_cy < C3M1_LENS_CTR_MIN || orig_cy > C3M1_LENS_CTR_MAX) orig_cy = 0;
    int16_t  cx        = orig_cx;
    int16_t  cy        = orig_cy;
    uint8_t  axis      = 0U; /* 0 = CX, 1 = CY */
    uint8_t  last_dial = key_read_shutter_dial();
    uint32_t accel_tk  = 0UL;
    int8_t   accel_dir = 0;

    menu_draw_lens_center_popup(cx, cy, axis, lang);

    for (;;)
    {
        if (menu_check_sd_and_power(ctx, had_sd, last_act_tick))
        {
            return 0U;
        }

        uint8_t dial_now = key_read_shutter_dial();
        int8_t  dd       = dial_wrap_delta(last_dial, dial_now);
        if (dd != 0)
        {
            uint32_t now = HAL_GetTick();
            last_dial      = dial_now;
            *last_act_tick = now;
            int16_t *cur = (axis == 0U) ? &cx : &cy;
            int16_t  nv  = (int16_t)(*cur + menu_accel_delta(dd, now, &accel_tk, &accel_dir) * C3M1_LENS_CTR_STEP);
            if (nv < C3M1_LENS_CTR_MIN) nv = C3M1_LENS_CTR_MIN;
            if (nv > C3M1_LENS_CTR_MAX) nv = C3M1_LENS_CTR_MAX;
            if (nv != *cur)
            {
                *cur = nv;
                menu_draw_lens_center_popup(cx, cy, axis, lang);
            }
        }

        uint8_t evts = key_poll_events();
        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            *last_act_tick = HAL_GetTick();
        }
        if (evts & BTN_EVT_4X)
        {
            int16_t *cur = (axis == 0U) ? &cx : &cy;
            if (*cur != 0)
            {
                *cur = 0;
                menu_draw_lens_center_popup(cx, cy, axis, lang);
            }
        }
        else if (evts & BTN_EVT_ISO_LONG)
        {
            return 0U;
        }
        else if (evts & BTN_EVT_ISO)
        {
            if (axis == 1U)
            {
                axis = 0U;
                accel_tk  = 0UL;
                accel_dir = 0;
                menu_draw_lens_center_popup(cx, cy, axis, lang);
            }
            else
            {
                return 0U;
            }
        }
        else if (evts & BTN_EVT_SHOT)
        {
            if (axis == 0U)
            {
                axis = 1U;
                accel_tk  = 0UL;
                accel_dir = 0;
                menu_draw_lens_center_popup(cx, cy, axis, lang);
            }
            else
            {
                if (cx == orig_cx && cy == orig_cy) return 0U;
                ctx->cfg->lens_cx_off = (int8_t)cx;
                ctx->cfg->lens_cy_off = (int8_t)cy;
                return 1U;
            }
        }
        delay_ms(10);
    }
}

void c3m1_menu_run(c3m1_menu_ctx_t *ctx)
{
    menu_lut_cache_t lut_cache;
    lut_cache.count = 0U;

    uint8_t  cur_page      = MPAGE_MAIN;
    uint8_t  sel           = 0U;
    uint8_t  scroll_top    = 0U;
    uint8_t  main_sel      = 0U;
    uint8_t  main_top      = 0U;
    uint8_t  last_dial     = key_read_shutter_dial();
    uint8_t  dirty         = 0U;
    uint8_t  had_sd        = ctx->is_sd_present_fn() ? 1U : 0U;
    uint32_t last_act_tick = HAL_GetTick();

    ctx->sd_removed_in_menu = 0U;
    ctx->woke_from_sleep    = 0U;

    menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
    menu_draw_idle_footer(ctx);

    while (1)
    {
        if (menu_check_sd_and_power(ctx, had_sd, &last_act_tick))
        {
            break;
        }

        const menu_page_t *pg = &s_pages[cur_page];
        uint8_t evts = key_poll_events();
        uint8_t dial = key_read_shutter_dial();

        if (dial != last_dial)
        {
            int8_t d = dial_wrap_delta(last_dial, dial);
            last_dial = dial;
            last_act_tick = HAL_GetTick();
            if (d != 0 && pg->count > 0U)
            {
                uint8_t old_sel = sel;
                uint8_t old_top = scroll_top;
                int16_t next = (int16_t)sel + (int16_t)d;
                while (next < 0) next += (int16_t)pg->count;
                while (next >= (int16_t)pg->count) next -= (int16_t)pg->count;
                sel = (uint8_t)next;

                if (sel < scroll_top)
                {
                    scroll_top = sel;
                }
                else if (sel >= (uint8_t)(scroll_top + MENU_VISIBLE_ROWS))
                {
                    scroll_top = (uint8_t)(sel - MENU_VISIBLE_ROWS + 1U);
                }

                if (scroll_top != old_top)
                {
                    menu_draw_list(ctx, &lut_cache, pg, sel, scroll_top);
                }
                else
                {
                    menu_draw_row(ctx, &lut_cache, (uint8_t)(old_sel - scroll_top), pg->items[old_sel], 0U);
                    menu_draw_row(ctx, &lut_cache, (uint8_t)(sel - scroll_top), pg->items[sel], 1U);
                }
            }
        }

        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            last_act_tick = HAL_GetTick();
        }

        if (evts & BTN_EVT_ISO_LONG)
        {
            break; /* Long press ASA -> exit menu directly from any level */
        }
        if (evts & BTN_EVT_ISO)
        {
            if (cur_page != MPAGE_MAIN)
            {
                cur_page   = MPAGE_MAIN;
                sel        = main_sel;
                scroll_top = main_top;
                menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                menu_draw_idle_footer(ctx);
                delay_ms(10);
                continue;
            }
            break; /* Short press ASA at Main Menu -> exit menu */
        }

        if (evts & BTN_EVT_SHOT)
        {
            uint8_t item_id = pg->items[sel];
            uint8_t next_page = menu_item_target_page(item_id);
            if (next_page < MPAGE_COUNT)
            {
                if (next_page == MPAGE_COLOR)
                {
                    lut_cache.count = ctx->sd_ready
                                    ? c3m1_lut_scan_dir(lut_cache.files, C3M1_LUT_SCAN_MAX)
                                    : 0U;
                }
                main_sel   = sel;
                main_top   = scroll_top;
                cur_page   = next_page;
                sel        = 0U;
                scroll_top = 0U;
                menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                menu_draw_idle_footer(ctx);
                delay_ms(10);
                continue;
            }

            uint8_t setting_changed = 0U;
            switch (item_id)
            {
                case MITEM_EXP_MODE:
                {
                    uint8_t next_mode = (uint8_t)((ctx->cfg->exp_mode + 1U) % C3M1_EXP_MODE_COUNT);
                    c3m1_cfg_switch_exp_mode(ctx->cfg, next_mode);
                    menu_draw_list(ctx, &lut_cache, pg, sel, scroll_top);
                    setting_changed = 1U;
                    break;
                }

                case MITEM_COLOR_MODE:
                {
                    uint8_t ord = 0U;
                    for (uint8_t i = 0U; i < C3M1_COLOR_MODE_COUNT; i++)
                    {
                        if (s_color_mode_order[i] == ctx->cfg->color_mode)
                        {
                            ord = i;
                            break;
                        }
                    }
                    uint8_t next_cm = s_color_mode_order[(ord + 1U) % C3M1_COLOR_MODE_COUNT];
                    ctx->cfg->color_mode = next_cm;
                    uint8_t need_redraw = 0U;
                    if (C3M1_COLOR_IS_BUILTIN_LUT(next_cm))
                    {
                        if (ctx->cfg->lut_file[0] != '\0')
                        {
                            ctx->cfg->lut_file[0] = '\0';
                            need_redraw = 1U;
                        }
                        c3m1_lut_load_builtin_for_mode(next_cm);
                    }
                    else
                    {
                        if (ctx->cfg->lut_file[0] != '\0' || c3m1_lut_is_active())
                        {
                            ctx->cfg->lut_file[0] = '\0';
                            c3m1_lut_unload();
                            need_redraw = 1U;
                        }
                    }
                    if (need_redraw)
                    {
                        menu_draw_list(ctx, &lut_cache, pg, sel, scroll_top);
                    }
                    setting_changed = 1U;
                    break;
                }

                case MITEM_SD_LUT:
                {
                    if (!ctx->sd_ready || lut_cache.count == 0U)
                    {
                        if (!C3M1_COLOR_IS_BUILTIN_LUT(ctx->cfg->color_mode) &&
                            (ctx->cfg->lut_file[0] != '\0' || c3m1_lut_is_active()))
                        {
                            ctx->cfg->lut_file[0] = '\0';
                            c3m1_lut_unload();
                            setting_changed = 1U;
                        }
                        break;
                    }
                    uint8_t had_lut = (ctx->cfg->color_mode == C3M1_COLOR_COLOR &&
                                       (ctx->cfg->lut_file[0] != '\0' || c3m1_lut_is_active())) ? 1U : 0U;
                    int16_t cur_idx = -1;
                    if (ctx->cfg->color_mode == C3M1_COLOR_COLOR && c3m1_lut_is_active())
                    {
                        const char *af = c3m1_lut_active_file();
                        for (uint8_t i = 0U; i < lut_cache.count; i++)
                        {
                            if (menu_strcasecmp_ascii(lut_cache.files[i], af) == 0)
                            {
                                cur_idx = (int16_t)i;
                                break;
                            }
                        }
                    }
                    uint8_t loaded_ok = 0U;
                    int16_t probe     = cur_idx + 1;
                    while (probe < (int16_t)lut_cache.count)
                    {
                        if (c3m1_lut_load_file(lut_cache.files[probe]))
                        {
                            strncpy(ctx->cfg->lut_file, lut_cache.files[probe], C3M1_LUT_FILE_MAX - 1U);
                            ctx->cfg->lut_file[C3M1_LUT_FILE_MAX - 1U] = '\0';
                            ctx->cfg->color_mode = C3M1_COLOR_COLOR;
                            loaded_ok = 1U;
                            break;
                        }
                        probe++;
                    }
                    if (!loaded_ok)
                    {
                        ctx->cfg->lut_file[0] = '\0';
                        if (C3M1_COLOR_IS_BUILTIN_LUT(ctx->cfg->color_mode))
                        {
                            c3m1_lut_load_builtin_for_mode(ctx->cfg->color_mode);
                        }
                        else
                        {
                            c3m1_lut_unload();
                        }
                        if (cur_idx == -1)
                        {
                            if (had_lut)
                            {
                                menu_draw_list(ctx, &lut_cache, pg, sel, scroll_top);
                                setting_changed = 1U;
                            }
                            uint8_t lang = menu_lang(ctx);
                            menu_draw_footer(c3m1_tr(lang, STR_FT_CARD_ERR), RED, lang);
                            break;
                        }
                    }
                    menu_draw_list(ctx, &lut_cache, pg, sel, scroll_top);
                    setting_changed = 1U;
                    break;
                }

                case MITEM_LUT_STRENGTH:
                    ctx->cfg->lut_strength = (uint8_t)((ctx->cfg->lut_strength + 1U) % C3M1_LUT_STRENGTH_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_SAVE_MODE:
                    ctx->cfg->save_mode = (uint8_t)((ctx->cfg->save_mode + 1U) % C3M1_SAVE_MODE_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_DRIVE_MODE:
                    if (ctx->drive_mode != NULL)
                    {
                        *ctx->drive_mode = (uint8_t)((*ctx->drive_mode + 1U) % C3M1_DRIVE_MODE_COUNT);
                        if (*ctx->drive_mode != C3M1_DRIVE_SINGLE)
                        {
                            if (ctx->hdr_mode != NULL) *ctx->hdr_mode = C3M1_HDR_OFF;
                            if (ctx->jsr_mode != NULL) *ctx->jsr_mode = C3M1_JSR_OFF;
                            menu_draw_list(ctx, &lut_cache, pg, sel, scroll_top);
                        }
                        else
                        {
                            menu_draw_row(ctx, &lut_cache, (uint8_t)(sel - scroll_top), item_id, 1U);
                        }
                        menu_draw_footer(c3m1_tr(menu_lang(ctx), STR_FT_SESSION), CYAN, menu_lang(ctx));
                    }
                    break;

                case MITEM_SHUTTER_DIAL:
                    ctx->cfg->shutter_dial ^= 1U;
                    if (ctx->cfg->shutter_dial == C3M1_DIAL_MODE_RELATIVE &&
                        ctx->cfg->exp_mode == ctx->cur_exp_mode)
                    {
                        if (ctx->cfg->exp_mode == C3M1_EXP_A)
                        {
                            ctx->cfg->rel_dial_pos = (ctx->cur_dial_pos <= 15U) ? ctx->cur_dial_pos : 15U;
                        }
                        else if (ctx->cfg->exp_mode == C3M1_EXP_S && ctx->cur_dial_pos < 15U)
                        {
                            ctx->cfg->s_dial_pos = ctx->cur_dial_pos;
                        }
                        else if (ctx->cfg->exp_mode == C3M1_EXP_M && ctx->cur_dial_pos < 15U)
                        {
                            ctx->cfg->m_dial_pos = ctx->cur_dial_pos;
                        }
                    }
                    setting_changed = 1U;
                    break;

                case MITEM_HDR_MODE:
                    if (ctx->hdr_mode != NULL)
                    {
                        *ctx->hdr_mode = (uint8_t)((*ctx->hdr_mode + 1U) % C3M1_HDR_MODE_COUNT);
                        if (*ctx->hdr_mode != C3M1_HDR_OFF && ctx->drive_mode != NULL &&
                            *ctx->drive_mode != C3M1_DRIVE_SINGLE)
                        {
                            *ctx->drive_mode = C3M1_DRIVE_SINGLE;
                        }
                        menu_draw_row(ctx, &lut_cache, (uint8_t)(sel - scroll_top), item_id, 1U);
                        menu_draw_footer(c3m1_tr(menu_lang(ctx), STR_FT_SESSION), CYAN, menu_lang(ctx));
                    }
                    break;

                case MITEM_JSR_MODE:
                    if (ctx->jsr_mode != NULL)
                    {
                        *ctx->jsr_mode = (uint8_t)((*ctx->jsr_mode + 1U) % C3M1_JSR_MODE_COUNT);
                        if (*ctx->jsr_mode != C3M1_JSR_OFF && ctx->drive_mode != NULL &&
                            *ctx->drive_mode != C3M1_DRIVE_SINGLE)
                        {
                            *ctx->drive_mode = C3M1_DRIVE_SINGLE;
                        }
                        menu_draw_row(ctx, &lut_cache, (uint8_t)(sel - scroll_top), item_id, 1U);
                        menu_draw_footer(c3m1_tr(menu_lang(ctx), STR_FT_SESSION), CYAN, menu_lang(ctx));
                    }
                    break;

                case MITEM_WB_MODE:
                    ctx->cfg->wb_mode = (uint8_t)((ctx->cfg->wb_mode + 1U) % C3M1_WB_MODE_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_EV_COMP:
                {
                    uint8_t saved = menu_edit_ev_comp(ctx, had_sd, &last_act_tick);
                    if (ctx->sd_removed_in_menu || ctx->woke_from_sleep) goto menu_exit;
                    last_dial = key_read_shutter_dial();
                    menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                    if (saved)
                    {
                        setting_changed = 1U;
                    }
                    else
                    {
                        menu_draw_idle_footer(ctx);
                    }
                    break;
                }

                case MITEM_METER_MODE:
                    ctx->cfg->meter_mode = (uint8_t)((ctx->cfg->meter_mode + 1U) % C3M1_METER_MODE_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_MAX_ISO:
                    ctx->cfg->max_auto_iso = (uint8_t)((ctx->cfg->max_auto_iso + 1U) % C3M1_MAX_ISO_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_LENS_PROFILE:
                {
                    uint8_t next_prof = (uint8_t)((ctx->cfg->lens_profile + 1U) % C3M1_LENS_PROFILE_COUNT);
                    c3m1_cfg_apply_lens_profile(ctx->cfg, next_prof);
                    menu_draw_list(ctx, &lut_cache, pg, sel, scroll_top);
                    setting_changed = 1U;
                    break;
                }

                case MITEM_MIN_SHT:
                    ctx->cfg->min_auto_sht = (uint8_t)((ctx->cfg->min_auto_sht + 1U) % C3M1_MIN_SHT_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_LENS_FOCAL:
                {
                    uint8_t saved = menu_edit_lens_focal(ctx, had_sd, &last_act_tick);
                    if (ctx->sd_removed_in_menu || ctx->woke_from_sleep) goto menu_exit;
                    last_dial = key_read_shutter_dial();
                    menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                    if (saved)
                    {
                        setting_changed = 1U;
                    }
                    else
                    {
                        menu_draw_idle_footer(ctx);
                    }
                    break;
                }

                case MITEM_LENS_APERTURE:
                {
                    uint8_t saved = menu_edit_lens_aperture(ctx, had_sd, &last_act_tick);
                    if (ctx->sd_removed_in_menu || ctx->woke_from_sleep) goto menu_exit;
                    last_dial = key_read_shutter_dial();
                    menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                    if (saved)
                    {
                        setting_changed = 1U;
                    }
                    else
                    {
                        menu_draw_idle_footer(ctx);
                    }
                    break;
                }

                case MITEM_LENS_DIST:
                {
                    uint8_t saved = menu_edit_lens_dist(ctx, had_sd, &last_act_tick);
                    if (ctx->sd_removed_in_menu || ctx->woke_from_sleep) goto menu_exit;
                    last_dial = key_read_shutter_dial();
                    menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                    if (saved)
                    {
                        setting_changed = 1U;
                    }
                    else
                    {
                        menu_draw_idle_footer(ctx);
                    }
                    break;
                }

                case MITEM_LENS_VIG:
                {
                    uint8_t saved = menu_edit_lens_vig(ctx, had_sd, &last_act_tick);
                    if (ctx->sd_removed_in_menu || ctx->woke_from_sleep) goto menu_exit;
                    last_dial = key_read_shutter_dial();
                    menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                    if (saved)
                    {
                        setting_changed = 1U;
                    }
                    else
                    {
                        menu_draw_idle_footer(ctx);
                    }
                    break;
                }

                case MITEM_LENS_CENTER:
                {
                    uint8_t saved = menu_edit_lens_center(ctx, had_sd, &last_act_tick);
                    if (ctx->sd_removed_in_menu || ctx->woke_from_sleep) goto menu_exit;
                    last_dial = key_read_shutter_dial();
                    menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                    if (saved)
                    {
                        setting_changed = 1U;
                    }
                    else
                    {
                        menu_draw_idle_footer(ctx);
                    }
                    break;
                }

                case MITEM_INCAM_DIST:
                    ctx->cfg->lens_dist_incam ^= 1U;
                    setting_changed = 1U;
                    break;

                case MITEM_HIGH_ISO_NR:
                    ctx->cfg->high_iso_nr ^= 1U;
                    setting_changed = 1U;
                    break;

                case MITEM_ANTI_ALIAS:
                    ctx->cfg->anti_alias ^= 1U;
                    setting_changed = 1U;
                    break;

                case MITEM_FLICKER:
                    ctx->cfg->flicker_mode = (uint8_t)((ctx->cfg->flicker_mode + 1U) % C3M1_FLICKER_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_FOCUS_AID:
                    ctx->cfg->focus_aid = (uint8_t)((ctx->cfg->focus_aid + 1U) % C3M1_FOCUS_AID_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_PEAK_COLOR:
                    ctx->cfg->peak_color = (uint8_t)((ctx->cfg->peak_color + 1U) % C3M1_PEAK_COLOR_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_HISTOGRAM:
                    ctx->cfg->hist_en = (uint8_t)((ctx->cfg->hist_en + 1U) % C3M1_HIST_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_GRID:
                    ctx->cfg->grid_en = (uint8_t)((ctx->cfg->grid_en + 1U) % C3M1_GRID_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_LUT_PREVIEW:
                    ctx->cfg->lut_vf_mode = (ctx->cfg->lut_vf_mode == C3M1_LUT_VF_ON)
                                            ? C3M1_LUT_VF_OFF : C3M1_LUT_VF_ON;
                    setting_changed = 1U;
                    break;

                case MITEM_LANGUAGE:
                    ctx->cfg->language = (uint8_t)((ctx->cfg->language + 1U) % C3M1_LANG_COUNT);
                    menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                    setting_changed = 1U;
                    break;

                case MITEM_BAT_DISP:
                    ctx->cfg->bat_disp = (uint8_t)((ctx->cfg->bat_disp + 1U) % C3M1_BAT_DISP_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_FILM_LEVER:
                    ctx->cfg->film_lever = (uint8_t)((ctx->cfg->film_lever + 1U) % C3M1_FILM_LEVER_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_AUTO_SLEEP:
                    ctx->cfg->auto_sleep = (uint8_t)((ctx->cfg->auto_sleep + 1U) % C3M1_AUTO_SLEEP_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_BOOT_CLOCK:
                    ctx->cfg->boot_clock = (uint8_t)((ctx->cfg->boot_clock + 1U) % C3M1_BOOT_CLOCK_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_PB_SKIP_BRK:
                    ctx->cfg->pb_skip_brk = (uint8_t)((ctx->cfg->pb_skip_brk + 1U) % C3M1_PB_SKIP_BRK_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_DEL_HDR_BRK:
                    ctx->cfg->del_hdr_brk = (uint8_t)((ctx->cfg->del_hdr_brk + 1U) % C3M1_DEL_HDR_BRK_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_FORMAT_SD:
                {
                    uint8_t fmt_res = menu_do_format_sd(ctx, &lut_cache, had_sd, &last_act_tick);
                    if (ctx->sd_removed_in_menu || ctx->woke_from_sleep) goto menu_exit;
                    if (ctx->sd_ready) had_sd = 1U;
                    if (fmt_res == 1U) dirty = 0U;
                    else if (fmt_res == 2U) dirty = 1U;
                    last_dial = key_read_shutter_dial();
                    menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                    menu_draw_idle_footer(ctx);
                    break;
                }

                case MITEM_CNT_FORMAT:
                    if (ctx->is_low_bat_fn())
                    {
                        uint8_t lang = menu_lang(ctx);
                        menu_draw_footer(c3m1_tr(lang, STR_FT_LOW_BAT), RED, lang);
                    }
                    else if (ctx->get_cnt_mode_fn != NULL && ctx->set_cnt_mode_fn != NULL)
                    {
                        uint8_t lang      = menu_lang(ctx);
                        uint8_t next_mode = (ctx->get_cnt_mode_fn() == 0U) ? 1U : 0U;
                        if (ctx->set_cnt_mode_fn(next_mode))
                        {
                            menu_draw_row(ctx, &lut_cache, (uint8_t)(sel - scroll_top), item_id, 1U);
                            menu_draw_footer(c3m1_tr(lang, (next_mode != 0U) ? STR_VAL_CNT_WL : STR_VAL_CNT_STOCK), YELLOW, lang);
                        }
                        else
                        {
                            menu_draw_footer(c3m1_tr(lang, STR_FT_FLASH_ERR), RED, lang);
                        }
                    }
                    break;

                case MITEM_DEBUG_INFO:
                    ctx->cfg->debug_info = (uint8_t)((ctx->cfg->debug_info + 1U) % C3M1_DEBUG_INFO_COUNT);
                    setting_changed = 1U;
                    break;

                case MITEM_SD_INFO:
                    menu_show_system_info(ctx, had_sd, &last_act_tick);
                    if (ctx->sd_removed_in_menu || ctx->woke_from_sleep) goto menu_exit;
                    last_dial = key_read_shutter_dial();
                    menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                    menu_draw_idle_footer(ctx);
                    break;

#if defined(C3M1_APP_BUILD)
                case MITEM_FW_UPDATE:
                    if (ctx->run_fw_update_fn != NULL)
                    {
                        ctx->run_fw_update_fn(ctx, had_sd, &last_act_tick);
                        if (ctx->sd_removed_in_menu || ctx->woke_from_sleep) goto menu_exit;
                        last_dial = key_read_shutter_dial();
                        menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                        menu_draw_idle_footer(ctx);
                    }
                    break;
#endif

                case MITEM_SWD_LINK:
                    if (ctx->run_swd_link_fn != NULL)
                    {
                        ctx->run_swd_link_fn(ctx, had_sd, &last_act_tick);
                        if (ctx->sd_removed_in_menu || ctx->woke_from_sleep) goto menu_exit;
                        /* Refresh active SD LUT in case PC LINK (SWD or Optical RX) overwrote it */
                        if (ctx->sd_ready && ctx->cfg->color_mode == C3M1_COLOR_COLOR && ctx->cfg->lut_file[0] != '\0')
                        {
                            if (!c3m1_lut_load_file(ctx->cfg->lut_file))
                            {
                                c3m1_lut_unload();
                            }
                        }
                        last_dial = key_read_shutter_dial();
                        menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                        menu_draw_idle_footer(ctx);
                    }
                    break;

                case MITEM_DARK_CAL:
                    if (ctx->run_dark_cal_fn != NULL)
                    {
                        ctx->run_dark_cal_fn(ctx, had_sd, &last_act_tick);
                        if (ctx->sd_removed_in_menu || ctx->woke_from_sleep) goto menu_exit;
                        last_dial = key_read_shutter_dial();
                        menu_draw_page(ctx, &lut_cache, cur_page, sel, scroll_top);
                        menu_draw_idle_footer(ctx);
                    }
                    break;

                case MITEM_EXIT:
                    goto menu_exit;

                default:
                    break;
            }

            if (setting_changed)
            {
                uint8_t lang = menu_lang(ctx);
                if (item_id != MITEM_LANGUAGE)
                {
                    menu_draw_row(ctx, &lut_cache, (uint8_t)(sel - scroll_top), item_id, 1U);
                }
                if (!ctx->sd_ready)
                {
                    menu_draw_footer(c3m1_tr(lang, STR_FT_UNSAVED), ORANGE, lang);
                }
                else if (ctx->is_low_bat_fn())
                {
                    dirty = 1U;
                    menu_draw_footer(c3m1_tr(lang, STR_FT_LOW_BAT), RED, lang);
                }
                else if (c3m1_cfg_save(ctx->cfg))
                {
                    dirty = 0U;
                    menu_draw_footer(c3m1_tr(lang, STR_FT_SAVED), YELLOW, lang);
                }
                else
                {
                    dirty = 1U;
                    menu_draw_footer(c3m1_tr(lang, STR_FT_CARD_ERR), RED, lang);
                }
            }
        }

        delay_ms(10);
    }

menu_exit:
    if (dirty && ctx->sd_ready && !ctx->sd_removed_in_menu && !ctx->woke_from_sleep &&
        ctx->is_sd_present_fn() && !ctx->is_low_bat_fn())
    {
        c3m1_cfg_save(ctx->cfg);
    }

    if (ctx->woke_from_sleep)
    {
        return;
    }

    /* Wait for all top buttons to be released before returning so SHOT never triggers a photo */
    uint32_t t0 = HAL_GetTick();
    while (key_any_top_button_pressed() && (HAL_GetTick() - t0) < 1000U)
    {
        delay_ms(10);
    }
    key_init_state();
    lcd_clear(BLACK);
}

static void clock_ui_draw_box(uint16_t x0, uint16_t x1, const char *label, const char *val,
                              uint8_t active, uint8_t lang)
{
    uint16_t bg     = active ? MENU_COL_SEL_BG : BLACK;
    uint16_t border = active ? YELLOW : MENU_COL_DIVIDER;
    uint16_t lcol   = active ? CYAN : MENU_COL_DIM;
    uint16_t vcol   = active ? YELLOW : WHITE;

    /* Label centered above box */
    ui_draw_text_center(x0, x1, 62U, 16U, label, lcol, BLACK, lang);

    /* Value box (y = 84..134) */
    lcd_fill(x0, 84U, x1, 134U, bg);
    lcd_draw_rectangle(x0, 84U, x1, 134U, border);
    if (active)
    {
        lcd_draw_rectangle((uint16_t)(x0 + 1U), 85U, (uint16_t)(x1 - 1U), 133U, YELLOW);
    }

    size_t   vlen = strlen(val);
    uint16_t vw   = (uint16_t)(vlen * 12U);
    uint16_t vx   = (uint16_t)(x0 + ((x1 - x0 + 1U) - vw) / 2U);
    g_back_color = bg;
    lcd_show_string(vx, 97U, vw, 24U, 24U, val, vcol);
}

static void clock_ui_draw_page(const c3m1_datetime_t *dt, uint8_t step, uint8_t lang)
{
    uint8_t page = (step < 3U) ? 0U : 1U;
    char s0[8], s1[8], s2[8], ctx_line[40];

    menu_draw_header(c3m1_tr(lang, (page == 0U) ? STR_CLK_SET_DATE : STR_CLK_SET_TIME),
                     c3m1_tr(lang, (step == 5U) ? STR_HINT_CLK_HDR_DONE : STR_HINT_CLK_HDR_NEXT),
                     lang);

    lcd_fill(0U, 25U, 319U, 217U, BLACK);

    if (page == 0U)
    {
        snprintf(s0, sizeof(s0), "%04u", (unsigned int)dt->year);
        snprintf(s1, sizeof(s1), "%02u", (unsigned int)dt->month);
        snprintf(s2, sizeof(s2), "%02u", (unsigned int)dt->day);

        clock_ui_draw_box( 35U, 109U, c3m1_tr(lang, STR_CLK_YEAR), s0, (step == 0U) ? 1U : 0U, lang);
        clock_ui_draw_box(139U, 197U, c3m1_tr(lang, STR_CLK_MON),  s1, (step == 1U) ? 1U : 0U, lang);
        clock_ui_draw_box(227U, 285U, c3m1_tr(lang, STR_CLK_DAY),  s2, (step == 2U) ? 1U : 0U, lang);

        g_back_color = BLACK;
        lcd_show_string(118U, 97U, 12U, 24U, 24U, "-", MENU_COL_DIM);
        lcd_show_string(206U, 97U, 12U, 24U, 24U, "-", MENU_COL_DIM);

        snprintf(ctx_line, sizeof(ctx_line), "%s  %02u:%02u:%02u",
                 c3m1_tr(lang, STR_CLK_TIME_LBL),
                 (unsigned int)dt->hour, (unsigned int)dt->min, (unsigned int)dt->sec);
    }
    else
    {
        snprintf(s0, sizeof(s0), "%02u", (unsigned int)dt->hour);
        snprintf(s1, sizeof(s1), "%02u", (unsigned int)dt->min);
        snprintf(s2, sizeof(s2), "%02u", (unsigned int)dt->sec);

        clock_ui_draw_box( 38U, 101U, c3m1_tr(lang, STR_CLK_HOUR), s0, (step == 3U) ? 1U : 0U, lang);
        clock_ui_draw_box(128U, 191U, c3m1_tr(lang, STR_CLK_MIN),  s1, (step == 4U) ? 1U : 0U, lang);
        clock_ui_draw_box(218U, 281U, c3m1_tr(lang, STR_CLK_SEC),  s2, (step == 5U) ? 1U : 0U, lang);

        g_back_color = BLACK;
        lcd_show_string(109U, 97U, 12U, 24U, 24U, ":", MENU_COL_DIM);
        lcd_show_string(199U, 97U, 12U, 24U, 24U, ":", MENU_COL_DIM);

        snprintf(ctx_line, sizeof(ctx_line), "%s  %04u-%02u-%02u",
                 c3m1_tr(lang, STR_CLK_DATE_LBL),
                 (unsigned int)dt->year, (unsigned int)dt->month, (unsigned int)dt->day);
    }

    ui_draw_text_center(0U, 319U, 160U, 16U, ctx_line, MENU_COL_DIM, BLACK, lang);

    /* Footer hint bar */
    lcd_fill(0U, 218U, 319U, 239U, BLACK);
    lcd_draw_hline(0U, 218U, 320U, MENU_COL_DIVIDER);
    const char *hint = c3m1_tr(lang, (step == 0U) ? STR_HINT_CLK_NEXT_FIRST
                                   : (step == 5U) ? STR_HINT_CLK_DONE
                                                  : STR_HINT_CLK_NEXT);
    ui_draw_text_center(0U, 319U, 223U, 12U, hint, CYAN, BLACK, lang);
}

static uint8_t wrap_range(int32_t v, int32_t lo, int32_t hi)
{
    int32_t span = hi - lo + 1;
    while (v < lo) v += span;
    while (v > hi) v -= span;
    return (uint8_t)v;
}

uint8_t c3m1_menu_set_clock_ui(c3m1_datetime_t *dt, uint8_t lang, c3m1_opt_time_sync_fn opt_sync_fn)
{
    uint8_t step = 0U; /* 0:YEAR, 1:MON, 2:DAY, 3:HOUR, 4:MIN, 5:SEC */
    if (lang >= C3M1_LANG_COUNT) lang = C3M1_LANG_EN;

    key_init_state();
    clock_ui_draw_page(dt, step, lang);
    /* Settle BCD dial debounce AFTER key_init_state() so power-on noise never jumps YEAR */
    for (uint8_t k = 0U; k < 9U; k++)
    {
        delay_ms(10);
        (void)key_read_shutter_dial();
    }
    uint8_t  last_dial     = key_read_shutter_dial();
    uint32_t last_act_tick = HAL_GetTick();

    while (step < 6U)
    {
        if (c3m1_power_service_modal(&last_act_tick))
        {
            return 0U; /* Exited via sleep wake; do not clobber sleep-advanced clock */
        }

        uint8_t dial_now = key_read_shutter_dial();
        int8_t  dd       = dial_wrap_delta(last_dial, dial_now);
        if (dd != 0)
        {
            last_dial     = dial_now;
            last_act_tick = HAL_GetTick();
            switch (step)
            {
                case 0U:
                {
                    int32_t ny = (int32_t)dt->year + (int32_t)dd;
                    if (ny < (int32_t)C3M1_CLOCK_YEAR_MIN) ny = (int32_t)C3M1_CLOCK_YEAR_MIN;
                    if (ny > (int32_t)C3M1_CLOCK_YEAR_MAX) ny = (int32_t)C3M1_CLOCK_YEAR_MAX;
                    dt->year = (uint16_t)ny;
                    uint8_t max_d = c3m1_clock_days_in_month(dt->year, dt->month);
                    if (dt->day > max_d) dt->day = max_d;
                    break;
                }
                case 1U:
                {
                    dt->month = wrap_range((int32_t)dt->month + (int32_t)dd, 1, 12);
                    uint8_t max_d = c3m1_clock_days_in_month(dt->year, dt->month);
                    if (dt->day > max_d) dt->day = max_d;
                    break;
                }
                case 2U:
                {
                    uint8_t max_d = c3m1_clock_days_in_month(dt->year, dt->month);
                    dt->day = wrap_range((int32_t)dt->day + (int32_t)dd, 1, (int32_t)max_d);
                    break;
                }
                case 3U:
                    dt->hour = wrap_range((int32_t)dt->hour + (int32_t)dd, 0, 23);
                    break;
                case 4U:
                    dt->min = wrap_range((int32_t)dt->min + (int32_t)dd, 0, 59);
                    break;
                case 5U:
                    dt->sec = wrap_range((int32_t)dt->sec + (int32_t)dd, 0, 59);
                    break;
                default:
                    break;
            }
            clock_ui_draw_page(dt, step, lang);
        }

        uint8_t evts = key_poll_events();
        if (evts != BTN_EVT_NONE || key_any_top_button_pressed())
        {
            last_act_tick = HAL_GetTick();
        }
        if (evts & BTN_EVT_SHOT)
        {
            step++;
            if (step < 6U)
            {
                clock_ui_draw_page(dt, step, lang);
            }
        }
        else if (evts & BTN_EVT_4X)
        {
            if (step > 0U)
            {
                step--;
                clock_ui_draw_page(dt, step, lang);
            }
        }
        else if ((evts & BTN_EVT_FILM_LONG) && opt_sync_fn != NULL)
        {
            uint8_t sync_rc = opt_sync_fn(dt, &last_act_tick);
            if (sync_rc == 2U)
            {
                return 0U; /* Woke from sleep */
            }
            if (sync_rc == 1U)
            {
                lcd_clear(BLACK);
                return 1U; /* Optical time synced -> apply immediately */
            }
            /* Cancelled via short-press ASA -> redraw boot date/time setup */
            clock_ui_draw_page(dt, step, lang);
            last_dial = key_read_shutter_dial();
        }

        delay_ms(10);
    }

    /* Wait for buttons released so confirming SEC never triggers an immediate photo */
    uint32_t t0 = HAL_GetTick();
    while (key_any_top_button_pressed() && (HAL_GetTick() - t0) < 1000U)
    {
        delay_ms(10);
    }
    key_init_state();
    lcd_clear(BLACK);
    return 1U;
}
