/* SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR MulanPubL-2.0 */
/**
 * @file        c3m1_rtt.h
 * @brief       Minimal zero-dependency SEGGER RTT transport over ST-Link SWD
 *              (native OpenOCD 0.12+ `rtt` compatible, zero UART pins, zero malloc).
 */

#ifndef C3M1_RTT_H_
#define C3M1_RTT_H_

#include <stdint.h>

#define C3M1_RTT_UP_BUF_SIZE    2048U   /* Target -> Host ring buffer (2047 B usable) */
#define C3M1_RTT_DOWN_BUF_SIZE  1024U   /* Host -> Target command & put chunk ring buffer (1023 B usable) */

void     c3m1_rtt_init(void);
uint8_t  c3m1_rtt_has_data(void);
uint32_t c3m1_rtt_read(void *dst, uint32_t max_len);
void     c3m1_rtt_flush_rx(void);

/* Non-blocking write (NO_BLOCK_SKIP: drops cleanly when no SWD host is attached) */
uint32_t c3m1_rtt_write_nonblock(const void *data, uint32_t len);
/* Timeout-bounded blocking write for host-initiated SWD commands/file transfers */
uint8_t  c3m1_rtt_write_blocking(const void *data, uint32_t len, uint32_t timeout_ms);

#if !defined(C3M1_BL_BUILD)
void     c3m1_rtt_printf_nonblock(const char *fmt, ...);
uint8_t  c3m1_rtt_printf_blocking(uint32_t timeout_ms, const char *fmt, ...);
#endif

#endif /* C3M1_RTT_H_ */
