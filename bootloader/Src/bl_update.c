/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        bl_update.c
 * @brief       App Flash CRC-32 verifier & power-safe SD-card .c3fw upgrade engine.
 */

#include "bl_update.h"
#include "main.h"
#include "sdio.h"
#include "fatfs.h"
#include <string.h>

/* All Bootloader update buffers live in .bl_scratch (0x20001600..), reclaimed by App on jump */
static FATFS   s_bl_fs  __attribute__((section(".bl_scratch"), aligned(4)));
static FIL     s_bl_fil __attribute__((section(".bl_scratch"), aligned(4)));
static DIR     s_bl_dir __attribute__((section(".bl_scratch"), aligned(4)));
static FILINFO s_bl_fno __attribute__((section(".bl_scratch"), aligned(4)));
static uint8_t s_bl_buf[4096] __attribute__((section(".bl_scratch"), aligned(4)));

static uint8_t bl_has_c3fw_ext(const char *name)
{
    size_t len = strlen(name);
    if (len < 6U || len >= BL_FW_NAME_MAX)
    {
        return 0U;
    }
    const char *ext = name + (len - 5U);
    return (ext[0] == '.' &&
            (ext[1] == 'c' || ext[1] == 'C') &&
            ext[2] == '3' &&
            (ext[3] == 'f' || ext[3] == 'F') &&
            (ext[4] == 'w' || ext[4] == 'W')) ? 1U : 0U;
}

uint8_t bl_scan_sd_packages(char out_names[BL_FW_MAX_FILES][BL_FW_NAME_MAX])
{
    uint8_t count = 0U;

    if (out_names == NULL || !sd_card_is_present())
    {
        return 0U;
    }

    MX_FATFS_Init();
    if (MX_SDIO_SD_Init() != 0U)
    {
        return 0U;
    }
    if (f_mount(&s_bl_fs, "0:", 1) != FR_OK)
    {
        (void)f_mount(NULL, "0:", 0);
        MX_SDIO_SD_DeInit();
        return 0U;
    }

    if (f_opendir(&s_bl_dir, C3M1_FW_SD_DIR) == FR_OK)
    {
        for (;;)
        {
            if (f_readdir(&s_bl_dir, &s_bl_fno) != FR_OK || s_bl_fno.fname[0] == '\0')
            {
                break;
            }
            if ((s_bl_fno.fattrib & (AM_DIR | AM_HID | AM_SYS)) != 0U ||
                s_bl_fno.fname[0] == '.')
            {
                continue;
            }
            if (!bl_has_c3fw_ext(s_bl_fno.fname))
            {
                continue;
            }

            /* Streaming insertion sort: keep lexicographically first BL_FW_MAX_FILES names */
            uint8_t pos = count;
            while (pos > 0U && strcmp(s_bl_fno.fname, out_names[pos - 1U]) < 0)
            {
                pos--;
            }
            if (pos < BL_FW_MAX_FILES)
            {
                uint8_t end = (count < BL_FW_MAX_FILES) ? count : (BL_FW_MAX_FILES - 1U);
                for (uint8_t j = end; j > pos; j--)
                {
                    memcpy(out_names[j], out_names[j - 1U], BL_FW_NAME_MAX);
                }
                size_t nlen = strlen(s_bl_fno.fname);
                if (nlen >= BL_FW_NAME_MAX)
                {
                    nlen = BL_FW_NAME_MAX - 1U;
                }
                memcpy(out_names[pos], s_bl_fno.fname, nlen);
                out_names[pos][nlen] = '\0';
                if (count < BL_FW_MAX_FILES)
                {
                    count++;
                }
            }
        }
        (void)f_closedir(&s_bl_dir);
    }

    (void)f_mount(NULL, "0:", 0);
    MX_SDIO_SD_DeInit();
    return count;
}

