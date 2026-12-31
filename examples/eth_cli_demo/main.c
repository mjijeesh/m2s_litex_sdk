/* =============================================================================
 * eth_cli_demo — SmartFusion2 M2S025 LiteEth + Waveshare DP83848 Diagnostic Suite
 * Runs from main_ram (0x20000000, 32 KiB) via LiteX serialboot.
 *
 * Verified Creative Board Pinout (M2S025-1VF256):
 *   RMII_CLK     = N14 (50 MHz REF_CLK input via CLKINT)
 *   RMII_CRS_DV  = M13
 *   RMII_RXD[0]  = L14,  RMII_RXD[1] = L13
 *   RMII_TX_EN   = L11
 *   RMII_TXD[0]  = L12,  RMII_TXD[1] = T6 (Arduino SCL)
 *   RMII_MDIO    = M15,  RMII_MDC    = N15
 *
 * Board-Side Verification Features:
 *   - diag / loopback : FIC_0 SRAM 8/32-bit check, MDIO dump, & DP83848 RMII loopback
 *   - phy / phyreset  : Detailed DP83848 status, ANLPAR link-partner & error counters
 *   - ip              : View or change board IP / Netmask / Gateway at runtime
 *   - arp <ip>        : Send ARP Who-Has request from board and display target MAC
 *   - ping <ip> [n]   : Send ICMP Echo Requests from board and measure RTT in ms
 *   - dhcp            : Full DHCPv4 client (DISCOVER -> OFFER -> REQUEST -> ACK)
 *   - udpsend         : Send UDP test packets from board (<ip> <port> <msg> [count])
 *   - rawtx [n]       : Transmit raw broadcast (0x88B5) + Gratuitous ARP frames
 *   - sniff [n]       : Decode incoming Layer-2 ARP / IPv4 (ICMP/UDP/TCP) frames
 *   - http [port]     : Live HTTP/1.1 Web Server + ICMP Ping responder + UDP:1234 echo
 * ============================================================================= */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <irq.h>
#include <generated/csr.h>
#include <generated/mem.h>
#include <generated/soc.h>

#include <libliteeth/udp.h>
#include <libliteeth/mdio.h>

#ifndef CSR_ETHMAC_BASE
#error "CSR_ETHMAC_BASE is not defined. Rebuild SoC with --with-ethernet first."
#endif

/* Fallback slot geometry if not emitted by generated/soc.h */
#ifndef ETHMAC_RX_SLOTS
#define ETHMAC_RX_SLOTS  2
#endif
#ifndef ETHMAC_TX_SLOTS
#define ETHMAC_TX_SLOTS  2
#endif
#ifndef ETHMAC_SLOT_SIZE
#define ETHMAC_SLOT_SIZE 0x800
#endif

#ifndef CONFIG_CLOCK_FREQUENCY
#define CONFIG_CLOCK_FREQUENCY 100000000UL
#endif

/* Cortex-M3 System Control Block & SysTick registers ----------------------- */
#define SCB_VTOR    (*(volatile uint32_t *)0xE000ED08UL) /* Vector Table Offset */
#define SCB_AIRCR   (*(volatile uint32_t *)0xE000ED0CUL) /* App Interrupt & Reset Control */
#define SYST_CSR    (*(volatile uint32_t *)0xE000E010UL) /* SysTick Control & Status */
#define SYST_RVR    (*(volatile uint32_t *)0xE000E014UL) /* SysTick Reload Value */
#define SYST_CVR    (*(volatile uint32_t *)0xE000E018UL) /* SysTick Current Value */

/* SmartFusion2 CoreConfigP INIT_DONE register (bit 0 = MDDR initialized) --- */
#define SF2_CORECONFIGP_INIT_DONE (*(volatile uint32_t *)0x40022004UL)

/* Vector table symbol defined in crt0.S (located at 0x20000000 in main_ram) */
extern uint32_t g_pfnVectors[];

/* Default MAC & IP synchronized with <generated/soc.h> (--eth-ip) ---------- */
#ifdef MACADDR1
static uint8_t g_mac[6] = {MACADDR1, MACADDR2, MACADDR3, MACADDR4, MACADDR5, MACADDR6};
#else
static uint8_t g_mac[6] = {0x10, 0xe2, 0xd5, 0x00, 0x00, 0x00};
#endif

#define MAKE_IP(a, b, c, d) \
    (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

#ifdef LOCALIP1
#define DEFAULT_LOCAL_IP MAKE_IP(LOCALIP1, LOCALIP2, LOCALIP3, LOCALIP4)
#define DEFAULT_GATEWAY  MAKE_IP(LOCALIP1, LOCALIP2, LOCALIP3, 1)
#else
#define DEFAULT_LOCAL_IP MAKE_IP(192, 168, 20, 74)
#define DEFAULT_GATEWAY  MAKE_IP(192, 168, 20, 1)
#endif

/* Active runtime network state (modifiable via `ip` or `dhcp` commands) ---- */
static uint32_t g_ip        = DEFAULT_LOCAL_IP;
static uint32_t g_netmask   = MAKE_IP(255, 255, 255, 0);
static uint32_t g_gateway   = DEFAULT_GATEWAY;
static uint16_t g_http_port = 80;
static int      g_phy_addr  = 1;

#define UDP_ECHO_PORT 1234

/* Runtime telemetry counters & 32-bit aligned CPU SRAM staging buffers ----- */
static uint32_t g_tx_frames    = 0;
static uint32_t g_rx_frames    = 0;
static uint32_t g_icmp_rx      = 0;
static uint32_t g_http_reqs    = 0;
static uint16_t g_ip_id        = 0x1000;
static int      g_sram_byte_ok = 1;

/* Staging unions allow clean byte-level packet assembly in CPU eSRAM and
 * fast 32-bit word transfers across the FIC_0 AHB-to-Wishbone bridge. */
static union {
    uint32_t w[384];
    uint8_t  b[1536];
} g_rx_buf, g_tx_buf;

/* Scratch buffer for single-MTU HTTP/1.1 response formatting */
static char g_http_body[1152];

/* Satisfy crt0.S FabricIrq_Handler symbol; all I/O uses deterministic polling */
void isr(void);
void isr(void) {
}

/* ============================================================================
 * Timing (Polled Cortex-M3 SysTick @ 1 ms + sub-ms microsecond interpolation)
 * ========================================================================== */
static uint32_t g_ms_ticks = 0;

/* Configure SysTick to count down every 1 ms without enabling interrupts. */
static void systick_init(void) {
    SYST_CSR = 0;
    SYST_RVR = (CONFIG_CLOCK_FREQUENCY / 1000UL) - 1UL;
    SYST_CVR = 0;
    SYST_CSR = 0x5UL; /* CLKSOURCE = CPU clock, TICKINT = 0, ENABLE = 1 */
}

/* Advance millisecond counter whenever SysTick COUNTFLAG (bit 16) sets. */
static uint32_t now_ms(void) {
    if (SYST_CSR & (1UL << 16)) {
        g_ms_ticks++;
    }
    return g_ms_ticks;
}

/* Interpolate microsecond timestamp from ms counter + current SysTick value
 * for accurate sub-millisecond ICMP ping RTT reporting. */
static uint32_t now_us(void) {
    uint32_t ms1 = now_ms();
    uint32_t cvr = SYST_CVR;
    uint32_t ms2 = now_ms();
    if (ms2 != ms1) {
        cvr = SYST_CVR;
        ms1 = ms2;
    }
    uint32_t reload = (CONFIG_CLOCK_FREQUENCY / 1000UL) - 1UL;
    uint32_t elapsed_cycles = reload - cvr;
    return (ms1 * 1000UL) + (elapsed_cycles / (CONFIG_CLOCK_FREQUENCY / 1000000UL));
}

static void delay_ms(uint32_t ms) {
    uint32_t start = now_ms();
    while ((now_ms() - start) < ms) {}
}

/* ============================================================================
 * Polled UART Console & Interactive Line Editor
 * ========================================================================== */
/* Check if a character is waiting in the LiteX UART RX FIFO (also ticks SysTick). */
static int con_kbhit(void) {
    (void)now_ms();
    return !uart_rxempty_read();
}

/* Blocking polled UART read: pops 1 byte and acknowledges RX pending bit. */
static int con_getc(void) {
    while (uart_rxempty_read()) {
        (void)now_ms();
    }
    int c = (int)(uart_rxtx_read() & 0xFFU);
    uart_ev_pending_write(1U << CSR_UART_EV_PENDING_RX_OFFSET);
    return c;
}

static void net_service_once(int verbose);

/* Read a command line with backspace editing and Ctrl+C abort support.
 * Polls LiteEth RX while idle so background LAN traffic never overflows the
 * 2-slot RX FIFO between commands. */
static int con_readline(char *buf, int maxlen) {
    int pos = 0;
    while (1) {
        while (!con_kbhit()) {
            net_service_once(0);
        }
        int c = con_getc();
        if (c == '\r' || c == '\n') {
            printf("\n");
            buf[pos] = '\0';
            return pos;
        }
        if (c == 0x08 || c == 0x7F) {
            if (pos > 0) {
                pos--;
                printf("\b \b");
                fflush(stdout);
            }
            continue;
        }
        if (c == 0x03) { /* Ctrl+C */
            printf("^C\n");
            buf[0] = '\0';
            return 0;
        }
        if (c >= 0x20 && c < 0x7F && pos < (maxlen - 1)) {
            buf[pos++] = (char)c;
            putchar(c);
            fflush(stdout);
        }
    }
}

/* Split a whitespace-delimited command line in place into argv[]. */
static int tokenize(char *line, char **argv, int max_args) {
    int argc = 0;
    char *p = line;
    while (*p && argc < max_args) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = '\0';
    }
    return argc;
}

/* ============================================================================
 * Big-Endian Network Byte-Order Helpers & RFC 1071 Checksum
 * ========================================================================== */
static inline uint16_t rd16be(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static inline uint32_t rd32be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static inline void wr16be(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFF);
}

