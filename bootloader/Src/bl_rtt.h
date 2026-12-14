/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        bl_rtt.h
 * @brief       Shared zero-stdio SEGGER RTT file-transfer engine (ls/get/put exported via C3BL)
 *              and Bootloader rescue command loop (ping/status/ls/get/put/flash/boot).
 */

#ifndef BL_RTT_H_
#define BL_RTT_H_

#include <stdint.h>
#include "c3m1_bl_api.h"
#include "bl_update.h"

typedef enum
{
    BL_RTT_ACT_NONE  = 0,
    BL_RTT_ACT_FLASH = 1,
    BL_RTT_ACT_BOOT  = 2
} bl_rtt_action_t;

/* Shared RTT file-transfer commands exported to App via C3BL (ABI 2.0) */
uint8_t bl_rtt_cmd_ls(const char *arg, const c3m1_rtt_xfer_hooks_t *hooks);
uint8_t bl_rtt_cmd_get(const char *arg, const c3m1_rtt_xfer_hooks_t *hooks);
uint8_t bl_rtt_cmd_put(const char *args, const c3m1_rtt_xfer_hooks_t *hooks);

/* Bootloader rescue mode RTT loop */
void            bl_rtt_start(void);
void            bl_rtt_sd_release(void);
void            bl_rtt_send_line(const char *line, uint32_t timeout_ms);
bl_rtt_action_t bl_rtt_poll(uint16_t bat_mv, uint8_t app_valid,
                            bl_progress_cb_t prog_cb, uint8_t *out_ui_dirty);

#endif /* BL_RTT_H_ */
