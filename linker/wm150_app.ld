/* GD32F103CBT6 application memory layout from reverse-engineering/flash-map.md. */
ENTRY(Reset_Handler)

MEMORY
{
    /* Bound this build to the stock update's erase pages (36 through 92). */
    FLASH (rx)  : ORIGIN = 0x08009000, LENGTH = 57K
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 20K
}

__stack_top = ORIGIN(RAM) + LENGTH(RAM);
__stack_limit = __stack_top - 1K;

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

    .data : ALIGN(4)
    {
        __data_start = .;
        *(.data .data.*)
        . = ALIGN(4);
        __data_end = .;
    } > RAM AT > FLASH
    __data_load = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4)
    {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > RAM AT > RAM
}

ASSERT(ADDR(.isr_vector) == 0x08009000, "Unexpected application vector address")
ASSERT((ADDR(.isr_vector) & 0x1FF) == 0, "Vector table must be 512-byte aligned")
ASSERT(SIZEOF(.isr_vector) == (16 + 49) * 4, "Unexpected GD32F10X_MD vector table size")
ASSERT(ORIGIN(FLASH) + LENGTH(FLASH) == 0x08017400, "Unexpected application flash limit")
ASSERT((__stack_top & 7) == 0, "Initial stack must be 8-byte aligned")
ASSERT(__bss_end <= __stack_limit, "Static data overlaps the 1 KiB stack reserve")
