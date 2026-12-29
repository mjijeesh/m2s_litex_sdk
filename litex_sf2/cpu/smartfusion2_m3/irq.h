/* =============================================================================
 * File: litex_sf2/cpu/smartfusion2_m3/irq.h
 * Purpose: Cortex-M3 NVIC interrupt helpers for LiteX Fabric-to-MSS interrupts.
 *
 * Interrupt Mapping Architecture:
 *   - LiteX SoCIRQHandler drives `MSS_INT_F2M[15:0]` on `m3_sys_MSS`.
 *   - Inside SmartFusion2, `MSS_INT_F2M[0..15]` map to Cortex-M3 NVIC external
 *     interrupts `FabricIrq0_IRQn` (34) through `FabricIrq15_IRQn` (49).
 *   - External IRQs 34..49 correspond to bits [17:2] of NVIC Bank 1 (IRQs 32..63)
 *     and ARMv7-M IPSR exception numbers 50..65 (16 core exceptions + 34..49).
 * ============================================================================= */
#ifndef __SF2_M3_IRQ_H
#define __SF2_M3_IRQ_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Cortex-M3 NVIC Bank 1 registers (controls External IRQs 32..63) */
#define SF2_NVIC_ISER1    (*(volatile uint32_t *)0xE000E104UL) /* Set-Enable   */
#define SF2_NVIC_ICER1    (*(volatile uint32_t *)0xE000E184UL) /* Clear-Enable */
#define SF2_NVIC_ISPR1    (*(volatile uint32_t *)0xE000E204UL) /* Set-Pending  */
#define SF2_NVIC_ICPR1    (*(volatile uint32_t *)0xE000E284UL) /* Clear-Pending*/

/* Bit offset of FabricIrq0 (IRQ 34) within NVIC Bank 1 (34 - 32 = 2) */
#define SF2_FAB_IRQ_SHIFT 2U
#define SF2_FAB_IRQ_MASK  0xFFFFU

/* Return 1 if Cortex-M3 global interrupts are enabled (PRIMASK.PM == 0). */
static inline unsigned int irq_getie(void) {
    uint32_t primask;
    __asm__ volatile ("mrs %0, primask" : "=r"(primask));
    return (primask & 1U) == 0U;
}

/* Enable (ie != 0) or disable (ie == 0) global interrupts via CPSIE/CPSID. */
static inline void irq_setie(unsigned int ie) {
    if (ie) {
        __asm__ volatile ("cpsie i" ::: "memory");
    } else {
        __asm__ volatile ("cpsid i" ::: "memory");
    }
}

/* Read the 16-bit enable mask corresponding to LiteX IRQ locations 0..15. */
static inline unsigned int irq_getmask(void) {
    return (unsigned int)((SF2_NVIC_ISER1 >> SF2_FAB_IRQ_SHIFT) & SF2_FAB_IRQ_MASK);
}

/* Update NVIC Bank 1 enables for LiteX IRQ locations 0..15 atomically. */
static inline void irq_setmask(unsigned int mask) {
    uint32_t m = (uint32_t)(mask & SF2_FAB_IRQ_MASK);
    SF2_NVIC_ICER1 = ((~m) & SF2_FAB_IRQ_MASK) << SF2_FAB_IRQ_SHIFT;
    SF2_NVIC_ISER1 = m << SF2_FAB_IRQ_SHIFT;
}

/*
 * Return a bitmask of currently pending or actively servicing LiteX IRQs (0..15).
 * Note: Upon entering an ISR, Cortex-M3 clears the NVIC pending bit and records
 * the active exception number in IPSR (50..65 for FabricIrq0..15), so we OR both.
 */
static inline unsigned int irq_pending(void) {
    uint32_t ipsr;
    __asm__ volatile ("mrs %0, ipsr" : "=r"(ipsr));
    uint32_t pend = (SF2_NVIC_ISPR1 >> SF2_FAB_IRQ_SHIFT) & SF2_FAB_IRQ_MASK;
    if (ipsr >= 50U && ipsr <= 65U) {
        pend |= (1UL << (ipsr - 50U));
    }
    return (unsigned int)pend;
}

#ifdef __cplusplus
}
#endif

#endif /* __SF2_M3_IRQ_H */
