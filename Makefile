CROSS_COMPILE ?= arm-none-eabi-

CC := $(CROSS_COMPILE)gcc
OBJCOPY := $(CROSS_COMPILE)objcopy
HOST_CC ?= clang
HOST_FLAGS := -std=c11 -O2 -Wall -Wextra -Werror -Iinc
PYTHON ?= python
STAMP_IMAGE := bootloader/py_tool/stamp_image.py

BUILD_DIR := build
# Unspecified options use inc/wm_config.h. Pass explicit zeros through too.
OPTIONS := WM_COMPACT_FONTS WM_FAST_DUAL_ADC WM_FAST_100KHZ WM_FAST_200KHZ
ifneq ($(filter-out 0 1,$(foreach opt,$(OPTIONS),$($(opt)))),)
$(error Firmware switches must be 0 or 1)
endif
ifeq ($(WM_COMPACT_FONTS),1)
BUILD_DIR := build/compact
endif
ifeq ($(WM_FAST_200KHZ),1)
ifeq ($(WM_FAST_100KHZ),1)
$(error Select only one fast streaming rate)
endif
ifeq ($(WM_FAST_DUAL_ADC),0)
$(error 200 kHz requires dual ADC sampling)
endif
WM_FAST_DUAL_ADC := 1
endif
# The default image is dual ADC. Preserve the explicit dual build path.
ifeq ($(WM_FAST_DUAL_ADC),1)
BUILD_DIR := $(BUILD_DIR)/dual
else ifeq ($(WM_FAST_DUAL_ADC),0)
BUILD_DIR := $(BUILD_DIR)/sequential
endif
ifeq ($(WM_FAST_200KHZ),1)
BUILD_DIR := $(BUILD_DIR)/200khz
else ifeq ($(WM_FAST_100KHZ),1)
BUILD_DIR := $(BUILD_DIR)/100khz
endif
CONFIG_FLAGS := $(foreach opt,$(OPTIONS),$(if $($(opt)),-D$(opt)=$($(opt))))
override HOST_FLAGS += $(CONFIG_FLAGS)
TARGET := $(BUILD_DIR)/wm150
LINKER_SCRIPT := linker/wm150_app.ld
CMSIS_DEVICE := libs/CMSIS/GD/GD32F10x
GD32_PERIPH := libs/GD32F10x_standard_peripheral
USBD := libs/GD32F10x_usbd_library
CDC := $(USBD)/class/device/cdc
CLI := libs/embedded_cli

