# LiteX SoC SDK for Microchip SmartFusion2 (`m2s_litex_sdk`)

A LiteX SoC integration and build framework targeting the **Microchip SmartFusion2 M2S025-1VF256 Future Electronics Creative Board**. This SDK pairs the hard **100 MHz ARM Cortex-M3 Microcontroller Subsystem (MSS)** with soft LiteX Wishbone peripherals in the FPGA fabric over the `FIC_0` AHB-Lite bridge, including full memory-mapped and master-mode support for the on-board **64-Mbit SST26VF064B SPI Serial Flash**.

---

## Key Features

* **100 MHz Synchronous MSS & Fabric Architecture:** Runs the hard Cortex-M3 and FPGA Wishbone fabric at a 1:1 synchronous 100 MHz clock (`--sys-clk-freq 100e6`).
* **Hard MSS Memory Integration:** Executes the LiteX BIOS directly from embedded Non-Volatile Memory (**eNVM**, 256 KiB) and maps **eSRAM** blocks (`main_ram` + `sram`, 64 KiB total) for zero-fabric-BRAM firmware execution.
* **SST26VF064B SPI Flash Support (`--with-spi-flash`):**
  * Memory-mapped read aperture (`0x50000000`, 8 MiB) via `FIC_0` Fabric Region 1.
  * `LiteSPIMaster` CSR access for in-system sector/range erase and page programming.
  * Hardware `WP#` (`H14`) and `HOLD#` (`G16`) tie-high logic in 1x SPI mode.
  * Automatic SST26 Global Block-Protection Unlock (`0x98` / `ULBPR` via `SPIFLASH_UNPROTECT`).
* **Flexible Libero & OpenOCD Programming Modes:** Supports full bitstream builds, bitstream-only programming (`PROGRAM`), eNVM-only client updates (`UPDATE_ENVM`), and fast JTAG eNVM BIOS updates (`--prog-bios`) that preserve FPGA fabric flash cycles.
* **Smart Serialboot & Flash Loader (`mpfs-terminal.py`):** Accepts either `.bin` or `.fbi` firmware images, automatically packs or strips the 8-byte LiteX `[length][crc32]` header as needed, and supports RAM boot, RAM staging (`--no-boot --pack-fbi`), and direct SFL flash programming (`--flash`).

---

## Repository Structure

```text
m2s_litex_sdk/
├── libero/
│   └── build_libero_project.tcl       # Automated Libero SoC project, synthesis, P&R, eNVM & bitstream script
├── litex_sf2/
│   ├── soc_sf2.py                     # SmartFusion2 SoC wrapper, eNVM generator & Libero/OpenOCD runner
│   ├── mss_config.py                  # Hard MSS, CCC/PLL (100 MHz), and FIC_0 Tcl configuration generator
│   ├── platforms/
│   │   └── m2s_creative.py            # M2S025-1VF256 Creative Board pin constraints & I/O definitions
│   └── cpu/
│       └── smartfusion2_m3/
│           ├── core.py                # LiteX CPU definition, FIC_0 AHB-to-Wishbone bridge & memory map
│           ├── crt0.S                 # Cortex-M3 Thumb-2 startup & vector table
│           ├── system.h               # CPU barriers, CSR accessors, MMPTR macro & cdelay() inline loop
│           └── irq.h                  # Cortex-M3 NVIC / interrupt helpers
├── targets/
│   └── future_m2s_creative.py         # Top-level BaseSoC target script & CLI entry point
├── mpfs-terminal.py                   # Serial console, SFL RAM uploader & SPI Flash programming utility
└── readme.md
```

---

## Prerequisites

