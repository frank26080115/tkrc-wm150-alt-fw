# WM150 photo firmware

The display starts on screen 0 and holds each selection until the next command
or reset. The readings are still images. The demo leaves the servo output
disabled and does not sample the ADC or write settings.

From the repository root, run `src\demos\build.bat` to build
`build\demos\wm150-demo.bin` for HID and `build\demos\wm150-demo.hex`
for a programmer. The build uses the regular toolchain and Python with
Pillow. Screens 5–8 use the original LCD captures in [screens](screens/).

Run `src\demos\flash.bat` to build and upload through the HID bootloader.
It detects the COM port automatically. Use `src\demos\flash.bat --port COM21`
to select a port, or `--hid-only` if the loader is already running.

Open the WM150 serial console and enter `show_demo 5`, for example.

| Command | Still image |
| --- | --- |
| `show_demo 0` through `show_demo 4` | Application splashes 1 through 5 with version text |
| `show_demo 5` | Small meter layout |
| `show_demo 6` | Large meter layout |
| `show_demo 7` | Reconstructed factory meter |
| `show_demo 8` | PC STREAM MODE |
| `show_demo 9` | Bootloader icon |

Screens 8 and 9 keep the console open. Use `help` to list the commands or
`reboot` to return to screen 0.

To restore the meter, close the serial terminal and run the repository root's
`flash.bat`. The updater sends `bootloader` to the demo automatically.