C_SOURCES := $(wildcard src/*.c src/usb_cli/*.c src/screen/*.c src/middle/*.c src/platform/*.c src/data/*.c)
C_SOURCES += $(addprefix $(GD32_PERIPH)/Source/gd32f10x_,adc.c dma.c exti.c fmc.c \
             gpio.c misc.c pmu.c rcu.c spi.c timer.c)
USB_SOURCES := $(addprefix $(USBD)/device/Source/,usbd_core.c usbd_enum.c usbd_transc.c)
USB_SOURCES += $(USBD)/usbd/Source/usbd_lld_core.c $(USBD)/usbd/Source/usbd_lld_int.c
USB_SOURCES += $(CDC)/Source/cdc_acm_core.c
C_SOURCES += $(USB_SOURCES)
ASM_SOURCES := $(wildcard src/platform/*.s)
OBJECTS := $(C_SOURCES:%.c=$(BUILD_DIR)/%.o) $(ASM_SOURCES:%.s=$(BUILD_DIR)/%.o)
OBJECT_DIRS := $(sort $(patsubst %/,%,$(dir $(OBJECTS))))

ARCH_FLAGS := -mcpu=cortex-m3 -mthumb
CPPFLAGS := -DGD32F10X_MD -Iinc -Ilibs/CMSIS -I$(CMSIS_DEVICE)/Include -I$(GD32_PERIPH)/Include
USB_INCLUDES := -I$(CLI) -I$(USBD)/device/Include -I$(USBD)/usbd/Include -I$(CDC)/Include
CPPFLAGS += $(USB_INCLUDES) $(CONFIG_FLAGS)
CFLAGS := -std=c11 -Os -g3 -Wall -Wextra --specs=nano.specs -ffreestanding -ffunction-sections -fdata-sections
LDFLAGS := -nostartfiles --specs=nano.specs --specs=nosys.specs
LDFLAGS += -Wl,--nmagic,-z,noexecstack,--gc-sections
LDLIBS := -lm

# Share code between the drivers and vendor HAL to fit the stock-loader
# update footprint. Keep the application and its debug entry points separate.
ifndef PHOTO_DEMO
DRIVERS := $(filter $(BUILD_DIR)/libs/% $(BUILD_DIR)/src/middle/% $(BUILD_DIR)/src/platform/%.o,$(OBJECTS))
$(DRIVERS) $(BUILD_DIR)/src/init.o: CFLAGS += -flto
LDFLAGS += -Os -flto
endif

ifeq ($(OS),Windows_NT)
make_directory = powershell.exe -NoProfile -NonInteractive -Command "[void][IO.Directory]::CreateDirectory('$@')"
else
make_directory = mkdir -p "$@"
endif

.PHONY: all size test test-cli
.DELETE_ON_ERROR:
.SECONDEXPANSION:

all: size $(TARGET).hex

# Count every byte in the stamped image against the HID application slot.
size: $(TARGET).bin
	@$(PYTHON) -B -c "from pathlib import Path; from bootloader.py_tool.fw_update import APP_BASE, APP_END; used = Path('$<').stat().st_size; total = APP_END - APP_BASE; print(f'Application flash   {used:,} of {total:,} bytes used   {total-used:,} bytes free ({(total-used)/1024:.2f} KiB)')"

STORE_SOURCES := src/settings_store.c src/meter_curve.c
SERVO_SOURCES := src/middle/ppm.c tests/ppm/hardware.c
SPLASH_SOURCES := src/screen/splash_decoder.c src/data/splash_data.c
SCREEN_SOURCES := src/screen/screen.c src/screen/display_frame.c src/screen/display_text.c \
                  src/data/meter_fonts.c tests/panel.c
RUNTIME_SOURCES := src/runtime.c src/usb_cli/fast_stream.c src/meter_session.c src/meter_model.c \
                   src/data/splash_data.c $(STORE_SOURCES)

test: test-cli | $(BUILD_DIR)
	$(HOST_CC) $(HOST_FLAGS) tests/test_meter_curve.c src/meter_curve.c -o $(BUILD_DIR)/test_meter_curve.exe
	$(BUILD_DIR)/test_meter_curve.exe
	$(HOST_CC) $(HOST_FLAGS) tests/test_meter_model.c src/meter_model.c src/meter_curve.c \
	    -o $(BUILD_DIR)/test_meter_model.exe
	$(BUILD_DIR)/test_meter_model.exe
	$(HOST_CC) $(HOST_FLAGS) tests/test_settings_store.c $(STORE_SOURCES) -o $(BUILD_DIR)/test_settings_store.exe
	$(BUILD_DIR)/test_settings_store.exe
	$(HOST_CC) $(HOST_FLAGS) -Itests/flash tests/test_settings_flash.c src/middle/settings_flash.c \
	    $(STORE_SOURCES) -o $(BUILD_DIR)/test_settings_flash.exe
	$(BUILD_DIR)/test_settings_flash.exe
	$(HOST_CC) $(HOST_FLAGS) tests/test_meter_session.c src/meter_session.c src/meter_model.c \
	    $(STORE_SOURCES) -o $(BUILD_DIR)/test_meter_session.exe
	$(BUILD_DIR)/test_meter_session.exe
	$(HOST_CC) $(HOST_FLAGS) -Itests/adc -I$(GD32_PERIPH)/Include tests/test_adc.c \
	    src/middle/adc.c $(GD32_PERIPH)/Source/gd32f10x_adc.c -o $(BUILD_DIR)/test_adc.exe
	$(BUILD_DIR)/test_adc.exe
	$(HOST_CC) $(HOST_FLAGS) -Itests/ppm -I$(GD32_PERIPH)/Include tests/test_ppm.c \
	    $(SERVO_SOURCES) -o $(BUILD_DIR)/test_ppm.exe
	$(BUILD_DIR)/test_ppm.exe
	$(HOST_CC) $(HOST_FLAGS) -Itests/timebase -I$(GD32_PERIPH)/Include tests/test_timebase.c \
	    src/init.c src/sys_utils.c -o $(BUILD_DIR)/test_timebase.exe
	$(BUILD_DIR)/test_timebase.exe
	$(HOST_CC) $(HOST_FLAGS) tests/test_fast_stream.c src/usb_cli/fast_stream.c -o $(BUILD_DIR)/test_fast_stream.exe
	$(BUILD_DIR)/test_fast_stream.exe
	$(HOST_CC) $(HOST_FLAGS) tests/test_stream_csv.c src/usb_cli/stream_csv.c src/meter_model.c src/meter_curve.c \
	    -o $(BUILD_DIR)/test_stream_csv.exe
	$(BUILD_DIR)/test_stream_csv.exe
	$(HOST_CC) $(HOST_FLAGS) -Itests/ppm -I$(GD32_PERIPH)/Include tests/test_runtime.c \
	    $(RUNTIME_SOURCES) $(SERVO_SOURCES) $(SCREEN_SOURCES) -o $(BUILD_DIR)/test_runtime.exe
	$(BUILD_DIR)/test_runtime.exe
	$(HOST_CC) $(HOST_FLAGS) tests/test_splash.c $(SPLASH_SOURCES) -o $(BUILD_DIR)/test_splash.exe
	$(BUILD_DIR)/test_splash.exe
	$(HOST_CC) -Itests/presentation $(HOST_FLAGS) tests/test_presentation.c src/screen/lcd.c \
	    $(SPLASH_SOURCES) src/data/meter_fonts.c src/version.c -o $(BUILD_DIR)/test_presentation.exe
	$(BUILD_DIR)/test_presentation.exe
	$(HOST_CC) $(HOST_FLAGS) -Itests/lcd_dma -I$(GD32_PERIPH)/Include tests/test_lcd_dma.c \
	    src/screen/lcd.c src/middle/spi.c $(GD32_PERIPH)/Source/gd32f10x_spi.c -o $(BUILD_DIR)/test_lcd_dma.exe
	$(BUILD_DIR)/test_lcd_dma.exe
	$(HOST_CC) $(HOST_FLAGS) tests/test_display_text.c src/screen/display_text.c src/data/meter_fonts.c \
	    -o $(BUILD_DIR)/test_display_text.exe
	$(BUILD_DIR)/test_display_text.exe
	$(HOST_CC) $(HOST_FLAGS) tests/test_screen.c $(SCREEN_SOURCES) src/meter_model.c src/meter_curve.c \
	    -o $(BUILD_DIR)/test_screen.exe
	$(BUILD_DIR)/test_screen.exe

# Link the servo register model separately from the USB packet RAM model.
test-cli: | $(BUILD_DIR)
	$(HOST_CC) $(HOST_FLAGS) -Itests/ppm -I$(GD32_PERIPH)/Include -c src/middle/ppm.c \
	    -o $(BUILD_DIR)/test_cli_ppm.o
	$(HOST_CC) $(HOST_FLAGS) -Itests/ppm -I$(GD32_PERIPH)/Include -c tests/ppm/hardware.c \
	    -o $(BUILD_DIR)/test_cli_timer.o
	$(HOST_CC) -Itests/usb $(HOST_FLAGS) $(USB_INCLUDES) \
	    -include tests/usb/gd32f10x.h tests/test_cli.c src/usb_cli/cli.c src/version.c \
	    src/usb_cli/stream.c src/usb_cli/stream_csv.c $(BUILD_DIR)/test_cli_ppm.o $(BUILD_DIR)/test_cli_timer.o \
	    $(RUNTIME_SOURCES) $(SCREEN_SOURCES) src/middle/usb_cdc.c $(USB_SOURCES) -o $(BUILD_DIR)/test_cli.exe
	$(BUILD_DIR)/test_cli.exe

$(BUILD_DIR)/%.bin: $(BUILD_DIR)/%.elf
	$(OBJCOPY) -O binary "$<" "$@"

$(BUILD_DIR)/%.hex: $(BUILD_DIR)/%.elf
	$(OBJCOPY) -O ihex "$<" "$@"

$(TARGET).elf: $(OBJECTS) $(LINKER_SCRIPT) Makefile $(STAMP_IMAGE) bootloader/py_tool/fw_update.py
	$(CC) $(ARCH_FLAGS) $(LDFLAGS) -T$(LINKER_SCRIPT) -Wl,-Map=$(TARGET).map $(OBJECTS) $(LDLIBS) -o "$@"
	$(PYTHON) -B "$(STAMP_IMAGE)" "$(OBJCOPY)" "$@"

ifndef PHOTO_DEMO
# Raw ToolkitRC update. Put startup first so Reset_Handler immediately
# follows the vectors. Share the meter objects except for the CLI and art.
FACTORY := $(BUILD_DIR)/wm150-factory
FACTORY_C := $(filter-out src/usb_cli/cli.c src/data/splash_data.c,$(C_SOURCES)) src/data/factory/splash_data.c
FACTORY_OBJECTS := $(ASM_SOURCES:%.s=$(BUILD_DIR)/%.o) \
                   $(FACTORY_C:%.c=$(BUILD_DIR)/%.o) $(BUILD_DIR)/factory_cli.o
OBJECT_DIRS += $(BUILD_DIR)/src/data/factory

# Distribution image: use the smaller factory artwork and startup order,
# with the regular CLI, PA8 marker and HID v4 stamp.
RELEASE_APP := $(BUILD_DIR)/wm150-release
RELEASE_OBJECTS := $(FACTORY_OBJECTS:$(BUILD_DIR)/factory_cli.o=$(BUILD_DIR)/src/usb_cli/cli.o)

.PHONY: release-app
release-app: $(RELEASE_APP).bin $(RELEASE_APP).hex

$(RELEASE_APP).elf: $(RELEASE_OBJECTS) linker/wm150_release.ld $(LINKER_SCRIPT) Makefile $(STAMP_IMAGE) bootloader/py_tool/fw_update.py
	$(CC) $(ARCH_FLAGS) $(LDFLAGS) -Tlinker/wm150_release.ld -Wl,-Map=$(RELEASE_APP).map $(RELEASE_OBJECTS) $(LDLIBS) -o "$@"
	$(PYTHON) -B "$(STAMP_IMAGE)" "$(OBJCOPY)" "$@"

.PHONY: factory
all: factory
factory: $(BUILD_DIR)/app.upg $(FACTORY).hex

$(BUILD_DIR)/app.upg: $(FACTORY).bin
	$(PYTHON) -B -c "from shutil import copyfile; copyfile('$<', '$@')"

$(FACTORY).elf: $(FACTORY_OBJECTS) linker/wm150_factory.ld $(LINKER_SCRIPT) Makefile
	$(CC) $(ARCH_FLAGS) $(LDFLAGS) -Tlinker/wm150_factory.ld -Wl,-Map=$(FACTORY).map $(FACTORY_OBJECTS) $(LDLIBS) -o "$@"

$(BUILD_DIR)/factory_cli.o: src/usb_cli/cli.c Makefile | $(BUILD_DIR)
	$(CC) $(ARCH_FLAGS) $(CPPFLAGS) -DWM_FACTORY_LOADER=1 $(CFLAGS) -MMD -MP -c "$<" -o "$@"

-include $(BUILD_DIR)/factory_cli.d $(BUILD_DIR)/src/data/factory/splash_data.d
endif

$(BUILD_DIR)/%.o: %.c Makefile | $$(@D)
	$(CC) $(ARCH_FLAGS) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c "$<" -o "$@"

$(BUILD_DIR)/%.o: %.s Makefile | $$(@D)
	$(CC) $(ARCH_FLAGS) -g3 -c "$<" -o "$@"

$(BUILD_DIR) $(OBJECT_DIRS):
	$(make_directory)

-include $(C_SOURCES:%.c=$(BUILD_DIR)/%.d)
