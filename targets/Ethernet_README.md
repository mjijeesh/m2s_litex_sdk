# SmartFusion2 (`M2S025`) LiteEth RMII Ethernet Bring-Up Guide

This document provides the complete hardware integration, gateware synthesis troubleshooting, firmware architecture, and hardware verification record for integrating **LiteEth** (RMII mode) with a **Waveshare DP83848** Ethernet PHY breakout on the Future Electronics **SmartFusion2 Creative Board** (`M2S025-1VF256`).

---

## 1. System Architecture & Hardware Configuration

### SoC & Bus Topology
Unlike a traditional SmartFusion2 `CORE10100_AHBAPB` SmartDesign—which requires a separate fabric-to-MSS AHB DMA master port (`AMBA_MASTER_1`) to move packets into MSS eSRAM—**LiteEthMAC** attaches as a Wishbone slave directly on the existing `Minimal FIC_0` 32-bit AHB-Lite-to-Wishbone bridge:

* **Silicon & CPU:** Microchip SmartFusion2 `M2S025-1VF256` (`PA4M2500_N`), hard ARM Cortex-M3 running at `100 MHz` (`256 KiB` eNVM, `64 KiB` eSRAM).
* **Fabric Clock (`sys_clk`):** `100 MHz` driven from `FAB_CCC_0` (`FIC_0_CLK`).
* **Ethernet Clock (`eth_rx` / `eth_tx`):** External `50 MHz` reference clock driven by the Waveshare DP83848 onboard oscillator into pin `N14`, promoted onto a global clock network via a SmartFusion2 `CLKINT` primitive.
* **Packet Buffering:** Dual-port FPGA fabric `RAM1K18` (LSRAM) packet slots (`2 RX slots` + `2 TX slots`, `2 KiB` address stride per slot, `8 KiB` total window) mapped at `0x30100000`, `1 MiB` above the LiteX CSR bank (`0x30000000`).
* **Coexisting Peripherals:** `64 MiB` hard MSS MDDR DDR2 (`0xA0000000`), `8 MiB` Quad-SPI Flash XIP (`0x70000000`), soft UART (`115,200` baud), timer, and LED chaser.

### Verified `M2S025-1VF256` Pinout (PMOD + Arduino `SCL`)
The design reuses all 8 PMOD I/Os plus Arduino `SCL` (`T6`) from a verified `CORE10100_AHBAPB` pinout, requiring no jumper rewiring on the Creative Board:

| Waveshare DP83848 Signal | VF256 Pin | Header Location | Direction (FPGA) | LiteEth Resource | SmartFusion2 Primitive |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `RMII_CLK` (`50 MHz`) | `N14` | PMOD | Input | `eth_clocks.ref_clk` | `CLKINT` (global clock promotion) |
| `RMII_CRS_DV` | `M13` | PMOD | Input | `eth.crs_dv` | `SDRInput` (sync DFF) |
| `RMII_RXD[0]` | `L14` | PMOD | Input | `eth.rx_data[0]` | `SDRInput` (sync DFF) |
| `RMII_RXD[1]` | `L13` | PMOD | Input | `eth.rx_data[1]` | `SDRInput` (sync DFF) |
| `RMII_TX_EN` | `L11` | PMOD | Output | `eth.tx_en` | `SDROutput` (sync DFF) |
| `RMII_TXD[0]` | `L12` | PMOD | Output | `eth.tx_data[0]` | `SDROutput` (sync DFF) |
| `RMII_TXD[1]` | `T6` | Arduino `SCL` | Output | `eth.tx_data[1]` | `SDROutput` (sync DFF) |
| `RMII_MDIO` | `M15` | PMOD | Inout | `eth.mdio` | `BIBUF` (tristate bidirectional pad) |
| `RMII_MDC` | `N15` | PMOD | Output | `eth.mdc` | Standard `LVCMOS33` output |

*(Hardware `RST_N` is omitted to stay within the pin budget; software PHY reset is executed over MDIO via DP83848 `BMCR` register `0x00`. Because Ethernet claims `L11`, `L14`, `N14`, and `M15`, `--with-pmod-gpio` is mutually exclusive with `--with-ethernet`.)*

