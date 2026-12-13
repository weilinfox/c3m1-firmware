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
        ov7725_write_reg(ov7725_init_reg_tbRAW[i][0], ov7725_init_reg_tbRAW[i][1]);
    }
    s_raw_cache_valid = 0U;
    return 0U;
}

/* ==================== C3M1 曝光/ISO/4X对焦放大控制 ==================== */

/* 16 档快门拨盘映射表 (COM4=0x81 6x PLL, 12MHz XCLK, 18MHz PCLK):
 *   0..8  = 高速手动档 (1/8000..1/50): CLKRC=0x00 (22,959 行/秒, 45fps 基准), 精确物理曝光时间
 *   9..14 = 慢门手动档 (1/25..2s): 拍照瞬间切 CLKRC=0x01 (11,480 行/秒, 2s=22959 行)
 *   15    = AUTO 自动测光档 (CLKRC=0x00, 1..459 行 = 1/23000..1/50s, 全程 DM_LN=0)
 */
#define OV7725_DIAL_IS_AUTO(pos)  ((pos) >= 15U)

static const uint16_t s_shutter_aec_tbl[OV7725_SHUTTER_COUNT] = {
    0x0003, /* 0:  1/8000 (3 lines   @22.96kHz = 1/7653s) */
    0x0006, /* 1:  1/4000 (6 lines   = 1/3826s) */
    0x000B, /* 2:  1/2000 (11 lines  = 1/2087s) */
    0x0017, /* 3:  1/1000 (23 lines  = 1/998s)  */
    0x002E, /* 4:  1/500  (46 lines  = 1/499s)  */
    0x004D, /* 5:  1/300  (77 lines  = 1/298s)  */
    0x0099, /* 6:  1/150  (153 lines = 1/150s)  */
    0x00E6, /* 7:  1/100  (230 lines = 1/100s)  */
    0x01CB, /* 8:  1/50   (459 lines = 1/50s, fits in 45fps DM_LN=0!) */
    0x01CB, /* 9:  1/25   (459 lines   @11.48kHz CLKRC=0x01, preview stays 15F!) */
    0x059B, /* 10: 1/8    (1435 lines  @11.48kHz CLKRC=0x01) */
    0x0B36, /* 11: 1/4    (2870 lines  @11.48kHz CLKRC=0x01) */
    0x166C, /* 12: 1/2    (5740 lines  @11.48kHz CLKRC=0x01) */
    0x2CD8, /* 13: 1s     (11480 lines @11.48kHz CLKRC=0x01) */
    0x59AF, /* 14: 2s     (22959 lines @11.48kHz CLKRC=0x01) */
    0x0000  /* 15: AUTO   */
};

