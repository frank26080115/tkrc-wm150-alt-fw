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

## Release record

**27 December 2026 · ready for first flash, hardware untested.** HID v4
and application v2.0. No target or probe access. See the [operator guide](../../README.md#first-installation)
and the [acceptance matrix](acceptance.md) for D1–D10 and all 23 host cases.

### Production images

| BIN from repository root | Address | Bytes | Flash free | SHA-256 |
| --- | --- | ---: | ---: | --- |
| `bootloader/build/hid_bootloader.bin` | `0x08000000` | 6,812 | 6,500 | `63a179b36618dce6d4ff16a2abc69b7c598d406d3929426b4dcdfc236ac4bb61` |
| `build/wm150.bin` | `0x08009000` | 65,808 | 26,352 | `49484518b90a150267c5824830d65aae1bd0479aa5e7d41308e2ee32d0d6e522` |

| ELF | Text | Data | BSS | SRAM gap before BSS | Free after 2,048-byte stack reserve |
| --- | ---: | ---: | ---: | ---: | ---: |
| `hid_bootloader.elf` | 6,812 | 0 | 1,100 | 0 | 17,332 |
| `wm150.elf` | 65,072 | 732 | 11,840 | 4 | 5,856 |

The one-pixel gaps above and below the power bar and the adjusted text
position added eight bytes of flash to each build. Static RAM is unchanged.
All five splashes fit. The
loader retains its 13 KiB region. The 90 KiB application slot ends
before `0x0801F800`. Settings stay on pages 126 and 127.

### Optional compact fonts

`build.bat WM_COMPACT_FONTS=1 all test` produces `build/compact/wm150.bin`
at the same application address, `0x08009000`. This variant uses 57,884
bytes, leaving 34,276 bytes free. It saves 7,924 bytes of flash and uses
the same static SRAM as the default build. Its reset vector is
`0x08010581`, CRC32 is `90180722` and SHA-256 is
`02bd86cc442c4da1de4794125abc21abf572eea997e2614870a8d0b150810845`.
Both font builds passed all 17 application suites, undefined-behavior
checks, image verification and simulated HID updates. The default
application remains byte-identical to the production image above.

### Offline checks passed

- Forced both `-B all test` builds above on Windows with GNU Make 4.4.1,
  Arm GCC 10.3.1 (10.3-2021.10), binutils 2.36.1.20210621, Clang 22.1.4,
  Python 3.13.7 and Pillow 11.3.0. All 17 native application suites also
  passed with Clang undefined-behavior traps. The native loader suite,
  eight updater tests, six splash generator tests and `git diff --check`
  passed.
- [Release checker](../../tools/check_release.py) matched both BINs to the
  ELFs and maps and checked all 65 vector words each. MSP is `0x20005000`,
  with Thumb reset vectors `0x08001935` and `0x08010551` respectively.
  Inspected the handoff in source and disassembly. The loader releases PA8,
  stops SysTick, sets VTOR and loads the application MSP and reset vector.
  Application startup initializes RAM, clears inherited interrupts and
  validates the 72 MHz clock before reuse. TIMER2 is inactive and the map
  contains no floating-point formatting.
- Across seven scenes, two layouts and both font builds, only the
  expected pixels changed. The power text moved down one row and rows
  202 and 224 stayed black above and below the fill. [Screen tests](../../tests/test_screen.c) also cover
  partial updates across 100 A, large-to-small label replacements, layout
  changes before the next reading and the red fault field. Regenerating the
  [font tables](../../src/data/readme.md#meter-fonts) reproduced identical bytes.
- `load_image` accepted the 65,808-byte `WMF1` / `W150` image with CRC32
  `D2B5FB4B`. Replayed the Python uploader through the C loader in simulated
  USB and flash for this BIN and a 92,160-byte image. Both verified readback,
  acknowledgements and untouched settings. The updater rejects 92,161 bytes.
- [CLI](../../src/cli.c), [transport scheduling](../../src/stream.c) and
  [CSV encoding](../../src/stream_csv.c) share ordered output. A stalled
  reader extends the measurement window. The diagnostic stream takes the
  latest filtered snapshot. The tests observed 35 mAh after 100,000 scans
  at 12 A, the delayed `12307` / 5.00 A result and 400, 200 and 100 rows
  in separate 10 s measurement runs across tick wrap.
- Fast entry from all three modes isolated commands immediately and held
  1,740 µs in the timer model. Decoded 12,000 raw pairs from 800 simulated
  60-byte transfers. A short tail flushes after two tick advances during
  acquisition loss. Overflow drops whole pairs. Reconfiguration, including
  reselecting the same configuration, clears stale transfers. Only an MCU
  reset restores the console.

### Pending on the first board

Follow the [ordered bench checks](../../README.md#first-board-checks).
Verify boot and physical USB, PA8 shutdown and hold, calibration and drift,
save gaps, display and DMA timing, interrupt latency, stack high-water use
and sustained throughput. The 105 µs and 42 µs scans and 95,238 bytes/s
are estimates. Host results establish no guaranteed physical rate.
