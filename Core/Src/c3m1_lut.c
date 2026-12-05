/**
 * @file        c3m1_lut.c
 * @brief       SD-card external 9x9x9 3D LUT (.c3f) loader, directory scanner,
 *              and zero-float Cortex-M3 tetrahedral interpolator.
 */

#include <stdio.h>
#include <string.h>

#include "c3m1_lut.h"
#include "c3m1_lut_candy.h"
#include "c3m1_cfg.h"
#include "c3m1_jpeg.h"
#include "fatfs.h"
#if defined(C3M1_APP_BUILD)
#include "c3m1_bl_api.h"
#endif

_Static_assert(sizeof(c3m1_c3f_hdr_t) == C3M1_C3F_HDR_BYTES, "c3m1_c3f_hdr_t must be 32 bytes");
_Static_assert(C3M1_LUT_DATA_BYTES >= (C3M1_LUT_MONO_BYTES * 2U), "s_lut.lut must hold raw + blended 256B mono curves");

typedef struct
{
    uint8_t  lut[C3M1_LUT_DATA_BYTES]; /* grid=9: 2187 B 9x9x9 RGB8; grid=1 mono: [0..255] raw tone, [256..511] blended */
    uint8_t  loaded;
    uint8_t  flags;
    uint8_t  is_mono_dedic;            /* 1 if active .c3f is grid=1 Dedicated Mono (skip CCM + RGB weights + 1D tone) */
    uint8_t  mono_cache_str;           /* Cached strength_idx in lut[256..511] (0xFF = invalid) */
    uint8_t  pb_borrowed;              /* 1 if Playback borrowed s_lut.lut (reuses struct pad byte, +0 B .bss) */
    uint16_t mono_wr;                  /* Dedicated mono linear R weight (0..256, wr+wg+wb == 256) */
    uint16_t mono_wg;                  /* Dedicated mono linear G weight (0..256) */
    uint16_t mono_wb;                  /* Dedicated mono linear B weight (0..256) */
    uint8_t  vf3d_valid;               /* 1 if 16x32x16 LE RGB565 table in s_bayer_strip tail is valid */
    uint8_t  vf3d_str;                 /* Strength index baked into cached 16x32x16 VF table */
    uint32_t gen;                      /* Increments on every load/unload for VF LUT cache invalidation */
    uint32_t vf3d_gen;                 /* s_lut.gen baked into cached 16x32x16 VF table */
    char     name[C3M1_LUT_NAME_MAX];  /* Display name from header (or filename stem fallback) */
    char     file[C3M1_LUT_NAME_MAX];  /* Active filename inside 0:/LUTS/ */
} c3m1_lut_state_t;

static c3m1_lut_state_t s_lut;

static uint32_t lut_crc32_ieee(const uint8_t *data, uint32_t len)
{
#if defined(C3M1_APP_BUILD)
    return C3M1_BL->crc32_update(0UL, data, len);
#else
    uint32_t crc = 0xFFFFFFFFUL;
    for (uint32_t i = 0UL; i < len; i++)
    {
        crc ^= (uint32_t)data[i];
        for (uint8_t b = 0U; b < 8U; b++)
        {
            crc = (crc & 1UL) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
        }
    }
    return ~crc;
#endif
}

static uint8_t lut_valid_filename(const char *fn)
{
    if (fn == NULL || fn[0] == '\0' || fn[0] == '.')
    {
        return 0U;
    }
    size_t len = 0U;
    while (fn[len] != '\0')
    {
        unsigned char c = (unsigned char)fn[len];
        if (len >= (C3M1_LUT_NAME_MAX - 1U)) return 0U;
        if (c < 0x20U || c > 0x7EU || c == '/' || c == '\\' || c == ':') return 0U;
        len++;
    }
    if (len < 5U) return 0U; /* Minimum "a.c3f" */
    char c1 = fn[len - 4U];
    char c2 = fn[len - 3U];
    char c3 = fn[len - 2U];
    char c4 = fn[len - 1U];
    if (c1 != '.') return 0U;
    if (c2 != 'c' && c2 != 'C') return 0U;
    if (c3 != '3') return 0U;
    if (c4 != 'f' && c4 != 'F') return 0U;
    return 1U;
}

static void lut_sanitize_display_name(char dst[C3M1_LUT_NAME_MAX], const char *hdr_name, const char *filename)
{
    uint8_t out = 0U;
    for (uint8_t i = 0U; i < (C3M1_LUT_NAME_MAX - 1U) && hdr_name[i] != '\0'; i++)
    {
        unsigned char c = (unsigned char)hdr_name[i];
        if (c >= 0x20U && c <= 0x7EU)
        {
            dst[out++] = (char)c;
        }
    }
    /* Trim trailing spaces */
    while (out > 0U && dst[out - 1U] == ' ')
    {
        out--;
    }
    if (out == 0U && filename != NULL)
    {
        /* Fallback to filename stem without ".c3f" */
        size_t flen = strlen(filename);
        size_t stem = (flen > 4U) ? (flen - 4U) : flen;
        if (stem > (C3M1_LUT_NAME_MAX - 1U)) stem = C3M1_LUT_NAME_MAX - 1U;
        for (size_t i = 0U; i < stem; i++)
        {
            dst[out++] = filename[i];
        }
    }
    dst[out] = '\0';
}