static inline void wr32be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xFF);
    p[2] = (uint8_t)((v >> 8) & 0xFF);
    p[3] = (uint8_t)(v & 0xFF);
}

static void print_ip(uint32_t ip) {
    printf("%lu.%lu.%lu.%lu",
           (unsigned long)((ip >> 24) & 0xFF),
           (unsigned long)((ip >> 16) & 0xFF),
           (unsigned long)((ip >> 8)  & 0xFF),
           (unsigned long)(ip & 0xFF));
}

static void print_mac(const uint8_t *m) {
    printf("%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

/* Parse dotted-quad IPv4 string ("a.b.c.d") into host-order uint32_t. */
static int parse_ipv4(const char *s, uint32_t *out_ip) {
    uint32_t oct[4] = {0, 0, 0, 0};
    int idx = 0;
    int saw_digit = 0;
    for (const char *p = s; ; p++) {
        if (*p >= '0' && *p <= '9') {
            oct[idx] = oct[idx] * 10U + (uint32_t)(*p - '0');
            if (oct[idx] > 255U) return -1;
            saw_digit = 1;
        } else if (*p == '.' || *p == '\0') {
            if (!saw_digit) return -1;
            if (*p == '\0') {
                if (idx != 3) return -1;
                *out_ip = MAKE_IP(oct[0], oct[1], oct[2], oct[3]);
                return 0;
            }
            if (++idx > 3) return -1;
            saw_digit = 0;
        } else {
            return -1;
        }
    }
}

/* Standard 16-bit one's-complement Internet checksum (RFC 1071). */
static uint16_t inet_csum(const uint8_t *data, uint32_t len, uint32_t sum) {
    uint32_t i = 0;
    while (i + 1 < len) {
        sum += ((uint32_t)data[i] << 8) | data[i + 1];
        i += 2;
    }
    if (i < len) {
        sum += (uint32_t)data[i] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFUL) + (sum >> 16);
    }
    return (uint16_t)(~sum & 0xFFFFUL);
}

/* Compute IPv4 pseudo-header + Layer-4 (UDP/TCP) checksum. */
static uint16_t l4_pseudo_csum(uint32_t src_ip, uint32_t dst_ip, uint8_t proto,
                               const uint8_t *seg, uint16_t seg_len) {
    uint32_t sum = ((src_ip >> 16) & 0xFFFFUL) + (src_ip & 0xFFFFUL) +
                   ((dst_ip >> 16) & 0xFFFFUL) + (dst_ip & 0xFFFFUL) +
                   (uint32_t)proto + (uint32_t)seg_len;
    uint16_t c = inet_csum(seg, seg_len, sum);
    if (proto == 17 && c == 0) return 0xFFFFU; /* UDP uses 0xFFFF for zero checksum */
    return c;
}

/* ============================================================================
 * Low-Level LiteEthMAC Hardware Driver (32-bit Word-Aligned FIC_0 Transfers)
 * ========================================================================== */
/* Pulse ETHPHY CRG reset and clear any stale RX/TX event flags at boot. */
static void mac_hw_init(void) {
#ifdef CSR_ETHPHY_CRG_RESET_ADDR
    ethphy_crg_reset_write(1);
    delay_ms(2);
    ethphy_crg_reset_write(0);
    delay_ms(2);
#endif
#ifdef CSR_ETHMAC_SRAM_WRITER_EV_PENDING_ADDR
    while (ethmac_sram_writer_ev_pending_read()) {
        ethmac_sram_writer_ev_pending_write(1);
    }
#endif
#ifdef CSR_ETHMAC_SRAM_READER_EV_PENDING_ADDR
    ethmac_sram_reader_ev_pending_write(1);
#endif
}

/* Flush stale broadcast/multicast frames out of the 2-slot RX FIFO. */
static void eth_rx_drain(void) {
    for (int i = 0; i < (ETHMAC_RX_SLOTS * 2); i++) {
        if (!ethmac_sram_writer_ev_pending_read()) break;
        ethmac_sram_writer_ev_pending_write(1);
    }
}

static void read_mac_counters(uint32_t *ovf, uint32_t *crc, uint32_t *pre) {
    *ovf = ethmac_sram_writer_errors_read();
    *crc = ethmac_rx_datapath_crc_errors_read();
    *pre = ethmac_rx_datapath_preamble_errors_read();
}

static void print_mac_counters_delta(uint32_t ovf0, uint32_t crc0, uint32_t pre0) {
    uint32_t ovf1, crc1, pre1;
    read_mac_counters(&ovf1, &crc1, &pre1);
    printf("  [MAC] rx_ovf=%lu (+%lu) | crc_err=%lu (+%lu) | pre_err=%lu (+%lu)\n",
           (unsigned long)ovf1, (unsigned long)(ovf1 - ovf0),
           (unsigned long)crc1, (unsigned long)(crc1 - crc0),
           (unsigned long)pre1, (unsigned long)(pre1 - pre0));
}

/* Transmit g_tx_buf.b[0..len-1] via 32-bit aligned word writes to TX Slot 0.
 * LiteEthMAC automatically prepends the 8-byte preamble/SFD and appends FCS. */
static int eth_tx_send(uint32_t len) {
    if (len > sizeof(g_tx_buf.b)) return -1;
    if (len < 60U) {
        /* Pad to 60 bytes (minimum 64-byte Ethernet frame including 4-byte FCS) */
        memset(&g_tx_buf.b[len], 0, 60U - len);
        len = 60U;
    } else {
        uint32_t rem = len & 3U;
        if (rem) {
            for (uint32_t pad = rem; pad < 4U; pad++) {
                g_tx_buf.b[(len & ~3U) + pad] = 0;
            }
        }
    }

    /* Wait for hardware TX reader (timeout detects missing 50 MHz RMII_CLK) */
    uint32_t timeout = 1000000UL;
    while (!ethmac_sram_reader_ready_read() && --timeout) {}
    if (!timeout) {
        printf("  [MAC] TX reader not ready (check 50 MHz RMII_CLK on N14)\n");
        return -1;
    }

    volatile uint32_t *tx_sram =
        (volatile uint32_t *)(ETHMAC_BASE + (ETHMAC_RX_SLOTS * ETHMAC_SLOT_SIZE));
    uint32_t nwords = (len + 3U) >> 2;
    for (uint32_t i = 0; i < nwords; i++) {
        tx_sram[i] = g_tx_buf.w[i];
    }
    __asm__ volatile ("dsb 0xF" ::: "memory");

    ethmac_sram_reader_slot_write(0);
    ethmac_sram_reader_length_write(len);
    ethmac_sram_reader_start_write(1);
    g_tx_frames++;
    return 0;
}

/* Poll for 1 incoming RX frame; copies out via 32-bit reads and releases the
 * hardware RX slot immediately so subsequent replies never stall RX. */
static int eth_rx_poll(uint32_t *out_len) {
    if (!ethmac_sram_writer_ev_pending_read()) {
        return 0;
    }
    uint32_t slot = ethmac_sram_writer_slot_read();
    uint32_t len  = ethmac_sram_writer_length_read();
    if (slot >= ETHMAC_RX_SLOTS) slot = 0;
    if (len > sizeof(g_rx_buf.b)) len = sizeof(g_rx_buf.b);

    const volatile uint32_t *rx_sram =
        (const volatile uint32_t *)(ETHMAC_BASE + (slot * ETHMAC_SLOT_SIZE));
    uint32_t nwords = (len + 3U) >> 2;
    for (uint32_t i = 0; i < nwords; i++) {
        g_rx_buf.w[i] = rx_sram[i];
    }
    __asm__ volatile ("dsb 0xF" ::: "memory");

    /* Release RX slot immediately before processing or transmitting a reply */
    ethmac_sram_writer_ev_pending_write(1);
    g_rx_frames++;
    *out_len = len;
    return 1;
}

/* ============================================================================
 * ARP Cache, ARP Request/Reply, IPv4, ICMP, UDP
 * ========================================================================== */
#define ARP_CACHE_SIZE 4
static struct {
    uint32_t ip;
    uint8_t  mac[6];
    int      valid;
} g_arp_cache[ARP_CACHE_SIZE];
static int g_arp_victim = 0; /* Round-robin eviction index */

static void arp_cache_learn(uint32_t ip, const uint8_t *mac) {
    if (ip == 0 || ip == 0xFFFFFFFFUL || (mac[0] & 1)) return;
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (g_arp_cache[i].valid && g_arp_cache[i].ip == ip) {
            memcpy(g_arp_cache[i].mac, mac, 6);
            return;
        }
    }
    int idx = g_arp_victim;
    g_arp_victim = (g_arp_victim + 1) % ARP_CACHE_SIZE;
    g_arp_cache[idx].ip = ip;
    memcpy(g_arp_cache[idx].mac, mac, 6);
    g_arp_cache[idx].valid = 1;
}

static int arp_cache_lookup(uint32_t ip, uint8_t *out_mac) {
    if (ip == 0xFFFFFFFFUL) {
        memset(out_mac, 0xFF, 6);
        return 1;
    }
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (g_arp_cache[i].valid && g_arp_cache[i].ip == ip) {
            memcpy(out_mac, g_arp_cache[i].mac, 6);
            return 1;
        }
    }
    return 0;
}

/* Send an Ethernet/IPv4 ARP packet (oper=1 Request, oper=2 Reply). */
static int send_arp_packet(uint16_t oper, const uint8_t *dst_eth,
                           const uint8_t *tha, uint32_t tpa) {
    uint8_t *p = g_tx_buf.b;
    memcpy(&p[0], dst_eth, 6);
    memcpy(&p[6], g_mac, 6);
    wr16be(&p[12], 0x0806); /* EtherType: ARP */
    wr16be(&p[14], 0x0001); /* HTYPE: Ethernet */
    wr16be(&p[16], 0x0800); /* PTYPE: IPv4 */
    p[18] = 6;              /* HLEN */
    p[19] = 4;              /* PLEN */
    wr16be(&p[20], oper);
    memcpy(&p[22], g_mac, 6);
    wr32be(&p[28], g_ip);
    memcpy(&p[32], tha, 6);
    wr32be(&p[38], tpa);
    return eth_tx_send(42);
}

