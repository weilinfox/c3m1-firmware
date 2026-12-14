/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_trng_qr.c
 * @brief       Pure-integer SHA-256, RFC 4648 Base64, and minimal ISO/IEC 18004
 *              QR Code Version 4-M (33x33) encoder for C3M1 offline CMOS PSK generation.
 */

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O2")
#endif

#include <string.h>
#include "c3m1_trng_qr.h"

/* ---------------- Volatile Zeroing ---------------- */

void c3m1_secure_zero(void *ptr, size_t len)
{
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    while (len-- > 0U)
    {
        *p++ = 0U;
    }
}

/* ---------------- FIPS 180-4 SHA-256 ---------------- */

static inline uint32_t sha_ror32(uint32_t v, uint32_t n)
{
    return (v >> n) | (v << (32U - n));
}

static uint32_t sha_load_be32(const uint8_t p[4])
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |
           ((uint32_t)p[3]);
}

static void sha_store_be32(uint8_t p[4], uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static const uint32_t s_sha256_rc[64] = {
    0x428A2F98UL, 0x71374491UL, 0xB5C0FBCFUL, 0xE9B5DBA5UL, 0x3956C25BUL, 0x59F111F1UL, 0x923F82A4UL, 0xAB1C5ED5UL,
    0xD807AA98UL, 0x12835B01UL, 0x243185BEUL, 0x550C7DC3UL, 0x72BE5D74UL, 0x80DEB1FEUL, 0x9BDC06A7UL, 0xC19BF174UL,
    0xE49B69C1UL, 0xEFBE4786UL, 0x0FC19DC6UL, 0x240CA1CCUL, 0x2DE92C6FUL, 0x4A7484AAUL, 0x5CB0A9DCUL, 0x76F988DAUL,
    0x983E5152UL, 0xA831C66DUL, 0xB00327C8UL, 0xBF597FC7UL, 0xC6E00BF3UL, 0xD5A79147UL, 0x06CA6351UL, 0x14292967UL,
    0x27B70A85UL, 0x2E1B2138UL, 0x4D2C6DFCUL, 0x53380D13UL, 0x650A7354UL, 0x766A0ABBUL, 0x81C2C92EUL, 0x92722C85UL,
    0xA2BFE8A1UL, 0xA81A664BUL, 0xC24B8B70UL, 0xC76C51A3UL, 0xD192E819UL, 0xD6990624UL, 0xF40E3585UL, 0x106AA070UL,
    0x19A4C116UL, 0x1E376C08UL, 0x2748774CUL, 0x34B0BCB5UL, 0x391C0CB3UL, 0x4ED8AA4AUL, 0x5B9CCA4FUL, 0x682E6FF3UL,
    0x748F82EEUL, 0x78A5636FUL, 0x84C87814UL, 0x8CC70208UL, 0x90BEFFFAUL, 0xA4506CEBUL, 0xBEF9A3F7UL, 0xC67178F2UL
};

static void sha256_compress_block(uint32_t st[8], const uint8_t blk[64])
{
    uint32_t w[16];
    for (uint32_t i = 0U; i < 16U; i++)
    {
        w[i] = sha_load_be32(&blk[i * 4U]);
    }

    uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
    uint32_t e = st[4], f = st[5], g = st[6], h = st[7];

    for (uint32_t r = 0U; r < 64U; r++)
    {
        uint32_t wi;
        if (r < 16U)
        {
            wi = w[r];
        }
        else
        {
            uint32_t w15 = w[(r - 15U) & 15U];
            uint32_t w2  = w[(r - 2U) & 15U];
            uint32_t s0  = sha_ror32(w15, 7U) ^ sha_ror32(w15, 18U) ^ (w15 >> 3);
            uint32_t s1  = sha_ror32(w2, 17U) ^ sha_ror32(w2, 19U) ^ (w2 >> 10);
            wi = w[r & 15U] + s0 + w[(r - 7U) & 15U] + s1;
            w[r & 15U] = wi;
        }

        uint32_t ep1 = sha_ror32(e, 6U) ^ sha_ror32(e, 11U) ^ sha_ror32(e, 25U);
        uint32_t ch  = (e & f) ^ ((~e) & g);
        uint32_t t1  = h + ep1 + ch + s_sha256_rc[r] + wi;
        uint32_t ep0 = sha_ror32(a, 2U) ^ sha_ror32(a, 13U) ^ sha_ror32(a, 22U);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2  = ep0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    st[0] += a; st[1] += b; st[2] += c; st[3] += d;
    st[4] += e; st[5] += f; st[6] += g; st[7] += h;
    c3m1_secure_zero(w, sizeof(w));
}

void c3m1_sha256_init(c3m1_sha256_ctx_t *ctx)
{
    ctx->state[0] = 0x6A09E667UL;
    ctx->state[1] = 0xBB67AE85UL;
    ctx->state[2] = 0x3C6EF372UL;
    ctx->state[3] = 0xA54FF53AUL;
    ctx->state[4] = 0x510E527FUL;
    ctx->state[5] = 0x9B05688CUL;
    ctx->state[6] = 0x1F83D9ABUL;
    ctx->state[7] = 0x5BE0CD19UL;
    ctx->bitcount = 0ULL;
    ctx->buf_len  = 0U;
}

void c3m1_sha256_update(c3m1_sha256_ctx_t *ctx, const uint8_t *data, size_t len)
{
    if (len == 0U || data == NULL)
    {
        return;
    }
    ctx->bitcount += (uint64_t)len * 8ULL;

    if (ctx->buf_len > 0U)
    {
        size_t need = 64U - (size_t)ctx->buf_len;
        size_t take = (len < need) ? len : need;
        memcpy(&ctx->buf[ctx->buf_len], data, take);
        ctx->buf_len = (uint8_t)(ctx->buf_len + take);
        data += take;
        len  -= take;
        if (ctx->buf_len == 64U)
        {
            sha256_compress_block(ctx->state, ctx->buf);
            ctx->buf_len = 0U;
        }
    }

    while (len >= 64U)
    {
        sha256_compress_block(ctx->state, data);
        data += 64U;
        len  -= 64U;
    }

    if (len > 0U)
    {
        memcpy(ctx->buf, data, len);
        ctx->buf_len = (uint8_t)len;
    }
}

void c3m1_sha256_final(c3m1_sha256_ctx_t *ctx, uint8_t digest[32])
{
    uint64_t bits = ctx->bitcount;
    ctx->buf[ctx->buf_len++] = 0x80U;

    if (ctx->buf_len > 56U)
    {
        memset(&ctx->buf[ctx->buf_len], 0, (size_t)(64U - ctx->buf_len));
        sha256_compress_block(ctx->state, ctx->buf);
        ctx->buf_len = 0U;
    }
    memset(&ctx->buf[ctx->buf_len], 0, (size_t)(56U - ctx->buf_len));
    sha_store_be32(&ctx->buf[56], (uint32_t)(bits >> 32));
    sha_store_be32(&ctx->buf[60], (uint32_t)(bits & 0xFFFFFFFFUL));
    sha256_compress_block(ctx->state, ctx->buf);

    for (uint32_t i = 0U; i < 8U; i++)
    {
        sha_store_be32(&digest[i * 4U], ctx->state[i]);
    }
    c3m1_secure_zero(ctx, sizeof(*ctx));
}

/* ---------------- RFC 4648 Base64 (32 bytes -> 44 ASCII chars + NUL) ---------------- */

void c3m1_base64_encode_32(const uint8_t in[32], char out[45])
{
    static const char s_b64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint32_t o = 0U;
    for (uint32_t i = 0U; i < 30U; i += 3U)
    {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1U] << 8) | (uint32_t)in[i + 2U];
        out[o++] = s_b64[(v >> 18) & 0x3FU];
        out[o++] = s_b64[(v >> 12) & 0x3FU];
        out[o++] = s_b64[(v >> 6)  & 0x3FU];
        out[o++] = s_b64[v & 0x3FU];
    }
    /* Final 2 bytes (in[30], in[31]) -> 3 Base64 chars + '=' padding */
    uint32_t tail = ((uint32_t)in[30] << 16) | ((uint32_t)in[31] << 8);
    out[o++] = s_b64[(tail >> 18) & 0x3FU];
    out[o++] = s_b64[(tail >> 12) & 0x3FU];
    out[o++] = s_b64[(tail >> 6)  & 0x3FU];
    out[o++] = '=';
    out[o]   = '\0';
}

