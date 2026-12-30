/* =============================================================================
 * mddr_cli_demo — SmartFusion2 M2S025 Interactive MDDR & Memory Verify CLI
 * Runs from main_ram (0x20000000, 32 KiB) via LiteX serialboot.
 *
 * Features:
 *   - Standalone freestanding C (no picolibc/printf bloat; fits easily in 32 KiB)
 *   - Direct LiteX UART CSR polling (no IRQ dependency)
 *   - Relocates SCB->VTOR to a 512-byte-aligned RAM table with fault guards
 *     so invalid APB / uninitialized DDR2 accesses report CFSR/BFAR instead of
 *     hanging the Cortex-M3 in Default_Handler
 *   - Runtime-configurable CoreConfigP / DDRC / PHY / FIC base addresses
 *   - Safe 32-bit/8-bit read, write, range probe, and DDR2 verification tests
 * ============================================================================= */

#include <stdint.h>
#include <generated/csr.h>
#include <generated/mem.h>
#include "sys_config_mddr_define.h"

/* Cortex-M3 System Control Block registers */
#define SCB_VTOR   (*(volatile uint32_t *)0xE000ED08UL)
#define SCB_AIRCR  (*(volatile uint32_t *)0xE000ED0CUL)
#define SCB_SHCSR  (*(volatile uint32_t *)0xE000ED24UL)
#define SCB_CFSR   (*(volatile uint32_t *)0xE000ED28UL)
#define SCB_HFSR   (*(volatile uint32_t *)0xE000ED2CUL)
#define SCB_BFAR   (*(volatile uint32_t *)0xE000ED38UL)

#ifndef DDR2_BASE
#define DDR2_BASE  0xA0000000UL
#endif
#ifndef DDR2_SIZE
#define DDR2_SIZE  0x04000000UL
#endif

/* Default base addresses (can be overridden at runtime via `setbase` or `init`) */
static uint32_t g_cfg_done_addr  = 0x40022000UL;
static uint32_t g_init_done_addr = 0x40022004UL;
static uint32_t g_ddrc_base      = 0x40020800UL;
static uint32_t g_phy_base       = 0x40020A1CUL;
static uint32_t g_fic_base       = 0x40020C00UL;

/* Shared state with safe_access.S */
volatile uint32_t g_probe_active = 0;
volatile uint32_t g_fault_flag   = 0;
volatile uint32_t g_fault_cfsr   = 0;
volatile uint32_t g_fault_hfsr   = 0;
volatile uint32_t g_fault_bfar   = 0;
volatile uint32_t g_resume_pc    = 0;

extern int  safe_read32(uint32_t addr, uint32_t *out);
extern int  safe_write32(uint32_t addr, uint32_t val);
extern int  safe_read8(uint32_t addr, uint8_t *out);
extern int  safe_write8(uint32_t addr, uint8_t val);
extern void mddr_fault_trampoline(void);
extern uint32_t g_pfnVectors[];

/* Cortex-M3 requires VTOR alignment to power-of-2 >= (98 * 4 = 392) -> 512 bytes */
static uint32_t g_ram_vectors[128] __attribute__((aligned(512)));

/* Satisfy crt0.S FabricIrq_Handler reference without pulling libbase/isr.c */
void isr(void) {
}

/* =============================================================================
 * MDDR Register Tables (Creative Board DDR2-400 x16, exact sys_config.c order)
 * ============================================================================= */
