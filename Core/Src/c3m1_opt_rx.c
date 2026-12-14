/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_opt_rx.c
 * @brief       C3OPT v1 dual-layer RS FEC + 48x36 8-color projective optical decoder.
 *              Pure integer, zero heap, zero float, 0 B permanent .bss.
 */

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC optimize("O2")
#endif

#include <string.h>
#include "c3m1_opt_rx.h"

/* ---------------- GF(256) (poly 0x11D, alpha = 2) ---------------- */

/* Precomputed in Flash (0 B RAM): exp[0..510], log[0..255] */
static const uint8_t s_gf_exp[512] = {
    0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1D,0x3A,0x74,0xE8,0xCD,0x87,0x13,0x26,
    0x4C,0x98,0x2D,0x5A,0xB4,0x75,0xEA,0xC9,0x8F,0x03,0x06,0x0C,0x18,0x30,0x60,0xC0,
    0x9D,0x27,0x4E,0x9C,0x25,0x4A,0x94,0x35,0x6A,0xD4,0xB5,0x77,0xEE,0xC1,0x9F,0x23,
    0x46,0x8C,0x05,0x0A,0x14,0x28,0x50,0xA0,0x5D,0xBA,0x69,0xD2,0xB9,0x6F,0xDE,0xA1,
    0x5F,0xBE,0x61,0xC2,0x99,0x2F,0x5E,0xBC,0x65,0xCA,0x89,0x0F,0x1E,0x3C,0x78,0xF0,
    0xFD,0xE7,0xD3,0xBB,0x6B,0xD6,0xB1,0x7F,0xFE,0xE1,0xDF,0xA3,0x5B,0xB6,0x71,0xE2,
    0xD9,0xAF,0x43,0x86,0x11,0x22,0x44,0x88,0x0D,0x1A,0x34,0x68,0xD0,0xBD,0x67,0xCE,
    0x81,0x1F,0x3E,0x7C,0xF8,0xED,0xC7,0x93,0x3B,0x76,0xEC,0xC5,0x97,0x33,0x66,0xCC,
    0x85,0x17,0x2E,0x5C,0xB8,0x6D,0xDA,0xA9,0x4F,0x9E,0x21,0x42,0x84,0x15,0x2A,0x54,
    0xA8,0x4D,0x9A,0x29,0x52,0xA4,0x55,0xAA,0x49,0x92,0x39,0x72,0xE4,0xD5,0xB7,0x73,
    0xE6,0xD1,0xBF,0x63,0xC6,0x91,0x3F,0x7E,0xFC,0xE5,0xD7,0xB3,0x7B,0xF6,0xF1,0xFF,
    0xE3,0xDB,0xAB,0x4B,0x96,0x31,0x62,0xC4,0x95,0x37,0x6E,0xDC,0xA5,0x57,0xAE,0x41,
    0x82,0x19,0x32,0x64,0xC8,0x8D,0x07,0x0E,0x1C,0x38,0x70,0xE0,0xDD,0xA7,0x53,0xA6,
    0x51,0xA2,0x59,0xB2,0x79,0xF2,0xF9,0xEF,0xC3,0x9B,0x2B,0x56,0xAC,0x45,0x8A,0x09,
    0x12,0x24,0x48,0x90,0x3D,0x7A,0xF4,0xF5,0xF7,0xF3,0xFB,0xEB,0xCB,0x8B,0x0B,0x16,
    0x2C,0x58,0xB0,0x7D,0xFA,0xE9,0xCF,0x83,0x1B,0x36,0x6C,0xD8,0xAD,0x47,0x8E,
    /* Second copy for wrap-free indexing up to 510 */
    0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1D,0x3A,0x74,0xE8,0xCD,0x87,0x13,0x26,
    0x4C,0x98,0x2D,0x5A,0xB4,0x75,0xEA,0xC9,0x8F,0x03,0x06,0x0C,0x18,0x30,0x60,0xC0,
    0x9D,0x27,0x4E,0x9C,0x25,0x4A,0x94,0x35,0x6A,0xD4,0xB5,0x77,0xEE,0xC1,0x9F,0x23,
    0x46,0x8C,0x05,0x0A,0x14,0x28,0x50,0xA0,0x5D,0xBA,0x69,0xD2,0xB9,0x6F,0xDE,0xA1,
    0x5F,0xBE,0x61,0xC2,0x99,0x2F,0x5E,0xBC,0x65,0xCA,0x89,0x0F,0x1E,0x3C,0x78,0xF0,
    0xFD,0xE7,0xD3,0xBB,0x6B,0xD6,0xB1,0x7F,0xFE,0xE1,0xDF,0xA3,0x5B,0xB6,0x71,0xE2,
    0xD9,0xAF,0x43,0x86,0x11,0x22,0x44,0x88,0x0D,0x1A,0x34,0x68,0xD0,0xBD,0x67,0xCE,
    0x81,0x1F,0x3E,0x7C,0xF8,0xED,0xC7,0x93,0x3B,0x76,0xEC,0xC5,0x97,0x33,0x66,0xCC,
    0x85,0x17,0x2E,0x5C,0xB8,0x6D,0xDA,0xA9,0x4F,0x9E,0x21,0x42,0x84,0x15,0x2A,0x54,
    0xA8,0x4D,0x9A,0x29,0x52,0xA4,0x55,0xAA,0x49,0x92,0x39,0x72,0xE4,0xD5,0xB7,0x73,
    0xE6,0xD1,0xBF,0x63,0xC6,0x91,0x3F,0x7E,0xFC,0xE5,0xD7,0xB3,0x7B,0xF6,0xF1,0xFF,
    0xE3,0xDB,0xAB,0x4B,0x96,0x31,0x62,0xC4,0x95,0x37,0x6E,0xDC,0xA5,0x57,0xAE,0x41,
    0x82,0x19,0x32,0x64,0xC8,0x8D,0x07,0x0E,0x1C,0x38,0x70,0xE0,0xDD,0xA7,0x53,0xA6,
    0x51,0xA2,0x59,0xB2,0x79,0xF2,0xF9,0xEF,0xC3,0x9B,0x2B,0x56,0xAC,0x45,0x8A,0x09,
    0x12,0x24,0x48,0x90,0x3D,0x7A,0xF4,0xF5,0xF7,0xF3,0xFB,0xEB,0xCB,0x8B,0x0B,0x16,
    0x2C,0x58,0xB0,0x7D,0xFA,0xE9,0xCF,0x83,0x1B,0x36,0x6C,0xD8,0xAD,0x47,0x8E,0x01,
    0x02
};

static const uint8_t s_gf_log[256] = {
      0,  0,  1, 25,  2, 50, 26,198,  3,223, 51,238, 27,104,199, 75,
      4,100,224, 14, 52,141,239,129, 28,193,105,248,200,  8, 76,113,
      5,138,101, 47,225, 36, 15, 33, 53,147,142,218,240, 18,130, 69,
     29,181,194,125,106, 39,249,185,201,154,  9,120, 77,228,114,166,
      6,191,139, 98,102,221, 48,253,226,152, 37,179, 16,145, 34,136,
     54,208,148,206,143,150,219,189,241,210, 19, 92,131, 56, 70, 64,
     30, 66,182,163,195, 72,126,110,107, 58, 40, 84,250,133,186, 61,
    202, 94,155,159, 10, 21,121, 43, 78,212,229,172,115,243,167, 87,
      7,112,192,247,140,128, 99, 13,103, 74,222,237, 49,197,254, 24,
    227,165,153,119, 38,184,180,124, 17, 68,146,217, 35, 32,137, 46,
     55, 63,209, 91,149,188,207,205,144,135,151,178,220,252,190, 97,
    242, 86,211,171, 20, 42, 93,158,132, 60, 57, 83, 71,109, 65,162,
     31, 45, 67,216,183,123,164,118,196, 23, 73,236,127, 12,111,246,
    108,161, 59, 82, 41,157, 85,170,251, 96,134,177,187,204, 62, 90,
    203, 89, 95,176,156,169,160, 81, 11,245, 22,235,122,117, 44,215,
     79,174,213,233,230,231,173,232,116,214,244,234,168, 80, 88,175
};

static inline uint8_t gf_mul(uint8_t a, uint8_t b)
{
    if (a == 0U || b == 0U) return 0U;
    return s_gf_exp[(uint16_t)s_gf_log[a] + (uint16_t)s_gf_log[b]];
}

static inline uint8_t gf_inv(uint8_t a)
{
    if (a == 0U) return 0U;
    return s_gf_exp[255U - (uint16_t)s_gf_log[a]];
}

static inline uint8_t gf_div(uint8_t a, uint8_t b)
{
    if (a == 0U || b == 0U) return 0U;
    return s_gf_exp[(uint16_t)s_gf_log[a] + 255U - (uint16_t)s_gf_log[b]];
}

/* IEEE 802.3 CRC-32 (self-contained so c3m1_opt_rx.c compiles standalone on host & MCU) */
static uint32_t opt_crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    for (size_t i = 0U; i < len; i++)
    {
        crc ^= (uint32_t)data[i];
        for (uint8_t b = 0U; b < 8U; b++)
        {
            crc = (crc & 1UL) ? ((crc >> 1) ^ 0xEDB88320UL) : (crc >> 1);
        }
    }
    return crc;
}

static uint32_t opt_crc32(const uint8_t *data, size_t len)
{
    return opt_crc32_update(0xFFFFFFFFUL, data, len) ^ 0xFFFFFFFFUL;
}

/* ---------------- Inner Spatial FEC: RS(204, 176) (t = 14) ---------------- */

