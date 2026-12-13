/*
 * @file        ov7725.c
 * @brief       OV7725 驱动代码
 */

#include <stdio.h>
#include "sccb.h"
#include "ov7725.h"
#include "c3m1_log.h"
#include "ov7725cfg.h"
#include "usart.h"
#include "../../SYSTEM/delay/delay.h"

/**
 * @brief       OV7725 读SCCB寄存器
 * @param       reg : 寄存器地址
 * @retval      读到的寄存器值
 */
/*为什么分两次通信‌？第一次*预约*要读的寄存器，第二次*取数据*，这是协议规定的步骤*/
uint8_t ov7725_read_reg(uint16_t reg)  /*读OV7725的SCCB，要读的寄存器是16位的，返回一个8位结果*/
{
    uint8_t data = 0;  /*先定义一个变量data给初值0，一会用来存读到的数*/
    
    sccb_start();                       /* 通信起始信号，相当于对OV说：我要开始和你说话了！ */
    sccb_send_byte(OV7725_ADDR);        /* 发送通讯地址，就是IIC总线里面的摄像头设备地址比如0X00 */
    sccb_send_byte(reg);                /* 把要读的寄存器地址告诉OV */
    sccb_stop();                        /* 说完上面的话，先停一下。停止信号 */
    
    /* 设置寄存器地址后，才是读 */
    sccb_start();                       /* 起始信号，重新开始通讯 */
    sccb_send_byte(OV7725_ADDR | 0X01); /* 读通讯地址 ，设备地址+1表示要读*/
    data = sccb_read_byte();            /* 读取数据，比如亮度、对比度等等 */
    sccb_nack();                        /* 非应答信号，要终止通信了。好了，我收到了，不用再发了！ */
    sccb_stop();                        /* 停止信号 */
    
    return data;   /*把读到的寄存器值（比如0x80）返回给调用者*/
}

/**
 * @brief       OV7725 写SCCB寄存器
 * @param       reg : 寄存器地址
 * @param       data: 要写入寄存器的值
 * @retval      0, 成功; 1, 失败;
 */
uint8_t ov7725_write_reg(uint8_t reg, uint8_t data)
{
    uint8_t res = 0;
    
    sccb_start();   /* 起始信号 */

    if (sccb_send_byte(OV7725_ADDR))res = 1;    /* 写通讯地址 */
    if (sccb_send_byte(reg))res = 1;            /* 寄存器地址 */
    if (sccb_send_byte(data))res = 1;           /* 写数据 */
    sccb_stop();    /* 停止信号 */
    
    return res;
}

/* Shadow cache so live AE never rewrites unchanged CLKRC/COM8/COM5 mid-frame */
static uint8_t  s_raw_cache_valid = 0U;
static uint8_t  s_raw_last_clkrc  = 0xFFU;
static uint16_t s_raw_last_dummy  = 0xFFFFU;
static uint16_t s_raw_last_aec    = 0xFFFFU;
static uint8_t  s_raw_last_gain   = 0xFFU;

uint8_t ov7725_RAW_init(void)
{
    uint16_t i;
    uint16_t reg;

    OV7725_WRST(1);
    OV7725_RRST(1);
    OV7725_OE(1);
    OV7725_RCLK(1);
    OV7725_WEN(1);

    sccb_init();

    if (ov7725_write_reg(0x12, 0x80))   /* Software reset */
    {
        return 1U;
    }
    delay_ms(5);

    reg  = (uint16_t)ov7725_read_reg(0x1C) << 8;
    reg |= (uint16_t)ov7725_read_reg(0x1D);
    if ((reg != OV7725_MID) && (reg != OV7725_MID1))
    {
        C3M1_LOG("MID:0x%04X\r\n", (unsigned int)reg);
        return 1U;
    }

    reg  = (uint16_t)ov7725_read_reg(0x0A) << 8;
    reg |= (uint16_t)ov7725_read_reg(0x0B);
    if (reg != OV7725_PID)
    {
        C3M1_LOG("PID:0x%04X\r\n", (unsigned int)reg);
        return 2U;
    }

    for (i = 0; i < sizeof(ov7725_init_reg_tbRAW) / sizeof(ov7725_init_reg_tbRAW[0]); i++)
    {
        uint8_t r = ov7725_init_reg_tbRAW[i][0];
        ov7725_write_reg(r, ov7725_init_reg_tbRAW[i][1]);
        if (r == COM4 || r == CLKRC || r == COM7)
        {
            delay_ms(2); /* Allow internal PLL / clock tree / format path to settle */
        }
    }
    s_raw_cache_valid = 0U;
    return 0U;
}

