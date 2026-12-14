/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_bl_api.h
 * @brief       Shared Flash/SRAM partition map, Bootloader Service Table (C3BL ABI),
 *              App header (C3AP), SD upgrade package header (C3FW), and reset mailbox.
 */

#ifndef C3M1_BL_API_H_
#define C3M1_BL_API_H_

#include <stdint.h>
#include <stddef.h>
#include "ff.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ======================== STM32F103ZET6 Dual-Partition Map ======================== */
#define C3M1_FLASH_BL_BASE      0x08000000UL    /* 64 KB Bootloader (Pages 0..31) */
#define C3M1_FLASH_BL_SIZE      0x00010000UL
#define C3M1_BL_API_ADDR        0x08000200UL    /* Fixed read-only C3BL jump table */

#define C3M1_FLASH_APP_BASE     0x08010000UL    /* 384 KB Updatable App (Pages 32..223) */
#define C3M1_FLASH_APP_SIZE     0x00060000UL
#define C3M1_FLASH_APP_END      0x08070000UL    /* Hard upper bound: NEVER touch 0x08070000 */
#define C3M1_APP_HDR_ADDR       0x08010200UL    /* Fixed 128-byte C3AP image header */
#define C3M1_APP_HDR_OFFSET     (C3M1_APP_HDR_ADDR - C3M1_FLASH_APP_BASE) /* 0x0200 */

#define C3M1_FLASH_CNT_ADDR     0x08070000UL    /* Page 224 (2 KB): Sacred ShutterCount page */
#define C3M1_FLASH_PAGE_SIZE    2048UL          /* High-density STM32F103 page size */

#define C3M1_SRAM_BL_BASE       0x20000000UL    /* 5,600 B persistent Bootloader driver + RTT RAM */
#define C3M1_SRAM_BL_SIZE       0x000015E0UL
#define C3M1_SRAM_MBOX_ADDR     0x200015E0UL    /* 32 B reset-surviving BL<->App mailbox */
#define C3M1_SRAM_APP_BASE      0x20001600UL    /* 58.5 KB App RAM + Stack (top 0x20010000) */
#define C3M1_SRAM_END           0x20010000UL

/* ======================== Magic Constants & ABI Version ======================== */
#define C3M1_BL_API_MAGIC       0x4C423343UL    /* "C3BL" (little-endian) */
#define C3M1_BL_ABI_MAJOR       2U
#define C3M1_BL_ABI_MINOR       0U

#define C3M1_APP_HDR_MAGIC      0x50413343UL    /* "C3AP" (little-endian) */
#define C3M1_APP_HDR_VERSION    1UL

#define C3M1_FW_PKG_MAGIC       0x57463343UL    /* "C3FW" (little-endian) */
#define C3M1_FW_PKG_VERSION     1UL

#define C3M1_MBOX_MAGIC         0x4D423343UL    /* "C3BM" (little-endian) */
#define C3M1_MBOX_CMD_NONE      0UL
#define C3M1_MBOX_CMD_UPDATE    0x55504454UL    /* "UPDT": menu-triggered SD firmware update */
#define C3M1_MBOX_CMD_RESCUE    0x52534355UL    /* "RSCU": stay in Bootloader rescue screen */

/* SD card firmware upgrade file paths */
#define C3M1_FW_SD_DIR          "0:/CAYE_FW"
#define C3M1_FW_SD_PATH         "0:/CAYE_FW/c3m1_app.c3fw"
#define C3M1_FW_SD_DONE_PATH    "0:/CAYE_FW/c3m1_app.c3fw.done"

/* Minimum battery voltage (mV) required before erasing internal Flash */
#define C3M1_FW_MIN_BAT_MV      3450U

/* ======================== Reset-Surviving Mailbox (32 B at 0x200015E0) ======================== */
typedef struct
{
    uint32_t magic;         /* C3M1_MBOX_MAGIC */
    uint32_t cmd;           /* C3M1_MBOX_CMD_* */
    uint32_t param;         /* Optional flags / boot reason */
    uint32_t inv_cmd;       /* ~cmd redundancy check */
    uint32_t reserved[3];
    uint32_t crc32;         /* IEEE CRC-32 over first 28 bytes */
} c3m1_bl_mbox_t;

_Static_assert(sizeof(c3m1_bl_mbox_t) == 32U, "c3m1_bl_mbox_t must be 32 bytes");