void c3opt_rs_encode_204(const uint8_t data[C3OPT_RS_K], uint8_t parity[C3OPT_RS_PAR])
{
    /* Generator g(x) = prod_{j=0..27}(x - alpha^j) */
    uint8_t gen[C3OPT_RS_PAR + 1U];
    memset(gen, 0, sizeof(gen));
    gen[0] = 1U;
    for (uint8_t i = 0U; i < C3OPT_RS_PAR; i++)
    {
        uint8_t root = s_gf_exp[i];
        for (uint8_t j = (uint8_t)(i + 1U); j > 0U; j--)
        {
            gen[j] = (uint8_t)(gen[j] ^ gf_mul(gen[j - 1U], root));
        }
    }

    memset(parity, 0, C3OPT_RS_PAR);
    for (uint16_t i = 0U; i < C3OPT_RS_K; i++)
    {
        uint8_t fb = (uint8_t)(data[i] ^ parity[0]);
        for (uint8_t j = 0U; j + 1U < C3OPT_RS_PAR; j++)
        {
            parity[j] = (uint8_t)(parity[j + 1U] ^ gf_mul(gen[j + 1U], fb));
        }
        parity[C3OPT_RS_PAR - 1U] = gf_mul(gen[C3OPT_RS_PAR], fb);
    }
}

int8_t c3opt_rs_decode_204(uint8_t cw[C3OPT_RS_N])
{
    uint8_t syn[C3OPT_RS_PAR];
    uint8_t any_err = 0U;

    /* 1. Compute 28 syndromes S_j = C(alpha^j) */
    for (uint8_t j = 0U; j < C3OPT_RS_PAR; j++)
    {
        uint8_t aj = s_gf_exp[j];
        uint8_t s  = 0U;
        for (uint16_t i = 0U; i < C3OPT_RS_N; i++)
        {
            s = (uint8_t)(gf_mul(s, aj) ^ cw[i]);
        }
        syn[j] = s;
        any_err |= s;
    }
    if (any_err == 0U)
    {
        return 0; /* Clean fast path */
    }

    /* 2. Berlekamp-Massey for error locator Lambda(x) (degree <= 14) */
    uint8_t lam[C3OPT_RS_PAR + 1U];
    uint8_t B[C3OPT_RS_PAR + 1U];
    uint8_t tmp[C3OPT_RS_PAR + 1U];
    memset(lam, 0, sizeof(lam));
    memset(B,   0, sizeof(B));
    lam[0] = 1U;
    B[0]   = 1U;

    uint8_t L = 0U;
    uint8_t m = 1U;
    uint8_t b = 1U;

    for (uint8_t n = 0U; n < C3OPT_RS_PAR; n++)
    {
        uint8_t d = syn[n];
        for (uint8_t i = 1U; i <= L; i++)
        {
            d ^= gf_mul(lam[i], syn[n - i]);
        }
        if (d == 0U)
        {
            m++;
        }
        else
        {
            memcpy(tmp, lam, sizeof(lam));
            uint8_t scale = gf_div(d, b);
            for (uint8_t i = 0U; i + m <= C3OPT_RS_PAR; i++)
            {
                if (B[i] != 0U)
                {
                    lam[i + m] ^= gf_mul(scale, B[i]);
                }
            }
            if ((uint8_t)(2U * L) <= n)
            {
                L = (uint8_t)(n + 1U - L);
                memcpy(B, tmp, sizeof(B));
                b = d;
                m = 1U;
            }
            else
            {
                m++;
            }
        }
    }

    if (L == 0U || L > (C3OPT_RS_PAR / 2U))
    {
        return -1;
    }

    /* 3. Chien search over i = 0..203 (power p = 203 - i, X_k^-1 = alpha^(255 - p)) */
    uint8_t err_pos[C3OPT_RS_PAR / 2U];
    uint8_t found = 0U;
    for (uint16_t i = 0U; i < C3OPT_RS_N; i++)
    {
        uint16_t p     = (uint16_t)(C3OPT_RS_N - 1U - i);
        uint16_t xinv_l = (p == 0U) ? 0U : (uint16_t)(255U - p);
        uint8_t  val   = lam[0];
        uint16_t cur_l = xinv_l;
        for (uint8_t j = 1U; j <= L; j++)
        {
            if (lam[j] != 0U)
            {
                val ^= s_gf_exp[(uint16_t)s_gf_log[lam[j]] + cur_l];
            }
            cur_l += xinv_l;
            if (cur_l >= 255U) cur_l -= 255U;
        }
        if (val == 0U)
        {
            if (found >= (C3OPT_RS_PAR / 2U)) return -1;
            err_pos[found++] = (uint8_t)i;
        }
    }

    if (found != L)
    {
        return -1;
    }

    /* 4. Error evaluator Omega(x) = S(x)*Lambda(x) mod x^28 + Forney magnitude (FCR=0) */
    uint8_t omega[C3OPT_RS_PAR];
    memset(omega, 0, sizeof(omega));
    for (uint8_t i = 0U; i < C3OPT_RS_PAR; i++)
    {
        uint8_t acc = 0U;
        uint8_t lim = (i < L) ? i : L;
        for (uint8_t j = 0U; j <= lim; j++)
        {
            acc ^= gf_mul(lam[j], syn[i - j]);
        }
        omega[i] = acc;
    }

    for (uint8_t k = 0U; k < found; k++)
    {
        uint16_t idx   = err_pos[k];
        uint16_t p     = (uint16_t)(C3OPT_RS_N - 1U - idx);
        uint8_t  xk    = s_gf_exp[p];
        uint8_t  xinv  = (p == 0U) ? 1U : s_gf_exp[255U - p];
        uint8_t  xinv2 = gf_mul(xinv, xinv);

        /* Evaluate Omega(xinv) */
        uint8_t num = 0U;
        uint8_t xp  = 1U;
        for (uint8_t j = 0U; j < L; j++)
        {
            num ^= gf_mul(omega[j], xp);
            xp   = gf_mul(xp, xinv);
        }

        /* Evaluate formal derivative Lambda'(xinv) = sum_{odd j} lam[j] * xinv^(j-1) */
        uint8_t den = 0U;
        uint8_t xp2 = 1U;
        for (uint8_t j = 1U; j <= L; j += 2U)
        {
            den ^= gf_mul(lam[j], xp2);
            xp2  = gf_mul(xp2, xinv2);
        }
        if (den == 0U)
        {
            return -1;
        }
        uint8_t mag = gf_mul(xk, gf_div(num, den));
        cw[idx] ^= mag;
    }

    /* 5. Re-verify all 28 syndromes are zero */
    for (uint8_t j = 0U; j < C3OPT_RS_PAR; j++)
    {
        uint8_t aj = s_gf_exp[j];
        uint8_t s  = 0U;
        for (uint16_t i = 0U; i < C3OPT_RS_N; i++)
        {
            s = (uint8_t)(gf_mul(s, aj) ^ cw[i]);
        }
        if (s != 0U)
        {
            return -1;
        }
    }
    return (int8_t)found;
}

/* ---------------- Frame Pack / Unpack (3-way Interleaved RS + CRC-32) ---------------- */

void c3opt_pack_frame(const c3opt_frame_t *in, uint8_t out_raw[C3OPT_FRAME_RAW_BYTES])
{
    uint8_t plain[C3OPT_PLAIN_BYTES];
    plain[0]  = (uint8_t)(C3OPT_MAGIC & 0xFFU);
    plain[1]  = (uint8_t)(C3OPT_MAGIC >> 8);
    plain[2]  = in->flags;
    plain[3]  = in->session_id;
    plain[4]  = (uint8_t)(in->file_size & 0xFFUL);
    plain[5]  = (uint8_t)((in->file_size >> 8)  & 0xFFUL);
    plain[6]  = (uint8_t)((in->file_size >> 16) & 0xFFUL);
    plain[7]  = (uint8_t)((in->file_size >> 24) & 0xFFUL);
    plain[8]  = (uint8_t)(in->stripe_idx & 0xFFU);
    plain[9]  = (uint8_t)(in->stripe_idx >> 8);
    plain[10] = in->sym_idx;
    plain[11] = (uint8_t)((((in->k_cur - 1U) & 0x0FU) << 4) | (in->m_par & 0x0FU));
    memcpy(&plain[12], in->payload, C3OPT_BLOCK_BYTES);

    uint32_t crc = opt_crc32(plain, C3OPT_PLAIN_BYTES - 4U);
    plain[524] = (uint8_t)(crc & 0xFFUL);
    plain[525] = (uint8_t)((crc >> 8)  & 0xFFUL);
    plain[526] = (uint8_t)((crc >> 16) & 0xFFUL);
    plain[527] = (uint8_t)((crc >> 24) & 0xFFUL);

    uint8_t cw[C3OPT_RS_N];
    for (uint8_t b = 0U; b < C3OPT_RS_BLOCKS; b++)
    {
        for (uint16_t i = 0U; i < C3OPT_RS_K; i++)
        {
            cw[i] = plain[(uint16_t)i * C3OPT_RS_BLOCKS + b];
        }
        c3opt_rs_encode_204(cw, &cw[C3OPT_RS_K]);
        for (uint16_t i = 0U; i < C3OPT_RS_N; i++)
        {
            out_raw[(uint16_t)i * C3OPT_RS_BLOCKS + b] = cw[i];
        }
    }
}

