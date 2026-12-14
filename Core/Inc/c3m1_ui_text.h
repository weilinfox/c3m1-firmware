/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_ui_text.h
 * @brief       UTF-8 mixed ASCII + 2-bit anti-aliased CJK (16x16 / 12x12) text renderer for ST7789V3.
 */

#ifndef C3M1_UI_TEXT_H_
#define C3M1_UI_TEXT_H_

#include <stdint.h>

uint16_t ui_text_width(const char *utf8, uint8_t size);
void     ui_draw_text(uint16_t x, uint16_t y, uint16_t max_w, uint8_t size,
                      const char *utf8, uint16_t fg, uint16_t bg, uint8_t lang);
void     ui_draw_text_right(uint16_t x_right, uint16_t y, uint16_t max_w, uint8_t size,
                            const char *utf8, uint16_t fg, uint16_t bg, uint8_t lang);
void     ui_draw_text_center(uint16_t x0, uint16_t x1, uint16_t y, uint8_t size,
                             const char *utf8, uint16_t fg, uint16_t bg, uint8_t lang);

#endif /* C3M1_UI_TEXT_H_ */