/* ---------------- ISO/IEC 18004 QR Code Version 4-M (33x33, 2 blocks x 32 data + 18 EC) ---------------- */

#define QR_N            C3M1_QR_V4_SIZE /* 33 */
#define QR_DATA_BYTES   64U
#define QR_EC_PER_BLK   18U
#define QR_BLK_DATA     32U
#define QR_TOTAL_CW     100U

static uint8_t qr_gf_mul(uint8_t a, uint8_t b)
{
    uint8_t p = 0U;
    for (uint8_t i = 0U; i < 8U; i++)
    {
        if (b & 1U)
        {
            p ^= a;
        }
        uint8_t hi = a & 0x80U;
        a <<= 1;
        if (hi != 0U)
        {
            a ^= 0x1DU; /* x^8 + x^4 + x^3 + x^2 + 1 (0x11D) */
        }
        b >>= 1;
    }
    return p;
}

static void qr_rs_ec18(const uint8_t data[QR_BLK_DATA], uint8_t ec[QR_EC_PER_BLK])
{
    /* Build degree-18 generator polynomial prod_{i=0..17}(x - alpha^i) */
    uint8_t gen[QR_EC_PER_BLK + 1U];
    memset(gen, 0, sizeof(gen));
    gen[0] = 1U;
    uint8_t root = 1U;
    for (uint8_t i = 0U; i < QR_EC_PER_BLK; i++)
    {
        for (uint8_t j = (uint8_t)(i + 1U); j > 0U; j--)
        {
            gen[j] = (uint8_t)(gen[j] ^ qr_gf_mul(gen[j - 1U], root));
        }
        root = qr_gf_mul(root, 2U);
    }

    memset(ec, 0, QR_EC_PER_BLK);
    for (uint8_t i = 0U; i < QR_BLK_DATA; i++)
    {
        uint8_t factor = (uint8_t)(data[i] ^ ec[0]);
        for (uint8_t j = 0U; j + 1U < QR_EC_PER_BLK; j++)
        {
            ec[j] = (uint8_t)(ec[j + 1U] ^ qr_gf_mul(gen[j + 1U], factor));
        }
        ec[QR_EC_PER_BLK - 1U] = qr_gf_mul(gen[QR_EC_PER_BLK], factor);
    }
}

