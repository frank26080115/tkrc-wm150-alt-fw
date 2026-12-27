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

Pending implementation.