### Waveshare DP83848 Strap & Jumper Requirements
* **RMII Mode Strap (`MII_MODE`):** Closed (HIGH) so the DP83848 latches RMII mode at power-up (`RBR` register `0x17`, bit 5 = `1`, verified as `0x0021`).
* **50 MHz Reference Clock:** Onboard `50 MHz` oscillator enabled and routed to both the DP83848 `X1` input and the header `RMII_CLK` pin (`N14`).
* **MDIO PHY Address:** Default hardware strap responds at MDIO address `1` (`PHYIDR1 = 0x2000`, `PHYIDR2 = 0x5c90`).

### Final SoC Memory Map (`nrxslots=2, ntxslots=2`)

| Region | Base Address | End Address | Size | Backing Hardware |
| :--- | :--- | :--- | :--- | :--- |
| `ROM` | `0x00000000` | `0x0003FFFF` | `256 KiB` | MSS eNVM (LiteX BIOS) |
| `MAIN_RAM` | `0x20000000` | `0x20007FFF` | `32 KiB` | MSS eSRAM Block 0 (`serialboot` target) |
| `SRAM` | `0x20008000` | `0x2000FFFF` | `32 KiB` | MSS eSRAM Block 1 (BIOS data & stack) |
| `CSR` | `0x30000000` | `0x3000FFFF` | `64 KiB` | `FIC_0` Wishbone CSR peripherals (incl. ETHMAC & MDIO) |
| `ETHMAC_RX` | `0x30100000` | `0x30100FFF` | `4 KiB` | `FIC_0` LiteEth RX Slots 0 (`+0x000`) & 1 (`+0x800`) |
| `ETHMAC_TX` | `0x30101000` | `0x30101FFF` | `4 KiB` | `FIC_0` LiteEth TX Slots 0 (`+0x000`) & 1 (`+0x800`) |
| `SPIFLASH` | `0x70000000` | `0x707FFFFF` | `8 MiB` | `FIC_0` Region 2 Quad-SPI Flash (XIP) |
| `DDR2` | `0xA0000000` | `0xA3FFFFFF` | `64 MiB` | Hard MSS MDDR (`CoreConfigP` + `CoreResetP`) |

---

## 2. Bring-Up Issues, Root Causes & Fixes

### Issue 1: External 50 MHz `REF_CLK` Direction Contention & Clock Routing
* **Root Cause:** `LiteEthPHYRMII` defaults to `refclk_cd="eth"`, configuring `eth_clocks.ref_clk` as an **FPGA output**. Driving that pin against the Waveshare board's active `50 MHz` crystal oscillator causes bus contention. Furthermore, `N14` is a standard fabric I/O rather than a dedicated CCC clock pad.
* **Fix:**
  1. Instantiated SmartFusion2's `CLKINT` global clock buffer explicitly between the raw `N14` pad and `LiteEthPHYRMII` (`i_A=raw_eth_clocks.ref_clk`, `o_Y=eth_clocks_buf.ref_clk`).
  2. Passed `refclk_cd=None` to `LiteEthPHYRMII`, configuring `ref_clk` strictly as an external input clock.
  3. Added a `20 ns` (`50 MHz`) period constraint via `platform.add_period_constraint(raw_eth_clocks.ref_clk, 1e9 / 50e6)`.

### Issue 2: `SDRInput` / `SDROutput` Lowering on Microsemi Platform
* **Root Cause:** Upstream `LiteEthPHYRMII` wraps RMII pads in Migen `SDRInput` and `SDROutput` specials, which some Microsemi Libero backends omit from `platform.toolchain.special_overrides`.
* **Fix:** Added `register_sf2_sdr_overrides(platform)` to register lightweight synchronous D-flip-flop implementations (`_SF2SDRIOImpl`) whenever `SDRInput`/`SDROutput` are absent.

### Issue 3: `ETHMAC` Packet Buffer Mapping Outside Active `FIC_0` Window
* **Root Cause:** LiteX defaults `mem_map["ethmac"]` to `0x80000000` or `0xB0000000`, which either falls outside the enabled `Minimal FIC_0` slave window or overlaps hard MSS MDDR memory (`0xA0000000`–`0xDFFFFFFF`).
* **Fix:** Overrode `self.mem_map["ethmac"] = self.mem_map["csr"] + 0x00100000` (`0x30100000`), keeping the `8 KiB` packet SRAM inside the active `FIC_0` address space next to CSRs.

