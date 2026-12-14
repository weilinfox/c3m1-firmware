/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        bl_update.h
 * @brief       Bootloader App verification & safe SD-card .c3fw upgrade engine.
 */

#ifndef C3M1_BL_UPDATE_H_
#define C3M1_BL_UPDATE_H_

#include <stdint.h>
#include "c3m1_bl_api.h"

typedef enum
{
    BL_UPD_OK = 0,
    BL_UPD_ERR_NO_SD,
    BL_UPD_ERR_SD_INIT,
    BL_UPD_ERR_MOUNT,
    BL_UPD_ERR_NO_FILE,
    BL_UPD_ERR_BAD_HDR,
    BL_UPD_ERR_ABI_MISMATCH,
    BL_UPD_ERR_LOW_BAT,
    BL_UPD_ERR_BAD_CRC,
    BL_UPD_ERR_READ,
    BL_UPD_ERR_BOUNDS,
    BL_UPD_ERR_ERASE,
    BL_UPD_ERR_PROG,
    BL_UPD_ERR_VERIFY,
} bl_upd_status_t;

typedef void (*bl_progress_cb_t)(const char *stage, uint8_t pct);

#define BL_FW_MAX_FILES     8U
#define BL_FW_NAME_MAX      64U /* Up to 63-char LFN filename + NUL */

uint8_t         bl_verify_app_in_flash(const c3m1_app_hdr_t **out_hdr);
uint8_t         bl_scan_sd_packages(char out_names[BL_FW_MAX_FILES][BL_FW_NAME_MAX]);
bl_upd_status_t bl_run_sd_update_file(const char *sd_path, uint8_t rename_done,
                                      uint16_t bat_mv, bl_progress_cb_t prog_cb,
                                      c3m1_fw_pkg_hdr_t *out_pkg_hdr);
bl_upd_status_t bl_run_sd_update(uint16_t bat_mv, bl_progress_cb_t prog_cb,
                                 c3m1_fw_pkg_hdr_t *out_pkg_hdr);
const char     *bl_upd_status_str(bl_upd_status_t st);

#endif /* C3M1_BL_UPDATE_H_ */
