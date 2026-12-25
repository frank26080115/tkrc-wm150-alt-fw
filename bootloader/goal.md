In case we need to, We want to replace the existing bootloader with our own.

The bootloader should be activated by satisfying a few conditions:

- PWM output pin is driven high
- USB is plugged in
- Knob is set to a low ADC reading

The application address is 0x08009000, read `reverse-engineering\flash-map.md`

The hardware mappings from `inc\wm_hardware.h` will be useful
