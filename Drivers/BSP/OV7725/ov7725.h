/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        ov7725.h
 * @brief       C3M1 OV7725 sensor + AL422B FIFO control and manual/auto exposure API.
 */

#ifndef C3M1_OV7725_H_
#define C3M1_OV7725_H_

#include "main.h"

/* AL422B FIFO and OV7725 GPIO control macros (production C3M1 pin mapping) */
#define OV7725_VSYNC(level) \
    HAL_GPIO_WritePin(OV7725_VSYNC_GPIO_Port, OV7725_VSYNC_Pin, (level) ? GPIO_PIN_SET : GPIO_PIN_RESET)

#define OV7725_WRST(level) \
    HAL_GPIO_WritePin(OV7725_WRST_GPIO_Port, OV7725_WRST_Pin, (level) ? GPIO_PIN_SET : GPIO_PIN_RESET)

#define OV7725_RRST(level) \
    HAL_GPIO_WritePin(OV7725_RRST_GPIO_Port, OV7725_RRST_Pin, (level) ? GPIO_PIN_SET : GPIO_PIN_RESET)

#define OV7725_OE(level) \
    HAL_GPIO_WritePin(OV7725_OE_GPIO_Port, OV7725_OE_Pin, (level) ? GPIO_PIN_SET : GPIO_PIN_RESET)

#define OV7725_RCLK(level) \
    ((level) ? (OV7725_RCLK_GPIO_Port->BSRR = OV7725_RCLK_Pin) : (OV7725_RCLK_GPIO_Port->BRR = OV7725_RCLK_Pin))

#define OV7725_WEN(level) \
    HAL_GPIO_WritePin(OV7725_WEN_GPIO_Port, OV7725_WEN_Pin, (level) ? GPIO_PIN_SET : GPIO_PIN_RESET)

/* 8-bit parallel FIFO data bus on PG1..PG8 */
#define OV7725_DATA             ((uint8_t)((GPIOG->IDR >> 1) & 0x00FFU))

/* U7 (SN74LVC1G125) output-enable control (PD11 active LOW) gating U4 (OV_WEN NAND HREF -> AL422B /WE) */
#define FIFO_WE_BUF_ENABLE()    HAL_GPIO_WritePin(FIFO_OE_BUF_GPIO_Port, FIFO_OE_BUF_Pin, GPIO_PIN_RESET)
#define FIFO_WE_BUF_DISABLE()   HAL_GPIO_WritePin(FIFO_OE_BUF_GPIO_Port, FIFO_OE_BUF_Pin, GPIO_PIN_SET)

/* OV7725 datasheet identification constants (SCCB 8-bit write address = 0x42) */
#define OV7725_ADDR             0x42U
#define OV7725_MID              0x7FA2U
#define OV7725_MID1             0x7FFFU
#define OV7725_PID              0x7721U

/* Single datasheet-compliant 12 MHz internal clock / 6 MHz PCLK timing constants:
 *   XCLK = 12 MHz, COM4 = 0x41 (4x PLL = 48 MHz), CLKRC = 0x81 (/4)
 *   -> F_internal = 12.0 MHz (<= 12 MHz ADC spec), PCLK = 6.0 MHz, 7,653 lines/s, 15.0 fps VGA.
 */
#define OV7725_LINES_PER_SEC    7653UL
#define OV7725_ISO_COUNT        6U      /* 0:AUTO, 1:100, 2:200, 3:400, 4:800, 5:1600 */
#define OV7725_SHUTTER_COUNT    16U     /* 0..9: 1/8000..1/25 (DM_LN=0), 10..14: 1/8..2s, 15: AUTO */
#define OV7725_PREVIEW_SLOW_AEC 490U    /* ~1/15.6s (DM_LN=0, <=490 blanking invariant, full 15fps live view) */
#define OV7725_AUTO_MIN_AEC     1U      /* ~1/7653s @7,653 lines/s */
#define OV7725_AUTO_MAX_AEC     153U    /* 1/50s exact @7,653 lines/s (DM_LN=0) */
#define OV7725_MAX_FAST_LINES   15306UL /* 2.0s @7,653 lines/s (fits 16-bit AEC/DM_LN with zero CLKRC switch) */

uint8_t     ov7725_RAW_init(void);
uint8_t     ov7725_read_reg(uint16_t reg);
uint8_t     ov7725_write_reg(uint8_t reg, uint8_t data);

uint8_t     ov7725_is_slow_shutter(uint8_t dial_pos);
uint8_t     ov7725_is_auto_shutter(uint8_t dial_pos);
uint16_t    ov7725_apply_always_raw_preview(uint8_t dial_pos, uint8_t iso_idx, uint16_t auto_aec, uint8_t auto_gain);
void        ov7725_apply_raw_exposure(uint8_t dial_pos, uint8_t iso_idx, uint16_t auto_aec, uint8_t auto_gain);
uint32_t    ov7725_apply_exact_lines(uint32_t fast_lines, uint8_t gain_reg, uint8_t *out_is_slow_clk);
void        ov7725_format_shutter_value(uint8_t dial_pos, uint16_t auto_aec, char *buf, uint8_t buf_len);
uint16_t    ov7725_snap_iso(uint16_t gain_q4);
void        ov7725_format_iso_value(uint8_t iso_idx, uint16_t auto_gain_q4, char *buf, uint8_t buf_len);
const char *ov7725_shutter_label(uint8_t dial_pos);
const char *ov7725_iso_label(uint8_t iso_idx);
uint8_t     ov7725_iso_to_gain_reg(uint8_t iso_idx);
uint8_t     ov7725_gain_q4_to_reg(uint16_t gain_q4);
uint32_t    ov7725_get_manual_aec_fast(uint8_t dial_pos);
uint16_t    ov7725_get_iso_gain_q4(uint8_t iso_idx, uint16_t auto_gain_q4);
uint8_t     ov7725_get_active_gain_x(void);
uint16_t    ov7725_get_active_aec_fast(void);
uint16_t    ov7725_get_active_gain_q4(void);
void        ov7725_set_blc_target(uint8_t tgt_reg);
void        ov7725_set_sleep(uint8_t enable);

#endif /* C3M1_OV7725_H_ */
