/* =============================================================================
 * File: litex_sf2/cpu/smartfusion2_m3/crt0.S
 * Purpose: Minimal Thumb-2 Reset & Exception Vector Startup for SmartFusion2 M3.
 *
 * Shared by:
 *   1. Upstream LiteX BIOS executing in-place from eNVM (`0x00000000`)
 *   2. Bare-metal applications (`litex_bare_metal_demo`, custom apps) executing
 *      from `main_ram` in eSRAM (`0x20000000`)
 *
 * Key Design Detail:
 *   Upstream LiteX's `bios/linker.ld` and `demo/linker.ld` place `crt0.o(.text)`
 *   at `_ftext` without a dedicated `.isr_vector` section rule. Placing
 *   `g_pfnVectors` at the very start of `.text` guarantees the ARMv7-M initial
 *   SP and Reset_Handler (`_start`) sit at offset 0x0 of the image.
 * ============================================================================= */
.syntax unified
.cpu cortex-m3
.thumb

.extern _ftext
.extern _fdata_rom
.extern _fdata
.extern _edata
.extern _fbss
.extern _ebss
.extern _fstack
.extern main
.extern isr





/* -----------------------------------------------------------------------------
 * ARMv7-M Exception & Interrupt Vector Table (98 vectors = 392 bytes)
 * ----------------------------------------------------------------------------- */
.section .text, "ax", %progbits
.align 2
.global g_pfnVectors
g_pfnVectors:
    .word _fstack             /*  0: Initial Main Stack Pointer (top of sram) */
    .word _start              /*  1: Reset Handler                            */
    .word Default_Handler     /*  2: NMI Handler                              */
    .word Default_Handler     /*  3: HardFault Handler                        */
    .word Default_Handler     /*  4: MemManage Fault Handler                  */
    .word Default_Handler     /*  5: BusFault Handler                         */
    .word Default_Handler     /*  6: UsageFault Handler                       */
    .word 0                   /*  7: Reserved                                 */
    .word 0                   /*  8: Reserved                                 */
    .word 0                   /*  9: Reserved                                 */
    .word 0                   /* 10: Reserved                                 */
    .word Default_Handler     /* 11: SVCall Handler                           */
    .word Default_Handler     /* 12: Debug Monitor Handler                    */
    .word 0                   /* 13: Reserved                                 */
    .word Default_Handler     /* 14: PendSV Handler                           */
    .word Default_Handler     /* 15: SysTick Handler                          */

    /* External IRQs 0..33: Internal MSS peripheral interrupts (unused) */
    .rept 34
    .word Default_Handler
    .endr

    /* External IRQs 34..49: FabricIrq0..15 <- LiteX `MSS_INT_F2M[15:0]` */
    .rept 16
    .word FabricIrq_Handler
    .endr

    /* External IRQs 50..81: Hard MSS GPIO interrupts (unused) */
    .rept 32
    .word Default_Handler
    .endr

/* -----------------------------------------------------------------------------
 * Reset Entry Point (`_start`)
 * ----------------------------------------------------------------------------- */
.align 2
.global _start
.thumb_func
_start:
    /* Mask interrupts during hardware & C runtime initialization */
    cpsid i

    /* Initialize Main Stack Pointer */
    ldr r0, =_fstack
    mov sp, r0

    /* Disable SmartFusion2 Hardware Watchdog (SYSREG->WDOG_CR @ 0x4003806C) */
    ldr r0, =0x4003806C
    movs r1, #0
    str r1, [r0]

    /* Ensure FIC_0 bridge soft-reset bit (bit 17 in SYSREG->SOFT_RST_CR @ 0x40038048) is deasserted */
    ldr r0, =0x40038048
    ldr r1, [r0]
    bic r1, r1, #(1 << 17)
    str r1, [r0]

    /* Relocate Cortex-M3 Vector Table Offset Register (SCB->VTOR @ 0xE000ED08) */
    ldr r0, =0xE000ED08
    ldr r1, =g_pfnVectors
    str r1, [r0]
    dsb
    isb

    /* Copy initialized `.data` section from LMA (`_fdata_rom`) to VMA (`_fdata`..`_edata`) */
    ldr r0, =_fdata_rom
    ldr r1, =_fdata
    ldr r2, =_edata
    cmp r0, r1
    beq 2f
1:
    cmp r1, r2
    bhs 2f
    ldr r3, [r0], #4
    str r3, [r1], #4
    b 1b

2:
    /* Zero-initialize `.bss` section (`_fbss`..`_ebss`) */
    ldr r1, =_fbss
    ldr r2, =_ebss
    movs r3, #0
3:
    cmp r1, r2
    bhs 4f
    str r3, [r1], #4
    b 3b
4:
    /* Synchronize pipelines, unmask global interrupts, and jump to C `main()` */
    dsb
    isb
    cpsie i
    bl main

    /* Park CPU in low-power wait-for-interrupt loop if `main()` ever returns */


5:
    /* Synchronize pipelines, unmask global interrupts, and jump to C `main()` */
    dsb
    isb
    cpsie i
    bl main

    /* Park CPU in low-power wait-for-interrupt loop if `main()` ever returns */
6:
    wfi
    b 6b

/* -----------------------------------------------------------------------------
 * Fabric Interrupt Trampoline -> Upstream LiteX `isr()`
 * ----------------------------------------------------------------------------- */
.align 2
.global FabricIrq_Handler
.thumb_func
FabricIrq_Handler:
    push {r4, lr}
    bl isr
    /* Clear pending FabricIrq0..15 bits [17:2] in NVIC_ICPR1 (0xE000E284) */
    ldr r0, =0xE000E284
    ldr r1, =0x0003FFFC
    str r1, [r0]
    dsb
    isb
    pop {r4, pc}

/* -----------------------------------------------------------------------------
 * Default Catch-All Fault / Unexpected Interrupt Handler
 * ----------------------------------------------------------------------------- */
.align 2
.global Default_Handler
.thumb_func
Default_Handler:
    b Default_Handler