/* ==================== C3M1 曝光/ISO/4X对焦放大控制 ==================== */

/* 16 档快门拨盘映射表 (COM4=0x41 4x PLL=48MHz, CLKRC=0x81 -> F_int=12.0MHz, PCLK=6.0MHz, 7,653 lines/s):
 *   0..9  = 高速/常规手动档 (1/8000..1/25): 全程 DM_LN=0, 15.0 fps 零延迟直拍
 *   10..14 = 慢门手动档 (1/8..2s): 同钟不变 CLKRC, 仅加 DM_LN (2s = 15,306 lines <= 65535)
 *   15    = AUTO 自动测光档 (1..153 行 = 1/7653..1/50s, 可按 MIN AUTO SHT 延至 1/8s)
 */
#define OV7725_DIAL_IS_AUTO(pos)  ((pos) >= 15U)

static const uint16_t s_shutter_aec_tbl[OV7725_SHUTTER_COUNT] = {
    0x0001, /* 0:  1/8000 (1 line     @7,653 lines/s = 1/7653s) */
    0x0002, /* 1:  1/4000 (2 lines    = 1/3827s) */
    0x0004, /* 2:  1/2000 (4 lines    = 1/1913s) */
    0x0008, /* 3:  1/1000 (8 lines    = 1/957s)  */
    0x000F, /* 4:  1/500  (15 lines   = 1/510s)  */
    0x001A, /* 5:  1/300  (26 lines   = 1/294s)  */
    0x0033, /* 6:  1/150  (51 lines   = 1/150s)  */
    0x004D, /* 7:  1/100  (77 lines   = 1/99.4s) */
    0x0099, /* 8:  1/50   (153 lines  = 1/50.0s, DM_LN=0) */
    0x0132, /* 9:  1/25   (306 lines  = 1/25.0s, DM_LN=0!) */
    0x03BD, /* 10: 1/8    (957 lines  = 1/8.00s) */
    0x0779, /* 11: 1/4    (1913 lines = 1/4.00s) */
    0x0EF3, /* 12: 1/2    (3827 lines = 1/2.00s) */
    0x1DE5, /* 13: 1s     (7653 lines = 1.000s)  */
    0x3BCA, /* 14: 2s     (15306 lines = 2.000s) */
    0x0000  /* 15: AUTO   */
};

/* 附加哑行数 (DM_LNH/DM_LNL: 保证总帧行数 510 + dummy = AEC + 50 > AEC) */
static const uint16_t s_shutter_dummy_tbl[OV7725_SHUTTER_COUNT] = {
    0x0000, /* 0:  1/8000 */
    0x0000, /* 1:  1/4000 */
    0x0000, /* 2:  1/2000 */
    0x0000, /* 3:  1/1000 */
    0x0000, /* 4:  1/500  */
    0x0000, /* 5:  1/300  */
    0x0000, /* 6:  1/150  */
    0x0000, /* 7:  1/100  */
    0x0000, /* 8:  1/50   */
    0x0000, /* 9:  1/25   (306 < 510 -> DM_LN=0, full 15fps!) */
    0x01F1, /* 10: 1/8    (+497 lines) */
    0x05AD, /* 11: 1/4    (+1453 lines) */
    0x0D27, /* 12: 1/2    (+3367 lines) */
    0x1C19, /* 13: 1s     (+7193 lines) */
    0x39FE, /* 14: 2s     (+14846 lines) */
    0x0000  /* 15: AUTO   */
};

