# WM150 USB CLI reference

## Connection

Open the meter's USB serial port in a terminal at **115200 baud, 8 data bits, no parity, 1 stop bit**. Disable local echo. The `>` prompt appears after startup. Press Enter to submit each command.

| Command | Description |
| --- | --- |
| `help` | Lists all commands. |
| `help pwm` | Displays usage for a specific command, in this case `pwm`. |
| `version` | Displays the firmware version. |

## CSV logging

| Start | Stop | Output |
| --- | --- | --- |
| `start_log` | `end_log` | Measurements every 100 ms by default. Accepts 25, 50 or 100 ms, e.g. `start_log 25`. |
| `start_adc` | `end_adc` | Filtered ADC readings every 100 ms. |

Only one stream can run at a time. Starting another stream replaces the current one. During CSV logging, the terminal displays no prompt or command echo. Enter the matching stop command to resume interactive use.

Measurement columns, in transmission order (no header)

```csv
millis,avg_V,avg_A,min_V,max_V,min_A,max_A,charge_mAh,energy_Wh,pwm_us
```

ADC columns, in transmission order (no header)

```csv
millis,PA3,PA4,PA6,PA7,PB0
```

## PC stream mode

`start_fast [Hz]` sends a JSON header followed by binary voltage and current pairs. Use `start_fast` for the firmware default (normally 50 kHz) or enter one of `10000`, `20000`, `25000`, `40000`, `50000` or `100000` in Hz. For example, `start_fast 40000` acquires 40,000 pairs per second. Unsupported rates leave the current mode unchanged.

The [desktop receiver](docs/fast-data-streaming.md#desktop-receiver) sends the command automatically. To request 40 kHz, run `python tools/usb_stream_rx.py --sample-rate 40000`.

The meter holds the last servo output and ignores the knob and all commands, including `reboot`. **A hardware reset or power cycle is required to exit.**

## Display layout

| Command | Description |
| --- | --- |
| `layout` | Shows the active, pending and saved settings. |
| `layout small`, `layout large` | Applies the selected text size immediately. |
| `layout random` | Selects a random text size at each boot. |
| `layout knob` | Selects the size at boot based on knob position. The lower half selects small text, the upper half large text. |
| `layout_save` | Saves the layout setting for subsequent boots. |

## Servo output

`pwm 1500` overrides the knob and sets the pulse width to 1,500 microseconds. Valid values are whole numbers from 900 to 2,100. Any negative value, e.g. `pwm -1`, restores knob control.

The override survives USB disconnection and clears on reboot. **Check the knob position before restoring control.** The servo may move immediately.

## Calibration

`calib_view` reports the baseline for current as `current_source`. Unsaved edits appear in the displayed points.

| Source | Current calibration |
| --- | --- |
| `saved` | Application settings, including any points you deliberately cleared |
| `factory` | This meter's original 0, 5 and 10 A points |
| `defaults` | Built-in 0, 1 and 5 A points |

The meter selects the first available source in that order. Without saved settings it uses the built-in voltage calibration. Factory data survives a settings reset but a full chip erase removes it.

Dual ADC builds include [first-board meter and stream points](docs/bench-measurements.md#dual-adc-calibration). If the meter imports factory current points, the PC uses that factory curve for current until you capture fast current points. Saved settings take priority even when some points are empty.

Hold the input steady during each capture and wait for the prompt before issuing another command. Enter reference readings in whole millivolts or milliamps without unit suffixes.

| Reference | Voltage example | Current example |
| --- | --- | --- |
| Zero | `calib_volt_zero` at verified 0 V | `calib_curr_zero` with the load off |
| Lower point A | `calib_volt_a 12000` at 12 V | `calib_curr_a 1000` at 1 A |
| Higher point B | `calib_volt_b 24000` at 24 V | `calib_curr_b 5000` at 5 A |

Each of these six commands measures the normal scan, 10 kHz and 100 kHz automatically. **Servo pulses pause during capture.** Hold the reference steady until the prompt returns, typically a little over a third of a second. The reply shows the normal ADC average and range followed by both fast averages. The meter resumes automatically. A failed capture leaves all three previous points intact.

For the [PC receiver](docs/fast-data-streaming.md#optional-conversion-to-engineering-units), capture **ordinary zero and at least one live reference** per channel. Start with zero, then A, then B if available. The receiver uses the two fast measurements directly at 10 and 100 kHz and interpolates ADC counts between them. It falls back to the meter curve for each channel missing a complete calibration. Check the labels on the plot for the active source.

Use the same ADC build for calibration and streaming. Switching between sequential and dual ADC firmware makes the previous fast points inapplicable. The first successful live capture with the new build replaces the previous fast set for both channels in RAM. Use `calib_cancel` to undo this before saving.

### Adjust zero while keeping the calibrated slopes

Use `calib_volt_zero_shift` at verified 0 V or `calib_curr_zero_shift` with the load off. Both affect only the normal meter curve and take no arguments. For current, keep the input near the normal operating voltage because the offset varies with input voltage.

If zero increases by 2.5 ADC counts, each existing reference also moves up by 2.5 counts. The mV or mA values stay fixed. The command reports the updated points. Use `calib_save` to keep them.

The ordinary `_zero` commands leave A and B fixed. If neither point exists, both methods use the nominal conversion.

### Record a sample and enter the reference later

`slow_sample` averages voltage and current over the same second without changing calibration. Record the external instrument readings during that second and keep the corresponding `ADC` numbers. Example output

```text
OK scans=9524
volt ADC=900.5 value=11534mV min=900 max=901
curr ADC=117.5 value=993mA min=117 max=118
```

`value` uses the meter's current calibration. Use the **external reading first**, followed by the **ADC average** from the same channel. Discard a reading marked `clipped`.

| Point | Voltage example | Current example |
| --- | --- | --- |
| A | `calib_volt_a_set 12000 900.5` | `calib_curr_a_set 1000 117.5` |
| B | `calib_volt_b_set 24182 1867.8125` | `calib_curr_b_set 5000 188.5625` |

The `_set` commands work with the equipment disconnected. They take no new sample and leave all fast points and their physical reference values unchanged. ADC counts accept up to four decimal places and round to the nearest 1/16 count.

### Review and save

Changes take effect immediately. If a new A would equal or exceed the existing B, clear B first.

| Command | Description |
| --- | --- |
| `calib_view` | Shows meter points, any 10 and 100 kHz points, unsaved changes and storage status. |
| `calib_clear curr b` | Removes one point at all three speeds. The first argument is `volt` or `curr`, the second is `zero`, `a` or `b`. |
| `calib_cancel` | Discards unsaved calibration changes. |
| `calib_save` | Saves calibration without changing the saved layout. |
| `calib_destroy` | **Erases both application settings pages, including the layout.** Reboot to use factory current calibration if valid, otherwise the built-in defaults. |

The first explicit calibration or layout save upgrades older application settings to version 2. Firmware that only understands version 1 cannot load the upgraded pages. Save before starting a stream if you want to retain changes after reboot.

## Restart and firmware updates

- `reboot` restarts the meter. Reopen the serial port after startup.
- `bootloader` requests USB HID update mode and restarts the meter. The original ToolkitRC bootloader may ignore the request and start the application normally. The [Python updater](bootloader/README.md#updating-the-application) issues this command automatically.
