# ==============================================================================
# scripts/gdb/debug_esram.gdb — Load & debug an eSRAM ELF (0x20000000) via OpenOCD
# Usage: gdb-multiarch demo.elf -x scripts/gdb/debug_esram.gdb
# ==============================================================================
set architecture armv7e-m
target extended-remote :3333
monitor reset halt
load
set *0xE000ED08 = 0x20000000
set $sp = *(unsigned int *)0x20000000
set $pc = *(unsigned int *)0x20000004
tbreak main
continue
