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
#include <string.h>

#define BL_COL_HDR_BG   0x10A4U /* Deep navy header */
#define BL_COL_BAR_BG   0x2104U /* Dark charcoal progress bar track */

static uint8_t s_lcd_ready = 0U;
static uint8_t s_rtt_ready = 0U;

/* Reclaimed by App on jump (0 B BL_RAM) */
static char s_fw_names[BL_FW_MAX_FILES][BL_FW_NAME_MAX] __attribute__((section(".bl_scratch")));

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

static void bl_draw_sd_line(uint8_t present)
{
    g_back_color = BLACK;
    lcd_fill(98, 86, 240, 101, BLACK);
    lcd_show_string(98, 86, 140, 16, 16, present ? "INSERTED" : "NO CARD",
                    present ? GREEN : RED);
}

static void bl_draw_fw_line(uint8_t fw_count, uint8_t fw_sel)
{
    char line[48];

    g_back_color = BLACK;
    lcd_fill(12, 164, 307, 175, BLACK);
    if (fw_count == 0U)
    {
        lcd_show_string(12, 164, 296, 12, 12, "FW: NO .c3fw IN /CAYE_FW/", GRAY);
        return;
    }
    if (fw_sel >= fw_count)
    {
        fw_sel = 0U;
    }

    /* Format "FW [x/n]: <filename>" without stdio */
    _Static_assert(BL_FW_MAX_FILES <= 9U, "bl_draw_fw_line assumes single-digit BL_FW_MAX_FILES");
    line[0] = 'F';
    line[1] = 'W';
    line[2] = ' ';
    line[3] = '[';
    line[4] = (char)('1' + fw_sel);
    line[5] = '/';
    line[6] = (char)('0' + fw_count);
    line[7] = ']';
    line[8] = ':';
    line[9] = ' ';
    size_t nlen = strlen(s_fw_names[fw_sel]);
    if (nlen > (sizeof(line) - 11U))
    {
        nlen = sizeof(line) - 11U;
    }
    memcpy(line + 10U, s_fw_names[fw_sel], nlen);
    line[10U + nlen] = '\0';
    lcd_show_string(12, 164, 296, 12, 12, line, CYAN);
}