static const char *const s_shutter_label_tbl[OV7725_SHUTTER_COUNT] = {
    "1/8000", "1/4000", "1/2000", "1/1000",
    "1/500",  "1/300",  "1/150",  "1/100",
    "1/50",   "1/25",   "1/8",    "1/4",
    "1/2",    "1s",     "2s",     "AUTO"
};

/* OV7725 GAIN(0x00) 档位: Gain = (b7+1)*(b6+1)*(b5+1)*(b4+1)*(1+b[3:0]/16) */
static const uint8_t s_iso_gain_tbl[OV7725_ISO_COUNT] = {
    0x00, /* 0: AUTO (AGC on) */
    0x00, /* 1: ISO 100  (1x)  */
    0x10, /* 2: ISO 200  (2x)  */
    0x30, /* 3: ISO 400  (4x)  */
    0x70, /* 4: ISO 800  (8x)  */
    0xF0  /* 5: ISO 1600 (16x) */
};

static const char *const s_iso_label_tbl[OV7725_ISO_COUNT] = {
    "A", "100", "200", "400", "800", "1600"
};

const char *ov7725_shutter_label(uint8_t dial_pos)
{
    if (dial_pos >= OV7725_SHUTTER_COUNT) dial_pos = 0;
    return s_shutter_label_tbl[dial_pos];
}

const char *ov7725_iso_label(uint8_t iso_idx)
{
    if (iso_idx >= OV7725_ISO_COUNT) iso_idx = 0;
    return s_iso_label_tbl[iso_idx];
}

uint8_t ov7725_is_slow_shutter(uint8_t dial_pos)
{
    /* 10..14 (1/8..2s) exceed 500 lines @7,653 lines/s and require DM_LN > 0; 0..9 (1/8000..1/25) fit DM_LN=0 */
    return (dial_pos >= 10U && dial_pos <= 14U) ? 1U : 0U;
}

uint8_t ov7725_is_auto_shutter(uint8_t dial_pos)
{
    return OV7725_DIAL_IS_AUTO(dial_pos) ? 1U : 0U;
}

uint8_t ov7725_iso_to_gain_reg(uint8_t iso_idx)
{
    if (iso_idx >= OV7725_ISO_COUNT) iso_idx = 1U;
    return s_iso_gain_tbl[iso_idx];
}

/* Convert target linear gain in Q4 fixed-point (16 = 1.0x .. 496 = 31.0x) to OV7725 GAIN(0x00) */
uint8_t ov7725_gain_q4_to_reg(uint16_t gain_q4)
{
    uint8_t hi_bits = 0;
    uint16_t mult = 1;

    if (gain_q4 <= 16U) return 0x00U;
    if (gain_q4 >= 496U) return 0xFFU;

    while ((uint16_t)(mult * 32U) <= gain_q4 && hi_bits < 4U)
    {
        mult <<= 1;
        hi_bits++;
    }
    /* Remaining fractional part: gain_q4 / mult in [16..31] -> low nibble = frac - 16 */
    uint16_t rem = (uint16_t)((gain_q4 + (mult >> 1)) / mult);
    uint8_t lo = (rem > 16U) ? (uint8_t)(rem - 16U) : 0U;
    if (lo > 15U) lo = 15U;

    uint8_t hi_mask = (uint8_t)(((1U << hi_bits) - 1U) << 4);
    return (uint8_t)(hi_mask | lo);
}

/* Decode OV7725 GAIN(0x00) register back into Q4 linear gain (16 = 1.0x) */
static uint16_t ov7725_gain_reg_to_q4(uint8_t reg)
{
    uint16_t mult = 1U;
    if (reg & 0x10U) mult <<= 1;
    if (reg & 0x20U) mult <<= 1;
    if (reg & 0x40U) mult <<= 1;
    if (reg & 0x80U) mult <<= 1;
    return (uint16_t)(mult * (uint16_t)(16U + (reg & 0x0FU)));
}

/* Manual shutter exposure lines at native single clock (7,653 lines/s) */
uint32_t ov7725_get_manual_aec_fast(uint8_t dial_pos)
{
    if (dial_pos >= OV7725_SHUTTER_COUNT || OV7725_DIAL_IS_AUTO(dial_pos))
    {
        return 77UL; /* ~1/100s */
    }
    uint32_t lines = (uint32_t)s_shutter_aec_tbl[dial_pos];
    return (lines > 0UL) ? lines : 1UL;
}