uint8_t c3opt_unpack_frame(const uint8_t raw[C3OPT_FRAME_RAW_BYTES], c3opt_frame_t *out)
{
    uint8_t plain[C3OPT_PLAIN_BYTES];
    uint8_t cw[C3OPT_RS_N];
    uint8_t fixed_total = 0U;

    for (uint8_t b = 0U; b < C3OPT_RS_BLOCKS; b++)
    {
        for (uint16_t i = 0U; i < C3OPT_RS_N; i++)
        {
            cw[i] = raw[(uint16_t)i * C3OPT_RS_BLOCKS + b];
        }
        int8_t rc = c3opt_rs_decode_204(cw);
        if (rc < 0)
        {
            return 0U;
        }
        fixed_total = (uint8_t)(fixed_total + (uint8_t)rc);
        for (uint16_t i = 0U; i < C3OPT_RS_K; i++)
        {
            plain[(uint16_t)i * C3OPT_RS_BLOCKS + b] = cw[i];
        }
    }

    uint16_t magic = (uint16_t)((uint16_t)plain[0] | ((uint16_t)plain[1] << 8));
    if (magic != C3OPT_MAGIC)
    {
        return 0U;
    }

    uint32_t rx_crc = (uint32_t)plain[524]
                    | ((uint32_t)plain[525] << 8)
                    | ((uint32_t)plain[526] << 16)
                    | ((uint32_t)plain[527] << 24);
    if (opt_crc32(plain, C3OPT_PLAIN_BYTES - 4U) != rx_crc)
    {
        return 0U;
    }

    uint8_t k_cur = (uint8_t)((plain[11] >> 4) + 1U);
    uint8_t m_par = (uint8_t)(plain[11] & 0x0FU);
    if (k_cur == 0U || k_cur > C3OPT_STRIPE_MAX_K || m_par > C3OPT_STRIPE_MAX_M)
    {
        return 0U;
    }

    out->magic      = magic;
    out->flags      = plain[2];
    out->session_id = plain[3];
    out->file_size  = (uint32_t)plain[4]
                    | ((uint32_t)plain[5] << 8)
                    | ((uint32_t)plain[6] << 16)
                    | ((uint32_t)plain[7] << 24);
    out->stripe_idx = (uint16_t)((uint16_t)plain[8] | ((uint16_t)plain[9] << 8));
    out->sym_idx    = plain[10];
    out->k_cur      = k_cur;
    out->m_par      = m_par;
    out->rs_fixed   = fixed_total;
    if (out->file_size == 0UL || out->file_size > C3OPT_MAX_FILE_BYTES ||
        out->sym_idx >= (uint8_t)(k_cur + m_par))
    {
        return 0U;
    }
    memcpy(out->payload, &plain[12], C3OPT_BLOCK_BYTES);
    return 1U;
}

/* ---------------- Outer Temporal FEC: Systematic Cauchy RS(K+M, K) ---------------- */

static inline uint8_t cauchy_coeff(uint8_t p_idx, uint8_t d_idx)
{
    return gf_inv((uint8_t)((16U + p_idx) ^ d_idx));
}

void c3opt_cauchy_encode(const uint8_t *data_blocks, uint8_t k, uint8_t p_idx,
                         uint8_t out_par[C3OPT_BLOCK_BYTES])
{
    memset(out_par, 0, C3OPT_BLOCK_BYTES);
    for (uint8_t d = 0U; d < k; d++)
    {
        uint8_t c = cauchy_coeff(p_idx, d);
        const uint8_t *src = &data_blocks[(uint32_t)d * C3OPT_BLOCK_BYTES];
        for (uint16_t b = 0U; b < C3OPT_BLOCK_BYTES; b++)
        {
            out_par[b] ^= gf_mul(c, src[b]);
        }
    }
}

uint8_t c3opt_cauchy_solve(uint8_t *data_blocks, uint16_t have_data_mask,
                           uint8_t *par_blocks, const uint8_t *par_p_idx,
                           uint8_t par_cnt, uint8_t k)
{
    uint8_t miss[C3OPT_STRIPE_MAX_M];
    uint8_t e = 0U;

    for (uint8_t d = 0U; d < k; d++)
    {
        if ((have_data_mask & (uint16_t)(1U << d)) == 0U)
        {
            if (e >= C3OPT_STRIPE_MAX_M) return 0U;
            miss[e++] = d;
        }
    }
    if (e == 0U)
    {
        return 1U;
    }
    if (par_cnt < e)
    {
        return 0U;
    }

    /* 1. Subtract known data blocks from the first e received parity blocks */
    for (uint8_t i = 0U; i < e; i++)
    {
        uint8_t *pb = &par_blocks[(uint32_t)i * C3OPT_BLOCK_BYTES];
        uint8_t  pi = par_p_idx[i];
        for (uint8_t d = 0U; d < k; d++)
        {
            if ((have_data_mask & (uint16_t)(1U << d)) != 0U)
            {
                uint8_t c = cauchy_coeff(pi, d);
                const uint8_t *src = &data_blocks[(uint32_t)d * C3OPT_BLOCK_BYTES];
                for (uint16_t b = 0U; b < C3OPT_BLOCK_BYTES; b++)
                {
                    pb[b] ^= gf_mul(c, src[b]);
                }
            }
        }
    }

    /* 2. Build e x e Cauchy submatrix A[i][j] = C[par_p_idx[i]][miss[j]] and invert via Gauss-Jordan */
    uint8_t mat[C3OPT_STRIPE_MAX_M][C3OPT_STRIPE_MAX_M];
    uint8_t inv[C3OPT_STRIPE_MAX_M][C3OPT_STRIPE_MAX_M];
    for (uint8_t i = 0U; i < e; i++)
    {
        for (uint8_t j = 0U; j < e; j++)
        {
            mat[i][j] = cauchy_coeff(par_p_idx[i], miss[j]);
            inv[i][j] = (i == j) ? 1U : 0U;
        }
    }

    for (uint8_t col = 0U; col < e; col++)
    {
        uint8_t piv = col;
        while (piv < e && mat[piv][col] == 0U) piv++;
        if (piv >= e) return 0U;
        if (piv != col)
        {
            for (uint8_t j = 0U; j < e; j++)
            {
                uint8_t t = mat[col][j]; mat[col][j] = mat[piv][j]; mat[piv][j] = t;
                t = inv[col][j]; inv[col][j] = inv[piv][j]; inv[piv][j] = t;
            }
        }
        uint8_t inv_p = gf_inv(mat[col][col]);
        for (uint8_t j = 0U; j < e; j++)
        {
            mat[col][j] = gf_mul(mat[col][j], inv_p);
            inv[col][j] = gf_mul(inv[col][j], inv_p);
        }
        for (uint8_t row = 0U; row < e; row++)
        {
            if (row != col && mat[row][col] != 0U)
            {
                uint8_t f = mat[row][col];
                for (uint8_t j = 0U; j < e; j++)
                {
                    mat[row][j] ^= gf_mul(f, mat[col][j]);
                    inv[row][j] ^= gf_mul(f, inv[col][j]);
                }
            }
        }
    }

    /* 3. Recover missing data blocks: data[miss[j]] = sum_i inv[j][i] * par'[i] */
    for (uint8_t j = 0U; j < e; j++)
    {
        uint8_t *dst = &data_blocks[(uint32_t)miss[j] * C3OPT_BLOCK_BYTES];
        memset(dst, 0, C3OPT_BLOCK_BYTES);
        for (uint8_t i = 0U; i < e; i++)
        {
            uint8_t c = inv[j][i];
            const uint8_t *pb = &par_blocks[(uint32_t)i * C3OPT_BLOCK_BYTES];
            for (uint16_t b = 0U; b < C3OPT_BLOCK_BYTES; b++)
            {
                dst[b] ^= gf_mul(c, pb[b]);
            }
        }
    }
    return 1U;
}

/* ---------------- 48x36 8-Color Grid Topology & Vision Decoder ---------------- */

uint8_t c3opt_cell_role(uint8_t r, uint8_t c, uint8_t *out_cal_edge, uint8_t *out_cal_idx)
{
    /* 4 corner 4x4 finder+separator blocks */
    if ((r < 4U || r >= (C3OPT_GRID_ROWS - 4U)) &&
        (c < 4U || c >= (C3OPT_GRID_COLS - 4U)))
    {
        return 0U;
    }
    /* 4 edge 8-color calibration bars */
    if (r == 0U && c >= 20U && c <= 27U)
    {
        if (out_cal_edge) *out_cal_edge = 0U;
        if (out_cal_idx)  *out_cal_idx  = (uint8_t)(c - 20U);
        return 1U;
    }
    if (r == (C3OPT_GRID_ROWS - 1U) && c >= 20U && c <= 27U)
    {
        if (out_cal_edge) *out_cal_edge = 1U;
        if (out_cal_idx)  *out_cal_idx  = (uint8_t)(c - 20U);
        return 1U;
    }
    if (c == 0U && r >= 14U && r <= 21U)
    {
        if (out_cal_edge) *out_cal_edge = 2U;
        if (out_cal_idx)  *out_cal_idx  = (uint8_t)(r - 14U);
        return 1U;
    }
    if (c == (C3OPT_GRID_COLS - 1U) && r >= 14U && r <= 21U)
    {
        if (out_cal_edge) *out_cal_edge = 3U;
        if (out_cal_idx)  *out_cal_idx  = (uint8_t)(r - 14U);
        return 1U;
    }
    return 2U; /* Payload data cell */
}

