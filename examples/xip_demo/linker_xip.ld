/* =============================================================================
 * File: examples/xip_demo/linker_xip.ld
 * Purpose: Execute-In-Place (XIP) linker script for SmartFusion2 Cortex-M3.
 *          Executes .text/.rodata directly from SST26VF064B @ 0x70020000
 *          (FIC_0 Region 2) and places .data/.ramfunc/.bss/stack in eSRAM0.
 * ============================================================================= */
INCLUDE generated/output_format.ld
ENTRY(_start)

MEMORY
{
    xip_flash (rx)  : ORIGIN = 0x70020000, LENGTH = 0x007E0000
    main_ram  (rwx) : ORIGIN = 0x20000000, LENGTH = 0x00008000
}

SECTIONS
{
    .text :
    {
        _ftext = .;
        *crt0.o(.text)
        *(.text .text.* .gnu.linkonce.t.*)
        *(.glue_7t) *(.glue_7)
        *(.rodata .rodata.* .gnu.linkonce.r.*)
        *(.ARM.extab* .gnu.linkonce.armextab.*)
        . = ALIGN(4);
        __exidx_start = .;
        *(.ARM.exidx* .gnu.linkonce.armexidx.*)
        __exidx_end = .;
        . = ALIGN(8);
        _etext = .;
    } > xip_flash

    /* LMA symbol expected by crt0.S for initialized .data copy */
    _fdata_rom = ALIGN(8);

    .data : AT(_fdata_rom)
    {
        . = ALIGN(8);
        _fdata = .;
        *(.data .data.* .gnu.linkonce.d.*)
        . = ALIGN(4);
        *(.ramfunc .ramfunc.*)
        . = ALIGN(8);
        _edata = .;
    } > main_ram

    .bss (NOLOAD) :
    {
        . = ALIGN(8);
        _fbss = .;
        *(.bss .bss.* .gnu.linkonce.b.*)
        *(COMMON)
        . = ALIGN(8);
        _ebss = .;
        _end = .;
    } > main_ram
}

PROVIDE(_fstack = ORIGIN(main_ram) + LENGTH(main_ram));
PROVIDE(_estack = ORIGIN(main_ram) + LENGTH(main_ram));