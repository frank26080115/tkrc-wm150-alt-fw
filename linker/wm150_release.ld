/* Raw application at the stock base, with the HID header inside the
 * image. Both loaders must follow the reset vector at offset 4. */
INCLUDE linker/wm150_app.ld

ASSERT((Reset_Handler & ~1) == 0x08009118, "Expected reset code immediately after HID metadata")
ASSERT(__image_length <= 58212, "Release exceeds the observed ToolkitRC update footprint")