static uint8_t find_one_corner(const uint8_t *thumb, uint8_t q, uint8_t x0, uint8_t x1,
                               uint8_t y0, uint8_t y1, int16_t *out_x_q4, int16_t *out_y_q4)
{
    uint8_t qmin = 255U;
    uint8_t qmax = 0U;
    /* 2x2 subsampled quadrant range probe (4x faster, identical range on 4-cell finders) */
    for (uint8_t y = y0; y <= y1; y = (uint8_t)(y + 2U))
    {
        const uint8_t *row = &thumb[(uint32_t)y * C3OPT_THUMB_W];
        for (uint8_t x = x0; x <= x1; x = (uint8_t)(x + 2U))
        {
            uint8_t v = row[x];
            if (v < qmin) qmin = v;
            if (v > qmax) qmax = v;
        }
    }
    uint8_t span = (uint8_t)(qmax - qmin);
    if (span < 48U)
    {
        return 0U;
    }
    /* Use quadrant midpoint as rough binary split, then verify LOCAL contrast
     * so corner vignetting (corners 35% darker than center) never breaks finder lock! */
    uint8_t thr_mid = (uint8_t)((uint16_t)qmin + ((uint16_t)span * 42U) / 100U);

    int32_t best_score = -100000;
    uint8_t best_x = 0U, best_y = 0U;
    uint8_t best_wl = 0U, best_wr = 0U, best_wu = 0U, best_wd = 0U;
    uint8_t found_any = 0U;

    for (uint8_t y = (uint8_t)(y0 + 2U); y + 2U <= y1; y++)
    {
        const uint8_t *const row = &thumb[(uint32_t)y * C3OPT_THUMB_W];
        for (uint8_t x = (uint8_t)(x0 + 2U); x + 2U <= x1; x++)
        {
            uint8_t vc = row[x];
            if (vc < thr_mid) continue;

            /* Local threshold adapted to this candidate's vignetted brightness and gamma-lifted screen black */
            uint8_t lthr = (uint8_t)(((uint16_t)vc * 5U + (uint16_t)qmin * 3U) >> 3);

            /* Horizontal early-out on same row[] (rejects >99% of white border/cells before touching other rows!) */
            uint8_t wl = 0U, wr = 0U;
            while (wl < 6U && x > (uint8_t)(x0 + wl) && row[x - wl - 1U] >= lthr) wl++;
            if (wl > 4U) continue;
            while (wr < 6U && (uint8_t)(x + wr + 1U) <= x1 && row[x + wr + 1U] >= lthr) wr++;
            uint8_t ww = (uint8_t)(wl + wr + 1U);
            if (ww > 6U) continue;
            int8_t dlr = (int8_t)wl - (int8_t)wr; if (dlr < 0) dlr = (int8_t)-dlr;
            if (dlr > 2) continue;

            int16_t lx = (int16_t)x - (int16_t)wl - 1;
            int16_t rx = (int16_t)x + (int16_t)wr + 1;
            if (lx <= (int16_t)x0 || rx >= (int16_t)x1) continue;

            uint8_t bl = 0U, br = 0U;
            while (bl < 8U && (lx - (int16_t)bl) >= (int16_t)x0 && row[(uint16_t)(lx - (int16_t)bl)] < lthr) bl++;
            if (bl == 0U || bl >= 8U || (lx - (int16_t)bl) < (int16_t)x0) continue;
            if (row[(uint16_t)(lx - (int16_t)bl)] < lthr) continue;

            while (br < 8U && (rx + (int16_t)br) <= (int16_t)x1 && row[(uint16_t)(rx + (int16_t)br)] < lthr) br++;
            if (br == 0U || br >= 8U || (rx + (int16_t)br) > (int16_t)x1) continue;
            if (row[(uint16_t)(rx + (int16_t)br)] < lthr) continue;

            /* Only horizontal finder cross-sections (~0.2% of pixels) reach vertical & diagonal checks */
            uint8_t wu = 0U, wd = 0U;
            while (wu < 6U && y > (uint8_t)(y0 + wu) &&
                   thumb[(uint32_t)(y - wu - 1U) * C3OPT_THUMB_W + x] >= lthr) wu++;
            if (wu > 4U) continue;
            while (wd < 6U && (uint8_t)(y + wd + 1U) <= y1 &&
                   thumb[(uint32_t)(y + wd + 1U) * C3OPT_THUMB_W + x] >= lthr) wd++;
            uint8_t wh = (uint8_t)(wu + wd + 1U);
            if (wh > 6U) continue;
            int8_t dud = (int8_t)wu - (int8_t)wd; if (dud < 0) dud = (int8_t)-dud;
            if (dud > 2) continue;

            int16_t uy = (int16_t)y - (int16_t)wu - 1;
            int16_t dy = (int16_t)y + (int16_t)wd + 1;
            if (uy <= (int16_t)y0 || dy >= (int16_t)y1) continue;

            uint8_t bu = 0U, bd = 0U;
            while (bu < 8U && (uy - (int16_t)bu) >= (int16_t)y0 &&
                   thumb[(uint32_t)(uint16_t)(uy - (int16_t)bu) * C3OPT_THUMB_W + x] < lthr) bu++;
            if (bu == 0U || bu >= 8U || (uy - (int16_t)bu) < (int16_t)y0) continue;
            if (thumb[(uint32_t)(uint16_t)(uy - (int16_t)bu) * C3OPT_THUMB_W + x] < lthr) continue;

            while (bd < 8U && (dy + (int16_t)bd) <= (int16_t)y1 &&
                   thumb[(uint32_t)(uint16_t)(dy + (int16_t)bd) * C3OPT_THUMB_W + x] < lthr) bd++;
            if (bd == 0U || bd >= 8U || (dy + (int16_t)bd) > (int16_t)y1) continue;
            if (thumb[(uint32_t)(uint16_t)(dy + (int16_t)bd) * C3OPT_THUMB_W + x] < lthr) continue;

            /* Verify 4 cardinal moat midpoints AND 4 diagonal moat corners are all deeply dark */
            int16_t dlx = lx - (int16_t)(bl >> 1);
            int16_t drx = rx + (int16_t)(br >> 1);
            int16_t duy = uy - (int16_t)(bu >> 1);
            int16_t ddy = dy + (int16_t)(bd >> 1);
            uint8_t moat[8];
            moat[0] = row[(uint16_t)dlx];
            moat[1] = row[(uint16_t)drx];
            moat[2] = thumb[(uint32_t)(uint16_t)duy * C3OPT_THUMB_W + x];
            moat[3] = thumb[(uint32_t)(uint16_t)ddy * C3OPT_THUMB_W + x];
            moat[4] = thumb[(uint32_t)(uint16_t)duy * C3OPT_THUMB_W + (uint16_t)dlx];
            moat[5] = thumb[(uint32_t)(uint16_t)duy * C3OPT_THUMB_W + (uint16_t)drx];
            moat[6] = thumb[(uint32_t)(uint16_t)ddy * C3OPT_THUMB_W + (uint16_t)dlx];
            moat[7] = thumb[(uint32_t)(uint16_t)ddy * C3OPT_THUMB_W + (uint16_t)drx];

            uint8_t  diag_dark = 0U;
            uint16_t moat_sum  = (uint16_t)(moat[0] + moat[1] + moat[2] + moat[3]);
            for (uint8_t k = 4U; k < 8U; k++)
            {
                if (moat[k] < lthr) diag_dark++;
                moat_sum += moat[k];
            }
            uint16_t dark_avg = moat_sum >> 3;
            /* Require at least 3 of 4 diagonal ring samples dark (tolerates 4x4 subpixel rotation blur)
             * and strong local contrast between bright center and dark moat */
            if (diag_dark < 3U) continue;
            if ((int16_t)vc - (int16_t)dark_avg < 45) continue;
            if ((int16_t)dark_avg > (int16_t)qmin + (int16_t)(span * 38U / 100U)) continue;

            int16_t asym = (int16_t)(dlr + dud);
            int16_t e1 = (int16_t)bl - (int16_t)br; if (e1 < 0) e1 = (int16_t)-e1;
            int16_t e2 = (int16_t)bu - (int16_t)bd; if (e2 < 0) e2 = (int16_t)-e2;
            int16_t e3 = (int16_t)ww - (int16_t)wh; if (e3 < 0) e3 = (int16_t)-e3;
            asym += e1 + e2 + e3;

            /* Prefer candidates closer to the exterior corner of each quadrant */
            int32_t outer_bonus = 0;
            if (q == 0U) outer_bonus = (int32_t)(x1 - x) + (int32_t)(y1 - y);
            else if (q == 1U) outer_bonus = (int32_t)(x - x0) + (int32_t)(y1 - y);
            else if (q == 2U) outer_bonus = (int32_t)(x1 - x) + (int32_t)(y - y0);
            else outer_bonus = (int32_t)(x - x0) + (int32_t)(y - y0);

            int32_t score = ((int32_t)vc - (int32_t)dark_avg) * 4 - (int32_t)asym * 14 + outer_bonus * 3;
            if (!found_any || score > best_score)
            {
                found_any  = 1U;
                best_score = score;
                best_x = x; best_y = y;
                best_wl = wl; best_wr = wr; best_wu = wu; best_wd = wd;
            }
        }
    }

    if (!found_any)
    {
        return 0U;
    }

    /* Intensity-weighted sub-pixel centroid STRICTLY inside the bright center island
     * (never crossing the black moat into the white separator/border!) -> 640x480 Q4 */
    uint8_t best_vc   = thumb[(uint32_t)best_y * C3OPT_THUMB_W + best_x];
    uint8_t best_lthr = (uint8_t)(((uint16_t)best_vc + (uint16_t)qmin) >> 1);
    int32_t sum_w = 0, sum_x = 0, sum_y = 0;
    for (int16_t yy = (int16_t)best_y - (int16_t)best_wu; yy <= (int16_t)best_y + (int16_t)best_wd; yy++)
    {
        for (int16_t xx = (int16_t)best_x - (int16_t)best_wl; xx <= (int16_t)best_x + (int16_t)best_wr; xx++)
        {
            uint8_t v = thumb[(uint32_t)(uint16_t)yy * C3OPT_THUMB_W + (uint16_t)xx];
            if (v >= best_lthr)
            {
                int32_t w = (int32_t)(v - best_lthr) + 1;
                sum_w += w;
                sum_x += w * (int32_t)xx;
                sum_y += w * (int32_t)yy;
            }
        }
    }
    if (sum_w <= 0)
    {
        return 0U;
    }

    /* Pass 1 single-G thumb pixel (tx,ty) samples exact sensor pixel (4*tx + 2, 4*ty) -> Q4 (*16) */
    *out_x_q4 = (int16_t)((sum_x * 64 + (sum_w >> 1)) / sum_w + 32);
    *out_y_q4 = (int16_t)((sum_y * 64 + (sum_w >> 1)) / sum_w);
    return 1U;
}

