/* GD32F103CBT6 application memory layout from reverse-engineering/flash-map.md. */
ENTRY(Reset_Handler)

MEMORY
{
    /* Pages 36 through 125. The last two pages belong to settings. */
    FLASH (rx)  : ORIGIN = 0x08009000, LENGTH = 90K
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 20K
}

__stack_top = ORIGIN(RAM) + LENGTH(RAM);
__stack_limit = __stack_top - 2K;

SECTIONS
{
    .isr_vector ORIGIN(FLASH) :
    {
        KEEP(*(.isr_vector))
    } > FLASH

    /* The HID v4 loader expects these 16 bytes immediately after the vectors.
       stamp_image.py fills the CRC in the ELF before the BIN is extracted. */
    .wm_image :
    {
        KEEP(*(.wm_image))
    } > FLASH

    /* CRC-covered opt-in to application-side PA8 sensing. */
    .pa8_check :
    {
        KEEP(*(.pa8_check))
    } > FLASH

    /* Start immediately after the metadata (or vectors for app.upg).
     * Let ld align individual input sections, including 8-byte constants. */
    .text . :
    {
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH

    .ARM.extab :
    {
        *(.ARM.extab .ARM.extab.*)
    } > FLASH

    .ARM.exidx :
    {
        __exidx_start = .;
        *(.ARM.exidx .ARM.exidx.*)
        __exidx_end = .;
    } > FLASH

    /* Shared with the HID loader. Preserve across NVIC_SystemReset(). */
    .boot_request ORIGIN(RAM) (NOLOAD) :
    {
        wm_boot_request = .;
        . += 8;
    } > RAM

    .data : ALIGN(4)
    {
        __data_start = .;
        *(.data .data.*)
        . = ALIGN(4);
        __data_end = .;
    } > RAM AT > FLASH
    __data_load = LOADADDR(.data);
    __image_length = __data_load + SIZEOF(.data) - ORIGIN(FLASH);

    .bss (NOLOAD) : ALIGN(4)
    {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
        /* libnosys _sbrk is pulled in by newlib-nano's snprintf. */
        PROVIDE(end = ALIGN(8));
    } > RAM AT > RAM
}

ASSERT(ADDR(.isr_vector) == 0x08009000, "Unexpected application vector address")
ASSERT((ADDR(.isr_vector) & 0x1FF) == 0, "Vector table must be 512-byte aligned")
ASSERT(SIZEOF(.isr_vector) == (16 + 49) * 4, "Unexpected GD32F10X_MD vector table size")
ASSERT(DEFINED(__factory_loader) || (ADDR(.wm_image) == ORIGIN(FLASH) + 0x104 && SIZEOF(.wm_image) == 16), "Invalid WM150 image header")
ASSERT(DEFINED(__factory_loader) || (ADDR(.pa8_check) == ORIGIN(FLASH) + 0x114 && SIZEOF(.pa8_check) == 4), "Invalid PA8 handoff marker")
ASSERT(ORIGIN(FLASH) + LENGTH(FLASH) == 0x0801F800, "Unexpected application flash limit")
ASSERT((__stack_top & 7) == 0, "Initial stack must be 8-byte aligned")
ASSERT(__bss_end <= __stack_limit, "Static data overlaps the 2 KiB stack reserve")
