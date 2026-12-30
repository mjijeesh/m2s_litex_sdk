# LiteX SoC SDK for Microchip SmartFusion2 (`m2s_litex_sdk`)

A LiteX SoC integration and build framework targeting the **Microchip SmartFusion2 M2S025-1VF256 Future Electronics Creative Board**. This SDK pairs the hard **100 MHz ARM Cortex-M3 Microcontroller Subsystem (MSS)** with soft LiteX Wishbone peripherals in the FPGA fabric over the `FIC_0` AHB-Lite bridge, including full memory-mapped and master-mode support for the on-board **64-Mbit SST26VF064B SPI Serial Flash** and opt-in **1x / 4x Quad-SPI Execute-In-Place (XIP)** from `0x70020000`.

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
* **Flexible Libero & OpenOCD Programming Modes:** Supports full bitstream builds, bitstream-only programming (`PROGRAM`), eNVM-only client updates (`UPDATE_ENVM`), and fast JTAG eNVM BIOS updates (`--prog-bios`).
* **Smart Serialboot & Flash Loader (`mpfs-terminal.py`):** Accepts either `.bin` or `.fbi` firmware images, automatically packs or strips the 8-byte LiteX `[length][crc32]` header as needed, and supports RAM boot, RAM staging (`--no-boot`), and `.fbi` packing (`--pack-fbi`).

---

## Measured Memory & Flash Throughput (100 MHz `sys_clk`)

| Memory / Mode | Aperture Base | Calibrated Clock | Sequential Read | Random Read |Sequential Write |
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
│   └── xip_demo/
│       ├── Makefile                       # Standalone XIP build (isolated from litex_bare_metal_demo)
│       ├── linker_xip.ld                  # Links .text/.rodata @ 0x70020000, .data/.bss @ 0x20000000
│       └── main.c                         # Standalone XIP test application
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
│   └── future_m2s_creative.py             # Top-level BaseSoC target script & CLI entry point
├── mpfs-terminal.py                       # Serial console, SFL RAM uploader & SPI Flash staging utility
└── readme.md
```

---

## Prerequisites

1. **Microchip Libero SoC** (tested with Libero SoC v2025.2) with valid license and **FlashPro5** drivers configured.
2. **ARM Bare-Metal Toolchain (`arm-none-eabi-gcc`)** (e.g., Microchip SoftConsole v2021.1+ or xPack GNU Arm Embedded GCC) on your `PATH`.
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
| **`MAIN_RAM`** | `0x2000_0000` | `0x2000_7FFF` | `32 KiB` | Hard MSS eSRAM0 | `RWX`, Cached (App RAM / `.data` / `.bss`) |
| **`SRAM`** | `0x2000_8000` | `0x2000_FFFF` | `32 KiB` | Hard MSS eSRAM1 | `RWX`, Cached (BIOS `.data`/`.bss`/Stack) |
| **`CSR`** | `0x3000_0000` | `0x3000_FFFF` | `64 KiB` | `FIC_0` Master Window 0 (`io0`) | `RW`, Uncached MMIO CSR Bank |
| **`SPIFLASH` (Normal)** | `0x5000_0000` | `0x507F_FFFF` | `8 MiB` | `FIC_0` Master Window 1 | `RX`, Non-XIP (`XN=1` in ARMv7-M) |
| **`SPIFLASH` (XIP)** | `0x7000_0000` | `0x707F_FFFF` | `8 MiB` | `FIC_0` Master Window 2 | `RX`, Executable External RAM (`XN=0`) |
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

### 1. Recommended High-Speed 4x Quad-SPI XIP Mode (`0x70000000`, `9.0 MiB/s`)

```bash
rm -rf build/creative_litex/software/liblitespi build/creative_litex/software/bios
python3 ./targets/future_m2s_creative.py \
    --sys-clk-freq 100e6 \
    --with-spi-flash-xip \
    --spi-flash-mode 4x \
    --build
