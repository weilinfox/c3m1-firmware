/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        bl_rtt.c
 * @brief       Shared zero-stdio SEGGER RTT file-transfer engine (ls / get / put) exported to
 *              App via C3BL ABI 2.0, plus Bootloader rescue command handler (ping / help /
 *              status / ls / get / put / flash / boot).
 */

#include "bl_rtt.h"
#include "c3m1_rtt.h"
#include "c3m1_bl_api.h"
#include "fw_version.h"
#include "main.h"
#include "sdio.h"
#include "fatfs.h"
#include <string.h>

extern uint32_t bl_crc32_update(uint32_t crc, const uint8_t *buf, uint32_t len);

/* Bootloader-only rescue scratch (reclaimed by App on jump; 0 B persistent BL_RAM) */
#define BL_SCRATCH_ATTR __attribute__((section(".bl_scratch"), aligned(4)))

static FATFS   s_rtt_fs       BL_SCRATCH_ATTR;
static FIL     s_rtt_fil      BL_SCRATCH_ATTR;
static uint8_t s_rtt_io[4096] __attribute__((section(".bl_scratch"), aligned(8)));
static char    s_cmd_buf[128] BL_SCRATCH_ATTR;
static uint8_t s_cmd_len      BL_SCRATCH_ATTR;
static uint8_t s_cmd_ovf      BL_SCRATCH_ATTR;
static uint8_t s_sd_mounted   BL_SCRATCH_ATTR;

/* ---------------- Zero-stdio tiny string builders ---------------- */

typedef struct
{
    char    *dst;
    uint32_t cap;
    uint32_t len;
} str_w_t;

static void sw_init(str_w_t *w, char *buf, uint32_t cap)
{
    w->dst = buf;
    w->cap = cap;
    w->len = 0UL;
    if (cap > 0UL)
    {
        buf[0] = '\0';
    }
}

static void sw_ch(str_w_t *w, char c)
{
    if (w->len + 1UL < w->cap)
    {
        w->dst[w->len++] = c;
        w->dst[w->len]   = '\0';
    }
}

static void sw_nl(str_w_t *w)
{
    if (w->cap < 2UL)
    {
        return;
    }
    if (w->len + 1UL < w->cap)
    {
        w->dst[w->len++] = '\n';
        w->dst[w->len]   = '\0';
    }
    else
    {
        w->dst[w->cap - 2UL] = '\n';
        w->dst[w->cap - 1UL] = '\0';
        w->len               = w->cap - 1UL;
    }
}

static void sw_str(str_w_t *w, const char *s)
{
    if (s == NULL)
    {
        return;
    }
    while (*s != '\0' && (w->len + 1UL) < w->cap)
    {
        w->dst[w->len++] = *s++;
    }
    if (w->cap > 0UL)
    {
        w->dst[w->len] = '\0';
    }
}

static void sw_u32(str_w_t *w, uint32_t v)
{
    char tmp[12];
    uint32_t n = 0UL;
    do
    {
        tmp[n++] = (char)('0' + (v % 10UL));
        v /= 10UL;
    } while (v != 0UL && n < sizeof(tmp));
    while (n > 0UL)
    {
        sw_ch(w, tmp[--n]);
    }
}

static void sw_hex8(str_w_t *w, uint32_t v)
{
    static const char k_hex[16] = "0123456789ABCDEF";
    for (int32_t sh = 28; sh >= 0; sh -= 4)
    {
        sw_ch(w, k_hex[(v >> (uint32_t)sh) & 0x0FUL]);
    }
}

void bl_rtt_send_line(const char *line, uint32_t timeout_ms)
{
    if (line == NULL)
    {
        return;
    }
    uint32_t len = (uint32_t)strlen(line);
    if (len > 0UL)
    {
        (void)c3m1_rtt_write_blocking(line, len, timeout_ms);
    }
}

/* ---------------- Path validation helpers ---------------- */

