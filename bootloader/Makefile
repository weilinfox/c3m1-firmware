# C3M1 Bootloader Makefile (0x08000000, 64 KB Flash / 5,600 B persistent BL_RAM)

ROOT      := ..
TARGET    := c3m1_bootloader
BUILD_DIR := $(ROOT)/build/bootloader

PREFIX    ?= arm-none-eabi-
CC        := $(PREFIX)gcc
AS        := $(PREFIX)gcc -x assembler-with-cpp
OBJCOPY   := $(PREFIX)objcopy
SIZE      := $(PREFIX)size

OPT       ?= -Os
DEBUG     ?= -g3

CPU       := -mcpu=cortex-m3
MCU       := $(CPU) -mthumb -mfloat-abi=soft

C_DEFS    := \
	-DC3M1_BL_BUILD=1 \
	-DC3M1_DEBUG_LOG=0 \
	-DUSE_HAL_DRIVER \
	-DSTM32F103xE

C_INCLUDES := \
	-I$(ROOT)/build \
	-I$(ROOT)/shared \
	-I$(ROOT)/bootloader/Src \
	-I$(ROOT)/Core/Inc \
	-I$(ROOT)/Drivers/STM32F1xx_HAL_Driver/Inc \
	-I$(ROOT)/Drivers/STM32F1xx_HAL_Driver/Inc/Legacy \
	-I$(ROOT)/Drivers/CMSIS/Device/ST/STM32F1xx/Include \
	-I$(ROOT)/Drivers/CMSIS/Include \
	-I$(ROOT)/FATFS/Target \
	-I$(ROOT)/FATFS/App \
	-I$(ROOT)/Middlewares/Third_Party/FatFs/src \
	-I$(ROOT)/Middlewares/Third_Party/FatFs/src/drivers

C_SOURCES := \
	bootloader/Src/bl_main.c \
	bootloader/Src/bl_api_table.c \
	bootloader/Src/bl_update.c \
	bootloader/Src/bl_fatfs.c \
	bootloader/Src/bl_rtt.c \
	bootloader/Src/bl_it.c \
	Core/Src/adc.c \
	Core/Src/c3m1_rtt.c \
	Core/Src/fsmc.c \
	Core/Src/gpio.c \
	Core/Src/sdio.c \
	Core/Src/stm32f1xx_hal_msp.c \
	Core/Src/syscalls.c \
	Core/Src/system_stm32f1xx.c \
	Drivers/BSP/LCD/lcd.c \
	Drivers/BSP/STMFLASH/stmflash.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_cortex.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_dma.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_flash.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_flash_ex.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_gpio.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_gpio_ex.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_pwr.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_rcc.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_rcc_ex.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_sd.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_hal_sram.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_ll_fsmc.c \
	Drivers/STM32F1xx_HAL_Driver/Src/stm32f1xx_ll_sdmmc.c \
	Drivers/SYSTEM/delay/delay.c \
	Drivers/SYSTEM/sys/sys.c \
	FATFS/Target/bsp_driver_sd.c \
	Middlewares/Third_Party/FatFs/src/diskio.c \
	Middlewares/Third_Party/FatFs/src/ff.c \
	Middlewares/Third_Party/FatFs/src/ff_gen_drv.c \
	Middlewares/Third_Party/FatFs/src/ffunicode.c \
	Middlewares/Third_Party/FatFs/src/drivers/sd_diskio.c

ASM_SOURCES := \
	Core/Startup/startup_stm32f103zetx.s

CFLAGS := $(MCU) -std=gnu11 $(DEBUG) $(OPT) $(C_DEFS) $(C_INCLUDES) \
	-Wall -fno-strict-aliasing -ffunction-sections -fdata-sections --specs=nano.specs

ASFLAGS := $(MCU) $(DEBUG) --specs=nano.specs

LDSCRIPT := STM32F103ZETX_BL.ld
LDFLAGS  := $(MCU) -T$(LDSCRIPT) --specs=nosys.specs --specs=nano.specs \
	-static -Wl,-Map=$(BUILD_DIR)/$(TARGET).map -Wl,--gc-sections \
	-Wl,--no-warn-rwx-segments \
	-Wl,--start-group -lc -lm -Wl,--end-group

OBJECTS := \
	$(patsubst %.c,$(BUILD_DIR)/obj/%.o,$(C_SOURCES)) \
	$(patsubst %.s,$(BUILD_DIR)/obj/%.o,$(ASM_SOURCES))
DEPS := $(OBJECTS:.o=.d)

.PHONY: all clean

all: $(BUILD_DIR)/$(TARGET).elf $(BUILD_DIR)/$(TARGET).hex $(BUILD_DIR)/$(TARGET).bin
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

$(BUILD_DIR)/$(TARGET).hex: $(BUILD_DIR)/$(TARGET).elf
	$(OBJCOPY) -O ihex $< $@

$(BUILD_DIR)/$(TARGET).bin: $(BUILD_DIR)/$(TARGET).elf
	$(OBJCOPY) -O binary -S $< $@

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
