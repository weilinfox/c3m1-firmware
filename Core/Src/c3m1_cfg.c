/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_cfg.c
 * @brief       SD-card binary configuration loader/saver (0:CAYE_CFG/c3m1.cfg).
 */

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "c3m1_cfg.h"
#include "c3m1_clock.h"
#include "c3m1_jpeg.h"
#include "c3m1_log.h"
#include "fatfs.h"
#include "fw_version.h"
#include "../../BSP/OV7725/ov7725.h"
#if defined(C3M1_APP_BUILD)
#include "c3m1_bl_api.h"
#endif

_Static_assert(sizeof(c3m1_cfg_t) == 80U, "c3m1_cfg_t must remain 80 bytes");
_Static_assert(offsetof(c3m1_cfg_t, saved_epoch) == 28U, "c3m1_cfg_t.saved_epoch ABI offset changed");
_Static_assert(offsetof(c3m1_cfg_t, lens_focal_mm) == 36U, "c3m1_cfg_t.lens_focal_mm ABI offset changed");
_Static_assert(offsetof(c3m1_cfg_t, mode_ev_comp) == 52U, "c3m1_cfg_t.mode_ev_comp ABI offset changed");
_Static_assert(offsetof(c3m1_cfg_t, lut_file) == 60U, "c3m1_cfg_t.lut_file ABI offset changed");
_Static_assert(offsetof(c3m1_cfg_t, crc32) == 76U, "c3m1_cfg_t.crc32 ABI offset changed");
_Static_assert(sizeof(c3m1_darkcal_t) == 44U, "c3m1_darkcal_t must remain 44 bytes");
_Static_assert(offsetof(c3m1_darkcal_t, crc32) == 40U, "c3m1_darkcal_t.crc32 offset changed");

static const c3m1_lens_profile_t s_lens_profiles[C3M1_LENS_PROFILE_COUNT] = {
    /* 0: CUSTOM (default: keeps current FOCAL/APERTURE/DIST/VIG unchanged, omits EXIF LensModel) */
    {
        .menu_label = "CUSTOM",
        .exif_name  = NULL,
        .focal_mm   = 0U,
        .fnum_x10   = 0U,
        .distort    = 0,
        .vignette   = 0U,
    },
    /* 1: Stock C3M1 ~54mm-eq lens (6mm f/1.6, Exp 6 kr1 = -0.072, Exp 7 vignette k0 = +1.15) */
    {
        .menu_label = "C3M1 6mm F1.6",
        .exif_name  = "C3M1 6mm F1.6",
        .focal_mm   = 6U,
        .fnum_x10   = 16U,
        .distort    = -36, /* -36 * 0.002 = -0.072 */
        .vignette   = 23U, /*  23 * 0.05  = +1.15  */
    },
    /* 2: Wide C3M1 ~36mm-eq lens (4mm f/2.1, kr1 = -0.100, flat-field vignette k0 = +1.30) */
    {
        .menu_label = "C3M1 4mm F2.1",
        .exif_name  = "C3M1 4mm F2.1",
        .focal_mm   = 4U,
        .fnum_x10   = 21U,
        .distort    = -50, /* -50 * 0.002 = -0.100 */
        .vignette   = 26U, /*  26 * 0.05  = +1.30  */
    },
};

c3m1_cfg_t     g_cfg;
c3m1_darkcal_t g_darkcal;
uint8_t        g_darkcal_valid = 0U;

static uint32_t crc32_ieee(const uint8_t *data, size_t len)
{
#if defined(C3M1_APP_BUILD)
    return C3M1_BL->crc32_update(0UL, data, (uint32_t)len);
#else
    uint32_t crc = 0xFFFFFFFFUL;
    for (size_t i = 0; i < len; i++)
    {
        crc ^= (uint32_t)data[i];
        for (uint8_t b = 0; b < 8U; b++)
        {
            crc = (crc & 1UL) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
        }
    }
    return ~crc;
#endif
}

static void cfg_stamp_header_and_crc(c3m1_cfg_t *cfg)
{
    cfg->magic       = C3M1_CFG_MAGIC;
    cfg->schema_ver  = C3M1_CFG_SCHEMA;
    cfg->struct_size = (uint16_t)sizeof(c3m1_cfg_t);
    cfg->fw_major    = FW_VER_MAJOR;
    cfg->fw_minor    = FW_VER_MINOR;
    cfg->fw_patch    = FW_VER_PATCH;
    cfg->crc32       = crc32_ieee((const uint8_t *)cfg, offsetof(c3m1_cfg_t, crc32));
}

void c3m1_cfg_set_defaults(c3m1_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->iso_idx      = 0U; /* A-mode ISO: AUTO */
    cfg->max_auto_iso = 2U; /* 1600 */
    cfg->min_auto_sht = 1U; /* 1/50 */
    cfg->flicker_mode = 0U; /* 50HZ */
    cfg->bat_disp     = 0U; /* VOLT */
    cfg->film_lever   = 1U; /* ON */
    cfg->hist_en      = 1U; /* ON */
    cfg->peak_color   = 0U; /* RED */
    cfg->grid_en      = 0U; /* OFF */
    cfg->save_mode    = C3M1_SAVE_DNG; /* DNG only */
    cfg->wb_mode      = C3M1_WB_AUTO;  /* AUTO WB */
    cfg->debug_info   = 0U;            /* Debug overlay OFF */
    cfg->ev_comp      = C3M1_EV_COMP_ZERO; /* 0.0 EV */
    cfg->meter_mode   = C3M1_METER_STD;    /* STD multi-zone */
    cfg->auto_sleep   = C3M1_AUTO_SLEEP_DEFAULT; /* 10M */
    cfg->boot_clock   = 1U;                /* Prompt date/time on boot */
    cfg->saved_epoch  = 0UL;               /* Unset -> seed from build time on first boot */
    cfg->pb_skip_brk   = 0U;               /* Show all HDR frames in playback by default */
    cfg->del_hdr_brk   = 0U;               /* Keep HDR _0.._3 bracket frames by default */
    cfg->lens_profile    = C3M1_LENS_PROFILE_UNKNOWN;
    cfg->lens_distort    = 0;                       /* Lens geometric distortion correction OFF (0) */
    cfg->lens_vignette   = 0U;                      /* Lens radial vignetting compensation OFF (0) */
    cfg->lens_focal_mm   = C3M1_LENS_FOCAL_DEFAULT; /* Default 6mm (EQ 54mm) */
    cfg->lens_fnum_x10   = 0U;                      /* Default F0 (writes EXIF FNumber 0/1) */
    cfg->lens_dist_incam = 0U;                      /* Default OFF: DNG OpcodeList3 only */
    cfg->high_iso_nr     = 1U;                      /* Default ON (ISO-adaptive JPEG + DNG playback NR) */
    cfg->anti_alias      = 1U;                      /* Default ON (unified VF + still AA) */
    cfg->color_mode      = C3M1_COLOR_COLOR;        /* Default full color */
    cfg->lens_cx_off     = 0;                       /* Default centered optical X (320) */
    cfg->lens_cy_off     = 0;                       /* Default centered optical Y (240) */
    cfg->shutter_dial    = C3M1_DIAL_MODE_MARKED;   /* Default follow physical silkscreen markings */
    cfg->rel_dial_pos    = 15U;                     /* Default AUTO in A */
    cfg->exp_mode        = C3M1_EXP_A;              /* Default A (native dial 0..15 + ASA AUTO/100..1600) */
    cfg->man_iso_idx     = 1U;                      /* Default M-mode manual ISO 100 */
    cfg->s_dial_pos      = 15U;                     /* Unset -> seed nearest manual shutter on first S entry */
    cfg->m_dial_pos      = 15U;                     /* Unset -> seed nearest manual shutter on first M entry */
    for (uint8_t m = 0U; m < C3M1_EXP_MODE_COUNT; m++)
    {
        cfg->mode_ev_comp[m] = C3M1_EV_COMP_ZERO;   /* 0.0 EV default per mode */
    }
    cfg->language        = C3M1_LANG_EN;            /* Default English UI */
    cfg->lut_strength    = C3M1_LUT_STRENGTH_100;   /* Default 100% SD LUT strength */
    cfg->lut_vf_mode     = C3M1_LUT_VF_ON;          /* Default live viewfinder 3D LUT monitoring ON */
    cfg->focus_aid       = C3M1_FOCUS_AID_PEAKING;  /* Default full-frame 1px focus peaking */
    cfg->lut_file[0]     = '\0';                    /* Default SD LUT OFF */
    cfg_stamp_header_and_crc(cfg);
}