/* Effective linear gain in Q4 (16 = ISO 100 .. 496 = ISO 3200) for current ISO selection */
uint16_t ov7725_get_iso_gain_q4(uint8_t iso_idx, uint16_t auto_gain_q4)
{
    if (iso_idx == 0U || iso_idx >= OV7725_ISO_COUNT)
    {
        return (auto_gain_q4 >= 16U) ? auto_gain_q4 : 16U;
    }
    return ov7725_gain_reg_to_q4(s_iso_gain_tbl[iso_idx]);
}

/*
 * Always-RAW live viewfinder exposure setter (CLKRC=0x81, 15.0fps base, 66.7ms frame):
 *   - For shutters 0..9 (1/8000..1/25) and AUTO <= 490 lines, applies EXACT capture
 *     AEC/DM_LN/GAIN so shutter lag is 0..67ms and exposure simulation is 100% physical.
 *   - For slow shutters (10..14: 1/8s..2s), caps preview exposure at OV7725_PREVIEW_SLOW_AEC
 *     (490 lines, ~1/15.6s, DM_LN=0, full 15fps) and compensates brightness via temporary
 *     hardware GAIN + returned digital LUT boost (Q8: 256..1024).
 */
uint16_t ov7725_apply_always_raw_preview(uint8_t dial_pos, uint8_t iso_idx, uint16_t auto_aec, uint8_t auto_gain)
{
    if (dial_pos >= OV7725_SHUTTER_COUNT) dial_pos = 15U;
    if (iso_idx  >= OV7725_ISO_COUNT)     iso_idx  = 0U;

    uint8_t  base_gain_reg = (iso_idx == 0U) ? auto_gain : s_iso_gain_tbl[iso_idx];
    uint16_t prev_aec;
    uint16_t prev_dummy    = 0U;
    uint8_t  prev_gain_reg = base_gain_reg;
    uint16_t digital_q8    = 256U; /* 1.0x */

    if (ov7725_is_slow_shutter(dial_pos))
    {
        /* Slow shutter live-view boost: keep sensor at full 15fps (DM_LN=0, 500 lines) */
        uint32_t target_aec_fast = (uint32_t)s_shutter_aec_tbl[dial_pos];
        prev_aec   = OV7725_PREVIEW_SLOW_AEC;
        prev_dummy = 0U;

        uint32_t base_q4   = ov7725_gain_reg_to_q4(base_gain_reg);
        uint32_t needed_q4 = (base_q4 * target_aec_fast) / (uint32_t)prev_aec;
        if (needed_q4 > 496U)
        {
            prev_gain_reg = 0xFFU; /* Max 31x hardware gain */
            uint32_t dig = (needed_q4 * 256UL) / 496UL;
            if (dig > 1024UL) dig = 1024UL; /* Cap digital boost at 4.0x (124x total covers 2s) */
            digital_q8 = (uint16_t)dig;
        }
        else
        {
            prev_gain_reg = ov7725_gain_q4_to_reg((uint16_t)needed_q4);
        }
    }
    else if (OV7725_DIAL_IS_AUTO(dial_pos))
    {
        if (auto_aec > OV7725_PREVIEW_SLOW_AEC)
        {
            /* Zone 4 slow AUTO shutter (MIN AUTO SHT 1/25..1/8): keep 15F preview via GAIN + LUT boost */
            prev_aec   = OV7725_PREVIEW_SLOW_AEC;
            prev_dummy = 0U;

            uint32_t base_q4   = ov7725_gain_reg_to_q4(base_gain_reg);
            uint32_t needed_q4 = (base_q4 * (uint32_t)auto_aec) / (uint32_t)prev_aec;
            if (needed_q4 > 496U)
            {
                prev_gain_reg = 0xFFU;
                uint32_t dig = (needed_q4 * 256UL) / 496UL;
                if (dig > 1024UL) dig = 1024UL;
                digital_q8 = (uint16_t)dig;
            }
            else
            {
                prev_gain_reg = ov7725_gain_q4_to_reg((uint16_t)needed_q4);
            }
        }
        else
        {
            prev_aec = auto_aec;
            if (prev_aec < OV7725_AUTO_MIN_AEC) prev_aec = OV7725_AUTO_MIN_AEC;
            if (prev_aec > 490U)
            {
                prev_dummy = (uint16_t)(prev_aec - 460U);
            }
        }
    }
    else
    {
        /* Shutters 0..9 (1/8000..1/25): exact capture lines & DM_LN=0 at CLKRC=0x81 */
        prev_aec   = s_shutter_aec_tbl[dial_pos];
        prev_dummy = s_shutter_dummy_tbl[dial_pos];
    }

    /* Only write registers that actually changed; never rewrite COM5 (leave reset default 0x01) */
    if (!s_raw_cache_valid)
    {
        ov7725_write_reg(COM8, 0x00U);
    }
    if (!s_raw_cache_valid || s_raw_last_clkrc != OV7725_CLKRC_FAST)
    {
        ov7725_write_reg(CLKRC, OV7725_CLKRC_FAST);
        s_raw_last_clkrc = OV7725_CLKRC_FAST;
    }
    if (!s_raw_cache_valid || s_raw_last_dummy != prev_dummy)
    {
        ov7725_write_reg(DM_LNH, (uint8_t)((prev_dummy >> 8) & 0xFFU));
        ov7725_write_reg(DM_LNL, (uint8_t)(prev_dummy & 0xFFU));
        s_raw_last_dummy = prev_dummy;
    }
    if (!s_raw_cache_valid || s_raw_last_aec != prev_aec)
    {
        if (!s_raw_cache_valid || ((s_raw_last_aec >> 8) != (prev_aec >> 8)))
        {
            ov7725_write_reg(AECH, (uint8_t)((prev_aec >> 8) & 0xFFU));
        }
        ov7725_write_reg(AEC, (uint8_t)(prev_aec & 0xFFU));
        s_raw_last_aec = prev_aec;
    }
    if (!s_raw_cache_valid || s_raw_last_gain != prev_gain_reg)
    {
        ov7725_write_reg(GAIN, prev_gain_reg);
        s_raw_last_gain = prev_gain_reg;
    }
    s_raw_cache_valid = 1U;

    return digital_q8;
}

