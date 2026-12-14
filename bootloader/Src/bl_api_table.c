/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        bl_api_table.c
 * @brief       Read-only Bootloader Service Jump Table placed at fixed address 0x08000200 (.bl_api_table).
 */

#include "c3m1_bl_api.h"
#include "c3m1_rtt.h"
#include "bl_rtt.h"
#include "fw_version.h"
#include "main.h"
#include "sdio.h"
#include "fatfs.h"
#include "../../BSP/LCD/lcd.h"
#include "../../BSP/STMFLASH/stmflash.h"
#include "../../SYSTEM/delay/delay.h"

void bl_set_fattime_cb(c3m1_fattime_cb_t cb);

static void bl_systick_isr(void)
{
    HAL_IncTick();
}

static uint32_t bl_get_tick(void)
{
    return HAL_GetTick();
}

static void bl_delay_ms(uint32_t ms)
{
    HAL_Delay(ms);
}

static void bl_set_sysclk_hz(uint32_t hclk_hz)
{
    SystemCoreClock = hclk_hz;
    if (hclk_hz >= 1000000UL)
    {
        delay_init((uint16_t)(hclk_hz / 1000000UL));
    }
}

static void bl_sdio_dma_irq(void)
{
    HAL_DMA_IRQHandler(&hdma_sdio);
}

static uint8_t bl_sd_get_status(void)
{
    return sd_get_status();
}

static uint32_t bl_sd_get_total_mb(void)
{
    return sd_get_total_mb();
}

static void bl_lcd_show_char_bg(uint16_t x, uint16_t y, char chr, uint8_t size,
                                uint8_t mode, uint16_t color, uint16_t bg_color)
{
    g_back_color = bg_color;
    lcd_show_char(x, y, chr, size, mode, color);
}

static void bl_lcd_show_string_bg(uint16_t x, uint16_t y, uint16_t width, uint16_t height,
                                  uint8_t size, const char *p, uint16_t color, uint16_t bg_color)
{
    g_back_color = bg_color;
    lcd_show_string(x, y, width, height, size, p, color);
}

uint32_t __attribute__((optimize("O2"))) bl_crc32_update(uint32_t crc, const uint8_t *buf, uint32_t len)
{
    static const uint32_t s_crc32_nib[16] = {
        0x00000000UL, 0x1DB71064UL, 0x3B6E20C8UL, 0x26D930ACUL,
        0x76DC4190UL, 0x6B6B51F4UL, 0x4DB26158UL, 0x5005713CUL,
        0xEDB88320UL, 0xF00F9344UL, 0xD6D6A3E8UL, 0xCB61B38CUL,
        0x9B64C2B0UL, 0x86D3D2D4UL, 0xA00AE278UL, 0xBDBDF21CUL,
    };
    crc = ~crc;
    for (uint32_t i = 0UL; i < len; i++)
    {
        crc ^= (uint32_t)buf[i];
        crc = (crc >> 4) ^ s_crc32_nib[crc & 0x0FUL];
        crc = (crc >> 4) ^ s_crc32_nib[crc & 0x0FUL];
    }
    return ~crc;
}

__attribute__((section(".bl_api_table"), used))
const c3m1_bl_api_t g_c3m1_bl_api = {
    .magic                    = C3M1_BL_API_MAGIC,
    .abi_major                = C3M1_BL_ABI_MAJOR,
    .abi_minor                = C3M1_BL_ABI_MINOR,
    .table_size               = (uint32_t)sizeof(c3m1_bl_api_t),
    .bl_version               = FW_VERSION_STR,
    .sz_fatfs                 = (uint32_t)sizeof(FATFS),
    .sz_fil                   = (uint32_t)sizeof(FIL),
    .sz_dir                   = (uint32_t)sizeof(DIR),
    .sz_filinfo               = (uint32_t)sizeof(FILINFO),

    .systick_isr              = bl_systick_isr,
    .get_tick                 = bl_get_tick,
    .delay_ms                 = bl_delay_ms,
    .set_sysclk_hz            = bl_set_sysclk_hz,
    .sdio_irq                 = sdio_irq_handler,
    .sdio_dma_irq             = bl_sdio_dma_irq,

    .sd_init                  = MX_SDIO_SD_Init,
    .sd_deinit                = MX_SDIO_SD_DeInit,
    .sd_is_present            = sd_card_is_present,
    .sd_get_status            = bl_sd_get_status,
    .sd_get_total_mb          = bl_sd_get_total_mb,
    .sd_get_active_clkdiv     = sdio_get_active_clkdiv,
    .sd_get_last_error        = sdio_get_last_error,

    .fatfs_init               = MX_FATFS_Init,
    .set_fattime_cb           = bl_set_fattime_cb,
    .f_mount                  = f_mount,
    .f_open                   = f_open,
    .f_close                  = f_close,
    .f_read                   = f_read,
    .f_write                  = f_write,
    .f_lseek                  = f_lseek,
    .f_opendir                = f_opendir,
    .f_closedir               = f_closedir,
    .f_readdir                = f_readdir,
    .f_mkdir                  = f_mkdir,
    .f_unlink                 = f_unlink,
    .f_stat                   = f_stat,
    .f_rename                 = f_rename,
    .f_getfree                = f_getfree,
    .f_mkfs                   = f_mkfs,

    .flash_read_halfword      = stmflash_read_halfword,
    .flash_counter_detect_mode = stmflash_counter_detect_mode,
    .flash_counter_load       = stmflash_counter_load,
    .flash_counter_save       = stmflash_counter_save,
    .flash_counter_set_mode   = stmflash_counter_set_mode,

    .lcd_init                 = lcd_init,
    .lcd_sleep_enter          = lcd_sleep_enter,
    .lcd_sleep_exit           = lcd_sleep_exit,
    .lcd_write_ram_prepare    = lcd_write_ram_prepare,
    .lcd_set_window           = lcd_set_window,
    .lcd_draw_point           = lcd_draw_point,
    .lcd_clear                = lcd_clear,
    .lcd_fill                 = lcd_fill,
    .lcd_draw_hline           = lcd_draw_hline,
    .lcd_draw_line            = lcd_draw_line,
    .lcd_draw_rectangle       = lcd_draw_rectangle,
    .lcd_show_char_bg         = bl_lcd_show_char_bg,
    .lcd_show_string_bg       = bl_lcd_show_string_bg,
    .lcd_get_font12           = lcd_get_font12,
    .crc32_update             = bl_crc32_update,

    .rtt_init                 = c3m1_rtt_init,
    .rtt_has_data             = c3m1_rtt_has_data,
    .rtt_read                 = c3m1_rtt_read,
    .rtt_flush_rx             = c3m1_rtt_flush_rx,
    .rtt_write_nonblock       = c3m1_rtt_write_nonblock,
    .rtt_write_blocking       = c3m1_rtt_write_blocking,
    .rtt_cmd_ls               = bl_rtt_cmd_ls,
    .rtt_cmd_get              = bl_rtt_cmd_get,
    .rtt_cmd_put              = bl_rtt_cmd_put,
};
