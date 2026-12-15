/* M1 in the lightkey STM32F446 application slot. Flash runs from the vector
 * table at 0x08020000 up to the installed metadata at 0x0803CFE4, which the
 * Nordic bootloader writes. RAM is the 128 KiB main SRAM; no CCM is assumed.
 */
ENTRY(reset_handler)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x08020000, LENGTH = 0x1CFE4
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 128K
}

_stack_top = ORIGIN(RAM) + LENGTH(RAM);

SECTIONS
{
    .isr_vector : { KEEP(*(.isr_vector)) } > FLASH

    .text : ALIGN(4)
    {
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH

    .data : ALIGN(4)
    {
        _data_start = .;
        *(.data .data.*)
        . = ALIGN(4);
        _data_end = .;
    } > RAM AT > FLASH
    _data_load = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4)
    {
        _bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
        _bss_end = .;
    } > RAM

    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) }
}

ASSERT(ADDR(.isr_vector) == 0x08020000, "the vector table must start the slot")
ASSERT(_stack_top > 0x2001EFFF, "the boot chain reprograms unless the initial SP is above 0x2001EFFF")
