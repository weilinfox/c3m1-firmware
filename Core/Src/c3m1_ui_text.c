/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_ui_text.c
 * @brief       Zero-float, zero-heap UTF-8 mixed ASCII + 2-bit AA CJK text renderer.
 *              ASCII (0x20..0x7E) delegates to Bootloader's lcd_show_char();
 *              non-ASCII CJK/Kana streams a 4-level RGB565-blended bitmap directly to FSMC.
 */

#include "c3m1_ui_text.h"
#include "c3m1_cfg.h"
#define C3M1_UI_TEXT_IMPL_
#include "c3m1_cjk_font.h"
#include "../../BSP/LCD/lcd.h"

static uint32_t utf8_next_cp(const char **p)
{
    const uint8_t *s = (const uint8_t *)(*p);
    uint8_t c0 = s[0];
    if (c0 == 0U)
    {
        return 0UL;
    }
    if (c0 < 0x80U)
    {
        *p = (const char *)(s + 1);
        return (uint32_t)c0;
    }
    if ((c0 & 0xE0U) == 0xC0U && (s[1] & 0xC0U) == 0x80U)
    {
        uint32_t cp = (((uint32_t)(c0 & 0x1FU)) << 6) | (uint32_t)(s[1] & 0x3FU);
        *p = (const char *)(s + 2);
        return (cp >= 0x80UL) ? cp : (uint32_t)'?';
    }
    if ((c0 & 0xF0U) == 0xE0U && (s[1] & 0xC0U) == 0x80U && (s[2] & 0xC0U) == 0x80U)
    {
        uint32_t cp = (((uint32_t)(c0 & 0x0FU)) << 12) |
                      (((uint32_t)(s[1] & 0x3FU)) << 6) |
                      (uint32_t)(s[2] & 0x3FU);
        *p = (const char *)(s + 3);
        if (cp < 0x800UL || (cp >= 0xD800UL && cp <= 0xDFFFUL))
        {
            return (uint32_t)'?';
        }
        return cp;
    }
    if ((c0 & 0xF8U) == 0xF0U && (s[1] & 0xC0U) == 0x80U &&
        (s[2] & 0xC0U) == 0x80U && (s[3] & 0xC0U) == 0x80U)
    {
        uint32_t cp = (((uint32_t)(c0 & 0x07U)) << 18) |
                      (((uint32_t)(s[1] & 0x3FU)) << 12) |
                      (((uint32_t)(s[2] & 0x3FU)) << 6) |
                      (uint32_t)(s[3] & 0x3FU);
        *p = (const char *)(s + 4);
        if (cp < 0x10000UL || cp > 0x10FFFFUL)
        {
            return (uint32_t)'?';
        }
        return cp;
    }
    *p = (const char *)(s + 1);
    return (uint32_t)'?';
}

/* Pure integer 4-level RGB565 blend: level 0=bg, 1=1/3 fg, 2=2/3 fg, 3=fg */
static void build_aa4_palette(uint16_t bg, uint16_t fg, uint16_t pal[4])
{
    uint32_t br = (uint32_t)((bg >> 11) & 0x1FU);
    uint32_t bgc = (uint32_t)((bg >> 5) & 0x3FU);
    uint32_t bb = (uint32_t)(bg & 0x1FU);
    uint32_t fr = (uint32_t)((fg >> 11) & 0x1FU);
    uint32_t fgc = (uint32_t)((fg >> 5) & 0x3FU);
    uint32_t fb = (uint32_t)(fg & 0x1FU);

    pal[0] = bg;
    pal[1] = (uint16_t)((((br * 2UL + fr + 1UL) / 3UL) << 11) |
                        (((bgc * 2UL + fgc + 1UL) / 3UL) << 5) |
                        ((bb * 2UL + fb + 1UL) / 3UL));
    pal[2] = (uint16_t)((((br + fr * 2UL + 1UL) / 3UL) << 11) |
                        (((bgc + fgc * 2UL + 1UL) / 3UL) << 5) |
                        ((bb + fb * 2UL + 1UL) / 3UL));
    pal[3] = fg;
}

static uint8_t lang_to_variant(uint8_t lang)
{
    if (lang == C3M1_LANG_ZH_HK) return 1U;
    if (lang == C3M1_LANG_JA)    return 2U;
    return 0U; /* SC / shared */
}

static const uint8_t *find_glyph_16(uint32_t key)
{
    uint32_t lo = 0UL;
    uint32_t hi = C3M1_CJK16_COUNT;
    while (lo < hi)
    {
        uint32_t mid = lo + ((hi - lo) >> 1);
        uint32_t k   = s_cjk16_keys[mid];
        if (k == key) return s_cjk16_bits[mid];
        if (k < key)  lo = mid + 1UL;
        else          hi = mid;
    }
    return NULL;
}

static const uint8_t *find_glyph_12(uint32_t key)
{
    uint32_t lo = 0UL;
    uint32_t hi = C3M1_CJK12_COUNT;
    while (lo < hi)
    {
        uint32_t mid = lo + ((hi - lo) >> 1);
        uint32_t k   = s_cjk12_keys[mid];
        if (k == key) return s_cjk12_bits[mid];
        if (k < key)  lo = mid + 1UL;
        else          hi = mid;
    }
    return NULL;
}