/* Module flags inside out->modules[r][c] during encoding (stripped to 0/1 on return):
 *   bit 0 = dark module (0/1), bit 1 = function/reserved module (not masked or filled with data). */
#define QR_MOD_DARK     0x01U
#define QR_MOD_FUNC     0x02U

static void qr_set_func(c3m1_qr_v4_t *qr, uint8_t r, uint8_t c, uint8_t val)
{
    qr->modules[r][c] = (uint8_t)(QR_MOD_FUNC | (val & 1U));
}

static void qr_place_finder(c3m1_qr_v4_t *qr, int8_t r0, int8_t c0)
{
    for (int8_t dr = -1; dr <= 7; dr++)
    {
        for (int8_t dc = -1; dc <= 7; dc++)
        {
            int8_t r = (int8_t)(r0 + dr);
            int8_t c = (int8_t)(c0 + dc);
            if (r < 0 || r >= (int8_t)QR_N || c < 0 || c >= (int8_t)QR_N)
            {
                continue;
            }
            uint8_t dark = 0U;
            if (dr >= 0 && dr <= 6 && dc >= 0 && dc <= 6)
            {
                if (dr == 0 || dr == 6 || dc == 0 || dc == 6 ||
                    (dr >= 2 && dr <= 4 && dc >= 2 && dc <= 4))
                {
                    dark = 1U;
                }
            }
            qr_set_func(qr, (uint8_t)r, (uint8_t)c, dark);
        }
    }
}