void c3m1_lut_unload(void)
{
    s_lut.vf3d_valid  = 0U;
    s_lut.pb_borrowed = 0U;
    if (s_lut.loaded || s_lut.file[0] != '\0')
    {
        s_lut.loaded         = 0U;
        s_lut.flags          = 0U;
        s_lut.is_mono_dedic  = 0U;
        s_lut.mono_cache_str = 0xFFU;
        s_lut.mono_wr        = 64U;
        s_lut.mono_wg        = 174U;
        s_lut.mono_wb        = 18U;
        s_lut.name[0]        = '\0';
        s_lut.file[0]        = '\0';
        s_lut.gen++;
    }
}

static void lut_load_builtin_table(const uint8_t *tbl, const char *name)
{
    if (s_lut.loaded && !s_lut.is_mono_dedic && !s_lut.pb_borrowed &&
        s_lut.file[0] == '\0' && strcmp(s_lut.name, name) == 0)
    {
        return; /* Already active as this built-in LUT */
    }
    memcpy(s_lut.lut, tbl, C3M1_LUT_DATA_BYTES);
    s_lut.loaded         = 1U;
    s_lut.flags          = 0U;
    s_lut.is_mono_dedic  = 0U;
    s_lut.mono_cache_str = 0xFFU;
    s_lut.pb_borrowed    = 0U;
    s_lut.mono_wr        = 64U;
    s_lut.mono_wg        = 174U;
    s_lut.mono_wb        = 18U;
    s_lut.vf3d_valid     = 0U;
    strncpy(s_lut.name, name, C3M1_LUT_NAME_MAX - 1U);
    s_lut.name[C3M1_LUT_NAME_MAX - 1U] = '\0';
    s_lut.file[0]        = '\0';
    s_lut.gen++;
}

void c3m1_lut_load_builtin_candy(void)
{
    lut_load_builtin_table(s_builtin_candy_lut, "CANDY");
}

void c3m1_lut_load_builtin_candy2(void)
{
    lut_load_builtin_table(s_builtin_candy2_lut, "CANDY 2");
}

void c3m1_lut_load_builtin_clear(void)
{
    lut_load_builtin_table(s_builtin_clear_lut, "CLEAR");
}

void c3m1_lut_load_builtin_for_mode(uint8_t color_mode)
{
    if (color_mode == C3M1_COLOR_CANDY)       c3m1_lut_load_builtin_candy();
    else if (color_mode == C3M1_COLOR_CANDY2) c3m1_lut_load_builtin_candy2();
    else if (color_mode == C3M1_COLOR_CLEAR)  c3m1_lut_load_builtin_clear();
}

void c3m1_lut_vf3d_invalidate(void)
{
    s_lut.vf3d_valid = 0U;
}

