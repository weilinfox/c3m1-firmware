/*
 * SPDX-License-Identifier: CC-BY-NC-SA-4.0
 * C3M1 Factory Firmware C3BL ABI 2.0 Entry Stub & Runtime Hooks
 *
 * Companion assembly for pack_c3bl_app.py (relocates C3M1_patched_dng_tear_orient.hex
 * by Flash +0x10400 -> 0x08010400 and SRAM +0x1600 -> 0x20001600..0x20003658).
 *
 * Sections:
 *   .entry_stub @ 0x08010280 (<= 0x180 B):
 *     Cleanly resets Bootloader UI GPIO/AFIO/FSMC residue, relocates SCB->VTOR
 *     to 0x08010400 (1024 B aligned), loads factory MSP, and jumps to relocated
 *     factory Reset_Handler (0x08011F61).
 *
 *   .hooks @ 0x0801ED20:
 *     1. c3bl_systick_hook:    Forwards SysTick to both factory HAL_IncTick() and
 *                              C3M1_BL->systick_isr() so Bootloader HAL timeouts stay live.
 *     2. c3bl_shutter_read:    Bridges factory stmflash_read(0x08070000, pbuf, 1)
 *                              to C3M1_BL->flash_counter_load() (auto WL + stock).
 *     3. c3bl_shutter_write:   Bridges factory stmflash_write(0x08070000, pbuf, 1)
 *                              to C3M1_BL->flash_counter_save() (1022-slot WL + stock).
 *     4. c3bl_main_loop_hook:  Syncs C3M1_BL->set_sysclk_hz(72 MHz) once, returns
 *                              factory HAL_GetTick(), and on continuous KEY4X (PF3 LOW)
 *                              hold >= 1500 ms writes C3M1_MBOX_CMD_RESCUE to 0x200015E0
 *                              and triggers NVIC_SystemReset() into C3BL Rescue Mode.
 */

    .syntax unified
    .cpu cortex-m3
    .thumb

    /* C3BL ABI 2.0 fixed addresses & verified struct offsets (shared/c3m1_bl_api.h) */
    .equ C3M1_BL_ADDR,          0x08000200
    .equ BL_OFF_SYSTICK_ISR,    0x2C
    .equ BL_OFF_SET_SYSCLK_HZ,  0x38
    .equ BL_OFF_CNT_LOAD,       0xAC
    .equ BL_OFF_CNT_SAVE,       0xB0

    .equ C3M1_MBOX_ADDR,        0x200015E0
    .equ C3M1_MBOX_MAGIC,       0x4D423343   /* "C3BM" */
    .equ C3M1_MBOX_CMD_RESCUE,  0x52534355   /* "RSCU" */
    .equ C3M1_MBOX_INV_RESCUE,  0xADACBCAA   /* ~"RSCU" */
    .equ C3M1_MBOX_CRC_RESCUE,  0x2D9D01BE   /* IEEE CRC-32 of 28-byte RSCU payload */

    /* Relocated factory addresses (Flash +0x10400, SRAM +0x1600) */
    .equ FACTORY_VTOR_ADDR,     0x08010400
    .equ FACTORY_HAL_INCTICK,   0x0801305D   /* 0x08002C5C + 0x10400 | 1 */
    .equ FACTORY_HAL_GETTICK,   0x08013075   /* 0x08002C74 + 0x10400 | 1 */

    /* Dedicated 16-byte BSS state at 0x20003648..0x20003657 (zeroed by Reset_Handler) */
    .equ HOOK_4X_START_ADDR,    0x20003648   /* +0: start_tick, +4: clk_sync, +8: active, +12: last_tick */
    .equ HOOK_CLK_SYNC_ADDR,    0x2000364C
    .equ HOLD_4X_MS,            1500
    .equ HOLD_4X_MAX_GAP_MS,    250

    /* STM32F103 & Cortex-M3 registers */
    .equ RCC_BASE,              0x40021000
    .equ RCC_APB2RSTR_OFF,      0x0C
    .equ RCC_AHBENR_OFF,        0x14
    .equ RCC_APB2ENR_OFF,       0x18
    .equ RCC_GPIO_AFIO_MASK,    0x000001FD   /* AFIO + IOPA..IOPG */
    .equ GPIOF_IDR_ADDR,        0x40011C08   /* KEY4X = PF3 (bit 3, active LOW) */
    .equ SCB_VTOR_ADDR,         0xE000ED08
    .equ SCB_AIRCR_ADDR,        0xE000ED0C
    .equ SCB_AIRCR_SYSRESET,    0x05FA0004
    .equ SYSCLK_72MHZ,          72000000

/* ============================================================================
 * .entry_stub @ 0x08010280
 * ============================================================================ */
    .section .entry_stub, "ax", %progbits
    .global c3bl_entry_stub
    .align 2
    .thumb_func
