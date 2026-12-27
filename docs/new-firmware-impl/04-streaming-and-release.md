# Run 4 of 4 — Streaming, integration and first-flash candidate

Finish the firmware and produce the actual loader and application images.
This is the final implementation run. Stop before any device operation.

## Start here

Read [GOAL.md](../../GOAL.md), the [shared rules and checks](README.md)
and the handoffs from [run 1](01-meter-and-settings.md#handoff),
[run 2](02-runtime-and-outputs.md#handoff) and
[run 3](03-display-and-controls.md#handoff). Review the full
[design](../new-fw-design-detailed.md), particularly sections 7 and 9.
Check the [application](../../README.md) and
[loader](../../bootloader/README.md) build and update instructions.

follow `docs\code-layout-policy.md` as you work

## Work

- Complete stream selection, both CSV outputs and the fast binary stream.
  Connect the tested producers to the real USB transport, command handling,
  mode transitions, display and fault paths.
- Test complete sessions with simulated USB and acquisition. Cover command
  ordering, delayed transfers, replacement, partial output, data loss,
  disconnects, reconnects and resets. Check emitted data independently
  against known inputs. Exercise command isolation on every entry path.
- Trace every confirmed decision and every section 9 host acceptance case
  to production code and a passing check. Run combined workloads across
  subsystem boundaries. Add missing tests and fix failures in this run.
  Remove temporary adapters, placeholder behavior and obsolete build paths.
- Update operator and build documentation for the finished firmware.
  Distinguish first installation from later updates. Give the operator
  artifact locations, intended destinations, prerequisites, recovery
  instructions and the ordered [first-board checks](../new-fw-design-detailed.md#after-first-installation).

## Release checks

Run the [common checks](README.md#checks-and-handoff) and any additional
suites introduced in earlier runs. Force both production builds from the
final source tree. From the repository root in PowerShell, check each result.

```powershell
.\bootloader\make_all.bat -B all test
.\build.bat -B all test
arm-none-eabi-size bootloader\build\hid_bootloader.elf build\wm150.elf
python -B -c "from pathlib import Path; from bootloader.py_tool.fw_update import load_image; print(len(load_image(Path('build/wm150.bin'))))"
Get-FileHash -Algorithm SHA256 -LiteralPath bootloader\build\hid_bootloader.bin,build\wm150.bin
```

The Python check validates the stamped BIN offline. Inspect both linker
maps and vectors, the startup handoff, memory margins and the agreement
between the loader, application, settings boundaries and updater. Verify
the maximum update in simulation. Confirm both images are the current
production outputs. Repeat affected checks and refresh hashes after fixes.

## Stop and report

Leave both binaries in their build directories. Record their paths, sizes,
hashes, target addresses, firmware version, build tools, test results and
memory margins below. Reference the acceptance evidence and separate
unmeasured hardware behavior from observed host results.

Use **ready for first flash, hardware untested** only when every required
feature is integrated, all offline checks pass, and both images are present
and compatible. Only physical installation, measurement and bench validation
may remain. If a blocker survives, mark **not ready** and identify the
failed check and remaining work. Never program the device in this run.
