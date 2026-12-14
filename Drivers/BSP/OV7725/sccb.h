/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        sccb.h
 * @brief       Two-wire open-drain SCCB bus interface for C3M1 OV7725 control (PD3 SCL, PG13 SDA).
 */

#ifndef C3M1_SCCB_H_
#define C3M1_SCCB_H_

#include "main.h"

#define SCCB_SCL(level) \
    HAL_GPIO_WritePin(SCCB_SCL_GPIO_Port, SCCB_SCL_Pin, (level) ? GPIO_PIN_SET : GPIO_PIN_RESET)

#define SCCB_SDA(level) \
    HAL_GPIO_WritePin(SCCB_SDA_GPIO_Port, SCCB_SDA_Pin, (level) ? GPIO_PIN_SET : GPIO_PIN_RESET)

#define SCCB_READ_SDA \
    (HAL_GPIO_ReadPin(SCCB_SDA_GPIO_Port, SCCB_SDA_Pin) != GPIO_PIN_RESET)

void    sccb_init(void);
void    sccb_start(void);
void    sccb_stop(void);
void    sccb_nack(void);
uint8_t sccb_send_byte(uint8_t byte);
uint8_t sccb_read_byte(void);

#endif /* C3M1_SCCB_H_ */