uint8_t bl_verify_app_in_flash(const c3m1_app_hdr_t **out_hdr)
{
    const uint32_t msp = *(const volatile uint32_t *)(C3M1_FLASH_APP_BASE + 0UL);
    const uint32_t rst = *(const volatile uint32_t *)(C3M1_FLASH_APP_BASE + 4UL);
    const c3m1_app_hdr_t *hdr = (const c3m1_app_hdr_t *)C3M1_APP_HDR_ADDR;

    if (out_hdr != NULL)
    {
        *out_hdr = NULL;
    }

    if (msp < (C3M1_SRAM_APP_BASE + 0x400UL) || msp > C3M1_SRAM_END || (msp & 7UL) != 0UL)
    {
        return 0U;
    }
    if ((rst & 1UL) == 0UL || rst < (C3M1_FLASH_APP_BASE + C3M1_APP_HDR_OFFSET + sizeof(c3m1_app_hdr_t)) ||
        rst >= C3M1_FLASH_APP_END)
    {
        return 0U;
    }
    if (hdr->magic != C3M1_APP_HDR_MAGIC || hdr->hdr_version != C3M1_APP_HDR_VERSION ||
        hdr->target_addr != C3M1_FLASH_APP_BASE)
    {
        return 0U;
    }
    if (hdr->image_size < (C3M1_APP_HDR_OFFSET + sizeof(c3m1_app_hdr_t)) ||
        hdr->image_size > C3M1_FLASH_APP_SIZE || (hdr->image_size & 3UL) != 0UL)
    {
        return 0U;
    }
    if (hdr->min_bl_abi_major != C3M1_BL_ABI_MAJOR || hdr->min_bl_abi_minor > C3M1_BL_ABI_MINOR)
    {
        return 0U;
    }

    /* Compute IEEE CRC-32 over App Flash with image_crc32 field at offset 0x210 treated as 0 */
    extern uint32_t bl_crc32_update(uint32_t crc, const uint8_t *buf, uint32_t len);
    const uint8_t *base   = (const uint8_t *)C3M1_FLASH_APP_BASE;
    const uint32_t crc_off = C3M1_APP_HDR_OFFSET + (uint32_t)offsetof(c3m1_app_hdr_t, image_crc32);
    const uint8_t  zeros[4] = { 0U, 0U, 0U, 0U };
    uint32_t crc = 0UL;
    crc = bl_crc32_update(crc, base, crc_off);
    crc = bl_crc32_update(crc, zeros, 4U);
    crc = bl_crc32_update(crc, base + crc_off + 4U, hdr->image_size - (crc_off + 4U));

    if (crc != hdr->image_crc32)
    {
        return 0U;
    }
    if (out_hdr != NULL)
    {
        *out_hdr = hdr;
    }
    return 1U;
}