#define C3M1_BL_MBOX ((volatile c3m1_bl_mbox_t *)C3M1_SRAM_MBOX_ADDR)

/* ======================== Embedded App Header (128 B at 0x08010200) ======================== */
typedef struct
{
    uint32_t magic;             /* 0x00: C3M1_APP_HDR_MAGIC ("C3AP") */
    uint32_t hdr_version;       /* 0x04: C3M1_APP_HDR_VERSION (1) */
    uint32_t target_addr;       /* 0x08: C3M1_FLASH_APP_BASE (0x08010000) */
    uint32_t image_size;        /* 0x0C: Exact App .bin byte length (patched post-link) */
    uint32_t image_crc32;       /* 0x10: IEEE CRC-32 over [0..image_size) with this field as 0 */
    uint16_t min_bl_abi_major;  /* 0x14: Minimum required Bootloader ABI major */
    uint16_t min_bl_abi_minor;  /* 0x16: Minimum required Bootloader ABI minor */
    uint8_t  ver_major;         /* 0x18 */
    uint8_t  ver_minor;         /* 0x19 */
    uint8_t  ver_patch;         /* 0x1A */
    uint8_t  reserved0;         /* 0x1B */
    char     fw_version[16];    /* 0x1C: NUL-terminated version string (e.g. "v0.2.0") */
    char     git_hash[16];      /* 0x2C: NUL-terminated short git hash */
    char     build_time[24];    /* 0x3C: NUL-terminated build timestamp */
    uint32_t reserved[11];      /* 0x54..0x7F: zero-padded to 128 bytes */
} c3m1_app_hdr_t;

_Static_assert(sizeof(c3m1_app_hdr_t) == 128U, "c3m1_app_hdr_t must be 128 bytes");
_Static_assert(offsetof(c3m1_app_hdr_t, image_crc32) == 0x10U, "image_crc32 offset must be 0x10");

/* ======================== SD Upgrade Package Header (64 B prefix of .c3fw) ======================== */
typedef struct
{
    uint32_t magic;             /* 0x00: C3M1_FW_PKG_MAGIC ("C3FW") */
    uint32_t pkg_version;       /* 0x04: C3M1_FW_PKG_VERSION (1) */
    uint32_t target_addr;       /* 0x08: C3M1_FLASH_APP_BASE (0x08010000) */
    uint32_t payload_size;      /* 0x0C: Byte length of App .bin following this header */
    uint32_t payload_crc32;     /* 0x10: IEEE CRC-32 over raw payload bytes */
    uint16_t min_bl_abi_major;  /* 0x14 */
    uint16_t min_bl_abi_minor;  /* 0x16 */
    char     fw_version[16];    /* 0x18 */
    char     git_hash[16];      /* 0x28 */
    uint32_t reserved0;         /* 0x38 */
    uint32_t hdr_crc32;         /* 0x3C: IEEE CRC-32 over bytes 0x00..0x3B */
} c3m1_fw_pkg_hdr_t;

_Static_assert(sizeof(c3m1_fw_pkg_hdr_t) == 64U, "c3m1_fw_pkg_hdr_t must be 64 bytes");

/* ======================== Bootloader Exported Service Table (at 0x08000200) ======================== */
typedef uint32_t (*c3m1_fattime_cb_t)(void);

typedef enum
{
    C3M1_RTT_XFER_OK      = 0,
    C3M1_RTT_XFER_ABORTED = 1,
    C3M1_RTT_XFER_ERR     = 2
} c3m1_rtt_xfer_res_t;

typedef struct
{
    FIL     *fil;         /* Caller-supplied FIL workspace (avoids 592 B stack usage) */
    uint8_t *io_buf;      /* Caller-supplied 8B-aligned >= 1024 B buffer (4096 B ideal) */
    uint32_t io_buf_size;
    uint8_t  allow_write; /* 1 if battery/SD state allows writes (checked by rtt_cmd_put) */
    uint8_t  reserved[3];
    uint8_t  (*should_abort)(void *user);
    void     (*on_progress)(void *user, const char *stage, uint32_t done, uint32_t total);
    void     *user;
} c3m1_rtt_xfer_hooks_t;

_Static_assert(sizeof(c3m1_rtt_xfer_hooks_t) == 28U, "c3m1_rtt_xfer_hooks_t must be 28 bytes");