static const uint8_t *lookup_cjk_glyph(uint32_t cp, uint8_t size, uint8_t lang)
{
    uint8_t var = lang_to_variant(lang);
    const uint8_t *bmp = NULL;
    if (size == 12U)
    {
        if (var != 0U)
        {
            bmp = find_glyph_12(((uint32_t)var << 24) | cp);
        }
        if (bmp == NULL)
        {
            bmp = find_glyph_12(cp);
        }
        return bmp;
    }
    if (var != 0U)
    {
        bmp = find_glyph_16(((uint32_t)var << 24) | cp);
    }
    if (bmp == NULL)
    {
        bmp = find_glyph_16(cp);
    }
    return bmp;
}

static void draw_cjk_2bpp(uint16_t x, uint16_t y, uint8_t size, const uint8_t *bmp, const uint16_t pal[4])
{
    if (x >= 320U || y >= 240U || (uint32_t)x + size > 320UL)
    {
        return;
    }
    uint16_t vis_h       = ((uint32_t)y + size > 240UL) ? (uint16_t)(240U - y) : (uint16_t)size;
    uint16_t total_bytes = (uint16_t)(vis_h * (uint16_t)(size >> 2));
    lcd_set_window(x, y, size, vis_h);
    lcd_write_ram_prepare();
    for (uint16_t i = 0U; i < total_bytes; i++)
    {
        uint8_t b = bmp[i];
        lcd_wr_pixel(pal[(b >> 6) & 3U]);
        lcd_wr_pixel(pal[(b >> 4) & 3U]);
        lcd_wr_pixel(pal[(b >> 2) & 3U]);
        lcd_wr_pixel(pal[b & 3U]);
    }
}

uint16_t ui_text_width(const char *utf8, uint8_t size)
{
    if (utf8 == NULL)
    {
        return 0U;
    }
    uint8_t ascii_w = (size == 12U) ? 6U : ((size == 24U) ? 12U : 8U);
    uint8_t cjk_w   = (size == 12U) ? 12U : 16U;
    uint16_t w = 0U;
    const char *p = utf8;
    while (*p != '\0')
    {
        uint32_t cp = utf8_next_cp(&p);
        w = (uint16_t)(w + ((cp < 0x80UL) ? ascii_w : cjk_w));
    }
    return w;
}

void ui_draw_text(uint16_t x, uint16_t y, uint16_t max_w, uint8_t size,
                  const char *utf8, uint16_t fg, uint16_t bg, uint8_t lang)
{
    if (utf8 == NULL || max_w == 0U || x >= 320U || y >= 240U)
    {
        return;
    }
    uint8_t ascii_w  = (size == 12U) ? 6U : ((size == 24U) ? 12U : 8U);
    uint8_t cjk_sz   = (size == 12U) ? 12U : 16U;
    uint8_t cjk_w    = cjk_sz;
    uint32_t x_end32 = (uint32_t)x + (uint32_t)max_w;
    uint16_t x_end   = (x_end32 > 320UL) ? 320U : (uint16_t)x_end32;

    uint16_t pal[4];
    uint8_t  pal_ready = 0U;
    uint16_t saved_bg  = g_back_color;
    g_back_color = bg;

    uint16_t cx = x;
    const char *p = utf8;
    while (*p != '\0')
    {
        uint32_t cp = utf8_next_cp(&p);
        if (cp < 0x80UL)
        {
            if ((uint32_t)cx + ascii_w > (uint32_t)x_end) break;
            if (cp >= 0x20UL && cp <= 0x7EUL)
            {
                lcd_show_char(cx, y, (char)cp, size, 0U, fg);
            }
            cx = (uint16_t)(cx + ascii_w);
        }
        else
        {
            if ((uint32_t)cx + cjk_w > (uint32_t)x_end) break;
            const uint8_t *bmp = lookup_cjk_glyph(cp, cjk_sz, lang);
            if (bmp != NULL)
            {
                if (!pal_ready)
                {
                    build_aa4_palette(bg, fg, pal);
                    pal_ready = 1U;
                }
                draw_cjk_2bpp(cx, y, cjk_sz, bmp, pal);
            }
            else
            {
                uint8_t fb_w = (uint8_t)(cjk_sz >> 1);
                lcd_show_char(cx, y, '?', cjk_sz, 0U, fg);
                lcd_show_char((uint16_t)(cx + fb_w), y, ' ', cjk_sz, 0U, fg);
            }
            cx = (uint16_t)(cx + cjk_w);
        }
    }
    g_back_color = saved_bg;
}

void ui_draw_text_right(uint16_t x_right, uint16_t y, uint16_t max_w, uint8_t size,
                        const char *utf8, uint16_t fg, uint16_t bg, uint8_t lang)
{
    uint16_t eff_w = (max_w > x_right) ? x_right : max_w;
    uint16_t tw    = ui_text_width(utf8, size);
    if (tw > eff_w) tw = eff_w;
    uint16_t x     = (uint16_t)(x_right - tw);
    ui_draw_text(x, y, tw, size, utf8, fg, bg, lang);
}

void ui_draw_text_center(uint16_t x0, uint16_t x1, uint16_t y, uint8_t size,
                         const char *utf8, uint16_t fg, uint16_t bg, uint8_t lang)
{
    uint16_t span = (x1 >= x0) ? (uint16_t)(x1 - x0 + 1U) : 0U;
    uint16_t tw   = ui_text_width(utf8, size);
    uint16_t x    = (tw < span) ? (uint16_t)(x0 + (span - tw) / 2U) : x0;
    ui_draw_text(x, y, span, size, utf8, fg, bg, lang);
}