static void qr_place_format(c3m1_qr_v4_t *qr, uint8_t mask)
{
    /* Level M indicator = 00 -> 5-bit data = (0 << 3) | (mask & 7) */
    uint32_t d = (uint32_t)(mask & 7U);
    uint32_t r = d << 10;
    for (int8_t i = 4; i >= 0; i--)
    {
        if (r & (1UL << (i + 10)))
        {
            r ^= (0x537UL << i);
        }
    }
    uint32_t bits = ((d << 10) | r) ^ 0x5412UL;

    /* Copy 1 around top-left finder (bit 14 -> bit 0) */
    static const uint8_t s_r1[15] = { 8, 8, 8, 8, 8, 8, 8, 8, 7, 5, 4, 3, 2, 1, 0 };
    static const uint8_t s_c1[15] = { 0, 1, 2, 3, 4, 5, 7, 8, 8, 8, 8, 8, 8, 8, 8 };
    /* Copy 2 along bottom-left (bit 14..8) and top-right (bit 7..0) */
    static const uint8_t s_r2[15] = { 32, 31, 30, 29, 28, 27, 26, 8, 8, 8, 8, 8, 8, 8, 8 };
    static const uint8_t s_c2[15] = { 8, 8, 8, 8, 8, 8, 8, 25, 26, 27, 28, 29, 30, 31, 32 };

    for (uint8_t i = 0U; i < 15U; i++)
    {
        uint8_t b = (uint8_t)((bits >> (14U - i)) & 1UL);
        qr_set_func(qr, s_r1[i], s_c1[i], b);
        qr_set_func(qr, s_r2[i], s_c2[i], b);
    }
}

static uint8_t qr_mask_bit(uint8_t mask, uint8_t r, uint8_t c)
{
    uint32_t rr = r, cc = c;
    switch (mask)
    {
        case 0U: return (((rr + cc) & 1UL) == 0UL) ? 1U : 0U;
        case 1U: return ((rr & 1UL) == 0UL) ? 1U : 0U;
        case 2U: return ((cc % 3UL) == 0UL) ? 1U : 0U;
        case 3U: return (((rr + cc) % 3UL) == 0UL) ? 1U : 0U;
        case 4U: return ((((rr >> 1) + (cc / 3UL)) & 1UL) == 0UL) ? 1U : 0U;
        case 5U: return ((((rr * cc) & 1UL) + ((rr * cc) % 3UL)) == 0UL) ? 1U : 0U;
        case 6U: return (((((rr * cc) & 1UL) + ((rr * cc) % 3UL)) & 1UL) == 0UL) ? 1U : 0U;
        default: return (((((rr + cc) & 1UL) + ((rr * cc) % 3UL)) & 1UL) == 0UL) ? 1U : 0U;
    }
}

static uint32_t qr_line_penalty(const uint8_t line[QR_N])
{
    uint32_t pen = 0UL;
    uint8_t  run_col = line[0];
    uint8_t  run_len = 1U;
    for (uint8_t i = 1U; i < QR_N; i++)
    {
        if (line[i] == run_col)
        {
            run_len++;
        }
        else
        {
            if (run_len >= 5U) pen += 3UL + (uint32_t)(run_len - 5U);
            run_col = line[i];
            run_len = 1U;
        }
    }
    if (run_len >= 5U) pen += 3UL + (uint32_t)(run_len - 5U);

    /* Rule 3: finder-like 11-module patterns 10111010000 or 00001011101 */
    for (uint8_t i = 0U; i + 11U <= QR_N; i++)
    {
        uint16_t pat = 0U;
        for (uint8_t k = 0U; k < 11U; k++)
        {
            pat = (uint16_t)((pat << 1) | (line[i + k] & 1U));
        }
        if (pat == 0x5D0U || pat == 0x05DU)
        {
            pen += 40UL;
        }
    }
    return pen;
}

