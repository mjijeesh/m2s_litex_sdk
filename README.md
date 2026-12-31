# LiteX SoC SDK for Microchip SmartFusion2 (`m2s_litex_sdk`)

A LiteX SoC integration and build framework targeting the **Microchip SmartFusion2 M2S025-1VF256 Future Electronics Creative Board**. This SDK pairs the hard **100 MHz ARM Cortex-M3 Microcontroller Subsystem (MSS)** with soft LiteX Wishbone peripherals in the FPGA fabric over the `FIC_0` AHB-Lite bridge, including full memory-mapped and master-mode support for the on-board **64-Mbit SST26VF064B SPI Serial Flash**, opt-in **1x / 4x Quad-SPI Execute-In-Place (XIP)** from `0x70020000`, **64 MiB hard MSS MDDR (DDR2-400)**, and **100BASE-TX LiteEth RMII Ethernet** using a **Waveshare DP83848 PHY** breakout.

For a deep dive into the silicon integration, AHB-to-Wishbone bridge, `SF2SDRTristate` I/O lowering, and BIOS modifications, see [`docs/architecture_and_implementation.md`](docs/architecture_and_implementation.md).

---

## Key Features

* **100 MHz Synchronous MSS & Fabric Architecture:** Runs the hard Cortex-M3 and FPGA Wishbone fabric at a 1:1 synchronous 100 MHz clock (`--sys-clk-freq 100e6`).
* **Hard MSS Memory Integration:** Executes the LiteX BIOS directly from embedded Non-Volatile Memory (**eNVM**, 256 KiB) and maps **eSRAM** blocks (`main_ram` + `sram`, 64 KiB total) for zero-fabric-BRAM firmware execution.
* **SST26VF064B SPI Flash Support (`--with-spi-flash`):**
  * Memory-mapped read aperture (`0x50000000`, 8 MiB) via `FIC_0` Fabric Region 1 in normal mode.
  * `LiteSPIMaster` CSR access for in-system sector/range erase and page programming.
  * Hardware `WP#` (`H14`) and `HOLD#` (`G16`) tie-high logic in 1x SPI mode, and per-bit `BIBUF` tristate lowering (`SF2SDRTristate`) in 4x Quad-SPI mode.
  * Automatic SST26 Global Block-Protection Unlock (`0x98` / `ULBPR` via `SPIFLASH_UNPROTECT`) and non-volatile Configuration Register `IOC` Quad-Enable (`0x35` bit 1 via `SPIFLASH_MODULE_QUAD_ENABLE_WRR_CR1_BIT1`).
