INCLUDE generated/output_format.ld
ENTRY(_start)

INCLUDE generated/regions.ld

SECTIONS
{
    /* Place startup crt0.o vector table, executable code, and const strings
       directly in 32 KiB MSS eSRAM Block 0 (main_ram @ 0x20000000). */
    .text :
    {
        _ftext = .;
        KEEP(crt0.o(.text))
        *(.text .stub .text.* .gnu.linkonce.t.*)
        *(.rodata .rodata.* .gnu.linkonce.r.*)
        . = ALIGN(4);
        _etext = .;
    } > main_ram

    /* Initialized globals live in main_ram alongside .text (loaded via serialboot). */
    .data :
    {
        . = ALIGN(4);
        _fdata = .;
        *(.data .data.* .gnu.linkonce.d.*)
        . = ALIGN(4);
        _edata = .;
    } > main_ram

    _fdata_rom = LOADADDR(.data);

    /* Zero-initialized buffers (g_rx_buf, g_tx_buf, g_http_body, ARP/TCP tables). */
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

/* Place initial Cortex-M3 MSP stack at the top of MSS eSRAM Block 1 (0x20010000),
   keeping stack growth completely isolated from code/BSS in main_ram. */
PROVIDE(_fstack = ORIGIN(sram) + LENGTH(sram));