static uint8_t opt_validate_quad(c3opt_corners_t *out)
{
    if (out->found_mask != 0x0FU)
    {
        return 0U;
    }

    /* Validate convex clockwise quad: TL(0)->TR(1)->BR(3)->BL(2) with sane minimum size */
    int32_t w_top = (int32_t)out->x_q4[1] - (int32_t)out->x_q4[0];
    int32_t w_bot = (int32_t)out->x_q4[3] - (int32_t)out->x_q4[2];
    int32_t h_lft = (int32_t)out->y_q4[2] - (int32_t)out->y_q4[0];
    int32_t h_rgt = (int32_t)out->y_q4[3] - (int32_t)out->y_q4[1];
    if (w_top < 140 * 16 || w_bot < 140 * 16 || h_lft < 100 * 16 || h_rgt < 100 * 16)
    {
        return 0U;
    }

    /* 4 edge cross products must all be positive (convex in screen coords where +Y is down) */
    static const uint8_t ord[4] = { 0U, 1U, 3U, 2U };
    for (uint8_t i = 0U; i < 4U; i++)
    {
        uint8_t a = ord[i], b = ord[(i + 1U) & 3U], c = ord[(i + 2U) & 3U];
        int32_t ux = (int32_t)out->x_q4[b] - (int32_t)out->x_q4[a];
        int32_t uy = (int32_t)out->y_q4[b] - (int32_t)out->y_q4[a];
        int32_t vx = (int32_t)out->x_q4[c] - (int32_t)out->x_q4[b];
        int32_t vy = (int32_t)out->y_q4[c] - (int32_t)out->y_q4[b];
        if (ux * vy - uy * vx <= 0)
        {
            return 0U;
        }
    }

    out->valid = 1U;
    return 1U;
}

uint8_t c3opt_find_corners(const uint8_t *thumb, c3opt_corners_t *out)
{
    static const uint8_t s_qbox[4][4] = {
        {  2U,  77U,  2U,  57U }, /* TL */
        { 82U, 157U,  2U,  57U }, /* TR */
        {  2U,  77U, 62U, 117U }, /* BL */
        { 82U, 157U, 62U, 117U }, /* BR */
    };

    memset(out, 0, sizeof(*out));
    for (uint8_t q = 0U; q < 4U; q++)
    {
        if (find_one_corner(thumb, q, s_qbox[q][0], s_qbox[q][1], s_qbox[q][2], s_qbox[q][3],
                            &out->x_q4[q], &out->y_q4[q]))
        {
            out->found_mask |= (uint8_t)(1U << q);
        }
    }
    return opt_validate_quad(out);
}

uint8_t c3opt_track_corners(const uint8_t *thumb, const c3opt_corners_t *prev,
                            uint8_t allow_fallback, c3opt_corners_t *out)
{
    if (prev != NULL && prev->valid)
    {
        memset(out, 0, sizeof(*out));
        for (uint8_t q = 0U; q < 4U; q++)
        {
            int16_t tx = (int16_t)(prev->x_q4[q] >> 6);
            int16_t ty = (int16_t)(prev->y_q4[q] >> 6);
            int16_t x0 = tx - 16, x1 = tx + 16;
            int16_t y0 = ty - 14, y1 = ty + 14;
            if (x0 < 2)   x0 = 2;
            if (x1 > 157) x1 = 157;
            if (y0 < 2)   y0 = 2;
            if (y1 > 117) y1 = 117;
            if (x0 + 8 <= x1 && y0 + 8 <= y1 &&
                find_one_corner(thumb, q, (uint8_t)x0, (uint8_t)x1, (uint8_t)y0, (uint8_t)y1,
                                &out->x_q4[q], &out->y_q4[q]))
            {
                out->found_mask |= (uint8_t)(1U << q);
            }
        }
        if (opt_validate_quad(out))
        {
            return 1U;
        }
        if (!allow_fallback)
        {
            return 0U;
        }
    }
    return c3opt_find_corners(thumb, out);
}

/* Radial barrel/pincushion distortion helpers matching C3M1 lens_distort (k1 = i8 * 0.002 at r0 = 400 px)
 * and calibrated optical center (320 + cx_off, 240 + cy_off).
 * Forward (rectilinear Q4 -> sensor Q4):  p_s = c + (p_u - c) * (1 + k1 * (r_u / 400)^2)
 * Inverse (sensor Q4 -> rectilinear Q4):  3-step fixed-point iteration solving Forward(p_u) = p_s */
static void opt_distort_fwd_q4(int32_t ux_q4, int32_t uy_q4, int32_t cx_q4, int32_t cy_q4,
                               int32_t k1_q16, int32_t *out_sx, int32_t *out_sy)
{
    int32_t dx = ux_q4 - cx_q4;
    int32_t dy = uy_q4 - cy_q4;
    if (k1_q16 != 0)
    {
        if (dx < -16383L) dx = -16383L;
        else if (dx > 16383L) dx = 16383L;
        if (dy < -16383L) dy = -16383L;
        else if (dy > 16383L) dy = 16383L;
        /* Pure 32-bit hardware UDIV/MUL: r2_q12 = (dx^2 + dy^2) / 10000 (at r=400px: 4096) */
        uint32_t adx       = (dx < 0) ? (uint32_t)(-dx) : (uint32_t)dx;
        uint32_t ady       = (dy < 0) ? (uint32_t)(-dy) : (uint32_t)dy;
        int32_t  r2_q12    = (int32_t)((adx * adx + ady * ady) / 10000UL);
        int32_t  scale_q16 = 65536L + ((k1_q16 * r2_q12) >> 12);
        if (scale_q16 < 32768L) scale_q16 = 32768L;
        if (scale_q16 > 98304L) scale_q16 = 98304L;
        dx = (dx * scale_q16 + 32768L) >> 16;
        dy = (dy * scale_q16 + 32768L) >> 16;
    }
    *out_sx = ((dx + cx_q4) + 8L) >> 4;
    *out_sy = ((dy + cy_q4) + 8L) >> 4;
}

static void opt_undistort_q4(int64_t sx_q4, int64_t sy_q4, int64_t cx_q4, int64_t cy_q4,
                             int32_t k1_q16, int64_t *out_ux_q4, int64_t *out_uy_q4)
{
    int64_t dxs = sx_q4 - cx_q4;
    int64_t dys = sy_q4 - cy_q4;
    int64_t dxu = dxs;
    int64_t dyu = dys;
    if (k1_q16 != 0)
    {
        for (uint8_t it = 0U; it < 3U; it++)
        {
            int64_t r2_q16    = (dxu * dxu + dyu * dyu) / 625LL;
            int64_t scale_q16 = 65536LL + ((k1_q16 * r2_q16) >> 16);
            if (scale_q16 < 32768LL) scale_q16 = 32768LL;
            dxu = (dxs * 65536LL) / scale_q16;
            dyu = (dys * 65536LL) / scale_q16;
        }
    }
    *out_ux_q4 = dxu + cx_q4;
    *out_uy_q4 = dyu + cy_q4;
}