static uint8_t cfg_sanitize_fields(c3m1_cfg_t *cfg)
{
    uint8_t fixed = 0U;
    if (cfg->iso_idx >= OV7725_ISO_COUNT)                { cfg->iso_idx         = 0U;                        fixed = 1U; }
    if (cfg->max_auto_iso    >= C3M1_MAX_ISO_COUNT)      { cfg->max_auto_iso    = 2U;                        fixed = 1U; }
    if (cfg->min_auto_sht    >= C3M1_MIN_SHT_COUNT)      { cfg->min_auto_sht    = 1U;                        fixed = 1U; }
    if (cfg->flicker_mode    >= C3M1_FLICKER_COUNT)      { cfg->flicker_mode    = 0U;                        fixed = 1U; }
    if (cfg->bat_disp        >= C3M1_BAT_DISP_COUNT)     { cfg->bat_disp        = 0U;                        fixed = 1U; }
    if (cfg->film_lever      >= C3M1_FILM_LEVER_COUNT)   { cfg->film_lever      = 1U;                        fixed = 1U; }
    if (cfg->hist_en         >= C3M1_HIST_COUNT)         { cfg->hist_en         = 1U;                        fixed = 1U; }
    if (cfg->peak_color      >= C3M1_PEAK_COLOR_COUNT)   { cfg->peak_color      = 0U;                        fixed = 1U; }
    if (cfg->grid_en         >= C3M1_GRID_COUNT)         { cfg->grid_en         = 0U;                        fixed = 1U; }
    if (cfg->save_mode       >= C3M1_SAVE_MODE_COUNT)    { cfg->save_mode       = C3M1_SAVE_DNG;             fixed = 1U; }
    if (cfg->wb_mode         >= C3M1_WB_MODE_COUNT)      { cfg->wb_mode         = C3M1_WB_AUTO;              fixed = 1U; }
    if (cfg->debug_info      >= C3M1_DEBUG_INFO_COUNT)   { cfg->debug_info      = 0U;                        fixed = 1U; }
    if (cfg->ev_comp         >= C3M1_EV_COMP_COUNT)      { cfg->ev_comp         = C3M1_EV_COMP_ZERO;         fixed = 1U; }
    if (cfg->meter_mode      >= C3M1_METER_MODE_COUNT)   { cfg->meter_mode      = C3M1_METER_STD;            fixed = 1U; }
    if (cfg->auto_sleep      >= C3M1_AUTO_SLEEP_COUNT)   { cfg->auto_sleep      = C3M1_AUTO_SLEEP_DEFAULT;   fixed = 1U; }
    if (cfg->boot_clock      >= C3M1_BOOT_CLOCK_COUNT)   { cfg->boot_clock      = 1U;                        fixed = 1U; }
    if (cfg->pb_skip_brk     >= C3M1_PB_SKIP_BRK_COUNT)  { cfg->pb_skip_brk     = 0U;                        fixed = 1U; }
    if (cfg->del_hdr_brk     >= C3M1_DEL_HDR_BRK_COUNT)  { cfg->del_hdr_brk     = 0U;                        fixed = 1U; }
    if (cfg->lens_distort    < C3M1_LENS_DIST_MIN ||
        cfg->lens_distort    > C3M1_LENS_DIST_MAX)       { cfg->lens_distort    = 0;                         fixed = 1U; }
    if (cfg->lens_vignette   > C3M1_LENS_VIG_MAX)        { cfg->lens_vignette   = 0U;                        fixed = 1U; }
    if (cfg->lens_focal_mm   > C3M1_LENS_FOCAL_MAX_MM)   { cfg->lens_focal_mm   = C3M1_LENS_FOCAL_DEFAULT;   fixed = 1U; }
    if (cfg->lens_fnum_x10   > C3M1_LENS_FNUM_MAX_X10)   { cfg->lens_fnum_x10   = 0U;                        fixed = 1U; }
    if (cfg->lens_dist_incam >= C3M1_LENS_DIST_INCAM_CNT){ cfg->lens_dist_incam = 0U;                        fixed = 1U; }
    if (cfg->high_iso_nr     >= C3M1_HIGH_ISO_NR_COUNT)  { cfg->high_iso_nr     = 1U;                        fixed = 1U; }
    if (cfg->anti_alias      >= C3M1_ANTI_ALIAS_COUNT)   { cfg->anti_alias      = 1U;                        fixed = 1U; }
    if (cfg->color_mode      >= C3M1_COLOR_MODE_COUNT)   { cfg->color_mode      = C3M1_COLOR_COLOR;          fixed = 1U; }
    if (cfg->lens_cx_off     < C3M1_LENS_CTR_MIN ||
        cfg->lens_cx_off     > C3M1_LENS_CTR_MAX)        { cfg->lens_cx_off     = 0;                         fixed = 1U; }
    if (cfg->lens_cy_off     < C3M1_LENS_CTR_MIN ||
        cfg->lens_cy_off     > C3M1_LENS_CTR_MAX)        { cfg->lens_cy_off     = 0;                         fixed = 1U; }
    if (cfg->shutter_dial    >= C3M1_DIAL_MODE_COUNT)    { cfg->shutter_dial    = C3M1_DIAL_MODE_MARKED;     fixed = 1U; }
    if (cfg->rel_dial_pos    > 15U)                      { cfg->rel_dial_pos    = 15U;                       fixed = 1U; }
    if (cfg->exp_mode        >= C3M1_EXP_MODE_COUNT)     { cfg->exp_mode        = C3M1_EXP_A;                fixed = 1U; }
    if (cfg->man_iso_idx < 1U ||
        cfg->man_iso_idx     >= OV7725_ISO_COUNT)        { cfg->man_iso_idx     = 1U;                        fixed = 1U; }
    if (cfg->s_dial_pos      > 15U)                      { cfg->s_dial_pos      = 15U;                       fixed = 1U; }
    if (cfg->m_dial_pos      > 15U)                      { cfg->m_dial_pos      = 15U;                       fixed = 1U; }
    for (uint8_t m = 0U; m < C3M1_EXP_MODE_COUNT; m++)
    {
        if (cfg->mode_ev_comp[m] >= C3M1_EV_COMP_COUNT)
        {
            cfg->mode_ev_comp[m] = C3M1_EV_COMP_ZERO;
            fixed = 1U;
        }
    }
    if (cfg->ev_comp != cfg->mode_ev_comp[cfg->exp_mode])
    {
        cfg->ev_comp = cfg->mode_ev_comp[cfg->exp_mode];
        fixed = 1U;
    }
    if (cfg->language        >= C3M1_LANG_COUNT)         { cfg->language        = C3M1_LANG_EN;              fixed = 1U; }
    if (cfg->lut_strength    >= C3M1_LUT_STRENGTH_COUNT) { cfg->lut_strength    = C3M1_LUT_STRENGTH_100;     fixed = 1U; }
    if (cfg->lut_vf_mode     >= C3M1_LUT_VF_COUNT)       { cfg->lut_vf_mode     = C3M1_LUT_VF_ON;            fixed = 1U; }
    if (cfg->focus_aid       >= C3M1_FOCUS_AID_COUNT)    { cfg->focus_aid       = C3M1_FOCUS_AID_PEAKING;    fixed = 1U; }
    if (cfg->lut_file[C3M1_LUT_FILE_MAX - 1U] != '\0')
    {
        cfg->lut_file[C3M1_LUT_FILE_MAX - 1U] = '\0';
        fixed = 1U;
    }
    for (uint8_t i = 0U; cfg->lut_file[i] != '\0'; i++)
    {
        unsigned char c = (unsigned char)cfg->lut_file[i];
        if (c < 0x20U || c > 0x7EU || c == '/' || c == '\\' || c == ':')
        {
            cfg->lut_file[0] = '\0';
            fixed = 1U;
            break;
        }
    }
    if (cfg->color_mode != C3M1_COLOR_COLOR && cfg->lut_file[0] != '\0')
    {
        cfg->lut_file[0] = '\0';
        fixed = 1U;
    }
    if (cfg->lens_profile    >= C3M1_LENS_PROFILE_COUNT) { cfg->lens_profile    = C3M1_LENS_PROFILE_UNKNOWN; fixed = 1U; }
    if (cfg->lens_profile != C3M1_LENS_PROFILE_UNKNOWN)
    {
        const c3m1_lens_profile_t *p = &s_lens_profiles[cfg->lens_profile];
        if (cfg->lens_focal_mm != p->focal_mm || cfg->lens_fnum_x10 != p->fnum_x10)
        {
            cfg->lens_profile = C3M1_LENS_PROFILE_UNKNOWN;
            fixed = 1U;
        }
    }
    if (cfg->saved_epoch > C3M1_CLOCK_EPOCH_MAX)
    {
        cfg->saved_epoch = C3M1_CLOCK_EPOCH_MAX;
        fixed = 1U;
    }
    return fixed;
}