uint8_t c3m1_lut_load_file(const char *filename)
{
    if (!lut_valid_filename(filename))
    {
        return 0U;
    }

    uint32_t scratch_sz = 0UL;
    uint8_t *scratch    = c3m1_jpeg_get_scratch_buf(&scratch_sz);
    uint32_t fil_sz     = (uint32_t)((sizeof(FIL) + 7U) & ~7U);
    uint32_t raw_sz     = (uint32_t)((C3M1_C3F_FILE_SIZE + 7U) & ~7U);
    if (scratch == NULL || scratch_sz < (fil_sz + raw_sz + 8UL))
    {
        return 0U;
    }

    /* Borrow 8-byte-aligned end of scratch for FIL + staging buffer so stack stays tiny and s_lut stays atomic */
    uint8_t *raw = scratch + ((scratch_sz - fil_sz - raw_sz) & ~7UL);
    FIL     *fp  = (FIL *)(void *)(raw + raw_sz);

    char path[32];
    snprintf(path, sizeof(path), "%s/%s", C3M1_LUT_DIR, filename);

    if (f_open(fp, path, FA_READ) != FR_OK)
    {
        return 0U;
    }

    FSIZE_t  fsz         = f_size(fp);
    UINT     br          = 0U;
    FRESULT  fr          = FR_INT_ERR;
    uint32_t expected_sz = 0UL;
    if (fsz == (FSIZE_t)C3M1_C3F_FILE_SIZE || fsz == (FSIZE_t)C3M1_C3F_MONO_FILE_SIZE)
    {
        expected_sz = (uint32_t)fsz;
        fr = f_read(fp, raw, expected_sz, &br);
    }
    f_close(fp);

    if (fr != FR_OK || expected_sz == 0UL || br != expected_sz)
    {
        return 0U;
    }

    c3m1_c3f_hdr_t hdr;
    memcpy(&hdr, raw, sizeof(hdr));
    if (hdr.magic != C3M1_C3F_MAGIC || hdr.version != C3M1_C3F_VERSION)
    {
        return 0U;
    }

    uint32_t file_crc = 0UL;
    memcpy(&file_crc, raw + (expected_sz - 4UL), 4U);
    uint32_t calc_crc = lut_crc32_ieee(raw, expected_sz - 4UL);
    if (file_crc != calc_crc)
    {
        return 0U;
    }

    if (expected_sz == C3M1_C3F_FILE_SIZE)
    {
        if (hdr.grid_size != C3M1_LUT_GRID)
        {
            return 0U;
        }
        memcpy(s_lut.lut, raw + C3M1_C3F_HDR_BYTES, C3M1_LUT_DATA_BYTES);
        s_lut.is_mono_dedic  = 0U;
        s_lut.mono_cache_str = 0xFFU;
        s_lut.mono_wr        = 64U;
        s_lut.mono_wg        = 174U;
        s_lut.mono_wb        = 18U;
    }
    else
    {
        uint16_t wr = hdr.ext.mono.wr;
        uint16_t wg = hdr.ext.mono.wg;
        uint16_t wb = hdr.ext.mono.wb;
        if (hdr.grid_size != C3M1_LUT_MONO_GRID ||
            (hdr.flags & C3M1_C3F_FLAG_MONO) == 0U ||
            ((uint32_t)wr + (uint32_t)wg + (uint32_t)wb) != 256UL)
        {
            return 0U;
        }
        memcpy(s_lut.lut, raw + C3M1_C3F_HDR_BYTES, C3M1_LUT_MONO_BYTES);
        s_lut.is_mono_dedic  = 1U;
        s_lut.mono_cache_str = 0xFFU;
        s_lut.mono_wr        = wr;
        s_lut.mono_wg        = wg;
        s_lut.mono_wb        = wb;
    }

    s_lut.flags       = hdr.flags;
    s_lut.loaded      = 1U;
    s_lut.pb_borrowed = 0U;
    s_lut.vf3d_valid  = 0U;
    lut_sanitize_display_name(s_lut.name, hdr.name, filename);
    strncpy(s_lut.file, filename, C3M1_LUT_NAME_MAX - 1U);
    s_lut.file[C3M1_LUT_NAME_MAX - 1U] = '\0';
    s_lut.gen++;
    return 1U;
}

uint8_t c3m1_lut_is_active(void)
{
    return s_lut.loaded;
}

uint8_t c3m1_lut_is_mono_dedic(void)
{
    return (s_lut.loaded && s_lut.is_mono_dedic) ? 1U : 0U;
}

const uint8_t *c3m1_lut_get_builtin_candy_table(void)
{
    return s_builtin_candy_lut;
}

const uint8_t *c3m1_lut_get_builtin_candy2_table(void)
{
    return s_builtin_candy2_lut;
}

const uint8_t *c3m1_lut_get_builtin_clear_table(void)
{
    return s_builtin_clear_lut;
}

const uint8_t *c3m1_lut_get_builtin_table(uint8_t color_mode)
{
    if (color_mode == C3M1_COLOR_CANDY)  return s_builtin_candy_lut;
    if (color_mode == C3M1_COLOR_CANDY2) return s_builtin_candy2_lut;
    if (color_mode == C3M1_COLOR_CLEAR)  return s_builtin_clear_lut;
    return NULL;
}

const uint8_t *c3m1_lut_get_active_table(void)
{
    return (s_lut.loaded && !s_lut.is_mono_dedic) ? s_lut.lut : NULL;
}

uint8_t *c3m1_lut_pb_borrow_buf(void)
{
    s_lut.loaded         = 0U;
    s_lut.is_mono_dedic  = 0U;
    s_lut.mono_cache_str = 0xFFU;
    s_lut.vf3d_valid     = 0U;
    s_lut.pb_borrowed    = 1U;
    s_lut.gen++;
    return s_lut.lut;
}

uint8_t c3m1_lut_pb_clear_borrowed(void)
{
    uint8_t was = s_lut.pb_borrowed;
    s_lut.pb_borrowed = 0U;
    return was;
}

