/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        bl_it.c
 * @brief       Bootloader interrupt handlers (SysTick, SDIO, DMA2_Channel4_5).
 */

#include "main.h"
#include "sdio.h"

void NMI_Handler(void)        { while (1) {} }
void HardFault_Handler(void)  { while (1) {} }
void MemManage_Handler(void)  { while (1) {} }
void BusFault_Handler(void)   { while (1) {} }
void UsageFault_Handler(void) { while (1) {} }
void SVC_Handler(void)        {}
void DebugMon_Handler(void)   {}
void PendSV_Handler(void)     {}

void SysTick_Handler(void)
{
    HAL_IncTick();
}

void SDIO_IRQHandler(void)
{
    sdio_irq_handler();
}

void DMA2_Channel4_5_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_sdio);
}

/* Defensive stub: Bootloader never enables VSYNC EXTI, but never trap in Default_Handler */
void EXTI9_5_IRQHandler(void)
{
    EXTI->PR = 0x03E0UL;
}
