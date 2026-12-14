/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        exti.h
 * @brief       OV7725 VSYNC external-interrupt frame-lock state machine for C3M1.
 */

#ifndef C3M1_EXTI_H_
#define C3M1_EXTI_H_

#include "main.h"

/* AL422B frame-capture state: 0 = idle, 1 = writing active frame, 2 = complete frame locked */
extern volatile uint8_t  g_vsync_state;
extern volatile uint32_t g_last_vsync_tick;

#endif /* C3M1_EXTI_H_ */