uint8_t c3m1_lut_get_mono_params(uint8_t strength_idx,
                                 uint16_t *out_wr, uint16_t *out_wg, uint16_t *out_wb,
                                 const uint8_t **out_tone_lut)
{
    if (!s_lut.loaded || !s_lut.is_mono_dedic)
    {
        return 0U;
    }

    uint8_t str = (strength_idx <= 3U) ? strength_idx : 0U;
    uint16_t wr, wg, wb;
    switch (str)
    {
        case 1U: /* 75% toward neutral (64, 174, 18) */
            wr = (uint16_t)((64UL + (uint32_t)s_lut.mono_wr * 3UL + 2UL) >> 2);
            wb = (uint16_t)((18UL + (uint32_t)s_lut.mono_wb * 3UL + 2UL) >> 2);
            wg = (uint16_t)(256U - wr - wb);
            break;
        case 2U: /* 50% */
            wr = (uint16_t)((64UL + (uint32_t)s_lut.mono_wr + 1UL) >> 1);
            wb = (uint16_t)((18UL + (uint32_t)s_lut.mono_wb + 1UL) >> 1);
            wg = (uint16_t)(256U - wr - wb);
            break;
        case 3U: /* 25% */
            wr = (uint16_t)((64UL * 3UL + (uint32_t)s_lut.mono_wr + 2UL) >> 2);
            wb = (uint16_t)((18UL * 3UL + (uint32_t)s_lut.mono_wb + 2UL) >> 2);
            wg = (uint16_t)(256U - wr - wb);
            break;
        default: /* 100% */
            wr = s_lut.mono_wr;
            wg = s_lut.mono_wg;
            wb = s_lut.mono_wb;
            break;
    }

    if (out_wr != NULL) *out_wr = wr;
    if (out_wg != NULL) *out_wg = wg;
    if (out_wb != NULL) *out_wb = wb;

    if (out_tone_lut != NULL)
    {
        if (str == 0U)
        {
            *out_tone_lut = s_lut.lut;
        }
        else
        {
            uint8_t *dst = s_lut.lut + C3M1_LUT_MONO_BYTES;
            if (s_lut.mono_cache_str != str)
            {
                const uint8_t *src = s_lut.lut;
                if (str == 1U)
                {
                    for (uint32_t i = 0UL; i < 256UL; i++)
                    {
                        dst[i] = (uint8_t)((i + (uint32_t)src[i] * 3UL + 2UL) >> 2);
                    }
                }
                else if (str == 2U)
                {
                    for (uint32_t i = 0UL; i < 256UL; i++)
                    {
                        dst[i] = (uint8_t)((i + (uint32_t)src[i] + 1UL) >> 1);
                    }
                }
                else
                {
                    for (uint32_t i = 0UL; i < 256UL; i++)
                    {
                        dst[i] = (uint8_t)((i * 3UL + (uint32_t)src[i] + 2UL) >> 2);
                    }
                }
                s_lut.mono_cache_str = str;
            }
            *out_tone_lut = dst;
        }
    }
    return 1U;
}

const char *c3m1_lut_display_name(void)
{
    return s_lut.loaded ? s_lut.name : "";
}

const char *c3m1_lut_active_file(void)
{
    return s_lut.loaded ? s_lut.file : "";
}

static int lut_strcasecmp_ascii(const char *a, const char *b)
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

uint8_t c3m1_lut_scan_dir(char out_files[][C3M1_LUT_NAME_MAX], uint8_t max_count)
{
    if (out_files == NULL || max_count == 0U)
    {
        return 0U;
    }

    uint32_t scratch_sz = 0UL;
    uint8_t *scratch    = c3m1_jpeg_get_scratch_buf(&scratch_sz);
    uint32_t dir_sz     = (uint32_t)((sizeof(DIR) + 7U) & ~7U);
    uint32_t fno_sz     = (uint32_t)((sizeof(FILINFO) + 7U) & ~7U);
    if (scratch == NULL || scratch_sz < (dir_sz + fno_sz))
    {
        return 0U;
    }

    DIR     *dp  = (DIR *)(scratch + ((scratch_sz - dir_sz - fno_sz) & ~7UL));
    FILINFO *fno = (FILINFO *)((uint8_t *)dp + dir_sz);

    if (f_opendir(dp, C3M1_LUT_DIR) != FR_OK)
    {
        return 0U;
    }

    /* Maintain lexicographically smallest max_count entries so >max_count dirs stay deterministic */
    uint8_t count = 0U;
    for (;;)
    {
        FRESULT fr = f_readdir(dp, fno);
        if (fr != FR_OK || fno->fname[0] == '\0')
        {
            break;
        }
        if (fno->fattrib & AM_DIR)
        {
            continue;
        }
        if (fno->fsize != (FSIZE_t)C3M1_C3F_FILE_SIZE &&
            fno->fsize != (FSIZE_t)C3M1_C3F_MONO_FILE_SIZE)
        {
            continue;
        }
        if (!lut_valid_filename(fno->fname))
        {
            continue;
        }
        if (count == max_count && lut_strcasecmp_ascii(fno->fname, out_files[count - 1U]) >= 0)
        {
            continue;
        }
        uint8_t pos = (count < max_count) ? count++ : (uint8_t)(max_count - 1U);
        while (pos > 0U && lut_strcasecmp_ascii(out_files[pos - 1U], fno->fname) > 0)
        {
            memcpy(out_files[pos], out_files[pos - 1U], C3M1_LUT_NAME_MAX);
            pos--;
        }
        strncpy(out_files[pos], fno->fname, C3M1_LUT_NAME_MAX - 1U);
        out_files[pos][C3M1_LUT_NAME_MAX - 1U] = '\0';
    }
    f_closedir(dp);
    return count;
}