### Issue 4: `M2S025` uSRAM (`RAM64x18`) Overflow (`55 / 34`, 161%)
* **Symptom:** Libero post-synthesis `compile` failed with:
  `Error: Number of RAM64x18 modules (55) exceeds the limit (34) of the selected device.`
  Meanwhile, `RAM1K18` (18-Kbit LSRAM) usage was only `2 of 31 (6%)`, and `1,980` extra SLEs/LUTs were spent on `RAM64x18` cascading interface logic.
* **Root Cause:**
  1. Migen's `Memory.get_port()` defaults to `mode=WRITE_FIRST`, emitting an address-latched combinatorial read that Synplify Pro maps to `RAM64x18` (uSRAM) rather than synchronous-only `RAM1K18` (LSRAM).
  2. Even with `READ_FIRST`, `LiteEthMAC`'s TX slots (`383 x 32` with 8-bit write granularity) are split by Synplify Pro into **8 narrow `383 x 8` memories** per slot. Because each `383 x 8` array is only `3,064` bits, Synplify's area heuristic packed them into `3 RAM64x18` blocks each (`8 × 3 × 2 slots = 48` blocks + `7` small FIFOs = `55 RAM64x18`).
* **Fix:**
  1. Overrode `BaseSoC.get_fragment()` to convert synchronous memories (`depth >= 64`, `async_read == False`) from `WRITE_FIRST` to `READ_FIRST` (leaving `async_read=True` FIFOs untouched).
  2. Wrapped `builder.build` (`_build_with_lsram`) to post-process `*.v` in `builder.gateware_dir` and inject `/* synthesis syn_ramstyle = "lsram" */` onto every `mac_sram_reader_slot*` and `mac_sram_writer_slot*` declaration. This dropped `RAM64x18` usage to **7–8 of 34 (~23%)** and moved the packet buffers into `RAM1K18`.

### Issue 5: `PLACEROUTE` Pre-Layout PDC Failure (`m2s_creative.adl doesn't exist`)
* **Root Cause:** Libero validates `constraint/io/m2s_creative_io.pdc` at the start of `PLACEROUTE` before writing `m2s_creative.adl`. Any I/O bank voltage conflict or duplicate pin assignment aborts pre-layout compile.
* **Fix:** Verified I/O standard consistency and added an explicit `ValueError` guard in `BaseSoC.__init__()` preventing `--with-pmod-gpio` and `--with-ethernet` from being enabled simultaneously.

### Issue 6: `ntxslots=1` Wishbone Decoder Mismatch & TX SRAM Constant Pruning (`MO156`)
* **Symptom:** With `nrxslots=1, ntxslots=1`, live RX (`sniff 5`) worked, but CPU reads at `ETHMAC_TX_BASE` (`0x30100800`) returned `0xffffffff` and DP83848 loopback returned 64 bytes of `0x00` with a valid hardware CRC.
* **Root Cause:** Outer SoC Wishbone decoding mapped `ETHMAC_TX` to `0x30100800` (word `adr[9] == 1`), while the inner `LiteEthMACWishboneInterface` 1-slot TX decoder checked `wishbone_interface_bus_tx_adr[9] == 1'd0`. This tied `wishbone_interface_sram1_we` to constant `0`, causing Synplify Pro to delete `mac_sram_reader_slot0` (`@W: MO156 | removed due to constant propagation`).
* **Fix:** Restored `nrxslots=2, ntxslots=2` (now safely housed in `RAM1K18` via Issue 4). `ETHMAC_TX` aligns to `0x30101000` (`4 KiB`), where `slot0` has `adr[9] == 0` and `slot1` has `adr[9] == 1`, matching the inner decoder cleanly.

### Issue 7: Duplicate `execute_target_build()` Before `libmddr` Registration
* **Root Cause:** Calling `execute_target_build()` once before `builder.add_software_package("libmddr", ...)` and again afterward built `bios.elf` without `libmddr.a` on the first pass.
* **Fix:** Removed the duplicate call so `libmddr` is registered before the single `execute_target_build()` execution.