static const char s_cfg_tmp_path[] = C3M1_CFG_DIR "/c3m1.tmp";

/* Borrow top 572 B of idle 34 KB s_work_buf for FIL (-572 B stack, 0 B .bss) */
static FIL *cfg_acquire_fil(void)
{
    uint32_t scratch_sz = 0UL;
    uint8_t *scratch = c3m1_jpeg_get_scratch_buf(&scratch_sz);
    uint32_t need = (uint32_t)((sizeof(FIL) + 7U) & ~7U);
    if (scratch == NULL || scratch_sz < (need + 8UL)) return NULL;
    return (FIL *)(void *)(scratch + ((scratch_sz - need) & ~7UL));
}

/* Preserve valid in-RAM config (e.g. hot-inserting a blank/unconfigured card while powered on);
 * falls back to factory defaults only if *cfg has not yet been initialized (cold boot already sets defaults). */
static void cfg_keep_ram_or_default(c3m1_cfg_t *cfg)
{
    if (cfg->magic != C3M1_CFG_MAGIC ||
        cfg->struct_size != (uint16_t)sizeof(c3m1_cfg_t))
    {
        c3m1_cfg_set_defaults(cfg);
        return;
    }
    (void)cfg_sanitize_fields(cfg);
    cfg_stamp_header_and_crc(cfg);
}

