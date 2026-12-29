# Run 1 of 4 — Meter model and persistent settings

Implement the parts of the new meter that can be exercised with supplied
samples and simulated storage. Leave a tested implementation that run 2
can connect to the board.

## Start here

Read [GOAL.md](../../GOAL.md), the [shared rules and checks](README.md)
and sections 1, 3, 4, 7, 8 and 9 of the [design](../new-fw-design-detailed.md).
Inspect the existing types, measurement and calibration code, flash driver
and meter tests. Identify callers that still depend on the factory workflow.

follow `docs\code-layout-policy.md` as you work

## Work

- Establish the shared application types, defaults and validation rules.
  Implement calibration, measurement arithmetic, filtering, accumulation,
  history and the statistics needed by later logging. Provide a way to
  drive the same logic with simulated inputs and time.
- Implement the calibration and settings operations independently of command
  parsing. Cover working changes, preview, validation, undo, independent
  saves and reset. Define the exchange with live capture for run 2.
- Implement the persistent format, storage driver, boot selection, recovery
  and write restrictions. Exercise production storage decisions against a
  simulated flash device. Include failure reporting.
- Establish the interfaces for publishing results, applying changes and
  coordinating saves. Keep the current application buildable until run 2
  changes startup. Identify any temporary compatibility code and its callers.

## Check before stopping

- Test the design's arithmetic examples and boundaries, independent inputs,
  histories, elapsed time, logging windows and calibration changes against
  known results. Include invalid data and overflow cases.
- Exercise erased startup, first save, restart, edits, cancellation and
  destruction. Inject interruption at each write stage and test damaged,
  conflicting and unsupported records. Check every simulated write address.
- Run the [common checks](README.md#checks-and-handoff). Confirm the Arm
  build compiles the new production code. Flag any parts still excluded
  from the linked image when reporting size.

## Stop and hand off

Stop when the model and storage tests pass and the application still builds.
Leave live scheduling, output control, screens, command bindings and USB
delivery to later runs. Give [run 2](02-runtime-and-outputs.md) the entry
points for boot, samples, capture, snapshots and storage, plus the exact
legacy paths to retire.

## Handoff

**Run 1 complete. Offline only.** The intermediate application still runs
the stock startup path. Do not flash it.

### Run 2 integration

- Before acquisition call `wm_session_boot` from [meter_session.h](../../inc/meter_session.h).
  Check storage health and both pre-repair page states. All results supply
  usable curves. Blank settings stay in RAM until saved. Conflicting or
  newer records block saves pending explicit reset.
- Allocate the model and session statically. Call `wm_model_init` with
  `session.curves` and the start tick. Pass each complete normal scan to
  `wm_model_scan` and, on success, `wm_capture_sample`. Fast mode bypasses
  both. On interruption abort capture and call `wm_model_gap` through the
  resume tick. The next scan reseeds the filters.
- Briefly exclude the writer for `wm_model_snapshot`, log boundaries and
  curve publication. See [meter_model.h](../../inc/meter_model.h). Use
  `wm_history_read` and recheck `wm_history_intact` before drawing.
  Call `wm_log_close` at emission and convert the closed window outside
  the critical section.
- Use `wm_capture_start`, then finish in foreground after 953 contiguous
  scans or failure. Abort on session loss. Apply accepted previews, clears
  and cancellations with `wm_model_apply` between scans. Gate
  `wm_session_write` on idle streams, completed LCD work and paused sampling.
  Resume even after errors. Inspect `store.committed` after failed saves.
- Replace `wm_run`'s factory/configuration calls and `wm_periodic_tick` in
  `src/main.c`, its SysTick call in `src/sys_utils.c` and the old DMA window
  in `src/middle/adc.c`. Retire `src/calibration.c`, `src/measurements.c`,
  `src/middle/flash.c`, their headers, legacy flash aliases in
  `inc/wm_hardware.h` and superseded `tests/test_meter.c` cases. Adapt
  `src/screen/screen.c` before removing the old snapshot in `inc/wm_types.h`.

### Evidence

| Host acceptance | Passing tests | Remaining owner |
| --- | --- | --- |
| Calibration, arithmetic, overflow | `test_partial_and_two_point`, `test_fractional_means`, `test_arithmetic_limits` | Bench accuracy after installation |
| Filters, 35 mAh, wrap, history, delayed emission | `test_filter_response`, `test_charge_and_cadence`, `test_history`, `test_slow_reader`, `test_log_boundary` | Run 2 timing, run 3 pixels, run 4 CSV |
| Independent edits, capture, preview and reboot | `test_lifecycle`, `test_capture_rejection`, `test_preview_charge`, `test_interrupted_edit` | Run 2 capture scheduling, run 3 commands |
| Blank boot, mirrors, write bounds and failures | `test_codec_and_blank_boot`, `test_selection`, `test_interrupted_save`, `test_destroy`, `test_address_guard`, `test_store_on_fmc` | Run 2 pause/restart, run 4 image boundaries |

`test_zero_drift` shows 2.5 mA positive bias with synthetic ±1-code noise
on the example curve. Retained raw calibrated integration pending bench data.

Passed the common checks, forced Arm rebuild, loader and updater tests,
and all five new suites with Clang undefined-behavior traps. Before and
after, the stamped BIN used 57,980 bytes with 34,180 free and 5,792 bytes
static RAM. The linker discards all five new modules until connected.
Forcing their 35 public functions into a separate link alongside the old
runtime used 62,308 flash bytes and 6,816 static RAM bytes including the
page buffer. Budget another 1,496 bytes for the model, 192 for the session,
128 per snapshot and 104 per closed window.
