INCLUDE generated/output_format.ld
ENTRY(_start)

INCLUDE generated/regions.ld

SECTIONS
{
    .text :
    {
        _ftext = .;
        KEEP(crt0.o(.text))
        *(.text .stub .text.* .gnu.linkonce.t.*)
        *(.rodata .rodata.* .gnu.linkonce.r.*)
        . = ALIGN(4);
        _etext = .;
    } > main_ram

    .data :
    {
        . = ALIGN(4);
        _fdata = .;
        *(.data .data.* .gnu.linkonce.d.*)
        . = ALIGN(4);
        _edata = .;
    } > main_ram

    _fdata_rom = LOADADDR(.data);

    .bss :
    {
        . = ALIGN(4);
        _fbss = .;
        *(.bss .bss.* .gnu.linkonce.b.*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > main_ram

    /DISCARD/ :
    {
        *(.eh_frame)
        *(.comment)
    }
}

PROVIDE(_fstack = ORIGIN(sram) + LENGTH(sram));
