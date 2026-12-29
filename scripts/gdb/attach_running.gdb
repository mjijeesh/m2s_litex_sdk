# ==============================================================================
# scripts/gdb/attach_running.gdb — Non-intrusively halt & inspect running M3 state
# Usage: gdb-multiarch build/creative_litex/software/bios/bios.elf -x scripts/gdb/attach_running.gdb
# ==============================================================================
set architecture armv7e-m
target extended-remote :3333
monitor halt
bt
info registers
