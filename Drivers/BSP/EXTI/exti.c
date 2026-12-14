/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        exti.c
 * @brief       OV7725 VSYNC rising-edge callback managing AL422B non-concurrent frame capture.
 */

#include "main.h"
#include "exti.h"
#include "../../BSP/OV7725/ov7725.h"

volatile uint8_t  g_vsync_state     = 0U;
volatile uint32_t g_last_vsync_tick = 0UL;

void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin != OV7725_VSYNC_Pin)
    {
        return;
    }

    g_last_vsync_tick = HAL_GetTick();
    switch (g_vsync_state)
    {
        case 0U:
            /* Rising VSYNC #1: reset AL422B write pointer and enable write for the upcoming frame */
            OV7725_WRST(0);
            for (volatile uint8_t n = 0U; n < 12U; n++)
            {
                __NOP();
            }
            OV7725_WRST(1);
            OV7725_WEN(1);
            __DMB();
            g_vsync_state = 1U;
            break;

        case 1U:
            /* Rising VSYNC #2: frame complete; disable writes so MCU can read FIFO glitch-free */
            OV7725_WEN(0);
            g_vsync_state = 2U;
            break;

        case 2U:
            /* Keep FIFO write-locked while MCU finishes readout */
            OV7725_WEN(0);
            break;

        default:
            g_vsync_state = 0U;
            break;
    }
}