static const uint16_t mddr_ddrc_cfg[] = {
    MDDR_DDRC_DYN_SOFT_RESET_CR,
    MDDR_DDRC_RESERVED0,
    MDDR_DDRC_DYN_REFRESH_1_CR,
    MDDR_DDRC_DYN_REFRESH_2_CR,
    MDDR_DDRC_DYN_POWERDOWN_CR,
    MDDR_DDRC_DYN_DEBUG_CR,
    MDDR_DDRC_MODE_CR,
    MDDR_DDRC_ADDR_MAP_BANK_CR,
    MDDR_DDRC_ECC_DATA_MASK_CR,
    MDDR_DDRC_ADDR_MAP_COL_1_CR,
    MDDR_DDRC_ADDR_MAP_COL_2_CR,
    MDDR_DDRC_ADDR_MAP_ROW_1_CR,
    MDDR_DDRC_ADDR_MAP_ROW_2_CR,
    MDDR_DDRC_INIT_1_CR,
    MDDR_DDRC_CKE_RSTN_CYCLES_1_CR,
    MDDR_DDRC_CKE_RSTN_CYCLES_2_CR,
    MDDR_DDRC_INIT_MR_CR,
    MDDR_DDRC_INIT_EMR_CR,
    MDDR_DDRC_INIT_EMR2_CR,
    MDDR_DDRC_INIT_EMR3_CR,
    MDDR_DDRC_DRAM_BANK_TIMING_PARAM_CR,
    MDDR_DDRC_DRAM_RD_WR_LATENCY_CR,
    MDDR_DDRC_DRAM_RD_WR_PRE_CR,
    MDDR_DDRC_DRAM_MR_TIMING_PARAM_CR,
    MDDR_DDRC_DRAM_RAS_TIMING_CR,
    MDDR_DDRC_DRAM_RD_WR_TRNARND_TIME_CR,
    MDDR_DDRC_DRAM_T_PD_CR,
    MDDR_DDRC_DRAM_BANK_ACT_TIMING_CR,
    MDDR_DDRC_ODT_PARAM_1_CR,
    MDDR_DDRC_ODT_PARAM_2_CR,
    MDDR_DDRC_ADDR_MAP_COL_3_CR,
    MDDR_DDRC_MODE_REG_RD_WR_CR,
    MDDR_DDRC_MODE_REG_DATA_CR,
    MDDR_DDRC_PWR_SAVE_1_CR,
    MDDR_DDRC_PWR_SAVE_2_CR,
    MDDR_DDRC_ZQ_LONG_TIME_CR,
    MDDR_DDRC_ZQ_SHORT_TIME_CR,
    MDDR_DDRC_ZQ_SHORT_INT_REFRESH_MARGIN_1_CR,
    MDDR_DDRC_ZQ_SHORT_INT_REFRESH_MARGIN_2_CR,
    MDDR_DDRC_PERF_PARAM_1_CR,
    MDDR_DDRC_HPR_QUEUE_PARAM_1_CR,
    MDDR_DDRC_HPR_QUEUE_PARAM_2_CR,
    MDDR_DDRC_LPR_QUEUE_PARAM_1_CR,
    MDDR_DDRC_LPR_QUEUE_PARAM_2_CR,
    MDDR_DDRC_WR_QUEUE_PARAM_CR,
    MDDR_DDRC_PERF_PARAM_2_CR,
    MDDR_DDRC_PERF_PARAM_3_CR,
    MDDR_DDRC_DFI_RDDATA_EN_CR,
    MDDR_DDRC_DFI_MIN_CTRLUPD_TIMING_CR,
    MDDR_DDRC_DFI_MAX_CTRLUPD_TIMING_CR,
    MDDR_DDRC_DFI_WR_LVL_CONTROL_1_CR,
    MDDR_DDRC_DFI_WR_LVL_CONTROL_2_CR,
    MDDR_DDRC_DFI_RD_LVL_CONTROL_1_CR,
    MDDR_DDRC_DFI_RD_LVL_CONTROL_2_CR,
    MDDR_DDRC_DFI_CTRLUPD_TIME_INTERVAL_CR,
    MDDR_DDRC_DYN_SOFT_RESET_ALIAS_CR,
    MDDR_DDRC_AXI_FABRIC_PRI_ID_CR,
};