c3m1_cfg_status_t c3m1_cfg_load(c3m1_cfg_t *cfg)
{
    FIL *fp = cfg_acquire_fil();
    if (fp == NULL) return CFG_LOAD_IO_ERR;
    UINT br = 0;
    c3m1_cfg_t tmp;
    uint8_t recovered_tmp = 0U;

    FRESULT fres = f_open(fp, C3M1_CFG_PATH, FA_READ);
    if (fres != FR_OK)
    {
        if (fres == FR_NO_FILE)
        {
            /* Recover from sudden power-loss between f_unlink(cfg) and f_rename(tmp -> cfg) */
            if (f_open(fp, s_cfg_tmp_path, FA_READ) == FR_OK)
            {
                recovered_tmp = 1U;
            }
            else
            {
                cfg_keep_ram_or_default(cfg);
                C3M1_LOG("CFG: kept RAM (missing, err=%d)\r\n", fres);
                return CFG_LOAD_MISSING;
            }
        }
        else if (fres == FR_NO_PATH)
        {
            cfg_keep_ram_or_default(cfg);
            C3M1_LOG("CFG: kept RAM (missing, err=%d)\r\n", fres);
            return CFG_LOAD_MISSING;
        }
        else
        {
            /* Keep existing in-RAM config intact on transient I/O errors */
            C3M1_LOG("CFG: kept RAM (open io err=%d)\r\n", fres);
            return CFG_LOAD_IO_ERR;
        }
    }

    FSIZE_t fsz = f_size(fp);
    if (fsz != (FSIZE_t)sizeof(c3m1_cfg_t) && fsz != 64U && fsz != 60U && fsz != 52U && fsz != 48U && fsz != 44U && fsz != 40U)
    {
        f_close(fp);
        cfg_keep_ram_or_default(cfg);
        C3M1_LOG("CFG: kept RAM (bad size=%lu)\r\n", (unsigned long)fsz);
        return CFG_LOAD_BAD_SIZE;
    }

    uint8_t raw[sizeof(c3m1_cfg_t)];
    fres = f_read(fp, raw, (UINT)fsz, &br);
    f_close(fp);
    if (fres != FR_OK)
    {
        C3M1_LOG("CFG: kept RAM (read io err=%d)\r\n", fres);
        return CFG_LOAD_IO_ERR;
    }
    if (br != (UINT)fsz)
    {
        cfg_keep_ram_or_default(cfg);
        C3M1_LOG("CFG: kept RAM (short read br=%u)\r\n", (unsigned int)br);
        return CFG_LOAD_BAD_SIZE;
    }

    memset(&tmp, 0, sizeof(tmp));
    uint32_t file_crc = 0UL;
    uint32_t calc_crc = 0UL;
    if (fsz == 40U)
    {
        memcpy(&tmp, raw, 36U);
        memcpy(&file_crc, &raw[36], 4U);
        if (tmp.magic != C3M1_CFG_MAGIC ||
            (tmp.schema_ver < 10U || tmp.schema_ver > 14U) ||
            tmp.struct_size != 40U)
        {
            cfg_keep_ram_or_default(cfg);
            C3M1_LOG("CFG: kept RAM (bad legacy magic/schema)\r\n");
            return CFG_LOAD_BAD_MAGIC;
        }
        calc_crc = crc32_ieee(raw, 36U);
    }
    else if (fsz == 44U)
    {
        memcpy(&tmp, raw, 40U);
        memcpy(&file_crc, &raw[40], 4U);
        if (tmp.magic != C3M1_CFG_MAGIC ||
            (tmp.schema_ver < 15U || tmp.schema_ver > 16U) ||
            tmp.struct_size != 44U)
        {
            cfg_keep_ram_or_default(cfg);
            C3M1_LOG("CFG: kept RAM (bad legacy44 magic/schema)\r\n");
            return CFG_LOAD_BAD_MAGIC;
        }
        calc_crc = crc32_ieee(raw, 40U);
    }
    else if (fsz == 48U)
    {
        memcpy(&tmp, raw, 44U);
        memcpy(&file_crc, &raw[44], 4U);
        if (tmp.magic != C3M1_CFG_MAGIC ||
            (tmp.schema_ver < 17U || tmp.schema_ver > 19U) ||
            tmp.struct_size != 48U)
        {
            cfg_keep_ram_or_default(cfg);
            C3M1_LOG("CFG: kept RAM (bad legacy48 magic/schema)\r\n");
            return CFG_LOAD_BAD_MAGIC;
        }
        calc_crc = crc32_ieee(raw, 44U);
    }
    else if (fsz == 52U)
    {
        memcpy(&tmp, raw, 48U);
        memcpy(&file_crc, &raw[48], 4U);
        if (tmp.magic != C3M1_CFG_MAGIC ||
            (tmp.schema_ver < 20U || tmp.schema_ver > 21U) ||
            tmp.struct_size != 52U)
        {
            cfg_keep_ram_or_default(cfg);
            C3M1_LOG("CFG: kept RAM (bad legacy52 magic/schema)\r\n");
            return CFG_LOAD_BAD_MAGIC;
        }
        calc_crc = crc32_ieee(raw, 48U);
    }
    else if (fsz == 60U)
    {
        memcpy(&tmp, raw, 56U);
        memcpy(&file_crc, &raw[56], 4U);
        if (tmp.magic != C3M1_CFG_MAGIC ||
            tmp.schema_ver != 22U ||
            tmp.struct_size != 60U)
        {
            cfg_keep_ram_or_default(cfg);
            C3M1_LOG("CFG: kept RAM (bad legacy60 magic/schema)\r\n");
            return CFG_LOAD_BAD_MAGIC;
        }
        calc_crc = crc32_ieee(raw, 56U);
    }
    else if (fsz == 64U)
    {
        memcpy(&tmp, raw, 60U);
        memcpy(&file_crc, &raw[60], 4U);
        if (tmp.magic != C3M1_CFG_MAGIC ||
            tmp.schema_ver != 23U ||
            tmp.struct_size != 64U)
        {
            cfg_keep_ram_or_default(cfg);
            C3M1_LOG("CFG: kept RAM (bad legacy64 magic/schema)\r\n");
            return CFG_LOAD_BAD_MAGIC;
        }
        calc_crc = crc32_ieee(raw, 60U);
    }
    else
    {
        memcpy(&tmp, raw, sizeof(tmp));
        file_crc = tmp.crc32;
        if (tmp.magic != C3M1_CFG_MAGIC ||
            tmp.schema_ver != C3M1_CFG_SCHEMA ||
            tmp.struct_size != (uint16_t)sizeof(c3m1_cfg_t))
        {
            cfg_keep_ram_or_default(cfg);
            C3M1_LOG("CFG: kept RAM (bad magic/schema)\r\n");
            return CFG_LOAD_BAD_MAGIC;
        }
        calc_crc = crc32_ieee((const uint8_t *)&tmp, offsetof(c3m1_cfg_t, crc32));
    }

    if (calc_crc != file_crc)
    {
        cfg_keep_ram_or_default(cfg);
        C3M1_LOG("CFG: kept RAM (crc mismatch)\r\n");
        return CFG_LOAD_BAD_CRC;
    }

    uint8_t migrated_old = (tmp.schema_ver < C3M1_CFG_SCHEMA) ? 1U : 0U;
    if (tmp.schema_ver <= 10U)
    {
        tmp.pb_skip_brk = 0U;
    }
    if (tmp.schema_ver <= 11U)
    {
        tmp.del_hdr_brk = 0U;
    }
    if (tmp.schema_ver <= 12U)
    {
        tmp.lens_distort  = 0;
        tmp.lens_vignette = 0U;
    }
    else if (tmp.schema_ver == 13U)
    {
        int16_t scaled = (int16_t)tmp.lens_distort * 5;
        if (scaled < C3M1_LENS_DIST_MIN) scaled = C3M1_LENS_DIST_MIN;
        if (scaled > C3M1_LENS_DIST_MAX) scaled = C3M1_LENS_DIST_MAX;
        tmp.lens_distort = (int8_t)scaled;
    }
    if (tmp.schema_ver <= 14U)
    {
        tmp.lens_focal_mm = C3M1_LENS_FOCAL_DEFAULT;
        tmp.lens_fnum_x10 = 0U;
    }
    if (tmp.schema_ver <= 15U)
    {
        tmp.lens_dist_incam = 0U;
    }
    if (tmp.schema_ver <= 16U)
    {
        tmp.lens_profile = C3M1_LENS_PROFILE_UNKNOWN;
    }
    if (tmp.schema_ver <= 17U)
    {
        tmp.high_iso_nr = 1U;
        tmp.anti_alias  = 1U;
    }
    if (tmp.schema_ver <= 18U)
    {
        tmp.color_mode = C3M1_COLOR_COLOR;
    }
    if (tmp.schema_ver <= 19U)
    {
        tmp.lens_cx_off = 0;
        tmp.lens_cy_off = 0;
    }
    if (tmp.schema_ver <= 20U)
    {
        tmp.shutter_dial = C3M1_DIAL_MODE_MARKED;
        tmp.rel_dial_pos = 15U;
    }
    if (tmp.schema_ver <= 21U)
    {
        uint8_t old_ev      = (tmp.ev_comp < C3M1_EV_COMP_COUNT) ? tmp.ev_comp : C3M1_EV_COMP_ZERO;
        uint8_t old_man_pos = (tmp.rel_dial_pos < 15U) ? tmp.rel_dial_pos : 15U;
        tmp.exp_mode        = C3M1_EXP_A; /* Preserve exact native dial + ASA behavior across upgrades */
        tmp.man_iso_idx     = (tmp.iso_idx >= 1U && tmp.iso_idx < OV7725_ISO_COUNT) ? tmp.iso_idx : 1U;
        tmp.s_dial_pos      = old_man_pos;
        tmp.m_dial_pos      = old_man_pos;
        tmp.mode_ev_comp[C3M1_EXP_P] = C3M1_EV_COMP_ZERO;
        tmp.mode_ev_comp[C3M1_EXP_A] = old_ev;
        tmp.mode_ev_comp[C3M1_EXP_S] = C3M1_EV_COMP_ZERO;
        tmp.mode_ev_comp[C3M1_EXP_M] = C3M1_EV_COMP_ZERO;
        tmp.ev_comp         = old_ev;
    }
    if (tmp.schema_ver <= 22U)
    {
        tmp.language = C3M1_LANG_EN;
    }
    if (tmp.schema_ver <= 23U)
    {
        tmp.lut_strength = C3M1_LUT_STRENGTH_100;
        tmp.lut_vf_mode  = C3M1_LUT_VF_ON;
        tmp.focus_aid    = C3M1_FOCUS_AID_PEAKING;
        memset(tmp.lut_file, 0, sizeof(tmp.lut_file));
    }
    if (migrated_old)
    {
        tmp.schema_ver  = C3M1_CFG_SCHEMA;
        tmp.struct_size = (uint16_t)sizeof(c3m1_cfg_t);
    }

    uint8_t orig_fw_major = tmp.fw_major;
    uint8_t orig_fw_minor = tmp.fw_minor;
    uint8_t orig_fw_patch = tmp.fw_patch;

    uint8_t sanitized = cfg_sanitize_fields(&tmp);
    if (migrated_old || sanitized)
    {
        cfg_stamp_header_and_crc(&tmp);
    }

    *cfg = tmp;
    if (recovered_tmp)
    {
        C3M1_LOG("CFG: loaded from %s\r\n", s_cfg_tmp_path);
    }
    if (sanitized)
    {
        C3M1_LOG("CFG: sanitized out-of-range field(s)\r\n");
    }
    if (migrated_old)
    {
        C3M1_LOG("CFG: migrated schema -> v%u\r\n", (unsigned int)C3M1_CFG_SCHEMA);
    }
    if (orig_fw_major != FW_VER_MAJOR ||
        orig_fw_minor != FW_VER_MINOR ||
        orig_fw_patch != FW_VER_PATCH)
    {
        C3M1_LOG("CFG: kept across fw update %u.%u.%u -> %u.%u.%u (schema v%u)\r\n",
                 orig_fw_major, orig_fw_minor, orig_fw_patch,
                 (unsigned int)FW_VER_MAJOR, (unsigned int)FW_VER_MINOR, (unsigned int)FW_VER_PATCH,
                 (unsigned int)C3M1_CFG_SCHEMA);
    }
    (void)orig_fw_major; (void)orig_fw_minor; (void)orig_fw_patch;
    C3M1_LOG("CFG: loaded OK (iso=%u fmt=%u maxIso=%u minSht=%u flk=%u bat=%u lever=%u hist=%u peak=%u grid=%u)\r\n",
             cfg->iso_idx, cfg->save_mode, cfg->max_auto_iso, cfg->min_auto_sht,
             cfg->flicker_mode, cfg->bat_disp, cfg->film_lever,
             cfg->hist_en, cfg->peak_color, cfg->grid_en);
    return recovered_tmp ? CFG_LOAD_RECOVERED_TMP : CFG_LOAD_OK;
}