/*
 * 256-entry Flash fraction LUT (0..256) matching exact 0->(0,0), 255->(7,256) grid mapping:
 *   t = (v << 3) + ((v + 16) >> 5), cell = v >> 5 (0..7 for all v in 0..255), frac = t - (cell << 8).
 */
static const uint16_t k_lut_frac[256] = {
      0U,   8U,  16U,  24U,  32U,  40U,  48U,  56U,  64U,  72U,  80U,  88U,  96U, 104U, 112U, 120U,
    129U, 137U, 145U, 153U, 161U, 169U, 177U, 185U, 193U, 201U, 209U, 217U, 225U, 233U, 241U, 249U,
      1U,   9U,  17U,  25U,  33U,  41U,  49U,  57U,  65U,  73U,  81U,  89U,  97U, 105U, 113U, 121U,
    130U, 138U, 146U, 154U, 162U, 170U, 178U, 186U, 194U, 202U, 210U, 218U, 226U, 234U, 242U, 250U,
      2U,  10U,  18U,  26U,  34U,  42U,  50U,  58U,  66U,  74U,  82U,  90U,  98U, 106U, 114U, 122U,
    131U, 139U, 147U, 155U, 163U, 171U, 179U, 187U, 195U, 203U, 211U, 219U, 227U, 235U, 243U, 251U,
      3U,  11U,  19U,  27U,  35U,  43U,  51U,  59U,  67U,  75U,  83U,  91U,  99U, 107U, 115U, 123U,
    132U, 140U, 148U, 156U, 164U, 172U, 180U, 188U, 196U, 204U, 212U, 220U, 228U, 236U, 244U, 252U,
      4U,  12U,  20U,  28U,  36U,  44U,  52U,  60U,  68U,  76U,  84U,  92U, 100U, 108U, 116U, 124U,
    133U, 141U, 149U, 157U, 165U, 173U, 181U, 189U, 197U, 205U, 213U, 221U, 229U, 237U, 245U, 253U,
      5U,  13U,  21U,  29U,  37U,  45U,  53U,  61U,  69U,  77U,  85U,  93U, 101U, 109U, 117U, 125U,
    134U, 142U, 150U, 158U, 166U, 174U, 182U, 190U, 198U, 206U, 214U, 222U, 230U, 238U, 246U, 254U,
      6U,  14U,  22U,  30U,  38U,  46U,  54U,  62U,  70U,  78U,  86U,  94U, 102U, 110U, 118U, 126U,
    135U, 143U, 151U, 159U, 167U, 175U, 183U, 191U, 199U, 207U, 215U, 223U, 231U, 239U, 247U, 255U,
      7U,  15U,  23U,  31U,  39U,  47U,  55U,  63U,  71U,  79U,  87U,  95U, 103U, 111U, 119U, 127U,
    136U, 144U, 152U, 160U, 168U, 176U, 184U, 192U, 200U, 208U, 216U, 224U, 232U, 240U, 248U, 256U,
};

/*
 * Differential Sakamoto 9x9x9 tetrahedral 3D LUT core (9 MULs/px, zero clamp, shift-only cell indexing).
 * Strides in bytes (R fastest): dR = 3, dG = 27 (9*3), dB = 243 (81*3), c111 = c000 + 273.
 * Bit-exact to convex sum (w0*c000 + wa*va + wb*vb + w1*c111 + 128) >> 8 on ARM two's-complement ASR #8.
 */
