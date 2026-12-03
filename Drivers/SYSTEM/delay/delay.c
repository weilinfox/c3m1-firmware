/**
 ****************************************************************************************************
 * @file        delay.c
 * @author      正点原子团队(ALIENTEK)
 * @version     V1.1
 * @date        2023-02-25
 * @brief       使用SysTick的普通计数模式对延迟进行管理(支持ucosii)
 *              提供delay_init初始化函数， delay_us和delay_ms等延时函数
 * @license     Copyright (c) 2022-2032, 广州市星翼电子科技有限公司
 ****************************************************************************************************
 * @attention
 *
 * 实验平台:正点原子 STM32F103开发板
 * 在线视频:www.yuanzige.com
 * 技术论坛:www.openedv.com
 * 公司网址:www.alientek.com
 * 购买地址:openedv.taobao.com
 *
 * 修改说明
 * V1.0 20230206
 * 第一次发布
 * V1.1 20230225
 * 修改SYS_SUPPORT_OS部分代码, 默认仅支持UCOSII 2.93.01版本, 其他OS请参考实现
 * 修改delay_init不再使用8分频,全部统一使用MCU时钟
 * 修改delay_us使用时钟摘取法延时, 兼容OS
 * 修改delay_ms直接使用delay_us延时实现.
 *
 ****************************************************************************************************
 */

#include "main.h"
#include "delay.h"

static uint32_t g_fac_us = 72UL;

void delay_init(uint16_t sysclk)
{
    g_fac_us = (sysclk > 0U) ? (uint32_t)sysclk : 1UL;
}

void delay_us(uint32_t nus)
{
    uint32_t fac = (g_fac_us > 0UL) ? g_fac_us : 1UL;

    /* Safe busy-loop fallback if SysTick is disabled (e.g. deep sleep / HSI mode) */
    if ((SysTick->CTRL & SysTick_CTRL_ENABLE_Msk) == 0UL || SysTick->LOAD == 0UL)
    {
        uint32_t loops = (nus * fac + 3UL) >> 2;
        while (loops--)
        {
            __NOP();
        }
        return;
    }

    /* Chunk to <= 10,000 us per iteration so (chunk * fac) never overflows uint32_t */
    uint32_t reload = SysTick->LOAD + 1UL;
    while (nus > 0UL)
    {
        uint32_t chunk = (nus > 10000UL) ? 10000UL : nus;
        uint32_t ticks = chunk * fac;
        uint32_t told  = SysTick->VAL;
        uint32_t tcnt  = 0UL;
        while (tcnt < ticks)
        {
            uint32_t tnow = SysTick->VAL;
            if (tnow != told)
            {
                tcnt += (tnow < told) ? (told - tnow) : (reload - tnow + told);
                told = tnow;
            }
        }
        nus -= chunk;
    }
}

void delay_ms(uint32_t nms)
{
    while (nms > 0UL)
    {
        uint32_t chunk = (nms > 1000UL) ? 1000UL : nms;
        delay_us(chunk * 1000UL);
        nms -= chunk;
    }
}