static uint8_t bl_rtt_build_sd_path(const char *arg, char *out, uint32_t out_sz,
                                    uint8_t allow_default_dir, uint8_t strip_trailing_slash)
{
    if (out == NULL || out_sz < 8UL)
    {
        return 0U;
    }
    if (arg != NULL)
    {
        while (*arg == ' ')
        {
            arg++;
        }
    }
    if (arg == NULL || arg[0] == '\0')
    {
        if (!allow_default_dir)
        {
            return 0U;
        }
        str_w_t w;
        sw_init(&w, out, out_sz);
        sw_str(&w, "0:/CAYE_CAM");
        return 1U;
    }
    if (arg[0] == '0' && arg[1] == ':')
    {
        arg += 2;
    }
    while (*arg == '/')
    {
        arg++;
    }
    if (!allow_default_dir && *arg == '\0')
    {
        return 0U;
    }
    if (strstr(arg, "..") != NULL)
    {
        return 0U;
    }

    str_w_t w;
    sw_init(&w, out, out_sz);
    sw_str(&w, "0:/");
    for (const char *p = arg; *p != '\0'; p++)
    {
        if (*p == '\\' || (uint8_t)*p < 0x20U || (uint8_t)*p >= 0x7FU)
        {
            return 0U;
        }
        if ((w.len + 1UL) >= out_sz)
        {
            return 0U;
        }
        sw_ch(&w, *p);
    }
    if (w.len > 3UL && out[w.len - 1UL] == '/')
    {
        if (!strip_trailing_slash)
        {
            return 0U;
        }
        /* Strip trailing slash unless root "0:/" */
        while (w.len > 3UL && out[w.len - 1UL] == '/')
        {
            out[--w.len] = '\0';
        }
    }
    return 1U;
}

static uint8_t bl_rtt_is_tmp_name(const char *name)
{
    static const char k_tmp[] = "_swd.tmp";
    uint32_t len = (uint32_t)strlen(name);
    /* FatFs strips trailing spaces and dots when resolving filenames */
    while (len > 0UL && (name[len - 1UL] == ' ' || name[len - 1UL] == '.'))
    {
        len--;
    }
    if (len != 8UL)
    {
        return 0U;
    }
    for (uint32_t i = 0UL; i < 8UL; i++)
    {
        char c = name[i];
        if (c >= 'A' && c <= 'Z')
        {
            c = (char)(c + ('a' - 'A'));
        }
        if (c != k_tmp[i])
        {
            return 0U;
        }
    }
    return 1U;
}

/* ======================== Shared C3BL RTT File Engine (Bootloader + App) ======================== */

