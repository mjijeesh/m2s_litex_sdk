/* =============================================================================
 * File: litex_sf2/cpu/smartfusion2_m3/system.h
 * Purpose: CPU-specific system barrier, cache, delay, and FIC_0 CSR definitions.
 * ============================================================================= */
#ifndef __SF2_M3_SYSTEM_H
#define __SF2_M3_SYSTEM_H

#include <stdint.h>
#include "irq.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef min
#define min(x, y) (((x) < (y)) ? (x) : (y))
#endif

#ifndef max
#define max(x, y) (((x) > (y)) ? (x) : (y))
#endif

#ifndef MMPTR
#define MMPTR(a) (*((volatile unsigned int *)(a)))
#endif

static inline void flush_cpu_icache(void) {
    __asm__ volatile ("dsb 0xF" ::: "memory");
    __asm__ volatile ("isb 0xF" ::: "memory");
}

static inline void flush_cpu_dcache(void) {
    __asm__ volatile ("dsb 0xF" ::: "memory");
}

/* ~4-cycle Cortex-M3 delay loop matching upstream LiteX CPU cdelay() semantics */
static inline void cdelay(int i) {
    while (i > 0) {
        __asm__ volatile ("nop" ::: "memory");
        i--;
    }
}

void flush_l2_cache(void);
void busy_wait(unsigned int ms);
void busy_wait_us(unsigned int us);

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
