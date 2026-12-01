/**
 * @file        c3m1_rtt.c
 * @brief       Minimal zero-dependency SEGGER RTT control block & ring buffers
 *              for bidirectional PC <-> C3M1 communication over ST-Link SWD.
 */

#include "c3m1_rtt.h"
#include "stm32f1xx_hal.h"
#if !defined(C3M1_BL_BUILD)
#include <stdarg.h>
#include <stdio.h>
#endif
#include <string.h>

typedef struct
{
    const char       *sName;
    char             *pBuffer;
    uint32_t          SizeOfBuffer;
    volatile uint32_t WrOff;
    volatile uint32_t RdOff;
    uint32_t          Flags;
} c3m1_rtt_ring_t;

typedef struct
{
    char            acID[16];
    int32_t         MaxNumUpBuffers;
    int32_t         MaxNumDownBuffers;
    c3m1_rtt_ring_t aUp[1];
    c3m1_rtt_ring_t aDown[1];
} c3m1_rtt_cb_t;

_Static_assert(sizeof(c3m1_rtt_ring_t) == 24U, "SEGGER RTT ring ABI must be 24 bytes");
_Static_assert(sizeof(c3m1_rtt_cb_t) == 72U,   "SEGGER RTT CB ABI must be 72 bytes");

static char s_rtt_up_buf[C3M1_RTT_UP_BUF_SIZE] __attribute__((aligned(4)));
static char s_rtt_down_buf[C3M1_RTT_DOWN_BUF_SIZE] __attribute__((aligned(4)));

/* Single system-wide SEGGER RTT control block in persistent BL_RAM (shared with App via C3BL) */
c3m1_rtt_cb_t _SEGGER_RTT __attribute__((used, aligned(4)));

static uint8_t rtt_cb_is_valid(void)
{
    return (_SEGGER_RTT.acID[0] == 'S' &&
            _SEGGER_RTT.acID[1] == 'E' &&
            _SEGGER_RTT.acID[2] == 'G' &&
            _SEGGER_RTT.acID[3] == 'G' &&
            _SEGGER_RTT.acID[4] == 'E' &&
            _SEGGER_RTT.acID[5] == 'R' &&
            _SEGGER_RTT.acID[6] == ' ' &&
            _SEGGER_RTT.acID[7] == 'R' &&
            _SEGGER_RTT.acID[8] == 'T' &&
            _SEGGER_RTT.acID[9] == 'T' &&
            _SEGGER_RTT.acID[10] == '\0' &&
            _SEGGER_RTT.MaxNumUpBuffers == 1 &&
            _SEGGER_RTT.MaxNumDownBuffers == 1 &&
            _SEGGER_RTT.aUp[0].pBuffer == s_rtt_up_buf &&
            _SEGGER_RTT.aUp[0].SizeOfBuffer == C3M1_RTT_UP_BUF_SIZE &&
            _SEGGER_RTT.aDown[0].pBuffer == s_rtt_down_buf &&
            _SEGGER_RTT.aDown[0].SizeOfBuffer == C3M1_RTT_DOWN_BUF_SIZE &&
            _SEGGER_RTT.aUp[0].WrOff < C3M1_RTT_UP_BUF_SIZE &&
            _SEGGER_RTT.aUp[0].RdOff < C3M1_RTT_UP_BUF_SIZE &&
            _SEGGER_RTT.aDown[0].WrOff < C3M1_RTT_DOWN_BUF_SIZE &&
            _SEGGER_RTT.aDown[0].RdOff < C3M1_RTT_DOWN_BUF_SIZE) ? 1U : 0U;
}