uint8_t bl_rtt_cmd_ls(const char *arg, const c3m1_rtt_xfer_hooks_t *hooks)
{
    char line[300];
    if (hooks == NULL || hooks->io_buf == NULL)
    {
        bl_rtt_send_line("ERR INTERNAL\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }
    uintptr_t raw     = (uintptr_t)hooks->io_buf;
    uintptr_t aligned = (raw + 7U) & ~(uintptr_t)7U;
    uint32_t  pad     = (uint32_t)(aligned - raw);
    if (hooks->io_buf_size < (pad + (uint32_t)sizeof(FILINFO)))
    {
        bl_rtt_send_line("ERR INTERNAL\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }

    char path[88];
    if (!bl_rtt_build_sd_path(arg, path, sizeof(path), 1U, 1U))
    {
        bl_rtt_send_line("ERR BAD_PATH\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }

    DIR dir;
    FILINFO *fno = (FILINFO *)aligned;
    FRESULT fr   = f_opendir(&dir, path);
    if (fr != FR_OK)
    {
        str_w_t w;
        sw_init(&w, line, sizeof(line));
        sw_str(&w, "ERR OPENDIR ");
        sw_u32(&w, (uint32_t)fr);
        sw_nl(&w);
        bl_rtt_send_line(line, 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }

    str_w_t w;
    sw_init(&w, line, sizeof(line));
    sw_str(&w, "OK LS ");
    sw_str(&w, path);
    sw_nl(&w);
    uint8_t ok      = c3m1_rtt_write_blocking(line, w.len, 500U);
    uint8_t aborted = 0U;

    while (ok)
    {
        if (hooks->should_abort != NULL && hooks->should_abort(hooks->user))
        {
            aborted = 1U;
            ok      = 0U;
            bl_rtt_send_line("ERR ABORTED\n", 200U);
            break;
        }
        fr = f_readdir(&dir, fno);
        if (fr != FR_OK)
        {
            sw_init(&w, line, sizeof(line));
            sw_str(&w, "ERR READDIR ");
            sw_u32(&w, (uint32_t)fr);
            sw_nl(&w);
            (void)c3m1_rtt_write_blocking(line, w.len, 500U);
            ok = 0U;
            break;
        }
        if (fno->fname[0] == '\0')
        {
            break;
        }
        sw_init(&w, line, sizeof(line));
        if (fno->fattrib & AM_DIR)
        {
            sw_str(&w, "D ");
            sw_str(&w, fno->fname);
            sw_nl(&w);
        }
        else
        {
            sw_str(&w, "F ");
            sw_u32(&w, (uint32_t)fno->fsize);
            sw_ch(&w, ' ');
            sw_str(&w, fno->fname);
            sw_nl(&w);
        }
        ok = c3m1_rtt_write_blocking(line, w.len, 800U);
    }
    (void)f_closedir(&dir);

    if (ok && c3m1_rtt_write_blocking("END\n", 4UL, 500U))
    {
        return (uint8_t)C3M1_RTT_XFER_OK;
    }
    return (uint8_t)(aborted ? C3M1_RTT_XFER_ABORTED : C3M1_RTT_XFER_ERR);
}

uint8_t bl_rtt_cmd_get(const char *arg, const c3m1_rtt_xfer_hooks_t *hooks)
{
    char line[128];
    if (hooks == NULL || hooks->fil == NULL || hooks->io_buf == NULL || hooks->io_buf_size < 1024UL)
    {
        bl_rtt_send_line("ERR INTERNAL\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }

    char path[88];
    if (!bl_rtt_build_sd_path(arg, path, sizeof(path), 0U, 0U))
    {
        bl_rtt_send_line("ERR BAD_PATH\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }

    FRESULT fr = f_open(hooks->fil, path, FA_READ);
    if (fr != FR_OK)
    {
        str_w_t w;
        sw_init(&w, line, sizeof(line));
        sw_str(&w, "ERR OPEN ");
        sw_u32(&w, (uint32_t)fr);
        sw_nl(&w);
        bl_rtt_send_line(line, 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }

    uint64_t fsz64 = (uint64_t)f_size(hooks->fil);
    if (fsz64 > 0xFFFFFFFFULL)
    {
        (void)f_close(hooks->fil);
        bl_rtt_send_line("ERR TOO_LARGE\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }

    uint32_t total_sz = (uint32_t)fsz64;
    uint32_t rem      = total_sz;
    uint32_t crc      = 0UL;
    uint8_t  aborted  = 0U;
    uint32_t ui_tick  = HAL_GetTick();

    if (hooks->on_progress != NULL)
    {
        hooks->on_progress(hooks->user, "SWD SENDING...", 0UL, (total_sz > 0UL) ? total_sz : 1UL);
    }

    str_w_t w;
    sw_init(&w, line, sizeof(line));
    sw_str(&w, "OK SIZE=");
    sw_u32(&w, total_sz);
    sw_nl(&w);
    uint8_t ok = c3m1_rtt_write_blocking(line, w.len, 1000U);

    while (ok && rem > 0UL)
    {
        if (!sd_card_is_present())
        {
            ok = 0U;
            break;
        }
        if (hooks->should_abort != NULL && hooks->should_abort(hooks->user))
        {
            aborted = 1U;
            ok      = 0U;
            break;
        }
        UINT chunk = (rem > 1024UL) ? 1024U : (UINT)rem;
        UINT br    = 0U;
        fr = f_read(hooks->fil, hooks->io_buf, chunk, &br);
        if (fr != FR_OK || br != chunk)
        {
            ok = 0U;
            break;
        }
        crc = bl_crc32_update(crc, hooks->io_buf, br);
        ok  = c3m1_rtt_write_blocking(hooks->io_buf, br, 1500U);
        rem -= br;

        uint32_t now_t = HAL_GetTick();
        if (hooks->on_progress != NULL && ((now_t - ui_tick) >= 150UL || rem == 0UL))
        {
            hooks->on_progress(hooks->user, "SWD SENDING...", total_sz - rem, total_sz);
            ui_tick = now_t;
        }
    }
    (void)f_close(hooks->fil);

    if (ok)
    {
        sw_init(&w, line, sizeof(line));
        sw_str(&w, "CRC32=");
        sw_hex8(&w, crc);
        sw_nl(&w);
        if (c3m1_rtt_write_blocking(line, w.len, 1000U))
        {
            if (hooks->on_progress != NULL)
            {
                uint32_t done_disp = (total_sz > 0UL) ? total_sz : 1UL;
                hooks->on_progress(hooks->user, "SWD SEND OK", done_disp, done_disp);
            }
            return (uint8_t)C3M1_RTT_XFER_OK;
        }
    }
    if (hooks->on_progress != NULL && !aborted)
    {
        hooks->on_progress(hooks->user, "SWD SEND ERR", 0UL, 1UL);
    }
    return (uint8_t)(aborted ? C3M1_RTT_XFER_ABORTED : C3M1_RTT_XFER_ERR);
}

uint8_t bl_rtt_cmd_put(const char *args, const c3m1_rtt_xfer_hooks_t *hooks)
{
    char line[128];
    if (hooks == NULL || hooks->fil == NULL || hooks->io_buf == NULL || hooks->io_buf_size < 1024UL)
    {
        bl_rtt_send_line("ERR INTERNAL\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }
    if (!hooks->allow_write)
    {
        bl_rtt_send_line("ERR LOW_BAT\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }

    /* Format: <size_dec> <crc32_hex> <remote_path> */
    const char *p = (args != NULL) ? args : "";
    uint32_t total_sz = 0UL;
    if (*p < '0' || *p > '9')
    {
        bl_rtt_send_line("ERR BAD_ARGS\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }
    while (*p >= '0' && *p <= '9')
    {
        uint32_t d = (uint32_t)(*p - '0');
        if (total_sz > (0x400000UL - d) / 10UL)
        {
            bl_rtt_send_line("ERR TOO_LARGE\n", 500U);
            return (uint8_t)C3M1_RTT_XFER_ERR;
        }
        total_sz = total_sz * 10UL + d;
        p++;
    }
    if (*p != ' ' || total_sz == 0UL || total_sz > 0x400000UL)
    {
        bl_rtt_send_line("ERR BAD_SIZE\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }
    p++;

    uint32_t exp_crc = 0UL;
    uint8_t  hex_cnt = 0U;
    while (*p != '\0' && *p != ' ')
    {
        uint32_t nib;
        if (*p >= '0' && *p <= '9')      nib = (uint32_t)(*p - '0');
        else if (*p >= 'a' && *p <= 'f') nib = (uint32_t)(*p - 'a' + 10);
        else if (*p >= 'A' && *p <= 'F') nib = (uint32_t)(*p - 'A' + 10);
        else
        {
            bl_rtt_send_line("ERR BAD_CRC\n", 500U);
            return (uint8_t)C3M1_RTT_XFER_ERR;
        }
        exp_crc = (exp_crc << 4) | nib;
        hex_cnt++;
        p++;
    }
    if (*p != ' ' || hex_cnt == 0U || hex_cnt > 8U)
    {
        bl_rtt_send_line("ERR BAD_CRC\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }
    p++;

    char path[88];
    if (!bl_rtt_build_sd_path(p, path, sizeof(path), 0U, 0U))
    {
        bl_rtt_send_line("ERR BAD_PATH\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }
    uint32_t plen = (uint32_t)strlen(path);
    const char *slash = strrchr(path, '/');
    if (plen < 4UL || path[0] != '0' || path[1] != ':' || path[2] != '/' ||
        slash == NULL || slash[1] == '\0' || bl_rtt_is_tmp_name(slash + 1))
    {
        bl_rtt_send_line("ERR BAD_PATH\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }

    char tmp_path[88];
    uint32_t dlen = (uint32_t)(slash - path);
    if (dlen + 10UL >= sizeof(tmp_path))
    {
        bl_rtt_send_line("ERR BAD_PATH\n", 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }
    memcpy(tmp_path, path, dlen);
    memcpy(tmp_path + dlen, "/_swd.tmp", 10U);

    /* Auto-create parent directory chain (e.g. 0:/CAYE_FW) */
    for (char *s = path + 3; *s != '\0'; s++)
    {
        if (*s == '/')
        {
            *s = '\0';
            (void)f_mkdir(path);
            *s = '/';
        }
    }

    FRESULT fr = f_open(hooks->fil, tmp_path, FA_CREATE_ALWAYS | FA_WRITE);
    if (fr != FR_OK)
    {
        str_w_t w;
        sw_init(&w, line, sizeof(line));
        sw_str(&w, "ERR OPEN ");
        sw_u32(&w, (uint32_t)fr);
        sw_ch(&w, '\n');
        bl_rtt_send_line(line, 500U);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }

    if (hooks->on_progress != NULL)
    {
        hooks->on_progress(hooks->user, "SWD RECEIVING...", 0UL, total_sz);
    }

    const uint32_t k_chunk_max = 512UL;
    uint8_t  ok       = c3m1_rtt_write_blocking("OK READY 512\n", 13UL, 1000U);
    uint8_t  aborted  = 0U;
    uint32_t recvd    = 0UL;
    uint32_t buf_used = 0UL;
    uint32_t crc      = 0UL;
    uint32_t ui_tick  = HAL_GetTick();

    while (ok && recvd < total_sz)
    {
        uint32_t want = total_sz - recvd;
        if (want > k_chunk_max) want = k_chunk_max;
        if (buf_used + want > hooks->io_buf_size)
        {
            UINT written = 0U;
            fr = f_write(hooks->fil, hooks->io_buf, (UINT)buf_used, &written);
            if (fr != FR_OK || written != (UINT)buf_used)
            {
                ok = 0U;
                break;
            }
            buf_used = 0U;
        }

        uint32_t got    = 0UL;
        uint32_t t_wait = HAL_GetTick();
        while (got < want)
        {
            if (!sd_card_is_present())
            {
                ok = 0U;
                break;
            }
            if (hooks->should_abort != NULL && hooks->should_abort(hooks->user))
            {
                aborted = 1U;
                ok      = 0U;
                break;
            }
            uint32_t n = c3m1_rtt_read(hooks->io_buf + buf_used + got, want - got);
            if (n > 0UL)
            {
                got   += n;
                t_wait = HAL_GetTick();
            }
            else if ((HAL_GetTick() - t_wait) >= 3000UL)
            {
                ok = 0U;
                break;
            }
        }
        if (!ok)
        {
            break;
        }

        crc       = bl_crc32_update(crc, hooks->io_buf + buf_used, want);
        buf_used += want;
        recvd    += want;

        if (buf_used >= hooks->io_buf_size || recvd == total_sz)
        {
            UINT written = 0U;
            fr = f_write(hooks->fil, hooks->io_buf, (UINT)buf_used, &written);
            if (fr != FR_OK || written != (UINT)buf_used)
            {
                ok = 0U;
                break;
            }
            buf_used = 0U;
        }

        uint32_t now_t = HAL_GetTick();
        if (hooks->on_progress != NULL && ((now_t - ui_tick) >= 150UL || recvd == total_sz))
        {
            hooks->on_progress(hooks->user, "SWD RECEIVING...", recvd, total_sz);
            ui_tick = now_t;
        }

        if (recvd < total_sz)
        {
            ok = c3m1_rtt_write_blocking("OK\n", 3UL, 1000U);
        }
    }

    if (f_close(hooks->fil) != FR_OK)
    {
        ok = 0U;
    }

    if (ok && crc == exp_crc)
    {
        /* Two-step .bak swap: preserve existing target file if f_rename(tmp -> path) fails */
        char bak_path[96];
        memcpy(bak_path, path, dlen);
        memcpy(bak_path + dlen, "/_swd.bak", 10U);
        (void)f_unlink(bak_path);
        uint8_t had_orig = (f_rename(path, bak_path) == FR_OK) ? 1U : 0U;

        fr = f_rename(tmp_path, path);
        if (fr == FR_OK)
        {
            if (had_orig)
            {
                (void)f_unlink(bak_path);
            }
            str_w_t w;
            sw_init(&w, line, sizeof(line));
            sw_str(&w, "OK PUT CRC32=");
            sw_hex8(&w, crc);
            sw_nl(&w);
            uint8_t sent_ok = c3m1_rtt_write_blocking(line, w.len, 1000U);
            if (hooks->on_progress != NULL)
            {
                hooks->on_progress(hooks->user, sent_ok ? "SWD UPLOAD OK" : "SWD UPLOAD ERR",
                                   sent_ok ? total_sz : 0UL, sent_ok ? total_sz : 1UL);
            }
            return (uint8_t)(sent_ok ? C3M1_RTT_XFER_OK : C3M1_RTT_XFER_ERR);
        }
        if (had_orig)
        {
            (void)f_rename(bak_path, path);
        }
        (void)f_unlink(tmp_path);
        c3m1_rtt_flush_rx();
        str_w_t w;
        sw_init(&w, line, sizeof(line));
        sw_str(&w, "ERR RENAME ");
        sw_u32(&w, (uint32_t)fr);
        sw_ch(&w, '\n');
        (void)c3m1_rtt_write_blocking(line, w.len, 1000U);
        if (hooks->on_progress != NULL) hooks->on_progress(hooks->user, "SWD RENAME ERR", 0UL, 1UL);
        return (uint8_t)C3M1_RTT_XFER_ERR;
    }

    (void)f_unlink(tmp_path);
    c3m1_rtt_flush_rx();
    if (aborted)
    {
        bl_rtt_send_line("ERR ABORTED\n", 300U);
        return (uint8_t)C3M1_RTT_XFER_ABORTED;
    }
    if (ok)
    {
        str_w_t w;
        sw_init(&w, line, sizeof(line));
        sw_str(&w, "ERR CRC_MISMATCH ");
        sw_hex8(&w, crc);
        sw_ch(&w, '\n');
        (void)c3m1_rtt_write_blocking(line, w.len, 1000U);
        if (hooks->on_progress != NULL) hooks->on_progress(hooks->user, "SWD CRC ERR", 0UL, 1UL);
    }
    else
    {
        bl_rtt_send_line("ERR PUT_FAIL\n", 500U);
        if (hooks->on_progress != NULL) hooks->on_progress(hooks->user, "SWD UPLOAD ERR", 0UL, 1UL);
    }
    c3m1_rtt_flush_rx();
    return (uint8_t)C3M1_RTT_XFER_ERR;
}

/* ======================== Bootloader Rescue Server Loop ======================== */

typedef struct
{
    bl_progress_cb_t prog_cb;
    uint8_t         *ui_dirty;
} bl_rtt_ui_ctx_t;

static void bl_rtt_ui_prog(void *user, const char *stage, uint32_t done, uint32_t total)
{
    bl_rtt_ui_ctx_t *u = (bl_rtt_ui_ctx_t *)user;
    if (u != NULL && u->prog_cb != NULL)
    {
        uint8_t pct = (total > 0UL) ? (uint8_t)(((uint64_t)done * 100ULL) / (uint64_t)total) : 100U;
        if (pct > 100U) pct = 100U;
        u->prog_cb(stage, pct);
        if (u->ui_dirty != NULL) *u->ui_dirty = 1U;
    }
}

void bl_rtt_sd_release(void)
{
    if (s_sd_mounted)
    {
        (void)f_mount(NULL, "0:", 0);
        MX_SDIO_SD_DeInit();
        s_sd_mounted = 0U;
    }
}

static uint8_t bl_rtt_sd_ensure(void)
{
    if (!sd_card_is_present())
    {
        bl_rtt_sd_release();
        return 0U;
    }
    if (s_sd_mounted)
    {
        return 1U;
    }
    MX_FATFS_Init();
    if (MX_SDIO_SD_Init() != 0U)
    {
        return 0U;
    }
    if (f_mount(&s_rtt_fs, "0:", 1) != FR_OK)
    {
        (void)f_mount(NULL, "0:", 0);
        MX_SDIO_SD_DeInit();
        return 0U;
    }
    s_sd_mounted = 1U;
    return 1U;
}

static bl_rtt_action_t bl_rtt_exec(const char *cmd, uint16_t bat_mv, uint8_t app_valid,
                                   bl_progress_cb_t prog_cb, uint8_t *out_ui_dirty)
{
    if (strcmp(cmd, "ping") == 0)
    {
        bl_rtt_send_line("OK PONG\n", 500U);
        return BL_RTT_ACT_NONE;
    }
    if (strcmp(cmd, "help") == 0)
    {
        bl_rtt_send_line("OK CMDS: ping status ls get put flash boot\n", 500U);
        return BL_RTT_ACT_NONE;
    }
    if (strcmp(cmd, "status") == 0)
    {
        char line[160];
        str_w_t w;
        sw_init(&w, line, sizeof(line));
        sw_str(&w, "OK MODE=BOOTLOADER BL=");
        sw_str(&w, FW_VERSION_STR);
        sw_ch(&w, '(');
        sw_str(&w, FW_GIT_HASH_STR);
        sw_str(&w, ") BAT=");
        sw_u32(&w, bat_mv);
        sw_str(&w, "mV APP=");
        sw_str(&w, app_valid ? "VALID" : "INVALID");
        sw_str(&w, " SD=");
        sw_ch(&w, sd_card_is_present() ? '1' : '0');
        sw_ch(&w, '\n');
        bl_rtt_send_line(line, 500U);
        return BL_RTT_ACT_NONE;
    }
    if (strcmp(cmd, "flash") == 0)
    {
        return BL_RTT_ACT_FLASH;
    }
    if (strcmp(cmd, "boot") == 0)
    {
        return BL_RTT_ACT_BOOT;
    }

    bl_rtt_ui_ctx_t ui_ctx = { prog_cb, out_ui_dirty };
    c3m1_rtt_xfer_hooks_t hooks = {
        .fil          = &s_rtt_fil,
        .io_buf       = s_rtt_io,
        .io_buf_size  = sizeof(s_rtt_io),
        .allow_write  = (bat_mv < 2000U || bat_mv >= 3300U) ? 1U : 0U,
        .should_abort = NULL,
        .on_progress  = bl_rtt_ui_prog,
        .user         = &ui_ctx,
    };

    if (strcmp(cmd, "ls") == 0 || strncmp(cmd, "ls ", 3U) == 0)
    {
        if (!bl_rtt_sd_ensure()) { bl_rtt_send_line("ERR NO_SD\n", 500U); return BL_RTT_ACT_NONE; }
        (void)bl_rtt_cmd_ls((cmd[2] == ' ') ? (cmd + 3) : NULL, &hooks);
        return BL_RTT_ACT_NONE;
    }
    if (strncmp(cmd, "get ", 4U) == 0)
    {
        if (!bl_rtt_sd_ensure()) { bl_rtt_send_line("ERR NO_SD\n", 500U); return BL_RTT_ACT_NONE; }
        (void)bl_rtt_cmd_get(cmd + 4, &hooks);
        return BL_RTT_ACT_NONE;
    }
    if (strncmp(cmd, "put ", 4U) == 0)
    {
        if (!bl_rtt_sd_ensure()) { bl_rtt_send_line("ERR NO_SD\n", 500U); return BL_RTT_ACT_NONE; }
        (void)bl_rtt_cmd_put(cmd + 4, &hooks);
        return BL_RTT_ACT_NONE;
    }

    bl_rtt_send_line("ERR UNKNOWN\n", 500U);
    return BL_RTT_ACT_NONE;
}

void bl_rtt_start(void)
{
    s_cmd_len    = 0U;
    s_cmd_ovf    = 0U;
    s_sd_mounted = 0U;
    c3m1_rtt_init();
}

bl_rtt_action_t bl_rtt_poll(uint16_t bat_mv, uint8_t app_valid,
                            bl_progress_cb_t prog_cb, uint8_t *out_ui_dirty)
{
    if (s_sd_mounted && !sd_card_is_present())
    {
        bl_rtt_sd_release();
    }

    uint8_t ch;
    while (c3m1_rtt_read(&ch, 1U) == 1UL)
    {
        if (ch == '\r')
        {
            continue;
        }
        if (ch == '\n')
        {
            if (s_cmd_ovf != 0U)
            {
                s_cmd_len = 0U;
                s_cmd_ovf = 0U;
                bl_rtt_send_line("ERR TOO_LONG\n", 500U);
            }
            else
            {
                s_cmd_buf[s_cmd_len] = '\0';
                uint8_t len = s_cmd_len;
                s_cmd_len = 0U;
                if (len > 0U)
                {
                    bl_rtt_action_t act = bl_rtt_exec(s_cmd_buf, bat_mv, app_valid, prog_cb, out_ui_dirty);
                    if (act != BL_RTT_ACT_NONE)
                    {
                        return act;
                    }
                }
            }
        }
        else if (s_cmd_len + 1U < sizeof(s_cmd_buf))
        {
            s_cmd_buf[s_cmd_len++] = (char)ch;
        }
        else
        {
            s_cmd_ovf = 1U;
        }
    }
    return BL_RTT_ACT_NONE;
}