/* 附加哑行数 (DM_LNH/DM_LNL: 保证总帧行数 510 + dummy > AEC) */
static const uint16_t s_shutter_dummy_tbl[OV7725_SHUTTER_COUNT] = {
    0x0000, /* 0:  1/8000 */
    0x0000, /* 1:  1/4000 */
    0x0000, /* 2:  1/2000 */
    0x0000, /* 3:  1/1000 */
    0x0000, /* 4:  1/500  */
    0x0000, /* 5:  1/300  */
    0x0000, /* 6:  1/150  */
    0x0000, /* 7:  1/100  */
    0x0000, /* 8:  1/50   (459 < 510 -> DM_LN=0, full 45fps!) */
    0x0000, /* 9:  1/25   (459 < 510 @ CLKRC=0x01 -> DM_LN=0!) */
    0x03D9, /* 10: 1/8    (+985 lines @ CLKRC=0x01) */
    0x0974, /* 11: 1/4    (+2420 lines @ CLKRC=0x01) */
    0x14AA, /* 12: 1/2    (+5290 lines @ CLKRC=0x01) */
    0x2B16, /* 13: 1s     (+11030 lines @ CLKRC=0x01) */
    0x57ED, /* 14: 2s     (+22509 lines @ CLKRC=0x01) */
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
    return (dial_pos >= 9U && dial_pos <= 14U) ? 1U : 0U;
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

/* Equivalent manual shutter exposure lines normalized to CLKRC=0x00 (22,959 lines/s) */
uint32_t ov7725_get_manual_aec_fast(uint8_t dial_pos)
{
    if (dial_pos >= OV7725_SHUTTER_COUNT || OV7725_DIAL_IS_AUTO(dial_pos))
    {
        return 230UL;
    }
    uint32_t lines = (uint32_t)s_shutter_aec_tbl[dial_pos];
    if (ov7725_is_slow_shutter(dial_pos))
    {
        lines <<= 1;
    }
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
 * Always-RAW live viewfinder exposure setter (CLKRC=0x00, 60fps base, 15.7ms rolling shutter):
 *   - For fast shutters (0..9: 1/8000..1/25) and AUTO (15), applies EXACT capture
 *     AEC/DM_LN/GAIN so shutter lag is 0..17ms and exposure simulation is 100% physical.
 *   - For slow shutters (10..14: 1/8s..2s), caps preview exposure at OV7725_PREVIEW_MAX_AEC
 *     (~1/30s = 33ms sensor period, keeping viewfinder >=15fps smooth) and compensates
 *     brightness via temporary hardware GAIN + returned digital LUT boost (Q8: 256..1024).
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
        /* Slow shutter live-view boost: keep sensor at full 60fps (DM_LN=0, 500 lines -> 16F!) */
        uint32_t target_aec_fast = (uint32_t)s_shutter_aec_tbl[dial_pos] * 2UL;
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
        /* Fast shutters 0..8: exact capture lines & dummy at CLKRC=0x00 */
        prev_aec   = s_shutter_aec_tbl[dial_pos];
        prev_dummy = s_shutter_dummy_tbl[dial_pos];
    }

    /* Only write registers that actually changed; NEVER touch CLKRC unless clock mode changed! */
    if (!s_raw_cache_valid)
    {
        ov7725_write_reg(COM8, 0x02U);
        ov7725_write_reg(COM5, 0x00U);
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
    /* Exact shutter speed at COM4=0x81, CLKRC=0x00 (22,959 lines/sec) */
    if (auto_aec < 1U) auto_aec = 1U;
    if (auto_aec == 1U)
    {
        snprintf(buf, buf_len, "1/23000");
        return;
    }
    if (auto_aec == 2U)
    {
        snprintf(buf, buf_len, "1/11500");
        return;
    }
    uint32_t denom = (22959UL + (auto_aec / 2U)) / auto_aec;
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

    /* Slow shutters (9..14: 1/25..2s) drop CLKRC to 0x81 (11,480 lines/s) so 2s fits 16-bit AEC/DM_LN */
    uint8_t clkrc = ov7725_is_slow_shutter(dial_pos) ? OV7725_CLKRC_SLOW : OV7725_CLKRC_FAST;
    ov7725_write_reg(CLKRC, clkrc);
    ov7725_write_reg(COM8,  0x02U);
    ov7725_write_reg(COM5,  0x00U);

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

    s_raw_last_clkrc  = clkrc;
    s_raw_last_dummy  = dummy;
    s_raw_last_aec    = lines;
    s_raw_last_gain   = gain;
    s_raw_cache_valid = 1U;
}

uint32_t ov7725_apply_exact_lines(uint32_t fast_lines, uint8_t gain_reg, uint8_t *out_is_slow_clk)
{
    if (fast_lines < 1UL) fast_lines = 1UL;
    if (fast_lines > OV7725_MAX_FAST_LINES) fast_lines = OV7725_MAX_FAST_LINES;

    /* Use CLKRC=0x80 (22,959 lines/s, fast 22ms readout) up to ~0.70s; CLKRC=0x81 up to 2.0s */
    uint8_t  clkrc;
    uint16_t lines;
    uint32_t actual_fast;
    if (fast_lines <= 16000UL)
    {
        clkrc       = OV7725_CLKRC_FAST;
        lines       = (uint16_t)fast_lines;
        actual_fast = (uint32_t)lines;
    }
    else
    {
        clkrc       = OV7725_CLKRC_SLOW;
        uint32_t hl = (fast_lines + 1UL) >> 1;
        if (hl < 1UL)     hl = 1UL;
        if (hl > 22959UL) hl = 22959UL;
        lines       = (uint16_t)hl;
        actual_fast = (uint32_t)lines * 2UL;
    }

    uint16_t dummy = (lines > 490U) ? (uint16_t)(lines - 460U) : 0U;
    uint8_t  clk_changed = (!s_raw_cache_valid || s_raw_last_clkrc != clkrc) ? 1U : 0U;

    /* Avoid rewriting unchanged CLKRC/COM8/COM5/DM_LN/GAIN so OV7725 timing stays glitch-free */
    if (!s_raw_cache_valid)
    {
        ov7725_write_reg(COM8, 0x02U);
        ov7725_write_reg(COM5, 0x00U);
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
        *out_is_slow_clk = (clkrc != OV7725_CLKRC_FAST) ? 1U : 0U;
    }
    return actual_fast;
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
    if (!s_raw_cache_valid || s_raw_last_clkrc != 0x00U || s_raw_last_dummy != 0U)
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

void ov7725_set_sleep(uint8_t enable)
{
    /* COM2[4]: Soft Sleep Mode (IDDS-SCCB ~1mA; COM3=0xD0 tri-states PCLK/data, COM4=0x01 stops 6x PLL) */
    if (enable)
    {
        sccb_init();
        ov7725_write_reg(COM3, 0xD0U);
        ov7725_write_reg(COM4, 0x01U); /* Bypass 6x PLL before sleep to cut internal PLL draw */
        ov7725_write_reg(COM2, 0x11U);
    }
    else
    {
        ov7725_write_reg(COM2, 0x01U);
        ov7725_write_reg(COM4, 0x81U); /* Restore 6x PLL (18 MHz PCLK / 45 fps); settles during 120ms LCD SLPOUT */
        s_raw_cache_valid = 0U;
    }
}