void ov7725_format_shutter_value(uint8_t dial_pos, uint16_t auto_aec, char *buf, uint8_t buf_len)
{
    if (dial_pos >= OV7725_SHUTTER_COUNT) dial_pos = 15U;
    if (!OV7725_DIAL_IS_AUTO(dial_pos))
    {
        snprintf(buf, buf_len, "%s", s_shutter_label_tbl[dial_pos]);
        return;
    }
    /* Exact shutter speed at COM4=0x41, CLKRC=0x81 (7,653 lines/sec) */
    if (auto_aec < 1U) auto_aec = 1U;
    if (auto_aec == 1U)
    {
        snprintf(buf, buf_len, "1/7600");
        return;
    }
    if (auto_aec == 2U)
    {
        snprintf(buf, buf_len, "1/3800");
        return;
    }
    uint32_t denom = (OV7725_LINES_PER_SEC + (auto_aec / 2U)) / auto_aec;
    if (denom >= 1000UL)
        snprintf(buf, buf_len, "1/%u", (unsigned int)(((denom + 50UL) / 100UL) * 100UL));
    else if (denom >= 100UL)
        snprintf(buf, buf_len, "1/%u", (unsigned int)(((denom + 5UL) / 10UL) * 10UL));
    else if (denom >= 2UL)
        snprintf(buf, buf_len, "1/%u", (unsigned int)denom);
    else
        snprintf(buf, buf_len, "1s");
}

