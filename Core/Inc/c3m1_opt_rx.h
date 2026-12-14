/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_opt_rx.h
 * @brief       C3OPT v1 optical firmware/file transfer engine for C3M1:
 *              - 48x36 8-color (3 bit/cell) grid with 4 corner finders + 4-edge color calibration
 *              - Inner spatial FEC: 3-way interleaved RS(204, 176) (corrects up to 42 B / frame) + CRC-32
 *              - Outer temporal FEC: Systematic Cauchy RS(K+M, K) (K<=16, M<=8, 8 KB stripes)
 *              - Zero heap, zero floating-point, 0 B permanent .bss (all scratch caller-supplied).
 */

#ifndef C3M1_OPT_RX_H_
#define C3M1_OPT_RX_H_

#include <stddef.h>
#include <stdint.h>

#define C3OPT_MAGIC             0x4F33U /* "3O" little-endian */
#define C3OPT_GRID_COLS         48U
#define C3OPT_GRID_ROWS         36U
#define C3OPT_GRID_CELLS        (C3OPT_GRID_COLS * C3OPT_GRID_ROWS) /* 1,728 */
#define C3OPT_DATA_CELLS        1632U   /* 1728 - 64 corner - 32 cal = 1632 */
#define C3OPT_FRAME_RAW_BYTES   612U    /* 1632 * 3 / 8 = 612 = 3 * 204 */
#define C3OPT_RS_N              204U
#define C3OPT_RS_K              176U
#define C3OPT_RS_PAR            28U     /* t = 14 bytes/block -> 42 bytes/frame interleaved */
#define C3OPT_RS_BLOCKS         3U
#define C3OPT_PLAIN_BYTES       528U    /* 12B hdr + 512B payload + 4B CRC-32 */
#define C3OPT_BLOCK_BYTES       512U    /* SD sector aligned */
#define C3OPT_STRIPE_MAX_K      16U     /* 16 * 512 B = 8,192 B per stripe */
#define C3OPT_STRIPE_MAX_M      8U      /* Up to 8 temporal parity frames per stripe (cache holds 4) */
#define C3OPT_MAX_FILE_BYTES    (512UL * 1024UL) /* 512 KB max (64 stripes) */
#define C3OPT_MAX_STRIPES       64U

#define C3OPT_TYPE_FW           0U      /* /CAYE_FW/c3m1_app.c3fw */
#define C3OPT_TYPE_LUT          1U      /* /LUTS/<name>.c3f */
#define C3OPT_TYPE_TIME         2U      /* Single-frame local clock sync ("C3TM" + YYYY/MM/DD/HH/MM/SS) */

#define C3OPT_TIME_MAGIC        0x4D543343UL /* "C3TM" little-endian */

/* Payload compression mode (bits 3..4 of c3opt_frame_t.flags) */
#define C3OPT_FLAG_COMP_MASK    0x18U
#define C3OPT_COMP_NONE         0x00U   /* Raw uncompressed file */
#define C3OPT_COMP_LZMA         0x08U   /* 12B C3Z1 hdr + raw LZMA1 (dict=16KB, lc=2, lp=0, pb=2) */
#define C3OPT_COMP_BCJ_LZMA     0x10U   /* 12B C3Z1 hdr + ARM Thumb-2 BL BCJ + raw LZMA1 */

#define C3OPT_COMP_MAGIC        0x315A3343UL /* "C3Z1" little-endian */
#define C3OPT_COMP_HDR_SIZE     12U
#define C3OPT_LZMA_DICT_SIZE    16384U
#define C3OPT_LZMA_LC           2U
#define C3OPT_LZMA_LP           0U
#define C3OPT_LZMA_PB           2U
#define C3OPT_LZMA_NUM_PROBS    (1846U + (768U << (C3OPT_LZMA_LC + C3OPT_LZMA_LP))) /* 4,918 */
#define C3OPT_LZMA_SCRATCH_MIN  30320UL /* 16384 dict + 9836 probs + 2048 in + 2048 out = 30316 B */

#define C3OPT_THUMB_W           160U
#define C3OPT_THUMB_H           120U
#define C3OPT_THUMB_BYTES       (C3OPT_THUMB_W * C3OPT_THUMB_H) /* 19,200 B */

/* Pass-2 bucket + RGB workspace (fits inside the 19,200 B Pass-1 thumb region after Pass 1 ends) */
typedef struct
{
    uint16_t head[240];                         /*   480 B: bucket head per even sensor row (0..239) */
    uint16_t next[C3OPT_GRID_CELLS];            /* 3,456 B: linked-list next cell index */
    uint16_t cell_sx[C3OPT_GRID_CELLS];         /* 3,456 B: target sensor X (0..639) */
    uint8_t  cell_rgb[C3OPT_GRID_CELLS][3];     /* 5,184 B: sampled (R, G, B) per cell */
} c3opt_pass2_ws_t;                             /* Total: 12,576 B <= 19,200 B */

typedef struct
{
    int16_t x_q4[4];    /* Detected 4 corner centers (TL, TR, BL, BR) in 640x480 sensor Q4 coords */
    int16_t y_q4[4];
    uint8_t found_mask; /* Bitmask bit 0..3 = TL, TR, BL, BR */
    uint8_t valid;      /* 1 if all 4 corners pass convex quadrilateral geometry check */
} c3opt_corners_t;

