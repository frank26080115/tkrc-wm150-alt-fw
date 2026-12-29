/* ToolkitRC WM150 v1.3 app.upg. Reuse the application memory map and
 * omit metadata that only our HID loader understands. */
__factory_loader = 1;
SECTIONS
{
    /DISCARD/ : { *(.wm_image .pa8_check) }
}
INCLUDE linker/wm150_app.ld

/* Match the supplied update's Thumb entry and stay within its footprint.
 * The actual upper bound enforced by the factory loader is unknown. */
ASSERT((Reset_Handler & ~1) == 0x08009104, "Unexpected factory update reset vector")
ASSERT(__image_length <= 58212, "Factory update exceeds the supplied ToolkitRC image size")
