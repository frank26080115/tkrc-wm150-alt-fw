# LCD artwork and fonts

`lcd_assets.c` contains the stock splash, ammeter icon, and four single-byte fonts.
The build uses these tables directly. No firmware image or Python interpreter is
needed to compile the application.

To regenerate the tables, place the original V1.16 update at
`reverse-engineering/mfg-provided-fw-update.upg` and run
`python tools/generate_lcd_assets.py` from the repository root.
The generator verifies the input, converts both palettes to RGB565, and stores
each font character code followed by its bitmap rows. The 7x14 font uses the
8x16 exclamation mark cropped to fit the startup warning.