uint8_t c3m1_cfg_heal_tmp(void)
{
    if (f_rename(s_cfg_tmp_path, C3M1_CFG_PATH) == FR_OK)
    {
        C3M1_LOG("CFG: recovered %s -> %s\r\n", s_cfg_tmp_path, C3M1_CFG_PATH);
        return 1U;
    }
    return 0U;
}

uint8_t c3m1_cfg_save(const c3m1_cfg_t *cfg)
{
    FRESULT dres = f_mkdir(C3M1_CFG_DIR);
    if (dres != FR_OK && dres != FR_EXIST)
    {
        C3M1_LOG("CFG: mkdir err=%d\r\n", dres);
        return 0U;
    }

    c3m1_cfg_t out = *cfg;
    out.saved_epoch = c3m1_clock_get_epoch();
    if (cfg == &g_cfg)
    {
        g_cfg.saved_epoch = out.saved_epoch;
    }
    cfg_stamp_header_and_crc(&out);

    /* Atomic write: write complete image to temp file first so sudden SW4 power-off cannot leave a 0-byte cfg */
    FIL *fp = cfg_acquire_fil();
    if (fp == NULL) return 0U;
    UINT bw = 0;
    FRESULT fres = f_open(fp, s_cfg_tmp_path, FA_CREATE_ALWAYS | FA_WRITE);
    if (fres != FR_OK)
    {
        C3M1_LOG("CFG: open tmp err=%d\r\n", fres);
        return 0U;
    }

    fres = f_write(fp, &out, sizeof(out), &bw);
    FRESULT cres = f_close(fp);
    if (fres != FR_OK || bw != sizeof(out) || cres != FR_OK)
    {
        (void)f_unlink(s_cfg_tmp_path);
        C3M1_LOG("CFG: write/close err=%d/%d\r\n", fres, cres);
        return 0U;
    }

    (void)f_unlink(C3M1_CFG_PATH);
    FRESULT rres = f_rename(s_cfg_tmp_path, C3M1_CFG_PATH);
    if (rres != FR_OK)
    {
        C3M1_LOG("CFG: rename err=%d\r\n", rres);
        return 0U;
    }

    C3M1_LOG("CFG: saved %s (crc=0x%08lX)\r\n", C3M1_CFG_PATH, (unsigned long)out.crc32);
    return 1U;
}