static inline __attribute__((always_inline)) void lut_eval_core(
    const uint8_t *const lut, uint32_t rv, uint32_t gv, uint32_t bv,
    uint8_t *out_r, uint8_t *out_g, uint8_t *out_b)
{
    uint32_t idx = (((bv >> 5) * 9UL + (gv >> 5)) * 9UL + (rv >> 5)) * 3UL;
    const uint8_t *const c000 = lut + idx;
    const uint8_t *const c111 = c000 + 273U;

    int32_t dr = (int32_t)k_lut_frac[rv];
    int32_t dg = (int32_t)k_lut_frac[gv];
    int32_t db = (int32_t)k_lut_frac[bv];

    const uint8_t *va;
    const uint8_t *vb;
    int32_t d_hi, d_mid, d_lo;

    if (dr >= dg)
    {
        if (dg >= db)      { va = c000 + 3U;   vb = c000 + 30U;  d_hi = dr; d_mid = dg; d_lo = db; }
        else if (dr >= db) { va = c000 + 3U;   vb = c000 + 246U; d_hi = dr; d_mid = db; d_lo = dg; }
        else               { va = c000 + 243U; vb = c000 + 246U; d_hi = db; d_mid = dr; d_lo = dg; }
    }
    else
    {
        if (db >= dg)      { va = c000 + 243U; vb = c000 + 270U; d_hi = db; d_mid = dg; d_lo = dr; }
        else if (db >= dr) { va = c000 + 27U;  vb = c000 + 270U; d_hi = dg; d_mid = db; d_lo = dr; }
        else               { va = c000 + 27U;  vb = c000 + 30U;  d_hi = dg; d_mid = dr; d_lo = db; }
    }

    int32_t c0 = (int32_t)c000[0];
    int32_t a0 = (int32_t)va[0];
    int32_t b0 = (int32_t)vb[0];
    *out_r = (uint8_t)(c0 + ((d_hi * (a0 - c0) + d_mid * (b0 - a0) + d_lo * ((int32_t)c111[0] - b0) + 128L) >> 8));

    int32_t c1 = (int32_t)c000[1];
    int32_t a1 = (int32_t)va[1];
    int32_t b1 = (int32_t)vb[1];
    *out_g = (uint8_t)(c1 + ((d_hi * (a1 - c1) + d_mid * (b1 - a1) + d_lo * ((int32_t)c111[1] - b1) + 128L) >> 8));

    int32_t c2 = (int32_t)c000[2];
    int32_t a2 = (int32_t)va[2];
    int32_t b2 = (int32_t)vb[2];
    *out_b = (uint8_t)(c2 + ((d_hi * (a2 - c2) + d_mid * (b2 - a2) + d_lo * ((int32_t)c111[2] - b2) + 128L) >> 8));
}

static inline void lut_blend_strength(uint8_t *r, uint8_t *g, uint8_t *b,
                                      uint8_t lr, uint8_t lg, uint8_t lb,
                                      uint8_t strength_idx)
{
    /* 0=100%, 1=75%, 2=50%, 3=25% */
    switch (strength_idx)
    {
        case 1U: /* 75% */
            *r = (uint8_t)(((uint32_t)(*r) + (uint32_t)lr * 3UL + 2UL) >> 2);
            *g = (uint8_t)(((uint32_t)(*g) + (uint32_t)lg * 3UL + 2UL) >> 2);
            *b = (uint8_t)(((uint32_t)(*b) + (uint32_t)lb * 3UL + 2UL) >> 2);
            break;
        case 2U: /* 50% */
            *r = (uint8_t)(((uint32_t)(*r) + (uint32_t)lr + 1UL) >> 1);
            *g = (uint8_t)(((uint32_t)(*g) + (uint32_t)lg + 1UL) >> 1);
            *b = (uint8_t)(((uint32_t)(*b) + (uint32_t)lb + 1UL) >> 1);
            break;
        case 3U: /* 25% */
            *r = (uint8_t)(((uint32_t)(*r) * 3UL + (uint32_t)lr + 2UL) >> 2);
            *g = (uint8_t)(((uint32_t)(*g) * 3UL + (uint32_t)lg + 2UL) >> 2);
            *b = (uint8_t)(((uint32_t)(*b) * 3UL + (uint32_t)lb + 2UL) >> 2);
            break;
        default: /* 100% */
            *r = lr;
            *g = lg;
            *b = lb;
            break;
    }
}

/* Exact nearest-integer sqrt over [0, 65535] (zero float, zero division) for gamma-2.0 linear VF mono bake */
static inline uint8_t lut_isqrt_u16_round(uint32_t x)
{
    if (x >= 65025UL)
    {
        return 255U;
    }
    uint32_t root = 0UL;
    uint32_t bit  = 128UL;
    while (bit != 0UL)
    {
        uint32_t cand = root | bit;
        if (cand * cand <= x)
        {
            root = cand;
        }
        bit >>= 1;
    }
    if (x > root * (root + 1UL))
    {
        root++;
    }
    return (uint8_t)root;
}

void __attribute__((optimize("O3"))) c3m1_lut_eval_table_rgb8(
    const uint8_t *lut2187, uint8_t *r, uint8_t *g, uint8_t *b, uint8_t strength_idx)
{
    if (lut2187 == NULL)
    {
        return;
    }
    uint8_t lr, lg, lb;
    lut_eval_core(lut2187, (uint32_t)(*r), (uint32_t)(*g), (uint32_t)(*b), &lr, &lg, &lb);
    if (strength_idx == 0U)
    {
        *r = lr;
        *g = lg;
        *b = lb;
    }
    else
    {
        lut_blend_strength(r, g, b, lr, lg, lb, strength_idx);
    }
}