/* Populate 14-byte Ethernet header + 20-byte IPv4 header with valid checksum. */
static void write_eth_ipv4_hdr(uint8_t *p, const uint8_t *dst_mac,
                               uint32_t src_ip, uint32_t dst_ip,
                               uint8_t proto, uint16_t payload_len) {
    memcpy(&p[0], dst_mac, 6);
    memcpy(&p[6], g_mac, 6);
    wr16be(&p[12], 0x0800);

    uint8_t *ip = &p[14];
    uint16_t total_len = (uint16_t)(20U + payload_len);
    ip[0] = 0x45; /* IPv4, IHL = 5 words (20 bytes) */
    ip[1] = 0x00;
    wr16be(&ip[2], total_len);
    wr16be(&ip[4], ++g_ip_id);
    wr16be(&ip[6], 0x4000); /* Don't Fragment */
    ip[8] = 64;             /* TTL */
    ip[9] = proto;
    wr16be(&ip[10], 0x0000);
    wr32be(&ip[12], src_ip);
    wr32be(&ip[16], dst_ip);
    wr16be(&ip[10], inet_csum(ip, 20, 0));
}

/* Build and transmit a complete Ethernet/IPv4/UDP datagram. */
static int send_udp_frame(const uint8_t *dst_mac, uint32_t src_ip, uint32_t dst_ip,
                          uint16_t sport, uint16_t dport,
                          const uint8_t *payload, uint16_t payload_len) {
    if (14U + 20U + 8U + payload_len > sizeof(g_tx_buf.b)) return -1;
    uint8_t *p   = g_tx_buf.b;
    uint8_t *udp = &p[34];
    uint16_t ulen = (uint16_t)(8U + payload_len);

    write_eth_ipv4_hdr(p, dst_mac, src_ip, dst_ip, 17, ulen);
    wr16be(&udp[0], sport);
    wr16be(&udp[2], dport);
    wr16be(&udp[4], ulen);
    wr16be(&udp[6], 0x0000);
    if (payload_len > 0 && payload != &udp[8]) {
        memcpy(&udp[8], payload, payload_len);
    }
    wr16be(&udp[6], l4_pseudo_csum(src_ip, dst_ip, 17, udp, ulen));
    return eth_tx_send(34U + ulen);
}

/* ============================================================================
 * Minimal Single-MTU TCP + HTTP/1.1 Web Server (Port 80 by default)
 * ========================================================================== */
#define TCP_SLOTS 4
static struct {
    uint32_t ip;
    uint16_t port;
    uint32_t resp_seq;
    uint16_t resp_len;
    int      answered;
    int      used;
} g_tcp_slots[TCP_SLOTS];
static int g_tcp_next_slot = 0;

static int send_tcp_segment(const uint8_t *dst_mac, uint32_t dst_ip,
                            uint16_t sport, uint16_t dport,
                            uint32_t seq, uint32_t ack, uint8_t flags,
                            int include_mss, const uint8_t *data, uint16_t dlen) {
    uint8_t hdr_len = include_mss ? 24U : 20U;
    uint16_t seg_len = (uint16_t)(hdr_len + dlen);
    if (34U + seg_len > sizeof(g_tx_buf.b)) return -1;

    uint8_t *p   = g_tx_buf.b;
    uint8_t *tcp = &p[34];
    write_eth_ipv4_hdr(p, dst_mac, g_ip, dst_ip, 6, seg_len);

    wr16be(&tcp[0], sport);
    wr16be(&tcp[2], dport);
    wr32be(&tcp[4], seq);
    wr32be(&tcp[8], ack);
    tcp[12] = (uint8_t)((hdr_len / 4U) << 4);
    tcp[13] = flags;
    wr16be(&tcp[14], 1460U); /* Receive window */
    wr16be(&tcp[16], 0x0000);
    wr16be(&tcp[18], 0x0000);
    if (include_mss) {
        tcp[20] = 2; tcp[21] = 4; wr16be(&tcp[22], 1460U);
    }
    if (dlen > 0) {
        memcpy(&tcp[hdr_len], data, dlen);
    }
    wr16be(&tcp[16], l4_pseudo_csum(g_ip, dst_ip, 6, tcp, seg_len));
    return eth_tx_send(34U + seg_len);
}

/* Quick non-destructive DDR2 R/W check (only if CoreConfigP INIT_DONE == 1). */
static const char *quick_ddr2_status(void) {
#ifdef DDR2_BASE
    if ((SF2_CORECONFIGP_INIT_DONE & 1UL) == 0) {
        return "NOT_INITIALIZED (INIT_DONE=0)";
    }
    volatile uint32_t *ddr = (volatile uint32_t *)(DDR2_BASE + 0x1000UL);
    uint32_t saved = ddr[0];
    ddr[0] = 0x55AAAA55UL;
    __asm__ volatile ("dsb 0xF" ::: "memory");
    uint32_t rb = ddr[0];
    ddr[0] = saved;
    return (rb == 0x55AAAA55UL) ? "READY & R/W VERIFIED (64 MiB @ 0xA0000000)"
                                : "R/W MISMATCH";
#else
    return "DISABLED";
#endif
}

/* Format HTTP/1.1 response for `/`, `/ddr`, `/tx`, `/json`, and `/favicon.ico`. */
static uint16_t build_http_response(const char *req, uint16_t req_len, int *trigger_raw_tx) {
    *trigger_raw_tx = 0;

    if (req_len >= 16 && memcmp(req, "GET /favicon.ico", 16) == 0) {
        int n = snprintf(g_http_body, sizeof(g_http_body),
            "HTTP/1.1 204 No Content\r\n"
            "Connection: close\r\n"
            "Content-Length: 0\r\n\r\n");
        return (n > 0) ? (uint16_t)n : 0;
    }

    uint16_t bmsr = 0, physts = 0, rbr = 0;
#ifdef CSR_ETHPHY_MDIO_W_ADDR
    (void)mdio_read(g_phy_addr, 1);
    bmsr   = mdio_read(g_phy_addr, 1);
    physts = mdio_read(g_phy_addr, 16);
    rbr    = mdio_read(g_phy_addr, 23);
#endif
    int mddr_up = (SF2_CORECONFIGP_INIT_DONE & 1UL) ? 1 : 0;

    if (req_len >= 9 && memcmp(req, "GET /json", 9) == 0) {
        char json[384];
        int jlen = snprintf(json, sizeof(json),
            "{\"soc\":\"SmartFusion2-M2S025\",\"ip\":\"%lu.%lu.%lu.%lu\","
            "\"rx_frames\":%lu,\"tx_frames\":%lu,\"icmp_pings\":%lu,\"http_reqs\":%lu,"
            "\"bmsr\":\"0x%04x\",\"physts\":\"0x%04x\",\"rbr\":\"0x%04x\","
            "\"mddr_init_done\":%d,\"uptime_ms\":%lu}\n",
            (unsigned long)((g_ip >> 24) & 0xFF), (unsigned long)((g_ip >> 16) & 0xFF),
            (unsigned long)((g_ip >> 8) & 0xFF),  (unsigned long)(g_ip & 0xFF),
            (unsigned long)g_rx_frames, (unsigned long)g_tx_frames,
            (unsigned long)g_icmp_rx,   (unsigned long)g_http_reqs,
            bmsr, physts, rbr, mddr_up, (unsigned long)now_ms());
        if (jlen < 0) jlen = 0;
        int n = snprintf(g_http_body, sizeof(g_http_body),
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: application/json\r\n"
            "Connection: close\r\n"
            "Content-Length: %d\r\n\r\n%s", jlen, json);
        return (n > 0) ? (uint16_t)n : 0;
    }

    const char *note = "Live telemetry OK";
    if (req_len >= 7 && memcmp(req, "GET /tx", 7) == 0) {
        *trigger_raw_tx = 1;
        note = "Triggered 0x88B5 test broadcast frame!";
    } else if (req_len >= 8 && memcmp(req, "GET /ddr", 8) == 0) {
        note = quick_ddr2_status();
    }

    /* Compact single-MTU HTML dashboard */
    char html[820];
    int hlen = snprintf(html, sizeof(html),
        "<!doctype html><html><head><meta charset='utf-8'>"
        "<title>SF2 LiteX LiteEth</title>"
        "<style>body{font-family:monospace;max-width:640px;margin:24px auto;padding:0 12px}"
        "table{border-collapse:collapse;width:100%%}td,th{border:1px solid #999;padding:6px}"
        "a.btn{display:inline-block;margin:8px 8px 0 0;padding:6px 10px;background:#222;color:#fff;text-decoration:none}</style>"
        "</head><body><h2>SmartFusion2 M2S025 LiteEth Server</h2>"
        "<p><b>Action:</b> %s</p><table>"
        "<tr><td>IP / MAC</td><td>%lu.%lu.%lu.%lu / %02x:%02x:%02x:%02x:%02x:%02x</td></tr>"
        "<tr><td>DP83848 PHY</td><td>%s %s (BMSR=0x%04x PHYSTS=0x%04x RBR=0x%04x)</td></tr>"
        "<tr><td>Packet Counters</td><td>RX=%lu | TX=%lu | Ping=%lu | HTTP=%lu</td></tr>"
        "<tr><td>MDDR / Uptime</td><td>INIT_DONE=%d | %lu s</td></tr></table>"
        "<p><a class='btn' href='/'>Refresh</a><a class='btn' href='/ddr'>Verify DDR2</a>"
        "<a class='btn' href='/tx'>Send Raw TX</a><a class='btn' href='/json'>JSON</a></p>"
        "</body></html>\n",
        note,
        (unsigned long)((g_ip >> 24) & 0xFF), (unsigned long)((g_ip >> 16) & 0xFF),
        (unsigned long)((g_ip >> 8) & 0xFF),  (unsigned long)(g_ip & 0xFF),
        g_mac[0], g_mac[1], g_mac[2], g_mac[3], g_mac[4], g_mac[5],
        (physts & 2) ? "10M" : "100M", (physts & 4) ? "FULL" : "HALF",
        bmsr, physts, rbr,
        (unsigned long)g_rx_frames, (unsigned long)g_tx_frames,
        (unsigned long)g_icmp_rx,   (unsigned long)g_http_reqs,
        mddr_up, (unsigned long)(now_ms() / 1000UL));
    if (hlen < 0) hlen = 0;
    if (hlen >= (int)sizeof(html)) hlen = (int)sizeof(html) - 1;

    int n = snprintf(g_http_body, sizeof(g_http_body),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Connection: close\r\n"
        "Content-Length: %d\r\n\r\n%s", hlen, html);
    if (n < 0) return 0;
    if (n >= (int)sizeof(g_http_body)) n = (int)sizeof(g_http_body) - 1;
    return (uint16_t)n;
}

