/* TEST ONLY: not the STM32 flash layout, no application image output. */
ENTRY(lumi_reset_handler)
SECTIONS
{
    . = 0x10000000;
    .isr_vector : { KEEP(*(.isr_vector)) }
    .text : { *(.text*) *(.rodata*) }
    .ARM.exidx : { *(.ARM.exidx*) }
    /DISCARD/ : { *(.comment) *(.note*) }
}
