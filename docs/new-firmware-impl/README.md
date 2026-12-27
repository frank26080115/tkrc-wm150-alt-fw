# WM150 firmware in four runs

Run the prompts in order, once each, in the same working tree. A fresh
conversation can start each run. Copy one line from the table into the
prompt. Each file contains the assignment, its limits and the checks that
finish the run.

| Run | Prompt | Result to review |
| --- | --- | --- |
| [1](01-meter-and-settings.md) | `Read GOAL.md first. Execute docs/new-firmware-impl/01-meter-and-settings.md and stop after recording the handoff.` | Tested meter, calibration and storage code |
| [2](02-runtime-and-outputs.md) | `Read GOAL.md first. Execute docs/new-firmware-impl/02-runtime-and-outputs.md and stop after recording the handoff.` | Application built with the new acquisition and output paths |
| [3](03-display-and-controls.md) | `Read GOAL.md first. Execute docs/new-firmware-impl/03-display-and-controls.md and stop after recording the handoff.` | Complete display and interactive controls |
| [4](04-streaming-and-release.md) | `Read GOAL.md first. Execute docs/new-firmware-impl/04-streaming-and-release.md including the release record. Do not flash hardware.` | Complete firmware and a verified pair of images for first installation |

## Rules for every run

1. Read [GOAL.md](../../GOAL.md) first. Use the [detailed design](../new-fw-design-detailed.md)
   for behavior and its [acceptance cases](../new-fw-design-detailed.md#acceptance-cases)
   for expected results. These four prompts regroup the suggested work
   packages in section 9. Follow their order here. The shorter brief and
   the stock port explain history where the design has changed.
2. Inspect the current tree, including untracked work, and read any preceding
   handoff. Confirm the required starting behavior in code and tests. Reuse
   working components. Preserve unrelated changes. Follow the
   [code layout policy](../code-layout-policy.md).
3. Implement the assigned scope in production code. Add repeatable host
   tests in the same run. Put fakes behind test boundaries and exercise the
   real implementation. Replace obsolete expectations with checks for their
   successors. Keep existing regression coverage for retained behavior.
4. Use the design's proposals where a choice remains open. Record material
   decisions and any assumptions that need bench confirmation. Fix defects
   blocking this run, including defects inherited from earlier runs. Leave
   later feature work to its owner.
5. **All four runs are offline.** Leave the device and probe untouched.
   Simulate destructive operations. Never unlock, erase, flash or connect to
   a live target as part of these prompts.

## Checks and handoff

Run these from the repository root in PowerShell at the start and end of
each run. Check each exit code. Include new native tests in the appropriate
test target. Run `.\bootloader\make_all.bat all test` whenever the loader
or update contract changes. Run 4 always rebuilds and checks both images.

```powershell
.\build.bat all test
arm-none-eabi-size build\wm150.elf
python -B -m unittest discover -s tests -p test_splash_generator.py
git diff --check
```

Review the changed and new files. Compare the stamped application size,
remaining flash and static RAM with the starting build. Resolve budget
failures using the design's [resource limits](../new-fw-design-detailed.md#resource-limits)
and [flash expansion policy](../new-fw-design-detailed.md#flash-expansion).

Replace the pending record at the end of the current prompt with a short
result. Include the status, relevant paths and interfaces, checks actually
run, measured sizes, decisions and work explicitly left for the next run.
Match the acceptance cases covered in this run to test names. Where a case
spans runs, name the remaining check and the run that owns it. If a
required check remains blocked, record the failure and the exact point to
resume. A missing handoff can be reconstructed from the tree and tests.

Runs 1–3 end with buildable intermediate revisions. Only run 4 can mark a
candidate **ready for first flash, hardware untested**.
