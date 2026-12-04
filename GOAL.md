This is a RC power meter, the ToolkitRC WM150, it's simply able to read voltage and current and display it on a screen.

I want to add an additional firmware feature: USB virtual serial port, then use it for live streaming the voltage and current data so a PC can log the data.

So far we've decompiled the C code and understand most of it. We also know enough about the hardware.

The plan is to write out the code to maintain original functionality, then also add in the USB device library, then implement USB CDC for a virtual serial port. Then it should be easy to schedule in a simple print function over that virtual serial port with just the timestamped voltage and current.
