/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_trng_qr.h
 * @brief       Pure-integer SHA-256 (FIPS 180-4), RFC 4648 Base64, and ISO/IEC 18004
 *              QR Code Version 4-M (33x33) encoder for offline CMOS 256-bit PSK generation.
 *              Zero heap, zero floating-point, 0 B permanent .bss.
 */

#ifndef C3M1_TRNG_QR_H_
#define C3M1_TRNG_QR_H_

#include <stddef.h>
#include <stdint.h>

#define C3M1_TRNG_KEY_BYTES     32U  /* 256 bits */
#define C3M1_TRNG_B64_LEN       44U  /* RFC 4648 Base64 of 32 bytes (43 chars + '=') */
#define C3M1_QR_V4_SIZE         33U  /* QR Version 4: 33x33 modules */
#define C3M1_QR_V4_MAX_BYTES    62U  /* QR Version 4-M Byte-mode payload capacity */

typedef struct
{
    uint32_t state[8];
    uint64_t bitcount;
    uint8_t  buf[64];
    uint8_t  buf_len;
} c3m1_sha256_ctx_t;

typedef struct
{
    uint8_t modules[C3M1_QR_V4_SIZE][C3M1_QR_V4_SIZE]; /* 0 = light, 1 = dark */
} c3m1_qr_v4_t;

void    c3m1_sha256_init(c3m1_sha256_ctx_t *ctx);
void    c3m1_sha256_update(c3m1_sha256_ctx_t *ctx, const uint8_t *data, size_t len);
void    c3m1_sha256_final(c3m1_sha256_ctx_t *ctx, uint8_t digest[32]);

/* Encode 32 raw bytes into 44-char NUL-terminated RFC 4648 Base64 string (out_sz >= 45). */
void    c3m1_base64_encode_32(const uint8_t in[32], char out[45]);

/* Encode 1..62 bytes into an ISO/IEC 18004 QR Code Version 4-M (33x33, 15% EC). Returns 1 on OK. */
uint8_t c3m1_qr_encode_v4m(const uint8_t *data, uint8_t len, c3m1_qr_v4_t *out);

/* Volatile byte wipe that cannot be dead-store-eliminated by the compiler. */
void    c3m1_secure_zero(void *ptr, size_t len);

#endif /* C3M1_TRNG_QR_H_ */
