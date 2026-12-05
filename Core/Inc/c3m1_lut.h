/**
 * @file        c3m1_lut.h
 * @brief       SD-card external 3D/Mono LUT (.c3f) loader and zero-float tetrahedral interpolator.
 *              Loads 9x9x9 RGB8 / Dedicated Mono 1D LUTs from 0:/LUTS/ plus built-in Flash Candy LUT.
 */

#ifndef C3M1_LUT_H_
#define C3M1_LUT_H_

#include <stdint.h>

#define C3M1_LUT_DIR             "0:/LUTS"
#define C3M1_C3F_MAGIC           0x31463343UL /* "C3F1" little-endian */
#define C3M1_C3F_VERSION         1U           /* Unified .c3f format (grid_size=9: 3D RGB8 2224 B; grid_size=1: Mono 1D 292 B) */
#define C3M1_LUT_GRID            9U           /* 9x9x9 = 729 nodes (8 = 2^3 intervals -> shift-only indexing) */
#define C3M1_LUT_MONO_GRID       1U           /* Dedicated Monochrome: 1D 256-entry tone curve + linear RGB weights */
#define C3M1_LUT_DATA_BYTES      (C3M1_LUT_GRID * C3M1_LUT_GRID * C3M1_LUT_GRID * 3U) /* 2187 B */
#define C3M1_LUT_MONO_BYTES      256U         /* 256-entry sRGB8 -> sRGB8 tone curve */
#define C3M1_C3F_HDR_BYTES       32U
#define C3M1_C3F_FILE_SIZE       (C3M1_C3F_HDR_BYTES + C3M1_LUT_DATA_BYTES + 1U + 4U) /* 2224 B */
#define C3M1_C3F_MONO_FILE_SIZE  (C3M1_C3F_HDR_BYTES + C3M1_LUT_MONO_BYTES + 4U)      /* 292 B */
#define C3M1_LUT_NAME_MAX        16U          /* 15 ASCII chars + NUL */
#define C3M1_LUT_SCAN_MAX        16U          /* Max .c3f files listed in COLOR MODE submenu */

#define C3M1_C3F_FLAG_MONO       0x01U        /* Monochrome flag (required for grid_size=1 dedicated mono; optional hint for 3D) */

/* Pre-baked 16(R) x 32(G) x 16(B) LE RGB565 live-viewfinder 3D LUT in idle tail of s_bayer_strip (0 B .bss) */
#define C3M1_VF_LUT3D_OFFSET     (18UL * 640UL + 320UL)    /* 11,840 B (4-byte aligned, after vf_ring + aa_clean + peak_g) */
#define C3M1_VF_LUT3D_BYTES      (16UL * 32UL * 16UL * 2UL) /* 16,384 B (8,192 x uint16_t LE RGB565) */

typedef struct __attribute__((packed))
{
    uint32_t magic;         /* C3M1_C3F_MAGIC ("C3F1") */
    uint8_t  version;       /* C3M1_C3F_VERSION (1) */
    uint8_t  grid_size;     /* 9 = 9x9x9 3D RGB8 (2224 B); 1 = Dedicated Mono 1D-256 + RGB weights (292 B) */
    uint8_t  flags;         /* Bitflags (C3M1_C3F_FLAG_*) */
    uint8_t  reserved0;     /* 0 */
    char     name[16];      /* Null-terminated ASCII display name (<= 15 chars) */
    union __attribute__((packed))
    {
        uint8_t reserved[8]; /* grid=9: zero padding */
        struct __attribute__((packed))
        {
            uint16_t wr;     /* grid=1 mono: LE linear R weight (wr + wg + wb == 256) */
            uint16_t wg;     /* grid=1 mono: LE linear G weight */
            uint16_t wb;     /* grid=1 mono: LE linear B weight */
            uint16_t pad;    /* 0 */
        } mono;
    } ext;
} c3m1_c3f_hdr_t;