void c3m1_rtt_init(void)
{
    /* Preserve an already-live CB across Bootloader -> App handoff without clobbering host offsets */
    if (rtt_cb_is_valid())
    {
        c3m1_rtt_flush_rx();
        return;
    }

    memset(&_SEGGER_RTT, 0, sizeof(_SEGGER_RTT));

    _SEGGER_RTT.MaxNumUpBuffers       = 1;
    _SEGGER_RTT.MaxNumDownBuffers     = 1;

    _SEGGER_RTT.aUp[0].sName          = "C3M1_SWD";
    _SEGGER_RTT.aUp[0].pBuffer        = s_rtt_up_buf;
    _SEGGER_RTT.aUp[0].SizeOfBuffer   = C3M1_RTT_UP_BUF_SIZE;
    _SEGGER_RTT.aUp[0].WrOff          = 0UL;
    _SEGGER_RTT.aUp[0].RdOff          = 0UL;
    _SEGGER_RTT.aUp[0].Flags          = 0UL; /* NO_BLOCK_SKIP */

    _SEGGER_RTT.aDown[0].sName        = "C3M1_CMD";
    _SEGGER_RTT.aDown[0].pBuffer      = s_rtt_down_buf;
    _SEGGER_RTT.aDown[0].SizeOfBuffer = C3M1_RTT_DOWN_BUF_SIZE;
    _SEGGER_RTT.aDown[0].WrOff        = 0UL;
    _SEGGER_RTT.aDown[0].RdOff        = 0UL;
    _SEGGER_RTT.aDown[0].Flags        = 0UL;

    /* Write magic signature piece-wise so "SEGGER RTT" never duplicates in .rodata/.data */
    _SEGGER_RTT.acID[1] = 'E';
    _SEGGER_RTT.acID[2] = 'G';
    _SEGGER_RTT.acID[3] = 'G';
    _SEGGER_RTT.acID[4] = 'E';
    _SEGGER_RTT.acID[5] = 'R';
    _SEGGER_RTT.acID[6] = ' ';
    _SEGGER_RTT.acID[7] = 'R';
    _SEGGER_RTT.acID[8] = 'T';
    _SEGGER_RTT.acID[9] = 'T';
    __DMB();
    _SEGGER_RTT.acID[0] = 'S';
    __DMB();
}

static uint32_t rtt_up_avail(uint32_t wr, uint32_t rd)
{
    if (rd > wr)
    {
        return (rd - wr) - 1UL;
    }
    return (C3M1_RTT_UP_BUF_SIZE - 1UL) - (wr - rd);
}

uint8_t c3m1_rtt_has_data(void)
{
    uint32_t wr = _SEGGER_RTT.aDown[0].WrOff;
    uint32_t rd = _SEGGER_RTT.aDown[0].RdOff;
    if (wr >= C3M1_RTT_DOWN_BUF_SIZE || rd >= C3M1_RTT_DOWN_BUF_SIZE)
    {
        return 0U;
    }
    return (wr != rd) ? 1U : 0U;
}

uint32_t c3m1_rtt_read(void *dst, uint32_t max_len)
{
    if (dst == NULL || max_len == 0UL)
    {
        return 0UL;
    }
    uint32_t wr = _SEGGER_RTT.aDown[0].WrOff;
    uint32_t rd = _SEGGER_RTT.aDown[0].RdOff;
    if (wr >= C3M1_RTT_DOWN_BUF_SIZE || rd >= C3M1_RTT_DOWN_BUF_SIZE || wr == rd)
    {
        return 0UL;
    }
    __DMB();

    uint8_t *out   = (uint8_t *)dst;
    uint32_t total = 0UL;
    while (rd != wr && total < max_len)
    {
        uint32_t chunk = (wr > rd) ? (wr - rd) : (C3M1_RTT_DOWN_BUF_SIZE - rd);
        if (chunk > (max_len - total))
        {
            chunk = max_len - total;
        }
        memcpy(out + total, s_rtt_down_buf + rd, chunk);
        total += chunk;
        rd    += chunk;
        if (rd >= C3M1_RTT_DOWN_BUF_SIZE)
        {
            rd = 0UL;
        }
    }
    __DMB();
    _SEGGER_RTT.aDown[0].RdOff = rd;
    return total;
}

void c3m1_rtt_flush_rx(void)
{
    uint32_t wr = _SEGGER_RTT.aDown[0].WrOff;
    if (wr < C3M1_RTT_DOWN_BUF_SIZE)
    {
        __DMB();
        _SEGGER_RTT.aDown[0].RdOff = wr;
    }
}

