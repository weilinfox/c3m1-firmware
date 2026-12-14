/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        bl_shim.c
 * @brief       App-side thin proxy layer routing FatFs, SDIO, stmflash, LCD, and HAL tick
 *              through Bootloader's fixed C3BL service table at 0x08000200.
 */

#include "c3m1_bl_api.h"
#include "c3m1_clock.h"
#include "c3m1_rtt.h"
#include "main.h"
#include "sdio.h"
#include "fsmc.h"
#include "fatfs.h"
#include "../../BSP/LCD/lcd.h"
#include "../../BSP/STMFLASH/stmflash.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* App-local LCD background color passed to Bootloader's text renderers */
uint16_t g_back_color  = BLACK;

static uint32_t app_fattime_trampoline(void)
{
    return (uint32_t)c3m1_clock_get_fattime();
}

/* Verify Bootloader C3BL service table ABI & FatFs struct sizes before any C3BL/SysTick call */
void c3m1_app_check_bl_abi(void)
{
    const c3m1_bl_api_t *bl = C3M1_BL;
    if (bl->magic != C3M1_BL_API_MAGIC ||
        bl->abi_major != C3M1_BL_ABI_MAJOR ||
        bl->abi_minor < C3M1_BL_ABI_MINOR ||
        bl->table_size < sizeof(c3m1_bl_api_t) ||
        bl->sz_fatfs != sizeof(FATFS) ||
        bl->sz_fil != sizeof(FIL) ||
        bl->sz_dir != sizeof(DIR) ||
        bl->sz_filinfo != sizeof(FILINFO))
    {
        /* Fatal ABI mismatch before HAL_Init: enable LED1 (PD9) directly and halt safely */
        __disable_irq();
        RCC->APB2ENR |= RCC_APB2ENR_IOPDEN;
        GPIOD->CRH = (GPIOD->CRH & ~(0xFUL << 4U)) | (0x2UL << 4U);
        while (1)
        {
            GPIOD->ODR ^= LED1_Pin;
            for (volatile uint32_t d = 0UL; d < 200000UL; d++) { __NOP(); }
        }
    }
}

void c3m1_app_init_bl_bridge(void)
{
    c3m1_app_check_bl_abi();
    const c3m1_bl_api_t *bl = C3M1_BL;
    bl->set_sysclk_hz(SystemCoreClock);
    bl->set_fattime_cb(app_fattime_trampoline);
}

void c3m1_app_sync_bl_clock(uint32_t hclk_hz)
{
    C3M1_BL->set_sysclk_hz(hclk_hz);
}

void __attribute__((noreturn)) c3m1_app_reboot_to_sd_update(void)
{
    C3M1_BL->sd_deinit();
    c3m1_bl_mbox_write(C3M1_MBOX_CMD_UPDATE, 0UL);
    __DSB();
    NVIC_SystemReset();
    while (1) {}
}

/* ---------------- Override weak STM32 HAL Tick to share Bootloader's single uwTick ---------------- */
void HAL_IncTick(void)
{
    C3M1_BL->systick_isr();
}

uint32_t HAL_GetTick(void)
{
    return C3M1_BL->get_tick();
}

void HAL_Delay(uint32_t Delay)
{
    C3M1_BL->delay_ms(Delay);
}

/* ---------------- SDIO / SD Card Shims ---------------- */
uint8_t MX_SDIO_SD_Init(void)             { return C3M1_BL->sd_init(); }
void    MX_SDIO_SD_DeInit(void)           { C3M1_BL->sd_deinit(); }
void    sdio_irq_handler(void)            { C3M1_BL->sdio_irq(); }
uint8_t sd_card_is_present(void)          { return C3M1_BL->sd_is_present(); }
uint8_t sd_get_status(void)               { return C3M1_BL->sd_get_status(); }
uint32_t sd_get_total_mb(void)            { return C3M1_BL->sd_get_total_mb(); }
uint32_t sdio_get_active_clkdiv(void)     { return C3M1_BL->sd_get_active_clkdiv(); }
uint32_t sdio_get_last_error(void)        { return C3M1_BL->sd_get_last_error(); }

/* ---------------- FatFs R0.15a Shims ---------------- */
void MX_FATFS_Init(void)                  { C3M1_BL->fatfs_init(); }
FRESULT f_mount(FATFS *fs, const TCHAR *path, BYTE opt)
    { return C3M1_BL->f_mount(fs, path, opt); }
FRESULT f_open(FIL *fp, const TCHAR *path, BYTE mode)
    { return C3M1_BL->f_open(fp, path, mode); }
FRESULT f_close(FIL *fp)
    { return C3M1_BL->f_close(fp); }
FRESULT f_read(FIL *fp, void *buff, UINT btr, UINT *br)
    { return C3M1_BL->f_read(fp, buff, btr, br); }
FRESULT f_write(FIL *fp, const void *buff, UINT btw, UINT *bw)
    { return C3M1_BL->f_write(fp, buff, btw, bw); }
FRESULT f_lseek(FIL *fp, FSIZE_t ofs)
    { return C3M1_BL->f_lseek(fp, ofs); }
FRESULT f_opendir(DIR *dp, const TCHAR *path)
    { return C3M1_BL->f_opendir(dp, path); }
FRESULT f_closedir(DIR *dp)
    { return C3M1_BL->f_closedir(dp); }
FRESULT f_readdir(DIR *dp, FILINFO *fno)
    { return C3M1_BL->f_readdir(dp, fno); }
FRESULT f_mkdir(const TCHAR *path)
    { return C3M1_BL->f_mkdir(path); }
FRESULT f_unlink(const TCHAR *path)
    { return C3M1_BL->f_unlink(path); }