static const uint16_t mddr_phy_cfg[] = {
    MDDR_PHY_LOOPBACK_TEST_CR,
    MDDR_PHY_BOARD_LOOPBACK_CR,
    MDDR_PHY_CTRL_SLAVE_RATIO_CR,
    MDDR_PHY_CTRL_SLAVE_FORCE_CR,
    MDDR_PHY_CTRL_SLAVE_DELAY_CR,
    MDDR_PHY_DATA_SLICE_IN_USE_CR,
    MDDR_PHY_LVL_NUM_OF_DQ0_CR,
    MDDR_PHY_DQ_OFFSET_1_CR,
    MDDR_PHY_DQ_OFFSET_2_CR,
    MDDR_PHY_DQ_OFFSET_3_CR,
    MDDR_PHY_DIS_CALIB_RST_CR,
    MDDR_PHY_DLL_LOCK_DIFF_CR,
    MDDR_PHY_FIFO_WE_IN_DELAY_1_CR,
    MDDR_PHY_FIFO_WE_IN_DELAY_2_CR,
    MDDR_PHY_FIFO_WE_IN_DELAY_3_CR,
    MDDR_PHY_FIFO_WE_IN_FORCE_CR,
    MDDR_PHY_FIFO_WE_SLAVE_RATIO_1_CR,
    MDDR_PHY_FIFO_WE_SLAVE_RATIO_2_CR,
    MDDR_PHY_FIFO_WE_SLAVE_RATIO_3_CR,
    MDDR_PHY_FIFO_WE_SLAVE_RATIO_4_CR,
    MDDR_PHY_GATELVL_INIT_MODE_CR,
    MDDR_PHY_GATELVL_INIT_RATIO_1_CR,
    MDDR_PHY_GATELVL_INIT_RATIO_2_CR,
    MDDR_PHY_GATELVL_INIT_RATIO_3_CR,
    MDDR_PHY_GATELVL_INIT_RATIO_4_CR,
    MDDR_PHY_LOCAL_ODT_CR,
    MDDR_PHY_INVERT_CLKOUT_CR,
    MDDR_PHY_RD_DQS_SLAVE_DELAY_1_CR,
    MDDR_PHY_RD_DQS_SLAVE_DELAY_2_CR,
    MDDR_PHY_RD_DQS_SLAVE_DELAY_3_CR,
    MDDR_PHY_RD_DQS_SLAVE_FORCE_CR,
    MDDR_PHY_RD_DQS_SLAVE_RATIO_1_CR,
    MDDR_PHY_RD_DQS_SLAVE_RATIO_2_CR,
    MDDR_PHY_RD_DQS_SLAVE_RATIO_3_CR,
    MDDR_PHY_RD_DQS_SLAVE_RATIO_4_CR,
    MDDR_PHY_WR_DQS_SLAVE_DELAY_1_CR,
    MDDR_PHY_WR_DQS_SLAVE_DELAY_2_CR,
    MDDR_PHY_WR_DQS_SLAVE_DELAY_3_CR,
    MDDR_PHY_WR_DQS_SLAVE_FORCE_CR,
    MDDR_PHY_WR_DQS_SLAVE_RATIO_1_CR,
    MDDR_PHY_WR_DQS_SLAVE_RATIO_2_CR,
    MDDR_PHY_WR_DQS_SLAVE_RATIO_3_CR,
    MDDR_PHY_WR_DQS_SLAVE_RATIO_4_CR,
    MDDR_PHY_WR_DATA_SLAVE_DELAY_1_CR,
    MDDR_PHY_WR_DATA_SLAVE_DELAY_2_CR,
    MDDR_PHY_WR_DATA_SLAVE_DELAY_3_CR,
    MDDR_PHY_WR_DATA_SLAVE_FORCE_CR,
    MDDR_PHY_WR_DATA_SLAVE_RATIO_1_CR,
    MDDR_PHY_WR_DATA_SLAVE_RATIO_2_CR,
    MDDR_PHY_WR_DATA_SLAVE_RATIO_3_CR,
    MDDR_PHY_WR_DATA_SLAVE_RATIO_4_CR,
    MDDR_PHY_WRLVL_INIT_MODE_CR,
    MDDR_PHY_WRLVL_INIT_RATIO_1_CR,
    MDDR_PHY_WRLVL_INIT_RATIO_2_CR,
    MDDR_PHY_WRLVL_INIT_RATIO_3_CR,
    MDDR_PHY_WRLVL_INIT_RATIO_4_CR,
    MDDR_PHY_WR_RD_RL_CR,
    MDDR_PHY_RDC_FIFO_RST_ERR_CNT_CLR_CR,
    MDDR_PHY_RDC_WE_TO_RE_DELAY_CR,
    MDDR_PHY_USE_FIXED_RE_CR,
    MDDR_PHY_USE_RANK0_DELAYS_CR,
    MDDR_PHY_USE_LVL_TRNG_LEVEL_CR,
    MDDR_PHY_DYN_CONFIG_CR,
    MDDR_PHY_RD_WR_GATE_LVL_CR,
    MDDR_PHY_DYN_RESET_CR,
};

static const uint16_t mddr_fic_cfg[] = {
    MDDR_DDR_FIC_NB_ADDR_CR,
    MDDR_DDR_FIC_NBRWB_SIZE_CR,
    MDDR_DDR_FIC_WB_TIMEOUT_CR,
    MDDR_DDR_FIC_HPD_SW_RW_EN_CR,
    MDDR_DDR_FIC_HPD_SW_RW_INVAL_CR,
    MDDR_DDR_FIC_SW_WR_ERCLR_CR,
    MDDR_DDR_FIC_ERR_INT_ENABLE_CR,
    MDDR_DDR_FIC_NUM_AHB_MASTERS_CR,
    MDDR_DDR_FIC_LOCK_TIMEOUTVAL_1_CR,
    MDDR_DDR_FIC_LOCK_TIMEOUTVAL_2_CR,
    MDDR_DDR_FIC_LOCK_TIMEOUT_EN_CR,
};

#define ARRAY_LEN(a) ((unsigned int)(sizeof(a) / sizeof((a)[0])))

/* =============================================================================
 * Polling UART Console Helpers
 * ============================================================================= */
static void con_putc(char c) {
    if (c == '\n') {
        while (uart_txfull_read()) {}
        uart_rxtx_write('\r');
    }
    while (uart_txfull_read()) {}
    uart_rxtx_write((uint32_t)(uint8_t)c);
}

static void con_puts(const char *s) {
    while (*s) {
        con_putc(*s++);
    }
}

#ifndef UART_EV_RX
#ifdef CSR_UART_EV_PENDING_RX_OFFSET
#define UART_EV_RX (1U << CSR_UART_EV_PENDING_RX_OFFSET)
#else
#define UART_EV_RX 0x2U
#endif
#endif

