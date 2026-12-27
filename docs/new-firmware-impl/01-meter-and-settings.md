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

Pending implementation.