static void handle_tcp_http(const uint8_t *src_mac, uint32_t src_ip,
                            const uint8_t *tcp, uint16_t tcp_len, int verbose) {
    if (tcp_len < 20U) return;
    uint16_t sport = rd16be(&tcp[0]);
    uint16_t dport = rd16be(&tcp[2]);
    if (dport != g_http_port) return;

    uint32_t seq   = rd32be(&tcp[4]);
    uint32_t ack   = rd32be(&tcp[8]);
    uint8_t  doff  = (uint8_t)((tcp[12] >> 4) * 4U);
    uint8_t  flags = tcp[13];
    if (doff < 20U || doff > tcp_len) return;
    uint16_t plen  = (uint16_t)(tcp_len - doff);
    const uint8_t *payload = &tcp[doff];

    if (flags & 0x04U) { /* RST */
        for (int i = 0; i < TCP_SLOTS; i++) {
            if (g_tcp_slots[i].used && g_tcp_slots[i].ip == src_ip && g_tcp_slots[i].port == sport) {
                g_tcp_slots[i].used = 0;
            }
        }
        return;
    }

    if ((flags & 0x02U) && !(flags & 0x10U)) { /* SYN -> reply SYN|ACK */
        uint32_t isn = 0x53463200UL + (now_ms() * 17UL) + sport;
        int idx = g_tcp_next_slot;
        g_tcp_next_slot = (g_tcp_next_slot + 1) % TCP_SLOTS;
        g_tcp_slots[idx].ip       = src_ip;
        g_tcp_slots[idx].port     = sport;
        g_tcp_slots[idx].resp_seq = isn + 1UL;
        g_tcp_slots[idx].resp_len = 0;
        g_tcp_slots[idx].answered = 0;
        g_tcp_slots[idx].used     = 1;

        send_tcp_segment(src_mac, src_ip, dport, sport, isn, seq + 1UL, 0x12U, 1, NULL, 0);
        return;
    }

    if (plen > 0) {
        int slot_idx = -1;
        for (int i = 0; i < TCP_SLOTS; i++) {
            if (g_tcp_slots[i].used && g_tcp_slots[i].ip == src_ip && g_tcp_slots[i].port == sport) {
                slot_idx = i;
                break;
            }
        }

        if (slot_idx >= 0 && g_tcp_slots[slot_idx].answered &&
            ack != g_tcp_slots[slot_idx].resp_seq) {
            send_tcp_segment(src_mac, src_ip, dport, sport, ack, seq + plen, 0x10U, 0, NULL, 0);
            return;
        }

        if (slot_idx < 0 || !g_tcp_slots[slot_idx].answered) {
            g_http_reqs++;
            if (verbose) {
                printf("  [HTTP] ");
                for (uint16_t i = 0; i < plen && i < 40; i++) {
                    if (payload[i] == '\r' || payload[i] == '\n') break;
                    putchar(payload[i]);
                }
                printf(" from ");
                print_ip(src_ip);
                printf(":%u\n", sport);
            }
        }

        int trigger_tx = 0;
        uint16_t rlen = build_http_response((const char *)payload, plen, &trigger_tx);
        uint32_t out_seq = (slot_idx >= 0) ? g_tcp_slots[slot_idx].resp_seq : ack;

        /* Send single-packet HTTP response with PSH | ACK | FIN (0x19) */
        send_tcp_segment(src_mac, src_ip, dport, sport,
                         out_seq, seq + plen + ((flags & 0x01U) ? 1UL : 0UL),
                         0x19U, 0, (const uint8_t *)g_http_body, rlen);

        if (slot_idx >= 0) {
            g_tcp_slots[slot_idx].answered = 1;
            g_tcp_slots[slot_idx].resp_len = rlen;
        }
        if (trigger_tx) {
            static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
            memcpy(&g_tx_buf.b[0], bcast, 6);
            memcpy(&g_tx_buf.b[6], g_mac, 6);
            wr16be(&g_tx_buf.b[12], 0x88B5);
            const char *m = "SF2-HTTP-TRIGGERED-RAW-TX";
            memset(&g_tx_buf.b[14], 0, 46);
            memcpy(&g_tx_buf.b[14], m, strlen(m));
            eth_tx_send(60);
        }
        return;
    }

    if (flags & 0x01U) { /* Client FIN */
        send_tcp_segment(src_mac, src_ip, dport, sport, ack, seq + 1UL, 0x10U, 0, NULL, 0);
    }
}

/* ============================================================================
 * Unified Packet Dispatcher (Handles ARP, ICMP Ping, UDP, DHCP, HTTP/TCP)
 * ========================================================================== */
static struct {
    int      waiting_icmp;
    uint16_t icmp_id;
    uint16_t icmp_seq;
    int      got_icmp;
    uint32_t icmp_src;
    uint8_t  icmp_ttl;
    uint16_t icmp_bytes;

    int      waiting_udp;
    uint16_t udp_port;
    int      got_udp;
    uint32_t udp_src_ip;
    uint16_t udp_src_port;
    uint16_t udp_len;
    uint8_t  udp_preview[64];
} g_wait;

static void net_process_rx(uint32_t len, int verbose) {
    if (len < 14U) return;
    const uint8_t *p = g_rx_buf.b;
    uint16_t ethertype = rd16be(&p[12]);

    /* Accept unicast frames addressed to g_mac or Layer-2 broadcast frames */
    int is_bcast = (p[0] == 0xFF && p[1] == 0xFF && p[2] == 0xFF &&
                    p[3] == 0xFF && p[4] == 0xFF && p[5] == 0xFF);
    int is_my_mac = (memcmp(&p[0], g_mac, 6) == 0);
    if (!is_bcast && !is_my_mac) return;

    /* 1. ARP (0x0806) ------------------------------------------------------ */
    if (ethertype == 0x0806) {
        if (len < 42U) return;
        if (rd16be(&p[14]) != 1U || rd16be(&p[16]) != 0x0800U) return;
        uint16_t oper = rd16be(&p[20]);
        const uint8_t *sha = &p[22];
        uint32_t spa = rd32be(&p[28]);
        uint32_t tpa = rd32be(&p[38]);

        arp_cache_learn(spa, sha);
        if (oper == 1U && g_ip != 0 && tpa == g_ip) {
            send_arp_packet(2U, sha, sha, spa);
            if (verbose) {
                printf("  [ARP] Replied to Who-Has from ");
                print_ip(spa);
                printf(" (");
                print_mac(sha);
                printf(")\n");
            }
        }
        return;
    }

    /* 2. IPv4 (0x0800) ----------------------------------------------------- */
    if (ethertype != 0x0800 || len < 34U) return;
    const uint8_t *ip = &p[14];
    if ((ip[0] >> 4) != 4U) return;
    uint8_t ihl = (uint8_t)((ip[0] & 0x0FU) * 4U);
    if (ihl < 20U || (14U + ihl) > len) return;

    uint16_t ip_tlen = rd16be(&ip[2]);
    if (ip_tlen < ihl) return;
    if ((14U + ip_tlen) > len) ip_tlen = (uint16_t)(len - 14U);
    if (inet_csum(ip, ihl, 0) != 0) return;

    uint32_t src_ip = rd32be(&ip[12]);
    uint32_t dst_ip = rd32be(&ip[16]);
    uint8_t  proto  = ip[9];

    if (g_ip != 0 && ((src_ip & g_netmask) == (g_ip & g_netmask))) {
        arp_cache_learn(src_ip, &p[6]);
    }
    if (dst_ip != 0xFFFFFFFFUL && g_ip != 0 && dst_ip != g_ip) {
        return;
    }

    const uint8_t *l4 = &ip[ihl];
    uint16_t l4_len   = (uint16_t)(ip_tlen - ihl);

    /* 2a. ICMP (proto == 1) ------------------------------------------------ */
    if (proto == 1U && l4_len >= 8U) {
        uint8_t type = l4[0];
        uint8_t code = l4[1];
        if (type == 8U && code == 0U && g_ip != 0) {
            g_icmp_rx++;
            if (34U + l4_len <= sizeof(g_tx_buf.b)) {
                write_eth_ipv4_hdr(g_tx_buf.b, &p[6], g_ip, src_ip, 1U, l4_len);
                uint8_t *icmp_out = &g_tx_buf.b[34];
                memcpy(icmp_out, l4, l4_len);
                icmp_out[0] = 0U; /* Echo Reply */
                icmp_out[1] = 0U;
                wr16be(&icmp_out[2], 0x0000);
                wr16be(&icmp_out[2], inet_csum(icmp_out, l4_len, 0));
                eth_tx_send(34U + l4_len);
                if (verbose) {
                    printf("  [ICMP] Echo Reply sent to ");
                    print_ip(src_ip);
                    printf(" (seq=%u, %u bytes)\n", rd16be(&l4[6]), l4_len);
                }
            }
        } else if (type == 0U && code == 0U && g_wait.waiting_icmp) {
            if (rd16be(&l4[4]) == g_wait.icmp_id && rd16be(&l4[6]) == g_wait.icmp_seq) {
                g_wait.got_icmp   = 1;
                g_wait.icmp_src   = src_ip;
                g_wait.icmp_ttl   = ip[8];
                g_wait.icmp_bytes = l4_len;
            }
        }
        return;
    }

    /* 2b. UDP (proto == 17) ------------------------------------------------ */
    if (proto == 17U && l4_len >= 8U) {
        uint16_t sport = rd16be(&l4[0]);
        uint16_t dport = rd16be(&l4[2]);
        uint16_t ulen  = rd16be(&l4[4]);
        if (ulen < 8U || ulen > l4_len) ulen = l4_len;
        uint16_t dlen  = (uint16_t)(ulen - 8U);
        const uint8_t *udata = &l4[8];

        if (dport == UDP_ECHO_PORT && g_ip != 0) {
            send_udp_frame(&p[6], g_ip, src_ip, UDP_ECHO_PORT, sport, udata, dlen);
            if (verbose) {
                printf("  [UDP] Echoed %u bytes back to ", dlen);
                print_ip(src_ip);
                printf(":%u\n", sport);
            }
        }
        if (g_wait.waiting_udp && dport == g_wait.udp_port) {
            g_wait.got_udp      = 1;
            g_wait.udp_src_ip   = src_ip;
            g_wait.udp_src_port = sport;
            g_wait.udp_len      = dlen;
            uint16_t cpy = (dlen < (sizeof(g_wait.udp_preview) - 1))
                         ? dlen : (uint16_t)(sizeof(g_wait.udp_preview) - 1);
            memcpy(g_wait.udp_preview, udata, cpy);
            g_wait.udp_preview[cpy] = '\0';
        }
        return;
    }

    /* 2c. TCP (proto == 6) -> HTTP Web Server ------------------------------ */
    if (proto == 6U && g_ip != 0) {
        handle_tcp_http(&p[6], src_ip, l4, l4_len, verbose);
    }
}