static int con_getc(void) {
    while (uart_rxempty_read()) {}
    int c = (int)(uart_rxtx_read() & 0xFFU);
    uart_ev_pending_write(UART_EV_RX);
    return c;
}


static void put_hex_nib(uint32_t n) {
    n &= 0xFU;
    con_putc((char)(n < 10 ? ('0' + n) : ('a' + n - 10)));
}

static void put_hex8(uint8_t v) {
    put_hex_nib(v >> 4);
    put_hex_nib(v);
}

static void put_hex32(uint32_t v) {
    con_puts("0x");
    for (int i = 28; i >= 0; i -= 4) {
        put_hex_nib(v >> i);
    }
}

static void put_dec(uint32_t v) {
    char buf[12];
    int i = 0;
    if (v == 0) {
        con_putc('0');
        return;
    }
    while (v > 0) {
        buf[i++] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    while (i > 0) {
        con_putc(buf[--i]);
    }
}

static void print_fault_info(const char *op, uint32_t addr) {
    con_puts("[FAULT] ");
    con_puts(op);
    con_puts(" @ ");
    put_hex32(addr);
    con_puts("  CFSR=");
    put_hex32(g_fault_cfsr);
    con_puts("  HFSR=");
    put_hex32(g_fault_hfsr);
    con_puts("  BFAR=");
    put_hex32(g_fault_bfar);
    con_putc('\n');
}

/* =============================================================================
 * Fault Handler & RAM Vector Table Relocation
 * ============================================================================= */
void mddr_fault_handler_c(uint32_t *frame, uint32_t exc_return) {
    uint32_t cfsr = SCB_CFSR;
    uint32_t hfsr = SCB_HFSR;
    uint32_t bfar = SCB_BFAR;

    /* Clear sticky fault status bits (write-1-to-clear) */
    SCB_CFSR = cfsr;
    SCB_HFSR = hfsr;

    if (g_probe_active) {
        g_fault_cfsr   = cfsr;
        g_fault_hfsr   = hfsr;
        g_fault_bfar   = bfar;
        g_fault_flag   = 1;
        g_probe_active = 0;
        frame[6]       = g_resume_pc & ~1UL;
        __asm__ volatile ("dsb 0xF\n\tisb 0xF" ::: "memory");
        return;
    }

    (void)exc_return;
    con_puts("\n*** UNEXPECTED FAULT ***\n");
    con_puts("  CFSR="); put_hex32(cfsr);
    con_puts("  HFSR="); put_hex32(hfsr);
    con_puts("  BFAR="); put_hex32(bfar);
    con_puts("\n  PC=");   put_hex32(frame[6]);
    con_puts("  LR=");   put_hex32(frame[5]);
    con_puts("\nHalting. Press SW1 (DEVRST_N) to reset.\n");
    while (1) {
        __asm__ volatile ("wfi");
    }
}

static void install_fault_vectors(void) {
    for (unsigned int i = 0; i < 98; i++) {
        g_ram_vectors[i] = g_pfnVectors[i];
    }
    g_ram_vectors[3] = (uint32_t)mddr_fault_trampoline; /* HardFault */
    g_ram_vectors[4] = (uint32_t)mddr_fault_trampoline; /* MemManage */
    g_ram_vectors[5] = (uint32_t)mddr_fault_trampoline; /* BusFault  */

    /* Enable MemManage & BusFault configurable exceptions */
    SCB_SHCSR |= (1UL << 17) | (1UL << 16);
    SCB_VTOR   = (uint32_t)g_ram_vectors;
    __asm__ volatile ("dsb 0xF\n\tisb 0xF" ::: "memory");
}

/* =============================================================================
 * Tiny String / Number Parsing Helpers
 * ============================================================================= */
static int str_eq(const char *a, const char *b) {
    while (*a && *b) {
        if (*a != *b) {
            return 0;
        }
        a++;
        b++;
    }
    return (*a == *b);
}

static int parse_u32(const char *s, uint32_t *out) {
    uint32_t val = 0;
    uint32_t base = 10;

    if (!s || !*s) {
        return -1;
    }
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
        if (!*s) {
            return -1;
        }
    }
    while (*s) {
        uint32_t d;
        if (*s >= '0' && *s <= '9') {
            d = (uint32_t)(*s - '0');
        } else if (base == 16 && *s >= 'a' && *s <= 'f') {
            d = (uint32_t)(*s - 'a' + 10);
        } else if (base == 16 && *s >= 'A' && *s <= 'F') {
            d = (uint32_t)(*s - 'A' + 10);
        } else {
            return -1;
        }
        val = val * base + d;
        s++;
    }
    *out = val;
    return 0;
}

