/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        delay.h
 * @brief       Cortex-M3 SysTick microsecond and millisecond delay interface for C3M1.
 */

#ifndef C3M1_DELAY_H_
#define C3M1_DELAY_H_

#include "main.h"

void delay_init(uint16_t sysclk_mhz);
void delay_us(uint32_t us);
void delay_ms(uint32_t ms);

#endif /* C3M1_DELAY_H_ */
