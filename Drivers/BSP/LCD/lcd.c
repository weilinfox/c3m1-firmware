/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        lcd.c
 * @brief       C3M1 2.0-inch IPS ST7789V3 8-bit 8080 FSMC LCD driver (320x240 landscape).
 */

#include "lcd.h"
#include "lcdfont.h"
#include "c3m1_log.h"
#include "../../SYSTEM/delay/delay.h"

/* ST7789V3 standard MIPI DCS / vendor command opcodes */
#define ST7789_CMD_RDDID        0x04U
#define ST7789_CMD_SLPIN        0x10U
#define ST7789_CMD_SLPOUT       0x11U
#define ST7789_CMD_INVOFF       0x20U
#define ST7789_CMD_INVON        0x21U
#define ST7789_CMD_DISPOFF      0x28U
#define ST7789_CMD_DISPON       0x29U
#define ST7789_CMD_CASET        0x2AU
#define ST7789_CMD_RASET        0x2BU
#define ST7789_CMD_RAMWR        0x2CU
#define ST7789_CMD_MADCTL       0x36U
#define ST7789_CMD_COLMOD       0x3AU

/* Landscape 320x240 orientation: MY=1, MX=0, MV=1 (0xA0) | RGB/BGR order */
#define ST7789_MADCTL_LANDSCAPE ((uint8_t)(0xA0U | LCD_ST7789_RGB_ORDER))

uint16_t g_back_color = BLACK;

static uint8_t lcd_read_bus_byte(void)
{
    for (volatile uint32_t d = 0U; d < 4U; d++)
    {
        __NOP();
    }
    return LCD->LCD_RAM;
}

static void lcd_send_cmd_bytes(uint8_t cmd, const uint8_t *params, uint8_t len)
{
    lcd_wr_regno(cmd);
    for (uint8_t i = 0U; i < len; i++)
    {
        lcd_wr_data(params[i]);
    }
}

void lcd_write_ram_prepare(void)
{
    LCD->LCD_REG = ST7789_CMD_RAMWR;
}

void lcd_sleep_enter(void)
{
    LCD_BL(0);
    lcd_wr_regno(ST7789_CMD_DISPOFF);
    lcd_clear(BLACK);                   /* Scrub viewfinder GRAM while panel & backlight are off */
    lcd_wr_regno(ST7789_CMD_SLPIN);
    delay_ms(5U);
}

void lcd_sleep_exit(void)
{
    lcd_wr_regno(ST7789_CMD_SLPOUT);
    delay_ms(120U);                     /* Datasheet minimum analog settle after SLPOUT */
    lcd_wr_regno(ST7789_CMD_DISPON);    /* Caller enables LCD_BL(1) after painting fresh frame */
}

void lcd_set_window(uint16_t sx, uint16_t sy, uint16_t width, uint16_t height)
{
    if (width == 0U || height == 0U || sx >= LCD_WIDTH || sy >= LCD_HEIGHT)
    {
        return;
    }

    uint32_t ex32 = (uint32_t)sx + (uint32_t)width - 1UL;
    uint32_t ey32 = (uint32_t)sy + (uint32_t)height - 1UL;
    uint16_t ex   = (ex32 >= LCD_WIDTH)  ? (uint16_t)(LCD_WIDTH  - 1U) : (uint16_t)ex32;
    uint16_t ey   = (ey32 >= LCD_HEIGHT) ? (uint16_t)(LCD_HEIGHT - 1U) : (uint16_t)ey32;

    lcd_wr_regno(ST7789_CMD_CASET);
    lcd_wr_data((uint8_t)(sx >> 8));
    lcd_wr_data((uint8_t)(sx & 0xFFU));
    lcd_wr_data((uint8_t)(ex >> 8));
    lcd_wr_data((uint8_t)(ex & 0xFFU));

    lcd_wr_regno(ST7789_CMD_RASET);
    lcd_wr_data((uint8_t)(sy >> 8));
    lcd_wr_data((uint8_t)(sy & 0xFFU));
    lcd_wr_data((uint8_t)(ey >> 8));
    lcd_wr_data((uint8_t)(ey & 0xFFU));
}