static int tokenize(char *line, char *argv[], int max_args) {
    int argc = 0;
    char *p = line;
    while (*p && argc < max_args) {
        while (*p == ' ' || *p == '\t') {
            p++;
        }
        if (!*p) {
            break;
        }
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') {
            p++;
        }
        if (*p) {
            *p++ = '\0';
        }
    }
    return argc;
}

static void readline(char *buf, int maxlen) {
    int pos = 0;
    while (1) {
        int c = con_getc();
        if (c == '\r' || c == '\n') {
            con_putc('\n');
            buf[pos] = '\0';
            return;
        }
        if ((c == '\b' || c == 0x7F) && pos > 0) {
            pos--;
            con_puts("\b \b");
            continue;
        }
        if (c >= 0x20 && c < 0x7F && pos < maxlen - 1) {
            buf[pos++] = (char)c;
            con_putc((char)c);
        }
    }
}

/* =============================================================================
 * MDDR Operations
 * ============================================================================= */
static void print_bases(void) {
    con_puts("Current bases:\n");
    con_puts("  cfg_done  = "); put_hex32(g_cfg_done_addr);  con_putc('\n');
    con_puts("  init_done = "); put_hex32(g_init_done_addr); con_putc('\n');
    con_puts("  ddrc_base = "); put_hex32(g_ddrc_base);      con_puts(" ("); put_dec(ARRAY_LEN(mddr_ddrc_cfg)); con_puts(" regs)\n");
    con_puts("  phy_base  = "); put_hex32(g_phy_base);       con_puts(" ("); put_dec(ARRAY_LEN(mddr_phy_cfg));  con_puts(" regs)\n");
    con_puts("  fic_base  = "); put_hex32(g_fic_base);       con_puts(" ("); put_dec(ARRAY_LEN(mddr_fic_cfg));  con_puts(" regs)\n");
}

static int write_cfg_block(const char *name, uint32_t base, const uint16_t *src, unsigned int count) {
    con_puts("  Writing ");
    con_puts(name);
    con_puts(" (");
    put_dec(count);
    con_puts(" regs) @ ");
    put_hex32(base);
    con_puts(" ... ");

    for (unsigned int i = 0; i < count; i++) {
        uint32_t addr = base + (i * 4U);
        if (safe_write32(addr, (uint32_t)src[i]) != 0) {
            con_puts("FAILED at index ");
            put_dec(i);
            con_putc('\n');
            print_fault_info("write32", addr);
            return -1;
        }
    }
    con_puts("OK\n");
    return 0;
}

static void cmd_status(void) {
    uint32_t v = 0;
    print_bases();
    con_puts("CoreConfigP 32-bit reads:\n");
    for (uint32_t a = 0x40020000UL; a <= 0x40020014UL; a += 4U) {
        con_puts("  ");
        put_hex32(a);
        con_puts(": ");
        if (safe_read32(a, &v) == 0) {
            put_hex32(v);
            con_putc('\n');
        } else {
            con_puts("FAULT (CFSR=");
            put_hex32(g_fault_cfsr);
            con_puts(")\n");
        }
    }
}

static void cmd_init(int argc, char *argv[]) {
    int force = 0;
    uint32_t val = 0;

    if (argc >= 2 && str_eq(argv[1], "force")) {
        force = 1;
    } else if (argc >= 3) {
        if (parse_u32(argv[1], &g_phy_base) != 0 || parse_u32(argv[2], &g_fic_base) != 0) {
            con_puts("Usage: init [force | <phy_base> <fic_base> [force]]\n");
            return;
        }
        if (argc >= 4 && str_eq(argv[3], "force")) {
            force = 1;
        }
    }

    con_puts("MDDR init starting...\n");
    print_bases();

    con_puts("  Reading init_done @ ");
    put_hex32(g_init_done_addr);
    con_puts(" ... ");
    if (safe_read32(g_init_done_addr, &val) != 0) {
        con_putc('\n');
        print_fault_info("read32", g_init_done_addr);
        return;
    }
    put_hex32(val);
    con_putc('\n');

    if (!force && (val & 0x1UL)) {
        con_puts("INIT_DONE already asserted (use `init force` to re-run).\n");
        return;
    }

    if (write_cfg_block("DDRC", g_ddrc_base, mddr_ddrc_cfg, ARRAY_LEN(mddr_ddrc_cfg)) != 0) {
        return;
    }
    if (write_cfg_block("PHY", g_phy_base, mddr_phy_cfg, ARRAY_LEN(mddr_phy_cfg)) != 0) {
        return;
    }
    if (write_cfg_block("FIC", g_fic_base, mddr_fic_cfg, ARRAY_LEN(mddr_fic_cfg)) != 0) {
        return;
    }

    con_puts("  Releasing DDRC soft reset @ ");
    put_hex32(g_ddrc_base);
    con_puts(" = 1 ... ");
    if (safe_write32(g_ddrc_base, 0x1UL) != 0) {
        con_putc('\n');
        print_fault_info("write32", g_ddrc_base);
        return;
    }
    con_puts("OK\n");

    con_puts("  Asserting CONFIG_DONE @ ");
    put_hex32(g_cfg_done_addr);
    con_puts(" = 3 ... ");
    if (safe_write32(g_cfg_done_addr, 0x3UL) != 0) {
        con_putc('\n');
        print_fault_info("write32", g_cfg_done_addr);
        return;
    }
    con_puts("OK\n");

    con_puts("  Polling INIT_DONE @ ");
    put_hex32(g_init_done_addr);
    con_puts(" ... ");
    for (volatile uint32_t timeout = 2000000UL; timeout > 0; timeout--) {
        if (safe_read32(g_init_done_addr, &val) != 0) {
            con_putc('\n');
            print_fault_info("read32", g_init_done_addr);
            return;
        }
        if (val & 0x1UL) {
            con_puts("DONE! (value=");
            put_hex32(val);
            con_puts(")\n");
            return;
        }
    }
    con_puts("TIMEOUT! (last value=");
    put_hex32(val);
    con_puts(")\n");
}

