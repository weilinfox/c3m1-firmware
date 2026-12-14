/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        diskio.c
 * @brief       FatFs R0.15a low-level SDIO disk I/O glue for C3M1 (single logical drive 0).
 *
 * Bridges ChaN FatFs R0.15a directly to BSP_SD_* (DMA2 SDIO in Core/Src/sdio.c)
 * with hot-plug re-initialization, transient write-busy waiting with fast card-removal
 * bailout, LBA_t sector addressing (up to 2 TB exFAT), and GET_BLOCK_SIZE = 1
 * sector for in-camera f_mkfs().
 */

#include <stddef.h>
#include <stdint.h>

#include "ff.h"
#include "diskio.h"
#include "bsp_driver_sd.h"

#define C3M1_SD_STATUS_WAIT_MS  250U
#define C3M1_SD_IO_WAIT_MS      1000U

static volatile DSTATUS s_disk_stat = STA_NOINIT;

static uint8_t wait_card_ready(uint32_t timeout_ms)
{
    uint32_t t0 = HAL_GetTick();
    while (BSP_SD_GetCardState() != SD_TRANSFER_OK)
    {
        if (BSP_SD_IsDetected() != SD_PRESENT)
        {
            s_disk_stat = STA_NOINIT | STA_NODISK;
            return 0U;
        }
        if ((HAL_GetTick() - t0) >= timeout_ms)
        {
            return 0U;
        }
    }
    return 1U;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    if (pdrv != 0U)
    {
        return STA_NOINIT;
    }

    if (BSP_SD_IsDetected() != SD_PRESENT)
    {
        s_disk_stat = STA_NOINIT | STA_NODISK;
        return s_disk_stat;
    }

    s_disk_stat = STA_NOINIT;
    /* Always delegate to BSP_SD_Init so SD hot-plug / card swap re-initializes cleanly */
    if (BSP_SD_Init() == MSD_OK)
    {
        s_disk_stat = 0U;
    }
    return s_disk_stat;
}

DSTATUS disk_status(BYTE pdrv)
{
    if (pdrv != 0U)
    {
        return STA_NOINIT;
    }

    if (BSP_SD_IsDetected() != SD_PRESENT)
    {
        s_disk_stat = STA_NOINIT | STA_NODISK;
        return s_disk_stat;
    }

    if ((s_disk_stat & STA_NOINIT) != 0U)
    {
        s_disk_stat = STA_NOINIT;
        return s_disk_stat;
    }

    /* Wait briefly for transient card-internal write busy instead of falsely flagging STA_NOINIT */
    if (!wait_card_ready(C3M1_SD_STATUS_WAIT_MS))
    {
        if (BSP_SD_IsDetected() != SD_PRESENT)
        {
            s_disk_stat = STA_NOINIT | STA_NODISK;
        }
        else
        {
            s_disk_stat = STA_NOINIT;
        }
        return s_disk_stat;
    }

    return s_disk_stat;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0U || buff == NULL || count == 0U ||
        ((uint64_t)sector + (uint64_t)count) > 0x100000000ULL)
    {
        return RES_PARERR;
    }
    if ((s_disk_stat & STA_NOINIT) != 0U)
    {
        return RES_NOTRDY;
    }

    if (BSP_SD_ReadBlocks((uint32_t *)buff, (uint32_t)sector,
                          (uint32_t)count, SD_DATATIMEOUT) != MSD_OK)
    {
        if (BSP_SD_IsDetected() != SD_PRESENT)
        {
            s_disk_stat = STA_NOINIT | STA_NODISK;
        }
        return RES_ERROR;
    }

    return wait_card_ready(C3M1_SD_IO_WAIT_MS) ? RES_OK : RES_ERROR;
}

#if !FF_FS_READONLY
DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0U || buff == NULL || count == 0U ||
        ((uint64_t)sector + (uint64_t)count) > 0x100000000ULL)
    {
        return RES_PARERR;
    }
    if ((s_disk_stat & STA_NOINIT) != 0U)
    {
        return RES_NOTRDY;
    }

    if (BSP_SD_WriteBlocks((uint32_t *)(uintptr_t)buff, (uint32_t)sector,
                           (uint32_t)count, SD_DATATIMEOUT) != MSD_OK)
    {
        if (BSP_SD_IsDetected() != SD_PRESENT)
        {
            s_disk_stat = STA_NOINIT | STA_NODISK;
        }
        return RES_ERROR;
    }

    return wait_card_ready(C3M1_SD_IO_WAIT_MS) ? RES_OK : RES_ERROR;
}
#endif /* !FF_FS_READONLY */

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    BSP_SD_CardInfo info;

    if (pdrv != 0U)
    {
        return RES_PARERR;
    }
    if ((s_disk_stat & STA_NOINIT) != 0U)
    {
        return RES_NOTRDY;
    }

    switch (cmd)
    {
        case CTRL_SYNC:
            return wait_card_ready(C3M1_SD_IO_WAIT_MS) ? RES_OK : RES_ERROR;

        case GET_SECTOR_COUNT:
            if (buff == NULL)
            {
                return RES_PARERR;
            }
            BSP_SD_GetCardInfo(&info);
            *(LBA_t *)buff = (LBA_t)info.LogBlockNbr;
            return RES_OK;

        case GET_SECTOR_SIZE:
            if (buff == NULL)
            {
                return RES_PARERR;
            }
            BSP_SD_GetCardInfo(&info);
            *(WORD *)buff = (WORD)info.LogBlockSize;
            return RES_OK;

        case GET_BLOCK_SIZE:
            if (buff == NULL)
            {
                return RES_PARERR;
            }
            *(DWORD *)buff = 1UL; /* Erase block size in sectors (required by f_mkfs) */
            return RES_OK;

        default:
            return RES_PARERR;
    }
}