c3bl_entry_stub:
    cpsid   i

    /* Reset GPIOA..G + AFIO and gate FSMC clock to clear any Bootloader UI state */
    ldr     r0, =RCC_BASE
    ldr     r1, =RCC_GPIO_AFIO_MASK
    ldr     r2, [r0, #RCC_APB2RSTR_OFF]
    orr     r3, r2, r1
    str     r3, [r0, #RCC_APB2RSTR_OFF]
    str     r2, [r0, #RCC_APB2RSTR_OFF]
    ldr     r2, [r0, #RCC_APB2ENR_OFF]
    bic     r2, r2, r1
    str     r2, [r0, #RCC_APB2ENR_OFF]
    ldr     r2, [r0, #RCC_AHBENR_OFF]
    bic     r2, r2, #0x100                   /* Clear FSMCEN */
    str     r2, [r0, #RCC_AHBENR_OFF]

    /* Relocate VTOR to factory vector table at 0x08010400 (1024-byte aligned) */
    ldr     r0, =SCB_VTOR_ADDR
    ldr     r1, =FACTORY_VTOR_ADDR
    str     r1, [r0, #0]
    dsb
    isb

    /* Load factory initial MSP and jump to relocated Reset_Handler */
    ldr     r0, [r1, #0]
    msr     msp, r0
    isb
    ldr     r1, [r1, #4]
    cpsie   i
    bx      r1

    .pool

/* ============================================================================
 * .hooks @ 0x0801ED20
 * ============================================================================ */
    .section .hooks, "ax", %progbits
    .global c3bl_systick_hook
    .global c3bl_shutter_read
    .global c3bl_shutter_write
    .global c3bl_main_loop_hook

    .align 2
    .thumb_func
c3bl_systick_hook:
    push    {r3, lr}
    ldr     r3, =FACTORY_HAL_INCTICK
    blx     r3
    ldr     r3, =C3M1_BL_ADDR
    ldr     r3, [r3, #BL_OFF_SYSTICK_ISR]
    blx     r3
    pop     {r3, pc}

    .align 2
    .thumb_func
c3bl_shutter_read:
    /* r0 = page_addr (0x08070000), r1 = uint16_t *pbuf, r2 = 1 */
    push    {r3, lr}
    movs    r2, #0                           /* out_mode = NULL */
    movs    r3, #0                           /* out_slots_used = NULL */
    ldr     ip, =C3M1_BL_ADDR
    ldr     ip, [ip, #BL_OFF_CNT_LOAD]
    blx     ip
    pop     {r3, pc}

    .align 2
    .thumb_func
c3bl_shutter_write:
    /* r0 = page_addr (0x08070000), r1 = const uint16_t *pbuf, r2 = 1 */
    push    {r3, lr}
    ldrh    r1, [r1, #0]                     /* val = *pbuf */
    ldr     ip, =C3M1_BL_ADDR
    ldr     ip, [ip, #BL_OFF_CNT_SAVE]
    blx     ip
    pop     {r3, pc}

    .align 2
    .thumb_func
c3bl_main_loop_hook:
    push    {r4, r5, r6, lr}

    /* One-time sync of Bootloader SystemCoreClock / delay divider to 72 MHz */
    ldr     r5, =HOOK_CLK_SYNC_ADDR
    ldr     r0, [r5, #0]
    cbnz    r0, 1f
    movs    r0, #1
    str     r0, [r5, #0]
    ldr     r0, =SYSCLK_72MHZ
    ldr     r3, =C3M1_BL_ADDR
    ldr     r3, [r3, #BL_OFF_SET_SYSCLK_HZ]
    blx     r3
1:
    /* Call original factory HAL_GetTick() -> r4 = now */
    ldr     r3, =FACTORY_HAL_GETTICK
    blx     r3
    mov     r4, r0

    /* Poll KEY4X (PF3, active LOW); hold >= 1500 ms triggers C3BL Rescue reboot */
    ldr     r5, =HOOK_4X_START_ADDR          /* [r5+0]=start_tick, [r5+8]=active */
    ldr     r1, =GPIOF_IDR_ADDR
    ldr     r1, [r1, #0]
    tst     r1, #0x08                        /* GPIO_PIN_3 */
    beq     2f

    /* KEY4X released: clear active flag */
    movs    r0, #0
    str     r0, [r5, #8]
    mov     r0, r4
    pop     {r4, r5, r6, pc}

2:
    /* KEY4X held LOW: start timer on fresh press or after >250 ms blocking gap (shot/sleep) */
    ldr     r6, [r5, #8]
    cbz     r6, 20f
    ldr     r6, [r5, #12]                    /* last_tick */
    subs    r6, r4, r6
    cmp     r6, #HOLD_4X_MAX_GAP_MS
    bls     3f
20:
    movs    r6, #1
    str     r6, [r5, #8]
    str     r4, [r5, #0]                     /* Exact hold-start tick */
    str     r4, [r5, #12]                    /* Update last_tick */
    mov     r0, r4
    pop     {r4, r5, r6, pc}

3:
    str     r4, [r5, #12]                    /* Refresh last_tick */
    ldr     r6, [r5, #0]
    subs    r6, r4, r6
    ldr     r1, =HOLD_4X_MS
    cmp     r6, r1
    bhs     4f
    mov     r0, r4
    pop     {r4, r5, r6, pc}

4:
    /* Write 32-byte C3M1_MBOX_CMD_RESCUE to 0x200015E0 and soft-reset into C3BL */
    cpsid   i
    ldr     r0, =C3M1_MBOX_ADDR
    ldr     r1, =C3M1_MBOX_MAGIC
    str     r1, [r0, #0x00]
    ldr     r1, =C3M1_MBOX_CMD_RESCUE
    str     r1, [r0, #0x04]
    movs    r2, #0
    str     r2, [r0, #0x08]
    ldr     r1, =C3M1_MBOX_INV_RESCUE
    str     r1, [r0, #0x0C]
    str     r2, [r0, #0x10]
    str     r2, [r0, #0x14]
    str     r2, [r0, #0x18]
    ldr     r1, =C3M1_MBOX_CRC_RESCUE
    str     r1, [r0, #0x1C]
    dsb
    ldr     r0, =SCB_AIRCR_ADDR
    ldr     r1, =SCB_AIRCR_SYSRESET
    str     r1, [r0, #0]
    dsb
5:
    b       5b

    .pool