typedef struct
{
    /* ABI identity & FatFs struct layout guards */
    uint32_t magic;             /* C3M1_BL_API_MAGIC ("C3BL") */
    uint16_t abi_major;         /* C3M1_BL_ABI_MAJOR */
    uint16_t abi_minor;         /* C3M1_BL_ABI_MINOR */
    uint32_t table_size;        /* sizeof(c3m1_bl_api_t) */
    char     bl_version[16];    /* Bootloader version string */
    uint32_t sz_fatfs;          /* sizeof(FATFS) */
    uint32_t sz_fil;            /* sizeof(FIL) */
    uint32_t sz_dir;            /* sizeof(DIR) */
    uint32_t sz_filinfo;        /* sizeof(FILINFO) */

    /* 1. System Tick, Clock Sync & Cross-Partition IRQ Forwarding */
    void     (*systick_isr)(void);
    uint32_t (*get_tick)(void);
    void     (*delay_ms)(uint32_t ms);
    void     (*set_sysclk_hz)(uint32_t hclk_hz);
    void     (*sdio_irq)(void);
    void     (*sdio_dma_irq)(void);

    /* 2. 4-bit 24 MHz DMA SDIO Driver */
    uint8_t  (*sd_init)(void);
    void     (*sd_deinit)(void);
    uint8_t  (*sd_is_present)(void);
    uint8_t  (*sd_get_status)(void);
    uint32_t (*sd_get_total_mb)(void);
    uint32_t (*sd_get_active_clkdiv)(void);
    uint32_t (*sd_get_last_error)(void);

    /* 3. FatFs R0.15a (FAT32 / exFAT + LFN + MKFS) */
    void     (*fatfs_init)(void);
    void     (*set_fattime_cb)(c3m1_fattime_cb_t cb);
    FRESULT  (*f_mount)(FATFS *fs, const TCHAR *path, BYTE opt);
    FRESULT  (*f_open)(FIL *fp, const TCHAR *path, BYTE mode);
    FRESULT  (*f_close)(FIL *fp);
    FRESULT  (*f_read)(FIL *fp, void *buff, UINT btr, UINT *br);
    FRESULT  (*f_write)(FIL *fp, const void *buff, UINT btw, UINT *bw);
    FRESULT  (*f_lseek)(FIL *fp, FSIZE_t ofs);
    FRESULT  (*f_opendir)(DIR *dp, const TCHAR *path);
    FRESULT  (*f_closedir)(DIR *dp);
    FRESULT  (*f_readdir)(DIR *dp, FILINFO *fno);
    FRESULT  (*f_mkdir)(const TCHAR *path);
    FRESULT  (*f_unlink)(const TCHAR *path);
    FRESULT  (*f_stat)(const TCHAR *path, FILINFO *fno);
    FRESULT  (*f_rename)(const TCHAR *path_old, const TCHAR *path_new);
    FRESULT  (*f_getfree)(const TCHAR *path, DWORD *nclst, FATFS **fatfs);
    FRESULT  (*f_mkfs)(const TCHAR *path, const MKFS_PARM *opt, void *work, UINT len);

    /* 4. Internal Flash Read & Wear-Leveled ShutterCount Driver */
    uint16_t (*flash_read_halfword)(uint32_t faddr);
    uint8_t  (*flash_counter_detect_mode)(uint32_t page_addr);
    uint8_t  (*flash_counter_load)(uint32_t page_addr, uint16_t *out_val,
                                   uint8_t *out_mode, uint16_t *out_slots_used);
    uint8_t  (*flash_counter_save)(uint32_t page_addr, uint16_t val);
    uint8_t  (*flash_counter_set_mode)(uint32_t page_addr, uint8_t target_mode, uint16_t cur_val);

    /* 5. Shared FSMC / ST7789V3 LCD Primitives & ASCII Fonts */
    void     (*lcd_init)(void);
    void     (*lcd_sleep_enter)(void);
    void     (*lcd_sleep_exit)(void);
    void     (*lcd_write_ram_prepare)(void);
    void     (*lcd_set_window)(uint16_t sx, uint16_t sy, uint16_t width, uint16_t height);
    void     (*lcd_draw_point)(uint16_t x, uint16_t y, uint16_t color);
    void     (*lcd_clear)(uint16_t color);
    void     (*lcd_fill)(uint16_t sx, uint16_t sy, uint16_t ex, uint16_t ey, uint16_t color);
    void     (*lcd_draw_hline)(uint16_t x, uint16_t y, uint16_t len, uint16_t color);
    void     (*lcd_draw_line)(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color);
    void     (*lcd_draw_rectangle)(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color);
    void     (*lcd_show_char_bg)(uint16_t x, uint16_t y, char chr, uint8_t size,
                                 uint8_t mode, uint16_t color, uint16_t bg_color);
    void     (*lcd_show_string_bg)(uint16_t x, uint16_t y, uint16_t width, uint16_t height,
                                   uint8_t size, const char *p, uint16_t color, uint16_t bg_color);
    const uint8_t *(*lcd_get_font12)(char chr);
    uint32_t (*crc32_update)(uint32_t crc, const uint8_t *buf, uint32_t len);

    /* 6. Shared SEGGER RTT Transport (single _SEGGER_RTT in BL_RAM) & File-Transfer Engine */
    void     (*rtt_init)(void);
    uint8_t  (*rtt_has_data)(void);
    uint32_t (*rtt_read)(void *dst, uint32_t max_len);
    void     (*rtt_flush_rx)(void);
    uint32_t (*rtt_write_nonblock)(const void *data, uint32_t len);
    uint8_t  (*rtt_write_blocking)(const void *data, uint32_t len, uint32_t timeout_ms);
    uint8_t  (*rtt_cmd_ls)(const char *arg, const c3m1_rtt_xfer_hooks_t *hooks);
    uint8_t  (*rtt_cmd_get)(const char *arg, const c3m1_rtt_xfer_hooks_t *hooks);
    uint8_t  (*rtt_cmd_put)(const char *args, const c3m1_rtt_xfer_hooks_t *hooks);
} c3m1_bl_api_t;

