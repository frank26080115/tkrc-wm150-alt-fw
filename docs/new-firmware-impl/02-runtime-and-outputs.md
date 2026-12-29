# Run 2 of 4 — Live acquisition, startup and outputs

Switch the application to the new meter. Deliver the complete acquisition
and output behavior behind interfaces that the display and USB code can
use independently.

## Start here

Read [GOAL.md](../../GOAL.md), the [shared rules and checks](README.md)
and the [run 1 handoff](01-meter-and-settings.md#handoff). Confirm the
model and storage tests pass. Review sections 2–5, the acquisition
responsibilities in sections 7–8 and the acceptance cases in section 9 of
the [design](../new-fw-design-detailed.md).

follow `docs\code-layout-policy.md` as you work

## Work

- Integrate settings recovery, startup, timing, acquisition and measurement
  publication into the real application. Reuse the splash implementation.
  Retire obsolete startup, sampling, alarm and factory paths. Remove run 1
  compatibility code once its callers have moved.
- Implement both acquisition modes, the transition between them, recovery
  and servo control. Complete the producer side of fast streaming, including
  encoding, buffering and loss accounting. Exercise it through a host test
  consumer before connecting the USB transport.
- Connect capture, logging windows, history and settings changes to live
  operation. Coordinate storage pauses and restarts. Expose coherent results,
  fault state and completion events for later consumers.
- Keep the application, existing console and display buildable. Adapt the
  existing display only as needed to consume the new state until run 3.

## Check before stopping

- Drive startup, normal operation, the mode transition and recovery with
  simulated time and inputs. Check ordering, missed or stale completions,
  timing wrap, slow consumers and successful and failed saves.
- Test servo behavior through startup, movement, independent faults,
  recovery, mode changes and reboot. Verify silent operation and splash
  sequencing. Check the published state even when acquisition stops.
- Independently decode producer output and test buffer wrap and loss.
  Inspect target interrupt bindings and the linked paths. Run the
  [common checks](README.md#checks-and-handoff).

## Stop and hand off

Stop when the target uses the new runtime and the host can exercise every
runtime transition without a real screen or USB host. Leave final rendering,
interactive commands and stream delivery to runs 3 and 4. Record how to
consume results, initiate operations and test completion or failure. Identify
any display adaptation that [run 3](03-display-and-controls.md) must remove.

## Handoff

**Run 2 complete. Offline only.** The application now runs the new meter.
This intermediate build has a temporary display and the existing console.
Do not flash it.

### Integration

- [runtime.h](../../inc/runtime.h) exposes the foreground API.
  [runtime.c](../../src/runtime.c) owns boot, polling and scan dispatch.
  `runtime_snapshot` copies meter data, PWM status, layout, elapsed time
  and counters together. Check `pwm.fault` even when `meter.fresh` is false.
  Convert with `wm_live_values`. Read pairs with `runtime_history` and
  validate the prepared view with `wm_history_intact` against a second snapshot.
- `runtime_session` copies working and committed settings, page health and
  capture statistics. `runtime_clear`, `runtime_cancel` and `runtime_layout`
  apply immediately. Random and knob policies take effect next boot.
  A true return from `runtime_capture` or `runtime_save` queues one job.
  Keep polling and consume `runtime_take_completion` once, even on error.
  Check `ok`, then `storage` and `restarted` separately for writes.
  Saves drain the LCD, stop on a scan boundary and await a fresh scan.
- Run 3 replaces the synchronous numbers, red fault field and unscaled
  label in [screen.c](../../src/screen/screen.c). Preserve `screen_meter(first)`,
  drain through `screen_idle()` and finish `screen_fast()` once. Wire the
  interactive commands and notify `runtime_session_lost()` before processing
  a new session. Discard the old reply, including any aborted capture result.
- Run 4 binds `runtime_start_stream` and matching CSV `runtime_stop_stream`.
  Close measurement windows with `runtime_log_close` only at emission.
  On accepted `WM_FAST`, discard remaining input immediately. The runtime
  freezes PWM and never calls the CLI again. Add transport service in
  `service_fast`. Finish started text and the entry acknowledgement before
  sending `runtime_fast_read` bytes. Hold each batch until accepted. Drop
  stale transport data and call `runtime_session_lost` on reconnect.

### Offline evidence

| Acceptance covered | Passing host tests | Remaining owner |
| --- | --- | --- |
| Blank boot, all 32 seeds, settled knob, two seconds after overlay, silent PB11, tick wrap | `test_boot`, `test_ui_choices`, `test_elapsed_time`, `test_splash_selection`, `test_splash_fallback` | Run 3 final layout pixels |
| DMA ranks, stale halves, timeout, overrun and recovery | `test_scan_order_and_transition`, `test_bad_completions`, `test_overrun`, `test_calibration_timeout`, `test_faults` | Bench scan rate and IRQ latency |
| 35 mAh, 400 windows in 10 s, 135 ms stall, history and stream replacement | `test_scan_time`, `test_meter_and_windows` | Run 3 plots, run 4 CSV bytes and stalls |
| Edits, interrupted capture, mirror repair, save gaps, failed writes and restarts | `test_capture`, `test_saves`, `test_failed_restart` | Run 3 command and disconnect handling |
| Direct first pulse, travel, shutdown latch, independent timer failure and red fault | `test_first_pulse`, `test_travel`, `test_shutdown`, `test_timer_watchdog`, `test_pwm_fault_refresh` | Run 3 final footer, bench waveform |
| Terminal entry from all modes, held 1,740 µs, reboot, 12,000 raw pairs, loss and realignment | `test_fast_entry`, `test_hold_and_reboot`, `test_fast_label`, `test_wire_examples`, `test_raw_stream`, `test_stall_and_reconnect`, `test_resync` | Run 3 static screen, run 4 USB isolation and delivery |

The common checks, forced Arm rebuild, 13 native suites with and without
Clang undefined-behavior traps, six generator tests and stamped BIN validation
passed. Verified the linked DMA0 CH0, SysTick and USBD LP vectors and runtime
calls. TIMER2 resolves to the default handler. The factory and alarm paths
are gone. Stamped flash went from 57,980 to **46,856 of 92,160 bytes**
(45,304 free). Static RAM went from 5,792 to **7,360 bytes** (732 data,
6,628 BSS), leaving 11,072 after the 2,048-byte stack reserve. A separate
link retaining all 19 runtime entry points used 48,192 flash bytes.

Bench assumptions include the 105/42 µs scans, direct first pulse and
electrical shutdown. SysTick checks for 3 ms without a scan. Foreground
retries after 10 ms on the selected table. A missing first scan uses seed
zero so the console and fault display remain reachable. Free-running TIMER1
reconciles flash stalls and must be sampled within 32.768 seconds.