void        c3m1_lut_unload(void);
void        c3m1_lut_load_builtin_candy(void);
void        c3m1_lut_load_builtin_candy2(void);
void        c3m1_lut_load_builtin_clear(void);
void        c3m1_lut_load_builtin_for_mode(uint8_t color_mode);
uint8_t     c3m1_lut_load_file(const char *filename);
uint8_t     c3m1_lut_is_active(void);
uint8_t     c3m1_lut_is_mono_dedic(void);
const char *c3m1_lut_display_name(void);
const char *c3m1_lut_active_file(void);

/*
 * Return strength-blended linear RGB weights (strictly summing to 256) and 256-entry 1D tone LUT
 * for an active Dedicated Mono .c3f (grid_size=1; strength_idx: 0=100%, 1=75%, 2=50%, 3=25%).
 * Returns 1 if active dedicated mono LUT was resolved, 0 otherwise.
 */
uint8_t     c3m1_lut_get_mono_params(uint8_t strength_idx,
                                     uint16_t *out_wr, uint16_t *out_wg, uint16_t *out_wb,
                                     const uint8_t **out_tone_lut);

/* Scan 0:/LUTS for valid-sized *.c3f files (ASCII <= 15 chars), sorted ascending. Returns count (0..max_count). */
uint8_t     c3m1_lut_scan_dir(char out_files[][C3M1_LUT_NAME_MAX], uint8_t max_count);

/* Pure-integer 9x9x9 tetrahedral 3D LUT interpolation in sRGB8 space (strength: 0=100%, 1=75%, 2=50%, 3=25%). */
void        c3m1_lut_apply_rgb8(uint8_t *r, uint8_t *g, uint8_t *b, uint8_t strength_idx);

/* Pure-integer 9x9x9 tetrahedral 3D LUT evaluation against an arbitrary 2,187-byte RGB8 table (for DNG & 4X playback). */
void        c3m1_lut_eval_table_rgb8(const uint8_t *lut2187, uint8_t *r, uint8_t *g, uint8_t *b, uint8_t strength_idx);

/* Return pointers to built-in Flash tables or currently loaded active 9x9x9 RAM table (NULL if none/mono). */
const uint8_t *c3m1_lut_get_builtin_candy_table(void);
const uint8_t *c3m1_lut_get_builtin_candy2_table(void);
const uint8_t *c3m1_lut_get_builtin_clear_table(void);
const uint8_t *c3m1_lut_get_builtin_table(uint8_t color_mode);
const uint8_t *c3m1_lut_get_active_table(void);

/*
 * Borrow the idle 2,187-byte s_lut.lut buffer during Playback (0 B extra .bss) to hold an embedded DNG 3D LUT.
 * Invalidates active shooting LUT state and sets the borrowed flag; caller restores shooting LUT on playback exit
 * whenever c3m1_lut_pb_clear_borrowed() returns 1.
 */
uint8_t    *c3m1_lut_pb_borrow_buf(void);
uint8_t     c3m1_lut_pb_clear_borrowed(void);

/* Batched planar RGB8 9x9x9 tetrahedral 3D LUT (hoists strength branch & eliminates per-pixel call overhead). */
void        c3m1_lut_apply_rgb8_planar(uint8_t *r, uint8_t *g, uint8_t *b, uint32_t count, uint8_t strength_idx);

/* Invalidate the cached 16x32x16 viewfinder 3D LUT (called whenever s_bayer_strip is borrowed/overwritten). */
void        c3m1_lut_vf3d_invalidate(void);

/*
 * Lazily pre-bake the 16(R) x 32(G) x 16(B) LE RGB565 viewfinder 3D LUT in the idle tail of s_bayer_strip
 * (fused 1.75x chroma boost + 9x9x9 tetrahedral LUT + LUT strength; ~6 ms on miss, ~0.1 us on cache hit).
 * Returns pointer to 8,192-entry LE RGB565 table indexed by ((r4 << 9) | (g5 << 4) | b4), or NULL if inactive.
 */
const uint16_t *c3m1_lut_vf3d_prepare(uint8_t strength_idx);

#endif /* C3M1_LUT_H_ */