static void lcd_st7789v3_init_panel(void)
{
    /* ZJY200K-IF09 2.0" IPS ST7789V3 datasheet power, timing, and gamma parameters */
    static const uint8_t porch[]   = { 0x0CU, 0x0CU, 0x00U, 0x33U, 0x33U };
    static const uint8_t pwctrl1[] = { 0xA4U, 0xA1U };
    static const uint8_t pvgam[]   = {
        0xD0U, 0x08U, 0x0EU, 0x09U, 0x09U, 0x05U, 0x31U,
        0x33U, 0x48U, 0x17U, 0x14U, 0x15U, 0x31U, 0x34U
    };
    static const uint8_t nvgam[]   = {
        0xD0U, 0x08U, 0x0EU, 0x09U, 0x09U, 0x15U, 0x31U,
        0x33U, 0x48U, 0x17U, 0x14U, 0x15U, 0x31U, 0x34U
    };

    lcd_wr_regno(ST7789_CMD_SLPOUT);
    delay_ms(120U);

    lcd_wr_regno(ST7789_CMD_MADCTL);
    lcd_wr_data(ST7789_MADCTL_LANDSCAPE);

    lcd_wr_regno(ST7789_CMD_COLMOD);
    lcd_wr_data(0x55U);                 /* 16-bit RGB565 */

    lcd_send_cmd_bytes(0xB2U, porch, (uint8_t)sizeof(porch));
    lcd_wr_regno(0xB7U); lcd_wr_data(0x35U); /* Gate control */
    lcd_wr_regno(0xBBU); lcd_wr_data(0x32U); /* VCOM */
    lcd_wr_regno(0xC0U); lcd_wr_data(0x2CU); /* LCM control */
    lcd_wr_regno(0xC2U); lcd_wr_data(0x01U); /* VDV/VRH enable */
    lcd_wr_regno(0xC3U); lcd_wr_data(0x15U); /* VRH */
    lcd_wr_regno(0xC4U); lcd_wr_data(0x20U); /* VDV */
    lcd_wr_regno(0xC6U); lcd_wr_data(0x0FU); /* 60 Hz frame rate */
    lcd_send_cmd_bytes(0xD0U, pwctrl1, (uint8_t)sizeof(pwctrl1));
    lcd_send_cmd_bytes(0xE0U, pvgam, (uint8_t)sizeof(pvgam));
    lcd_send_cmd_bytes(0xE1U, nvgam, (uint8_t)sizeof(nvgam));

#if LCD_ST7789_INVERSION
    lcd_wr_regno(ST7789_CMD_INVON);
#else
    lcd_wr_regno(ST7789_CMD_INVOFF);
#endif

    lcd_wr_regno(ST7789_CMD_DISPON);
}

void lcd_init(void)
{
    uint16_t panel_id;

    /* Hardware reset pulse on PF5 (LCDRST) with backlight disabled */
    LCD_BL(0);
    LCD_RST(1);
    delay_ms(10U);
    LCD_RST(0);
    delay_ms(20U);
    LCD_RST(1);
    delay_ms(120U);

    /* Read controller ID (0x04 -> dummy, ID1, ID2, ID3) for bring-up diagnostics */
    lcd_wr_regno(ST7789_CMD_RDDID);
    (void)lcd_read_bus_byte();
    (void)lcd_read_bus_byte();
    panel_id  = (uint16_t)lcd_read_bus_byte() << 8;
    panel_id |= (uint16_t)lcd_read_bus_byte();
    C3M1_LOG("LCD RDDID: 0x%04X\r\n", panel_id);
    (void)panel_id;

    lcd_st7789v3_init_panel();
    lcd_clear(BLACK);
    LCD_BL(1);
}

