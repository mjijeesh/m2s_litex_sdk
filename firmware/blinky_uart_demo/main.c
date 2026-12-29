/* =============================================================================
 * firmware/blinky_uart_demo/main.c — Pure LiteX FIC_0 Soft-Peripheral Demo
 *
 * Exercises LiteX soft UART (`115200` 8N1), `leds` (`LedChaser`), `timer0`,
 * and optional `buttons` (`GPIOIn`) over SmartFusion2 `FIC_0` (`0x30000000`)
 * with zero dependency on Microchip's hard MSS HAL drivers.
 * ============================================================================= */
#include <stdint.h>
#include <generated/soc.h>
#include <generated/csr.h>

/* Application-level Fabric IRQ callback invoked by `crt0.S` */
void isr(void) {}

static void lx_putc(char c) {
    while (uart_txfull_read()) {}
    uart_rxtx_write((uint32_t)(uint8_t)c);
}

static void lx_puts(const char *s) {
    while (*s) {
        if (*s == '\n') {
            lx_putc('\r');
        }
        lx_putc(*s++);
    }
}

static void lx_put_hex32(uint32_t v) {
    static const char hex[] = "0123456789ABCDEF";
    lx_puts("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        lx_putc(hex[(v >> shift) & 0xFU]);
    }
}

static int lx_getc_nonblock(void) {
    if (uart_rxempty_read()) {
        return -1;
    }
    int c = (int)(uart_rxtx_read() & 0xFFU);
    uart_ev_pending_write(uart_ev_pending_read());
    return c;
}

static void print_menu(void) {
    lx_puts("\n=== SmartFusion2 Cortex-M3 + LiteX FIC_0 Soft IP Demo (v1.00) ===\n");
    lx_puts("  [1] Cycle LiteX fabric LEDs (J16 / K16 / M16 / N16)\n");
    lx_puts("  [2] Read LiteX timer0 live counter over FIC_0\n");
    lx_puts("  [3] Read LiteX buttons (if built with --with-buttons)\n");
    lx_puts("  [h] Print this menu\n> ");
}

int main(void) {
    uart_ev_pending_write(uart_ev_pending_read());

#ifdef CSR_TIMER0_BASE
    timer0_en_write(0);
    timer0_load_write(0xFFFFFFFFUL);
    timer0_reload_write(0xFFFFFFFFUL);
    timer0_en_write(1);
#endif

    print_menu();

    uint32_t pattern = 0x1U;
    while (1) {
        int ch = lx_getc_nonblock();
        if (ch < 0) {
            continue;
        }
        lx_putc((char)ch);
        lx_putc('\n');

        switch (ch) {
            case '1':
#ifdef CSR_LEDS_BASE
                leds_out_write(pattern & 0xFU);
                lx_puts("LEDs CSR updated to ");
                lx_put_hex32(pattern & 0xFU);
                lx_puts("\n");
                pattern = ((pattern << 1) | (pattern >> 3)) & 0xFU;
#else
                lx_puts("CSR_LEDS_BASE not present in this gateware build.\n");
#endif
                break;

            case '2':
#ifdef CSR_TIMER0_BASE
                timer0_update_value_write(1);
                lx_puts("timer0_value = ");
                lx_put_hex32(timer0_value_read());
                lx_puts("\n");
#endif
                break;

            case '3':
#ifdef CSR_BUTTONS_BASE
                lx_puts("buttons_in = ");
                lx_put_hex32(buttons_in_read());
                lx_puts("\n");
#else
                lx_puts("Buttons CSR disabled; rebuild SoC with --with-buttons.\n");
#endif
                break;

            case 'h':
            case 'H':
                print_menu();
                continue;

            default:
                lx_puts("Unknown key. Press 'h' for help.\n");
                break;
        }
        lx_puts("> ");
    }
    return 0;
}