uint8_t c3opt_build_pass2_buckets(const c3opt_corners_t *corners, int8_t lens_distort_i8,
                                  int8_t cx_off_i8, int8_t cy_off_i8, c3opt_pass2_ws_t *ws)
{
    if (!corners->valid)
    {
        return 0U;
    }

    if (cx_off_i8 < -120) cx_off_i8 = -120;
    if (cx_off_i8 >  120) cx_off_i8 =  120;
    if (cy_off_i8 < -120) cy_off_i8 = -120;
    if (cy_off_i8 >  120) cy_off_i8 =  120;
    int32_t cx_q4 = (320L + (int32_t)cx_off_i8) * 16L;
    int32_t cy_q4 = (240L + (int32_t)cy_off_i8) * 16L;

    /* k1_q16 = lens_distort_i8 * 0.002 * 65536 = lens_distort_i8 * 131.072 */
    int32_t k1_q16 = ((int32_t)lens_distort_i8 * 131072 + ((lens_distort_i8 >= 0) ? 500 : -500)) / 1000;

    /* Undistort the 4 detected sensor corners into rectilinear space before projective homography */
    int64_t x0, y0, x1, y1, x2, y2, x3, y3;
    opt_undistort_q4(corners->x_q4[0], corners->y_q4[0], cx_q4, cy_q4, k1_q16, &x0, &y0); /* TL */
    opt_undistort_q4(corners->x_q4[1], corners->y_q4[1], cx_q4, cy_q4, k1_q16, &x1, &y1); /* TR */
    opt_undistort_q4(corners->x_q4[3], corners->y_q4[3], cx_q4, cy_q4, k1_q16, &x2, &y2); /* BR */
    opt_undistort_q4(corners->x_q4[2], corners->y_q4[2], cx_q4, cy_q4, k1_q16, &x3, &y3); /* BL */

    int64_t dx1 = x1 - x2, dy1 = y1 - y2;
    int64_t dx2 = x3 - x2, dy2 = y3 - y2;
    int64_t sx  = x0 - x1 + x2 - x3;
    int64_t sy  = y0 - y1 + y2 - y3;
    int64_t det = dx1 * dy2 - dx2 * dy1;
    if (det == 0)
    {
        return 0U;
    }

    /* g, h in Q20; a..f in Q24 (Q4 coord * Q20); use multiply instead of signed left-shift */
    int64_t g_q20 = ((sx * dy2 - sy * dx2) * 1048576LL) / det;
    int64_t h_q20 = ((dx1 * sy - dy1 * sx) * 1048576LL) / det;
    int64_t a_q24 = (x1 - x0) * 1048576LL + g_q20 * x1;
    int64_t b_q24 = (x3 - x0) * 1048576LL + h_q20 * x3;
    int64_t c_q24 = x0 * 1048576LL;
    int64_t d_q24 = (y1 - y0) * 1048576LL + g_q20 * y1;
    int64_t e_q24 = (y3 - y0) * 1048576LL + h_q20 * y3;
    int64_t f_q24 = y0 * 1048576LL;

    /* Precompute per-column incremental steps (zero 64-bit mul/div inside the 1728-cell loop!) */
    int64_t d_den = (g_q20 * 65536LL) / 45LL;
    int64_t d_nx  = (a_q24 * 65536LL) / 45LL;
    int64_t d_ny  = (d_q24 * 65536LL) / 45LL;

    for (uint16_t i = 0U; i < 240U; i++)
    {
        ws->head[i] = 0xFFFFU;
    }

    for (uint8_t r = 0U; r < C3OPT_GRID_ROWS; r++)
    {
        /* v = (r - 1) / 33 in Q16 (corners at r=1 and r=34); u starts at -1/45 for c=0 */
        int64_t v_q16   = ((int64_t)((int16_t)r - 1) * 65536LL) / 33;
        int64_t den_cur = h_q20 * v_q16 + (1LL << 36) - d_den;
        int64_t nx_cur  = b_q24 * v_q16 + c_q24 * 65536LL - d_nx;
        int64_t ny_cur  = e_q24 * v_q16 + f_q24 * 65536LL - d_ny;
        for (uint8_t c = 0U; c < C3OPT_GRID_COLS; c++)
        {
            if (c3opt_cell_role(r, c, NULL, NULL) != 0U)
            {
                /* Shift right by 21 (Q20->Q15, Q24->Q19) -> exact 32-bit hardware SDIV (~1.5 ms total!) */
                int32_t den_q15 = (int32_t)(den_cur >> 21);
                if (den_q15 <= 0L)
                {
                    return 0U;
                }
                int32_t nx_q19 = (int32_t)(nx_cur >> 21);
                int32_t ny_q19 = (int32_t)(ny_cur >> 21);

                int32_t px, py;
                opt_distort_fwd_q4(nx_q19 / den_q15, ny_q19 / den_q15, cx_q4, cy_q4, k1_q16, &px, &py);
                if (px < 2)   px = 2;
                if (px > 637) px = 637;
                /* Exact even Bayer pair (py_e, py_e+1) has center py_e+0.5 (<= 0.5 px error for any py!) */
                if (py < 0)   py = 0;
                if (py > 478) py = 478;
                py &= ~1;

                uint16_t idx = (uint16_t)((uint16_t)r * C3OPT_GRID_COLS + c);
                uint16_t bkt = (uint16_t)(py >> 1);
                ws->cell_sx[idx] = (uint16_t)px;
                ws->next[idx]    = ws->head[bkt];
                ws->head[bkt]    = idx;
            }
            den_cur += d_den;
            nx_cur  += d_nx;
            ny_cur  += d_ny;
        }
    }
    return 1U;
}

void c3opt_sample_bayer_pair(uint16_t y_even, const uint8_t *row_even_644,
                             const uint8_t *row_odd_644, c3opt_pass2_ws_t *ws)
{
    uint16_t idx = ws->head[y_even >> 1];
    while (idx != 0xFFFFU)
    {
        /* Tight 2x2 center Bayer quad (GRBG: even row +2=G0,+3=R; odd row +2=B,+3=G1)
         * avoids bleeding into adjacent cells even at 40-50 cm distance (~7-8 px/cell) */
        uint16_t x0 = (uint16_t)(ws->cell_sx[idx] & ~1U);
        ws->cell_rgb[idx][0] = row_even_644[x0 + 3U];
        ws->cell_rgb[idx][1] = (uint8_t)(((uint16_t)row_even_644[x0 + 2U] + (uint16_t)row_odd_644[x0 + 3U] + 1U) >> 1);
        ws->cell_rgb[idx][2] = row_odd_644[x0 + 2U];

        idx = ws->next[idx];
    }
}

uint8_t c3opt_decode_pass2(const c3opt_pass2_ws_t *ws, uint8_t raw_buf[C3OPT_FRAME_RAW_BYTES],
                           c3opt_frame_t *out, uint8_t *out_white_dn)
{
    /* 1. Gather 4-edge 8-color calibration swatches (top, bottom, left, right) */
    int16_t cal[4][8][3];
    for (uint8_t k = 0U; k < 8U; k++)
    {
        uint16_t idx_t = (uint16_t)(0U * C3OPT_GRID_COLS + (20U + k));
        uint16_t idx_b = (uint16_t)((C3OPT_GRID_ROWS - 1U) * C3OPT_GRID_COLS + (20U + k));
        uint16_t idx_l = (uint16_t)((uint16_t)(14U + k) * C3OPT_GRID_COLS + 0U);
        uint16_t idx_r = (uint16_t)((uint16_t)(14U + k) * C3OPT_GRID_COLS + (C3OPT_GRID_COLS - 1U));
        for (uint8_t ch = 0U; ch < 3U; ch++)
        {
            cal[0][k][ch] = ws->cell_rgb[idx_t][ch];
            cal[1][k][ch] = ws->cell_rgb[idx_b][ch];
            cal[2][k][ch] = ws->cell_rgb[idx_l][ch];
            cal[3][k][ch] = ws->cell_rgb[idx_r][ch];
        }
    }

    int16_t mean[8][3];
    int16_t dy[8][3];
    int16_t dx_q8[8][3];
    for (uint8_t k = 0U; k < 8U; k++)
    {
        for (uint8_t ch = 0U; ch < 3U; ch++)
        {
            /* Outlier-proof middle-2 median across the 4 edges so 1 glare-hit edge never poisons calibration */
            int16_t v0 = cal[0][k][ch], v1 = cal[1][k][ch], v2 = cal[2][k][ch], v3 = cal[3][k][ch];
            int16_t t;
            if (v0 > v1) { t = v0; v0 = v1; v1 = t; }
            if (v2 > v3) { t = v2; v2 = v3; v3 = t; }
            if (v0 > v2) { t = v0; v0 = v2; v2 = t; }
            if (v1 > v3) { t = v1; v1 = v3; v3 = t; }
            int16_t med = (int16_t)((v1 + v2) >> 1);
            mean[k][ch] = med;

            /* Only apply directional slope when both opposing edges are sane (within 50 DN of median) */
            int16_t d_y = 0;
            int16_t d_x = 0;
            int16_t dt0 = cal[0][k][ch] - med; if (dt0 < 0) dt0 = (int16_t)-dt0;
            int16_t dt1 = cal[1][k][ch] - med; if (dt1 < 0) dt1 = (int16_t)-dt1;
            int16_t dl0 = cal[2][k][ch] - med; if (dl0 < 0) dl0 = (int16_t)-dl0;
            int16_t dl1 = cal[3][k][ch] - med; if (dl1 < 0) dl1 = (int16_t)-dl1;
            if (dt0 <= 50 && dt1 <= 50) d_y = (int16_t)(cal[1][k][ch] - cal[0][k][ch]);
            if (dl0 <= 50 && dl1 <= 50) d_x = (int16_t)(cal[3][k][ch] - cal[2][k][ch]);
            dy[k][ch]    = d_y;
            dx_q8[k][ch] = (int16_t)(((int32_t)d_x * 256L) / 94L);
        }
    }

    if (out_white_dn != NULL)
    {
        int32_t wl = ((int32_t)mean[7][0] + 2L * (int32_t)mean[7][1] + (int32_t)mean[7][2] + 2L) >> 2;
        if (wl < 0L)   wl = 0L;
        if (wl > 255L) wl = 255L;
        *out_white_dn = (uint8_t)wl;
    }

    /* Basic contrast check between WHITE(7) and BLACK(0) calibration swatches */
    int16_t wb_diff = (int16_t)((mean[7][0] - mean[0][0]) + (mean[7][1] - mean[0][1]) + (mean[7][2] - mean[0][2]));
    if (wb_diff < 90)
    {
        return 0U; /* Calibration contrast too low */
    }

    /* 2. Classify all 1,632 data cells using 2D spatially-calibrated 8-prototype nearest neighbor (0 inner divisions!) */
    uint8_t  sym8[8];
    uint8_t  sym_cnt = 0U;
    uint16_t byte_o  = 0U;
    int16_t  row_base[8][3];

    for (uint8_t r = 0U; r < C3OPT_GRID_ROWS; r++)
    {
        int32_t wy = (int32_t)(2 * (int16_t)r - 35); /* -35 .. +35 over 70 */
        for (uint8_t k = 0U; k < 8U; k++)
        {
            row_base[k][0] = (int16_t)(mean[k][0] + (wy * (int32_t)dy[k][0]) / 70L);
            row_base[k][1] = (int16_t)(mean[k][1] + (wy * (int32_t)dy[k][1]) / 70L);
            row_base[k][2] = (int16_t)(mean[k][2] + (wy * (int32_t)dy[k][2]) / 70L);
        }
        for (uint8_t c = 0U; c < C3OPT_GRID_COLS; c++)
        {
            if (c3opt_cell_role(r, c, NULL, NULL) != 2U)
            {
                continue;
            }
            int32_t  wx  = (int32_t)(2 * (int16_t)c - 47); /* -47 .. +47 */
            uint16_t idx = (uint16_t)((uint16_t)r * C3OPT_GRID_COLS + c);
            int32_t  cr  = ws->cell_rgb[idx][0];
            int32_t  cg  = ws->cell_rgb[idx][1];
            int32_t  cb  = ws->cell_rgb[idx][2];

            uint8_t  best_k = 0U;
            int32_t  best_d = 0x7FFFFFFFL;
            for (uint8_t k = 0U; k < 8U; k++)
            {
                int32_t pr = (int32_t)row_base[k][0] + ((wx * (int32_t)dx_q8[k][0]) >> 8);
                int32_t pg = (int32_t)row_base[k][1] + ((wx * (int32_t)dx_q8[k][1]) >> 8);
                int32_t pb = (int32_t)row_base[k][2] + ((wx * (int32_t)dx_q8[k][2]) >> 8);
                int32_t dr = cr - pr;
                int32_t dg = cg - pg;
                int32_t db = cb - pb;
                int32_t d2 = dr * dr + dg * dg + db * db;
                if (d2 < best_d)
                {
                    best_d = d2;
                    best_k = k;
                }
            }

            sym8[sym_cnt++] = best_k;
            if (sym_cnt == 8U)
            {
                raw_buf[byte_o++] = (uint8_t)((sym8[0] << 5) | (sym8[1] << 2) | (sym8[2] >> 1));
                raw_buf[byte_o++] = (uint8_t)(((sym8[2] & 1U) << 7) | (sym8[3] << 4) | (sym8[4] << 1) | (sym8[5] >> 2));
                raw_buf[byte_o++] = (uint8_t)(((sym8[5] & 3U) << 6) | (sym8[6] << 3) | sym8[7]);
                sym_cnt = 0U;
            }
        }
    }

    if (byte_o != C3OPT_FRAME_RAW_BYTES)
    {
        return 2U;
    }
    return c3opt_unpack_frame(raw_buf, out) ? 1U : 2U;
}