void __attribute__((optimize("O3"))) c3m1_lut_apply_rgb8(
    uint8_t *r, uint8_t *g, uint8_t *b, uint8_t strength_idx)
{
    if (!s_lut.loaded)
    {
        return;
    }

    if (s_lut.is_mono_dedic)
    {
        uint16_t wr, wg, wb;
        const uint8_t *tone = NULL;
        if (c3m1_lut_get_mono_params(strength_idx, &wr, &wg, &wb, &tone))
        {
            uint32_t rv = *r, gv = *g, bv = *b;
            uint32_t y_lin = ((uint32_t)wr * rv * rv + (uint32_t)wg * gv * gv + (uint32_t)wb * bv * bv + 128UL) >> 8;
            uint8_t  y_out = tone[lut_isqrt_u16_round(y_lin)];
            *r = y_out;
            *g = y_out;
            *b = y_out;
        }
        return;
    }

    uint8_t lr, lg, lb;
    lut_eval_core(s_lut.lut, (uint32_t)(*r), (uint32_t)(*g), (uint32_t)(*b), &lr, &lg, &lb);
    if (strength_idx == 0U)
    {
        *r = lr;
        *g = lg;
        *b = lb;
    }
    else
    {
        lut_blend_strength(r, g, b, lr, lg, lb, strength_idx);
    }
}

void __attribute__((optimize("O3"))) c3m1_lut_apply_rgb8_planar(
    uint8_t *r, uint8_t *g, uint8_t *b, uint32_t count, uint8_t strength_idx)
{
    if (!s_lut.loaded || count == 0UL)
    {
        return;
    }

    if (s_lut.is_mono_dedic)
    {
        uint16_t wr, wg, wb;
        const uint8_t *tone = NULL;
        if (c3m1_lut_get_mono_params(strength_idx, &wr, &wg, &wb, &tone))
        {
            for (uint32_t i = 0UL; i < count; i++)
            {
                uint32_t rv = r[i], gv = g[i], bv = b[i];
                uint32_t y_lin = ((uint32_t)wr * rv * rv + (uint32_t)wg * gv * gv + (uint32_t)wb * bv * bv + 128UL) >> 8;
                uint8_t  y_out = tone[lut_isqrt_u16_round(y_lin)];
                r[i] = y_out;
                g[i] = y_out;
                b[i] = y_out;
            }
        }
        return;
    }

    const uint8_t *const lut = s_lut.lut;
    if (strength_idx == 1U)
    {
        for (uint32_t i = 0UL; i < count; i++)
        {
            uint32_t rv = r[i], gv = g[i], bv = b[i];
            uint8_t lr, lg, lb;
            lut_eval_core(lut, rv, gv, bv, &lr, &lg, &lb);
            r[i] = (uint8_t)((rv + (uint32_t)lr * 3UL + 2UL) >> 2);
            g[i] = (uint8_t)((gv + (uint32_t)lg * 3UL + 2UL) >> 2);
            b[i] = (uint8_t)((bv + (uint32_t)lb * 3UL + 2UL) >> 2);
        }
    }
    else if (strength_idx == 2U)
    {
        for (uint32_t i = 0UL; i < count; i++)
        {
            uint32_t rv = r[i], gv = g[i], bv = b[i];
            uint8_t lr, lg, lb;
            lut_eval_core(lut, rv, gv, bv, &lr, &lg, &lb);
            r[i] = (uint8_t)((rv + (uint32_t)lr + 1UL) >> 1);
            g[i] = (uint8_t)((gv + (uint32_t)lg + 1UL) >> 1);
            b[i] = (uint8_t)((bv + (uint32_t)lb + 1UL) >> 1);
        }
    }
    else if (strength_idx == 3U)
    {
        for (uint32_t i = 0UL; i < count; i++)
        {
            uint32_t rv = r[i], gv = g[i], bv = b[i];
            uint8_t lr, lg, lb;
            lut_eval_core(lut, rv, gv, bv, &lr, &lg, &lb);
            r[i] = (uint8_t)((rv * 3UL + (uint32_t)lr + 2UL) >> 2);
            g[i] = (uint8_t)((gv * 3UL + (uint32_t)lg + 2UL) >> 2);
            b[i] = (uint8_t)((bv * 3UL + (uint32_t)lb + 2UL) >> 2);
        }
    }
    else
    {
        /* strength_idx == 0U (100%, default) or any out-of-range value */
        for (uint32_t i = 0UL; i < count; i++)
        {
            uint8_t lr, lg, lb;
            lut_eval_core(lut, (uint32_t)r[i], (uint32_t)g[i], (uint32_t)b[i], &lr, &lg, &lb);
            r[i] = lr;
            g[i] = lg;
            b[i] = lb;
        }
    }
}

