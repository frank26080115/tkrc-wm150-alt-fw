# WM150 offline acceptance

Rows follow the [23 host cases](../new-fw-design-detailed.md#acceptance-cases)
in order. The IDs refer to the [confirmed decisions](../new-fw-design-detailed.md#1-confirmed-decisions).
Application files are relative to [src](../../src/). Test names are searchable
in [tests](../../tests/) and [bootloader](../../bootloader/).
See the [release record](04-streaming-and-release.md#release-record) for
the builds, results and image hashes.

## Meter and USB

Exercise `start_fast` with the [build default](../fast-data-streaming.md#firmware-builds)
and each of 10, 20, 25, 40, 50 and 100 kHz on sequential and dual builds.
Check the header against TIMER2 reload `72000000 / rate_hz - 1` and the channel
delay. All six rates use 71.5 sampling cycles except sequential 100 kHz, which
uses 41.5. Each completed DMA half supplies 15 pairs in a 60-byte binary write.
Verify the selected rate survives USB reconnect and ADC recovery.

| Case | Behavior checked | Production files | Host checks |
| --- | --- | --- | --- |
| 1 · D1, D3 | Erased boot without factory data, 0 / 819 / 4095 → 0 / 32 / 160 A, power, charge, CSV and first mirrored save | `settings_store.c`, `meter_curve.c`, `meter_model.c`, `usb_cli/stream_csv.c` | `test_codec_and_blank_boot`, `test_defaults_and_zero`, `test_preview_charge`, `test_default_current`, `test_stream_switches`, `test_saves` |
| 2 · D3, D8 | 100,000 scans at 12 A and 105 µs give 35 mAh in 10.5 s across log periods and stalls. Check arithmetic limits and synthetic zero-load bias | `meter_model.c`, `meter_curve.c`, `runtime.c` | `test_charge_and_cadence`, `test_scan_time`, `test_csv_cadence`, `test_arithmetic_limits`, `test_zero_drift` |
| 3 · D5, D8 | Independent steps and impulses on all five ranks, raw extrema and filtered ADC order | `middle/adc.c`, `meter_model.c`, `usb_cli/stream_csv.c` | `test_filter_response`, `test_meter_and_windows`, `test_filtered_adc`, `test_nonlinear_window`, `test_csv_windows` |
| 4 · D6, D8 | 10 s across tick wrap, 400 history pairs, 400 / 200 / 100 log rows and 100 ADC rows in separate runs | `meter_model.c`, `runtime.c`, `usb_cli/stream.c` | `test_elapsed_time`, `test_charge_and_cadence`, `test_csv_cadence` |
| 5 · D2, D8 | Close both raw windows at emission, 107 ms → `12307`, nonlinear mean → `5.00` A, reset extrema and sums, reject invalid windows | `meter_model.c`, `meter_curve.c`, `usb_cli/stream_csv.c`, `runtime.c`, `usb_cli/stream.c` | `test_log_boundary`, `test_nonlinear_window`, `test_fractional_window`, `test_invalid_windows`, `test_csv_windows` |
| 6 · D8, D9 | Replace CSV, ignore stale stops, keep metering during stalls, resume with one extended window or latest ADC snapshot | `usb_cli/cli.c`, `usb_cli/stream.c`, `runtime.c`, `middle/usb_cdc.c` | `test_commands`, `test_stream_switches`, `test_csv_windows`, `test_meter_and_windows`, `test_row_limits` |
| 7 · D5, D9 | From console or either CSV, finish started row, discard unfinished window, one acknowledgement and LF-terminated JSON header, static label and DMA offsets 0/5 → 0/30 halfwords or 0/15 dual words | `usb_cli/cli.c`, `usb_cli/stream.c`, `runtime.c`, `middle/adc.c`, `screen/screen.c` | `test_transport_handoff`, `test_stream_switches`, `test_fast_usb`, `test_scan_order_and_transition`, `test_fast_entry`, `test_fast_label` |
| 8 · D9 | Discard same-packet and later commands through delays and ADC recovery, including `reboot` | `usb_cli/cli.c`, `usb_cli/stream.c`, `runtime.c`, `sys_utils.c`, `middle/usb_cdc.c` | `test_fast_usb`, `test_fast_entry`, `test_elapsed_time` |
| HID entry | Only interactive `bootloader` requests HID on the next software reset. Ignore partial requests, cold starts and subsequent resets. Both images reserve the same eight SRAM bytes | `usb_cli/cli.c`, `sys_utils.c`, `boot_request.h`, `bootloader/Src/main.c` | `test_commands`, `test_boot_request`, `test_stream_switches`, `test_fast_usb`, `tools/check_release.py` |
| 9 · D5, D9 | Close, suspend, reconfiguration, USB reset and reopen discard queued data and partial DMA batches. Resume with fresh binary batches only. MCU reset restores five ranks | `middle/adc.c`, `middle/usb_cdc.c`, `usb_cli/stream.c`, `runtime.c`, `usb_cli/fast_stream.c` | `test_fast_usb`, `test_fast_sessions`, `test_stall_and_reconnect`, `test_fast_entry` |
| 10 · D5 | Independently decode 12,000 raw PA4/PA6 pairs in 48,000 bytes, including rails, impulses, CR/LF, fragmented reads and ring wrap | `runtime.c`, `usb_cli/fast_stream.c`, `usb_cli/stream.c` | `test_wire_examples`, `test_raw_stream`, `test_fast_entry`, `test_fast_delivery` |
| 11 · D5, D9 | Realign after any single-byte loss. Tags miss whole-pair loss. A full 480-pair ring drops incoming 15-pair batches without a text report | `usb_cli/fast_stream.c`, `usb_cli/stream.c`, `runtime.c`, `middle/usb_cdc.c` | `test_resync`, `test_stall_and_reconnect`, `test_fast_usb`, `test_fast_delivery` |

## Outputs, display and boot

| Case | Behavior checked | Production files | Host checks |
| --- | --- | --- | --- |
| 12 · D4, D10 | Failed ADC startup or restart, DMA errors, overrun and scan stalls latch PWM off. Constant samples and planned save gaps keep active pulses running | `middle/adc.c`, `runtime.c`, `middle/ppm.c` | `test_calibration_timeout`, `test_bad_completions`, `test_overrun`, `test_faults`, `test_failed_restart`, `test_saves` |
| PA8 startup | Held high or pulsing keeps PA8 as an input with red `PWM OFF`. A full frame sampled low starts pulses automatically unless a fault or fast mode intervenes | `middle/ppm.c`, `runtime.c`, `screen/screen.c` | `test_release`, `test_pa8_release` |
| 13 · D4 | Failed PWM start or stalled ADC replaces white width with red `PWM OFF` without a scan. Recovery and layout changes preserve the fault until reboot | `middle/ppm.c`, `runtime.c`, `screen/screen.c`, `screen/display_frame.c` | `test_shutdown`, `test_pwm_fault_refresh`, `test_faults` |
| 14 · D4, D5 | Low ADC gives long pulses, 410 / 3686 seeds, learned travel and deadbands. Hold 1,740 µs and endpoints until reset | `middle/ppm.c`, `runtime.c` | `test_first_pulse`, `test_travel`, `test_hold_and_reboot`, `test_fast_entry`, `test_fast_usb` |
| 15 · D6 | During a 135 ms drawing pause, five or six pairs arrive depending on phase. Resume with the latest frame | `meter_model.c`, `screen/screen.c` | `test_slow_reader`, `test_meter_and_windows`, `test_slow_display`, `test_invalidated_frame` |
| 16 · D1 | Default policy 2, random and fixed choices, settled PB0 split at 2048, independence from calibration, reject 4–255 with valid CRC | `runtime.c`, `meter_session.c`, `settings_store.c` | `test_boot`, `test_ui_choices`, `test_validation`, `test_saves`, `test_cli.c` → `test_lifecycle` |
| 17 · D6, D7 | Startup, gaps, wrap and layout change preserve the latest 263 or 119 paired columns ending at X = 319. Scales increase independently | `meter_model.c`, `screen/display_frame.c` | `test_history`, `test_history_and_gaps`, `test_scale_and_revision` |
| 18 · D7 | Rules, X = 120 divider, 0–199 fill, clipped traces with readable values, both Roboto layouts and the UNSCII footer, 5 Hz numbers and 10 Hz animation | `screen/display_frame.c`, `screen/display_text.c`, `screen/screen.c`, `middle/spi.c` | `test_layout_pixels`, `test_text_replacements`, `test_coverage_rows`, `test_readings`, `test_scale_and_revision`, `test_unit_glyphs`, `test_cadence`, `test_window_and_rows` |
| 19 · D10 | All 32 seeds, empty/single/multiple images, four encodings and 2 s after the version overlay. PB11 starts low, the TIMER2 interrupt stays unbound and tone functions stay out of the linked image | `runtime.c`, `screen/lcd.c`, `screen/splash_decoder.c`, `init.c`, `sys_utils.c` | `test_boot`, `test_ui_choices`, `test_splash_selection`, `test_splash_fallback`, `test_mode`, `test_splash_generator.py`, `test_timebase.c`, `tools/check_release.py` |

## Installation, settings and calibration

| Case | Behavior checked | Production files | Host checks |
| --- | --- | --- | --- |
| 20 · D1 | Single supported slot at `0x08009000`, maps, vectors, stamp and update bounds. A 90 KiB update preserves pages 126–127. Reject one byte over | `linker/wm150_app.ld`, `bootloader/Src/flash.c`, `bootloader/py_tool/fw_update.py` | `tools/check_release.py`, `test_full_slot`, `test_size_boundaries_and_vectors` |
| 21 · D1, D10 | CRC, interrupted writes through final CRC on either page, corruption, generation wrap, repair and newer schema protection | `settings_store.c`, `middle/settings_flash.c` | `test_codec_and_blank_boot`, `test_selection`, `test_validation`, `test_interrupted_save`, `test_repair_and_retry`, `test_store_on_fmc` |
| 22 · D2, D3 | Q12.4 round trip, clear B then A, check zero-only slopes, clear zero, cancel and repeat through save and reboot | `meter_session.c`, `meter_curve.c`, `settings_store.c` | `test_meter_session.c` → `test_lifecycle`, `test_clear_and_save`, `test_defaults_and_zero`, `test_partial_and_two_point` |
| 23 · D1, D2, D10 | Integer mV/mA capture, preview, cancel, separate layout and calibration saves, restart and destruction. Writes confined to the two settings pages | `usb_cli/cli.c`, `runtime.c`, `meter_session.c`, `middle/settings_flash.c` | `test_cli.c` → `test_lifecycle`, `test_capture`, `test_interruptions`, `test_save_errors`, `test_destroy`, `test_address_guard` |

Case 9 also exercises the [USB configuration handler](../../libs/GD32F10x_usbd_library/device/Source/usbd_enum.c)
when the host selects the same configuration again.

The tests exercise production logic with simulated peripherals and clocks.
Electrical signals, analog accuracy, sustained rates and stack margin under
interrupt load require the [first-board checks](../new-fw-design-detailed.md#after-first-installation).
