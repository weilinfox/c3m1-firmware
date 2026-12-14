# C3M1 Updatable App Makefile (0x08010000, 384 KB Flash / 58.5 KB RAM @ 0x20001600)

ROOT      := ..
TARGET    := c3m1_app
BUILD_DIR := $(ROOT)/build/app

PREFIX    ?= arm-none-eabi-
CC        := $(PREFIX)gcc
AS        := $(PREFIX)gcc -x assembler-with-cpp
OBJCOPY   := $(PREFIX)objcopy
SIZE      := $(PREFIX)size

OPT            ?= -O1
DEBUG          ?= -g3
DEBUG_LOG      ?= 0
C3M1_BOOT_LOGO ?= 1

CPU       := -mcpu=cortex-m3
MCU       := $(CPU) -mthumb -mfloat-abi=soft

C_DEFS    := \
	-DDEBUG \
	-DC3M1_APP_BUILD=1 \
	-DC3M1_DEBUG_LOG=$(DEBUG_LOG) \
	-DC3M1_BOOT_LOGO=$(C3M1_BOOT_LOGO) \
	-DUSE_HAL_DRIVER \
	-DSTM32F103xE

C_INCLUDES := \
	-I$(ROOT)/build \
	-I$(ROOT)/shared \
	-I$(ROOT)/Core/Inc \
	-I$(ROOT)/Drivers/STM32F1xx_HAL_Driver/Inc \
	-I$(ROOT)/Drivers/STM32F1xx_HAL_Driver/Inc/Legacy \
	-I$(ROOT)/Drivers/CMSIS/Device/ST/STM32F1xx/Include \
	-I$(ROOT)/Drivers/CMSIS/Include \
	-I$(ROOT)/FATFS/Target \
	-I$(ROOT)/FATFS/App \
	-I$(ROOT)/Middlewares/Third_Party/FatFs/src \
	-I$(ROOT)/Middlewares/Third_Party/FatFs/src/drivers

# FatFs, SDIO/HAL_SD, stmflash/HAL_FLASH, LCD/fonts, and SEGGER RTT live in Bootloader (routed via app/Src/bl_shim.c)
C_SOURCES := \
	app/Src/app_header.c \
	app/Src/bl_shim.c \
	Core/Src/adc.c \
	Core/Src/boot_anim.c \
	Core/Src/c3m1_cfg.c \
	Core/Src/c3m1_clock.c \
	Core/Src/c3m1_dng.c \
	Core/Src/c3m1_i18n.c \
	Core/Src/c3m1_jdec.c \
	Core/Src/c3m1_jpeg.c \
	Core/Src/c3m1_lut.c \
	Core/Src/c3m1_opt_rx.c \
	Core/Src/c3m1_trng_qr.c \
	Core/Src/c3m1_ui_text.c \
	Core/Src/fsmc.c \
	Core/Src/gpio.c \
	Core/Src/main.c \
	Core/Src/menu.c \
	Core/Src/playback.c \
	Core/Src/stm32f1xx_hal_msp.c \
	Core/Src/stm32f1xx_it.c \
	Core/Src/syscalls.c \
	Core/Src/sysmem.c \
	Core/Src/system_stm32f1xx.c \
	Core/Src/tim.c \
	Core/Src/usart.c \
	Drivers/BSP/EXTI/exti.c \
	Drivers/BSP/KEY/key.c \
	Drivers/BSP/OV7725/ov7725.c \
	Drivers/BSP/OV7725/sccb.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_cortex.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_dma.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_exti.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_gpio.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_gpio_ex.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_pwr.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_rcc.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_rcc_ex.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_sram.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_tim.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_tim_ex.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_uart.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_ll_fsmc.c \
	Drivers/SYSTEM/delay/delay.c

ASM_SOURCES := \
	Core/Startup/startup_stm32f103zetx.s

CFLAGS := $(MCU) -std=gnu11 $(DEBUG) $(OPT) $(C_DEFS) $(C_INCLUDES) \
	-Wall -fno-strict-aliasing -ffunction-sections -fdata-sections --specs=nano.specs

ASFLAGS := $(MCU) $(DEBUG) -DDEBUG --specs=nano.specs

LDSCRIPT := STM32F103ZETX_APP.ld
LDFLAGS  := $(MCU) -T$(LDSCRIPT) --specs=nosys.specs --specs=nano.specs \
	-static -Wl,-Map=$(BUILD_DIR)/$(TARGET).map -Wl,--gc-sections \
	-Wl,--no-warn-rwx-segments \
	-Wl,--start-group -lc -lm -Wl,--end-group

OBJECTS := \
	$(patsubst %.c,$(BUILD_DIR)/obj/%.o,$(C_SOURCES)) \
	$(patsubst %.s,$(BUILD_DIR)/obj/%.o,$(ASM_SOURCES))
DEPS := $(OBJECTS:.o=.d)

.PHONY: all clean

all: $(BUILD_DIR)/$(TARGET).elf $(BUILD_DIR)/$(TARGET)_raw.bin
	$(SIZE) $(BUILD_DIR)/$(TARGET).elf

$(BUILD_DIR)/obj/%.o: $(ROOT)/%.c Makefile
	@mkdir -p $(dir $@)
	$(CC) -c $(CFLAGS) -MMD -MP -MF"$(@:.o=.d)" $< -o $@

$(BUILD_DIR)/obj/%.o: $(ROOT)/%.s Makefile
	@mkdir -p $(dir $@)
	$(AS) -c $(ASFLAGS) -MMD -MP -MF"$(@:.o=.d)" $< -o $@

$(BUILD_DIR)/$(TARGET).elf: $(OBJECTS) $(LDSCRIPT) Makefile
	@mkdir -p $(BUILD_DIR)
	$(CC) $(OBJECTS) $(LDFLAGS) -o $@

$(BUILD_DIR)/$(TARGET)_raw.bin: $(BUILD_DIR)/$(TARGET).elf
	$(OBJCOPY) -O binary -S $< $@

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
