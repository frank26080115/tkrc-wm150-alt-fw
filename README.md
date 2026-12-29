This is an alternative firmware for the ToolkitRC WM150 Power Meter

The original goal was to simply add USB data logging to the device, but I also just completely redesigned the GUI of it. And there's even some flash memory left over for some fun splash screens.

![](docs/pics/fontmodes.gif)

![](docs/pics/old_gui.jpg)

![](docs/pics/splash.gif)

## Flashing

See [this document on how to flash the firmware](flashing-guide.md)

## USB Data Logging

There are two different USB data logging modes: a slow mode, and a fast mode (100 kHz sample rate)

The slow mode reports every 100ms or 50ms or some other time interval that is configurable. The data is viewable through any ordinary serial port terminal.

The fast mode reports a tight binary stream at 100 kHz sample rate, and requires a dedicated python app to receive and decode.

![](docs/pics/pcstreamingmode.jpg)

![](docs/pics/streamingapp.png)

See [this document on how to use the USB command line](cli-guide.md)
