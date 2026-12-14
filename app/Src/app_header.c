/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        app_header.c
 * @brief       Fixed 128-byte C3AP App image header at 0x08010200 (.app_header).
 *              image_size and image_crc32 are patched post-link by scripts/c3m1_pack_fw.py.
 */

#include "c3m1_bl_api.h"
#include "fw_version.h"

__attribute__((section(".app_header"), used))
const c3m1_app_hdr_t g_c3m1_app_hdr = {
    .magic            = C3M1_APP_HDR_MAGIC,
    .hdr_version      = C3M1_APP_HDR_VERSION,
    .target_addr      = C3M1_FLASH_APP_BASE,
    .image_size       = 0UL,
    .image_crc32      = 0UL,
    .min_bl_abi_major = C3M1_BL_ABI_MAJOR,
    .min_bl_abi_minor = C3M1_BL_ABI_MINOR,
    .ver_major        = (uint8_t)FW_VER_MAJOR,
    .ver_minor        = (uint8_t)FW_VER_MINOR,
    .ver_patch        = (uint8_t)FW_VER_PATCH,
    .reserved0        = 0U,
    .fw_version       = FW_VERSION_STR,
    .git_hash         = FW_GIT_HASH_STR,
    .build_time       = FW_BUILD_TIME_STR,
    .reserved         = { 0UL },
};