uint16_t c3m1_cfg_max_auto_gain_q4(const c3m1_cfg_t *cfg)
{
    /* 0:400 (64), 1:800 (128), 2:1600 (256), 3:3200 (496 = 31x OV7725 hardware max GAIN=0xFF) */
    static const uint16_t tbl[C3M1_MAX_ISO_COUNT] = { 64U, 128U, 256U, 496U };
    uint8_t idx = (cfg->max_auto_iso < C3M1_MAX_ISO_COUNT) ? cfg->max_auto_iso : 2U;
    return tbl[idx];
}

uint16_t c3m1_cfg_min_auto_aec(const c3m1_cfg_t *cfg)
{
    /* Exact lines @ 7,653 lines/s (COM4=0x41, CLKRC=0x81, F_int=12MHz):
     *   0: 1/100 (77), 1: 1/50 (153), 2: 1/25 (306), 3: 1/15 (510), 4: 1/8 (957)
     */
    static const uint16_t tbl[C3M1_MIN_SHT_COUNT] = { 77U, 153U, 306U, 510U, 957U };
    uint8_t idx = (cfg->min_auto_sht < C3M1_MIN_SHT_COUNT) ? cfg->min_auto_sht : 1U;
    return tbl[idx];
}

uint16_t c3m1_cfg_peak_rgb565(const c3m1_cfg_t *cfg)
{
    /* Sony mirrorless peaking palette: 0:RED, 1:YELLOW, 2:WHITE, 3:BLUE (vivid sky blue for 2" IPS) */
    static const uint16_t tbl[C3M1_PEAK_COLOR_COUNT] = { 0xF800U, 0xFFE0U, 0xFFFFU, 0x05FFU };
    uint8_t idx = (cfg->peak_color < C3M1_PEAK_COLOR_COUNT) ? cfg->peak_color : 0U;
    return tbl[idx];
}

uint8_t c3m1_cfg_wb_gains(const c3m1_cfg_t *cfg, uint16_t *wb_r_q8, uint16_t *wb_b_q8)
{
    /*
     * Exact Q8 WB gains matched to dual-illuminant OV7725 DNG CM1/CM2 (sorted ascending by Kelvin):
     *   1: 3200K (Tungsten film) -> R=214, B=667 (ratio=82)
     *   2: 5500K (Standard film) -> R=290, B=444 (ratio=167)
     *   3: 6500K (Daylight film) -> R=311, B=402 (ratio=198)
     */
    static const uint16_t r_tbl[C3M1_WB_MODE_COUNT] = { 290U, 214U, 290U, 311U };
    static const uint16_t b_tbl[C3M1_WB_MODE_COUNT] = { 444U, 667U, 444U, 402U };

    if (cfg->wb_mode == C3M1_WB_AUTO || cfg->wb_mode >= C3M1_WB_MODE_COUNT)
    {
        return 0U; /* AUTO AWB */
    }
    *wb_r_q8 = r_tbl[cfg->wb_mode];
    *wb_b_q8 = b_tbl[cfg->wb_mode];
    return 1U;
}

uint16_t c3m1_cfg_ae_target_q4(const c3m1_cfg_t *cfg)
{
    /*
     * Exact linear-light AE target in Q4: 736 * 2^((idx - 6) / 3) (0.0 EV = 46 * 16 = 736).
     * +-2.0 EV spans 184 (4.5%) .. 2944 (72.2%), staying strictly below the 100% sensor ceiling (+2.43 EV).
     */
    static const uint16_t tbl[C3M1_EV_COMP_COUNT] = {
         184U,  232U,  292U,  368U,  464U,  584U,
         736U,
         927U, 1168U, 1472U, 1855U, 2337U, 2944U,
    };
    uint8_t idx = (cfg->ev_comp < C3M1_EV_COMP_COUNT) ? cfg->ev_comp : C3M1_EV_COMP_ZERO;
    return tbl[idx];
}

const char *c3m1_cfg_ev_comp_label(uint8_t ev_comp_idx)
{
    static const char *const tbl[C3M1_EV_COMP_COUNT] = {
        "-2.0EV", "-1.7EV", "-1.3EV", "-1.0EV", "-0.7EV", "-0.3EV",
        "+0.0EV",
        "+0.3EV", "+0.7EV", "+1.0EV", "+1.3EV", "+1.7EV", "+2.0EV",
    };
    if (ev_comp_idx >= C3M1_EV_COMP_COUNT) ev_comp_idx = C3M1_EV_COMP_ZERO;
    return tbl[ev_comp_idx];
}

/* Common nominal lens focal lengths (mm, 4mm through 500mm; official C3M1 9x crop) */
static const uint16_t s_focal_mm_tbl[C3M1_LENS_FOCAL_COUNT] = {
      0U,
      4U,   5U,   6U,   8U,  10U,  12U,  14U,  15U,  16U,  18U,
     20U,  21U,  24U,  25U,  28U,  30U,  35U,  40U,  45U,  50U,
     55U,  58U,  60U,  70U,  75U,  85U,  90U, 100U, 105U, 120U,
    135U, 150U, 180U, 200U, 250U, 300U, 400U, 500U,
};

uint16_t c3m1_cfg_lens_focal_preset_mm(uint8_t idx)
{
    if (idx >= C3M1_LENS_FOCAL_COUNT) return 0U;
    return s_focal_mm_tbl[idx];
}

uint8_t c3m1_cfg_lens_focal_find_idx(uint16_t focal_mm)
{
    if (focal_mm == 0U) return 0U;
    uint8_t  best_i = 1U;
    uint32_t best_d = 0xFFFFFFFFUL;
    for (uint8_t i = 1U; i < C3M1_LENS_FOCAL_COUNT; i++)
    {
        uint16_t v = s_focal_mm_tbl[i];
        uint32_t d = (v >= focal_mm) ? (uint32_t)(v - focal_mm) : (uint32_t)(focal_mm - v);
        if (d < best_d)
        {
            best_d = d;
            best_i = i;
        }
    }
    return best_i;
}

