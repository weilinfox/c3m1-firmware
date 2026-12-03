/**
 * @file        c3m1_lut.c
 * @brief       SD-card external 9x9x9 3D LUT (.c3f) loader, directory scanner,
 *              and zero-float Cortex-M3 tetrahedral interpolator.
 */

#include <stdio.h>
#include <string.h>

#include "c3m1_lut.h"
#include "c3m1_jpeg.h"
#include "fatfs.h"

_Static_assert(sizeof(c3m1_c3f_hdr_t) == C3M1_C3F_HDR_BYTES, "c3m1_c3f_hdr_t must be 32 bytes");

typedef struct
{
    uint8_t  lut[C3M1_LUT_DATA_BYTES]; /* 2187 B: ((b * 9 + g) * 9 + r) * 3, RGB8 */
    uint8_t  loaded;
    uint8_t  flags;
    uint8_t  pad[2];
    uint32_t gen;                      /* Increments on every load/unload for VF LUT cache invalidation */
    char     name[C3M1_LUT_NAME_MAX];  /* Display name from header (or filename stem fallback) */
    char     file[C3M1_LUT_NAME_MAX];  /* Active filename inside 0:/LUTS/ */
} c3m1_lut_state_t;

static c3m1_lut_state_t s_lut;

static uint32_t lut_crc32_ieee(const uint8_t *data, uint32_t len)
{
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
    if (s_lut.loaded || s_lut.file[0] != '\0')
    {
        s_lut.loaded  = 0U;
        s_lut.flags   = 0U;
        s_lut.name[0] = '\0';
        s_lut.file[0] = '\0';
        s_lut.gen++;
    }
}

uint8_t c3m1_lut_load_file(const char *filename)
{
    if (!lut_valid_filename(filename))
    {
        c3m1_lut_unload();
        return 0U;
    }

    uint32_t scratch_sz = 0UL;
    uint8_t *scratch    = c3m1_jpeg_get_scratch_buf(&scratch_sz);
    uint32_t fil_sz     = (uint32_t)((sizeof(FIL) + 3U) & ~3U);
    uint32_t raw_sz     = (uint32_t)((C3M1_C3F_FILE_SIZE + 3U) & ~3U);
    if (scratch == NULL || scratch_sz < (fil_sz + raw_sz))
    {
        return 0U;
    }

    /* Borrow end of scratch for FIL + staging buffer so stack stays tiny and s_lut stays atomic */
    uint8_t *raw = scratch + ((scratch_sz - fil_sz - raw_sz) & ~3UL);
    FIL     *fp  = (FIL *)(raw + raw_sz);

    char path[32];
    snprintf(path, sizeof(path), "%s/%s", C3M1_LUT_DIR, filename);

    if (f_open(fp, path, FA_READ) != FR_OK)
    {
        return 0U;
    }

    FSIZE_t fsz = f_size(fp);
    UINT    br  = 0U;
    FRESULT fr  = FR_INT_ERR;
    if (fsz == (FSIZE_t)C3M1_C3F_FILE_SIZE)
    {
        fr = f_read(fp, raw, C3M1_C3F_FILE_SIZE, &br);
    }
    f_close(fp);

    if (fr != FR_OK || br != C3M1_C3F_FILE_SIZE)
    {
        return 0U;
    }

    c3m1_c3f_hdr_t hdr;
    memcpy(&hdr, raw, sizeof(hdr));
    if (hdr.magic != C3M1_C3F_MAGIC ||
        hdr.version != C3M1_C3F_VERSION ||
        hdr.grid_size != C3M1_LUT_GRID)
    {
        return 0U;
    }

    uint32_t file_crc = 0UL;
    memcpy(&file_crc, raw + (C3M1_C3F_FILE_SIZE - 4U), 4U);
    uint32_t calc_crc = lut_crc32_ieee(raw, C3M1_C3F_FILE_SIZE - 4U);
    if (file_crc != calc_crc)
    {
        return 0U;
    }

    memcpy(s_lut.lut, raw + C3M1_C3F_HDR_BYTES, C3M1_LUT_DATA_BYTES);
    s_lut.flags  = hdr.flags;
    s_lut.loaded = 1U;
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

uint32_t c3m1_lut_generation(void)
{
    return s_lut.gen;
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
        if (fno->fsize != (FSIZE_t)C3M1_C3F_FILE_SIZE)
        {
            continue;
        }
        if (!lut_valid_filename(fno->fname))
        {
            continue;
        }
        if (count < max_count)
        {
            strncpy(out_files[count], fno->fname, C3M1_LUT_NAME_MAX - 1U);
            out_files[count][C3M1_LUT_NAME_MAX - 1U] = '\0';
            count++;
        }
    }
    f_closedir(dp);

    /* Simple insertion sort for deterministic menu order */
    for (uint8_t i = 1U; i < count; i++)
    {
        char key[C3M1_LUT_NAME_MAX];
        memcpy(key, out_files[i], C3M1_LUT_NAME_MAX);
        int16_t j = (int16_t)i - 1;
        while (j >= 0 && lut_strcasecmp_ascii(out_files[j], key) > 0)
        {
            memcpy(out_files[j + 1], out_files[j], C3M1_LUT_NAME_MAX);
            j--;
        }
        memcpy(out_files[j + 1], key, C3M1_LUT_NAME_MAX);
    }
    return count;
}

