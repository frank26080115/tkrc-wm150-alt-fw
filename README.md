This is an alternative firmware for the ToolkitRC WM150 Power Meter

The original goal was to simply add USB data logging to the device, I also completely redesigned the GUI of it. I've always hated how the old GUI wasted screen space and also did not show voltage dips that may have occurred when a current spike might've happened.

And there's even some flash memory left over for some fun splash screens.

![](docs/pics/fontmodes.gif)

![](docs/pics/old_gui.jpg)

![](docs/pics/splash.gif)

We are in the era of **hack everything make anything**. If you are not happy with something you own, try and see if you can make it better. This is my second AI assisted firmware reverse engineering project. See my [first one here:  B6neo battery charger hacked firmware](https://github.com/frank26080115/b6neo-alt-firmware)

## Flashing

See [this document on how to flash the firmware](flashing-guide.md)

## USB Data Logging

There are two different USB data logging modes, a slow mode and a fast mode.

The slow mode reports every 100ms or 50ms or some other time interval that is configurable. The data is viewable through any ordinary serial port terminal.

Fast mode samples voltage and current simultaneously using both ADCs. Use `start_fast` for the default 50 kHz per channel or specify the rate in Hz, for example `start_fast 40000`. The same firmware accepts 10, 20, 25, 40, 50 and 100 kHz. Use the matching v2.1 [PC tools](docs/fast-data-streaming.md#desktop-receiver) for the new calibration header.

![](docs/pics/pcstreamingmode.jpg)

![](docs/pics/streamingapp.png)

See [this document on how to use the USB command line](cli-guide.md)
