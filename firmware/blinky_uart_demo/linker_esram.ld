/* =============================================================================
 * linker_esram.ld — Linker script for eSRAM execution (0x20000000)
 * Compatible with BOTH `litex_term --kernel` SerialBoot and OpenOCD `run-esram`.
 * ============================================================================= */
OUTPUT_FORMAT("elf32-littlearm")
OUTPUT_ARCH(arm)
ENTRY(_start)

MEMORY
{
    main_ram (rwx) : ORIGIN = 0x20000000, LENGTH = 32K
    sram     (rwx) : ORIGIN = 0x20008000, LENGTH = 32K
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
    } > main_ram

    .data : ALIGN(4)
    {
        _fdata = .;
        *(.data .data.*)
        . = ALIGN(4);
        _edata = .;
    } > sram AT > main_ram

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