static inline uint8_t clamp_u8_i32(int32_t v)
{
    if (v <= 0L)   return 0U;
    if (v >= 255L) return 255U;
    return (uint8_t)v;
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

/*
 * Pure-integer 9x9x9 tetrahedral 3D LUT interpolation (Sakamoto 6-tetrahedra decomposition).
 * Strides in bytes (R fastest): dR = 3, dG = 27 (9*3), dB = 243 (81*3).
 */
void __attribute__((optimize("O2"))) c3m1_lut_apply_rgb8(
    uint8_t *r, uint8_t *g, uint8_t *b, uint8_t strength_idx)
{
    if (!s_lut.loaded)
    {
        return;
    }

    uint32_t rv = (uint32_t)(*r);
    uint32_t gv = (uint32_t)(*g);
    uint32_t bv = (uint32_t)(*b);

    /* Exact endpoint mapping: 0 -> (0, 0), 255 -> (7, 256), zero division */
    uint32_t tr = (rv << 3) + ((rv + 16UL) >> 5);
    uint32_t tg = (gv << 3) + ((gv + 16UL) >> 5);
    uint32_t tb = (bv << 3) + ((bv + 16UL) >> 5);

    uint32_t ir = (tr >= 2048UL) ? 7UL : (tr >> 8);
    uint32_t ig = (tg >= 2048UL) ? 7UL : (tg >> 8);
    uint32_t ib = (tb >= 2048UL) ? 7UL : (tb >> 8);

    int32_t dr = (int32_t)(tr - (ir << 8)); /* 0..256 */
    int32_t dg = (int32_t)(tg - (ig << 8)); /* 0..256 */
    int32_t db = (int32_t)(tb - (ib << 8)); /* 0..256 */

    const uint8_t *const c000 = &s_lut.lut[((ib * 9UL + ig) * 9UL + ir) * 3UL];
    const uint8_t *const c111 = c000 + 273U; /* +243 (dB) + 27 (dG) + 3 (dR) */
    const uint8_t *va;
    const uint8_t *vb;
    int32_t w0, wa, wb, w1;

    if (dr >= dg)
    {
        if (dg >= db)
        {
            /* dr >= dg >= db: c000, c100, c110, c111 */
            va = c000 + 3U;
            vb = c000 + 30U;
            w0 = 256L - dr; wa = dr - dg; wb = dg - db; w1 = db;
        }
        else if (dr >= db)
        {
            /* dr >= db > dg: c000, c100, c101, c111 */
            va = c000 + 3U;
            vb = c000 + 246U;
            w0 = 256L - dr; wa = dr - db; wb = db - dg; w1 = dg;
        }
        else
        {
            /* db > dr >= dg: c000, c001, c101, c111 */
            va = c000 + 243U;
            vb = c000 + 246U;
            w0 = 256L - db; wa = db - dr; wb = dr - dg; w1 = dg;
        }
    }
    else
    {
        if (db >= dg)
        {
            /* db >= dg > dr: c000, c001, c011, c111 */
            va = c000 + 243U;
            vb = c000 + 270U;
            w0 = 256L - db; wa = db - dg; wb = dg - dr; w1 = dr;
        }
        else if (db >= dr)
        {
            /* dg > db >= dr: c000, c010, c011, c111 */
            va = c000 + 27U;
            vb = c000 + 270U;
            w0 = 256L - dg; wa = dg - db; wb = db - dr; w1 = dr;
        }
        else
        {
            /* dg > dr > db: c000, c010, c110, c111 */
            va = c000 + 27U;
            vb = c000 + 30U;
            w0 = 256L - dg; wa = dg - dr; wb = dr - db; w1 = db;
        }
    }

    uint8_t lr = clamp_u8_i32((w0 * (int32_t)c000[0] + wa * (int32_t)va[0] + wb * (int32_t)vb[0] + w1 * (int32_t)c111[0] + 128L) >> 8);
    uint8_t lg = clamp_u8_i32((w0 * (int32_t)c000[1] + wa * (int32_t)va[1] + wb * (int32_t)vb[1] + w1 * (int32_t)c111[1] + 128L) >> 8);
    uint8_t lb = clamp_u8_i32((w0 * (int32_t)c000[2] + wa * (int32_t)va[2] + wb * (int32_t)vb[2] + w1 * (int32_t)c111[2] + 128L) >> 8);

    lut_blend_strength(r, g, b, lr, lg, lb, strength_idx);
}

void c3m1_lut_preview_1d_rgb8(uint8_t v, uint8_t strength_idx,
                              uint8_t *out_r, uint8_t *out_g, uint8_t *out_b)
{
    uint8_t r = v, g = v, b = v;
    if (s_lut.loaded)
    {
        /* Neutral diagonal (v,v,v) interpolates straight between c(i,i,i) and c(i+1,i+1,i+1) */
        uint32_t tv = ((uint32_t)v << 3) + (((uint32_t)v + 16UL) >> 5);
        uint32_t iv = (tv >= 2048UL) ? 7UL : (tv >> 8);
        int32_t  f  = (int32_t)(tv - (iv << 8));
        int32_t  w0 = 256L - f;
        const uint8_t *c0 = &s_lut.lut[iv * 273UL];
        const uint8_t *c1 = c0 + 273U;
        uint8_t lr = clamp_u8_i32((w0 * (int32_t)c0[0] + f * (int32_t)c1[0] + 128L) >> 8);
        uint8_t lg = clamp_u8_i32((w0 * (int32_t)c0[1] + f * (int32_t)c1[1] + 128L) >> 8);
        uint8_t lb = clamp_u8_i32((w0 * (int32_t)c0[2] + f * (int32_t)c1[2] + 128L) >> 8);
        lut_blend_strength(&r, &g, &b, lr, lg, lb, strength_idx);
    }
    if (out_r != NULL) *out_r = r;
    if (out_g != NULL) *out_g = g;
    if (out_b != NULL) *out_b = b;
}
