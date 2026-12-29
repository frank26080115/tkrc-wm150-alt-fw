# Run 3 of 4 — Display and interactive controls

Finish the user-facing meter and the interactive console. Leave the live
application usable through the display and commands, with the transport
ready for run 4 to add streams.

## Start here

Read [GOAL.md](../../GOAL.md), the [shared rules and checks](README.md)
and the [run 2 handoff](02-runtime-and-outputs.md#handoff). Trace the
published state and operations back to their owners. Review sections 2,
5–8 and the acceptance cases in section 9 of the
[design](../new-fw-design-detailed.md).

follow `docs\code-layout-policy.md` as you work

## Work

- Replace the legacy screen and temporary display adaptations. Complete
  both layouts, boot selection, text, plots, indicators, fault presentation
  and the dedicated streaming screen. Reuse the existing artwork and fonts.
- Implement rendering, display transfers and scheduling against the live
  runtime. Handle slow transfers, changes during drawing and the handoff
  to settings operations or the streaming screen.
- Complete the interactive console, including calibration, layout controls,
  help and error handling. Connect commands to the actual capture, preview,
  persistence and recovery operations from runs 1 and 2.
- Prepare the existing CDC transport for concurrent input and output.
  Separate session handling from command dispatch. Give run 4 a tested way
  to control input, output and screen ownership during a mode change.

## Check before stopping

- Capture display writes on the host and check both layouts against the
  design. Cover startup, all selection policies, text limits, plot history,
  clipping, timing, delayed transfers, faults and the static screen.
- Drive real command handlers through simulated USB. Verify valid and
  invalid input, partial commands, stalled replies, interruption during
  capture and session changes. Test the full calibration and layout
  lifecycle through simulated reboots, including independent saves.
- Exercise drawing alongside metering, commands and storage. Check that
  delayed work cannot block acquisition or revive an obsolete screen.
  Run the [common checks](README.md#checks-and-handoff).

## Stop and hand off

Stop when all non-streaming user workflows work end to end in host tests,
the static streaming screen is tested through its real entry point and the
application builds. Leave stream commands, wire output and release checks
to [run 4](04-streaming-and-release.md). Record the transport, display
and command entry points, session behavior and reusable test fixtures.

## Handoff

**Run 3 complete. Offline only.** Both layouts and the interactive controls
run against the live meter. This intermediate build has no stream commands
or USB sample delivery. Do not flash it.

### Run 4 integration

- [cli.c](../../src/usb_cli/cli.c) collects up to 62 printable ASCII characters,
  accepts CR, LF and CRLF, and dispatches whole lines via Embedded CLI.
  `cli_process` handles session changes before completions, input and output.
  The 2,048-byte reply queue reserves 1,024 bytes per response. Recheck
  help length and the 1,152-byte binding buffer when adding commands.
- [usb_cdc.h](../../inc/middle/usb_cdc.h) separates session events from
  nonblocking packet I/O. Consume `usb_cdc_new_session()` before I/O.
  Reset, deconfiguration, suspend and DTR close invalidate pending work.
  Reopening via DTR or a first OUT packet supports clients that omit DTR.
  A session change during capture vetoes publication.
- Run 4 owns CSV selection, timing, output and terminal entry. Handle
  stream lines before interactive dispatch and suppress echo during CSV.
  When `runtime_start_stream(WM_FAST, hz)` succeeds, queue the acknowledgement
  and rate-specific header, then call `cli_detach()` to discard remaining input.
  Finish any started CSV line before delivering the acknowledgement.
  In `service_fast`, handle sessions, `runtime_session_lost`, OUT discard
  and `usb_cdc_tx_ready` / `usb_cdc_write` independently of the parser.
- [screen.c](../../src/screen/screen.c) schedules immutable frames, coalesces
  deadlines and prioritizes a red fault patch. `screen_idle()` drains
  cancelled meter work before storage or `screen_fast()`, then finishes
  the static screen before the table switch. SPI1 TX uses DMA0 CH4 and
  two row buffers. A stalled row or shifter times out after 5 ms. Retry
  the rectangle once, then refresh on the next meter deadline or proceed
  to fast acquisition if the label could not be drawn.

### Offline evidence

| Acceptance covered | Passing tests | Remaining check |
| --- | --- | --- |
| Boot policies, both layouts, scaling, units, clipping, footer and power bar | `test_boot`, `test_layout_pixels`, `test_readings`, `test_footer`, `test_unit_glyphs`, `test_scaled_rows` | Bench readability |
| Plot startup, wrap, gaps, upward scales, calibration, 5/10 Hz and slow transfers | `test_history_and_gaps`, `test_scale_and_revision`, `test_cadence`, `test_invalidated_frame`, `test_slow_display` | Bench frame time |
| Fault through recovery, drain, cancellation, DMA errors, static screen | `test_pwm_fault_refresh`, `test_faults`, `test_window_and_rows`, `test_timeout`, `test_dma_errors`, `test_fast_label`, `test_fast_entry`, `test_failed_display_handoff` | Bench CH4 mapping, sustained writes and CS timing |
| USB controls, independent saves, preview, clear, cancel, destroy, reboot, interruptions and stalls | `test_commands`, `test_lifecycle`, `test_stalls`, `test_interruptions`, `test_save_errors`, `test_transport_handoff` | Run 4 combined stream sessions, ordered bytes and input isolation |

Reuse [test_cli.c](../../tests/test_cli.c) for packet RAM, setup and bulk
transactions, [test_runtime.c](../../tests/test_runtime.c) for real PWM and
fast transitions, and [panel.c](../../tests/panel.c) for delayed LCD writes
and RGB565 pixel checks. Visually inspected both layouts, fault and fast
screens from simulated panel output.

Passed common checks, forced Arm rebuild, all 16 native suites with and
without Clang undefined-behavior traps, six generator tests and offline BIN
validation. Verified SysTick, DMA0 CH0/CH4 and USBD LP vectors. TIMER2
remains unbound. Stamped flash went from 46,856 to **55,632 of 92,160
bytes**, leaving 36,528. Static RAM went from 7,360 to **12,416 bytes**
(732 data, 11,684 BSS), leaving 6,016 after the 2,048-byte stack reserve.
The loader and update contract are unchanged.