static void net_service_once(int verbose) {
    uint32_t len = 0;
    if (eth_rx_poll(&len)) {
        net_process_rx(len, verbose);
    }
}

/* Resolve next-hop MAC via ARP (routes off-subnet traffic via g_gateway). -- */
static int resolve_next_hop_mac(uint32_t dst_ip, uint8_t *out_mac, uint32_t timeout_ms) {
    if (dst_ip == 0xFFFFFFFFUL) {
        memset(out_mac, 0xFF, 6);
        return 0;
    }
    uint32_t nexthop = dst_ip;
    if (g_ip != 0 && ((dst_ip & g_netmask) != (g_ip & g_netmask))) {
        if (g_gateway == 0) {
            printf("  [ARP] Off-subnet target and gateway is 0.0.0.0!\n");
            return -1;
        }
        nexthop = g_gateway;
    }
    if (arp_cache_lookup(nexthop, out_mac)) {
        return 0;
    }

    static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    static const uint8_t zero[6]  = {0, 0, 0, 0, 0, 0};

    eth_rx_drain();
    uint32_t start = now_ms();
    uint32_t last_send = start - 500UL;
    while ((now_ms() - start) < timeout_ms) {
        if ((now_ms() - last_send) >= 350UL) {
            send_arp_packet(1U, bcast, zero, nexthop);
            last_send = now_ms();
        }
        net_service_once(0);
        if (arp_cache_lookup(nexthop, out_mac)) {
            return 0;
        }
    }
    return -1;
}

/* ============================================================================
 * Board-Side Commands: PHY, Self-Diagnostics, Loopback, ARP, Ping, DHCP, HTTP
 * ========================================================================== */
static int find_dp83848_phy(void) {
#ifdef CSR_ETHPHY_MDIO_W_ADDR
    for (int addr = 0; addr < 32; addr++) {
        uint16_t id1 = mdio_read(addr, 2);
        if (id1 != 0xFFFF && id1 != 0x0000) {
            g_phy_addr = addr;
            return addr;
        }
    }
#endif
    return -1;
}

/* Configure DP83848 RBR (0x17) for RMII Rev 1.2 + maximum 14-bit RX elasticity
 * buffer tolerance (ELAST_BUF[1:0] = 00 -> 0x0020; power-on default 0x0021 is
 * only 2-bit tolerance) and clear any latched RX_OVF_STS / RX_UNF_STS bits. */
static void phy_configure_rmii(void) {
#ifdef CSR_ETHPHY_MDIO_W_ADDR
    int addr = find_dp83848_phy();
    if (addr < 0) return;
    uint16_t rbr = mdio_read(addr, 23);
    uint16_t target = (uint16_t)((rbr & ~0x001FU) | 0x0020U);
    mdio_write(addr, 23, target);
    (void)mdio_read(addr, 23); /* Clear latched overflow/underflow status bits */
#endif
}

static void cmd_phy(void) {
#ifdef CSR_ETHPHY_MDIO_W_ADDR
    int addr = find_dp83848_phy();
    if (addr < 0) {
        printf("No PHY responded on MDIO (N15=MDC, M15=MDIO)!\n");
        return;
    }
    uint16_t id1    = mdio_read(addr, 2);
    uint16_t id2    = mdio_read(addr, 3);
    (void)mdio_read(addr, 1); /* Clear latching-low BMSR link bit */
    uint16_t bmcr   = mdio_read(addr, 0);
    uint16_t bmsr   = mdio_read(addr, 1);
    uint16_t anar   = mdio_read(addr, 4);
    uint16_t anlpar = mdio_read(addr, 5);
    uint16_t physts = mdio_read(addr, 16);
    uint16_t fcscr  = mdio_read(addr, 20);
    uint16_t recr   = mdio_read(addr, 21);
    uint16_t rbr    = mdio_read(addr, 23);

    printf("DP83848 PHY @ MDIO addr %d (ID=0x%04x:0x%04x):\n", addr, id1, id2);
    printf("  BMCR   (0x00) = 0x%04x [AutoNeg=%s, Loopback=%s]\n",
           bmcr, (bmcr & (1 << 12)) ? "ON" : "OFF", (bmcr & (1 << 14)) ? "ON" : "OFF");
    printf("  BMSR   (0x01) = 0x%04x [Link=%s, AutoNegDone=%s]\n",
           bmsr, (bmsr & (1 << 2)) ? "UP" : "DOWN", (bmsr & (1 << 5)) ? "YES" : "NO");
    printf("  ANAR   (0x04) = 0x%04x | ANLPAR (0x05) = 0x%04x %s\n",
           anar, anlpar,
           (anlpar != 0) ? "(Link partner detected!)" : "(No link partner pulses seen)");
    printf("  PHYSTS (0x10) = 0x%04x [Link=%s, Speed=%s, Duplex=%s, Descrambler=%s]\n",
           physts,
           (physts & (1 << 0))  ? "UP"     : "DOWN",
           (physts & (1 << 1))  ? "10M"    : "100M",
           (physts & (1 << 2))  ? "FULL"   : "HALF",
           (physts & (1 << 11)) ? "LOCKED" : "NO");
    printf("  RBR    (0x17) = 0x%04x [RMII_MODE=%s]\n",
           rbr, (rbr & (1 << 5)) ? "ENABLED" : "MII (CHECK JUMPER!)");
    printf("  Errors        : FCSCR (0x14)=%u | RECR (0x15)=%u\n",
           (unsigned)(fcscr & 0xFFU), (unsigned)(recr & 0xFFU));
#else
    printf("MDIO CSRs not synthesized in gateware.\n");
#endif
}

static void cmd_phy_reset(void) {
#ifdef CSR_ETHPHY_MDIO_W_ADDR
    int addr = find_dp83848_phy();
    if (addr < 0) {
        printf("No PHY detected on MDIO.\n");
        return;
    }
    printf("Resetting DP83848 via BMCR (addr=%d)...\n", addr);
    mdio_write(addr, 0, 0x8000);
    uint32_t t0 = now_ms();
    while ((mdio_read(addr, 0) & 0x8000) && (now_ms() - t0) < 500UL) {}
    phy_configure_rmii();        /* Restore RMII Rev 1.2 + max 14-bit elasticity buffer */
    mdio_write(addr, 0, 0x1200); /* Enable & restart Auto-Negotiation */
    printf("Waiting up to 3.5 s for RJ45 link...\n");
    t0 = now_ms();
    while ((now_ms() - t0) < 3500UL) {
        (void)mdio_read(addr, 1);
        uint16_t bmsr = mdio_read(addr, 1);
        if ((bmsr & (1 << 2)) && (bmsr & (1 << 5))) {
            printf("RJ45 Link UP after %lu ms!\n", (unsigned long)(now_ms() - t0));
            cmd_phy();
            return;
        }
        delay_ms(50);
    }
    printf("Link wait timed out (cable unplugged or link partner down).\n");
    cmd_phy();
#endif
}

/* Test 1: FIC_0 Wishbone ETHMAC TX SRAM 32-bit vs 8-bit R/W verification. */
static int test_ethmac_sram(void) {
    volatile uint32_t *wptr =
        (volatile uint32_t *)(ETHMAC_BASE + (ETHMAC_RX_SLOTS * ETHMAC_SLOT_SIZE));
    volatile uint8_t *bptr = (volatile uint8_t *)wptr;

    wptr[0] = 0xDEADBEEFUL;
    wptr[1] = 0x12345678UL;
    __asm__ volatile ("dsb 0xF" ::: "memory");
    int word_ok = (wptr[0] == 0xDEADBEEFUL && wptr[1] == 0x12345678UL);

    wptr[0] = 0x00000000UL;
    __asm__ volatile ("dsb 0xF" ::: "memory");
    bptr[0] = 0x11;
    bptr[1] = 0x22;
    bptr[2] = 0x33;
    bptr[3] = 0x44;
    __asm__ volatile ("dsb 0xF" ::: "memory");
    uint32_t got_b = wptr[0];
    g_sram_byte_ok = (got_b == 0x44332211UL);

    printf("  [1] ETHMAC TX SRAM (@ 0x%08lx): 32-bit=%s | 8-bit=%s (read 0x%08lx)\n",
           (unsigned long)(uintptr_t)wptr,
           word_ok ? "PASS" : "FAIL",
           g_sram_byte_ok ? "PASS" : "FAIL (32-bit staging workaround active)",
           (unsigned long)got_b);
    return word_ok ? 0 : -1;
}

