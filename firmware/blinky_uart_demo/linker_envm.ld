/* =============================================================================
 * linker_envm.ld — Linker script for standalone eNVM execution (0x00000000)
 * Used when flashing an application directly to eNVM instead of the LiteX BIOS.
 * ============================================================================= */
OUTPUT_FORMAT("elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(_start)

MEMORY
{
    rom  (rx)  : ORIGIN = 0x00000000, LENGTH = 256K
    sram (rwx) : ORIGIN = 0x20000000, LENGTH = 64K
}

SECTIONS
{
    .text : ALIGN(4)
    {
        _ftext = .;
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
        _etext = .;
    } > rom

    .data : ALIGN(4)
    {
        _fdata = .;
        *(.data .data.*)
        . = ALIGN(4);
        _edata = .;
    } > sram AT > rom

    _fdata_rom = LOADADDR(.data);

    .bss (NOLOAD) : ALIGN(4)
    {
        _fbss = .;
        *(.bss .bss.*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > sram
}

PROVIDE(_fstack = ORIGIN(sram) + LENGTH(sram));