static uint32_t qr_eval_penalty(const c3m1_qr_v4_t *qr)
{
    uint32_t pen  = 0UL;
    uint32_t dark = 0UL;
    uint8_t  line_buf[QR_N];

    for (uint8_t r = 0U; r < QR_N; r++)
    {
        for (uint8_t c = 0U; c < QR_N; c++)
        {
            uint8_t v = qr->modules[r][c] & QR_MOD_DARK;
            line_buf[c] = v;
            dark += v;
        }
        pen += qr_line_penalty(line_buf);
    }
    for (uint8_t c = 0U; c < QR_N; c++)
    {
        for (uint8_t r = 0U; r < QR_N; r++)
        {
            line_buf[r] = qr->modules[r][c] & QR_MOD_DARK;
        }
        pen += qr_line_penalty(line_buf);
    }

    /* Rule 2: 2x2 uniform blocks */
    for (uint8_t r = 0U; r + 1U < QR_N; r++)
    {
        for (uint8_t c = 0U; c + 1U < QR_N; c++)
        {
            uint8_t v = qr->modules[r][c] & QR_MOD_DARK;
            if (v == (qr->modules[r][c + 1U] & QR_MOD_DARK) &&
                v == (qr->modules[r + 1U][c] & QR_MOD_DARK) &&
                v == (qr->modules[r + 1U][c + 1U] & QR_MOD_DARK))
            {
                pen += 3UL;
            }
        }
    }

    /* Rule 4: dark module balance around 50% (1089 modules -> 50% = 544.5) */
    uint32_t pct2 = (dark * 200UL) / (QR_N * QR_N); /* 0..200 (100 = 50%) */
    uint32_t diff = (pct2 >= 100UL) ? (pct2 - 100UL) : (100UL - pct2);
    pen += (diff / 10UL) * 10UL;
    return pen;
}

static void qr_apply_mask(c3m1_qr_v4_t *qr, uint8_t mask)
{
    for (uint8_t r = 0U; r < QR_N; r++)
    {
        for (uint8_t c = 0U; c < QR_N; c++)
        {
            if ((qr->modules[r][c] & QR_MOD_FUNC) == 0U && qr_mask_bit(mask, r, c))
            {
                qr->modules[r][c] ^= QR_MOD_DARK;
            }
        }
    }
}

uint8_t c3m1_qr_encode_v4m(const uint8_t *data, uint8_t len, c3m1_qr_v4_t *out)
{
    if (data == NULL || out == NULL || len == 0U || len > C3M1_QR_V4_MAX_BYTES)
    {
        return 0U;
    }

    /* 1. Build 64-byte Byte-mode bit stream: [0100][8b len][payload][0000][0xEC,0x11 pad] */
    uint8_t dcw[QR_DATA_BYTES];
    memset(dcw, 0, sizeof(dcw));
    uint32_t bitpos = 0UL;

    /* Helper macro appends n bits MSB-first into dcw[] */
#define QR_PUT_BITS(val_, nbits_) do { \
        for (int8_t _bi = (int8_t)((nbits_) - 1); _bi >= 0; _bi--) { \
            if (((uint32_t)(val_) >> _bi) & 1UL) { \
                dcw[bitpos >> 3] |= (uint8_t)(0x80U >> (bitpos & 7UL)); \
            } \
            bitpos++; \
        } \
    } while (0)

    QR_PUT_BITS(0x4U, 4U); /* Byte mode */
    QR_PUT_BITS(len,  8U); /* Version 1..9 byte count = 8 bits */
    for (uint8_t i = 0U; i < len; i++)
    {
        QR_PUT_BITS(data[i], 8U);
    }
    /* Up to 4-bit terminator + align to byte boundary (already 0-initialized) */
    uint32_t rem_bits = QR_DATA_BYTES * 8UL - bitpos;
    bitpos += (rem_bits >= 4UL) ? 4UL : rem_bits;
    bitpos  = (bitpos + 7UL) & ~7UL;
