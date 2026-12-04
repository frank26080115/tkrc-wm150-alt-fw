CROSS_COMPILE ?= arm-none-eabi-

CC := $(CROSS_COMPILE)gcc
OBJCOPY := $(CROSS_COMPILE)objcopy

BUILD_DIR := build
TARGET := $(BUILD_DIR)/wm150
LINKER_SCRIPT := linker/wm150_app.ld
CMSIS_DEVICE := libs/CMSIS/GD/GD32F10x
GD32_PERIPH := libs/GD32F10x_standard_peripheral

C_SOURCES := $(wildcard src/*.c src/middle/*.c src/platform/*.c src/data/*.c)
C_SOURCES += $(addprefix $(GD32_PERIPH)/Source/gd32f10x_,adc.c dma.c exti.c fmc.c \
             gpio.c misc.c pmu.c rcu.c spi.c timer.c)
ASM_SOURCES := $(wildcard src/platform/*.s)
OBJECTS := $(C_SOURCES:%.c=$(BUILD_DIR)/%.o) $(ASM_SOURCES:%.s=$(BUILD_DIR)/%.o)
OBJECT_DIRS := $(sort $(patsubst %/,%,$(dir $(OBJECTS))))

ARCH_FLAGS := -mcpu=cortex-m3 -mthumb
CPPFLAGS := -DGD32F10X_MD -Iinc -Ilibs/CMSIS -I$(CMSIS_DEVICE)/Include -I$(GD32_PERIPH)/Include
CFLAGS := -std=c11 -Os -g3 -Wall -Wextra -ffreestanding -ffunction-sections -fdata-sections
LDFLAGS := -nostartfiles --specs=nosys.specs -T$(LINKER_SCRIPT)
LDFLAGS += -Wl,--nmagic,-z,noexecstack,--gc-sections,-Map=$(TARGET).map

ifeq ($(OS),Windows_NT)
make_directory = powershell.exe -NoProfile -NonInteractive -Command "[void][IO.Directory]::CreateDirectory('$@')"
else
make_directory = mkdir -p "$@"
endif

.PHONY: all
.DELETE_ON_ERROR:
.SECONDEXPANSION:

all: $(TARGET).bin

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary "$<" "$@"

$(TARGET).elf: $(OBJECTS) $(LINKER_SCRIPT) Makefile
	$(CC) $(ARCH_FLAGS) $(LDFLAGS) $(OBJECTS) -o "$@"

$(BUILD_DIR)/%.o: %.c Makefile | $$(@D)
	$(CC) $(ARCH_FLAGS) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c "$<" -o "$@"

$(BUILD_DIR)/%.o: %.s Makefile | $$(@D)
	$(CC) $(ARCH_FLAGS) -g3 -c "$<" -o "$@"

$(OBJECT_DIRS):
	$(make_directory)

-include $(C_SOURCES:%.c=$(BUILD_DIR)/%.d)