bl_upd_status_t bl_run_sd_update_file(const char *sd_path, uint8_t rename_done,
                                      uint16_t bat_mv, bl_progress_cb_t prog_cb,
                                      c3m1_fw_pkg_hdr_t *out_pkg_hdr)
{
    bl_upd_status_t st = BL_UPD_OK;
    uint8_t file_open  = 0U;
    uint8_t mounted    = 0U;
    const char *path   = (sd_path != NULL && sd_path[0] != '\0') ? sd_path : C3M1_FW_SD_PATH;

    if (!sd_card_is_present())
    {
        return BL_UPD_ERR_NO_SD;
    }

    MX_FATFS_Init();
    if (MX_SDIO_SD_Init() != 0U)
    {
        return BL_UPD_ERR_SD_INIT;
    }
    if (f_mount(&s_bl_fs, "0:", 1) != FR_OK)
    {
        (void)f_mount(NULL, "0:", 0);
        MX_SDIO_SD_DeInit();
        return BL_UPD_ERR_MOUNT;
    }
    mounted = 1U;

    if (f_open(&s_bl_fil, path, FA_READ) != FR_OK)
    {
        st = BL_UPD_ERR_NO_FILE;
        goto cleanup;
    }
    file_open = 1U;

    /* 1. Read & verify 64-byte C3FW package header */
    c3m1_fw_pkg_hdr_t pkg;
    UINT br = 0U;
    if (f_read(&s_bl_fil, &pkg, sizeof(pkg), &br) != FR_OK || br != sizeof(pkg))
    {
        st = BL_UPD_ERR_BAD_HDR;
        goto cleanup;
    }
    if (pkg.magic != C3M1_FW_PKG_MAGIC || pkg.pkg_version != C3M1_FW_PKG_VERSION ||
        pkg.target_addr != C3M1_FLASH_APP_BASE)
    {
        st = BL_UPD_ERR_BAD_HDR;
        goto cleanup;
    }
    extern uint32_t bl_crc32_update(uint32_t crc, const uint8_t *buf, uint32_t len);
    if (bl_crc32_update(0UL, (const uint8_t *)&pkg, sizeof(pkg) - 4U) != pkg.hdr_crc32)
    {
        st = BL_UPD_ERR_BAD_HDR;
        goto cleanup;
    }
    if (pkg.min_bl_abi_major != C3M1_BL_ABI_MAJOR || pkg.min_bl_abi_minor > C3M1_BL_ABI_MINOR)
    {
        st = BL_UPD_ERR_ABI_MISMATCH;
        goto cleanup;
    }
    if (pkg.payload_size < (C3M1_APP_HDR_OFFSET + sizeof(c3m1_app_hdr_t)) ||
        pkg.payload_size > C3M1_FLASH_APP_SIZE || (pkg.payload_size & 3UL) != 0UL)
    {
        st = BL_UPD_ERR_BOUNDS;
        goto cleanup;
    }
    if ((uint64_t)f_size(&s_bl_fil) != (uint64_t)sizeof(pkg) + (uint64_t)pkg.payload_size)
    {
        st = BL_UPD_ERR_BAD_HDR;
        goto cleanup;
    }
    if (out_pkg_hdr != NULL)
    {
        *out_pkg_hdr = pkg;
    }

    /* 2. Enforce battery guard before touching Flash (ignore <2.0V when bench-powered via ST-Link) */
    if (bat_mv >= 2000U && bat_mv < C3M1_FW_MIN_BAT_MV)
    {
        st = BL_UPD_ERR_LOW_BAT;
        goto cleanup;
    }

    /* 3. Pass 1 (read-only): stream entire payload, verify payload_crc32 AND embedded C3AP header */
    uint32_t rem        = pkg.payload_size;
    uint32_t off        = 0UL;
    uint32_t raw_crc    = 0UL;
    uint32_t app_crc    = 0UL;
    uint32_t exp_app_crc = 0UL;
    const uint32_t crc_off = C3M1_APP_HDR_OFFSET + (uint32_t)offsetof(c3m1_app_hdr_t, image_crc32);

    while (rem > 0UL)
    {
        UINT chunk = (rem > sizeof(s_bl_buf)) ? (UINT)sizeof(s_bl_buf) : (UINT)rem;
        if (f_read(&s_bl_fil, s_bl_buf, chunk, &br) != FR_OK || br != chunk)
        {
            st = BL_UPD_ERR_READ;
            goto cleanup;
        }
        raw_crc = bl_crc32_update(raw_crc, s_bl_buf, chunk);

        if (off == 0UL)
        {
            uint32_t msp = 0UL;
            uint32_t rst = 0UL;
            memcpy(&msp, s_bl_buf + 0U, sizeof(msp));
            memcpy(&rst, s_bl_buf + 4U, sizeof(rst));
            if (msp < (C3M1_SRAM_APP_BASE + 0x400UL) || msp > C3M1_SRAM_END || (msp & 7UL) != 0UL ||
                (rst & 1UL) == 0UL || rst < (C3M1_FLASH_APP_BASE + C3M1_APP_HDR_OFFSET + sizeof(c3m1_app_hdr_t)) ||
                rst >= C3M1_FLASH_APP_END)
            {
                st = BL_UPD_ERR_BAD_HDR;
                goto cleanup;
            }
            const c3m1_app_hdr_t *ah = (const c3m1_app_hdr_t *)(s_bl_buf + C3M1_APP_HDR_OFFSET);
            if (ah->magic != C3M1_APP_HDR_MAGIC || ah->hdr_version != C3M1_APP_HDR_VERSION ||
                ah->target_addr != C3M1_FLASH_APP_BASE || ah->image_size != pkg.payload_size ||
                ah->min_bl_abi_major != C3M1_BL_ABI_MAJOR || ah->min_bl_abi_minor > C3M1_BL_ABI_MINOR)
            {
                st = BL_UPD_ERR_BAD_HDR;
                goto cleanup;
            }
            exp_app_crc = ah->image_crc32;
            /* Zero image_crc32 slot in RAM copy to compute embedded C3AP CRC */
            memset(s_bl_buf + crc_off, 0, 4U);
        }
        app_crc = bl_crc32_update(app_crc, s_bl_buf, chunk);

        off += chunk;
        rem -= chunk;
        if (prog_cb != NULL)
        {
            uint8_t pct = (uint8_t)((off * 30UL) / pkg.payload_size);
            prog_cb("VERIFYING SD PKG...", pct);
        }
    }

    if (raw_crc != pkg.payload_crc32 || app_crc != exp_app_crc)
    {
        st = BL_UPD_ERR_BAD_CRC;
        goto cleanup;
    }

    /* 4. Pass 2: erase & program 2 KB pages strictly within [0x08010000 .. 0x08070000) */
    if (f_lseek(&s_bl_fil, sizeof(pkg)) != FR_OK)
    {
        st = BL_UPD_ERR_READ;
        goto cleanup;
    }

    if (HAL_FLASH_Unlock() != HAL_OK)
    {
        st = BL_UPD_ERR_ERASE;
        goto cleanup;
    }

    rem = pkg.payload_size;
    off = 0UL;
    while (rem > 0UL)
    {
        const uint32_t page_addr = C3M1_FLASH_APP_BASE + off;
        if (page_addr < C3M1_FLASH_APP_BASE ||
            (page_addr + C3M1_FLASH_PAGE_SIZE) > C3M1_FLASH_APP_END)
        {
            HAL_FLASH_Lock();
            st = BL_UPD_ERR_BOUNDS;
            goto cleanup;
        }

        UINT chunk = (rem > C3M1_FLASH_PAGE_SIZE) ? (UINT)C3M1_FLASH_PAGE_SIZE : (UINT)rem;
        if (f_read(&s_bl_fil, s_bl_buf, chunk, &br) != FR_OK || br != chunk)
        {
            HAL_FLASH_Lock();
            st = BL_UPD_ERR_READ;
            goto cleanup;
        }

        FLASH_EraseInitTypeDef erase_cfg;
        uint32_t page_err = 0UL;
        erase_cfg.TypeErase   = FLASH_TYPEERASE_PAGES;
        erase_cfg.Banks       = FLASH_BANK_1;
        erase_cfg.PageAddress = page_addr;
        erase_cfg.NbPages     = 1U;
        if (HAL_FLASHEx_Erase(&erase_cfg, &page_err) != HAL_OK || page_err != 0xFFFFFFFFUL)
        {
            HAL_FLASH_Lock();
            st = BL_UPD_ERR_ERASE;
            goto cleanup;
        }

        for (uint32_t p = 0UL; p < chunk; p += 2UL)
        {
            uint16_t hw = (uint16_t)s_bl_buf[p] | ((uint16_t)s_bl_buf[p + 1UL] << 8);
            uint32_t dst_addr = page_addr + p;
            if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_HALFWORD, dst_addr, (uint64_t)hw) != HAL_OK ||
                *(const volatile uint16_t *)dst_addr != hw)
            {
                HAL_FLASH_Lock();
                st = BL_UPD_ERR_PROG;
                goto cleanup;
            }
        }

        off += chunk;
        rem -= chunk;
        if (prog_cb != NULL)
        {
            uint8_t pct = (uint8_t)(30UL + (off * 65UL) / pkg.payload_size);
            prog_cb("FLASHING APP...", pct);
        }
    }

    HAL_FLASH_Lock();

    /* 5. Pass 3: full Flash CRC-32 post-verification */
    if (prog_cb != NULL)
    {
        prog_cb("VERIFYING FLASH...", 96U);
    }
    if (!bl_verify_app_in_flash(NULL))
    {
        st = BL_UPD_ERR_VERIFY;
        goto cleanup;
    }

    /* Close file; rename .c3fw -> .c3fw.done only for auto-triggered updates */
    f_close(&s_bl_fil);
    file_open = 0U;
    if (rename_done != 0U)
    {
        (void)f_unlink(C3M1_FW_SD_DONE_PATH);
        (void)f_rename(path, C3M1_FW_SD_DONE_PATH);
    }

    if (prog_cb != NULL)
    {
        prog_cb("UPDATE OK!", 100U);
    }
    st = BL_UPD_OK;

