/* GD32F103CBT6. Page 13 belongs to the WM150 factory calibration record. */
ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 13K
    RAM  (rwx) : ORIGIN = 0x20000000, LENGTH = 20K
}

_estack = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
    .isr_vector ORIGIN(FLASH) :
    {
        KEEP(*(.isr_vector))
    } > FLASH

    .text :
    {
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH

    .ARM.extab : { *(.ARM.extab .ARM.extab.*) } > FLASH
    .ARM.exidx : { *(.ARM.exidx .ARM.exidx.*) } > FLASH

    /* Shared with the application. Preserve across NVIC_SystemReset(). */
    .boot_request ORIGIN(RAM) (NOLOAD) :
    {
        wm_boot_request = .;
        . += 8;
    } > RAM

    .data : ALIGN(4)
    {
        _sdata = .;
        *(.data .data.*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH
    _sidata = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4)
    {
        _sbss = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM
}

ASSERT(ADDR(.isr_vector) == 0x08000000, "Incorrect bootloader vector address")
ASSERT(SIZEOF(.isr_vector) == 65 * 4, "Incorrect GD32F10X_MD interrupt table")
ASSERT(_sidata + SIZEOF(.data) <= 0x08003400, "Bootloader overlaps calibration")
ASSERT(_ebss <= _estack - 2K, "Less than 2 KiB left for the stack")
