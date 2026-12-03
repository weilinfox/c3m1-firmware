/*
 * Linker script for C3M1 Updatable App (STM32F103ZET6: 512 KB Flash, 64 KB SRAM)
 *
 * Flash:
 *   0x08010000 .. 0x080101FF : App ISR vector table (SCB->VTOR = 0x08010000)
 *   0x08010200 .. 0x0801027F : Fixed 128-byte C3AP App image header (patched post-link)
 *   0x08010280 .. 0x0806FFFF : App code, rodata, .data LMA (384 KB max, < 0x08070000)
 *
 * SRAM:
 *   0x20000000 .. 0x200015FF : Reserved for Bootloader shared drivers + RTT + 32 B mailbox (UNTOUCHED)
 *   0x20001600 .. 0x2000FFFF : App .data + .bss + heap + stack (58.5 KB, _estack = 0x20010000)
 */

ENTRY(Reset_Handler)

_estack = 0x20010000;

_Min_Heap_Size  = 0x0;    /* Dynamic heap disabled (_sbrk always returns ENOMEM) */
_Min_Stack_Size = 0x2200; /* 8.5 KB guaranteed minimum stack (covers ~8.1 KB AEB color-warp + nested IRQ peak) */

MEMORY
{
  RAM   (xrw) : ORIGIN = 0x20001600, LENGTH = 59904
  FLASH (rx)  : ORIGIN = 0x08010000, LENGTH = 384K /* Hard stop before 0x08070000 ShutterCount */
}

SECTIONS
{
  .isr_vector 0x08010000 :
  {
    . = ALIGN(4);
    KEEP(*(.isr_vector))
    . = ALIGN(4);
  } >FLASH

  ASSERT(. <= 0x08010200, "App .isr_vector overflows 0x08010200")

  .app_header 0x08010200 :
  {
    . = ALIGN(4);
    KEEP(*(.app_header))
    . = ALIGN(4);
  } >FLASH

  ASSERT(. == 0x08010280, "App .app_header must be exactly 128 bytes at 0x08010200")

  .text 0x08010280 :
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
    *(.RamFunc)
    *(.RamFunc*)
    . = ALIGN(4);
    _edata = .;
  } >RAM AT> FLASH

  .bss :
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
  } >RAM

  ._user_heap_stack :
  {
    . = ALIGN(8);
    PROVIDE(end = .);
    PROVIDE(_end = .);
    . = . + _Min_Heap_Size;
    . = . + _Min_Stack_Size;
    . = ALIGN(8);
  } >RAM

  /DISCARD/ :
  {
    libc.a ( * )
    libm.a ( * )
    libgcc.a ( * )
  }

  .ARM.attributes 0 : { *(.ARM.attributes) }
}
