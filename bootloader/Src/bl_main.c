/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        bl_main.c
 * @brief       C3M1 Bootloader entry: fast App CRC-32 boot (~15ms), 4X rescue mode,
 *              menu-triggered SD firmware upgrade UI, and clean jump to 0x08010000.
 *
 * Zero libc_nano stdio (no snprintf/printf) -> 0 B newlib persistent RAM in BL_RAM.
 */

#include "main.h"
#include "adc.h"
#include "fsmc.h"
#include "gpio.h"
#include "sdio.h"
#include "fatfs.h"
#include "fw_version.h"
#include "c3m1_bl_api.h"
#include "c3m1_rtt.h"
#include "bl_update.h"
#include "bl_rtt.h"
#include "../../BSP/LCD/lcd.h"
#include "../../SYSTEM/delay/delay.h"

#define BL_COL_HDR_BG   0x10A4U /* Deep navy header */
#define BL_COL_BAR_BG   0x2104U /* Dark charcoal progress bar track */

static uint8_t s_lcd_ready = 0U;
static uint8_t s_rtt_ready = 0U;

void Error_Handler(void)
{
    __disable_irq();
    while (1) {}
}

static void bl_system_clock_config(void)
{
    RCC_OscInitTypeDef osc = {0};
    RCC_ClkInitTypeDef clk = {0};

    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    osc.HSEState       = RCC_HSE_ON;
    osc.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
    osc.HSIState       = RCC_HSI_ON;
    osc.PLL.PLLState   = RCC_PLL_ON;
    osc.PLL.PLLSource  = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLMUL     = RCC_PLL_MUL9; /* 8 MHz HSE x 9 = 72 MHz */
    if (HAL_RCC_OscConfig(&osc) != HAL_OK)
    {
        Error_Handler();
    }

    clk.ClockType      = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                         RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider  = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV2;
    clk.APB2CLKDivider = RCC_HCLK_DIV1;
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_2) != HAL_OK)
    {
        Error_Handler();
    }
}

static void bl_fmt_mv(char *out, uint16_t mv)
{
    uint16_t v  = mv / 1000U;
    uint16_t d1 = (mv / 100U) % 10U;
    uint16_t d2 = (mv / 10U)  % 10U;
    out[0] = (char)('0' + (v % 10U));
    out[1] = '.';
    out[2] = (char)('0' + d1);
    out[3] = (char)('0' + d2);
    out[4] = 'V';
    out[5] = '\0';
}

static void bl_fmt_pct(char *out, uint8_t pct)
{
    if (pct > 100U) pct = 100U;
    if (pct == 100U)
    {
        out[0] = '1'; out[1] = '0'; out[2] = '0'; out[3] = '%'; out[4] = '\0';
    }
    else if (pct >= 10U)
    {
        out[0] = ' '; out[1] = (char)('0' + pct / 10U); out[2] = (char)('0' + pct % 10U);
        out[3] = '%'; out[4] = '\0';
    }
    else
    {
        out[0] = ' '; out[1] = ' '; out[2] = (char)('0' + pct);
        out[3] = '%'; out[4] = '\0';
    }
}

static void bl_ensure_lcd(void)
{
    if (!s_lcd_ready)
    {
        MX_FSMC_Init();
        lcd_init();
        lcd_clear(BLACK);
        LCD_BL(1);
        s_lcd_ready = 1U;
    }
}

static void bl_draw_header(const char *mode_txt)
{
    bl_ensure_lcd();
    lcd_fill(0, 0, 319, 27, BL_COL_HDR_BG);
    g_back_color = BL_COL_HDR_BG;
    lcd_show_string(10, 6, 220, 16, 16, "C3M1 BOOTLOADER", WHITE);
    lcd_show_string(232, 8, 80, 12, 12, FW_VERSION_STR, CYAN);
    lcd_fill(0, 28, 319, 239, BLACK);
    g_back_color = BLACK;
    lcd_show_string(12, 38, 296, 16, 16, mode_txt, YELLOW);
}

