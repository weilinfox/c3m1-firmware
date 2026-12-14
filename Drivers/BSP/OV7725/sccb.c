/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        sccb.c
 * @brief       2-wire open-drain SCCB bit-bang driver (~100 kHz) for C3M1 OV7725.
 */

#include "sccb.h"
#include "../../SYSTEM/delay/delay.h"

static inline void sccb_half_bit_delay(void)
{
    delay_us(5UL);
}

void sccb_init(void)
{
    sccb_stop();
}

void sccb_start(void)
{
    SCCB_SDA(1);
    SCCB_SCL(1);
    sccb_half_bit_delay();
    SCCB_SDA(0);
    sccb_half_bit_delay();
    SCCB_SCL(0);
    sccb_half_bit_delay();
}

void sccb_stop(void)
{
    SCCB_SDA(0);
    sccb_half_bit_delay();
    SCCB_SCL(1);
    sccb_half_bit_delay();
    SCCB_SDA(1);
    sccb_half_bit_delay();
}

void sccb_nack(void)
{
    SCCB_SDA(1);
    sccb_half_bit_delay();
    SCCB_SCL(1);
    sccb_half_bit_delay();
    SCCB_SCL(0);
    sccb_half_bit_delay();
}

uint8_t sccb_send_byte(uint8_t byte)
{
    for (uint8_t bit = 0U; bit < 8U; bit++)
    {
        SCCB_SDA((byte & 0x80U) != 0U);
        sccb_half_bit_delay();
        SCCB_SCL(1);
        sccb_half_bit_delay();
        SCCB_SCL(0);
        byte <<= 1;
    }

    /* Release open-drain SDA and sample 9th-cycle ACK/don't-care bit */
    SCCB_SDA(1);
    sccb_half_bit_delay();
    SCCB_SCL(1);
    sccb_half_bit_delay();
    uint8_t nack = SCCB_READ_SDA ? 1U : 0U;
    SCCB_SCL(0);
    sccb_half_bit_delay();
    return nack;
}

uint8_t sccb_read_byte(void)
{
    uint8_t val = 0U;

    SCCB_SDA(1);
    for (uint8_t bit = 0U; bit < 8U; bit++)
    {
        val <<= 1;
        SCCB_SCL(1);
        sccb_half_bit_delay();
        if (SCCB_READ_SDA)
        {
            val |= 1U;
        }
        SCCB_SCL(0);
        sccb_half_bit_delay();
    }
    return val;
}