/* Test 2: DP83848 Internal Digital RMII Loopback (verifies all 9 FPGA pins). */
static int cmd_loopback(void) {
#ifdef CSR_ETHPHY_MDIO_W_ADDR
    int addr = find_dp83848_phy();
    if (addr < 0) {
        printf("  [Loopback] FAIL: DP83848 not responding on MDIO.\n");
        return -1;
    }
    (void)mdio_read(addr, 1);
    int had_link = (mdio_read(addr, 1) & (1 << 2)) ? 1 : 0;
    uint16_t saved_bmcr = mdio_read(addr, 0);

    /* Force 100Mbps Full-Duplex Digital MII/RMII Loopback (BMCR = 0x6100) */
    mdio_write(addr, 0, 0x6100);
    delay_ms(5);

    /* Drain ALL queued RX slots (nrxslots=2) before transmitting loopback probe */
    while (ethmac_sram_writer_ev_pending_read()) {
        ethmac_sram_writer_ev_pending_write(1);
    }

    /* Build 64-byte frame exercising all 4 RMII dibits (00, 01, 10, 11) */
    uint8_t expected[64];
    memcpy(&expected[0], g_mac, 6);
    memcpy(&expected[6], g_mac, 6);
    expected[12] = 0x88;
    expected[13] = 0xB5;
    static const uint8_t dibit_pat[8] = {0x00, 0x55, 0xAA, 0xFF, 0x1B, 0xE4, 0x39, 0xC6};
    for (int i = 14; i < 64; i++) {
        expected[i] = (uint8_t)(dibit_pat[i & 7] ^ (uint8_t)i);
    }
    memcpy(g_tx_buf.b, expected, 64);

    int rc = -1;
    if (eth_tx_send(64) == 0) {
        uint32_t t0 = now_ms();
        uint32_t rx_len = 0;
        while ((now_ms() - t0) < 100UL) {
            if (eth_rx_poll(&rx_len)) {
                if (rx_len >= 64U && memcmp(g_rx_buf.b, expected, 64) == 0) {
                    printf("  [Loopback] PASS: 64-byte RMII frame looped through DP83848 "
                           "(L11/L12/T6 -> PHY -> M13/L14/L13) with 0 bit/CRC errors!\n");
                    rc = 0;
                    break;
                } else {
                    printf("  [Loopback] MISMATCH: rx_len=%lu first_diff @ ", (unsigned long)rx_len);
                    for (uint32_t k = 0; k < 64U && k < rx_len; k++) {
                        if (g_rx_buf.b[k] != expected[k]) {
                            printf("byte %lu (exp 0x%02x, got 0x%02x)\n",
                                   (unsigned long)k, expected[k], g_rx_buf.b[k]);
                            break;
                        }
                    }
                    break;
                }
            }
        }
        if (rc != 0 && rx_len == 0) {
            uint16_t recr = mdio_read(addr, 21);
            printf("  [Loopback] TIMEOUT: No valid-CRC frame received back by LiteEthMAC "
                   "(DP83848 RECR=%u; check T6 TXD[1], L12 TXD[0], L14/L13 RXD, M13 CRS_DV).\n",
                   (unsigned)(recr & 0xFFU));
        }
    }

    /* Restore normal Auto-Negotiation BMCR */
    uint16_t restore = (saved_bmcr & ~(1U << 14));
    if (restore & (1U << 12)) restore |= (1U << 9); /* Restart Auto-Neg */
    mdio_write(addr, 0, restore);

    if (had_link) {
        uint32_t t0 = now_ms();
        while ((now_ms() - t0) < 2500UL) {
            (void)mdio_read(addr, 1);
            if (mdio_read(addr, 1) & (1 << 2)) break;
            delay_ms(30);
        }
    }
    return rc;
#else
    printf("  [Loopback] Skipped (MDIO not available).\n");
    return -1;
#endif
}

static void cmd_diag(void) {
    printf("\n--- Running On-Board Ethernet Hardware Self-Diagnostics ---\n");
    test_ethmac_sram();
    cmd_loopback();
    cmd_phy();
    printf("-----------------------------------------------------------\n");
}

/* Command: ping <ip> [count] ----------------------------------------------- */
static void cmd_ping(int argc, char **argv) {
    if (argc < 2) {
        printf("Usage: ping <target_ip> [count]\n");
        return;
    }
    uint32_t target_ip = 0;
    if (parse_ipv4(argv[1], &target_ip) != 0) {
        printf("Invalid IPv4 address: %s\n", argv[1]);
        return;
    }
    int count = (argc >= 3) ? atoi(argv[2]) : 4;
    if (count < 1) count = 1;
    if (count > 100) count = 100;

    uint8_t dst_mac[6];
    printf("Resolving ARP for ");
    print_ip(target_ip);
    printf(" ...\n");
    if (resolve_next_hop_mac(target_ip, dst_mac, 1500UL) != 0) {
        printf("ARP timeout: no reply for ");
        print_ip(target_ip);
        printf(" (check cable, link, or host IP/subnet).\n");
        return;
    }
    printf("ARP resolved -> ");
    print_mac(dst_mac);
    printf("\nPING ");
    print_ip(target_ip);
    printf(" with 32 bytes of ICMP payload (press 'q' to stop):\n");

    uint32_t ovf0, crc0, pre0;
    read_mac_counters(&ovf0, &crc0, &pre0);

    uint16_t pid = 0x5346U;
    int sent = 0, rcvd = 0;
    for (int seq = 1; seq <= count; seq++) {
        if (con_kbhit()) {
            int c = con_getc();
            if (c == 'q' || c == 0x1b) break;
        }
        uint16_t icmp_len = 40U;
        write_eth_ipv4_hdr(g_tx_buf.b, dst_mac, g_ip, target_ip, 1U, icmp_len);
        uint8_t *icmp = &g_tx_buf.b[34];
        icmp[0] = 8U; /* Echo Request */
        icmp[1] = 0U;
        wr16be(&icmp[2], 0x0000);
        wr16be(&icmp[4], pid);
        wr16be(&icmp[6], (uint16_t)seq);
        for (uint16_t i = 0; i < 32U; i++) {
            icmp[8U + i] = (uint8_t)('A' + (i % 26U));
        }
        wr16be(&icmp[2], inet_csum(icmp, icmp_len, 0));

        g_wait.waiting_icmp = 1;
        g_wait.icmp_id      = pid;
        g_wait.icmp_seq     = (uint16_t)seq;
        g_wait.got_icmp     = 0;

        /* Flush stale LAN broadcasts so both RX slots are free for the reply */
        eth_rx_drain();
        uint32_t t0_us = now_us();
        uint32_t t0_ms = now_ms();
        sent++;
        eth_tx_send(34U + icmp_len);

        while ((now_ms() - t0_ms) < 1000UL) {
            net_service_once(0);
            if (g_wait.got_icmp) {
                uint32_t dt_us = now_us() - t0_us;
                rcvd++;
                printf("  %u bytes from ", g_wait.icmp_bytes);
                print_ip(g_wait.icmp_src);
                printf(": icmp_seq=%d ttl=%u time=%lu.%02lu ms\n",
                       seq, g_wait.icmp_ttl,
                       (unsigned long)(dt_us / 1000UL),
                       (unsigned long)((dt_us % 1000UL) / 10UL));
                break;
            }
        }
        g_wait.waiting_icmp = 0;
        if (!g_wait.got_icmp) {
            printf("  Request timeout for icmp_seq=%d\n", seq);
        }
        if (seq < count) {
            uint32_t wait_start = now_ms();
            while ((now_ms() - wait_start) < 500UL) {
                net_service_once(0);
            }
        }
    }
    printf("--- ");
    print_ip(target_ip);
    printf(" ping statistics: %d transmitted, %d received ---\n", sent, rcvd);
    print_mac_counters_delta(ovf0, crc0, pre0);
}

/* Command: arp [target_ip] ------------------------------------------------- */
static void cmd_arp(int argc, char **argv) {
    if (argc < 2) {
        printf("ARP Cache:\n");
        for (int i = 0; i < ARP_CACHE_SIZE; i++) {
            if (g_arp_cache[i].valid) {
                printf("  ");
                print_ip(g_arp_cache[i].ip);
                printf(" -> ");
                print_mac(g_arp_cache[i].mac);
                printf("\n");
            }
        }
        printf("Usage to probe: arp <target_ip>\n");
        return;
    }
    uint32_t ip = 0;
    if (parse_ipv4(argv[1], &ip) != 0) {
        printf("Invalid IP: %s\n", argv[1]);
        return;
    }
    for (int i = 0; i < ARP_CACHE_SIZE; i++) {
        if (g_arp_cache[i].valid && g_arp_cache[i].ip == ip) g_arp_cache[i].valid = 0;
    }
    uint8_t mac[6];
    if (resolve_next_hop_mac(ip, mac, 1500UL) == 0) {
        printf("ARP Reply: ");
        print_ip(ip);
        printf(" is at ");
        print_mac(mac);
        printf("\n");
    } else {
        printf("No ARP reply for ");
        print_ip(ip);
        printf("\n");
    }
}