static void bl_draw_progress(const char *stage, uint8_t pct)
{
    char pct_buf[8];
    bl_fmt_pct(pct_buf, pct);

    g_back_color = BLACK;
    lcd_fill(12, 126, 307, 151, BLACK);
    lcd_fill(12, 175, 307, 176, BLACK);
    lcd_show_string(12, 128, 240, 16, 16, stage, WHITE);
    lcd_show_string(264, 128, 44, 16, 16, pct_buf, CYAN);

    lcd_draw_rectangle(12, 152, 307, 174, GRAY);
    uint16_t inner_w = 294U;
    uint16_t fill_w  = (uint16_t)(((uint32_t)inner_w * pct) / 100UL);
    if (fill_w > 0U)
    {
        lcd_fill(13, 153, (uint16_t)(12U + fill_w), 173, GREEN);
    }
    if (fill_w < inner_w)
    {
        lcd_fill((uint16_t)(13U + fill_w), 153, 306, 173, BL_COL_BAR_BG);
    }
}

static void bl_draw_status_screen(const char *reason, uint16_t bat_mv,
                                  uint8_t app_valid, const c3m1_app_hdr_t *app_hdr,
                                  const char *msg, uint16_t msg_col)
{
    char bat_str[8];
    bl_fmt_mv(bat_str, bat_mv);

    bl_draw_header(reason);
    g_back_color = BLACK;

    lcd_show_string(12, 64, 80, 16, 16, "BATTERY :", GRAY);
    uint8_t bat_ok = (bat_mv < 2000U || bat_mv >= C3M1_FW_MIN_BAT_MV) ? 1U : 0U;
    lcd_show_string(98, 64, 80, 16, 16, (bat_mv < 2000U) ? "USB/SWD" : bat_str, bat_ok ? GREEN : RED);

    lcd_show_string(12, 86, 80, 16, 16, "SD CARD :", GRAY);
    lcd_show_string(98, 86, 140, 16, 16, sd_card_is_present() ? "INSERTED" : "NO CARD",
                    sd_card_is_present() ? GREEN : RED);

    lcd_show_string(12, 108, 80, 16, 16, "APP FW  :", GRAY);
    if (app_valid && app_hdr != NULL)
    {
        char ver_buf[16];
        char hash_buf[16];
        for (uint32_t i = 0U; i < 15U; i++)
        {
            ver_buf[i]  = app_hdr->fw_version[i];
            hash_buf[i] = app_hdr->git_hash[i];
        }
        ver_buf[15]  = '\0';
        hash_buf[15] = '\0';
        lcd_show_string(98, 108, 100, 16, 16, ver_buf, GREEN);
        lcd_show_string(206, 110, 96, 12, 12, hash_buf, GRAY);
    }
    else
    {
        lcd_show_string(98, 108, 180, 16, 16, "INVALID / MISSING", RED);
    }

    lcd_draw_hline(12, 134, 296, GRAY);
    lcd_show_string(12, 144, 296, 16, 16, msg, msg_col);
    lcd_show_string(12, 164, 296, 12, 12, "PATH: /CAYE_FW/c3m1_app.c3fw", GRAY);
    lcd_show_string(12, 179, 296, 12, 12, "SWD RTT: READY (c3m1_swd.py)", GREEN);

    lcd_draw_hline(12, 196, 296, GRAY);
    lcd_show_string(12, 204, 296, 12, 12, "[SHOT] SCAN & FLASH FROM SD", CYAN);
    if (app_valid)
    {
        lcd_show_string(12, 220, 296, 12, 12, "[ASA]  BOOT EXISTING APP", WHITE);
    }
    else
    {
        lcd_show_string(12, 220, 296, 12, 12, "APP INVALID - SD OR SWD RTT TO RECOVER", YELLOW);
    }
}

static uint8_t bl_is_key_low(GPIO_TypeDef *port, uint16_t pin)
{
    return (HAL_GPIO_ReadPin(port, pin) == GPIO_PIN_RESET) ? 1U : 0U;
}