static void cmd_setbase(int argc, char *argv[]) {
    if (argc != 6) {
        con_puts("Usage: setbase <cfg_done> <init_done> <ddrc> <phy> <fic>\n");
        return;
    }
    uint32_t a[5];
    for (int i = 0; i < 5; i++) {
        if (parse_u32(argv[i + 1], &a[i]) != 0) {
            con_puts("Invalid hex/dec value.\n");
            return;
        }
    }
    g_cfg_done_addr  = a[0];
    g_init_done_addr = a[1];
    g_ddrc_base      = a[2];
    g_phy_base       = a[3];
    g_fic_base       = a[4];
    print_bases();
}

static void cmd_probe(int argc, char *argv[]) {
    uint32_t start = 0x40020800UL;
    uint32_t end   = 0x40020D00UL;

    if (argc >= 2 && parse_u32(argv[1], &start) != 0) {
        con_puts("Usage: probe [start_addr] [end_addr]\n");
        return;
    }
    if (argc >= 3 && parse_u32(argv[2], &end) != 0) {
        con_puts("Usage: probe [start_addr] [end_addr]\n");
        return;
    }
    start &= ~3UL;
    end   &= ~3UL;
    if (end <= start) {
        con_puts("end_addr must be > start_addr.\n");
        return;
    }

    con_puts("Safe 32-bit read probe ");
    put_hex32(start);
    con_puts(" .. ");
    put_hex32(end - 4U);
    con_puts(":\n");

    uint32_t dummy = 0;
    int cur_ok = (safe_read32(start, &dummy) == 0);
    uint32_t run_start = start;

    for (uint32_t a = start + 4U; a < end; a += 4U) {
        int ok = (safe_read32(a, &dummy) == 0);
        if (ok != cur_ok) {
            con_puts("  ");
            put_hex32(run_start);
            con_puts(" .. ");
            put_hex32(a - 4U);
            con_puts(cur_ok ? "  OK\n" : "  FAULT\n");
            run_start = a;
            cur_ok = ok;
        }
    }
    con_puts("  ");
    put_hex32(run_start);
    con_puts(" .. ");
    put_hex32(end - 4U);
    con_puts(cur_ok ? "  OK\n" : "  FAULT\n");
}

static void cmd_mr(int argc, char *argv[]) {
    uint32_t addr = 0;
    uint32_t words = 16;

    if (argc < 2 || parse_u32(argv[1], &addr) != 0) {
        con_puts("Usage: mr <addr> [word_count]\n");
        return;
    }
    if (argc >= 3 && parse_u32(argv[2], &words) != 0) {
        con_puts("Invalid word_count.\n");
        return;
    }
    addr &= ~3UL;
    for (uint32_t i = 0; i < words; i++) {
        uint32_t a = addr + i * 4U;
        uint32_t v = 0;
        if ((i & 3U) == 0) {
            put_hex32(a);
            con_puts(": ");
        }
        if (safe_read32(a, &v) != 0) {
            con_putc('\n');
            print_fault_info("read32", a);
            return;
        }
        put_hex32(v);
        con_putc(((i & 3U) == 3U || i + 1 == words) ? '\n' : ' ');
    }
}

static void cmd_mw(int argc, char *argv[]) {
    uint32_t addr = 0, val = 0, words = 1;

    if (argc < 3 || parse_u32(argv[1], &addr) != 0 || parse_u32(argv[2], &val) != 0) {
        con_puts("Usage: mw <addr> <val32> [word_count]\n");
        return;
    }
    if (argc >= 4 && parse_u32(argv[3], &words) != 0) {
        con_puts("Invalid word_count.\n");
        return;
    }
    addr &= ~3UL;
    for (uint32_t i = 0; i < words; i++) {
        uint32_t a = addr + i * 4U;
        if (safe_write32(a, val) != 0) {
            print_fault_info("write32", a);
            return;
        }
    }
    con_puts("Wrote ");
    put_dec(words);
    con_puts(" word(s) = ");
    put_hex32(val);
    con_puts(" @ ");
    put_hex32(addr);
    con_putc('\n');
}

