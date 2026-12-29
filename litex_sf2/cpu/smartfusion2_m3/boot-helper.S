/* =============================================================================
 * File: litex_sf2/cpu/smartfusion2_m3/boot-helper.S
 * Purpose: Hand-off trampoline from LiteX eNVM BIOS (`serialboot` / `boot`)
 *          into a downloaded application in eSRAM (`0x20000000`).
 *
 * Prototype called by LiteX `bios/boot.c`:
 *   void boot_helper(unsigned long r0, unsigned long r1,
 *                    unsigned long r2, unsigned long addr);
 *   - r3 holds `addr` (typically `0x20000000`, start of `main_ram`).
 * ============================================================================= */
.syntax unified
.cpu cortex-m3
.thumb

.section .text.boot_helper, "ax", %progbits
.align 2
.global boot_helper
.thumb_func
boot_helper:
    /* 1. Disable interrupts before tearing down BIOS interrupt state */
    cpsid i

    /* 2. Stop ARMv7-M SysTick timer (SYST_CSR @ 0xE000E010) */
    ldr r4, =0xE000E010
    movs r5, #0
    str r5, [r4]

    /* 3. Disable and clear all NVIC external interrupts (Banks 0..2) */
    ldr r4, =0xE000E180
    mvn r5, #0
    str r5, [r4, #0]
    str r5, [r4, #4]
    str r5, [r4, #8]
    ldr r4, =0xE000E280
    str r5, [r4, #0]
    str r5, [r4, #4]
    str r5, [r4, #8]

    /* 4. Inspect first two 32-bit words of target image: [Initial MSP, Reset_Handler] */
    ldr r4, [r3, #0]
    ldr r5, [r3, #4]

    /* Validate candidate MSP lies inside SmartFusion2 eSRAM (0x20000400..0x20014000) */
    ldr r6, =0x20000400
    cmp r4, r6
    blo 1f
    ldr r6, =0x20014000
    cmp r4, r6
    bhi 1f

    /* Validate candidate Reset_Handler has Thumb bit (bit 0 == 1) set */
    tst r5, #1
    beq 1f

    /* 5a. Standard Cortex-M3 Vector Table Image: update VTOR, load MSP, jump! */
    ldr r6, =0xE000ED08
    str r3, [r6]
    msr msp, r4
    movs r6, #0
    msr control, r6
    dsb
    isb
    bx r5

1:
    /* 5b. Raw Thumb binary fallback: force Thumb state bit and branch directly */
    orr r3, r3, #1
    dsb
    isb
    bx r3