cleanup:
    if (file_open)
    {
        f_close(&s_bl_fil);
    }
    if (mounted)
    {
        f_mount(NULL, "0:", 0);
    }
    MX_SDIO_SD_DeInit();
    return st;
}

bl_upd_status_t bl_run_sd_update(uint16_t bat_mv, bl_progress_cb_t prog_cb,
                                 c3m1_fw_pkg_hdr_t *out_pkg_hdr)
{
    return bl_run_sd_update_file(C3M1_FW_SD_PATH, 1U, bat_mv, prog_cb, out_pkg_hdr);
}

const char *bl_upd_status_str(bl_upd_status_t st)
{
    switch (st)
    {
        case BL_UPD_OK:               return "UPDATE OK";
        case BL_UPD_ERR_NO_SD:        return "NO SD CARD";
        case BL_UPD_ERR_SD_INIT:      return "SD INIT FAIL";
        case BL_UPD_ERR_MOUNT:        return "SD MOUNT FAIL";
        case BL_UPD_ERR_NO_FILE:      return "FW FILE NOT FOUND";
        case BL_UPD_ERR_BAD_HDR:      return "BAD FW HEADER";
        case BL_UPD_ERR_ABI_MISMATCH: return "BL ABI TOO OLD";
        case BL_UPD_ERR_LOW_BAT:      return "LOW BAT (<3.45V)";
        case BL_UPD_ERR_BAD_CRC:      return "CRC32 MISMATCH";
        case BL_UPD_ERR_READ:         return "SD READ ERROR";
        case BL_UPD_ERR_BOUNDS:       return "SIZE OUT OF BOUNDS";
        case BL_UPD_ERR_ERASE:        return "FLASH ERASE FAIL";
        case BL_UPD_ERR_PROG:         return "FLASH PROG FAIL";
        case BL_UPD_ERR_VERIFY:       return "FLASH VERIFY FAIL";
        default:                      return "UNKNOWN ERROR";
    }
}
