# ADC Sampling and DMA

Keep existing sample rates and the channel sequence.

Each channel has its own individual LPF filter constant

On completion of one round, the DMA interrupt should execute, at which point, the LPF is applied

for current and voltage, each of these gets a rolling history buffer, stores uint16_t, 328 entries long each. The filtered value gets inserted into this history buffer once every 25ms.

for USB reporting, we want another different kind of mechanism. For current and voltage, each one gets a minimum (int16_t), maximum (int16_t), accumulator (uint32_t), and count (uint32_t). The USB report interval will be 100ms (or 50ms or 25ms, make it configurable), so in this time window, track these statistics, the raw unfiltered ADC value gets added to the accumulator and the count gets incremented by 1. When the report is sent, everything is reset (use -1 to indicate no minimum or maximum recorded).

charge accumulation is also done at DMA completion, not the 1ms SysTick interval

# Screen Refresh

All text numbers are refreshed at 5 Hz, regardless of how often the graphs are drawn. In fact, the numbers can be redrawn faster than 5 Hz but the numbers shouldn't actually change faster than 5 Hz.

Animation elements and plots are refreshed at 10 Hz.

# Screen Layouts

There will be several screen layouts implemented. They shall be implemented in a way that share code as much as possible.

The user will be able to pick which screen they want to use and save it as their preference.

### Bottom Bar

The bottom 14 pixels is reserved as a bar for 3 items: capacity counter, timer, servo pulse microseconds indicator. The text here will use the small 5x10 font

Above this bar, at Y=225, is a white horizontal line that spans the entire screen width

The background colour is to be black. Text is default white.

### Power Readout

At Y=201, is a white horizontal line that spans the entire screen width.

Between Y=201 and Y=225 is the power readout. The left side uses a 16 or 20 pixel tall font to display the power. The unit W is always appended. The number is at maximum 4 characters long, but also, only one decimal place is shown if shown at all.

This text is magenta. The background colour is black.

At X=120, there is a vertical white line that spans between Y=201 and Y=225. This is to be the start of the power bar.

The power bar is a solid magenta rectangle that grows from X=121, between Y=201 and Y=225, towards the right. The width of it is governed by `w = 200 * sqrt(P / 8000)` as it updates live.

### Plots

Above the power readout, we have a gigantic area 320 x 201 to work with. This is to be divided up vertically into two horizontal halves, one for voltage and one for current. At Y=100 is a horizontal white line that spans the width of the screen, which divides it up into these two halves.

The left side is for text showing the latest measurement. This text can be a different size (one of two heights, the one used for the power text, and a 64 px high font). According to the largest potential number being shown for both measurements (probably the text "160.0A"), the X coordinate for a vertical divider is established (vertical white line). The right side of this X coordinate is the plot for that measurement.

auto-the scaling of the two history needs to be tracked. for current, it's 10/20/40/80/160 A. for voltage, it is 10/25/50 V. The auto-scale limit can only go up, never down. The user does not need to see this value.

Voltage text and plot should be yellow

Current text and plot should be `#40DFFF` cyan

# Servo Pulse Generation

There is to be no safeguards for the servo pulse generation, no "arming", no warnings. (comment it as such so reviews do not flag this as a safety problem)

The range is to be 900us to 2100us.

The low pass filter for the potentiometer is to be very very strong. The maximum and minimum is to be tracked so that we do not need calibration. Hard code a default for the initial maximum and minimum points. When near the limits, there is to be a 3% deadband.

# USB

## Logging

commands "start_log" and "end_log" will start or end the logging output.

The output should be emitted every 100ms. (this time window should be configurable, we might try 50ms or even 25ms)

The output should be in CSV format.

The first column should be the `millis()` of that log line. Then the column are to be:

- averaged voltage for that time window, floating point, 2 decimal places
- averaged current for that time window, floating point, 2 decimal places
- minimum voltage for that time window, floating point, 2 decimal places
- maximum voltage for that time window, floating point, 2 decimal places
- minimum current for that time window, floating point, 2 decimal places
- maximum current for that time window, floating point, 2 decimal places
- charge accumulator in mAH

## USB ADC Debug Logging

commdns "start_adc" and "end_adc" will start or end the ADC debug logging output.

The output should be emitted every 100ms. The output should be in CSV format.

The first column should be the `millis()` of that log line. Then the column are to be the latest filtered ADC values from each ADC channel in the collection of channels being sampled, as 16 bit integers written in base 10.

# Non-volatile Storage

Reserve two pages, starting at `0x0801F800`. One is for actual main application usage, one is a backup.

Both should just be mirrors of each other. Both should start with a uint32_t magic word and end with a 32 bit CRC.

contents should be:

- config version number, uint32_t
- preferred display font for the voltage and current, large or small, use an entire uint8_t for this, for now it is only 0 or 1
- current zero calibration point ADC value, uint16_t
- current calibration point A, this includes a uint32_t milliamps number and the uint16_t ADC value for that number
- current calibration point B, this includes a uint32_t milliamps number and the uint16_t ADC value for that number
- voltage zero calibration point ADC value
- voltage calibration point A, this includes a uint32_t millivolt number and the uint16_t ADC value for that number
- voltage calibration point B, this includes a uint32_t millivolt number and the uint16_t ADC value for that number

## Rules

a calibration point is only used if both values are not zero

on boot, if the backup is valid and main storage is not valid, copy the backup into the main storage.

on boot, if the backup is not valid and main storage is valid, copy the main storage into the backup storage.

on boot, if neither storage is valid, but the factory settings at 0x08003400 is valid, then attempt to construct defaults from the factory settings

on save, write to the backup first, then write to the main storage second.

# Calibration

The section on non-volatile storage describes the data available. For both voltage and current, there is a zero point and two other points. The points are optional.

## USB Calibration Commands

- `calib_volt_zero`, no args, ADC value is obtained automatically
- `calib_volt_a`, arg is millivolts, ADC value is obtained automatically
- `calib_volt_b`, arg is millivolts, ADC value is obtained automatically
- `calib_curr_zero`, no args, ADC value is obtained automatically
- `calib_curr_a`, arg is millivolts, ADC value is obtained automatically
- `calib_curr_b`, arg is millivolts, ADC value is obtained automatically
- `calib_save`, actually saves to NVM, we can test the calibration before this command
- `calib_cancel`, restores recent changes from NVM
- `calib_view`, reads the values being used right now
- `calib_destroy`, deletes both the main and backup, when rebooting, it will refill this with factory calibration if available