FRESULT f_stat(const TCHAR *path, FILINFO *fno)
    { return C3M1_BL->f_stat(path, fno); }
FRESULT f_rename(const TCHAR *path_old, const TCHAR *path_new)
    { return C3M1_BL->f_rename(path_old, path_new); }
FRESULT f_getfree(const TCHAR *path, DWORD *nclst, FATFS **fatfs)
    { return C3M1_BL->f_getfree(path, nclst, fatfs); }
FRESULT f_mkfs(const TCHAR *path, const MKFS_PARM *opt, void *work, UINT len)
    { return C3M1_BL->f_mkfs(path, opt, work, len); }

/* ---------------- Internal Flash / ShutterCount Shims ---------------- */
uint16_t stmflash_read_halfword(uint32_t faddr)
    { return C3M1_BL->flash_read_halfword(faddr); }
uint8_t stmflash_counter_detect_mode(uint32_t page_addr)
    { return C3M1_BL->flash_counter_detect_mode(page_addr); }
uint8_t stmflash_counter_load(uint32_t page_addr, uint16_t *out_val,
                              uint8_t *out_mode, uint16_t *out_slots_used)
    { return C3M1_BL->flash_counter_load(page_addr, out_val, out_mode, out_slots_used); }
uint8_t stmflash_counter_save(uint32_t page_addr, uint16_t val)
    { return C3M1_BL->flash_counter_save(page_addr, val); }
uint8_t stmflash_counter_set_mode(uint32_t page_addr, uint8_t target_mode, uint16_t cur_val)
    { return C3M1_BL->flash_counter_set_mode(page_addr, target_mode, cur_val); }

/* ---------------- LCD / FSMC Shims ---------------- */
void lcd_init(void)                               { C3M1_BL->lcd_init(); }
void lcd_sleep_enter(void)                        { C3M1_BL->lcd_sleep_enter(); }
void lcd_sleep_exit(void)                         { C3M1_BL->lcd_sleep_exit(); }
void lcd_write_ram_prepare(void)                  { C3M1_BL->lcd_write_ram_prepare(); }
void lcd_set_window(uint16_t sx, uint16_t sy, uint16_t width, uint16_t height)
    { C3M1_BL->lcd_set_window(sx, sy, width, height); }
void lcd_draw_point(uint16_t x, uint16_t y, uint16_t color)
    { C3M1_BL->lcd_draw_point(x, y, color); }
void lcd_clear(uint16_t color)                    { C3M1_BL->lcd_clear(color); }
void lcd_fill(uint16_t sx, uint16_t sy, uint16_t ex, uint16_t ey, uint16_t color)
    { C3M1_BL->lcd_fill(sx, sy, ex, ey, color); }
void lcd_draw_hline(uint16_t x, uint16_t y, uint16_t len, uint16_t color)
    { C3M1_BL->lcd_draw_hline(x, y, len, color); }
void lcd_draw_line(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color)
    { C3M1_BL->lcd_draw_line(x1, y1, x2, y2, color); }
void lcd_draw_rectangle(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color)
    { C3M1_BL->lcd_draw_rectangle(x1, y1, x2, y2, color); }
void lcd_show_char(uint16_t x, uint16_t y, char chr, uint8_t size, uint8_t mode, uint16_t color)
    { C3M1_BL->lcd_show_char_bg(x, y, chr, size, mode, color, g_back_color); }
void lcd_show_string(uint16_t x, uint16_t y, uint16_t width, uint16_t height,
                     uint8_t size, const char *p, uint16_t color)
    { C3M1_BL->lcd_show_string_bg(x, y, width, height, size, p, color, g_back_color); }
const uint8_t *lcd_get_font12(char chr)
    { return C3M1_BL->lcd_get_font12(chr); }

/* ---------------- Shared SEGGER RTT Transport Shims (single _SEGGER_RTT in BL_RAM) ---------------- */
void     c3m1_rtt_init(void)     { C3M1_BL->rtt_init(); }
uint8_t  c3m1_rtt_has_data(void) { return C3M1_BL->rtt_has_data(); }
uint32_t c3m1_rtt_read(void *dst, uint32_t max_len)
    { return C3M1_BL->rtt_read(dst, max_len); }
void     c3m1_rtt_flush_rx(void) { C3M1_BL->rtt_flush_rx(); }
uint32_t c3m1_rtt_write_nonblock(const void *data, uint32_t len)
    { return C3M1_BL->rtt_write_nonblock(data, len); }
uint8_t  c3m1_rtt_write_blocking(const void *data, uint32_t len, uint32_t timeout_ms)
    { return C3M1_BL->rtt_write_blocking(data, len, timeout_ms); }

void c3m1_rtt_printf_nonblock(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0)
    {
        uint32_t len = (uint32_t)n;
        if (len >= sizeof(buf))
        {
            len = (uint32_t)(sizeof(buf) - 1U);
            size_t flen = strlen(fmt);
            if (flen > 0U && fmt[flen - 1U] == '\n') buf[len - 1U] = '\n';
        }
        (void)C3M1_BL->rtt_write_nonblock(buf, len);
    }
}

uint8_t c3m1_rtt_printf_blocking(uint32_t timeout_ms, const char *fmt, ...)
{
    char buf[300];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return 1U;
    uint32_t len = (uint32_t)n;
    if (len >= sizeof(buf))
    {
        len = (uint32_t)(sizeof(buf) - 1U);
        size_t flen = strlen(fmt);
        if (flen > 0U && fmt[flen - 1U] == '\n') buf[len - 1U] = '\n';
    }
    return C3M1_BL->rtt_write_blocking(buf, len, timeout_ms);
}
