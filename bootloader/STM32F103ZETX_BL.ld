/*
 * Linker script for C3M1 Bootloader (STM32F103ZET6: 512 KB Flash, 64 KB SRAM)
 *
 * Flash:
 *   0x08000000 .. 0x080001FF : Bootloader ISR vector table (484 B)
 *   0x08000200 .. 0x080003FF : Fixed read-only C3BL service jump table (<= 512 B)
 *   0x08000400 .. 0x0800FFFF : Bootloader code, fonts, .data LMA (64 KB total)
 *
 * SRAM:
 *   0x20000000 .. 0x200015DF : Persistent shared driver + SEGGER RTT .data + .bss (5,600 B)
 *   0x200015E0 .. 0x200015FF : Reset-surviving BL<->App mailbox (32 B, NOLOAD)
 *   0x20001600 .. 0x2000FFFF : Bootloader temporary scratch + stack (58.5 KB, reclaimed by App)
 */

ENTRY(Reset_Handler)

_estack = 0x20010000;

MEMORY
{
  BL_RAM     (xrw) : ORIGIN = 0x20000000, LENGTH = 5600
  BL_MBOX    (rw)  : ORIGIN = 0x200015E0, LENGTH = 32
  BL_SCRATCH (xrw) : ORIGIN = 0x20001600, LENGTH = 59904
  FLASH      (rx)  : ORIGIN = 0x08000000, LENGTH = 64K
}

SECTIONS
{
  .isr_vector 0x08000000 :
  {
    . = ALIGN(4);
    KEEP(*(.isr_vector))
    . = ALIGN(4);
  } >FLASH

  ASSERT(. <= 0x08000200, "Bootloader .isr_vector overflows 0x08000200")

  .bl_api_table 0x08000200 :
  {
    . = ALIGN(4);
    KEEP(*(.bl_api_table))
    . = ALIGN(4);
  } >FLASH

  ASSERT(. <= 0x08000400, "Bootloader .bl_api_table overflows 512 B slot")

  .text 0x08000400 :
  {
    . = ALIGN(4);
    *(.text)
    *(.text*)
    *(.glue_7)
    *(.glue_7t)
    *(.eh_frame)
    KEEP(*(.init))
    KEEP(*(.fini))
    . = ALIGN(4);
    _etext = .;
  } >FLASH

  .rodata :
  {
    . = ALIGN(4);
    *(.rodata)
    *(.rodata*)
    . = ALIGN(4);
  } >FLASH

  .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) } >FLASH
  .ARM : {
    __exidx_start = .;
    *(.ARM.exidx*)
    __exidx_end = .;
  } >FLASH

  .preinit_array :
  {
    PROVIDE_HIDDEN(__preinit_array_start = .);
    KEEP(*(.preinit_array*))
    PROVIDE_HIDDEN(__preinit_array_end = .);
  } >FLASH

  .init_array :
  {
    PROVIDE_HIDDEN(__init_array_start = .);
    KEEP(*(SORT(.init_array.*)))
    KEEP(*(.init_array*))
    PROVIDE_HIDDEN(__init_array_end = .);
  } >FLASH

  .fini_array :
  {
    PROVIDE_HIDDEN(__fini_array_start = .);
    KEEP(*(SORT(.fini_array.*)))
    KEEP(*(.fini_array*))
    PROVIDE_HIDDEN(__fini_array_end = .);
  } >FLASH

  _sidata = LOADADDR(.data);

  .data :
  {
    . = ALIGN(4);
    _sdata = .;
    *(.data)
    *(.data*)
    . = ALIGN(4);
    _edata = .;
  } >BL_RAM AT> FLASH

  .bss (NOLOAD) :
  {
    . = ALIGN(4);
    _sbss = .;
    __bss_start__ = _sbss;
    *(.bss)
    *(.bss*)
    *(COMMON)
    . = ALIGN(4);
    _ebss = .;
    __bss_end__ = _ebss;
  } >BL_RAM

  .bl_mbox (NOLOAD) :
  {
    KEEP(*(.bl_mbox))
  } >BL_MBOX

  .bl_scratch (NOLOAD) :
  {
    . = ALIGN(4);
    *(.bl_scratch)
    *(.bl_scratch*)
    . = ALIGN(4);
  } >BL_SCRATCH

  /DISCARD/ :
  {
    libc.a ( * )
    libm.a ( * )
    libgcc.a ( * )
  }

  .ARM.attributes 0 : { *(.ARM.attributes) }
}
