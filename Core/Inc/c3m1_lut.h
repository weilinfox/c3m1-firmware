/**
 * @file        c3m1_lut.h
 * @brief       SD-card external 3D LUT (.c3f) loader and zero-float tetrahedral interpolator.
 *              Loads 9x9x9 RGB8 3D LUTs strictly from 0:/LUTS/ (.c3f files, 0 bytes built-in Flash LUTs).
 */

#ifndef C3M1_LUT_H_
#define C3M1_LUT_H_

#include <stdint.h>

#define C3M1_LUT_DIR             "0:/LUTS"
#define C3M1_C3F_MAGIC           0x31463343UL /* "C3F1" little-endian */
#define C3M1_C3F_VERSION         1U
#define C3M1_LUT_GRID            9U           /* 9x9x9 = 729 nodes (8 = 2^3 intervals -> shift-only indexing) */
#define C3M1_LUT_DATA_BYTES      (C3M1_LUT_GRID * C3M1_LUT_GRID * C3M1_LUT_GRID * 3U) /* 2187 B */
#define C3M1_C3F_HDR_BYTES       32U
#define C3M1_C3F_FILE_SIZE       (C3M1_C3F_HDR_BYTES + C3M1_LUT_DATA_BYTES + 1U + 4U) /* 2224 B */
#define C3M1_LUT_NAME_MAX        16U          /* 15 ASCII chars + NUL */
#define C3M1_LUT_SCAN_MAX        16U          /* Max .c3f files listed in COLOR MODE submenu */

#define C3M1_C3F_FLAG_MONO       0x01U        /* Optional monochrome hint */

typedef struct __attribute__((packed))
{
    uint32_t magic;         /* C3M1_C3F_MAGIC ("C3F1") */
    uint8_t  version;       /* C3M1_C3F_VERSION (1) */
    uint8_t  grid_size;     /* C3M1_LUT_GRID (9) */
    uint8_t  flags;         /* Bitflags (C3M1_C3F_FLAG_*) */
    uint8_t  reserved0;     /* 0 */
    char     name[16];      /* Null-terminated ASCII display name (<= 15 chars) */
    uint8_t  reserved[8];   /* 0 (reserved for future 1D curve / grain metadata) */
} c3m1_c3f_hdr_t;

void        c3m1_lut_unload(void);
uint8_t     c3m1_lut_load_file(const char *filename);
uint8_t     c3m1_lut_is_active(void);
uint32_t    c3m1_lut_generation(void);
const char *c3m1_lut_display_name(void);
const char *c3m1_lut_active_file(void);

/* Scan 0:/LUTS for valid-sized *.c3f files (ASCII <= 15 chars), sorted ascending. Returns count (0..max_count). */
uint8_t     c3m1_lut_scan_dir(char out_files[][C3M1_LUT_NAME_MAX], uint8_t max_count);

/* Pure-integer 9x9x9 tetrahedral 3D LUT interpolation in sRGB8 space (strength: 0=100%, 1=75%, 2=50%, 3=25%). */
void        c3m1_lut_apply_rgb8(uint8_t *r, uint8_t *g, uint8_t *b, uint8_t strength_idx);

/* Fast neutral-axis 1D preview LUT(v,v,v) -> (r,g,b) for zero-FPS-cost live viewfinder tone & tint preview. */
void        c3m1_lut_preview_1d_rgb8(uint8_t v, uint8_t strength_idx,
                                     uint8_t *out_r, uint8_t *out_g, uint8_t *out_b);

#endif /* C3M1_LUT_H_ */
