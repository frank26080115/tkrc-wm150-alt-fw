The splash screens are 320 x 240, generally with a black background, shown for 2 seconds

a version number printed in the smallest font (white) in the top right corner after rendering the splash screen

The ADC will perform one round of conversions and a RNG seed is constructed with the LSB of all the results, and applied to the global RNG. A random splash screen will be chosen after.

To save memory, each splash screen will have a data structure that defines a colour pallet of 8 colours (an array of uint16_t for 8 different RGB565). The size of the structure needs to be available as the compression makes each one different in memory size.

The payload is using a kind of run length encoding. Each byte is divided into a count and a pallette index. So that's 5 bits for length and 3 bits for the color pallette index.
