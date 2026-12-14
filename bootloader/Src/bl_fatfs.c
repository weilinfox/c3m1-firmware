/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        bl_fatfs.c
 * @brief       Bootloader FatFs driver linkage & runtime get_fattime callback hook (zero unused FATFS/FIL RAM).
 */

#include "fatfs.h"
#include "c3m1_bl_api.h"

uint8_t retSD;
char    SDPath[4];

static c3m1_fattime_cb_t s_fattime_cb = NULL;

void MX_FATFS_Init(void)
{
    static uint8_t s_linked = 0U;
    if (!s_linked)
    {
        retSD = FATFS_LinkDriver(&SD_Driver, SDPath);
        if (retSD == 0U)
        {
            s_linked = 1U;
        }
    }
}

void bl_set_fattime_cb(c3m1_fattime_cb_t cb)
{
    s_fattime_cb = cb;
}

DWORD get_fattime(void)
{
    if (s_fattime_cb != NULL)
    {
        return (DWORD)s_fattime_cb();
    }
    /* Fallback timestamp during Bootloader-only file rename: 2026-01-01 00:00:00 */
    return ((DWORD)(2026UL - 1980UL) << 25) | (1UL << 21) | (1UL << 16);
}