typedef struct
{
    uint16_t magic;
    uint8_t  flags;
    uint8_t  session_id;
    uint32_t file_size;
    uint16_t stripe_idx;
    uint8_t  sym_idx;
    uint8_t  k_cur;     /* 1..16 */
    uint8_t  m_par;     /* 0..8 */
    uint8_t  rs_fixed;  /* Total RS byte errors repaired in this frame */
    uint8_t  payload[C3OPT_BLOCK_BYTES];
} c3opt_frame_t;

/* Grid topology helpers */
uint8_t c3opt_cell_role(uint8_t r, uint8_t c, uint8_t *out_cal_edge, uint8_t *out_cal_idx);

/* Inner spatial FEC: RS(204, 176) over GF(256) (poly 0x11D, roots alpha^0..alpha^27) */
void    c3opt_rs_encode_204(const uint8_t data[C3OPT_RS_K], uint8_t parity[C3OPT_RS_PAR]);
int8_t  c3opt_rs_decode_204(uint8_t cw[C3OPT_RS_N]); /* Returns 0..14 corrected, or -1 on error */

/* Frame pack/unpack (3-way interleaved RS(204,176) + IEEE CRC-32) */
void    c3opt_pack_frame(const c3opt_frame_t *in, uint8_t out_raw[C3OPT_FRAME_RAW_BYTES]);
uint8_t c3opt_unpack_frame(const uint8_t raw[C3OPT_FRAME_RAW_BYTES], c3opt_frame_t *out);

/* Outer temporal FEC: Systematic Cauchy RS(K+M, K) over GF(256) */
void    c3opt_cauchy_encode(const uint8_t *data_blocks, uint8_t k, uint8_t p_idx,
                            uint8_t out_par[C3OPT_BLOCK_BYTES]);
uint8_t c3opt_cauchy_solve(uint8_t *data_blocks, uint16_t have_data_mask,
                           uint8_t *par_blocks, const uint8_t *par_p_idx,
                           uint8_t par_cnt, uint8_t k);

/* Pass-1 corner detector on 160x120 grayscale thumbnail (4x downsampled from 640x480) */
uint8_t c3opt_find_corners(const uint8_t *thumb, c3opt_corners_t *out);
/* Fast handheld local-window tracker (+/-64x+/-56 sensor px around prev corners;
 * if allow_fallback!=0, falls back to full-frame c3opt_find_corners when local search misses). */
uint8_t c3opt_track_corners(const uint8_t *thumb, const c3opt_corners_t *prev,
                            uint8_t allow_fallback, c3opt_corners_t *out);

/* Pass-2 projective homography bucket builder with radial barrel distortion + optical center offset
 * (lens_distort_i8 in C3M1 units of 0.002 at r0=400px, e.g. -36 for stock 6mm F1.6; cx/cy_off_i8 in px) */
uint8_t c3opt_build_pass2_buckets(const c3opt_corners_t *corners, int8_t lens_distort_i8,
                                  int8_t cx_off_i8, int8_t cy_off_i8, c3opt_pass2_ws_t *ws);

/* Pass-2 per-even-row Bayer GRBG sampler (call once per even row y=0,2..478 when head[y>>1]!=0xFFFF) */
void    c3opt_sample_bayer_pair(uint16_t y_even, const uint8_t *row_even_644,
                                const uint8_t *row_odd_644, c3opt_pass2_ws_t *ws);

/* Classify sampled RGB cells with 2D-interpolated 4-edge calibration -> 612 raw bytes -> decode frame.
 * Optional out_white_dn receives the median WHITE(7) calibration luma (0..255) for locked-mode screen AE.
 * Returns: 1 = decoded OK, 0 = calibration contrast fail, 2 = RS/CRC fail. */
uint8_t c3opt_decode_pass2(const c3opt_pass2_ws_t *ws, uint8_t raw_buf[C3OPT_FRAME_RAW_BYTES],
                           c3opt_frame_t *out, uint8_t *out_white_dn);

/* Streaming I/O callbacks for LZMA1 decompression (0 B .bss, 0 heap) */
typedef uint32_t (*c3opt_io_read_fn)(void *user, uint8_t *dst, uint32_t max_len);
typedef uint8_t  (*c3opt_io_write_fn)(void *user, const uint8_t *src, uint32_t len,
                                      uint32_t done, uint32_t total);

/*
 * Streaming LZMA1 (dict=16KB, lc=2, lp=0, pb=2) + optional ARM Thumb-2 BL BCJ decompressor.
 * Reads 12B C3Z1 header (magic, orig_size, orig_crc32) + raw LZMA1 stream via read_fn,
 * writes verified uncompressed bytes via write_fn, checks exact orig_size and IEEE CRC-32.
 * scratch must be 4-byte aligned with scratch_sz >= C3OPT_LZMA_SCRATCH_MIN.
 * Returns: 1 on success (sets *out_orig_size if non-NULL), 0 on corrupt stream / CRC / I/O error.
 */
uint8_t c3opt_lzma_decompress(uint8_t *scratch, uint32_t scratch_sz,
                              uint8_t use_bcj,
                              c3opt_io_read_fn read_fn, c3opt_io_write_fn write_fn, void *user,
                              uint32_t *out_orig_size);

#endif /* C3M1_OPT_RX_H_ */
