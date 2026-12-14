/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    sdio.h
  * @brief   This file contains all the function prototypes for
  *          the sdio.c file
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2023 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
#ifndef __SDIO_H__
#define __SDIO_H__

#ifdef __cplusplus
extern "C" {
#endif

#include "main.h"

extern SD_HandleTypeDef  hsd;
extern DMA_HandleTypeDef hdma_sdio;
extern uint8_t           g_sd_status;

#define SD_TIMEOUT       ((uint32_t)2000U)  /* ms timeout for SDIO DMA transfers */

uint8_t  MX_SDIO_SD_Init(void);
void     MX_SDIO_SD_DeInit(void);
void     sdio_irq_handler(void);
uint8_t  sd_card_is_present(void);
uint8_t  sd_get_status(void);
uint32_t sd_get_total_mb(void);
uint8_t  sdio_init_with_div(uint32_t clk_div);
uint32_t sdio_get_active_clkdiv(void);
uint32_t sdio_get_last_error(void);

#ifdef __cplusplus
}
#endif

#endif /* __SDIO_H__ */