1. **Microchip Libero SoC** (tested with Libero SoC v2025.2) with valid Silver/Gold license and **FlashPro5** drivers configured.
2. **ARM Bare-Metal Toolchain (`arm-none-eabi-gcc`)** (e.g., from Microchip SoftConsole v2021.1+ or xPack GNU Arm Embedded GCC) on your `PATH`.
3. **Python 3.10+ & LiteX Environment** (`litex`, `migen`, `litespi`, `meson`, `ninja`, `pyserial`) installed inside a virtual environment (e.g., `litex-env`).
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
| **`MAIN_RAM`** | `0x2000_0000` | `0x2000_7FFF` | `32 KiB` | Hard MSS eSRAM0 | `RWX`, Cached (App Execution RAM) |
| **`SRAM`** | `0x2000_8000` | `0x2000_FFFF` | `32 KiB` | Hard MSS eSRAM1 | `RWX`, Cached (BIOS `.data`/`.bss`/Stack) |
| **`CSR`** | `0x3000_0000` | `0x3000_FFFF` | `64 KiB` | `FIC_0` Master Window 0 (`io0`) | `RW`, Uncached MMIO CSR Bank |
| **`SPIFLASH`** | `0x5000_0000` | `0x507F_FFFF` | `8 MiB` | `FIC_0` Master Window 1 | `RX`, Memory-Mapped SST26VF064B |
| **`FLASH_BOOT_ADDRESS`** | `0x5002_0000` | — | *(Offset `0x20000`)* | SST26VF064B Sector 32+ | `.fbi` Header + Bootable App Image |

> **Note on `FIC_0` Windows:** `0x3000_0000–0x3FFF_FFFF` (`USE_FAB_REGION_0`) and `0x5000_0000–0x5FFF_FFFF` (`USE_FAB_REGION_1`) are distinct 256 MB AHB apertures routed across the 32-bit `FIC_0` bus to LiteX's Wishbone decoder (`0x4000_0000` remains reserved for internal MSS APB peripherals). `0x3000_0000` is registered in `SmartFusion2M3.io_regions` for uncached CSRs, while `0x5000_0000` is kept outside `io_regions` so LiteX allows cached/memory-mapped `LiteSPI` regions.

### Creative Board Key Pin Assignments (`M2S025-1VF256`)

| Peripheral | Signal | VF256 Pin | I/O Standard | Notes |
| :--- | :--- | :--- | :--- | :--- |
| **Clock / Reset** | `clk50` / `DEVRESET_N` | `H16` / `M11` | `LVCMOS33` | 50 MHz Osc -> 100 MHz CCC PLL; `M11` dedicated reset |
| **UART (`serial`)** | `tx` / `rx` | `G3` / `H3` | `LVCMOS33` | FTDI USB-UART (`115200 8N1`) |
| **User LEDs** | `user_led[0..3]` | `J16, K16, M16, N16` | `LVCMOS33` | Active indicators / `LedChaser` |
| **User Switches** | `user_sw1` / `user_sw2` | `H12` / `H13` | `LVCMOS33` | Active-high pushbuttons |
| **SPI Flash (1x)** | `cs_n, clk, mosi, miso` | `J12, J14, K12, J13` | `LVCMOS33` | On-board 64-Mbit SST26VF064B |
| **SPI Flash Prot** | `wp_n` / `hold_n` | `H14` / `G16` | `LVCMOS33` | Driven high (`1`) in fabric during 1x SPI operation |

---

## Upstream LiteX Compatibility Notes (SST26VF064B)

Microchip's **SST26VF064B** powers up with all blocks write-protected in its Block-Protection Register (BPR). Unlike legacy `WRSR` unlocks, SST26 requires the dedicated **Global Block-Protection Unlock (`0x98` / `ULBPR`)** command preceded by `WREN (0x06)`:

1. **`liblitespi/spiflash.c`:** Ensure `spiflash_global_unprotect()` is compiled when `#ifdef SPIFLASH_UNPROTECT` is defined and invoked inside `spiflash_erase_range()` and `spiflash_write_stream()` (the Creative target automatically emits `#define SPIFLASH_UNPROTECT 1` in `generated/soc.h`).
2. **`bios/cmds/cmd_spiflash.c`:** Guard the write/erase command handlers with `#if (defined CSR_SPIFLASH_BASE) && (defined CSR_SPIFLASH_MASTER_CS_ADDR)` if you ever build master-only SPI configurations without a memory-mapped flash aperture.

