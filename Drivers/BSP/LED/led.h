/**
 * @file        led.h
 * @brief       C3M1 status LED driver (LED1 on PD9, open-drain active LOW).
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0
 */

#ifndef C3M1_LED_H_
#define C3M1_LED_H_

#include <stdint.h>
#include "main.h"

/* LED1 (PD9, 5V-tolerant open-drain): 0 = ON (sink LOW), 1 = OFF (Hi-Z) */
static inline void c3m1_led1_set(uint8_t off)
{
    HAL_GPIO_WritePin(LED1_GPIO_Port, LED1_Pin, off ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

static inline void c3m1_led1_toggle(void)
{
    HAL_GPIO_TogglePin(LED1_GPIO_Port, LED1_Pin);
}

#define LED1(x)         c3m1_led1_set((uint8_t)((x) != 0))
#define LED1_TOGGLE()   c3m1_led1_toggle()

#endif /* C3M1_LED_H_ */
