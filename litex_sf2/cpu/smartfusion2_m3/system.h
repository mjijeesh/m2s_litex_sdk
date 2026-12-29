/* =============================================================================
 * File: litex_sf2/cpu/smartfusion2_m3/system.h
 * Purpose: CPU-specific system barrier, cache, and FIC_0 CSR MMIO definitions.
 *
 * Included automatically by LiteX's `<system.h>` (`#include_next <system.h>`)
 * during `picolibc`, `libbase`, `bios`, and `litex_bare_metal_demo` builds.
 * ============================================================================= */
#ifndef __SF2_M3_SYSTEM_H
#define __SF2_M3_SYSTEM_H

#include <stdint.h>
#include "irq.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Standard utility macros expected by upstream LiteX BIOS (e.g., bios/main.c) */
#ifndef min
#define min(x, y) (((x) < (y)) ? (x) : (y))
#endif

#ifndef max
#define max(x, y) (((x) > (y)) ? (x) : (y))
#endif

/* Pipeline and store-buffer synchronization helpers for Cortex-M3 */
static inline void flush_cpu_icache(void) {
    __asm__ volatile ("dsb 0xF" ::: "memory");
    __asm__ volatile ("isb 0xF" ::: "memory");
}

static inline void flush_cpu_dcache(void) {
    __asm__ volatile ("dsb 0xF" ::: "memory");
}

/* Concrete implementations reside in upstream LiteX `libbase/system.c` */
void flush_l2_cache(void);
void busy_wait(unsigned int ms);
void busy_wait_us(unsigned int us);

/*
 * Direct 32-bit CSR MMIO accessors across SmartFusion2 FIC_0 (0x30000000).
 * A Data Synchronization Barrier (`dsb 0xF`) ensures Cortex-M3 store buffers
 * drain cleanly across the FIC_0 AHB-Lite -> Wishbone bridge before status
 * registers (such as `uart_txfull` or `timer0_value`) are polled.
 */
#ifndef CSR_ACCESSORS_DEFINED
#define CSR_ACCESSORS_DEFINED
static inline void csr_write_simple(unsigned long v, unsigned long a) {
    *(volatile uint32_t *)a = (uint32_t)v;
    __asm__ volatile ("dsb 0xF" ::: "memory");
}

static inline unsigned long csr_read_simple(unsigned long a) {
    unsigned long r = *(volatile uint32_t *)a;
    __asm__ volatile ("dsb 0xF" ::: "memory");
    return r;
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* __SF2_M3_SYSTEM_H */