uint16_t c3m1_cfg_lens_focal_eq35(uint16_t focal_mm)
{
    if (focal_mm == 0U) return 0U;
    /* Official C3M1 9x crop factor */
    uint32_t eq = (uint32_t)focal_mm * 9UL;
    return (eq > 65535UL) ? 65535U : (uint16_t)eq;
}

void c3m1_cfg_format_lens_focal(uint16_t focal_mm, char *out, uint8_t out_sz)
{
    if (focal_mm == 0U)
    {
        snprintf(out, out_sz, "OFF");
    }
    else
    {
        snprintf(out, out_sz, "%umm", (unsigned int)focal_mm);
    }
}

void c3m1_cfg_format_lens_fnum(uint16_t fnum_x10, char *out, uint8_t out_sz)
{
    if (fnum_x10 == 0U)
    {
        snprintf(out, out_sz, "F0");
    }
    else
    {
        snprintf(out, out_sz, "F%u.%u",
                 (unsigned int)(fnum_x10 / 10U), (unsigned int)(fnum_x10 % 10U));
    }
}

void c3m1_cfg_format_lens_dist(int8_t val, char *out, uint8_t out_sz)
{
    if (val == 0)
    {
        snprintf(out, out_sz, "0");
    }
    else
    {
        unsigned int m = (unsigned int)((val < 0) ? -val : val) * 2U; /* 2..200 thousandths */
        snprintf(out, out_sz, "%c0.%03u", (val < 0) ? '-' : '+', m);
    }
}

void c3m1_cfg_format_lens_vig(uint8_t val, char *out, uint8_t out_sz)
{
    if (val == 0U)
    {
        snprintf(out, out_sz, "0");
    }
    else
    {
        unsigned int h = (unsigned int)val * 5U; /* hundredths: 5..250 -> +0.05..+2.50 */
        snprintf(out, out_sz, "+%u.%02u", h / 100U, h % 100U);
    }
}

void c3m1_cfg_format_lens_center(int8_t cx_off, int8_t cy_off, char *out, uint8_t out_sz)
{
    if (cx_off == 0 && cy_off == 0)
    {
        snprintf(out, out_sz, "0,0");
    }
    else
    {
        snprintf(out, out_sz, "%+d,%+d", (int)cx_off, (int)cy_off);
    }
}

const c3m1_lens_profile_t *c3m1_cfg_lens_profile_get(uint8_t idx)
{
    if (idx >= C3M1_LENS_PROFILE_COUNT)
    {
        idx = C3M1_LENS_PROFILE_UNKNOWN;
    }
    return &s_lens_profiles[idx];
}

const char *c3m1_cfg_lens_profile_label(uint8_t idx)
{
    return c3m1_cfg_lens_profile_get(idx)->menu_label;
}

const char *c3m1_cfg_lens_profile_exif_name(uint8_t idx)
{
    return c3m1_cfg_lens_profile_get(idx)->exif_name;
}

void c3m1_cfg_apply_lens_profile(c3m1_cfg_t *cfg, uint8_t idx)
{
    if (cfg == NULL) return;
    if (idx >= C3M1_LENS_PROFILE_COUNT)
    {
        idx = C3M1_LENS_PROFILE_UNKNOWN;
    }
    cfg->lens_profile = idx;
    if (idx != C3M1_LENS_PROFILE_UNKNOWN)
    {
        const c3m1_lens_profile_t *p = &s_lens_profiles[idx];
        cfg->lens_focal_mm = p->focal_mm;
        cfg->lens_fnum_x10 = p->fnum_x10;
        cfg->lens_distort  = p->distort;
        cfg->lens_vignette = p->vignette;
    }
}

void c3m1_cfg_switch_exp_mode(c3m1_cfg_t *cfg, uint8_t new_mode)
{
    if (cfg == NULL || new_mode >= C3M1_EXP_MODE_COUNT)
    {
        return;
    }
    uint8_t old_mode = (cfg->exp_mode < C3M1_EXP_MODE_COUNT) ? cfg->exp_mode : C3M1_EXP_A;
    if (cfg->ev_comp < C3M1_EV_COMP_COUNT)
    {
        cfg->mode_ev_comp[old_mode] = cfg->ev_comp;
    }
    cfg->exp_mode = new_mode;
    cfg->ev_comp  = (cfg->mode_ev_comp[new_mode] < C3M1_EV_COMP_COUNT)
                  ? cfg->mode_ev_comp[new_mode] : C3M1_EV_COMP_ZERO;
}

uint32_t c3m1_cfg_auto_sleep_ms(const c3m1_cfg_t *cfg)
{
    static const uint32_t tbl[C3M1_AUTO_SLEEP_COUNT] = {
        5UL  * 60000UL,
        10UL * 60000UL,
        15UL * 60000UL,
        20UL * 60000UL,
        25UL * 60000UL,
        0UL,
    };
    uint8_t idx = (cfg->auto_sleep < C3M1_AUTO_SLEEP_COUNT) ? cfg->auto_sleep : C3M1_AUTO_SLEEP_DEFAULT;
    return tbl[idx];
}

/* ==================== Per-Body Dark Calibration (0:CAYE_CFG/BL<6HEX>.BIN, strict 8.3) ==================== */

static void darkcal_format_path(char *out, uint8_t out_sz, const char *ext)
{
    uint32_t uid_buf[3];
    const volatile uint32_t *uid = (const volatile uint32_t *)UID_BASE;
    uid_buf[0] = uid[0];
    uid_buf[1] = uid[1];
    uid_buf[2] = uid[2];
    uint32_t h24 = crc32_ieee((const uint8_t *)uid_buf, sizeof(uid_buf)) & 0xFFFFFFUL;
    snprintf(out, out_sz, "%s/BL%06lX.%s", C3M1_CFG_DIR, (unsigned long)h24, ext);
}

void c3m1_darkcal_get_path(char *out, uint8_t out_sz)
{
    if (out == NULL || out_sz == 0U) return;
    darkcal_format_path(out, out_sz, "BIN");
}

static uint8_t darkcal_validate(const c3m1_darkcal_t *dc)
{
    if (dc->magic != C3M1_DARKCAL_MAGIC || dc->version != C3M1_DARKCAL_VERSION)
    {
        return 0U;
    }
    if (dc->tgt_reg < C3M1_DARKCAL_TGT_DEF || dc->tgt_reg > 0xBFU)
    {
        return 0U;
    }
    for (uint8_t k = 0U; k < C3M1_DARKCAL_ANCHORS; k++)
    {
        for (uint8_t c = 0U; c < 4U; c++)
        {
            if (dc->bl[k][c] > C3M1_DARKCAL_MAX_BL)
            {
                return 0U;
            }
        }
    }
    uint32_t calc = crc32_ieee((const uint8_t *)dc, offsetof(c3m1_darkcal_t, crc32));
    return (calc == dc->crc32) ? 1U : 0U;
}

