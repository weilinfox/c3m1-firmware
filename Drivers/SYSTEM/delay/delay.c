/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        delay.c
 * @brief       Cortex-M3 SysTick polling delay implementation for C3M1 (STM32F103ZET6).
 */

#include "main.h"
#include "delay.h"

static uint32_t s_ticks_per_us = 72UL;

void delay_init(uint16_t sysclk_mhz)
{
    s_ticks_per_us = (sysclk_mhz > 0U) ? (uint32_t)sysclk_mhz : 1UL;
}

void delay_us(uint32_t us)
{
    uint32_t ticks_per_us = (s_ticks_per_us > 0UL) ? s_ticks_per_us : 1UL;

    /* Busy-wait fallback when SysTick is paused (e.g. HSI low-power / sleep transitions) */
    if ((SysTick->CTRL & SysTick_CTRL_ENABLE_Msk) == 0UL || SysTick->LOAD == 0UL)
    {
        uint32_t spins = (us * ticks_per_us + 3UL) >> 2;
        while (spins > 0UL)
        {
            __NOP();
            spins--;
        }
        return;
    }

    const uint32_t reload = SysTick->LOAD + 1UL;
    while (us > 0UL)
    {
        /* Bound each chunk to <= 10 ms so (chunk * ticks_per_us) never overflows uint32_t */
        uint32_t chunk  = (us > 10000UL) ? 10000UL : us;
        uint32_t target = chunk * ticks_per_us;
        uint32_t prev   = SysTick->VAL;
        uint32_t acc    = 0UL;

        while (acc < target)
        {
            uint32_t cur = SysTick->VAL;
            if (cur != prev)
            {
                acc += (cur < prev) ? (prev - cur) : (reload - cur + prev);
                prev = cur;
            }
        }
        us -= chunk;
    }
}

void delay_ms(uint32_t ms)
{
    while (ms > 0UL)
    {
        uint32_t chunk = (ms > 1000UL) ? 1000UL : ms;
        delay_us(chunk * 1000UL);
        ms -= chunk;
    }
}
