# Invoked from the repository root by src/demos/build.bat. Reuse the
# application linker script, USB stack, toolchain and HID image stamp.
override BUILD_DIR := build/demos
override TARGET := $(BUILD_DIR)/wm150-demo
PHOTO_DEMO := 1
override C_SOURCES = src/demos/main.c src/demos/demo_cli.c src/demos/demo_screens.c \
    src/platform/system_clock.c src/init.c src/sys_utils.c src/version.c \
    src/middle/io_utils.c src/middle/ppm.c src/middle/spi.c src/middle/usb_cdc.c \
    src/screen/lcd.c src/screen/drawing.c src/screen/display_text.c src/data/meter_fonts.c \
    src/screen/splash_decoder.c src/data/splash_data.c $(USB_SOURCES) \
    $(addprefix $(GD32_PERIPH)/Source/gd32f10x_,fmc.c gpio.c misc.c rcu.c spi.c timer.c)

include Makefile

CPPFLAGS += -I$(BUILD_DIR)
PICTURES := $(addprefix src/demos/screens/,new-meter-small.png new-meter-large.png old-meter.png new-pc-stream.png)

$(OBJECTS) $(TARGET).elf: src/demos/Makefile
$(BUILD_DIR)/src/demos/demo_screens.o: $(BUILD_DIR)/screens.h
$(BUILD_DIR)/screens.h: src/demos/encode.py tools/splash_generator.py $(PICTURES) art/boot.png | $(BUILD_DIR)
	$(PYTHON) -B "$<" "$@"