/* Command: dhcp (RFC 2131 DISCOVER -> OFFER -> REQUEST -> ACK) ------------- */
static int send_dhcp_msg(uint8_t msg_type, uint32_t xid,
                         uint32_t req_ip, uint32_t srv_id) {
    uint8_t bootp[312];
    memset(bootp, 0, sizeof(bootp));

    bootp[0] = 1; /* BOOTREQUEST */
    bootp[1] = 1; /* Ethernet */
    bootp[2] = 6; /* HLEN */
    bootp[3] = 0;
    wr32be(&bootp[4], xid);
    wr16be(&bootp[8], 0);
    wr16be(&bootp[10], 0x8000U); /* Broadcast flag */
    memcpy(&bootp[28], g_mac, 6);

    /* DHCP Magic Cookie */
    bootp[236] = 0x63; bootp[237] = 0x82; bootp[238] = 0x53; bootp[239] = 0x63;

    int o = 240;
    bootp[o++] = 53; bootp[o++] = 1; bootp[o++] = msg_type; /* Message Type */
    bootp[o++] = 61; bootp[o++] = 7; bootp[o++] = 1;        /* Client ID */
    memcpy(&bootp[o], g_mac, 6); o += 6;
    const char *hn = "sf2-litex";
    bootp[o++] = 12; bootp[o++] = 9;                        /* Host Name */
    memcpy(&bootp[o], hn, 9); o += 9;

    if (msg_type == 3U) { /* DHCPREQUEST */
        bootp[o++] = 50; bootp[o++] = 4; wr32be(&bootp[o], req_ip); o += 4;
        if (srv_id != 0) {
            bootp[o++] = 54; bootp[o++] = 4; wr32be(&bootp[o], srv_id); o += 4;
        }
    }
    bootp[o++] = 55; bootp[o++] = 4; /* Parameter Request List */
    bootp[o++] = 1; bootp[o++] = 3; bootp[o++] = 6; bootp[o++] = 51;
    bootp[o++] = 255; /* END */
    if (o < 300) o = 300;

    static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    return send_udp_frame(bcast, 0x00000000UL, 0xFFFFFFFFUL, 68U, 67U, bootp, (uint16_t)o);
}

static int parse_dhcp_reply(uint32_t len, uint32_t expected_xid,
                            uint8_t *out_type, uint32_t *out_yiaddr,
                            uint32_t *out_srv, uint32_t *out_mask,
                            uint32_t *out_gw, uint32_t *out_lease) {
    if (len < 14U + 20U + 8U + 240U) return 0;
    const uint8_t *p = g_rx_buf.b;
    if (rd16be(&p[12]) != 0x0800U) return 0;
    const uint8_t *ip = &p[14];
    if ((ip[0] >> 4) != 4U || ip[9] != 17U) return 0;
    uint8_t ihl = (uint8_t)((ip[0] & 0x0FU) * 4U);
    if (14U + ihl + 8U + 240U > len) return 0;

    const uint8_t *udp = &ip[ihl];
    if (rd16be(&udp[0]) != 67U || rd16be(&udp[2]) != 68U) return 0;
    uint16_t ulen = rd16be(&udp[4]);
    if (ulen < 8U + 240U) return 0;
    uint16_t blen = (uint16_t)(ulen - 8U);
    if (14U + ihl + 8U + blen > len) blen = (uint16_t)(len - (14U + ihl + 8U));

    const uint8_t *b = &udp[8];
    if (b[0] != 2U || rd32be(&b[4]) != expected_xid) return 0;
    if (memcmp(&b[28], g_mac, 6) != 0) return 0;
    if (b[236] != 0x63 || b[237] != 0x82 || b[238] != 0x53 || b[239] != 0x63) return 0;

    *out_type   = 0;
    *out_yiaddr = rd32be(&b[16]);
    *out_srv    = rd32be(&b[20]);
    *out_mask   = MAKE_IP(255, 255, 255, 0);
    *out_gw     = 0;
    *out_lease  = 0;

    uint16_t i = 240U;
    while (i < blen) {
        uint8_t opt = b[i++];
        if (opt == 0U) continue;
        if (opt == 255U) break;
        if (i >= blen) break;
        uint8_t olen = b[i++];
        if (i + olen > blen) break;

        if (opt == 53U && olen >= 1U)      *out_type  = b[i];
        else if (opt == 54U && olen >= 4U) *out_srv   = rd32be(&b[i]);
        else if (opt == 1U  && olen >= 4U) *out_mask  = rd32be(&b[i]);
        else if (opt == 3U  && olen >= 4U) *out_gw    = rd32be(&b[i]);
        else if (opt == 51U && olen >= 4U) *out_lease = rd32be(&b[i]);
        i = (uint16_t)(i + olen);
    }
    if (*out_srv == 0) *out_srv = rd32be(&ip[12]);
    return (*out_type != 0);
}

static void cmd_dhcp(void) {
    uint32_t xid = 0x53463200UL ^ now_ms();
    uint32_t offered_ip = 0, srv_id = 0, mask = 0, gw = 0, lease = 0;
    uint8_t mtype = 0;

    printf("DHCP: Broadcasting DISCOVER (xid=0x%08lx)...\n", (unsigned long)xid);
    uint32_t ovf0, crc0, pre0;
    read_mac_counters(&ovf0, &crc0, &pre0);

    for (int attempt = 1; attempt <= 3 && offered_ip == 0; attempt++) {
        eth_rx_drain();
        send_dhcp_msg(1U, xid, 0, 0);
        uint32_t t0 = now_ms();
        while ((now_ms() - t0) < 2000UL) {
            if (con_kbhit()) {
                int c = con_getc();
                if (c == 'q' || c == 0x1b) { printf("Aborted.\n"); return; }
            }
            uint32_t rx_len = 0;
            if (eth_rx_poll(&rx_len)) {
                if (parse_dhcp_reply(rx_len, xid, &mtype, &offered_ip, &srv_id, &mask, &gw, &lease)
                    && mtype == 2U) {
                    break;
                }
            }
        }
        if (offered_ip == 0 && attempt < 3) {
            printf("  Retry %d/3...\n", attempt + 1);
        }
    }

    if (offered_ip == 0) {
        printf("DHCP TIMEOUT: No DHCPOFFER received (ensure board is plugged into a router/DHCP server).\n");
        print_mac_counters_delta(ovf0, crc0, pre0);
        return;
    }

    printf("DHCP: Received OFFER ");
    print_ip(offered_ip);
    printf(" from server ");
    print_ip(srv_id);
    printf(" -> sending REQUEST...\n");

    /* Flush any multicast frames buffered during the OFFER printf above */
    eth_rx_drain();
    send_dhcp_msg(3U, xid, offered_ip, srv_id);
    uint32_t t0 = now_ms();
    int acked = 0;
    while ((now_ms() - t0) < 2500UL) {
        uint32_t rx_len = 0;
        if (eth_rx_poll(&rx_len)) {
            uint32_t ack_ip = 0;
            if (parse_dhcp_reply(rx_len, xid, &mtype, &ack_ip, &srv_id, &mask, &gw, &lease)
                && mtype == 5U) {
                offered_ip = ack_ip;
                acked = 1;
                break;
            }
        }
    }

    if (!acked) {
        printf("DHCP: Timed out waiting for DHCPACK.\n");
        print_mac_counters_delta(ovf0, crc0, pre0);
        return;
    }

    g_ip      = offered_ip;
    g_netmask = mask;
    if (gw != 0) g_gateway = gw;

    /* Announce new lease with Gratuitous ARP */
    static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    send_arp_packet(1U, bcast, bcast, g_ip);

    printf("DHCP LEASE ACQUIRED:\n");
    printf("  IP Address : "); print_ip(g_ip);      printf("\n");
    printf("  Subnet Mask: "); print_ip(g_netmask); printf("\n");
    printf("  Gateway    : "); print_ip(g_gateway); printf("\n");
    printf("  DHCP Server: "); print_ip(srv_id);    printf(" (lease=%lu s)\n", (unsigned long)lease);
    print_mac_counters_delta(ovf0, crc0, pre0);
}

/* Command: udpsend <ip> <port> <msg> [count] ------------------------------- */
static void cmd_udpsend(int argc, char **argv) {
    if (argc < 4) {
        printf("Usage: udpsend <dst_ip> <dst_port> <message> [count]\n");
        printf("  PC listener example: nc -ulkp 5000\n");
        return;
    }
    uint32_t dst_ip = 0;
    if (parse_ipv4(argv[1], &dst_ip) != 0) {
        printf("Invalid IP: %s\n", argv[1]);
        return;
    }
    int dport = atoi(argv[2]);
    if (dport <= 0 || dport > 65535) {
        printf("Invalid port: %s\n", argv[2]);
        return;
    }
    int count = (argc >= 5) ? atoi(argv[4]) : 1;
    if (count < 1) count = 1;
    if (count > 50) count = 50;

    uint8_t dst_mac[6];
    if (resolve_next_hop_mac(dst_ip, dst_mac, 1500UL) != 0) {
        printf("ARP failed for ");
        print_ip(dst_ip);
        printf(" — sending as L2 broadcast instead so tcpdump can still see it.\n");
        memset(dst_mac, 0xFF, 6);
    }

    uint16_t local_port = 54321U;
    g_wait.waiting_udp = 1;
    g_wait.udp_port    = local_port;

    for (int i = 1; i <= count; i++) {
        char msgbuf[160];
        int mlen = snprintf(msgbuf, sizeof(msgbuf), "[%d/%d] %s\n", i, count, argv[3]);
        if (mlen < 0) mlen = 0;

        g_wait.got_udp = 0;
        send_udp_frame(dst_mac, g_ip, dst_ip, local_port, (uint16_t)dport,
                       (const uint8_t *)msgbuf, (uint16_t)mlen);
        printf("  Sent UDP #%d (%d bytes) -> ", i, mlen);
        print_ip(dst_ip);
        printf(":%d\n", dport);

        uint32_t t0 = now_ms();
        while ((now_ms() - t0) < 250UL) {
            net_service_once(0);
            if (g_wait.got_udp) {
                printf("  Received UDP reply (%u bytes) from ", g_wait.udp_len);
                print_ip(g_wait.udp_src_ip);
                printf(":%u: \"%s\"\n", g_wait.udp_src_port, (char *)g_wait.udp_preview);
                break;
            }
        }
    }
    g_wait.waiting_udp = 0;
}

