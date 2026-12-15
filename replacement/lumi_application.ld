/* The stock-baseline application in the lightkey STM32F446 application slot,
 * in stock's layout: the vector table at 0x08020000, flash up to the
 * installed metadata at 0x0803CFE4, which the Nordic bootloader writes, and
 * the 128 KiB main SRAM with the stack at its top. .data begins and ends with
 * the words the memory set-up checks (lumi_application_device.c).
 */
ENTRY(lumi_reset_handler)

MEMORY
{
    FLASH (rx)  : ORIGIN = 0x08020000, LENGTH = 0x1CFE4
    RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 128K
}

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
        lumi_data_start = .;
        KEEP(*(.lumi_data_first))
        *(.data .data.*)
        . = ALIGN(4);
        KEEP(*(.lumi_data_last))
        lumi_data_end = .;
    } > RAM AT > FLASH
    lumi_data_load = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4)
    {
        lumi_bss_start = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(4);
        lumi_bss_end = .;
    } > RAM

    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) }
}

ASSERT(ADDR(.isr_vector) == 0x08020000, "the vector table must start the slot")
ASSERT(lumi_data_end - lumi_data_start >= 8, ".data must hold its first and last words")
ASSERT(lumi_bss_end > lumi_bss_start, ".bss must not be empty: the set-up checks its first and last words")
