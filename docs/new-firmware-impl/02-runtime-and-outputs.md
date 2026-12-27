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

Pending implementation.