---

## Building & Programming the SoC

### 1. Full Gateware + BIOS Build (100 MHz + SPI Flash)

Generates LiteX Verilog, MSS Tcl configuration, `picolibc`, `liblitespi`, and `bios.bin`, then runs Libero Synthesis, Place-and-Route, Timing Verification, and Bitstream export (`.ppd`):

```bash
python3 ./targets/future_m2s_creative.py \
    --sys-clk-freq 100e6 \
    --with-spi-flash \
    --build
```

*(Tip: If you modify `system.h` or `spiflash.c` later, clear only `rm -rf build/creative_litex/software/liblitespi build/creative_litex/software/bios` rather than `software/libc` so you don't wait for the 1,047-file `picolibc` Ninja compile to repeat.)*

### 2. Program the Already-Built Bitstream (No Rebuild)

Close any open serial terminal (`mpfs-terminal.py` / `litex_term`), then program both the FPGA fabric and eNVM BIOS from the existing Libero project:

```bash
python3 ./targets/future_m2s_creative.py \
    --skip-litex-build \
    --libero-mode PROGRAM
```

### 3. Update BIOS Only (Preserve FPGA Flash Cycles)

If you only changed C firmware/BIOS code without altering Verilog gateware:

```bash
# Regenerate bios.bin (~3 seconds, no Libero synthesis)
rm -rf build/creative_litex/software/liblitespi build/creative_litex/software/bios
python3 ./targets/future_m2s_creative.py --sys-clk-freq 100e6 --with-spi-flash

# Option A: Fast eNVM update via OpenOCD
python3 ./targets/future_m2s_creative.py --skip-litex-build --prog-bios

# Option B: Refresh eNVM client & program via Libero without re-synthesizing
python3 ./targets/future_m2s_creative.py \
    --sys-clk-freq 100e6 \
    --with-spi-flash \
    --skip-litex-build \
    --no-libero-clean \
    --libero-mode UPDATE_ENVM
```

---

## Verifying SPI Flash in the LiteX BIOS Console

Connect to the board at `115200` baud:

```bash
python3 mpfs-terminal.py /dev/ttyUSB0
```

Press the reset switch (**DEVRST_N**) and verify the boot log:
* `CPU: Microchip SmartFusion2 Cortex-M3 (Minimal FIC_0) @ 100MHz`
* `Initializing sst26vf064b SPI Flash @0x50000000...`

At the `litex>` prompt, you can inspect regions and test erase/write/readback manually:

```text
litex> mem_list
litex> flash_erase_range 0x0 0x1000
litex> mem_write 0x20001000 0xdeadbeef 8
litex> flash_write 0x0 0x20001000 32
litex> mem_read 0x50000000 32
```

---

## Building & Booting Bare-Metal Firmware from SPI Flash (`0x50020000`)

LiteX's `flashboot` reads from `FLASH_BOOT_ADDRESS` (`0x50020000`, flash offset `0x20000`), validates an 8-byte little-endian `.fbi` header (`[uint32_t length][uint32_t crc32]`), copies the application payload to `MAIN_RAM` (`0x20000000`), verifies the CRC32, and jumps to the application.

### Step 1: Compile the Bare-Metal Application (`demo.bin`)

Clean any cached dependency files from prior paths and run `litex_bare_metal_demo`:

```bash
rm -rf demo build_demo demo.bin demo.fbi \
       /opt/litex/litex/litex/soc/software/demo/*.d \
       /opt/litex/litex/litex/soc/software/demo/*.o

litex_bare_metal_demo --build-path=build/creative_litex
```

*(Optional: `mpfs-terminal.py` accepts raw `demo.bin` directly and generates the little-endian `.fbi` header automatically in memory, or you can generate `demo.fbi` on disk manually with `python3 -m litex.soc.software.crcfbigen demo.bin -o demo.fbi --little`.)*

### Step 2: Load Firmware to RAM or Program to SST26VF064B

`mpfs-terminal.py` supports three workflows with either `demo.bin` or `demo.fbi`:

#### Workflow A — Direct RAM Boot (Test Before Flashing)
Loads `demo.bin` (or auto-strips `demo.fbi`) into `0x20000000` and jumps immediately:
```bash
python3 mpfs-terminal.py /dev/ttyUSB0 --kernel demo.bin --serial-boot
```

#### Workflow B — Direct SPI Flash Programming (`--flash`)
*Requires custom `SFL_CMD_FLASH (0x03)` / `SFL_CMD_DONE (0x04)` support in `bios/boot.c`.* Automatically prepends the 8-byte little-endian `.fbi` header if given `demo.bin` and programs flash offset `0x00020000`:
```bash
python3 mpfs-terminal.py /dev/ttyUSB0 --kernel demo.bin --flash --serial-boot
```

#### Workflow C — RAM Staging + BIOS `flash_write` (Works with Stock Upstream `boot.c`)
Uploads `demo.bin` (with an auto-prepended 8-byte `.fbi` header via `--pack-fbi`) or `demo.fbi` into RAM at `0x20001000` without jumping, then prints the exact `flash_erase_range` and `flash_write` commands for your image size:
```bash
python3 mpfs-terminal.py /dev/ttyUSB0 \
    --kernel demo.bin \
    --kernel-adr 0x20001000 \
    --no-boot \
    --pack-fbi \
    --serial-boot
```
Then paste the two printed commands at the `litex>` prompt, for example:
```text
litex> flash_erase_range 0x20000 0x4000
litex> flash_write 0x20000 0x20001000 <PRINTED_HEX_SIZE>
```

### Step 3: Cold-Boot Verification

Test immediate execution from SPI flash at the BIOS prompt:
```text
litex> flashboot
```
Or open `python3 mpfs-terminal.py /dev/ttyUSB0` with no `--kernel` argument and press **DEVRST_N** on the board. After the ~1-second `serialboot` timeout, the LiteX BIOS automatically falls through to `Booting from flash...`, copies the verified image from `0x50020000` to `0x20000000`, and launches `litex-demo-app>`.

---

## Troubleshooting Quick Reference

| Symptom | Root Cause | Resolution |
| :--- | :--- | :--- |
| **`PDC-01: port name doesn't exist... spiflash_hold_n`** | `hold_n` was bundled in `spiflash` 1x resource and optimized away by Synplify | Define `spiflash_wp_n` (`H14`) & `spiflash_hold_n` (`G16`) as standalone resources and drive `.eq(1)` in `BaseSoC` |
| **`spiflash Region in IO region, it can't be cached`** | `0x50000000` was listed in `SmartFusion2M3.io_regions` | Keep only `{0x30000000: 0x10000000}` in `io_regions` and `"spiflash": 0x50000000` in `mem_map` |
| **Boot freezes at `Initializing ... SPI Flash @0x00800000`** | `"spiflash"` missing from `mem_map`, defaulting to unmapped MSS Code space | Map `"spiflash": 0x50000000` in `litex_sf2/cpu/smartfusion2_m3/core.py` |
| **`undefined reference to MMPTR` / `cdelay`** | Missing CPU macro / delay helper in Cortex-M3 headers | Ensure `MMPTR` and `static inline void cdelay(int i)` are in `smartfusion2_m3/system.h` (omit duplicate `invd_cpu_dcache_range`) |
| **`flash_write` leaves flash bytes as `0xFF`** | Source RAM buffer held `0xFF` from startup `memtest`, or `SPIFLASH_UNPROTECT` missing | Write non-`0xFF` test data to `0x20001000` first; confirm `#define SPIFLASH_UNPROTECT 1` in `generated/soc.h` |
| **`No rule to make target .../crt0.S` in demo build** | Stale `.d` dependency file from an older repo directory name | Run `pip install -e . --no-deps` and delete stale `demo/` and `/opt/litex/.../demo/*.d` files |