static void cmd_mb(int argc, char *argv[]) {
    uint32_t addr = 0, bytes = 32;

    if (argc < 2 || parse_u32(argv[1], &addr) != 0) {
        con_puts("Usage: mb <addr> [byte_count]\n");
        return;
    }
    if (argc >= 3 && parse_u32(argv[2], &bytes) != 0) {
        con_puts("Invalid byte_count.\n");
        return;
    }
    for (uint32_t i = 0; i < bytes; i++) {
        uint32_t a = addr + i;
        uint8_t b = 0;
        if ((i & 15U) == 0) {
            put_hex32(a);
            con_puts(": ");
        }
        if (safe_read8(a, &b) != 0) {
            con_putc('\n');
            print_fault_info("read8", a);
            return;
        }
        put_hex8(b);
        con_putc(((i & 15U) == 15U || i + 1 == bytes) ? '\n' : ' ');
    }
}

static void cmd_mwb(int argc, char *argv[]) {
    uint32_t addr = 0, val = 0;
    if (argc != 3 || parse_u32(argv[1], &addr) != 0 || parse_u32(argv[2], &val) != 0) {
        con_puts("Usage: mwb <addr> <byte_val>\n");
        return;
    }
    if (safe_write8(addr, (uint8_t)(val & 0xFFU)) != 0) {
        print_fault_info("write8", addr);
        return;
    }
    con_puts("Wrote 0x");
    put_hex8((uint8_t)(val & 0xFFU));
    con_puts(" @ ");
    put_hex32(addr);
    con_putc('\n');
}

static int verify_pattern(uint32_t addr, uint32_t words, uint32_t seed, int addr_xor, uint32_t *errs) {
    uint32_t local_errs = 0;
    for (uint32_t i = 0; i < words; i++) {
        uint32_t a = addr + i * 4U;
        uint32_t exp = addr_xor ? (a ^ seed) : seed;
        if (safe_write32(a, exp) != 0) {
            print_fault_info("write32", a);
            return -1;
        }
    }
    for (uint32_t i = 0; i < words; i++) {
        uint32_t a = addr + i * 4U;
        uint32_t exp = addr_xor ? (a ^ seed) : seed;
        uint32_t got = 0;
        if (safe_read32(a, &got) != 0) {
            print_fault_info("read32", a);
            return -1;
        }
        if (got != exp) {
            if (local_errs < 8) {
                con_puts("  ERR @ "); put_hex32(a);
                con_puts(" exp=");    put_hex32(exp);
                con_puts(" got=");    put_hex32(got);
                con_putc('\n');
            }
            local_errs++;
        }
    }
    *errs += local_errs;
    return 0;
}

static void cmd_mtest(int argc, char *argv[]) {
    uint32_t addr  = DDR2_BASE;
    uint32_t bytes = 0x10000UL;

    if (argc >= 2 && parse_u32(argv[1], &addr) != 0) {
        con_puts("Usage: mtest [addr] [size_bytes]\n");
        return;
    }
    if (argc >= 3 && parse_u32(argv[2], &bytes) != 0) {
        con_puts("Usage: mtest [addr] [size_bytes]\n");
        return;
    }
    addr  &= ~3UL;
    bytes &= ~3UL;
    if (bytes < 4U) {
        con_puts("size_bytes must be >= 4.\n");
        return;
    }

    uint32_t words = bytes / 4U;
    uint32_t errs = 0;

    con_puts("Testing "); put_hex32(addr);
    con_puts(" (");       put_dec(bytes);
    con_puts(" bytes)...\n");

    con_puts("  [1/4] Walking data bits (32-bit)... ");
    uint32_t bit_errs = 0;
    for (int b = 0; b < 32; b++) {
        uint32_t pat = (1UL << b);
        uint32_t got = 0;
        if (safe_write32(addr, pat) != 0) { con_putc('\n'); print_fault_info("write32", addr); return; }
        if (safe_read32(addr, &got) != 0) { con_putc('\n'); print_fault_info("read32", addr);  return; }
        if (got != pat) {
            if (bit_errs < 4) {
                con_puts("\n    bit "); put_dec((uint32_t)b);
                con_puts(" exp="); put_hex32(pat);
                con_puts(" got="); put_hex32(got);
            }
            bit_errs++;
        }
    }
    errs += bit_errs;
    con_puts(bit_errs ? "  FAIL\n" : "OK\n");

    con_puts("  [2/4] Byte-lane write/read... ");
    uint32_t byte_errs = 0;
    if (safe_write32(addr, 0x00000000UL) != 0) { con_putc('\n'); print_fault_info("write32", addr); return; }
    for (uint32_t i = 0; i < 4; i++) {
        if (safe_write8(addr + i, (uint8_t)(0x11U * (i + 1U))) != 0) {
            con_putc('\n'); print_fault_info("write8", addr + i); return;
        }
    }
    uint32_t got32 = 0;
    if (safe_read32(addr, &got32) != 0) { con_putc('\n'); print_fault_info("read32", addr); return; }
    if (got32 != 0x44332211UL) {
        con_puts("FAIL (exp=0x44332211 got="); put_hex32(got32); con_puts(")\n");
        byte_errs = 1;
    } else {
        con_puts("OK\n");
    }
    errs += byte_errs;

    con_puts("  [3/4] Pattern 0x55AA55AA / 0xAA55AA55...\n");
    if (verify_pattern(addr, words, 0x55AA55AAUL, 0, &errs) != 0) return;
    if (verify_pattern(addr, words, 0xAA55AA55UL, 0, &errs) != 0) return;

    con_puts("  [4/4] Address-as-data (addr ^ 0xA5A55A5A)...\n");
    if (verify_pattern(addr, words, 0xA5A55A5AUL, 1, &errs) != 0) return;

    con_puts("Memtest result: ");
    if (errs == 0) {
        con_puts("PASS (0 errors)\n");
    } else {
        con_puts("FAIL ("); put_dec(errs); con_puts(" errors)\n");
    }
}