static void bl_draw_status_screen(const char *reason, uint16_t bat_mv,
                                  uint8_t app_valid, const c3m1_app_hdr_t *app_hdr,
                                  const char *msg, uint16_t msg_col,
                                  uint8_t fw_count, uint8_t fw_sel)
{
    char bat_str[8];
    bl_fmt_mv(bat_str, bat_mv);

    bl_draw_header(reason);
    g_back_color = BLACK;

    lcd_show_string(12, 64, 80, 16, 16, "BATTERY :", GRAY);
    uint8_t bat_ok = (bat_mv < 2000U || bat_mv >= C3M1_FW_MIN_BAT_MV) ? 1U : 0U;
    lcd_show_string(98, 64, 80, 16, 16, (bat_mv < 2000U) ? "USB/SWD" : bat_str, bat_ok ? GREEN : RED);

    lcd_show_string(12, 86, 80, 16, 16, "SD CARD :", GRAY);
    bl_draw_sd_line(sd_card_is_present());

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
    bl_draw_fw_line(fw_count, fw_sel);
    lcd_show_string(12, 179, 296, 12, 12, "SWD RTT: READY (c3m1_swd.py)", GREEN);

    lcd_draw_hline(12, 196, 296, GRAY);
    lcd_show_string(12, 204, 296, 12, 12, "[DIAL] SELECT  [SHOT] FLASH  [4X] RESCAN", CYAN);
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

typedef struct
{
    uint8_t  stable;
    uint8_t  last_raw;
    uint8_t  same_cnt;
    uint32_t change_tick;
    uint32_t last_poll;
} bl_dial_state_t;

static void bl_bcd_settle_delay(void)
{
    for (volatile uint32_t i = 0U; i < 300U; i++)
    {
        __NOP();
    }
}

/* Single-pin pull-down BCD sampling (matches Drivers/BSP/KEY/key.c) */
static uint8_t bl_read_bcd_raw(void)
{
    uint8_t val = 0U;

    GPIOF->BRR = (TSR1_Pin | TSR2_Pin | TSR4_Pin | TSR8_Pin);

    uint32_t crl_float = (GPIOF->CRL & 0x00FFFFFFUL) | 0x44000000UL;
    uint32_t crh_float = (GPIOF->CRH & 0xFFFFFF00UL) | 0x00000044UL;

    GPIOF->CRH = crh_float;
    GPIOF->CRL = (crl_float & 0xF0FFFFFFUL) | 0x08000000UL;
    bl_bcd_settle_delay();
    if ((GPIOF->IDR & TSR1_Pin) != 0U) val |= 1U;

    GPIOF->CRL = (crl_float & 0x0FFFFFFFUL) | 0x80000000UL;
    bl_bcd_settle_delay();
    if ((GPIOF->IDR & TSR2_Pin) != 0U) val |= 2U;

    GPIOF->CRL = crl_float;
    GPIOF->CRH = (crh_float & 0xFFFFFFF0UL) | 0x00000008UL;
    bl_bcd_settle_delay();
    if ((GPIOF->IDR & TSR4_Pin) != 0U) val |= 4U;

    GPIOF->CRH = (crh_float & 0xFFFFFF0FUL) | 0x00000080UL;
    bl_bcd_settle_delay();
    if ((GPIOF->IDR & TSR8_Pin) != 0U) val |= 8U;

    GPIOF->CRL = (crl_float & 0x00FFFFFFUL) | 0x88000000UL;
    GPIOF->CRH = (crh_float & 0xFFFFFF00UL) | 0x00000088UL;

    return val;
}

static uint8_t bl_dial_poll(bl_dial_state_t *st)
{
    uint32_t now = HAL_GetTick();
    uint32_t gap = now - st->last_poll;
    if (gap < 8UL)
    {
        return st->stable;
    }
    st->last_poll = now;

    uint8_t raw = bl_read_bcd_raw();
    if (raw != st->last_raw || gap > 120UL)
    {
        st->last_raw    = raw;
        st->change_tick = now;
        st->same_cnt    = 1U;
    }
    else
    {
        if (st->same_cnt < 255U) st->same_cnt++;
        if (st->same_cnt >= 3U && (now - st->change_tick) >= 55UL)
        {
            st->stable = raw;
        }
    }
    return st->stable;
}

static void bl_dial_init(bl_dial_state_t *st)
{
    uint32_t now    = HAL_GetTick();
    st->stable      = bl_read_bcd_raw();
    st->last_raw    = st->stable;
    st->same_cnt    = 3U;
    st->change_tick = now;
    st->last_poll   = now;
    for (uint8_t i = 0U; i < 8U; i++)
    {
        delay_ms(10);
        (void)bl_dial_poll(st);
    }
}

static int8_t bl_dial_wrap_delta(uint8_t prev, uint8_t now)
{
    int8_t d = (int8_t)((now - prev) & 0x0FU);
    if (d > 8)
    {
        d -= 16;
    }
    return d;
}

static void bl_rescan_fw_list(uint8_t *io_count, uint8_t *io_sel)
{
    char prev_name[BL_FW_NAME_MAX];
    uint8_t had_prev = 0U;

    if (*io_count > 0U && *io_sel < *io_count)
    {
        memcpy(prev_name, s_fw_names[*io_sel], BL_FW_NAME_MAX);
        had_prev = 1U;
    }

    bl_rtt_sd_release();
    uint8_t n = bl_scan_sd_packages(s_fw_names);
    uint8_t sel = 0U;
    if (had_prev && n > 0U)
    {
        for (uint8_t i = 0U; i < n; i++)
        {
            if (strcmp(s_fw_names[i], prev_name) == 0)
            {
                sel = i;
                break;
            }
        }
    }
    *io_count = n;
    *io_sel   = sel;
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

    bl_upd_status_t last_st = BL_UPD_ERR_NO_FILE;
    uint8_t fw_count = 0U;
    uint8_t fw_sel   = 0U;
    const char *status_msg = "READY - PRESS SHOT TO FLASH";
    uint16_t status_col    = CYAN;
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
        app_valid  = bl_verify_app_in_flash(&app_hdr);
        status_msg = bl_upd_status_str(last_st);
        status_col = RED;
    }

    bl_rescan_fw_list(&fw_count, &fw_sel);
    bl_draw_status_screen(reason, bat_mv, app_valid, app_hdr,
                          status_msg, status_col, fw_count, fw_sel);

    /* Wait for user to release 4X AFTER lighting up Rescue UI so feedback is immediate */
    while (bl_is_key_low(KEY4X_GPIO_Port, KEY4X_Pin))
    {
        delay_ms(10);
    }

    /* Enable minimal SEGGER RTT rescue server (ping/status/ls/get/put/flash/boot) */
    bl_rtt_start();
    s_rtt_ready = 1U;

    bl_dial_state_t dial;
    bl_dial_init(&dial);
    uint8_t  last_dial     = dial.stable;
    uint8_t  last_sd       = sd_card_is_present();
    uint8_t  sd_pending    = 0U;
    uint32_t sd_chg_tick   = 0UL;

    /* Wait for DIAL (select .c3fw), SHOT (flash), 4X (rescan), ASA (boot), or SWD RTT */
    uint8_t  shot_cnt      = 0U;
    uint8_t  asa_cnt       = 0U;
    uint8_t  k4x_cnt       = 0U;
    uint8_t  ui_dirty      = 0U;
    uint8_t  screen_dirty  = 0U;
    uint32_t last_bat_tick = HAL_GetTick();
    while (1)
    {
        uint32_t now_tick = HAL_GetTick();
        if ((now_tick - last_bat_tick) >= 1000UL)
        {
            last_bat_tick = now_tick;
            bat_mv        = adc_battery_get_mv();
        }

        /* Auto-rescan /CAYE_FW .c3fw packages on SD card removal or hot-insertion */
        uint8_t sd_now = sd_card_is_present();
        if (sd_now != last_sd)
        {
            if (!sd_now)
            {
                last_sd    = 0U;
                sd_pending = 0U;
                fw_count   = 0U;
                fw_sel     = 0U;
                bl_rtt_sd_release();
                if (screen_dirty)
                {
                    screen_dirty = 0U;
                    bl_draw_status_screen(reason, bat_mv, app_valid, app_hdr,
                                          status_msg, status_col, 0U, 0U);
                }
                else
                {
                    bl_draw_sd_line(0U);
                    bl_draw_fw_line(0U, 0U);
                }
            }
            else if (!sd_pending)
            {
                sd_pending  = 1U;
                sd_chg_tick = now_tick;
            }
        }
        else if (sd_pending && !sd_now)
        {
            sd_pending = 0U;
        }
        if (sd_pending && (now_tick - sd_chg_tick) >= 250UL)
        {
            sd_pending = 0U;
            if (sd_card_is_present())
            {
                last_sd = 1U;
                bl_rescan_fw_list(&fw_count, &fw_sel);
                if (screen_dirty)
                {
                    screen_dirty = 0U;
                    bl_draw_status_screen(reason, bat_mv, app_valid, app_hdr,
                                          status_msg, status_col, fw_count, fw_sel);
                }
                else
                {
                    bl_draw_sd_line(1U);
                    bl_draw_fw_line(fw_count, fw_sel);
                }
            }
        }

        /* Shutter dial selects among /CAYE_FW .c3fw packages */
        uint8_t d_now = bl_dial_poll(&dial);
        int8_t  dd    = bl_dial_wrap_delta(last_dial, d_now);
        if (dd != 0)
        {
            last_dial = d_now;
            if (screen_dirty)
            {
                screen_dirty = 0U;
                bl_rescan_fw_list(&fw_count, &fw_sel);
                if (fw_count > 1U)
                {
                    int32_t next = ((int32_t)fw_sel + (int32_t)dd) % (int32_t)fw_count;
                    if (next < 0) next += (int32_t)fw_count;
                    fw_sel = (uint8_t)next;
                }
                bl_draw_status_screen(reason, bat_mv, app_valid, app_hdr,
                                      status_msg, status_col, fw_count, fw_sel);
            }
            else if (fw_count > 1U)
            {
                int32_t next = ((int32_t)fw_sel + (int32_t)dd) % (int32_t)fw_count;
                if (next < 0)
                {
                    next += (int32_t)fw_count;
                }
                fw_sel = (uint8_t)next;
                bl_draw_fw_line(fw_count, fw_sel);
            }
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

        /* Short-press 4X rescans SD card /CAYE_FW .c3fw packages */
        if (bl_is_key_low(KEY4X_GPIO_Port, KEY4X_Pin))
        {
            if (++k4x_cnt >= 30U)
            {
                k4x_cnt = 0U;
                while (bl_is_key_low(KEY4X_GPIO_Port, KEY4X_Pin)) { delay_ms(10); }
                last_sd    = sd_card_is_present();
                sd_pending = 0U;
                bl_rescan_fw_list(&fw_count, &fw_sel);
                if (screen_dirty)
                {
                    screen_dirty = 0U;
                    bl_draw_status_screen(reason, bat_mv, app_valid, app_hdr,
                                          status_msg, status_col, fw_count, fw_sel);
                }
                else
                {
                    bl_draw_sd_line(last_sd);
                    bl_draw_fw_line(fw_count, fw_sel);
                }
                last_dial = bl_dial_poll(&dial);
            }
        }
        else
        {
            k4x_cnt = 0U;
        }

        uint8_t do_flash = (act == BL_RTT_ACT_FLASH) ? 1U : 0U;
        if (!do_flash && bl_is_key_low(KEYSHOT_GPIO_Port, KEYSHOT_Pin))
        {
            if (++shot_cnt >= 30U)
            {
                shot_cnt = 0U;
                while (bl_is_key_low(KEYSHOT_GPIO_Port, KEYSHOT_Pin)) { delay_ms(10); }
                if (screen_dirty)
                {
                    /* After RTT transfer covered the file list, rescan & reveal updated list first */
                    screen_dirty = 0U;
                    last_sd      = sd_card_is_present();
                    sd_pending   = 0U;
                    bl_rescan_fw_list(&fw_count, &fw_sel);
                    bl_draw_status_screen(reason, bat_mv, app_valid, app_hdr,
                                          status_msg, status_col, fw_count, fw_sel);
                    last_dial = bl_dial_poll(&dial);
                }
                else
                {
                    do_flash = 1U;
                }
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
            if (act == BL_RTT_ACT_FLASH)
            {
                last_st = bl_run_sd_update(bat_mv, bl_draw_progress, &pkg);
            }
            else if (fw_count > 0U && fw_sel < fw_count)
            {
                char fw_path[80];
                const char *prefix = C3M1_FW_SD_DIR "/";
                size_t plen = strlen(prefix);
                size_t nlen = strlen(s_fw_names[fw_sel]);
                if ((plen + nlen) >= sizeof(fw_path))
                {
                    nlen = sizeof(fw_path) - plen - 1U;
                }
                memcpy(fw_path, prefix, plen);
                memcpy(fw_path + plen, s_fw_names[fw_sel], nlen);
                fw_path[plen + nlen] = '\0';
                /* Manual Rescue flash preserves .c3fw on SD for repeatable multi-slot switching */
                last_st = bl_run_sd_update_file(fw_path, 0U, bat_mv, bl_draw_progress, &pkg);
            }
            else
            {
                last_st = bl_run_sd_update_file(C3M1_FW_SD_PATH, 0U, bat_mv, bl_draw_progress, &pkg);
            }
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
            reason     = "SD UPDATE FAILED";
            status_msg = bl_upd_status_str(last_st);
            status_col = RED;
            bl_rescan_fw_list(&fw_count, &fw_sel);
            bl_draw_status_screen(reason, bat_mv, app_valid, app_hdr,
                                  status_msg, status_col, fw_count, fw_sel);
            last_sd       = sd_card_is_present();
            sd_pending    = 0U;
            shot_cnt      = 0U;
            asa_cnt       = 0U;
            k4x_cnt       = 0U;
            ui_dirty      = 0U;
            screen_dirty  = 0U;
            last_dial     = bl_dial_poll(&dial);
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
            /* Keep LCD progress visible & RTT SD mount hot; rescan on next dial/4X/SD event */
            screen_dirty = 1U;
            shot_cnt     = 0U;
            asa_cnt      = 0U;
            k4x_cnt      = 0U;
            ui_dirty     = 0U;
            last_dial    = bl_dial_poll(&dial);
        }
        delay_ms(1);
    }
}