* **Opt-In 1x & 4x Execute-In-Place (`--with-spi-flash-xip`):** Maps `spiflash` to `0x70000000` (`FIC_0` Region 2, outside ARMv7-M's `XN` Peripheral window) so Cortex-M3 applications execute `.text` and `.rodata` directly from flash at `0x70020000` (up to **9.0 MiB/s** sequential throughput in `--spi-flash-mode 4x`) while keeping `.data`, `.bss`, `.ramfunc`, and the stack in `MAIN_RAM` (`0x20000000`).
* **Hard MSS MDDR DDR2-400 (`--with-mddr`):** Exposes 64 MiB of external 16-bit DDR2 at `0xA0000000` configured via `FIC_2` (`CoreConfigP` + `CoreResetP`) and `libmddr`.
* **100BASE-TX LiteEth RMII Ethernet (`--with-ethernet`):** Integrates `LiteEthPHYRMII` and `LiteEthMAC` on `FIC_0` (`0x30100000`, 2 RX / 2 TX slots in `RAM1K18` LSRAM) with a Waveshare DP83848 PHY on PMOD + Arduino `SCL` (`T6`), supporting MDIO, ARP, ICMP `ping`, DHCPv4, UDP, and HTTP/TCP.
* **Flexible Libero & OpenOCD Programming Modes:** Supports full bitstream builds, bitstream-only programming (`PROGRAM`), eNVM-only client updates (`UPDATE_ENVM`), and fast JTAG eNVM BIOS updates (`--prog-bios`).
* **Smart Serialboot & Flash Loader (`mpfs-terminal.py`):** Accepts either `.bin` or `.fbi` firmware images, automatically packs or strips the 8-byte LiteX `[length][crc32]` header as needed, and supports RAM boot, RAM staging (`--no-boot`), and `.fbi` packing (`--pack-fbi`).

---

## Measured Memory & Flash Throughput (100 MHz `sys_clk`)

| Memory / Mode | Aperture Base | Calibrated Clock | Sequential Read | Random Read | Sequential Write |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Hard eSRAM0 (`MAIN_RAM`)** | `0x2000_0000` | `100 MHz` (AHB) | `44.9 MiB/s` | — | `54.2 MiB/s` |
| **LiteSPI `1x` (`READ_1_1_1`)** | `0x5000_0000` / `0x7000_0000` | `25 MHz` (`div: 4`) | `2.7 MiB/s` | `1.1 MiB/s` | *(Master CSR)* |
| **LiteSPI `4x` (`READ_1_1_4`)** | `0x5000_0000` / `0x7000_0000` | `25 MHz` (`div: 4`) | **`9.0 MiB/s`** | **`1.3 MiB/s`** | *(Master CSR)* |

---

## Repository Structure

```text
m2s_litex_sdk/
├── docs/
│   └── architecture_and_implementation.md # Detailed Cortex-M3 + LiteX integration guide
├── examples/
│   ├── xip_demo/
│   │   ├── Makefile                       # Standalone XIP build (isolated from litex_bare_metal_demo)
│   │   ├── linker_xip.ld                  # Links .text/.rodata @ 0x70020000, .data/.bss @ 0x20000000
│   │   └── main.c                         # Standalone XIP test application
│   ├── mddr_cli_demo/                     # Standalone MDDR/CoreConfigP diagnostic CLI (serialboot)
│   └── eth_cli_demo/                      # Standalone LiteEth + DP83848 diagnostic CLI (ARP/ICMP/DHCP/UDP/HTTP)
│       ├── Makefile
│       ├── linker.ld
│       ├── main.c
│       └── verify_udp.py                  # Host PC 20-packet UDP round-trip integrity verifier
├── libero/
│   └── build_libero_project.tcl           # Automated Libero SoC project, synthesis, P&R, eNVM & bitstream script
├── litex_sf2/
│   ├── soc_sf2.py                         # SmartFusion2 SoC wrapper, eNVM generator & Libero/OpenOCD runner
│   ├── platforms/
│   │   └── m2s_creative.py                # M2S025-1VF256 pinout, spiflash4x & SF2SDRTristate lowering
│   └── cpu/
│       └── smartfusion2_m3/
│           ├── core.py                    # LiteX CPU definition, FIC_0 AHB-to-Wishbone bridge & memory map
│           ├── mss_config.py              # Hard MSS, CCC/PLL (100 MHz), and FIC_0 Regions 0-2 Tcl generator
│           ├── crt0.S                     # Cortex-M3 Thumb-2 startup, VTOR relocation & _fdata_rom copy
│           ├── system.h                   # CPU barriers, CSR accessors, MMPTR macro & cdelay() inline loop
│           └── irq.h                      # Cortex-M3 NVIC / interrupt helpers
├── targets/
│   ├── future_m2s_creative.py             # Base Creative Board target (SPI Flash + XIP)
│   ├── future_m2s_creative_ddr2.py        # Creative Board target with hard MSS MDDR (DDR2)
│   └── future_m2s_creative_ddr2_eth.py    # Full target with Quad-SPI XIP, MDDR DDR2, and LiteEth RMII
├── mpfs-terminal.py                       # Serial console, SFL RAM uploader & SPI Flash staging utility
└── README.md
```

---

## Prerequisites

1. **Microchip Libero SoC** (tested with Libero SoC v2025.2) with valid license and **FlashPro5** drivers configured.
2. **ARM Bare-Metal Toolchain (`arm-none-eabi-gcc`)** (e.g., Microchip SoftConsole v2021.1+ or xPack GNU Arm Embedded GCC) on your `PATH`.
3. **Python 3.10+ & LiteX Environment** (`litex`, `migen`, `litespi`, `liteeth`, `meson`, `ninja`, `pyserial`) installed inside a virtual environment (e.g., `litex-env`).
4. **OpenOCD** *(optional)* with Microsemi/Microchip Cortex-M3 eNVM support if using `--prog-bios`.

### Editable SDK Installation

Always install the SDK in editable mode from the active repository root (re-run this if you move or rename the repository folder so `CPU_DIRECTORY` resolves `crt0.S` properly):

```bash
cd ~/git/m2s_litex_sdk
pip install -e . --no-build-isolation --no-deps
```

---

## Hardware Architecture & Memory Map

### Cortex-M3 / LiteX Address Map

| Region | Origin | End | Size | Backing Hardware | Attributes |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **`ROM`** | `0x0000_0000` | `0x0003_FFFF` | `256 KiB` | Hard MSS eNVM | `RX`, Cached (LiteX BIOS) |
| **`MAIN_RAM`** | `0x2000_0000` | `0x2000_7FFF` | `32 KiB` | Hard MSS eSRAM0 | `RWX`, Cached (App RAM / `.data` / `.bss`) |
| **`SRAM`** | `0x2000_8000` | `0x2000_FFFF` | `32 KiB` | Hard MSS eSRAM1 | `RWX`, Cached (BIOS `.data`/`.bss`/Stack) |
| **`CSR`** | `0x3000_0000` | `0x3000_FFFF` | `64 KiB` | `FIC_0` Master Window 0 (`io0`) | `RW`, Uncached MMIO CSR Bank |
| **`ETHMAC_RX`** | `0x3010_0000` | `0x3010_0FFF` | `4 KiB` | `FIC_0` Fabric `RAM1K18` (LSRAM) | `RW`, LiteEth RX Slots 0 & 1 (`+0x000`, `+0x800`) |
| **`ETHMAC_TX`** | `0x3010_1000` | `0x3010_1FFF` | `4 KiB` | `FIC_0` Fabric `RAM1K18` (LSRAM) | `RW`, LiteEth TX Slots 0 & 1 (`+0x000`, `+0x800`) |
| **`SPIFLASH` (Normal)** | `0x5000_0000` | `0x507F_FFFF` | `8 MiB` | `FIC_0` Master Window 1 | `RX`, Non-XIP (`XN=1` in ARMv7-M) |
| **`SPIFLASH` (XIP)** | `0x7000_0000` | `0x707F_FFFF` | `8 MiB` | `FIC_0` Master Window 2 | `RX`, Executable External RAM (`XN=0`) |
| **`DDR2` (`--with-mddr`)** | `0xA000_0000` | `0xA3FF_FFFF` | `64 MiB` | Hard MSS MDDR (`x16` DDR2-400) | `RW`, External Bulk RAM |
| **`FLASH_BOOT_ADDRESS`** | `0x5002_0000` / `0x7002_0000` | — | *(Offset `0x20000`)* | SST26VF064B Sector 32+ | `.fbi` (RAM boot) or raw `.bin` (XIP) |

> **Why `0x70000000` is Required for XIP:** In the ARMv7-M fixed default memory map, `0x40000000–0x5FFFFFFF` is the Peripheral region with hardwired Execute-Never (`XN=1`), causing an immediate `IACCVIOL` UsageFault/HardFault on instruction fetch. `0x60000000–0x9FFFFFFF` is External RAM (`XN=0`). Passing `--with-spi-flash-xip` remaps `self.mem_map["spiflash"]` to `0x70000000` (`FIC_0` Region 2).

### Creative Board Key Pin Assignments (`M2S025-1VF256`)

| Peripheral | Signal | VF256 Pin | I/O Standard | Notes |
| :--- | :--- | :--- | :--- | :--- |
| **Clock / Reset** | `clk50` / `DEVRST_N` | `H16` / `M11` | `LVCMOS33` | 50 MHz Osc -> 100 MHz CCC PLL; `M11` dedicated `SYSRESET` |
| **UART (`serial`)** | `tx` / `rx` | `G3` / `H3` | `LVCMOS33` | FTDI USB-UART (`115200 8N1`) |
| **User LEDs** | `user_led[0..3]` | `J16, K16, M16, N16` | `LVCMOS33` | Active indicators / `LedChaser` |
| **User Switches** | `user_btn[0..1]` | `H12` / `H13` | `LVCMOS33` | Pushbuttons `SW2` / `SW3` (`GPIOIn` + IRQ) |
| **SPI Flash (`1x`)** | `cs_n, clk, mosi, miso` | `J12, J14, K12, J13` | `LVCMOS33` | On-board 64-Mbit SST26VF064B (`wp_n=H14`, `hold_n=G16` tied high) |
| **SPI Flash (`4x`)** | `cs_n, clk, dq[0..3]` | `J12, J14, K12, J13, H14, G16` | `LVCMOS33` | Quad-SPI (`IO0..IO3`) via per-bit `SF2SDRTristate` `BIBUF` |
| **Ethernet RMII (`--with-ethernet`)** | `ref_clk, crs_dv, rxd[0..1], tx_en, txd[0..1], mdio, mdc` | `N14, M13, L14, L13, L11, L12, T6, M15, N15` | `LVCMOS33` | Waveshare DP83848 on PMOD + Arduino `SCL` (`T6`); `N14` via `CLKINT` |

---

## XIP & 4x Quad-SPI Implementation Summary

1. **Opt-In 1x / 4x Target Flags (`targets/future_m2s_creative.py`):**
   * `--with-spi-flash-xip` remaps `self.mem_map["spiflash"] = 0x70000000` and defines `SPIFLASH_XIP_ADDRESS = 0x70020000`.
   * `--spi-flash-mode 4x` switches `LiteSPI` to `mode="4x"` with `SST26VF064B(Codes.READ_1_1_4, erase_cmd=Codes.BE_4K)` and exports `SPIFLASH_MODULE_QUAD_ENABLE_WRR_CR1_BIT1 = 1` so `liblitespi` sets bit 1 (`IOC`) of the SST26 Configuration Register (`0x35`).
2. **Per-Bit Bidirectional `BIBUF` Lowering (`litex_sf2/platforms/m2s_creative.py`):**
   * LiteX's generic `InferedSDRTristate` lowers a 4-bit bus into a single multi-bit `TSTriple(4)`, producing `assign spiflash4x_dq = oe ? o : 4'bz;`. Because Verilog reduces a non-zero 4-bit `oe` (`4'b0001` in 1-bit command mode) to boolean `true`, all four `BIBUF` outputs turn on simultaneously—driving `HOLD#` (`dq[3]`) and `MISO` (`dq[1]`) low (`0V`).
   * `SF2SDRTristate` overrides `SDRTristate` in `self.toolchain.special_overrides` to instantiate four independent 1-bit `TSTriple(1)` cells (`SDROutput` + `SDRInput` per bit), allowing 1-bit commands and 4-bit Quad reads to share `dq[3:0]` cleanly.
3. **Upstream LiteX Patches (`/opt/litex/...`):**
   * `liblitespi/spiflash.c`: Adds `spiflash_global_unprotect()` (`WREN 0x06` + `ULBPR 0x98`) before erase/write under `#ifdef SPIFLASH_UNPROTECT`, and uses `SPIFLASH_MODULE_QUAD_ENABLE_WRR_CR1_BIT1` to set `IOC=1` in CR (`0x35`). (Keep `//#define SPIFLASH_DEBUG` commented out for normal builds.)
   * `bios/cmds/cmd_spiflash.c`: Adds the `xipboot` command under `#if defined(SPIFLASH_XIP_ADDRESS) && defined(__arm__)`, validating `[MSP, Reset_Handler]` at `0x70020000`, disabling SysTick/NVIC interrupts, updating `SCB->VTOR`, loading `MSP`, and jumping to `Reset_Handler`.
4. **Vector-Table Link Order (`examples/xip_demo/linker_xip.ld`):**
   * Anchors `*crt0.o(.text)` at offset `0x0` of `.text` so raw `xip_demo.bin` always begins with `g_pfnVectors` (`[0x20008000, 0x7002xxxx | 1]`).

---

## Building & Programming the SoC

### 1. Full SoC Build: 4x Quad-SPI XIP + 64 MiB MDDR DDR2 + LiteEth RMII Ethernet

Use `targets/future_m2s_creative_ddr2_eth.py` to build the complete SoC with Ethernet, DDR2, and Quad-SPI XIP:

```bash
python3 ./targets/future_m2s_creative_ddr2_eth.py \
    --sys-clk-freq 100e6 \
    --with-spi-flash-xip \
    --spi-flash-mode 4x \
    --with-mddr \
    --with-ethernet \
    --eth-ip 192.168.20.74 \
    --remote-ip 192.168.20.94 \
    --build --load --prog-bios
```

> **Note:** `--with-ethernet` and `--with-pmod-gpio` share PMOD pins (`L11`, `L14`, `N14`, `M15`) and cannot be enabled simultaneously.

### 2. Fast BIOS-Only / IP Address Update via OpenOCD (Zero FPGA Flash Wear)

With standard `LiteEthMAC` (`software_debug=False`), `--eth-ip` and `--remote-ip` are software-only constants in `generated/soc.h`. Once the Ethernet bitstream is loaded on the FPGA, changing IP addresses only requires recompiling `bios.bin` and flashing eNVM:

```bash
rm -f build/creative_litex/software/bios/*.o \
      build/creative_litex/software/bios/bios.elf \
      build/creative_litex/software/bios/bios.bin

python3 ./targets/future_m2s_creative_ddr2_eth.py \
    --sys-clk-freq 100e6 \
    --with-spi-flash-xip \
    --spi-flash-mode 4x \
    --with-mddr \
    --with-ethernet \
    --eth-ip 192.168.20.74 \
    --remote-ip 192.168.20.94 \
    --prog-bios
```

### 3. Recommended High-Speed 4x Quad-SPI XIP Mode (Without Ethernet/MDDR)

```bash
rm -rf build/creative_litex/software/liblitespi build/creative_litex/software/bios
python3 ./targets/future_m2s_creative.py \
    --sys-clk-freq 100e6 \
    --with-spi-flash-xip \
    --spi-flash-mode 4x \
    --build
python3 ./targets/future_m2s_creative.py --skip-litex-build --libero-mode PROGRAM
```

### 4. Standard 1x XIP Mode (`0x70000000`, `2.7 MiB/s`)

```bash
rm -rf build/creative_litex/software/liblitespi build/creative_litex/software/bios
python3 ./targets/future_m2s_creative.py --sys-clk-freq 100e6 --with-spi-flash-xip --spi-flash-mode 1x --build
python3 ./targets/future_m2s_creative.py --skip-litex-build --libero-mode PROGRAM
```

### 5. Normal Non-XIP Mode (`0x50000000`, RAM-Shadow `flashboot`)

```bash
python3 ./targets/future_m2s_creative.py --sys-clk-freq 100e6 --with-spi-flash --build
python3 ./targets/future_m2s_creative.py --skip-litex-build --libero-mode PROGRAM
```

*(Tip: Pass `--no-compile-software` when regenerating gateware-only changes to avoid recompiling `picolibc`.)*

---

## Building & Booting Software

### 1. Standalone Ethernet Diagnostic Suite (`examples/eth_cli_demo/` via `serialboot`)

`eth_cli_demo` runs from `main_ram` (`0x20000000`, 32 KiB) and provides board-side MDIO inspection, TX SRAM 32-bit/8-bit tests, DP83848 digital RMII loopback, ARP, ICMP `ping`, DHCPv4 client, UDP echo (`:1234`), and a live HTTP/1.1 dashboard:

```bash
make -C examples/eth_cli_demo clean && make -C examples/eth_cli_demo
python3 mpfs-terminal.py /dev/ttyUSB0 --kernel examples/eth_cli_demo/eth_cli_demo.bin
```

Press **SW1 (`DEVRST_N`)** (or run `serialboot` at `litex>`). At the `eth>` prompt:

```text
eth> diag                   # Verifies ETHMAC TX SRAM (32b/8b), RMII loopback & DP83848 MDIO
eth> dhcp                   # Acquires IP/netmask/gateway automatically from LAN DHCP server
eth> ping 192.168.20.100    # Measures sub-ms ICMP RTT from board
eth> http 8080              # Starts HTTP dashboard + ICMP ping responder + UDP:1234 echo
```

While `http 8080` is running, verify 20-packet UDP round-trip integrity from your host PC:

```bash
python3 examples/eth_cli_demo/verify_udp.py 192.168.20.51 1234
```

### 2. Standalone XIP Demo (`examples/xip_demo/` -> Direct Flash Execution at `0x70020000`)

Compile `xip_demo.bin` using its isolated `Makefile` and `linker_xip.ld`:

```bash
cd ~/git/m2s_litex_sdk/examples/xip_demo
make clean && make BUILD_DIR=../../build/creative_litex
xxd -l 16 build/xip_demo.bin
```

Confirm bytes `0..3` are `00 80 00 20` (`MSP = 0x20008000`) and bytes `4..7` end in `02 70` (`Reset_Handler | 1` in `0x7002xxxx`).

Stage raw `xip_demo.bin` into eSRAM at `0x20001000` (**without** `--pack-fbi`):

```bash
cd ~/git/m2s_litex_sdk
python3 mpfs-terminal.py /dev/ttyUSB0 \
    --kernel examples/xip_demo/build/xip_demo.bin \
    --kernel-adr 0x20001000 \
    --no-boot
```

At `litex>`, run `serialboot` (if not triggered on reset), then erase, write using the hex size printed by `mpfs-terminal.py`, verify, and boot:

```text
flash_erase_range 0x20000 0x8000
flash_write 0x20000 0x20001000 <HEX_SIZE>
mem_read 0x70020000 16
xipboot
```

### 3. Normal Bare-Metal Demo (`litex_bare_metal_demo` -> `.fbi` Copied to RAM)

```bash
rm -rf demo build_demo demo.bin demo.fbi \
       /opt/litex/litex/litex/soc/software/demo/*.d \
       /opt/litex/litex/litex/soc/software/demo/*.o
litex_bare_metal_demo --build-path=build/creative_litex
```

---

## LiteEth RMII Ethernet Bring-Up, Fixes & Technical Explanation

This section documents the hardware pinout, synthesis bottlenecks, Wishbone decoding bugs, and firmware fixes required to achieve stable 100BASE-TX Ethernet on the `M2S025` alongside DDR2 and Quad-SPI XIP.

### 1. Waveshare DP83848 Hardware & Pinout

The design uses all 8 PMOD I/Os plus Arduino `SCL` (`T6`) so no jumper rewiring is needed compared to a standard SmartFusion2 `CORE10100_AHBAPB` pinout. Hardware `RST_N` is omitted and replaced with MDIO software reset (`BMCR` reg `0x00 = 0x8000`).

| Waveshare Signal | VF256 Pin | Header | Direction | LiteEth Resource | SF2 Primitive |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `RMII_CLK` (`50 MHz`) | `N14` | PMOD | Input | `eth_clocks.ref_clk` | `CLKINT` |
| `RMII_CRS_DV` | `M13` | PMOD | Input | `eth.crs_dv` | `SDRInput` |
| `RMII_RXD[0..1]` | `L14`, `L13` | PMOD | Input | `eth.rx_data[0..1]` | `SDRInput` |
| `RMII_TX_EN` | `L11` | PMOD | Output | `eth.tx_en` | `SDROutput` |
| `RMII_TXD[0..1]` | `L12`, `T6` | PMOD / Arduino `SCL` | Output | `eth.tx_data[0..1]` | `SDROutput` |
| `RMII_MDIO` | `M15` | PMOD | Inout | `eth.mdio` | `BIBUF` |
| `RMII_MDC` | `N15` | PMOD | Output | `eth.mdc` | `LVCMOS33` |

*(Ensure the Waveshare `MII_MODE` jumper is closed so DP83848 latches RMII mode at power-up: `RBR` reg `0x17` bit 5 = `1`.)*

### 2. Root Causes & Gateware/Firmware Fixes

1. **External 50 MHz `REF_CLK` Contention & Global Clock Promotion (`CLKINT`):**
   * *Cause:* `LiteEthPHYRMII` defaults to `refclk_cd="eth"`, driving `eth_clocks.ref_clk` as an FPGA output against the Waveshare 50 MHz crystal oscillator. Additionally, `N14` is a regular fabric pad rather than a dedicated CCC clock input.
   * *Fix:* Passed `refclk_cd=None` (input-only), promoted `N14` through an explicit SmartFusion2 `CLKINT` instance onto a low-skew global clock spine (~290 clock loads), and added a `20 ns` (`50 MHz`) SDC period constraint.

2. **Microsemi `SDRInput` / `SDROutput` Lowering:**
   * *Cause:* Upstream `LiteEthPHYRMII` uses Migen `SDRInput`/`SDROutput` specials, which some Microsemi platform backends omit from `special_overrides`.
   * *Fix:* Added `register_sf2_sdr_overrides(platform)` to lower `SDRInput` and `SDROutput` into synchronous D-flip-flops clocked by `dr.clk`.

3. **`M2S025` uSRAM (`RAM64x18`) Overflow (`55 / 34`, 161%) — `READ_FIRST` + `syn_ramstyle="lsram"`:**
   * *Cause:* Libero failed at `compile` with `Number of RAM64x18 modules (55) exceeds the limit (34)` while `RAM1K18` (18-Kbit LSRAM) sat at `2 of 31 (6%)`. Two factors caused this:
     1. Migen's `Memory` defaults to `WRITE_FIRST` (emitting an address-latched combinatorial read), which maps to `RAM64x18` uSRAM instead of synchronous-only `RAM1K18` LSRAM.
     2. Even with `READ_FIRST`, `LiteEthMAC`'s TX slots (`383 x 32`, 8-bit write granularity) are split by Synplify Pro into **8 narrow `383 x 8` memories** per slot. Because each `383 x 8` array is only 3,064 bits, Synplify's area heuristic packed each into 3 `RAM64x18` blocks (`8 × 3 × 2 slots = 48` uSRAMs + `7` small FIFOs = `55 RAM64x18`).
   * *Fix:*
     1. Overrode `BaseSoC.get_fragment()` to switch large synchronous memories (`depth >= 64`, `async_read == False`) from `WRITE_FIRST` to `READ_FIRST` (preserving `async_read=True` FIFOs untouched).
     2. Wrapped `builder.build` (`_build_with_lsram`) to inject `/* synthesis syn_ramstyle = "lsram" */` onto `mac_sram_reader_slot*` and `mac_sram_writer_slot*` in the generated Verilog before Libero runs. This dropped `RAM64x18` usage from **55/34 (161%)** down to **7–8/34 (~23%)** and moved the packet buffers into `RAM1K18`.

4. **`ntxslots=1` Wishbone Decoder Mismatch & TX SRAM Pruning (`MO156`):**
   * *Cause:* Temporarily reducing to `nrxslots=1, ntxslots=1` caused `ETHMAC_TX` (`0x30100800`, word `adr[9] == 1`) to conflict with `LiteEthMACWishboneInterface`'s inner 1-slot decoder (`wishbone_interface_bus_tx_adr[9] == 1'd0`). That tied `wishbone_interface_sram1_we` to constant `0`, causing Synplify Pro to prune the entire TX RAM (`@W: MO156 | removed due to constant propagation`), returning `0xFFFFFFFF` on CPU reads and transmitting all-zero frames.
   * *Fix:* Restored `nrxslots=2, ntxslots=2` (now safely housed in `RAM1K18`). `ETHMAC_TX` aligns to `0x30101000` (`4 KiB`), where `slot0` has `adr[9] == 0` and `slot1` has `adr[9] == 1`, matching the inner decoder cleanly.

5. **Duplicate `execute_target_build()` Ordering with `libmddr`:**
   * *Cause:* Calling `execute_target_build()` before `builder.add_software_package("libmddr", ...)` compiled `bios.elf` without `libmddr.a`.
   * *Fix:* Registered `libmddr` prior to the single `execute_target_build()` call.

6. **`eth_cli_demo` Firmware Fixes:**
   * Updated `libliteeth` calls to `udp_arp_resolve()` and `udp_get_tx_buffer()`, fixed the `g_arp_victim` typo, and updated `cmd_loopback()` to drain **all** queued RX slots (`while (ethmac_sram_writer_ev_pending_read())`) when `nrxslots=2`.

### 3. Verified Ethernet Hardware Results

| Test Stage | Command / Endpoint | Observed Result |
| :--- | :--- | :--- |
| **MDIO & PHY Link** | `phy` | TI DP83848 @ addr `1` (`0x2000:0x5c90`), `BMSR=0x786d`, `PHYSTS=0x0915` (`100M FULL`, `Descrambler=LOCKED`), `RBR=0x0021` (`RMII_MODE=ENABLED`), `RECR=0` |
| **FIC_0 TX SRAM Bus** | `diag` | `ETHMAC TX SRAM (@ 0x30101000): 32-bit=PASS \| 8-bit=PASS (read 0x44332211)` |
| **Layer-2 LAN Sniff** | `sniff 5` | Decoded live ARP Who-Has & IPv4/UDP broadcast frames cleanly |
| **Board-Side ICMP Ping** | `ping 192.168.20.100` | ARP resolved `90:09:d0:62:da:3b`; `4/4` replies in **`0.16–0.24 ms`** |
| **DHCPv4 Client** | `dhcp` | Acquired `192.168.20.51`, mask `255.255.255.128`, gateway `192.168.20.1` (`18000 s` lease) |
| **TCP / HTTP Server** | `http 8080` | Answered ARP for gateway (`192.168.20.1`) & browser (`192.168.20.40`); served live `GET /` and `/favicon.ico` |

---

## Updating Git

```bash
cd ~/git/m2s_litex_sdk
git status
git add README.md docs/architecture_and_implementation.md mpfs-terminal.py \
        litex_sf2/platforms/m2s_creative.py targets/future_m2s_creative.py \
        targets/future_m2s_creative_ddr2_eth.py examples/xip_demo/ examples/eth_cli_demo/
git commit -m "Add LiteEth RMII Ethernet support, LSRAM synthesis fix, eth_cli_demo, and docs"
```

---

## Troubleshooting Quick Reference

| Symptom | Root Cause | Resolution |
| :--- | :--- | :--- |
| **`RAM64x18 (55) exceeds limit (34)` with `--with-ethernet`** | Synplify packs `383x8` TX byte lanes into `RAM64x18` uSRAM instead of `RAM1K18` LSRAM | Keep `READ_FIRST` in `BaseSoC.get_fragment()` and `_build_with_lsram` (`syn_ramstyle="lsram"`) wrapper in `future_m2s_creative_ddr2_eth.py` |
| **ETHMAC TX SRAM reads `0xFFFFFFFF` / `MO156` pruning** | `ntxslots=1` causes outer/inner `adr[9]` Wishbone decoder conflict | Use `nrxslots=2, ntxslots=2` so `ETHMAC_TX` aligns to `0x30101000` |
| **`mem_read` returns `0xcccccccc` & `[ID: 00 00 00 00]` in 4x mode** | Generic `SDRTristate` emitted scalar `oe ? o : 4'bz`, driving `HOLD#` (`dq[3]`) and `MISO` (`dq[1]`) low during 1-bit commands | Register per-bit `SF2SDRTristate` in `self.toolchain.special_overrides[SDRTristate]` in `m2s_creative.py` and rebuild FPGA |
| **`No valid Cortex-M3 XIP vector table` (`MSP=0x4808b508`)** | `xip_demo.bin` starts with Thumb code instead of `g_pfnVectors` | Anchor `*crt0.o(.text)` first inside `.text` in `examples/xip_demo/linker_xip.ld` |
| **`Error: invalid image length 0x20008000` during auto-boot** | Normal `flashboot` expects an 8-byte `.fbi` header at `0x70020000`, sees XIP `MSP` (`0x20008000`) | Expected when a raw XIP image is in flash; type `xipboot` at `litex>` to execute directly |
| **`rialboot: Command not found`** | `--serial-boot` sent `serialboot\n` before `litex>` was idle | Omit `--serial-boot` and type `serialboot` after `litex>` appears |
| **`multiple definition of __gtdf2` when linking XIP** | `-Wl,--whole-archive` pulled all `libcompiler_rt.a` objects | Link with `-Wl,--start-group -lcompiler_rt -lbase -lc -lgcc -Wl,--end-group` |
| **`No rule to make target .../crt0.S`** | Stale `.d` dependency files after moving/renaming SDK path | Re-run `pip install -e . --no-build-isolation --no-deps` and clean stale `.d`/`.o` files |

---

# SmartFusion2 (M2S025) Cortex-M3 & LiteX SoC — Architecture & MDDR Bring-Up Guide

This document provides the complete architectural overview, memory and APB register maps, hardware bring-up log, MDDR build flow, and file modification manifest for running a LiteX SoC with hardware **MDDR (64 MiB DDR2-400)** and **Quad SPI Flash XIP** on the **Future Electronics SmartFusion2 Creative Development Board (`M2S025`)**.

## 1. System Architecture Overview

Unlike soft-CPU LiteX targets (e.g., VexRiscv), the SmartFusion2 SoC pairs the hardened **ARM Cortex-M3 Microcontroller Subsystem (MSS)** with FPGA fabric peripherals generated by LiteX and Libero IP blocks (`CoreConfigP` and `CoreResetP`).

### 1.1 Bus & Clock Topology

```
+-----------------------------------------------------------------------------------+
|                        SmartFusion2 Hardened MSS (100 MHz)                        |
|                                                                                   |
|  +-----------------+     +------------------+     +----------------------------+  |
|  |  ARM Cortex-M3  |---->|   eNVM (256 KiB) |     |   eSRAM (64 KiB Total)     |  |
|  |   (Thumb-2)     |     | 0x00000000 (ROM) |     | 0x20000000: main_ram (32K) |  |
|  +--------+--------+     | 0x60000000 (Prog)|     | 0x20008000: sram / stack   |  |
|           |              +------------------+     +----------------------------+  |
|           +----------------------+------------------------+-----------------------+
|           |                      |                        |                       |
|      FIC_0 (AHB-Lite)       FIC_2 (APB3 Init)       Hardened MDDR Bridge          |
+-----------|----------------------|------------------------|-----------------------+
            |                      |                        |
            v                      v                        v
+-----------------------+  +---------------+        +---------------+
|   LiteX FPGA Fabric   |  |  CoreConfigP  |------->|   MDDR Subsystem
|    (Wishbone Bus)     |  | (0x40020000)  |  APB   |  DDRC / PHY / FIC
|                       |  +-------+-------+        +-------+-------+
| - LiteX UART CSRs     |          |                        | 16-bit DDR2-400
| - Timer0 CSRs         |   CONFIG1_DONE (bit 0)            v
| - LiteEth RMII MAC    |   CONFIG2_DONE (bit 1)    +---------------+
|   (0x30100000, 8 KiB) |          |                | External DDR2 |
| - LiteSPI Quad XIP    |          v                |    64 MiB     |
|   (0x70000000, 8 MiB) |  +---------------+        |  0xA0000000 - |
+-----------------------+  |  CoreResetP   |------->|  0xA3FFFFFF   |
                           |               |        +---------------+
                           +---------------+
                                   |
                              INIT_DONE ---> Synchronized back to CoreConfigP
```

### 1.2 Global Memory Map

| Region | Address Range | Size | Backing Hardware | Usage in LiteX |
| ----- | ----- | ----- | ----- | ----- |
| **`rom`** | `0x00000000` – `0x0003FFFF` | 256 KiB | MSS eNVM (Remapped) | LiteX BIOS execution (`.text`, `.rodata`) |
| **eNVM Prog** | `0x60000000` – `0x6003FFFF` | 256 KiB | MSS eNVM (Physical) | OpenOCD flash programming target |
| **`main_ram`** | `0x20000000` – `0x20007FFF` | 32 KiB | MSS eSRAM Bank 0 | `serialboot` payload execution (`mddr_cli_demo` / `eth_cli_demo`) |
| **`sram`** | `0x20008000` – `0x2000FFFF` | 32 KiB | MSS eSRAM Bank 1 | BIOS `.data`/`.bss` & Cortex-M3 MSP stack (`0x20010000`) |
| **`ethmac`** | `0x30100000` – `0x30101FFF` | 8 KiB | Fabric `RAM1K18` (LSRAM) | LiteEth RX (`0x30100000`) & TX (`0x30101000`) packet slots |
| **`FIC_2` APB** | `0x40020000` – `0x4002FFFF` | 64 KiB | `CoreConfigP` Bridge | MDDR / FDDR / SERDES / `CoreConfigP` configuration |
| **MSS SYSREG** | `0x40038000` – `0x40038FFF` | 4 KiB | Hardened MSS SYSREG | Clock/reset & eNVM protection registers |
| **`spiflash`** | `0x70000000` – `0x707FFFFF` | 8 MiB | SST26VF064B (QSPI) | Quad-mode SPI Flash Execute-in-Place (XIP) via `FIC_0` |
| **`ddr2`** | `0xA0000000` – `0xA3FFFFFF` | 64 MiB | External x16 DDR2 | Bulk external memory (`Linker: False` during boot) |
| **LiteX CSRs** | `0x30000000`+ (via `FIC_0`) | 64 KiB | FPGA Wishbone CSRs | UART, Timer, LiteSPI, LiteEth control/status registers |

## 2. Verified `FIC_2` (`CoreConfigP` & MDDR) Register Map

A critical finding during hardware bring-up was decoding `coreconfigp.v` and probing the live `FIC_2` APB bus (`0x40020000`). Previous assumptions about `CoreConfigP` living at `0x40020004`/`0x40020008` and `MDDR_PHY` starting at `0x40020980` were incorrect and caused Cortex-M3 `HardFault` crashes.

### 2.1 `CoreConfigP` Address Decode (`paddr[16:12]`)

From `CoreConfigP/7.1.100/rtl/vlog/core/coreconfigp.v`:

* **`paddr[13] == 0, paddr[12] == 0` (`0x40020000` – `0x40020FFF`):** Asserts `MDDR_PSEL`.
  * *Important Alias:* Because the MDDR block ignores upper sub-window bits below `0x800`, **`0x40020000` is a direct hardware mirror (alias) of `0x40020800` (`MDDR_DDRC`)**, **not** `CoreConfigP`!
* **`paddr[13] == 0, paddr[12] == 1` (`0x40021000` – `0x40021FFF`):** Asserts `FDDR_PSEL`.
* **`paddr[13] == 1` (`0x40022000` – `0x40022FFF`):** Asserts `int_sel` (**`CoreConfigP` internal registers**).

### 2.2 `CoreConfigP` Internal Registers (Base `0x40022000`)

| Address | `PADDR[4:2]` | Register Name | Bitfields & Hardware Behavior |
| ----- | ----- | ----- | ----- |
| **`0x40022000`** | `3'b000` | `CTRL_REG_1` (R/W) | `bit[0]` = `CONFIG1_DONE`, `bit[1]` = `CONFIG2_DONE`. **Must write `0x3`** to satisfy `CoreResetP`. |
| **`0x40022004`** | `3'b001` | `STATUS_REG` (RO) | `bit[0]` = `INIT_DONE_q2` (from `CoreResetP`), `bit[1]` = `SDIF_RELEASED_q2`. |
| **`0x4002200C`** | `3'b011` | `CFG_STATUS` (RO) | `bit[5]` = `MDDR_IN_USE` (reads `0x00000020` when MDDR is enabled). |
| **`0x40022010`** | `3'b100` | `SOFT_RESET` (R/W) | `bit[3]` = `SOFT_MDDR_DDR_AXI_S_CORE_RESET`. |
| **`0x40022014`** | `3'b101` | `VERSION` (RO) | Reads `0x00070000` (CoreConfigP v7.0). |

### 2.3 MDDR APB Register Map (`0x40020800` – `0x40020CFC`)

All accesses **must be 32-bit aligned word accesses (`ldr`/`str`)**. Byte-wide accesses (such as LiteX's default `mem_read` console command) or accesses into unmapped gaps assert `MDDR_PSLVERR`, triggering a Cortex-M3 BusFault.

| Block | Address Range | Status | Details |
| ----- | ----- | ----- | ----- |
| **DDRC Config + Status** | `0x40020800` – `0x40020944` | `OK` | **57 config regs** (`0x40020800`–`0x400208E0`) + 25 read-only status/ECC regs. |
| *Unmapped Gap 1* | `0x40020948` – `0x400209FC` | `FAULT` | Asserts `PSLVERR` (old `0x40020980` `PHY_BASE` faulted here). |
| **PHY BIST Registers** | `0x40020A00` – `0x40020A18` | `OK` | **7 BIST regs** (`DYN_BIST_TEST_CR` .. `SHIFT_PATTERN_3_CR`). Omitted from config array. |
| **PHY Config Registers** | **`0x40020A1C`** – `0x40020B1C` | `OK` | **65 config regs** starting at `MDDR_PHY_LOOPBACK_TEST_CR` (`0x40020A00 + 7*4`). |
| **PHY Status Registers** | `0x40020B20` – `0x40020BC8` | `OK` | 43 read-only leveling/DLL status registers. |
| *Unmapped Gap 2* | `0x40020BCC` – `0x40020BFC` | `FAULT` | Asserts `PSLVERR`. |
| **FIC-64 Registers** | **`0x40020C00`** – `0x40020CFC` | `OK` | **11 config regs** starting at `MDDR_DDR_FIC_NB_ADDR_CR` (`0x40020C00`). |

## 3. Chronological Debugging & Root-Cause Summary

1. **Silent Boot Hang (`crt0.S` Pre-UART HardFault):**
   * *Symptom:* Calling `sf2_mddr_init()` inside `crt0.S` before `main()` prevented the LiteX banner from appearing on `/dev/ttyUSB0`.
   * *Diagnosis:* Halting via OpenOCD revealed `xPSR = 0x81000003` (`HardFault`), `PC = 0x00000204` (`Default_Handler`), and `CFSR = 0x00000400` (`IMPRECISERR` due to Cortex-M3 write buffering). Setting `ACTLR.DISDEFWBUF` (`mww 0xE000E008 2`) converted it into a synchronous `PRECISERR` (`CFSR = 0x00008200`) with exact fault address **`BFAR = 0x40020980`**.
   * *Architectural Fix:* Removed `sf2_mddr_init` from `crt0.S` so the SoC always boots cleanly to `main()` using internal eNVM/eSRAM, and moved MDDR initialization into C **after** UART initialization.

2. **Interactive RAM-Resident Bring-Up Tool (`examples/mddr_cli_demo`):**
   * Built a freestanding 8 KiB CLI utility uploaded via `serialboot` to `main_ram` (`0x20000000`).
   * Relocated `SCB->VTOR` to a 512-byte-aligned RAM vector table and wrapped memory operations in Thumb-2 `safe_read32`/`safe_write32` routines (`ACTLR.DISDEFWBUF` + fault trampoline) so `PSLVERR` faults print `CFSR`/`BFAR` and return cleanly to the `mddr>` prompt instead of crashing the CPU.

3. **Repeated Keystroke Bug in Freestanding UART Polling:**
   * *Symptom:* Pressing a single key (`s` or `t`) echoed 95 times in `mddr_cli_demo`.
   * *Root Cause:* `#ifdef UART_EV_RX` in `main.c` evaluated to false because `<libbase/uart.h>` wasn't included, compiling out `uart_ev_pending_write()`. Without clearing bit 1 (`CSR_UART_EV_PENDING_RX_OFFSET`), LiteX's UART never popped the front byte from its RX FIFO.
   * *Fix:* Changed `con_getc()` to unconditionally execute `uart_ev_pending_write(1U << CSR_UART_EV_PENDING_RX_OFFSET);`.

4. **Resolving MDDR & `CoreConfigP` Base Offsets:**
   * Using `probe 0x40020800 0x40020d00`, confirmed the `0x200`-aligned MDDR sub-blocks and calculated `SF2_MDDR_PHY_BASE = 0x40020A1C` (skipping the 7 PHY BIST registers at `0x40020A00..0x40020A18`) and `SF2_MDDR_FIC_BASE = 0x40020C00`.
   * Proved `0x40020000` mirrored `0x40020800`, then inspected `coreconfigp.v` to locate `CTRL_REG_1` at **`0x40022000`** and `STATUS_REG` at **`0x40022004`**.

5. **`INIT_DONE` Timeout (`CONFIG1_DONE` vs. `CONFIG2_DONE`):**
   * *Symptom:* Writing `0x1` (`CONFIG1_DONE`) to `0x40022000` brought DDR2 memory online at `0xA0000000`, but `INIT_DONE` (`0x40022004`) stayed `0x00000000`.
   * *Root Cause:* `sf2_clk_rst.v` wires **both** `CONFIG1_DONE` and `CONFIG2_DONE` from `CoreConfigP` into `CoreResetP`. `CoreResetP` holds `INIT_DONE` low until both configuration phases are marked complete.
   * *Fix:* Writing **`0x3UL`** (`CONFIG1_DONE | CONFIG2_DONE`) to `0x40022000` immediately asserted `INIT_DONE = 0x00000001` at `0x40022004`.

6. **Full 64 MiB Hardware Verification:**
   * Verified 32-bit walking-1, individual 8-bit byte lanes (`mwb`/`mb`), alternating patterns (`0x55AA55AA`/`0xAA55AA55`), address-as-data (`addr ^ 0xA5A55A5A`), and non-aliasing bank/row/column boundary writes across the entire 64 MiB range (`0xA0000000` – `0xA3FFFFFF`) with **0 errors**.

## 4. Modified & Created Files Manifest

### 4.1 Files Inside This Repository (`m2s_litex_sdk`)

#### 1. `litex_sf2/cpu/smartfusion2_m3/crt0.S`
* **Change:** Removed early assembly call (`.extern sf2_mddr_init` / `blx r0`) prior to `bl main`.
* **Reason:** The SoC boots out of internal eNVM (`0x00000000`) and eSRAM (`0x20000000`), so DDR2 is not required for C runtime startup. Removing MDDR init from `crt0.S` guarantees UART comes up first and prevents pre-console HardFault lockups.

#### 2. `litex_sf2/software/libmddr/mddr_init.c`
* **Changes:**
  * Updated `CoreConfigP` macros from `0x40020004` / `0x40020008` to verified `int_sel` addresses:
    * `SF2_CORECONFIGP_CONFIG_DONE` $\rightarrow$ `0x40022000UL`
    * `SF2_CORECONFIGP_INIT_DONE` $\rightarrow$ `0x40022004UL`
  * Updated MDDR APB base macros to match hardware decode and skip the 7 PHY BIST registers:
    * `SF2_MDDR_DDRC_BASE` $\rightarrow$ `0x40020800UL` (57 registers)
    * `SF2_MDDR_PHY_BASE` $\rightarrow$ `0x40020A1CUL` (65 registers, starting at `LOOPBACK_TEST_CR`)
    * `SF2_MDDR_FIC_BASE` $\rightarrow$ `0x40020C00UL` (11 registers)
  * Changed configuration completion write from `0x1UL` to **`0x3UL`** (`CONFIG1_DONE | CONFIG2_DONE`) so `CoreResetP` asserts `INIT_DONE`.

#### 3. `examples/mddr_cli_demo/` *(New Standalone Diagnostic & Bring-Up Suite)*
* **`main.c`:** Freestanding interactive CLI (`status`, `probe`, `setbase`, `init`, `mr`, `mw`, `mb`, `mwb`, `mtest`, `reboot`) running from `main_ram` (`0x20000000`). Includes RAM vector table relocation (`SCB->VTOR`), unconditional `uart_ev_pending_write(1U << CSR_UART_EV_PENDING_RX_OFFSET)` RX FIFO pop, and verified default MDDR/`CoreConfigP` addresses (`0x40022000`, `0x40022004`, `0x40020800`, `0x40020A1C`, `0x40020C00`, and `CONFIG_DONE = 0x3`).
* **`safe_access.S`:** Thumb-2 `safe_read32`, `safe_write32`, `safe_read8`, `safe_write8`, and `mddr_fault_trampoline` using `ACTLR.DISDEFWBUF` for non-fatal synchronous BusFault catching.
* **`sys_config_mddr_define.h`:** Libero-exported DDR2-400 (16-bit, 64 MiB) register values for the Creative Board.
* **`linker.ld` & `Makefile`:** Links code into `main_ram` (`0x20000000`), places stack at `_fstack` (`0x20010000`), and passes `-DNO_MDDR_INIT`.

#### 4. `targets/future_m2s_creative_ddr2_eth.py` & `examples/eth_cli_demo/` *(LiteEth RMII Integration)*
* **`targets/future_m2s_creative_ddr2_eth.py`:** Full SoC target integrating `LiteEthPHYRMII` (`CLKINT` on `N14`, `refclk_cd=None`), `SDRInput`/`SDROutput` lowering, `READ_FIRST` memory conversion in `get_fragment()`, and `_build_with_lsram` (`syn_ramstyle="lsram"`) post-processing for `RAM1K18` inference.
* **`examples/eth_cli_demo/`:** Standalone `serialboot` Ethernet verification suite (`diag`, `loopback`, `phy`, `phyreset`, `ip`, `arp`, `ping`, `dhcp`, `udpsend`, `rawtx`, `sniff`, `http`) plus `verify_udp.py`.

### 4.2 External LiteX Repository File (Outside `m2s_litex_sdk`)

> **Important:** Because this file resides in your global/environment LiteX installation (`/opt/litex/litex/...`), keep a backup patch (`git diff` inside `/opt/litex/litex`) if you update LiteX in the future.

#### 1. `/opt/litex/litex/litex/soc/software/bios/main.c`
* **Changes Made:**
  1. **Prototype Declaration:** Added `#ifdef DDR2_BASE` $\rightarrow$ `extern int sf2_mddr_init(void);` at the top of `main.c` (pulls `mddr_init.o` automatically from `libmddr.a` when linked).
  2. **SoC Banner Reporting:** Added a `DDR2:` size and base address printout (`64.0MiB @ 0xa0000000`) under `#ifndef CONFIG_BIOS_NO_PROMPT` right after `MAIN RAM`.
  3. **Post-UART Automatic MDDR Initialization & Self-Test:** Added `sf2_mddr_init()` right after `spiflash_init()` and before `init_dispatcher()` / `boot_sequence()`:
     ```c
     #ifdef DDR2_BASE
         printf("Initializing MDDR DDR2 @ 0x%08lx...\n", (unsigned long)DDR2_BASE);
         if (sf2_mddr_init() == 0) {
             printf("MDDR OK\n");
             memtest((unsigned int *)DDR2_BASE, min((unsigned int)DDR2_SIZE, (unsigned int)MEMTEST_DATA_SIZE));
             memspeed((unsigned int *)DDR2_BASE, min((unsigned int)DDR2_SIZE, (unsigned int)MEMTEST_DATA_SIZE), false, 0);
         } else {
             printf("MDDR initialization failed (INIT_DONE timeout)\n");
         }
         printf("\n");
     #endif
     ```
* **Design Rationale:** Running here ensures UART console output is active, SPI Flash XIP is initialized, `sdr_ok` is **not** cleared if DDR2 ever fails (preserving `serialboot` and the `litex>` recovery console), and DDR2 is fully calibrated and tested before any payload boots.

## 5. MDDR Gateware & Software Build Architecture

Enabling `--with-mddr` in `targets/future_m2s_creative_ddr2.py` (or `targets/future_m2s_creative_ddr2_eth.py`) triggers both hardware (Libero SmartDesign + FPGA fabric) and software (`libmddr` + LiteX BIOS) build steps:

### 5.1 What `--with-mddr` Generates Under the Hood

1. **MSS & SmartDesign Generation (`litex_mss_config.tcl` / `sf2_clk_rst.v`):**
   * Configures the hardened MSS MDDR controller for **16-bit DDR2-400** and exposes the **`FIC_2` APB3 initialization bus** (`0x40020000`).
   * Instantiates **`CoreConfigP`** (bridging `FIC_2_APB_MASTER` to `MDDR_APB_SLAVE` and providing internal handshake registers at `0x40022000`) and **`CoreResetP`** (managing power-on reset sequencing, `CONFIG1_DONE`/`CONFIG2_DONE`, and `INIT_DONE`).
   * Routes physical DDR2 I/O pads (`MDDR_ADDR`, `MDDR_BA`, `MDDR_DQ`, `MDDR_DQS`, `MDDR_DM_RDQS`, `MDDR_CLK`, `MDDR_CKE`, `MDDR_CS_N`, `MDDR_ODT`, `MDDR_RAS_N`, `MDDR_CAS_N`, `MDDR_WE_N`, `MDDR_RESET_N`) directly to the hardened MSS DDR I/O bank.
2. **LiteX Memory Region & Header Generation:**
   * Registers the external `ddr2` region (`0xA0000000`, size `0x04000000` / 64 MiB) with `Linker: False` so BIOS code/data stay in on-chip eNVM/eSRAM while emitting `DDR2_BASE` and `DDR2_SIZE` into `build/creative_litex/software/include/generated/mem.h`.
3. **`libmddr` Static Library Compilation (`build/creative_litex/software/libmddr/libmddr.a`):**
   * Compiles `litex_sf2/software/libmddr/mddr_init.c` against the Libero-exported DDR2 timing header (`sys_config_mddr_define.h`), producing `mddr_init.o` archived into `libmddr.a` and linked into `bios.elf`.

### 5.2 Prerequisites & Environment Setup

Ensure the following tools are active in your shell before building:
* **LiteX Python Environment:** `conda activate litex-env` (or your `venv`)
* **ARM Bare-Metal Toolchain:** `arm-none-eabi-gcc`, `arm-none-eabi-objcopy`, `arm-none-eabi-nm` in `$PATH`
* **Microchip Libero SoC:** `libero` in `$PATH` (required when passing `--build` / `--load` for FPGA synthesis, place-and-route, and FlashPro bitstream programming)
* **Microchip SoftConsole OpenOCD:** `/opt/microchip/SoftConsole/SoftConsole-v2022/openocd/bin/openocd` (used by `--prog-bios` to program `bios.bin` into eNVM at `0x60000000` via FlashPro JTAG)

### 5.3 Full Hardware + MDDR Gateware + BIOS Build (First-Time or Gateware Change)

Whenever you enable `--with-mddr` for the first time—or change clock frequencies, SPI Flash modes, or FPGA fabric peripherals—you **must** rebuild and program the FPGA fabric alongside the BIOS. Otherwise, `FIC_2` (`CoreConfigP`) and the MDDR controller will not be active in silicon:

```bash
# Full build: generates LiteX RTL + Libero SmartDesign (MDDR/CoreConfigP/CoreResetP),
# compiles libmddr.a + bios.bin, synthesizes bitstream, programs FPGA (--load),
# and flashes eNVM BIOS (--prog-bios):
python3 ./targets/future_m2s_creative_ddr2.py \
    --sys-clk-freq 100e6 \
    --with-spi-flash-xip \
    --spi-flash-mode 4x \
    --with-mddr \
    --build \
    --load \
    --prog-bios
```

> **Note:** If `--load` is not supported directly by your wrapper script version, run with `--build` first, program the generated `.stp` / `.job` bitstream from `build/creative_litex/libero_prj/` via Libero / FlashPro Express, and then run with `--prog-bios`.

### 5.4 Software-Only Rebuild (`libmddr` & LiteX BIOS Only — Fast Iteration)

Once the `--with-mddr` FPGA bitstream is programmed into the M2S025 fabric, changes to `mddr_init.c` or `/opt/litex/litex/litex/soc/software/bios/main.c` **do not** require rerunning Libero. Omit `--build` and `--load`, clean cached `libmddr` artifacts, and run `--prog-bios`:

```bash
# 1. Remove cached libmddr archive so make recompiles mddr_init.o
rm -f build/creative_litex/software/libmddr/mddr_init.o \
      build/creative_litex/software/libmddr/libmddr.a

# 2. Rebuild software libraries + bios.bin and flash to eNVM (0x60000000)
python3 ./targets/future_m2s_creative_ddr2.py \
    --sys-clk-freq 100e6 \
    --with-spi-flash-xip \
    --spi-flash-mode 4x \
    --with-mddr \
    --prog-bios

# 3. Verify sf2_mddr_init and DDR2_BASE were compiled and linked into bios.elf
grep -E "DDR2_BASE|DDR2_SIZE" build/creative_litex/software/include/generated/mem.h
arm-none-eabi-nm build/creative_litex/software/bios/bios.elf | grep sf2_mddr_init
```

## 6. Console Verification & Diagnostic Workflows

### 6.1 Boot Verification & Full 64 MiB DDR2 Test

Open the serial terminal on `/dev/ttyUSB0`:

```bash
python3 mpfs-terminal.py /dev/ttyUSB0
```

Press **SW1 (`DEVRST_N`)** on the Creative Board. You should see the updated SoC banner and automatic MDDR bring-up output:
* `DDR2: 64.0MiB @ 0xa0000000` in the `-- SoC --` section
* `Initializing MDDR DDR2 @ 0xa0000000...` followed by `MDDR OK`, `Memtest OK`, and `Memspeed` in the `-- Initialization --` section

At the `litex>` prompt, run a full 64 MiB memory sweep and throughput benchmark at native bus speed:

```text
litex> mem_test 0xa0000000 0x4000000
litex> mem_speed 0xa0000000 0x400000
```

### 6.2 Building & Booting the Standalone `mddr_cli_demo` App via `serialboot`

If you want to test custom DDR2 timing parameters, probe APB registers safely without crashing on `PSLVERR`, or run walking-bit/byte-lane diagnostics from `main_ram` (`0x20000000`) without touching eNVM:

```bash
# 1. Build examples/mddr_cli_demo/mddr_cli_demo.bin (~8 KiB)
make -C examples/mddr_cli_demo

# 2. Upload over UART via LiteX serialboot
python3 mpfs-terminal.py /dev/ttyUSB0 --kernel examples/mddr_cli_demo/mddr_cli_demo.bin
```

Press **SW1 (`DEVRST_N`)** (or run `serialboot` at `litex>`), then run commands interactively at the `mddr>` prompt:

```text
mddr> status
mddr> init
mddr> mtest 0xa0000000 0x100000
mddr> reboot
```