uint16_t ov7725_snap_iso(uint16_t gain_q4)
{
    static const uint16_t s_iso_steps[16] = {
        100U, 125U, 160U, 200U, 250U, 320U, 400U, 500U,
        640U, 800U, 1000U, 1250U, 1600U, 2000U, 2500U, 3200U
    };
    uint32_t iso = ((uint32_t)gain_q4 * 100UL + 8UL) / 16UL;
    uint16_t best = s_iso_steps[0];
    uint32_t best_diff = 10000UL;
    for (uint8_t i = 0U; i < 16U; i++)
    {
        uint32_t d = (iso > s_iso_steps[i]) ? (iso - s_iso_steps[i]) : (s_iso_steps[i] - iso);
        if (d < best_diff)
        {
            best_diff = d;
            best = s_iso_steps[i];
        }
    }
    return best;
}

/* Format ISO value (1/3-stop clean steps in AUTO mode: 100, 125, 160, 200, ... 3200) */
void ov7725_format_iso_value(uint8_t iso_idx, uint16_t auto_gain_q4, char *buf, uint8_t buf_len)
{
    if (iso_idx > 0U && iso_idx < OV7725_ISO_COUNT)
    {
        snprintf(buf, buf_len, "%s", s_iso_label_tbl[iso_idx]);
        return;
    }
    snprintf(buf, buf_len, "%u", (unsigned int)ov7725_snap_iso(auto_gain_q4));
}

void ov7725_apply_raw_exposure(uint8_t dial_pos, uint8_t iso_idx, uint16_t auto_aec, uint8_t auto_gain)
{
    if (dial_pos >= OV7725_SHUTTER_COUNT) dial_pos = 15U;
    if (iso_idx  >= OV7725_ISO_COUNT)     iso_idx  = 0U;

    /* Single datasheet-compliant clock (CLKRC=0x81, 7,653 lines/s) across all shutters 1/8000..2s */
    if (!s_raw_cache_valid || s_raw_last_clkrc != OV7725_CLKRC_VAL)
    {
        ov7725_write_reg(CLKRC, OV7725_CLKRC_VAL);
        s_raw_last_clkrc = OV7725_CLKRC_VAL;
    }
    if (!s_raw_cache_valid)
    {
        ov7725_write_reg(COM8, 0x00U);
    }

    uint16_t lines = OV7725_DIAL_IS_AUTO(dial_pos) ? auto_aec : s_shutter_aec_tbl[dial_pos];
    if (lines < 1U) lines = 1U;
    uint16_t dummy = 0U;
    if (!OV7725_DIAL_IS_AUTO(dial_pos))
    {
        dummy = s_shutter_dummy_tbl[dial_pos];
    }
    else if (lines > 490U)
    {
        dummy = (uint16_t)(lines - 460U);
    }
    uint8_t gain = (iso_idx == 0U) ? auto_gain : s_iso_gain_tbl[iso_idx];

    ov7725_write_reg(DM_LNH, (uint8_t)((dummy >> 8) & 0xFFU));
    ov7725_write_reg(DM_LNL, (uint8_t)(dummy & 0xFFU));
    ov7725_write_reg(AECH,   (uint8_t)((lines >> 8) & 0xFFU));
    ov7725_write_reg(AEC,    (uint8_t)(lines & 0xFFU));
    ov7725_write_reg(GAIN,   gain);

    s_raw_last_dummy  = dummy;
    s_raw_last_aec    = lines;
    s_raw_last_gain   = gain;
    s_raw_cache_valid = 1U;
}