### Issue 8: `eth_cli_demo` Firmware Fixes
* **`libliteeth` API symbols:** Updated `arp_resolve()` / `udp_get_tx_buf()` to `udp_arp_resolve()` / `udp_get_tx_buffer()`.
* **Syntax typo:** Fixed `static int g_arp_ victim = 0;` to `g_arp_victim`.
* **Multi-slot RX drain in `cmd_loopback()`:** Changed `if (ethmac_sram_writer_ev_pending_read())` to a `while` loop so both RX slots (`nrxslots=2`) are drained before transmitting the loopback probe.

---

## 3. Build, Flash & Verification Commands

```bash
# 1. Full gateware synthesis (with LSRAM patch), P&R, bitstream load, and eNVM BIOS flash
python3 ./targets/future_m2s_creative_ddr2_eth.py \
    --sys-clk-freq 100e6 \
    --with-spi-flash-xip \
    --spi-flash-mode 4x \
    --with-mddr \
    --with-ethernet \
    --eth-ip 192.168.20.74 \
    --remote-ip 192.168.20.94 \
    --build --load --prog-bios

# 2. Fast software-only BIOS IP update via OpenOCD eNVM flash (zero FPGA wear)
rm -f build/creative_litex/software/bios/*.o \
      build/creative_litex/software/bios/bios.elf \
      build/creative_litex/software/bios/bios.bin
python3 ./targets/future_m2s_creative_ddr2_eth.py \
    --sys-clk-freq 100e6 --with-spi-flash-xip --spi-flash-mode 4x \
    --with-mddr --with-ethernet \
    --eth-ip 192.168.20.74 --remote-ip 192.168.20.94 --prog-bios

# 3. Compile & serialboot the standalone Ethernet diagnostic suite into main_ram (0x20000000)
make -C examples/eth_cli_demo clean && make -C examples/eth_cli_demo
python3 mpfs-terminal.py /dev/ttyUSB0 --kernel examples/eth_cli_demo/eth_cli_demo.bin

# 4. Host-side UDP integrity test (while `http 8080` is running on the board)
python3 examples/eth_cli_demo/verify_udp.py 192.168.20.51 1234
```

---

## 4. Resource Summary & Verified Hardware Results

### FPGA Resource Impact (`M2S025`)

| Resource (`M2S025` Limit) | Initial Build (Failed) | After `READ_FIRST` + `syn_ramstyle="lsram"` (`2 RX / 2 TX`) |
| :--- | :--- | :--- |
| **`RAM64x18` uSRAM (`34` max)** | `55 of 34` (**161% — FAILED**) | `7–8 of 34` (**~23% — PASS**) |
| **`RAM1K18` LSRAM (`31` max)** | `2 of 31` (`6%`) | `10–18 of 31` (`32–58%`) |
| **Global Clock Buffers (`CLKINT`)** | `8` (incl. `N14` `50 MHz` `CLKINT`) | `8` (incl. `N14` `50 MHz` `CLKINT`) |
| **BIOS eNVM Footprint (`256 KiB`)** | `31.33 KiB` (`12.24%`) | `31.33 KiB` (`12.24%`) |

### Hardware Bring-Up Results

| Test Stage | Command / Endpoint | Observed Result |
| :--- | :--- | :--- |
| **MDIO & PHY Link** | `phy` | TI DP83848 @ addr `1` (`0x2000:0x5c90`), `BMSR=0x786d`, `PHYSTS=0x0915` (`100M FULL`, `Descrambler=LOCKED`), `RBR=0x0021` (`RMII_MODE=ENABLED`), `RECR=0` |
| **FIC_0 TX SRAM Bus** | `diag` | `ETHMAC TX SRAM (@ 0x30101000): 32-bit=PASS \| 8-bit=PASS (read 0x44332211)` |
| **Layer-2 LAN Sniff** | `sniff 5` | Decoded live ARP Who-Has & IPv4/UDP broadcast frames cleanly |
| **Board-Side ICMP Ping** | `ping 192.168.20.100` | ARP resolved `90:09:d0:62:da:3b`; `4/4` replies received in **`0.16–0.24 ms`** |
| **DHCPv4 Client** | `dhcp` | Acquired `192.168.20.51`, mask `255.255.255.128`, gateway `192.168.20.1` (`18000 s` lease) |
| **TCP / HTTP Server** | `http 8080` | Answered ARP for gateway (`192.168.20.1`) & browser (`192.168.20.40`); served live `GET /` and `/favicon.ico` requests |