static void cmd_help(void) {
    con_puts(
        "Commands:\n"
        "  help                               Show this menu\n"
        "  status                             Show bases & safely read CoreConfigP (0x40020000..14)\n"
        "  setbase <cfg> <init> <ddrc> <phy> <fic>  Override MDDR/CoreConfigP base addresses\n"
        "  probe [start] [end]                Safe 32-bit read scan (default 0x40020800 0x40020d00)\n"
        "  init [force | <phy> <fic> [force]] Write DDRC/PHY/FIC, release reset, poll INIT_DONE\n"
        "  mr <addr> [words]                  Safe 32-bit read dump (default 16 words)\n"
        "  mw <addr> <val32> [words]          Safe 32-bit write/fill\n"
        "  mb <addr> [bytes]                  Safe 8-bit read dump (default 32 bytes)\n"
        "  mwb <addr> <byte>                  Safe 8-bit write\n"
        "  mtest [addr] [bytes]               Run DDR2 test (default 0xa0000000 0x10000)\n"
        "  reboot                             Reset Cortex-M3 back to LiteX BIOS\n"
    );
}

int main(void) {
    char line[96];
    char *argv[8];

    /* Keep interrupts masked for deterministic polling and fault probing */
    __asm__ volatile ("cpsid i" ::: "memory");
#ifdef CSR_UART_EV_ENABLE_ADDR
    uart_ev_enable_write(0);
#endif
    install_fault_vectors();

    con_puts("\n==============================================\n");
    con_puts(" SmartFusion2 M2S025 MDDR & Memory Verify CLI \n");
    con_puts(" Running from main_ram @ ");
    put_hex32(MAIN_RAM_BASE);
    con_puts(" (DDR2 @ ");
    put_hex32(DDR2_BASE);
    con_puts(")\n");
    con_puts("==============================================\n");
    con_puts("Type `help` for commands. Suggested first step: `status` then `probe`.\n\n");

    while (1) {
        con_puts("mddr> ");
        readline(line, (int)sizeof(line));
        int argc = tokenize(line, argv, 8);
        if (argc == 0) {
            continue;
        }
        if (str_eq(argv[0], "help") || str_eq(argv[0], "?")) {
            cmd_help();
        } else if (str_eq(argv[0], "status")) {
            cmd_status();
        } else if (str_eq(argv[0], "setbase")) {
            cmd_setbase(argc, argv);
        } else if (str_eq(argv[0], "probe")) {
            cmd_probe(argc, argv);
        } else if (str_eq(argv[0], "init")) {
            cmd_init(argc, argv);
        } else if (str_eq(argv[0], "mr")) {
            cmd_mr(argc, argv);
        } else if (str_eq(argv[0], "mw")) {
            cmd_mw(argc, argv);
        } else if (str_eq(argv[0], "mb")) {
            cmd_mb(argc, argv);
        } else if (str_eq(argv[0], "mwb")) {
            cmd_mwb(argc, argv);
        } else if (str_eq(argv[0], "mtest")) {
            cmd_mtest(argc, argv);
        } else if (str_eq(argv[0], "reboot")) {
            con_puts("Rebooting...\n");
            for (volatile uint32_t d = 50000; d > 0; d--) {}
            SCB_AIRCR = 0x05FA0004UL;
            while (1) {}
        } else {
            con_puts("Unknown command. Type `help`.\n");
        }
    }
}
