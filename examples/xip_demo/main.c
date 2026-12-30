#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <generated/csr.h>
#include <generated/mem.h>
#include <generated/soc.h>
#include <system.h>
#include <irq.h>

static int boot_counter = 1;

static void print_help(void)
{
    printf("\nAvailable XIP demo commands:\n");
    printf("  help     - Show this menu\n");
    printf("  info     - Print XIP addresses and runtime counter\n");
    printf("  led      - Toggle user LEDs\n");
    printf("  reboot   - Reset Cortex-M3 via AIRCR\n");
}

static void toggle_leds(void)
{
#ifdef CSR_LEDS_OUT_ADDR
    static uint32_t pattern = 0x1;
    leds_out_write(pattern);
    printf("LED pattern set to 0x%lx\n", (unsigned long)pattern);
    pattern = (pattern << 1) & 0xF;
    if (pattern == 0)
        pattern = 0x1;
#else
    printf("No LED CSR present in this SoC build.\n");
#endif
}

static void reboot_cpu(void)
{
    printf("Rebooting Cortex-M3...\n");
    /* SCB->AIRCR: VECTKEY (0x05FA) | SYSRESETREQ (bit 2) */
    *(volatile uint32_t *)0xE000ED0C = (0x05FAUL << 16) | (1UL << 2);
    for (;;)
        ;
}

int main(void)
{
    char line[64];
    size_t idx = 0;

    irq_setmask(0);
    irq_setie(0);

    printf("\nSmartFusion2 XIP Demo (count=%d)\n", boot_counter++);
    printf("  main() @ %p | .data counter @ %p\n", (void *)main, (void *)&boot_counter);
#ifdef SPIFLASH_XIP_ADDRESS
    printf("  XIP base: 0x%08lx\n", (unsigned long)SPIFLASH_XIP_ADDRESS);
#endif
    print_help();

    for (;;) {
        printf("xip-demo> ");
        idx = 0;
        for (;;) {
            char ch = (char)getchar();
            if (ch == '\r' || ch == '\n') {
                putchar('\n');
                line[idx] = '\0';
                break;
            }
            if ((ch == '\b' || ch == 0x7F) && idx > 0) {
                idx--;
                printf("\b \b");
            } else if (idx + 1 < sizeof(line) && ch >= 0x20) {
                line[idx++] = ch;
                putchar(ch);
            }
        }

        if (strcmp(line, "help") == 0) {
            print_help();
        } else if (strcmp(line, "info") == 0) {
            printf("main()=%p, boot_counter=%d\n", (void *)main, boot_counter);
        } else if (strcmp(line, "led") == 0) {
            toggle_leds();
        } else if (strcmp(line, "reboot") == 0) {
            reboot_cpu();
        } else if (line[0] != '\0') {
            printf("Unknown command: %s\n", line);
        }
    }
}