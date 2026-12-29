# LCD artwork and fonts

## Meter fonts

[The meter font tables](meter_fonts.c) contain the glyphs used by both
layouts. The build uses these tables directly. Only regeneration requires
LVGL source files, Pillow and fontTools.

- Small readings, power and the centered `PC STREAM MODE` label use Roboto 16 from LVGL 6.1.2.
- Large readings default to Roboto Regular rasterized at 64 px. The digits are
  centered independently of the Roboto 16 units in the upper right.
- By default both Roboto sizes store two 4-bit coverage values per byte. Each glyph
  starts on a byte boundary. The renderer uses RGB565 color ramps on black.
- The footer and splash version use UNSCII 8 repacked into 8 by 8 monochrome cells.

The generator emits both configurations. Setting `WM_COMPACT_FONTS` to
`1` in [wm_config.h](../../inc/wm_config.h) selects just the 327-byte
Roboto 16 pixel table and its shared metrics. Coverage levels 0–7 become
transparent and 8–15 become solid foreground. Each glyph starts on a byte
boundary, most significant bit first. Large readings repeat each pixel
in a 4 × 4 block and multiply glyph advances and offsets by four. Units,
power and the stream label stay at 1×. The footer and splash are unchanged.

To reproduce the tables, use the LVGL 6.1.2 tree from the sibling
`b6neo-alt-firmware` repository. These versions used FreeType 2.13.3.

```powershell
python -m pip install Pillow==11.3.0 fonttools==4.61.1
python tools/generate_meter_fonts.py ../b6neo-alt-firmware/libs/lvgl-6.1.2
```

See [font credits and licenses](meter-font-licenses.txt). The normal
firmware build does not link LVGL.

## Boot splash collection

The factory update has its own generated collection in
[`factory/splash_data.c`](factory/splash_data.c). Run
`python tools/splash_generator.py --factory` from the repository root
to refresh it after changing the artwork. This selects 160 × 120 for all
images and keeps their configured palettes. The HID and photo builds
use the normal collection below.

The application builds from the generated C tables. To change the collection,
install Pillow 9.1 or newer with `python -m pip install Pillow`. From the
repository root, run one of the following commands and then `build.bat` or
`make`. Each generation replaces both `src/data/splash_data.c` and
`inc/data/splash_data.h`. The normal build keeps the selected mode.

The supplied [splash.json](../../art/splash/splash.json) selects **eight
colors for splash_1.png** to retain the robot's cyan accents alongside
black, white, gray and green. The other four images use four colors each.
All five are stored at full resolution.

| Command | Stored image | Palette |
| --- | --- | --- |
| `python tools/splash_generator.py` | 320 × 240 | Mixed |
| `python tools/splash_generator.py --colors 8` | 320 × 240 | 8 |
| `python tools/splash_generator.py --colors 4` | 320 × 240 | 4 |
| `python tools/splash_generator.py --size 160x120` | 160 × 120 | Mixed |
| `python tools/splash_generator.py --size 160x120 --colors 8` | 160 × 120 | 8 |
| `python tools/splash_generator.py --size 160x120 --colors 4` | 160 × 120 | 4 |

To mix resolutions as well, add a file to the `images` object in
`splash.json`. For example, this stores only the second splash at half
resolution while keeping the first at eight colors.

```json
{
  "size": "320x240",
  "colors": 4,
  "min_color_distance": 48,
  "images": {
    "splash_1.png": { "colors": 8 },
    "splash_2.png": { "size": "160x120" }
  }
}
```

File names must match exactly. Each entry may set either or both fields.
Command-line options override the corresponding field for every image.
Without a manifest the defaults are 320 × 240, eight colors and zero
minimum color distance.

The optional positional directory defaults to [art/splash](../../art/splash).
Use `python tools/splash_generator.py art/splash --report` to compare all
four modes and the selected combination without changing the generated files. The report counts the
record headers and compressed pixels. Use the build's size report for the
complete stamped binary, including the asset table, alignment and code.

Run `python -m unittest discover -s tests -p test_splash_generator.py` from
the repository root for the Pillow conversion tests. `make test` checks
the C decoder in all four modes and decodes every linked record.

### Sizing with the five supplied PNGs

All sizes are in bytes. These earlier comparison builds predate the
completed meter and Roboto fonts. Each used Arm GCC 10.3.1, `-Os` and
the 92,160-byte application slot. See the [release record](../../docs/new-firmware-impl/04-streaming-and-release.md#release-record)
for current flash and RAM usage.

| Image or measurement | 320 × 240, mixed | 320 × 240, 8 | 320 × 240, 4 | 160 × 120, mixed | 160 × 120, 8 | 160 × 120, 4 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| splash_1.png | 7,733 | 7,733 | 4,698 | 3,310 | 3,310 | 2,186 |
| splash_2.png | 3,980 | 8,133 | 3,980 | 1,795 | 3,566 | 1,795 |
| splash_3.png | 2,750 | 5,836 | 2,750 | 1,170 | 2,341 | 1,170 |
| splash_4.png | 2,711 | 5,166 | 2,711 | 1,155 | 2,023 | 1,155 |
| splash_5.png | 2,819 | 5,934 | 2,819 | 1,246 | 2,452 | 1,246 |
| **All records** | **19,993** | **32,802** | **16,958** | **8,676** | **13,692** | **7,552** |
| **Application BIN** | **57,980** | **70,788** | **54,944** | **46,660** | **51,676** | **45,536** |
| **Flash free** | **34,180** | **21,372** | **37,216** | **45,500** | **40,484** | **46,624** |

All six builds use 5,792 bytes of static RAM, including one 640-byte
decoder row. The default mixed build also fits the earlier 58,368-byte
slot with 388 bytes to spare.

### From source file to display

The generator fits the entire image at the stored resolution, maintaining
aspect ratio and centering on black. It flattens transparency against black,
converts to RGB565, and visits colors in descending frequency. Ties follow
the first occurrence in row order. The optional `min_color_distance` skips
shades closer than this Euclidean distance to a selected color in expanded
8-bit RGB. A value of 48 keeps red and pink variations from displacing
yellow lightning or the cyan battery terminal. Set it to 0 for a strict
histogram ranking. Map each pixel to the nearest entry without dithering.

Every record carries its own eight-byte prefix. Multi-byte fields are
little-endian. The generated table contains only a pointer and a separate
array size so the decoder can check the declared length.

| Offset | Type | Meaning |
| ---: | --- | --- |
| 0 | uint32 | Total record bytes, including this prefix |
| 4 | uint16 | Stored width, 320 or 160 |
| 6 | uint8 | Stored height, 240 or 120 respectively |
| 7 | uint8 | Palette index depth, 3 for eight colors or 2 for four |
| 8 | uint16 array | 8 or 4 RGB565 palette entries |

One byte per run follows the palette. Runs can span rows.

| Palette | Header | Length minus one | Palette index | Maximum run |
| ---: | ---: | --- | --- | ---: |
| 8 | 24 bytes | bits 7–3 | bits 2–0 | 32 |
| 4 | 16 bytes | bits 7–2 | bits 1–0 | 64 |

[The decoder](../screen/splash_decoder.c) verifies the dimensions, depth, size and source pixel
count before writing any rows. For 160 × 120 it repeats each pixel twice and
outputs each row twice. The LCD always receives 320 × 240 pixels. An empty
collection or invalid record gives a black background with the version.