uint32_t c3m1_rtt_write_nonblock(const void *data, uint32_t len)
{
    if (data == NULL || len == 0UL || len >= C3M1_RTT_UP_BUF_SIZE)
    {
        return 0UL;
    }
    uint32_t wr = _SEGGER_RTT.aUp[0].WrOff;
    uint32_t rd = _SEGGER_RTT.aUp[0].RdOff;
    if (wr >= C3M1_RTT_UP_BUF_SIZE || rd >= C3M1_RTT_UP_BUF_SIZE)
    {
        return 0UL;
    }
    if (rtt_up_avail(wr, rd) < len)
    {
        return 0UL; /* NO_BLOCK_SKIP when host is not draining */
    }

    const uint8_t *src = (const uint8_t *)data;
    uint32_t first = C3M1_RTT_UP_BUF_SIZE - wr;
    if (first > len)
    {
        first = len;
    }
    memcpy(s_rtt_up_buf + wr, src, first);
    if (len > first)
    {
        memcpy(s_rtt_up_buf, src + first, len - first);
    }
    wr += len;
    if (wr >= C3M1_RTT_UP_BUF_SIZE)
    {
        wr -= C3M1_RTT_UP_BUF_SIZE;
    }
    __DMB();
    _SEGGER_RTT.aUp[0].WrOff = wr;
    return len;
}

uint8_t c3m1_rtt_write_blocking(const void *data, uint32_t len, uint32_t timeout_ms)
{
    if (data == NULL || len == 0UL)
    {
        return 1U;
    }
    const uint8_t *src = (const uint8_t *)data;
    uint32_t sent      = 0UL;
    uint32_t t_prog    = HAL_GetTick();

    while (sent < len)
    {
        uint32_t wr = _SEGGER_RTT.aUp[0].WrOff;
        uint32_t rd = _SEGGER_RTT.aUp[0].RdOff;
        if (wr >= C3M1_RTT_UP_BUF_SIZE || rd >= C3M1_RTT_UP_BUF_SIZE)
        {
            return 0U;
        }
        uint32_t avail = rtt_up_avail(wr, rd);
        if (avail == 0UL)
        {
            if ((HAL_GetTick() - t_prog) >= timeout_ms)
            {
                return 0U;
            }
            continue;
        }

        uint32_t rem   = len - sent;
        uint32_t chunk = (avail < rem) ? avail : rem;
        uint32_t first = C3M1_RTT_UP_BUF_SIZE - wr;
        if (first > chunk)
        {
            first = chunk;
        }
        memcpy(s_rtt_up_buf + wr, src + sent, first);
        if (chunk > first)
        {
            memcpy(s_rtt_up_buf, src + sent + first, chunk - first);
        }
        wr += chunk;
        if (wr >= C3M1_RTT_UP_BUF_SIZE)
        {
            wr -= C3M1_RTT_UP_BUF_SIZE;
        }
        __DMB();
        _SEGGER_RTT.aUp[0].WrOff = wr;

        sent  += chunk;
        t_prog = HAL_GetTick();
    }
    return 1U;
}

#if !defined(C3M1_BL_BUILD)
void c3m1_rtt_printf_nonblock(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0)
    {
        uint32_t len = (uint32_t)n;
        if (len >= sizeof(buf))
        {
            len = (uint32_t)(sizeof(buf) - 1U);
            size_t flen = strlen(fmt);
            if (flen > 0U && fmt[flen - 1U] == '\n')
            {
                buf[len - 1U] = '\n';
            }
        }
        (void)c3m1_rtt_write_nonblock(buf, len);
    }
}

uint8_t c3m1_rtt_printf_blocking(uint32_t timeout_ms, const char *fmt, ...)
{
    char buf[300];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0)
    {
        return 1U;
    }
    uint32_t len = (uint32_t)n;
    if (len >= sizeof(buf))
    {
        len = (uint32_t)(sizeof(buf) - 1U);
        size_t flen = strlen(fmt);
        if (flen > 0U && fmt[flen - 1U] == '\n')
        {
            buf[len - 1U] = '\n';
        }
    }
    return c3m1_rtt_write_blocking(buf, len, timeout_ms);
}
#endif