_Static_assert(sizeof(c3m1_bl_api_t) <= 512U, "c3m1_bl_api_t must fit inside 0x08000200..0x080003FF");

#define C3M1_BL ((const c3m1_bl_api_t *)C3M1_BL_API_ADDR)

/* Inline IEEE 802.3 CRC-32 helper for mailbox & header checks (zero table, 0 B Flash overhead) */
static inline uint32_t c3m1_crc32_calc(uint32_t crc, const uint8_t *buf, uint32_t len)
{
    crc = ~crc;
    for (uint32_t i = 0U; i < len; i++)
    {
        crc ^= buf[i];
        for (uint8_t b = 0U; b < 8U; b++)
        {
            crc = (crc >> 1) ^ (0xEDB88320UL & (0UL - (crc & 1UL)));
        }
    }
    return ~crc;
}

static inline void c3m1_bl_mbox_write(uint32_t cmd, uint32_t param)
{
    c3m1_bl_mbox_t m;
    m.magic       = C3M1_MBOX_MAGIC;
    m.cmd         = cmd;
    m.param       = param;
    m.inv_cmd     = ~cmd;
    m.reserved[0] = 0UL;
    m.reserved[1] = 0UL;
    m.reserved[2] = 0UL;
    m.crc32       = c3m1_crc32_calc(0UL, (const uint8_t *)&m, 28U);
    volatile uint32_t *dst = (volatile uint32_t *)C3M1_SRAM_MBOX_ADDR;
    const uint32_t    *src = (const uint32_t *)&m;
    for (uint32_t i = 0U; i < 8U; i++)
    {
        dst[i] = src[i];
    }
}

static inline void c3m1_bl_mbox_clear(void)
{
    volatile uint32_t *dst = (volatile uint32_t *)C3M1_SRAM_MBOX_ADDR;
    for (uint32_t i = 0U; i < 8U; i++)
    {
        dst[i] = 0UL;
    }
}

static inline uint8_t c3m1_bl_mbox_read(uint32_t *out_cmd, uint32_t *out_param)
{
    c3m1_bl_mbox_t m;
    const volatile uint32_t *src = (const volatile uint32_t *)C3M1_SRAM_MBOX_ADDR;
    uint32_t                *dst = (uint32_t *)&m;
    for (uint32_t i = 0U; i < 8U; i++)
    {
        dst[i] = src[i];
    }
    if (m.magic != C3M1_MBOX_MAGIC || m.inv_cmd != ~m.cmd)
    {
        return 0U;
    }
    if (c3m1_crc32_calc(0UL, (const uint8_t *)&m, 28U) != m.crc32)
    {
        return 0U;
    }
    if (out_cmd != NULL)   *out_cmd   = m.cmd;
    if (out_param != NULL) *out_param = m.param;
    return 1U;
}

#ifdef __cplusplus
}
#endif

#endif /* C3M1_BL_API_H_ */