static void __attribute__((noreturn)) bl_jump_to_app(void)
{
    const uint32_t app_msp = *(const volatile uint32_t *)(C3M1_FLASH_APP_BASE + 0UL);
    const uint32_t app_rst = *(const volatile uint32_t *)(C3M1_FLASH_APP_BASE + 4UL);

    if (s_rtt_ready)
    {
        c3m1_rtt_flush_rx();
        bl_rtt_sd_release();
        s_rtt_ready = 0U;
    }
    (void)f_mount(NULL, "0:", 0);
    MX_SDIO_SD_DeInit();
    ADC1->CR2 = 0UL;
    ADC1->CR1 = 0UL;
    RCC->APB2ENR &= ~RCC_APB2ENR_ADC1EN;
    HAL_RCC_DeInit();

    __disable_irq();
    SysTick->CTRL = 0UL;
    SysTick->LOAD = 0UL;
    SysTick->VAL  = 0UL;

    for (uint32_t i = 0U; i < 8U; i++)
    {
        NVIC->ICER[i] = 0xFFFFFFFFUL;
        NVIC->ICPR[i] = 0xFFFFFFFFUL;
    }

    /* Clear any pending SysTick / PendSV exception before relocating VTOR & enabling IRQs */
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
    SCB->VTOR = C3M1_FLASH_APP_BASE;
    __DSB();
    __ISB();

    __asm volatile(
        "movs r2, #0        \n"
        "msr  control, r2   \n"
        "msr  msp, %0       \n"
        "isb                \n"
        "cpsie i            \n"
        "bx   %1            \n"
        :
        : "r"(app_msp), "r"(app_rst)
        : "r2", "memory"
    );

    while (1) {}
}

