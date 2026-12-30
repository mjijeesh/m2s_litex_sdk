.syntax unified
.cpu cortex-m3
.thumb

.extern g_probe_active
.extern g_fault_flag
.extern g_resume_pc
.extern mddr_fault_handler_c

/* -----------------------------------------------------------------------------
 * ARMv7-M Fault Trampoline (installed into RAM vector table slots 3, 4, 5)
 * Captures MSP/PSP *before* pushing anything so frame[] is exact.
 * ----------------------------------------------------------------------------- */
.section .text.safe_access, "ax", %progbits
.align 2
.global mddr_fault_trampoline
.thumb_func
mddr_fault_trampoline:
    tst lr, #4
    ite eq
    mrseq r0, msp
    mrsne r0, psp
    push {r4, lr}
    mov r1, lr
    bl mddr_fault_handler_c
    pop {r4, pc}

/* -----------------------------------------------------------------------------
 * int safe_read32(uint32_t addr, uint32_t *out)
 * Returns 0 on success, -1 on BusFault/HardFault/MemManage fault.
 * ----------------------------------------------------------------------------- */
.align 2
.global safe_read32
.thumb_func
safe_read32:
    push {r4, r5, lr}
    mov r5, r1
    ldr r2, =0xE000E008         /* ACTLR */
    ldr r4, [r2]
    orr r3, r4, #2              /* DISDEFWBUF = bit 1 (force precise faults) */
    str r3, [r2]
    dsb
    isb

    ldr r2, =g_fault_flag
    movs r3, #0
    str r3, [r2]
    ldr r2, =g_resume_pc
    adr r3, .Lr32_fault
    bic r3, r3, #1
    str r3, [r2]
    ldr r2, =g_probe_active
    movs r3, #1
    str r3, [r2]
    dsb
    isb

    ldr r0, [r0]
    dsb
    isb

    ldr r2, =g_probe_active
    movs r3, #0
    str r3, [r2]
    str r0, [r5]
    ldr r2, =0xE000E008
    str r4, [r2]
    dsb
    isb
    movs r0, #0
    pop {r4, r5, pc}

.align 2
.Lr32_fault:
    ldr r2, =0xE000E008
    str r4, [r2]
    dsb
    isb
    mov.w r0, #-1
    pop {r4, r5, pc}

/* -----------------------------------------------------------------------------
 * int safe_write32(uint32_t addr, uint32_t val)
 * Returns 0 on success, -1 on fault.
 * ----------------------------------------------------------------------------- */
.align 2
.global safe_write32
.thumb_func
safe_write32:
    push {r4, lr}
    ldr r2, =0xE000E008
    ldr r4, [r2]
    orr r3, r4, #2
    str r3, [r2]
    dsb
    isb

    ldr r2, =g_fault_flag
    movs r3, #0
    str r3, [r2]
    ldr r2, =g_resume_pc
    adr r3, .Lw32_fault
    bic r3, r3, #1
    str r3, [r2]
    ldr r2, =g_probe_active
    movs r3, #1
    str r3, [r2]
    dsb
    isb

    str r1, [r0]
    dsb
    isb

    ldr r2, =g_probe_active
    movs r3, #0
    str r3, [r2]
    ldr r2, =0xE000E008
    str r4, [r2]
    dsb
    isb
    movs r0, #0
    pop {r4, pc}

.align 2
.Lw32_fault:
    ldr r2, =0xE000E008
    str r4, [r2]
    dsb
    isb
    mov.w r0, #-1
    pop {r4, pc}

/* -----------------------------------------------------------------------------
 * int safe_read8(uint32_t addr, uint8_t *out)
 * Returns 0 on success, -1 on fault.
 * ----------------------------------------------------------------------------- */
.align 2
.global safe_read8
.thumb_func
safe_read8:
    push {r4, r5, lr}
    mov r5, r1
    ldr r2, =0xE000E008
    ldr r4, [r2]
    orr r3, r4, #2
    str r3, [r2]
    dsb
    isb

    ldr r2, =g_fault_flag
    movs r3, #0
    str r3, [r2]
    ldr r2, =g_resume_pc
    adr r3, .Lr8_fault
    bic r3, r3, #1
    str r3, [r2]
    ldr r2, =g_probe_active
    movs r3, #1
    str r3, [r2]
    dsb
    isb

    ldrb r0, [r0]
    dsb
    isb

    ldr r2, =g_probe_active
    movs r3, #0
    str r3, [r2]
    strb r0, [r5]
    ldr r2, =0xE000E008
    str r4, [r2]
    dsb
    isb
    movs r0, #0
    pop {r4, r5, pc}

.align 2
.Lr8_fault:
    ldr r2, =0xE000E008
    str r4, [r2]
    dsb
    isb
    mov.w r0, #-1
    pop {r4, r5, pc}

/* -----------------------------------------------------------------------------
 * int safe_write8(uint32_t addr, uint8_t val)
 * Returns 0 on success, -1 on fault.
 * ----------------------------------------------------------------------------- */
.align 2
.global safe_write8
.thumb_func
safe_write8:
    push {r4, lr}
    ldr r2, =0xE000E008
    ldr r4, [r2]
    orr r3, r4, #2
    str r3, [r2]
    dsb
    isb

    ldr r2, =g_fault_flag
    movs r3, #0
    str r3, [r2]
    ldr r2, =g_resume_pc
    adr r3, .Lw8_fault
    bic r3, r3, #1
    str r3, [r2]
    ldr r2, =g_probe_active
    movs r3, #1
    str r3, [r2]
    dsb
    isb

    strb r1, [r0]
    dsb
    isb

    ldr r2, =g_probe_active
    movs r3, #0
    str r3, [r2]
    ldr r2, =0xE000E008
    str r4, [r2]
    dsb
    isb
    movs r0, #0
    pop {r4, pc}

.align 2
.Lw8_fault:
    ldr r2, =0xE000E008
    str r4, [r2]
    dsb
    isb
    mov.w r0, #-1
    pop {r4, pc}