static uint8_t darkcal_read_file(FIL *fp, const char *path, c3m1_darkcal_t *out)
{
    if (f_open(fp, path, FA_READ) != FR_OK)
    {
        return 0U;
    }
    FSIZE_t fsz = f_size(fp);
    UINT    br  = 0U;
    FRESULT fr  = (fsz == (FSIZE_t)sizeof(*out)) ? f_read(fp, out, sizeof(*out), &br) : FR_INVALID_OBJECT;
    f_close(fp);
    return (fr == FR_OK && br == sizeof(*out) && darkcal_validate(out)) ? 1U : 0U;
}

uint8_t c3m1_darkcal_load(c3m1_darkcal_t *dc, uint8_t allow_heal)
{
    if (dc == NULL) return 0U;
    FIL *fp = cfg_acquire_fil();
    if (fp == NULL) return 0U;

    char path_bin[32];
    char path_tmp[32];
    darkcal_format_path(path_bin, (uint8_t)sizeof(path_bin), "BIN");
    darkcal_format_path(path_tmp, (uint8_t)sizeof(path_tmp), "TMP");

    c3m1_darkcal_t tmp;
    uint8_t recovered = 0U;
    if (!darkcal_read_file(fp, path_bin, &tmp))
    {
        if (!darkcal_read_file(fp, path_tmp, &tmp))
        {
            return 0U;
        }
        recovered = 1U;
    }

    *dc = tmp;
    if (recovered && allow_heal)
    {
        (void)f_unlink(path_bin);
        (void)f_rename(path_tmp, path_bin);
    }
    C3M1_LOG("DARKCAL: loaded %s (tgt=0x%02X bl100=%u bl3200=%u)\r\n",
             path_bin, (unsigned int)tmp.tgt_reg, (unsigned int)tmp.bl[0][0], (unsigned int)tmp.bl[3][0]);
    return 1U;
}

uint8_t c3m1_darkcal_save(const c3m1_darkcal_t *dc)
{
    if (dc == NULL) return 0U;
    FRESULT dres = f_mkdir(C3M1_CFG_DIR);
    if (dres != FR_OK && dres != FR_EXIST)
    {
        return 0U;
    }

    c3m1_darkcal_t out = *dc;
    out.magic    = C3M1_DARKCAL_MAGIC;
    out.version  = C3M1_DARKCAL_VERSION;
    out.reserved = 0U;
    out.crc32    = crc32_ieee((const uint8_t *)&out, offsetof(c3m1_darkcal_t, crc32));
    if (!darkcal_validate(&out))
    {
        return 0U;
    }

    FIL *fp = cfg_acquire_fil();
    if (fp == NULL) return 0U;

    char path_bin[32];
    char path_tmp[32];
    darkcal_format_path(path_bin, (uint8_t)sizeof(path_bin), "BIN");
    darkcal_format_path(path_tmp, (uint8_t)sizeof(path_tmp), "TMP");

    UINT bw = 0U;
    FRESULT fres = f_open(fp, path_tmp, FA_CREATE_ALWAYS | FA_WRITE);
    if (fres != FR_OK)
    {
        return 0U;
    }
    fres = f_write(fp, &out, sizeof(out), &bw);
    FRESULT cres = f_close(fp);
    if (fres != FR_OK || bw != sizeof(out) || cres != FR_OK)
    {
        (void)f_unlink(path_tmp);
        return 0U;
    }

    (void)f_unlink(path_bin);
    if (f_rename(path_tmp, path_bin) != FR_OK)
    {
        (void)f_unlink(path_tmp);
        return 0U;
    }

    C3M1_LOG("DARKCAL: saved %s (tgt=0x%02X crc=0x%08lX)\r\n",
             path_bin, (unsigned int)out.tgt_reg, (unsigned long)out.crc32);
    return 1U;
}

uint8_t c3m1_darkcal_delete(void)
{
    char path_bin[32];
    char path_tmp[32];
    darkcal_format_path(path_bin, (uint8_t)sizeof(path_bin), "BIN");
    darkcal_format_path(path_tmp, (uint8_t)sizeof(path_tmp), "TMP");

    FRESULT r1 = f_unlink(path_bin);
    (void)f_unlink(path_tmp);
    return (r1 == FR_OK || r1 == FR_NO_FILE || r1 == FR_NO_PATH) ? 1U : 0U;
}

void c3m1_darkcal_eval_bl(uint8_t gain_x, uint16_t bl4[4])
{
    if (gain_x < 1U)  gain_x = 1U;
    if (gain_x > 31U) gain_x = 31U;

    if (g_darkcal_valid != 0U)
    {
        /* Piecewise linear interpolation across 4 measured gain anchors: [1x, 4x, 16x, 31x] */
        static const uint8_t k_gx[C3M1_DARKCAL_ANCHORS] = { 1U, 4U, 16U, 31U };
        uint8_t seg = 0U;
        if (gain_x >= k_gx[2])      seg = 2U;
        else if (gain_x >= k_gx[1]) seg = 1U;

        uint32_t x0   = k_gx[seg];
        uint32_t x1   = k_gx[seg + 1U];
        uint32_t span = x1 - x0;
        uint32_t dx   = (uint32_t)gain_x - x0;
        for (uint8_t c = 0U; c < 4U; c++)
        {
            int32_t y0 = (int32_t)g_darkcal.bl[seg][c];
            int32_t y1 = (int32_t)g_darkcal.bl[seg + 1U][c];
            int32_t dv = y1 - y0;
            int32_t num = dv * (int32_t)dx;
            int32_t interp = y0 + ((num >= 0) ? ((num + (int32_t)(span >> 1)) / (int32_t)span)
                                              : ((num - (int32_t)(span >> 1)) / (int32_t)span));
            if (interp < 0) interp = 0;
            if (interp > (int32_t)C3M1_DARKCAL_MAX_BL) interp = (int32_t)C3M1_DARKCAL_MAX_BL;
            bl4[c] = (uint16_t)interp;
        }
        return;
    }

    /* Universal uncalibrated OV7725 12 MHz fallback (TGT_* = 0x80 reset default, COM13 = 0xE6):
     * Neutral across all 4 GRBG channels (zero per-chip asymmetry): 16 ADU (1 ABLC step) @ 1x -> 0 @ >=16x. */
    uint16_t bl = (gain_x < 16U) ? (uint16_t)(((uint32_t)(16U - gain_x) * 16UL + 7UL) / 15UL) : 0U;
    bl4[0] = bl;
    bl4[1] = bl;
    bl4[2] = bl;
    bl4[3] = bl;
}