int main(void)
{
    HAL_Init();
    bl_system_clock_config();
    delay_init(72);

    MX_GPIO_Init();
    /* Bootloader never uses OV7725 VSYNC EXTI */
    HAL_NVIC_DisableIRQ(EXTI9_5_IRQn);
    MX_FATFS_Init();

    /* 1. Check menu-triggered reset mailbox */
    uint32_t mbox_cmd = C3M1_MBOX_CMD_NONE;
    uint8_t  has_mbox = c3m1_bl_mbox_read(&mbox_cmd, NULL);
    c3m1_bl_mbox_clear();

    /* 2. Check hardware rescue key: KEY4X (PF3) held low across 25 ms debounce */
    uint8_t rescue_key = 0U;
    if (bl_is_key_low(KEY4X_GPIO_Port, KEY4X_Pin))
    {
        delay_ms(25);
        if (bl_is_key_low(KEY4X_GPIO_Port, KEY4X_Pin))
        {
            rescue_key = 1U;
        }
    }

    /* 3. Verify App partition integrity (fast ~15 ms CRC-32) */
    const c3m1_app_hdr_t *app_hdr = NULL;
    uint8_t app_valid = bl_verify_app_in_flash(&app_hdr);

    /* 4. Normal fast boot path: no LCD init, no SD mount, immediate jump (~15 ms overhead) */
    if (!rescue_key && (!has_mbox || mbox_cmd == C3M1_MBOX_CMD_NONE) && app_valid)
    {
        bl_jump_to_app();
    }

    /* 5. Interactive / Update Bootloader UI */
    MX_ADC1_Init();
    uint16_t bat_mv = adc_battery_get_mv();

    const char *reason = "RESCUE MODE";
    uint8_t auto_try   = 0U;
    if (has_mbox && mbox_cmd == C3M1_MBOX_CMD_UPDATE)
    {
        reason   = "SD FIRMWARE UPDATE";
        auto_try = 1U;
    }
    else if (rescue_key)
    {
        reason   = "4X RESCUE MODE";
        auto_try = app_valid ? 0U : 1U;
    }
    else if (!app_valid)
    {
        reason   = "APP CRC INVALID - RESCUE";
        auto_try = 1U;
    }

    /* Wait for user to release 4X before polling SHOT/ASA */
    while (bl_is_key_low(KEY4X_GPIO_Port, KEY4X_Pin))
    {
        delay_ms(10);
    }

    bl_upd_status_t last_st = BL_UPD_ERR_NO_FILE;
    if (auto_try)
    {
        bl_draw_header(reason);
        bl_draw_progress("MOUNTING SD...", 2U);
        c3m1_fw_pkg_hdr_t pkg;
        last_st = bl_run_sd_update(bat_mv, bl_draw_progress, &pkg);
        if (last_st == BL_UPD_OK)
        {
            delay_ms(800);
            bl_jump_to_app();
        }
        app_valid = bl_verify_app_in_flash(&app_hdr);
        bl_draw_status_screen(reason, bat_mv, app_valid, app_hdr,
                              bl_upd_status_str(last_st), RED);
    }
    else
    {
        bl_draw_status_screen(reason, bat_mv, app_valid, app_hdr,
                              "READY - PRESS SHOT TO FLASH", CYAN);
    }

    /* Enable minimal SEGGER RTT rescue server (ping/status/ls/get/put/flash/boot) */
    bl_rtt_start();
    s_rtt_ready = 1U;

    /* Wait for SHOT (retry update), ASA (boot existing valid App), or SWD RTT commands */
    uint8_t  shot_cnt      = 0U;
    uint8_t  asa_cnt       = 0U;
    uint8_t  ui_dirty      = 0U;
    uint32_t last_bat_tick = HAL_GetTick();
    while (1)
    {
        uint32_t now_tick = HAL_GetTick();
        if ((now_tick - last_bat_tick) >= 1000UL)
        {
            last_bat_tick = now_tick;
            bat_mv        = adc_battery_get_mv();
        }

        bl_rtt_action_t act = bl_rtt_poll(bat_mv, app_valid, bl_draw_progress, &ui_dirty);
        if (act == BL_RTT_ACT_BOOT)
        {
            if (app_valid)
            {
                bl_rtt_send_line("OK BOOTING\n", 500U);
                delay_ms(120);
                bl_jump_to_app();
            }
            else
            {
                bl_rtt_send_line("ERR APP_INVALID\n", 500U);
            }
        }

        uint8_t do_flash = (act == BL_RTT_ACT_FLASH) ? 1U : 0U;
        if (!do_flash && bl_is_key_low(KEYSHOT_GPIO_Port, KEYSHOT_Pin))
        {
            if (++shot_cnt >= 30U)
            {
                shot_cnt = 0U;
                while (bl_is_key_low(KEYSHOT_GPIO_Port, KEYSHOT_Pin)) { delay_ms(10); }
                do_flash = 1U;
            }
        }
        else
        {
            shot_cnt = 0U;
        }

        if (do_flash)
        {
            bl_rtt_sd_release();
            bat_mv = adc_battery_get_mv();
            if (act == BL_RTT_ACT_FLASH)
            {
                bl_rtt_send_line("OK FLASHING\n", 500U);
            }
            bl_draw_header("SD FIRMWARE UPDATE");
            bl_draw_progress("MOUNTING SD...", 2U);
            c3m1_fw_pkg_hdr_t pkg;
            last_st = bl_run_sd_update(bat_mv, bl_draw_progress, &pkg);
            if (last_st == BL_UPD_OK)
            {
                if (act == BL_RTT_ACT_FLASH)
                {
                    bl_rtt_send_line("OK UPDATE_OK\n", 500U);
                }
                delay_ms(800);
                bl_jump_to_app();
            }
            app_valid = bl_verify_app_in_flash(&app_hdr);
            if (act == BL_RTT_ACT_FLASH)
            {
                bl_rtt_send_line("ERR FLASH ", 300U);
                bl_rtt_send_line(bl_upd_status_str(last_st), 300U);
                bl_rtt_send_line("\n", 300U);
            }
            bl_draw_status_screen("SD UPDATE FAILED", bat_mv, app_valid, app_hdr,
                                  bl_upd_status_str(last_st), RED);
            shot_cnt      = 0U;
            asa_cnt       = 0U;
            ui_dirty      = 0U;
            last_bat_tick = HAL_GetTick();
            continue;
        }

        if (app_valid && bl_is_key_low(KEYISO_GPIO_Port, KEYISO_Pin))
        {
            if (++asa_cnt >= 30U)
            {
                asa_cnt = 0U;
                while (bl_is_key_low(KEYISO_GPIO_Port, KEYISO_Pin)) { delay_ms(10); }
                bl_jump_to_app();
            }
        }
        else
        {
            asa_cnt = 0U;
        }

        if (ui_dirty)
        {
            /* Keep LCD progress visible; reset key counters across blocking RTT transfers */
            shot_cnt = 0U;
            asa_cnt  = 0U;
            ui_dirty = 0U;
        }
        delay_ms(1);
    }
}