/* ==================== Streaming LZMA1 + ARM Thumb-2 BCJ Decompressor ====================
 * Fixed parameters: dict = 16 KB (power-of-2 ring), lc = 2, lp = 0, pb = 2.
 * Zero heap, zero .bss, zero floating-point; runs entirely in caller-supplied scratch (>= 30,320 B).
 */

#define LZMA_IO_BUF_SZ          2048U
#define LZMA_DICT_MASK          (C3OPT_LZMA_DICT_SIZE - 1U)
#define LZMA_TOP_VALUE          0x01000000UL
#define LZMA_PROB_INIT          1024U
#define LZMA_PROB_IS_MATCH      0U
#define LZMA_PROB_IS_REP        192U
#define LZMA_PROB_IS_REP_G0     204U
#define LZMA_PROB_IS_REP_G1     216U
#define LZMA_PROB_IS_REP_G2     228U
#define LZMA_PROB_IS_REP0_LONG  240U
#define LZMA_PROB_POS_SLOT      432U
#define LZMA_PROB_SPEC_POS      688U
#define LZMA_PROB_ALIGN         802U
#define LZMA_PROB_LEN           818U
#define LZMA_PROB_REP_LEN       1332U
#define LZMA_PROB_LITERAL       1846U

typedef struct
{
    uint8_t         *buf;
    uint32_t         pos;
    uint32_t         len;
    uint32_t         range;
    uint32_t         code;
    uint8_t          eof_err;
    c3opt_io_read_fn read_fn;
    void            *user;
} opt_lzma_rc_t;

typedef struct
{
    uint8_t          *buf;
    uint32_t          buf_len;
    uint32_t          stream_pos;
    uint32_t          written;
    uint32_t          orig_size;
    uint32_t          crc;
    uint8_t           use_bcj;
    c3opt_io_write_fn write_fn;
    void             *user;
} opt_lzma_out_t;

static inline uint8_t lzma_rc_get_byte(opt_lzma_rc_t *rc)
{
    if (rc->pos >= rc->len)
    {
        rc->len = rc->read_fn(rc->user, rc->buf, LZMA_IO_BUF_SZ);
        rc->pos = 0U;
        if (rc->len == 0U)
        {
            rc->eof_err = 1U;
            return 0U;
        }
    }
    return rc->buf[rc->pos++];
}

static inline void lzma_rc_norm(opt_lzma_rc_t *rc)
{
    if (rc->range < LZMA_TOP_VALUE)
    {
        rc->range <<= 8;
        rc->code = (rc->code << 8) | (uint32_t)lzma_rc_get_byte(rc);
    }
}

static inline uint32_t lzma_rc_bit(opt_lzma_rc_t *rc, uint16_t *prob_p)
{
    uint32_t prob  = *prob_p;
    uint32_t bound = (rc->range >> 11) * prob;
    uint32_t bit;
    if (rc->code < bound)
    {
        rc->range = bound;
        *prob_p   = (uint16_t)(prob + ((2048UL - prob) >> 5));
        bit       = 0UL;
    }
    else
    {
        rc->range -= bound;
        rc->code  -= bound;
        *prob_p    = (uint16_t)(prob - (prob >> 5));
        bit        = 1UL;
    }
    lzma_rc_norm(rc);
    return bit;
}

static uint32_t lzma_rc_bit_tree(opt_lzma_rc_t *rc, uint16_t *probs, uint32_t num_bits)
{
    uint32_t m = 1UL;
    for (uint32_t i = 0U; i < num_bits; i++)
    {
        m = (m << 1) | lzma_rc_bit(rc, &probs[m]);
    }
    return m - (1UL << num_bits);
}

static uint32_t lzma_rc_bit_tree_rev(opt_lzma_rc_t *rc, uint16_t *probs, uint32_t num_bits)
{
    uint32_t m = 1UL, sym = 0UL;
    for (uint32_t i = 0U; i < num_bits; i++)
    {
        uint32_t bit = lzma_rc_bit(rc, &probs[m]);
        m = (m << 1) | bit;
        sym |= (bit << i);
    }
    return sym;
}

static uint32_t lzma_rc_direct_bits(opt_lzma_rc_t *rc, uint32_t num_bits)
{
    uint32_t v = 0UL;
    for (; num_bits > 0U; num_bits--)
    {
        rc->range >>= 1;
        v <<= 1;
        if (rc->code >= rc->range)
        {
            rc->code -= rc->range;
            v |= 1UL;
        }
        lzma_rc_norm(rc);
    }
    return v;
}

static uint32_t lzma_decode_len(opt_lzma_rc_t *rc, uint16_t *lp, uint32_t pos_state)
{
    if (lzma_rc_bit(rc, &lp[0]) == 0UL)
    {
        return lzma_rc_bit_tree(rc, &lp[2U + (pos_state << 3)], 3U);
    }
    if (lzma_rc_bit(rc, &lp[1]) == 0UL)
    {
        return 8UL + lzma_rc_bit_tree(rc, &lp[130U + (pos_state << 3)], 3U);
    }
    return 16UL + lzma_rc_bit_tree(rc, &lp[258U], 8U);
}

static uint8_t lzma_out_flush(opt_lzma_out_t *out, uint8_t is_eof)
{
    uint32_t emit = out->buf_len;
    if (emit == 0UL)
    {
        return 1U;
    }

    if (out->use_bcj)
    {
        uint8_t *b = out->buf;
        uint32_t i = 0UL;
        while (i + 4UL <= out->buf_len)
        {
            if ((b[i + 1U] & 0xF8U) == 0xF0U && (b[i + 3U] & 0xF8U) == 0xF8U)
            {
                uint32_t src = (((uint32_t)(b[i + 1U] & 7U) << 19) |
                                ((uint32_t)b[i] << 11) |
                                ((uint32_t)(b[i + 3U] & 7U) << 8) |
                                (uint32_t)b[i + 2U]) << 1;
                uint32_t dest = (src - (out->stream_pos + i + 4UL)) >> 1;
                b[i + 1U] = (uint8_t)(0xF0U | ((dest >> 19) & 7U));
                b[i]      = (uint8_t)((dest >> 11) & 0xFFU);
                b[i + 3U] = (uint8_t)(0xF8U | ((dest >> 8) & 7U));
                b[i + 2U] = (uint8_t)(dest & 0xFFU);
                i += 4UL;
            }
            else
            {
                i += 2UL;
            }
        }
        emit = is_eof ? out->buf_len : i;
    }

    if (emit > 0UL)
    {
        out->crc = opt_crc32_update(out->crc, out->buf, emit);
        out->written += emit;
        if (!out->write_fn(out->user, out->buf, emit, out->written, out->orig_size))
        {
            return 0U;
        }
        out->stream_pos += emit;
        uint32_t rem = out->buf_len - emit;
        if (rem > 0UL)
        {
            memmove(out->buf, &out->buf[emit], rem);
        }
        out->buf_len = rem;
    }
    return 1U;
}

static inline uint8_t lzma_emit_byte(uint8_t *dict, uint32_t *dict_pos, opt_lzma_out_t *out, uint8_t b)
{
    dict[*dict_pos] = b;
    *dict_pos = (*dict_pos + 1UL) & LZMA_DICT_MASK;
    out->buf[out->buf_len++] = b;
    if (out->buf_len >= LZMA_IO_BUF_SZ)
    {
        return lzma_out_flush(out, 0U);
    }
    return 1U;
}