void lcd_draw_point(uint16_t x, uint16_t y, uint16_t color)
{
    if (x >= LCD_WIDTH || y >= LCD_HEIGHT)
    {
        return;
    }
    lcd_set_window(x, y, 1U, 1U);
    lcd_write_ram_prepare();
    lcd_wr_pixel(color);
}

void lcd_clear(uint16_t color)
{
    uint32_t count = (uint32_t)LCD_WIDTH * (uint32_t)LCD_HEIGHT;
    uint8_t hi = (uint8_t)(color >> 8);
    uint8_t lo = (uint8_t)(color & 0xFFU);

    lcd_set_window(0U, 0U, LCD_WIDTH, LCD_HEIGHT);
    lcd_write_ram_prepare();
    while (count-- > 0UL)
    {
        LCD->LCD_RAM = hi;
        LCD->LCD_RAM = lo;
    }
}

void lcd_fill(uint16_t sx, uint16_t sy, uint16_t ex, uint16_t ey, uint16_t color)
{
    if (sx > ex || sy > ey || sx >= LCD_WIDTH || sy >= LCD_HEIGHT)
    {
        return;
    }
    if (ex >= LCD_WIDTH)  ex = (uint16_t)(LCD_WIDTH  - 1U);
    if (ey >= LCD_HEIGHT) ey = (uint16_t)(LCD_HEIGHT - 1U);

    uint16_t w = (uint16_t)(ex - sx + 1U);
    uint16_t h = (uint16_t)(ey - sy + 1U);
    uint32_t count = (uint32_t)w * (uint32_t)h;
    uint8_t hi = (uint8_t)(color >> 8);
    uint8_t lo = (uint8_t)(color & 0xFFU);

    lcd_set_window(sx, sy, w, h);
    lcd_write_ram_prepare();
    while (count-- > 0UL)
    {
        LCD->LCD_RAM = hi;
        LCD->LCD_RAM = lo;
    }
}

void lcd_draw_hline(uint16_t x, uint16_t y, uint16_t len, uint16_t color)
{
    if (len == 0U || x >= LCD_WIDTH || y >= LCD_HEIGHT)
    {
        return;
    }
    uint16_t max_len = (uint16_t)(LCD_WIDTH - x);
    if (len > max_len)
    {
        len = max_len;
    }
    lcd_fill(x, y, (uint16_t)(x + len - 1U), y, color);
}

void lcd_draw_line(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color)
{
    int32_t x   = (int32_t)x1;
    int32_t y   = (int32_t)y1;
    int32_t dx  = ((int32_t)x2 >= x) ? ((int32_t)x2 - x) : (x - (int32_t)x2);
    int32_t dy  = ((int32_t)y2 >= y) ? (y - (int32_t)y2) : ((int32_t)y2 - y);
    int32_t sx  = (x < (int32_t)x2) ? 1 : -1;
    int32_t sy  = (y < (int32_t)y2) ? 1 : -1;
    int32_t err = dx + dy;

    for (;;)
    {
        lcd_draw_point((uint16_t)x, (uint16_t)y, color);
        if (x == (int32_t)x2 && y == (int32_t)y2)
        {
            break;
        }
        int32_t e2 = 2 * err;
        if (e2 >= dy)
        {
            err += dy;
            x   += sx;
        }
        if (e2 <= dx)
        {
            err += dx;
            y   += sy;
        }
    }
}

void lcd_draw_rectangle(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color)
{
    if (x1 > x2) { uint16_t t = x1; x1 = x2; x2 = t; }
    if (y1 > y2) { uint16_t t = y1; y1 = y2; y2 = t; }

    lcd_fill(x1, y1, x2, y1, color);
    if (y2 > y1)
    {
        lcd_fill(x1, y2, x2, y2, color);
    }
    if (y2 > (uint16_t)(y1 + 1U))
    {
        lcd_fill(x1, (uint16_t)(y1 + 1U), x1, (uint16_t)(y2 - 1U), color);
        if (x2 > x1)
        {
            lcd_fill(x2, (uint16_t)(y1 + 1U), x2, (uint16_t)(y2 - 1U), color);
        }
    }
}