#undef QR_PUT_BITS

    uint32_t byte_pos = bitpos >> 3;
    uint8_t  pad_idx  = 0U;
    while (byte_pos < QR_DATA_BYTES)
    {
        dcw[byte_pos++] = (pad_idx & 1U) ? 0x11U : 0xECU;
        pad_idx ^= 1U;
    }

    /* 2. Reed-Solomon EC for 2 blocks of 32 data + 18 EC bytes, then interleave into 100 CW */
    uint8_t ec0[QR_EC_PER_BLK];
    uint8_t ec1[QR_EC_PER_BLK];
    qr_rs_ec18(&dcw[0], ec0);
    qr_rs_ec18(&dcw[QR_BLK_DATA], ec1);

    uint8_t cw[QR_TOTAL_CW];
    uint8_t idx = 0U;
    for (uint8_t i = 0U; i < QR_BLK_DATA; i++)
    {
        cw[idx++] = dcw[i];
        cw[idx++] = dcw[QR_BLK_DATA + i];
    }
    for (uint8_t i = 0U; i < QR_EC_PER_BLK; i++)
    {
        cw[idx++] = ec0[i];
        cw[idx++] = ec1[i];
    }

    /* 3. Lay out Version 4 function patterns (bit 1 marks function/reserved modules) */
    memset(out->modules, 0, sizeof(out->modules));

    qr_place_finder(out, 0,  0);
    qr_place_finder(out, 0,  26);
    qr_place_finder(out, 26, 0);

    /* Timing patterns */
    for (uint8_t i = 8U; i < QR_N - 8U; i++)
    {
        uint8_t d = (uint8_t)((i & 1U) == 0U);
        qr_set_func(out, 6U, i, d);
        qr_set_func(out, i, 6U, d);
    }

    /* Single alignment pattern at (26, 26) */
    for (int8_t dr = -2; dr <= 2; dr++)
    {
        for (int8_t dc = -2; dc <= 2; dc++)
        {
            uint8_t ad = (uint8_t)((dr < 0) ? -dr : dr);
            uint8_t ac = (uint8_t)((dc < 0) ? -dc : dc);
            uint8_t m  = (ad > ac) ? ad : ac;
            qr_set_func(out, (uint8_t)(26 + dr), (uint8_t)(26 + dc), (m != 1U) ? 1U : 0U);
        }
    }

    /* Fixed dark module + reserve format info strips */
    qr_set_func(out, 25U, 8U, 1U);
    for (uint8_t i = 0U; i <= 8U; i++)
    {
        if (i != 6U)
        {
            out->modules[8U][i] |= QR_MOD_FUNC;
            out->modules[i][8U] |= QR_MOD_FUNC;
        }
    }
    for (uint8_t i = 25U; i < QR_N; i++)
    {
        out->modules[8U][i] |= QR_MOD_FUNC;
    }
    for (uint8_t i = 26U; i < QR_N; i++)
    {
        out->modules[i][8U] |= QR_MOD_FUNC;
    }

    /* 4. Place 800 codeword bits (+ 7 zero remainder bits) in standard zig-zag order */
    uint32_t bit_i = 0UL;
    uint8_t  up    = 1U;
    for (int8_t col = (int8_t)(QR_N - 1U); col > 0; col -= 2)
    {
        if (col == 6) col = 5;
        for (uint8_t step = 0U; step < QR_N; step++)
        {
            uint8_t r = up ? (uint8_t)(QR_N - 1U - step) : step;
            for (uint8_t dx = 0U; dx < 2U; dx++)
            {
                uint8_t c = (uint8_t)(col - (int8_t)dx);
                if ((out->modules[r][c] & QR_MOD_FUNC) == 0U)
                {
                    uint8_t b = 0U;
                    if (bit_i < (QR_TOTAL_CW * 8UL))
                    {
                        b = (uint8_t)((cw[bit_i >> 3] >> (7U - (bit_i & 7UL))) & 1U);
                    }
                    out->modules[r][c] = b;
                    bit_i++;
                }
            }
        }
        up ^= 1U;
    }

    /* 5. Evaluate all 8 ISO masks in place and pick lowest penalty */
    uint8_t  best_mask = 0U;
    uint32_t best_pen  = 0xFFFFFFFFUL;
    for (uint8_t m = 0U; m < 8U; m++)
    {
        qr_apply_mask(out, m);
        qr_place_format(out, m);
        uint32_t pen = qr_eval_penalty(out);
        if (pen < best_pen)
        {
            best_pen  = pen;
            best_mask = m;
        }
        qr_apply_mask(out, m); /* XOR is self-inverse -> restore unmasked grid */
    }

    qr_apply_mask(out, best_mask);
    qr_place_format(out, best_mask);

    /* Strip internal QR_MOD_FUNC flag so output is clean 0/1 */
    for (uint8_t r = 0U; r < QR_N; r++)
    {
        for (uint8_t c = 0U; c < QR_N; c++)
        {
            out->modules[r][c] &= QR_MOD_DARK;
        }
    }

    c3m1_secure_zero(dcw, sizeof(dcw));
    c3m1_secure_zero(ec0, sizeof(ec0));
    c3m1_secure_zero(ec1, sizeof(ec1));
    c3m1_secure_zero(cw, sizeof(cw));
    return 1U;
}