uint8_t c3opt_lzma_decompress(uint8_t *scratch, uint32_t scratch_sz,
                              uint8_t use_bcj,
                              c3opt_io_read_fn read_fn, c3opt_io_write_fn write_fn, void *user,
                              uint32_t *out_orig_size)
{
    if (scratch == NULL || scratch_sz < C3OPT_LZMA_SCRATCH_MIN ||
        read_fn == NULL || write_fn == NULL)
    {
        return 0U;
    }

    /* Partition caller scratch (total 30,316 B <= 32,200 B):
     *   [0..16383]      16,384 B ring dictionary
     *   [16384..26219]   9,836 B uint16_t probs[4918] (4-byte aligned)
     *   [26220..28267]   2,048 B SD input buffer
     *   [28268..30315]   2,048 B BCJ + SD output buffer */
    uint8_t  *const dict   = scratch;
    uint16_t *const probs  = (uint16_t *)(void *)(scratch + C3OPT_LZMA_DICT_SIZE);
    uint8_t  *const in_buf = scratch + C3OPT_LZMA_DICT_SIZE + (C3OPT_LZMA_NUM_PROBS * 2U);
    uint8_t  *const out_b  = in_buf + LZMA_IO_BUF_SZ;

    opt_lzma_rc_t rc;
    rc.buf     = in_buf;
    rc.pos     = 0UL;
    rc.len     = 0UL;
    rc.range   = 0xFFFFFFFFUL;
    rc.code    = 0UL;
    rc.eof_err = 0U;
    rc.read_fn = read_fn;
    rc.user    = user;

    /* Read & validate 12-byte C3Z1 header */
    uint8_t hdr[C3OPT_COMP_HDR_SIZE];
    for (uint8_t i = 0U; i < C3OPT_COMP_HDR_SIZE; i++)
    {
        hdr[i] = lzma_rc_get_byte(&rc);
    }
    if (rc.eof_err)
    {
        return 0U;
    }
    uint32_t magic     = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) |
                         ((uint32_t)hdr[2] << 16) | ((uint32_t)hdr[3] << 24);
    uint32_t orig_size = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) |
                         ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);
    uint32_t orig_crc  = (uint32_t)hdr[8] | ((uint32_t)hdr[9] << 8) |
                         ((uint32_t)hdr[10] << 16) | ((uint32_t)hdr[11] << 24);
    if (magic != C3OPT_COMP_MAGIC || orig_size == 0UL || orig_size > C3OPT_MAX_FILE_BYTES)
    {
        return 0U;
    }

    /* Read 5-byte LZMA1 range coder header (byte 0 must be 0x00) */
    uint8_t rc0 = lzma_rc_get_byte(&rc);
    if (rc0 != 0U)
    {
        return 0U;
    }
    for (uint8_t i = 0U; i < 4U; i++)
    {
        rc.code = (rc.code << 8) | (uint32_t)lzma_rc_get_byte(&rc);
    }
    if (rc.eof_err)
    {
        return 0U;
    }

    for (uint32_t i = 0UL; i < C3OPT_LZMA_NUM_PROBS; i++)
    {
        probs[i] = LZMA_PROB_INIT;
    }

    opt_lzma_out_t out;
    out.buf        = out_b;
    out.buf_len    = 0UL;
    out.stream_pos = 0UL;
    out.written    = 0UL;
    out.orig_size  = orig_size;
    out.crc        = 0xFFFFFFFFUL;
    out.use_bcj    = use_bcj;
    out.write_fn   = write_fn;
    out.user       = user;

    uint32_t dict_pos  = 0UL;
    uint32_t total_out = 0UL;
    uint32_t state     = 0UL;
    uint32_t rep0 = 0UL, rep1 = 0UL, rep2 = 0UL, rep3 = 0UL;
    uint8_t  prev_byte = 0U;

    while (total_out < orig_size)
    {
        uint32_t pos_state = total_out & 3UL; /* pb = 2 */
        if (lzma_rc_bit(&rc, &probs[LZMA_PROB_IS_MATCH + (state << 4) + pos_state]) == 0UL)
        {
            /* Literal (lc = 2, lp = 0 -> lit_state = prev_byte >> 6) */
            uint16_t *lit_p = &probs[LZMA_PROB_LITERAL + (768UL * (uint32_t)(prev_byte >> 6))];
            uint32_t  sym   = 1UL;
            if (state >= 7UL)
            {
                if (rep0 >= total_out || rep0 >= C3OPT_LZMA_DICT_SIZE)
                {
                    return 0U;
                }
                uint8_t match_b = dict[(dict_pos - rep0 - 1UL) & LZMA_DICT_MASK];
                do
                {
                    uint32_t mbit = (uint32_t)((match_b >> 7) & 1U);
                    match_b <<= 1;
                    uint32_t bit = lzma_rc_bit(&rc, &lit_p[((1UL + mbit) << 8) + sym]);
                    sym = (sym << 1) | bit;
                    if (mbit != bit)
                    {
                        break;
                    }
                } while (sym < 0x100UL);
            }
            while (sym < 0x100UL)
            {
                sym = (sym << 1) | lzma_rc_bit(&rc, &lit_p[sym]);
            }
            if (rc.eof_err)
            {
                return 0U;
            }
            prev_byte = (uint8_t)sym;
            if (!lzma_emit_byte(dict, &dict_pos, &out, prev_byte))
            {
                return 0U;
            }
            total_out++;
            if (state < 4UL)       state = 0UL;
            else if (state < 10UL) state -= 3UL;
            else                   state -= 6UL;
        }
        else
        {
            uint32_t len;
            if (lzma_rc_bit(&rc, &probs[LZMA_PROB_IS_REP + state]) != 0UL)
            {
                if (lzma_rc_bit(&rc, &probs[LZMA_PROB_IS_REP_G0 + state]) == 0UL)
                {
                    if (lzma_rc_bit(&rc, &probs[LZMA_PROB_IS_REP0_LONG + (state << 4) + pos_state]) == 0UL)
                    {
                        /* ShortRep (len = 1) */
                        if (rc.eof_err || rep0 >= total_out || rep0 >= C3OPT_LZMA_DICT_SIZE)
                        {
                            return 0U;
                        }
                        prev_byte = dict[(dict_pos - rep0 - 1UL) & LZMA_DICT_MASK];
                        if (!lzma_emit_byte(dict, &dict_pos, &out, prev_byte))
                        {
                            return 0U;
                        }
                        total_out++;
                        state = (state < 7UL) ? 9UL : 11UL;
                        continue;
                    }
                }
                else
                {
                    uint32_t dist;
                    if (lzma_rc_bit(&rc, &probs[LZMA_PROB_IS_REP_G1 + state]) == 0UL)
                    {
                        dist = rep1;
                    }
                    else
                    {
                        if (lzma_rc_bit(&rc, &probs[LZMA_PROB_IS_REP_G2 + state]) == 0UL)
                        {
                            dist = rep2;
                        }
                        else
                        {
                            dist = rep3;
                            rep3 = rep2;
                        }
                        rep2 = rep1;
                    }
                    rep1 = rep0;
                    rep0 = dist;
                }
                len   = 2UL + lzma_decode_len(&rc, &probs[LZMA_PROB_REP_LEN], pos_state);
                state = (state < 7UL) ? 8UL : 11UL;
            }
            else
            {
                rep3  = rep2;
                rep2  = rep1;
                rep1  = rep0;
                len   = 2UL + lzma_decode_len(&rc, &probs[LZMA_PROB_LEN], pos_state);
                state = (state < 7UL) ? 7UL : 10UL;

                uint32_t len_state = (len - 2UL < 4UL) ? (len - 2UL) : 3UL;
                uint32_t pos_slot  = lzma_rc_bit_tree(&rc, &probs[LZMA_PROB_POS_SLOT + (len_state << 6)], 6U);
                if (pos_slot >= 4UL)
                {
                    uint32_t num_dir = (pos_slot >> 1) - 1UL;
                    rep0 = (2UL | (pos_slot & 1UL)) << num_dir;
                    if (pos_slot < 14UL)
                    {
                        rep0 += lzma_rc_bit_tree_rev(&rc, &probs[LZMA_PROB_SPEC_POS + rep0 - pos_slot - 1UL], num_dir);
                    }
                    else
                    {
                        rep0 += lzma_rc_direct_bits(&rc, num_dir - 4UL) << 4;
                        rep0 += lzma_rc_bit_tree_rev(&rc, &probs[LZMA_PROB_ALIGN], 4U);
                    }
                }
                else
                {
                    rep0 = pos_slot;
                }

                if (rep0 == 0xFFFFFFFFUL)
                {
                    /* End-of-stream marker */
                    break;
                }
            }

            if (rc.eof_err || rep0 >= total_out || rep0 >= C3OPT_LZMA_DICT_SIZE ||
                total_out + len > orig_size)
            {
                return 0U;
            }
            for (uint32_t i = 0UL; i < len; i++)
            {
                prev_byte = dict[(dict_pos - rep0 - 1UL) & LZMA_DICT_MASK];
                if (!lzma_emit_byte(dict, &dict_pos, &out, prev_byte))
                {
                    return 0U;
                }
            }
            total_out += len;
        }
    }

    if (total_out != orig_size || !lzma_out_flush(&out, 1U))
    {
        return 0U;
    }
    if ((out.crc ^ 0xFFFFFFFFUL) != orig_crc)
    {
        return 0U;
    }
    if (out_orig_size != NULL)
    {
        *out_orig_size = orig_size;
    }
    return 1U;
}