const uint8_t *lcd_get_font12(char chr)
{
    if (chr < ' ' || chr > '~')
    {
        chr = ' ';
    }
    return asc2_1206[(uint8_t)(chr - ' ')];
}

void lcd_show_char(uint16_t x, uint16_t y, char chr, uint8_t size, uint8_t mode, uint16_t color)
{
    const uint8_t *glyph;

    if (chr < ' ' || chr > '~' || x >= LCD_WIDTH || y >= LCD_HEIGHT)
    {
        return;
    }

    uint8_t idx = (uint8_t)(chr - ' ');
    switch (size)
    {
        case 12U: glyph = asc2_1206[idx]; break;
        case 16U: glyph = asc2_1608[idx]; break;
        case 24U: glyph = asc2_2412[idx]; break;
        default:  return;
    }

    uint16_t cw = (uint16_t)(size >> 1);
    uint16_t ch = size;
    if ((uint16_t)(x + cw) > LCD_WIDTH)  cw = (uint16_t)(LCD_WIDTH  - x);
    if ((uint16_t)(y + ch) > LCD_HEIGHT) ch = (uint16_t)(LCD_HEIGHT - y);
    uint8_t col_stride = (uint8_t)((size + 7U) >> 3);

    if (mode == 0U)
    {
        uint8_t fg_hi = (uint8_t)(color >> 8);
        uint8_t fg_lo = (uint8_t)(color & 0xFFU);
        uint8_t bg_hi = (uint8_t)(g_back_color >> 8);
        uint8_t bg_lo = (uint8_t)(g_back_color & 0xFFU);

        lcd_set_window(x, y, cw, ch);
        lcd_write_ram_prepare();
        for (uint16_t row = 0U; row < ch; row++)
        {
            uint8_t mask = (uint8_t)(0x80U >> (row & 7U));
            const uint8_t *col_ptr = glyph + (row >> 3);
            for (uint16_t col = 0U; col < cw; col++)
            {
                if (((*col_ptr) & mask) != 0U)
                {
                    LCD->LCD_RAM = fg_hi;
                    LCD->LCD_RAM = fg_lo;
                }
                else
                {
                    LCD->LCD_RAM = bg_hi;
                    LCD->LCD_RAM = bg_lo;
                }
                col_ptr += col_stride;
            }
        }
    }
    else
    {
        for (uint16_t col = 0U; col < cw; col++)
        {
            const uint8_t *col_ptr = glyph + (uint16_t)(col * col_stride);
            for (uint16_t row = 0U; row < ch; row++)
            {
                if ((col_ptr[row >> 3] & (uint8_t)(0x80U >> (row & 7U))) != 0U)
                {
                    lcd_draw_point((uint16_t)(x + col), (uint16_t)(y + row), color);
                }
            }
        }
    }
}

void lcd_show_string(uint16_t x, uint16_t y, uint16_t width, uint16_t height,
                     uint8_t size, const char *p, uint16_t color)
{
    uint16_t cx   = x;
    uint16_t cy   = y;
    uint16_t xmax = (uint16_t)(x + width);
    uint16_t ymax = (uint16_t)(y + height);
    uint16_t step = (uint16_t)(size >> 1);

    if (p == NULL || step == 0U)
    {
        return;
    }

    while (*p >= ' ' && *p <= '~')
    {
        if ((uint16_t)(cx + step) > xmax)
        {
            cx  = x;
            cy = (uint16_t)(cy + size);
        }
        if ((uint16_t)(cy + size) > ymax)
        {
            break;
        }
        lcd_show_char(cx, cy, *p, size, 0U, color);
        cx = (uint16_t)(cx + step);
        p++;
    }
}
