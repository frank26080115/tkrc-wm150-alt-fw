# WM150 HID bootloader. The default target builds firmware only.
PREFIX ?= arm-none-eabi-
CC := $(PREFIX)gcc
OBJCOPY := $(PREFIX)objcopy
SIZE := $(PREFIX)size
HOST_CC ?= clang
PYTHON ?= python

BUILD_DIR := build
ifeq ($(WM_BOOT_BEEPS),0)
BUILD_DIR := build/silent
BEEP_FLAGS := -DWM_BOOT_BEEPS=0
endif
ifeq ($(WM_BOOT_SCREEN),0)
BUILD_DIR := $(BUILD_DIR)/no-screen
SCREEN_FLAGS := -DWM_BOOT_SCREEN=0
else
SCREEN_SOURCES := Src/boot_screen.c Src/boot_art.c
SHARED_SCREEN := ../src/screen/lcd.c ../src/screen/splash_decoder.c
endif
TARGET := $(BUILD_DIR)/hid_bootloader
LINKER_SCRIPT := GD32F103CBT6.ld
PERIPH := Libs/GD32F10x_standard_peripheral
USBD := Libs/GD32F10x_usbd_library/usbd

SOURCES := Src/main.c Src/board.c Src/beep.c Src/usb.c Src/hid.c Src/flash.c $(SCREEN_SOURCES)
SOURCES += $(addprefix $(PERIPH)/Source/gd32f10x_,adc.c crc.c fmc.c gpio.c rcu.c)
OBJECTS := $(addprefix $(BUILD_DIR)/,$(notdir $(SOURCES:.c=.o))) \
           $(SHARED_SCREEN:../src/screen/%.c=$(BUILD_DIR)/shared_%.o) $(BUILD_DIR)/startup.o
vpath %.c Src $(PERIPH)/Source

ARCH := -mcpu=cortex-m3 -mthumb
CPPFLAGS := -DGD32F10X_MD -IInc -ICMSIS/Include -ICMSIS/GD/GD32F10x/Include
CPPFLAGS += -I$(PERIPH)/Include -I$(USBD)/Include -I../inc $(BEEP_FLAGS) $(SCREEN_FLAGS)
ifdef WM_BOOT_KNOB_MAX_ADC
CPPFLAGS += -DWM_BOOT_KNOB_MAX_ADC=$(WM_BOOT_KNOB_MAX_ADC)
endif
CFLAGS := -std=c11 -Wall -Wextra -Wshadow -Os -g3 -ffreestanding -fno-common
CFLAGS += -ffunction-sections -fdata-sections --specs=nano.specs
LDFLAGS := -nostartfiles --specs=nano.specs --specs=nosys.specs -T$(LINKER_SCRIPT)
LDFLAGS += -Wl,--gc-sections,--nmagic,-z,noexecstack,-Map=$(TARGET).map

.PHONY: all wm150 size test boot-art
.DELETE_ON_ERROR:

all: $(TARGET).bin $(TARGET).hex size
wm150: all

boot-art:
	$(PYTHON) -B ../tools/splash_generator.py --boot

TEST_SOURCES := Tests/bootloader_test.c Src/beep.c Src/usb.c Src/hid.c Src/flash.c
test: | $(BUILD_DIR)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -ITests -IInc $(BEEP_FLAGS) $(SCREEN_FLAGS) $(TEST_SOURCES) -o $(BUILD_DIR)/bootloader_test.exe
	$(BUILD_DIR)/bootloader_test.exe
ifneq ($(WM_BOOT_SCREEN),0)
	$(HOST_CC) -std=c11 -Wall -Wextra -Werror -I../inc ../tests/test_splash.c ../src/screen/splash_decoder.c Src/boot_art.c -o $(BUILD_DIR)/boot_art_test.exe
	$(BUILD_DIR)/boot_art_test.exe
endif
	$(PYTHON) -B -m unittest discover -s py_tool

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(TARGET).hex: $(TARGET).elf
	$(OBJCOPY) -O ihex $< $@

size: $(TARGET).elf
	$(SIZE) $<

$(TARGET).elf: $(OBJECTS) $(LINKER_SCRIPT) Makefile
	$(CC) $(ARCH) $(LDFLAGS) $(OBJECTS) -o $@

$(BUILD_DIR)/%.o: %.c Makefile | $(BUILD_DIR)
	$(CC) $(ARCH) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/shared_%.o: ../src/screen/%.c Makefile | $(BUILD_DIR)
	$(CC) $(ARCH) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/startup.o: Src/startup.s Makefile | $(BUILD_DIR)
	$(CC) $(ARCH) -g3 -c $< -o $@

$(BUILD_DIR):
ifeq ($(OS),Windows_NT)
	powershell.exe -NoProfile -NonInteractive -Command "[void][IO.Directory]::CreateDirectory('$@')"
else
	mkdir -p "$@"
endif

-include $(OBJECTS:.o=.d)