python3 ./targets/future_m2s_creative.py --skip-litex-build --libero-mode PROGRAM
```

### 2. Standard 1x XIP Mode (`0x70000000`, `2.7 MiB/s`)

```bash
rm -rf build/creative_litex/software/liblitespi build/creative_litex/software/bios
python3 ./targets/future_m2s_creative.py --sys-clk-freq 100e6 --with-spi-flash-xip --spi-flash-mode 1x --build
python3 ./targets/future_m2s_creative.py --skip-litex-build --libero-mode PROGRAM
```

### 3. Normal Non-XIP Mode (`0x50000000`, RAM-Shadow `flashboot`)

```bash
python3 ./targets/future_m2s_creative.py --sys-clk-freq 100e6 --with-spi-flash --build
python3 ./targets/future_m2s_creative.py --skip-litex-build --libero-mode PROGRAM
```

### 4. Fast BIOS-Only Update (Preserves FPGA Fabric Flash Cycles)

```bash
rm -rf build/creative_litex/software/liblitespi build/creative_litex/software/bios
python3 ./targets/future_m2s_creative.py --sys-clk-freq 100e6 --with-spi-flash-xip --spi-flash-mode 4x
python3 ./targets/future_m2s_creative.py --skip-litex-build --prog-bios
```

*(Tip: Pass `--no-compile-software` when regenerating gateware-only changes to avoid recompiling `picolibc`.)*

---

## Building & Booting Software

### 1. Standalone XIP Demo (`examples/xip_demo/` -> Direct Flash Execution at `0x70020000`)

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

### 2. Normal Bare-Metal Demo (`litex_bare_metal_demo` -> `.fbi` Copied to RAM)

```bash
rm -rf demo build_demo demo.bin demo.fbi \
       /opt/litex/litex/litex/soc/software/demo/*.d \
       /opt/litex/litex/litex/soc/software/demo/*.o
litex_bare_metal_demo --build-path=build/creative_litex
```

---

## Updating Git

```bash
cd ~/git/m2s_litex_sdk
git status
git add readme.md docs/architecture_and_implementation.md mpfs-terminal.py \
        litex_sf2/platforms/m2s_creative.py targets/future_m2s_creative.py examples/xip_demo/
git commit -m "Add 1x/4x Quad-SPI XIP support, SF2SDRTristate fix, xip_demo, and architecture docs"
```

---

## Troubleshooting Quick Reference

| Symptom | Root Cause | Resolution |
| :--- | :--- | :--- |
| **`mem_read` returns `0xcccccccc` & `[ID: 00 00 00 00]` in 4x mode** | Generic `SDRTristate` emitted scalar `oe ? o : 4'bz`, driving `HOLD#` (`dq[3]`) and `MISO` (`dq[1]`) low during 1-bit commands | Register per-bit `SF2SDRTristate` in `self.toolchain.special_overrides[SDRTristate]` in `m2s_creative.py` and rebuild FPGA |
| **`No valid Cortex-M3 XIP vector table` (`MSP=0x4808b508`)** | `xip_demo.bin` starts with Thumb code instead of `g_pfnVectors` | Anchor `*crt0.o(.text)` first inside `.text` in `examples/xip_demo/linker_xip.ld` |
| **`Error: invalid image length 0x20008000` during auto-boot** | Normal `flashboot` expects an 8-byte `.fbi` header at `0x70020000`, sees XIP `MSP` (`0x20008000`) | Expected when a raw XIP image is in flash; type `xipboot` at `litex>` to execute directly |
| **`rialboot: Command not found`** | `--serial-boot` sent `serialboot\n` before `litex>` was idle | Omit `--serial-boot` and type `serialboot` after `litex>` appears |
| **`multiple definition of __gtdf2` when linking XIP** | `-Wl,--whole-archive` pulled all `libcompiler_rt.a` objects | Link with `-Wl,--start-group -lcompiler_rt -lbase -lc -lgcc -Wl,--end-group` |
| **`No rule to make target .../crt0.S`** | Stale `.d` dependency files after moving/renaming SDK path | Re-run `pip install -e . --no-build-isolation --no-deps` and clean stale `.d`/`.o` files |