const uint16_t * __attribute__((optimize("O3"))) c3m1_lut_vf3d_prepare(uint8_t strength_idx)
{
    if (!s_lut.loaded)
    {
        return NULL;
    }

    uint32_t scratch_sz = 0UL;
    uint8_t *scratch    = c3m1_jpeg_get_vf_scratch_buf(&scratch_sz);
    if (scratch == NULL || scratch_sz < (C3M1_VF_LUT3D_OFFSET + C3M1_VF_LUT3D_BYTES))
    {
        return NULL;
    }

    uint16_t *const tbl = (uint16_t *)(void *)(scratch + C3M1_VF_LUT3D_OFFSET);
    if (s_lut.vf3d_valid && s_lut.vf3d_gen == s_lut.gen && s_lut.vf3d_str == strength_idx)
    {
        return tbl;
    }

    uint16_t *dst = tbl;

    if (s_lut.is_mono_dedic)
    {
        uint16_t wr, wg, wb;
        const uint8_t *tone = NULL;
        if (!c3m1_lut_get_mono_params(strength_idx, &wr, &wg, &wb, &tone))
        {
            return NULL;
        }
        /* Pre-bake 16(R) x 32(G) x 16(B) strictly neutral RGB565 (R5 == G6/2 == B5, skips 1.75x chroma boost) */
        for (uint32_t r4 = 0UL; r4 < 16UL; r4++)
        {
            uint32_t r8 = r4 * 17UL;
            uint32_t wr_r2 = (uint32_t)wr * r8 * r8;
            for (uint32_t g5 = 0UL; g5 < 32UL; g5++)
            {
                uint32_t g8 = (g5 * 255UL + 15UL) / 31UL;
                uint32_t wg_g2 = wr_r2 + (uint32_t)wg * g8 * g8 + 128UL;
                for (uint32_t b4 = 0UL; b4 < 16UL; b4++)
                {
                    uint32_t b8    = b4 * 17UL;
                    uint32_t y_lin = (wg_g2 + (uint32_t)wb * b8 * b8) >> 8;
                    uint8_t  y_out = tone[lut_isqrt_u16_round(y_lin)];
                    uint32_t y5    = ((uint32_t)y_out * 249UL + 1014UL) >> 11;
                    *dst++         = (uint16_t)(y5 * 0x0841UL);
                }
            }
        }
    }
    else
    {
        const uint8_t *const lut = s_lut.lut;

        /* Pre-bake 16(R) x 32(G) x 16(B) LE RGB565: 1.75x VF chroma boost -> 9x9x9 tetrahedral LUT -> strength */
        for (uint32_t r4 = 0UL; r4 < 16UL; r4++)
        {
            int32_t r8 = (int32_t)(r4 * 17UL); /* Exact 0..255 */
            for (uint32_t g5 = 0UL; g5 < 32UL; g5++)
            {
                int32_t g8 = (int32_t)((g5 * 255UL + 15UL) / 31UL);
                for (uint32_t b4 = 0UL; b4 < 16UL; b4++)
                {
                    int32_t b8 = (int32_t)(b4 * 17UL);

                    /* Match normal COLOR viewfinder 1.75x chroma expansion before LUT (approximates JPEG 3x3 CCM) */
                    int32_t y  = (r8 + (g8 << 1) + b8 + 2L) >> 2;
                    int32_t y3 = y + (y << 1);
                    int32_t cr = ((r8 << 3) - r8 - y3 + 2L) >> 2;
                    int32_t cg = ((g8 << 3) - g8 - y3 + 2L) >> 2;
                    int32_t cb = ((b8 << 3) - b8 - y3 + 2L) >> 2;

                    uint8_t sr = (cr <= 0L) ? 0U : ((cr >= 255L) ? 255U : (uint8_t)cr);
                    uint8_t sg = (cg <= 0L) ? 0U : ((cg >= 255L) ? 255U : (uint8_t)cg);
                    uint8_t sb = (cb <= 0L) ? 0U : ((cb >= 255L) ? 255U : (uint8_t)cb);

                    uint8_t lr, lg, lb;
                    lut_eval_core(lut, sr, sg, sb, &lr, &lg, &lb);
                    if (strength_idx == 0U)
                    {
                        sr = lr;
                        sg = lg;
                        sb = lb;
                    }
                    else
                    {
                        lut_blend_strength(&sr, &sg, &sb, lr, lg, lb, strength_idx);
                    }

                    /* Exact shift-only RGB8 -> LE RGB565 rounding (bit-exact to round(v*31/255) & round(v*63/255)) */
                    uint32_t r5 = ((uint32_t)sr * 249UL + 1014UL) >> 11;
                    uint32_t g6 = ((uint32_t)sg * 253UL +  505UL) >> 10;
                    uint32_t b5 = ((uint32_t)sb * 249UL + 1014UL) >> 11;
                    *dst++ = (uint16_t)((r5 << 11) | (g6 << 5) | b5);
                }
            }
        }
    }

    s_lut.vf3d_gen   = s_lut.gen;
    s_lut.vf3d_str   = strength_idx;
    s_lut.vf3d_valid = 1U;
    return tbl;
}
