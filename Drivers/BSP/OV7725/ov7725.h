/**
 ****************************************************************************************************
 * @file        ov7725.h
 * @author      正点原子团队(ALIENTEK)
 * @version     V1.0
 * @date        2020-04-26
 * @brief       OV7725 驱动代码
 * @license     Copyright (c) 2020-2032, 广州市星翼电子科技有限公司
 ****************************************************************************************************
 * @attention
 *
 * 实验平台:正点原子 STM32F103开发板
 * 在线视频:www.yuanzige.com
 * 技术论坛:www.openedv.com
 * 公司网址:www.alientek.com
 * 购买地址:openedv.taobao.com
 *
 * 修改说明
 * V1.0 20200426
 * 第一次发布
 *
 ****************************************************************************************************
 */

#ifndef _OV7725_H
#define _OV7725_H

#include "main.h"


/******************************************************************************************/
/* OV7725模块的的 VSYNC/WRST/RRST/OE/RCLK/WEN 引脚 定义
 * D0~D7, 由于引脚多, 且连续, 这里就不在这里定义了,直接在ov7725_init里面修改.所以在移植
 * 的时候, 除了改这6个IO口, 还得改ov7725_init里面的D0~D7所在的IO口.
 */
/******************************************************************************************/

/* OV7725相关端口定义 */
#define OV7725_VSYNC(x)   do{ x ? \
                              HAL_GPIO_WritePin(OV7725_VSYNC_GPIO_Port, OV7725_VSYNC_Pin, GPIO_PIN_SET) : \
                              HAL_GPIO_WritePin(OV7725_VSYNC_GPIO_Port, OV7725_VSYNC_Pin, GPIO_PIN_RESET); \
                          }while(0)  		/* VSYNC */

#define OV7725_WRST(x)    do{ x ? \
                              HAL_GPIO_WritePin(OV7725_WRST_GPIO_Port, OV7725_WRST_Pin, GPIO_PIN_SET) : \
                              HAL_GPIO_WritePin(OV7725_WRST_GPIO_Port, OV7725_WRST_Pin, GPIO_PIN_RESET); \
                          }while(0)    		/* WRST */

#define OV7725_RRST(x)    do{ x ? \
                              HAL_GPIO_WritePin(OV7725_RRST_GPIO_Port, OV7725_RRST_Pin, GPIO_PIN_SET) : \
                              HAL_GPIO_WritePin(OV7725_RRST_GPIO_Port, OV7725_RRST_Pin, GPIO_PIN_RESET); \
                          }while(0)    		/* RRST */
                          
#define OV7725_OE(x)      do{ x ? \
                              HAL_GPIO_WritePin(OV7725_OE_GPIO_Port, OV7725_OE_Pin, GPIO_PIN_SET) : \
                              HAL_GPIO_WritePin(OV7725_OE_GPIO_Port, OV7725_OE_Pin, GPIO_PIN_RESET); \
                          }while(0)        	/* OE */

#define OV7725_RCLK(x)      x ? (OV7725_RCLK_GPIO_Port->BSRR = OV7725_RCLK_Pin) : (OV7725_RCLK_GPIO_Port->BRR = OV7725_RCLK_Pin)    /* RCLK */
//#define OV7725_RCLK(x)      HAL_GPIO_TogglePin(OV7725_RCLK_GPIO_PORT,OV7725_RCLK_GPIO_PIN);

#define OV7725_WEN(x)     do{ x ? \
                              HAL_GPIO_WritePin(OV7725_WEN_GPIO_Port, OV7725_WEN_Pin, GPIO_PIN_SET) : \
                              HAL_GPIO_WritePin(OV7725_WEN_GPIO_Port, OV7725_WEN_Pin, GPIO_PIN_RESET); \
                          }while(0)      	/* WEN */

/* C3M1 量产板 OV7725 D0~D7 映射在 PG1~PG8 */
#define OV7725_DATA         ((uint8_t)((GPIOG->IDR >> 1) & 0x00FFU))

/* U7 (SN74LVC1G125) 输出使能控制 (PD11 OE#): 拉低允许 U4(OV_WEN NAND HREF) 驱动 AL422B /WE */
#define FIFO_WE_BUF_ENABLE()   HAL_GPIO_WritePin(FIFO_OE_BUF_GPIO_Port, FIFO_OE_BUF_Pin, GPIO_PIN_RESET)
#define FIFO_WE_BUF_DISABLE()  HAL_GPIO_WritePin(FIFO_OE_BUF_GPIO_Port, FIFO_OE_BUF_Pin, GPIO_PIN_SET)