/* Command: rawtx [count] --------------------------------------------------- */
static void cmd_rawtx(int argc, char **argv) {
    int count = (argc >= 2) ? atoi(argv[1]) : 3;
    if (count < 1) count = 1;
    if (count > 100) count = 100;

    static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    for (int i = 1; i <= count; i++) {
        /* 1) Custom 0x88B5 experimental broadcast frame */
        memcpy(&g_tx_buf.b[0], bcast, 6);
        memcpy(&g_tx_buf.b[6], g_mac, 6);
        wr16be(&g_tx_buf.b[12], 0x88B5);
        memset(&g_tx_buf.b[14], 0, 46);
        snprintf((char *)&g_tx_buf.b[14], 46, "SF2-LITEETH-RAW-TX-%d", i);
        eth_tx_send(60);

        /* 2) Standard Gratuitous ARP broadcast */
        send_arp_packet(1U, bcast, bcast, g_ip);
        delay_ms(50);
    }
    printf("Sent %d x (0x88B5 + Gratuitous ARP) broadcast frame pairs.\n", count);
    printf("Capture on PC: sudo tcpdump -i <iface> -n -e 'arp or ether proto 0x88b5'\n");
}

/* Command: sniff [count] --------------------------------------------------- */
static void cmd_sniff(int argc, char **argv) {
    int max_pkts = (argc >= 2) ? atoi(argv[1]) : 15;
    if (max_pkts < 1) max_pkts = 1;
    printf("Sniffing up to %d incoming Ethernet frames (press 'q' to stop)...\n", max_pkts);
    int seen = 0;
    while (seen < max_pkts) {
        if (con_kbhit()) {
            int c = con_getc();
            if (c == 'q' || c == 0x1b) break;
        }
        uint32_t len = 0;
        if (!eth_rx_poll(&len)) continue;
        seen++;
        const uint8_t *p = g_rx_buf.b;
        uint16_t et = (len >= 14U) ? rd16be(&p[12]) : 0;
        printf("[%2d] len=%4lu ", seen, (unsigned long)len);
        print_mac(&p[6]);
        printf(" -> ");
        print_mac(&p[0]);
        printf(" type=0x%04x", et);

        if (et == 0x0806 && len >= 42U) {
            uint16_t op = rd16be(&p[20]);
            printf(" [ARP %s ", (op == 1U) ? "Who-Has" : "Reply");
            print_ip(rd32be(&p[38]));
            printf(" from ");
            print_ip(rd32be(&p[28]));
            printf("]");
        } else if (et == 0x0800 && len >= 34U) {
            const uint8_t *ip = &p[14];
            uint8_t pr = ip[9];
            printf(" [IPv4 proto=%u ", pr);
            print_ip(rd32be(&ip[12]));
            printf(" -> ");
            print_ip(rd32be(&ip[16]));
            printf("]");
        }
        printf("\n");
    }
}

/* Command: http [port] (Runs HTTP + ICMP Ping responder + UDP:1234 Echo) --- */
static void cmd_http(int argc, char **argv) {
    if (argc >= 2) {
        int port = atoi(argv[1]);
        if (port > 0 && port <= 65535) g_http_port = (uint16_t)port;
    }
    static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    send_arp_packet(1U, bcast, bcast, g_ip);

    printf("Server running on ");
    print_ip(g_ip);
    printf(":\n");
    printf("  - HTTP Web Dashboard : http://");
    print_ip(g_ip);
    if (g_http_port != 80U) printf(":%u", g_http_port);
    printf("/  (also /ddr, /tx, /json)\n");
    printf("  - ICMP Ping Responder: ping ");
    print_ip(g_ip);
    printf("\n  - UDP Echo Server    : port %d (verify_udp.py compatible)\n", UDP_ECHO_PORT);
    printf("Press 'q' to return to CLI prompt...\n");
    eth_rx_drain();

    while (1) {
        net_service_once(1);
        if (con_kbhit()) {
            int c = con_getc();
            if (c == 'q' || c == 0x1b) break;
        }
    }
}

/* Command: ip [ip [mask [gw]]] --------------------------------------------- */
static void cmd_ip(int argc, char **argv) {
    if (argc >= 2) {
        uint32_t nip = 0;
        if (parse_ipv4(argv[1], &nip) != 0) {
            printf("Invalid IP: %s\n", argv[1]);
            return;
        }
        g_ip = nip;
        g_gateway = (nip & MAKE_IP(255, 255, 255, 0)) | 1UL;
    }
    if (argc >= 3) {
        uint32_t nmask = 0;
        if (parse_ipv4(argv[2], &nmask) == 0) g_netmask = nmask;
    }
    if (argc >= 4) {
        uint32_t ngw = 0;
        if (parse_ipv4(argv[3], &ngw) == 0) g_gateway = ngw;
    }
    printf("Current Network Configuration:\n");
    printf("  MAC     : "); print_mac(g_mac);    printf("\n");
    printf("  IP      : "); print_ip(g_ip);      printf("\n");
    printf("  Netmask : "); print_ip(g_netmask); printf("\n");
    printf("  Gateway : "); print_ip(g_gateway); printf("\n");
    printf("  Counters: TX=%lu frames | RX=%lu frames | ICMP=%lu | HTTP=%lu\n",
           (unsigned long)g_tx_frames, (unsigned long)g_rx_frames,
           (unsigned long)g_icmp_rx,   (unsigned long)g_http_reqs);
}

static void print_help(void) {
    printf("Available commands:\n");
    printf("  diag                            - Run SRAM byte/word check, RMII PHY loopback & MDIO check\n");
    printf("  loopback                        - Run DP83848 100M RMII internal loopback self-test\n");
    printf("  phy / phyreset                  - Dump DP83848 MDIO registers / Soft-reset PHY & wait for link\n");
    printf("  ip [ip [netmask [gateway]]]     - Show or change board IPv4 settings at runtime\n");
    printf("  arp [target_ip]                 - Show ARP table or send ARP Who-Has probe from board\n");
    printf("  ping <target_ip> [count]        - Send ICMP Echo Requests from board & measure RTT\n");
    printf("  dhcp                            - Acquire IP/mask/gateway automatically via DHCPv4\n");
    printf("  udpsend <ip> <port> <msg> [cnt] - Send UDP packets from board & print any reply\n");
    printf("  rawtx [count]                   - Broadcast 0x88B5 + Gratuitous ARP test frames\n");
    printf("  sniff [count]                   - Sniff & decode incoming L2 ARP/IPv4 frames\n");
    printf("  http [port]                     - Start HTTP Web Server + Ping responder + UDP:1234 echo\n");
    printf("  reboot                          - Reboot back into eNVM LiteX BIOS\n");
}

int main(void) {
    /* Isolate serialbooted app from eNVM BIOS interrupts & relocate VTOR */
    __asm__ volatile ("cpsid i" ::: "memory");
#ifdef CONFIG_CPU_HAS_INTERRUPT
    irq_setmask(0);
    irq_setie(0);
#endif
#ifdef CSR_UART_EV_ENABLE_ADDR
    uart_ev_enable_write(0);
#endif
    SCB_VTOR = (uint32_t)g_pfnVectors;
    __asm__ volatile ("dsb 0xF\n\tisb 0xF" ::: "memory");

    systick_init();
    mac_hw_init();
    phy_configure_rmii();

    printf("\n================================================================\n");
    printf(" SmartFusion2 M2S025 LiteEth + DP83848 Board-Side Test Suite\n");
    printf(" ETHMAC @ 0x%08lx (RX=%d, TX=%d) | Default IP ",
           (unsigned long)ETHMAC_BASE, ETHMAC_RX_SLOTS, ETHMAC_TX_SLOTS);
    print_ip(g_ip);
    printf("\n================================================================\n");

    cmd_diag();
    printf("Type 'help' for commands (try: 'dhcp', 'ping <pc_ip>', or 'http').\n");

    char line[128];
    char *argv[10];
    while (1) {
        net_service_once(0);
        printf("\neth> ");
        fflush(stdout);

        if (con_readline(line, sizeof(line)) <= 0) continue;
        int argc = tokenize(line, argv, 10);
        if (argc == 0) continue;

        if (strcmp(argv[0], "help") == 0 || strcmp(argv[0], "?") == 0) {
            print_help();
        } else if (strcmp(argv[0], "diag") == 0) {
            cmd_diag();
        } else if (strcmp(argv[0], "loopback") == 0) {
            cmd_loopback();
        } else if (strcmp(argv[0], "phy") == 0) {
            cmd_phy();
        } else if (strcmp(argv[0], "phyreset") == 0) {
            cmd_phy_reset();
        } else if (strcmp(argv[0], "ip") == 0) {
            cmd_ip(argc, argv);
        } else if (strcmp(argv[0], "arp") == 0) {
            cmd_arp(argc, argv);
        } else if (strcmp(argv[0], "ping") == 0) {
            cmd_ping(argc, argv);
        } else if (strcmp(argv[0], "dhcp") == 0) {
            cmd_dhcp();
        } else if (strcmp(argv[0], "udpsend") == 0) {
            cmd_udpsend(argc, argv);
        } else if (strcmp(argv[0], "rawtx") == 0) {
            cmd_rawtx(argc, argv);
        } else if (strcmp(argv[0], "sniff") == 0) {
            cmd_sniff(argc, argv);
        } else if (strcmp(argv[0], "http") == 0 || strcmp(argv[0], "web") == 0) {
            cmd_http(argc, argv);
        } else if (strcmp(argv[0], "reboot") == 0) {
            printf("Rebooting to LiteX BIOS...\n");
            delay_ms(20);
            SCB_AIRCR = 0x05FA0004UL;
            while (1) {}
        } else {
            printf("Unknown command '%s'. Type 'help' for command list.\n", argv[0]);
        }
    }
    return 0;
}