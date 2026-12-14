/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        lcd.h
 * @brief       C3M1 2.0-inch IPS ST7789V3 8-bit 8080 FSMC LCD driver (320x240 landscape).
 */

#ifndef C3M1_LCD_H_
#define C3M1_LCD_H_

#include <stdint.h>
#include "main.h"

/* Display geometry (fixed landscape 320x240) */
#define LCD_WIDTH               320U
#define LCD_HEIGHT              240U

/*
 * 8-bit 8080 bus mapped to FSMC Bank1 NE1 with A10 connected to LCD_DC (RS):
 *   0x600003FF (A10 = 0): command register
 *   0x60000400 (A10 = 1): data / GRAM register
 */
#define LCD_FSMC_CMD_ADDR       0x600003FFUL
#define LCD_FSMC_DATA_ADDR      0x60000400UL

typedef struct
{
    volatile uint8_t LCD_REG;
    volatile uint8_t LCD_RAM;
} LCD_TypeDef;

#define LCD                     ((LCD_TypeDef *)LCD_FSMC_CMD_ADDR)

/* ST7789V3 panel configuration (ZJY200K-IF09 2.0" IPS) */
#define LCD_ST7789_INVERSION    1U      /* 1: INVON (0x21) for IPS panel, 0: INVOFF (0x20) */
#define LCD_ST7789_RGB_ORDER    0x00U   /* 0x00: RGB, 0x08: BGR */

/* Backlight (PF4 LCDEN, active HIGH) and hardware reset (PF5 LCDRST, active LOW) */
#define LCD_BL(x)       HAL_GPIO_WritePin(LCD_BL_GPIO_Port, LCD_BL_Pin, \
                                          (x) ? GPIO_PIN_SET : GPIO_PIN_RESET)
#define LCD_RST(x)      HAL_GPIO_WritePin(LCD_RST_GPIO_Port, LCD_RST_Pin, \
                                          (x) ? GPIO_PIN_SET : GPIO_PIN_RESET)

extern uint16_t g_back_color;

/* RGB565 palette constants */
#define WHITE           0xFFFFU
#define BLACK           0x0000U
#define RED             0xF800U
#define GREEN           0x07E0U
#define BLUE            0x001FU
#define MAGENTA         0xF81FU
#define YELLOW          0xFFE0U
#define CYAN            0x07FFU
#define GRAY            0x8430U
#define DARKBLUE        0x01CFU
#define LIGHTBLUE       0x7D7CU
#define ORANGE          0xFD20U

/* Low-level 8-bit FSMC bus inline helpers */
static inline void lcd_wr_regno(uint8_t cmd)
{
    LCD->LCD_REG = cmd;
}

static inline void lcd_wr_data(uint8_t val)
{
    LCD->LCD_RAM = val;
}

static inline void lcd_wr_pixel(uint16_t color)
{
    LCD->LCD_RAM = (uint8_t)(color >> 8);
    LCD->LCD_RAM = (uint8_t)(color & 0xFFU);
}

/* Switch ST7789V3 COLMOD between 18-bit RGB666 (0x66) and 16-bit RGB565 (0x55) */
static inline void lcd_set_rgb666(uint8_t enable)
{
    lcd_wr_regno(0x3AU);
    lcd_wr_data(enable ? 0x66U : 0x55U);
}

static inline void lcd_wr_rgb666(uint8_t r8, uint8_t g8, uint8_t b8)
{
    LCD->LCD_RAM = (uint8_t)(r8 & 0xFCU);
    LCD->LCD_RAM = (uint8_t)(g8 & 0xFCU);
    LCD->LCD_RAM = (uint8_t)(b8 & 0xFCU);
}

void lcd_init(void);
void lcd_sleep_enter(void);
void lcd_sleep_exit(void);

void lcd_write_ram_prepare(void);
void lcd_set_window(uint16_t sx, uint16_t sy, uint16_t width, uint16_t height);
void lcd_draw_point(uint16_t x, uint16_t y, uint16_t color);
void lcd_clear(uint16_t color);
void lcd_fill(uint16_t sx, uint16_t sy, uint16_t ex, uint16_t ey, uint16_t color);
void lcd_draw_hline(uint16_t x, uint16_t y, uint16_t len, uint16_t color);
void lcd_draw_line(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color);
void lcd_draw_rectangle(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color);

void lcd_show_char(uint16_t x, uint16_t y, char chr, uint8_t size, uint8_t mode, uint16_t color);
const uint8_t *lcd_get_font12(char chr);
void lcd_show_string(uint16_t x, uint16_t y, uint16_t width, uint16_t height,
                     uint8_t size, const char *p, uint16_t color);

#endif /* C3M1_LCD_H_ */
