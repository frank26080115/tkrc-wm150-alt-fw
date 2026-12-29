The ToolkitRC WM150 is an RC power meter. It reads voltage and current and displays them on a screen.

I want to stream that data over a USB virtual serial port so a PC can log it, either as timestamped CSV or as a much faster stream of raw ADC samples.

We've figured out enough of the original firmware and hardware to write our own. We'll also redo the UI, servo control and calibration.

Follow `docs/new-fw-design-detailed.md` for what the firmware should do and `docs/new-firmware-impl/` for the four-step plan.