uint32_t ov7725_apply_exact_lines(uint32_t fast_lines, uint8_t gain_reg, uint8_t *out_is_slow_clk)
{
    if (fast_lines < 1UL) fast_lines = 1UL;
    if (fast_lines > OV7725_MAX_FAST_LINES) fast_lines = OV7725_MAX_FAST_LINES;

    /* Single clock (CLKRC=0x81, 7,653 lines/s): full 1..15,306 lines (2.0s) fits 16-bit AEC/DM_LN */
    const uint8_t  clkrc  = OV7725_CLKRC_VAL;
    const uint16_t lines  = (uint16_t)fast_lines;
    const uint16_t dummy  = (lines > 490U) ? (uint16_t)(lines - 460U) : 0U;
    const uint8_t  clk_changed = (!s_raw_cache_valid || s_raw_last_clkrc != clkrc) ? 1U : 0U;

    if (!s_raw_cache_valid)
    {
        ov7725_write_reg(COM8, 0x00U);
    }
    if (clk_changed)
    {
        ov7725_write_reg(CLKRC, clkrc);
        s_raw_last_clkrc = clkrc;
    }
    if (clk_changed || s_raw_last_dummy != dummy)
    {
        ov7725_write_reg(DM_LNH, (uint8_t)((dummy >> 8) & 0xFFU));
        ov7725_write_reg(DM_LNL, (uint8_t)(dummy & 0xFFU));
        s_raw_last_dummy = dummy;
    }
    if (clk_changed || s_raw_last_aec != lines)
    {
        if (clk_changed || ((s_raw_last_aec >> 8) != (lines >> 8)))
        {
            ov7725_write_reg(AECH, (uint8_t)((lines >> 8) & 0xFFU));
        }
        ov7725_write_reg(AEC, (uint8_t)(lines & 0xFFU));
        s_raw_last_aec = lines;
    }
    if (!s_raw_cache_valid || s_raw_last_gain != gain_reg)
    {
        ov7725_write_reg(GAIN, gain_reg);
        s_raw_last_gain = gain_reg;
    }
    s_raw_cache_valid = 1U;

    if (out_is_slow_clk != NULL)
    {
        *out_is_slow_clk = 0U;
    }
    return (uint32_t)lines;
}

uint8_t ov7725_get_active_gain_x(void)
{
    uint8_t reg = s_raw_cache_valid ? s_raw_last_gain : 0U;
    uint32_t mult = 1UL;
    if (reg & 0x10U) mult <<= 1;
    if (reg & 0x20U) mult <<= 1;
    if (reg & 0x40U) mult <<= 1;
    if (reg & 0x80U) mult <<= 1;
    uint32_t gx = (mult * (16UL + (uint32_t)(reg & 0x0FU)) + 8UL) >> 4;
    if (gx < 1UL)  gx = 1UL;
    if (gx > 32UL) gx = 32UL;
    return (uint8_t)gx;
}

uint16_t ov7725_get_active_aec_fast(void)
{
    if (!s_raw_cache_valid || s_raw_last_clkrc != OV7725_CLKRC_VAL || s_raw_last_dummy != 0U)
    {
        return 500U;
    }
    if (s_raw_last_aec < 1U)   return 1U;
    if (s_raw_last_aec > 500U) return 500U;
    return s_raw_last_aec;
}

uint16_t ov7725_get_active_gain_q4(void)
{
    return s_raw_cache_valid ? ov7725_gain_reg_to_q4(s_raw_last_gain) : 16U;
}

void ov7725_set_blc_target(uint8_t tgt_reg)
{
    /* OV7725 Datasheet: TGT_B/R/Gb/Gr = 0x80 + target (1 LSB = 16 ADU @ 12-bit, 0x80 = reset default) */
    ov7725_write_reg(TGT_B,  tgt_reg);
    ov7725_write_reg(TGT_R,  tgt_reg);
    ov7725_write_reg(TGT_Gb, tgt_reg);
    ov7725_write_reg(TGT_Gr, tgt_reg);
}

void ov7725_set_sleep(uint8_t enable)
{
    /* COM2[4]: Soft Sleep Mode (IDDS-SCCB ~1mA; COM3=0xD0 tri-states PCLK/data, COM4=0x01 stops 4x PLL) */
    if (enable)
    {
        sccb_init();
        ov7725_write_reg(COM3, 0xD0U);
        ov7725_write_reg(COM4, 0x01U); /* Bypass 4x PLL before sleep to cut internal PLL draw */
        ov7725_write_reg(COM2, 0x10U); /* Soft sleep + 1x drive */
    }
    else
    {
        ov7725_write_reg(COM2, 0x00U); /* Normal mode + 1x drive */
        ov7725_write_reg(COM4, 0x41U); /* Restore 4x PLL (F_int=12MHz, 6MHz PCLK @CLKRC=0x81) */
        delay_ms(2);
        s_raw_cache_valid = 0U;
    }
}