/* OV7725 ID */
#define OV7725_MID              0X7FA2      /* MID , 第一个MID*/
#define OV7725_MID1             0X7FFF      /* MID1, 第二个MID */
#define OV7725_PID              0X7721

/* OV7670的SCCB地址 */
#define OV7725_ADDR             0X42


uint8_t ov7725_RAW_init(void);                      /* OV7725 GRBG RAW initialization + MID/PID probe */

uint8_t ov7725_read_reg(uint16_t reg);              /* OV7725 read register */
uint8_t ov7725_write_reg(uint8_t reg, uint8_t data);/* OV7725 write register */

/* C3M1 手动快门 (16档)、ISO 增益与常驻 RAW 取景曝光控制
 * 时钟规格: XCLK=12MHz, COM4=0x41 (4x PLL=48MHz), CLKRC=0x81 (/4)
 *   -> F_internal = 12.0 MHz (严格 <= 12 MHz ADC 上限)
 *   -> PCLK = f_pixel = 6.0 MHz, 7,653 lines/s (784 tP/line), 15.0 fps VGA (510 lines/frame)
 * 全快门档 (1/8000..2s) 统一单一时钟，运行期零 CLKRC 切换。
 */
#define OV7725_LINES_PER_SEC        7653UL  /* Exact VGA line rate @COM4=0x41, CLKRC=0x81 (6MHz / 784) */
#define OV7725_ISO_COUNT            6U      /* 0:AUTO, 1:100, 2:200, 3:400, 4:800, 5:1600 */
#define OV7725_SHUTTER_COUNT        16U     /* 0..9: 1/8000..1/25 (DM_LN=0), 10..14: 1/8..2s, 15: AUTO */
#define OV7725_PREVIEW_SLOW_AEC     490U    /* ~1/15.6s (DM_LN=0, <=490 blanking invariant, full 15fps live view) */
#define OV7725_AUTO_MIN_AEC         1U      /* ~1/7653s @7,653 lines/s */
#define OV7725_AUTO_MAX_AEC         153U    /* 1/50s exact @7,653 lines/s (DM_LN=0) */
#define OV7725_MAX_FAST_LINES       15306UL /* 2.0s @7,653 lines/s (fits 16-bit AEC/DM_LN with zero CLKRC switch) */

uint8_t  ov7725_is_slow_shutter(uint8_t dial_pos);
uint8_t  ov7725_is_auto_shutter(uint8_t dial_pos);
uint16_t ov7725_apply_always_raw_preview(uint8_t dial_pos, uint8_t iso_idx, uint16_t auto_aec, uint8_t auto_gain);
void     ov7725_apply_raw_exposure(uint8_t dial_pos, uint8_t iso_idx, uint16_t auto_aec, uint8_t auto_gain);
uint32_t ov7725_apply_exact_lines(uint32_t fast_lines, uint8_t gain_reg, uint8_t *out_is_slow_clk);
void     ov7725_format_shutter_value(uint8_t dial_pos, uint16_t auto_aec, char *buf, uint8_t buf_len);
uint16_t ov7725_snap_iso(uint16_t gain_q4);
void     ov7725_format_iso_value(uint8_t iso_idx, uint16_t auto_gain_q4, char *buf, uint8_t buf_len);
const char *ov7725_shutter_label(uint8_t dial_pos);
const char *ov7725_iso_label(uint8_t iso_idx);
uint8_t  ov7725_iso_to_gain_reg(uint8_t iso_idx);
uint8_t  ov7725_gain_q4_to_reg(uint16_t gain_q4);
uint32_t ov7725_get_manual_aec_fast(uint8_t dial_pos);
uint16_t ov7725_get_iso_gain_q4(uint8_t iso_idx, uint16_t auto_gain_q4);
uint8_t  ov7725_get_active_gain_x(void);
uint16_t ov7725_get_active_aec_fast(void);
uint16_t ov7725_get_active_gain_q4(void);
void     ov7725_set_blc_target(uint8_t tgt_reg);
void     ov7725_set_sleep(uint8_t enable);

#endif





















