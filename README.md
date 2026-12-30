# LiteX SoC SDK for Microchip SmartFusion2 (`m2s_litex_sdk`)

A LiteX SoC integration and build framework targeting the **Microchip SmartFusion2 M2S025-1VF256 Future Electronics Creative Board**. This SDK pairs the hard **100 MHz ARM Cortex-M3 Microcontroller Subsystem (MSS)** with soft LiteX Wishbone peripherals in the FPGA fabric over the `FIC_0` AHB-Lite bridge, including full memory-mapped and master-mode support for the on-board **64-Mbit SST26VF064B SPI Serial Flash** and opt-in **Execute-In-Place (XIP)** from `0x70020000`.

---

## Key Features

* **100 MHz Synchronous MSS & Fabric Architecture:** Runs the hard Cortex-M3 and FPGA Wishbone fabric at a 1:1 synchronous 100 MHz clock (`--sys-clk-freq 100e6`).
* **Hard MSS Memory Integration:** Executes the LiteX BIOS directly from embedded Non-Volatile Memory (**eNVM**, 256 KiB) and maps **eSRAM** blocks (`main_ram` + `sram`, 64 KiB total) for zero-fabric-BRAM firmware execution.
* **SST26VF064B SPI Flash Support (`--with-spi-flash`):**
  * Memory-mapped read aperture (`0x50000000`, 8 MiB) via `FIC_0` Fabric Region 1 in normal mode.
  * `LiteSPIMaster` CSR access for in-system sector/range erase and page programming.
  * Hardware `WP#` (`H14`) and `HOLD#` (`G16`) tie-high logic in 1x SPI mode.
  * Automatic SST26 Global Block-Protection Unlock (`0x98` / `ULBPR` via `SPIFLASH_UNPROTECT`).
* **Opt-In Execute-In-Place (`--with-spi-flash-xip`):** Maps `spiflash` to `0x70000000` (`FIC_0` Region 2, outside ARMv7-M's `XN` Peripheral window) so Cortex-M3 applications can execute `.text` and `.rodata` directly from flash at `0x70020000` while keeping `.data`, `.bss`, `.ramfunc`, and the stack in `MAIN_RAM` (`0x20000000`).
* **Flexible Libero & OpenOCD Programming Modes:** Supports full bitstream builds, bitstream-only programming (`PROGRAM`), eNVM-only client updates (`UPDATE_ENVM`), and fast JTAG eNVM BIOS updates (`--prog-bios`).
* **Smart Serialboot & Flash Loader (`mpfs-terminal.py`):** Accepts either `.bin` or `.fbi` firmware images, automatically packs or strips the 8-byte LiteX `[length][crc32]` header as needed, and supports RAM boot, RAM staging (`--no-boot --pack-fbi`), and direct SFL flash programming (`--flash`).

---

## Repository Structure

```text
m2s_litex_sdk/
├── examples/
│   └── xip_demo/
│       ├── Makefile                   # Standalone XIP build (no clash with litex_bare_metal_demo)
│       ├── linker_xip.ld              # Links .text/.rodata @ 0x70020000, .data/.bss @ 0x20000000
│       └── main.c                     # Standalone XIP test application
├── libero/
│   └── build_libero_project.tcl       # Automated Libero SoC project, synthesis, P&R, eNVM & bitstream script
├── litex_sf2/
│   ├── soc_sf2.py                     # SmartFusion2 SoC wrapper, eNVM generator & Libero/OpenOCD runner
│   ├── mss_config.py                  # Hard MSS, CCC/PLL (100 MHz), and FIC_0 Regions 0-2 Tcl generator
│   ├── platforms/
│   │   └── m2s_creative.py            # M2S025-1VF256 Creative Board pin constraints & I/O definitions
│   └── cpu/
│       └── smartfusion2_m3/
│           ├── core.py                # LiteX CPU definition, FIC_0 AHB-to-Wishbone bridge & memory map
│           ├── crt0.S                 # Cortex-M3 Thumb-2 startup, VTOR relocation & _fdata_rom copy
│           ├── system.h               # CPU barriers, CSR accessors, MMPTR macro & cdelay() inline loop
│           └── irq.h                  # Cortex-M3 NVIC / interrupt helpers
├── targets/
│   └── future_m2s_creative.py         # Top-level BaseSoC target script & CLI entry point
├── mpfs-terminal.py                   # Serial console, SFL RAM uploader & SPI Flash programming utility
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
| **`SPIFLASH` (Normal)** | `0x5000_0000` | `0x507F_FFFF` | `8 MiB` | `FIC_0` Master Window 1 | `RX`, Non-XIP (`XN` in ARMv7-M) |
| **`SPIFLASH` (XIP)** | `0x7000_0000` | `0x707F_FFFF` | `8 MiB` | `FIC_0` Master Window 2 | `RX`, Executable External RAM (`XN=0`) |
| **`FLASH_BOOT_ADDRESS`** | `0x5002_0000` / `0x7002_0000` | — | *(Offset `0x20000`)* | SST26VF064B Sector 32+ | `.fbi` (RAM boot) or raw `.bin` (XIP) |

> **Why `0x70000000` is Required for XIP:** In the ARMv7-M default memory map, `0x40000000–0x5FFFFFFF` has a hardwired Execute-Never (`XN=1`) attribute, whereas `0x60000000–0x9FFFFFFF` allows instruction fetches. `mss_config.py` enables `USE_FAB_REGION_2:true` (`0x70000000`), and `targets/future_m2s_creative.py` shifts `self.mem_map["spiflash"]` to `0x70000000` only when `--with-spi-flash-xip` is passed.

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

## XIP Implementation Changes & BIOS Patch

To add XIP without breaking the normal `0x50000000` RAM-shadow (`flashboot`) build:

1. **`targets/future_m2s_creative.py`:** Adds `with_spi_flash_xip` / `--with-spi-flash-xip`, updates `self.mem_map["spiflash"] = 0x70000000` (not `self.cpu.mem_map`, which is a read-only property), exports `SPIFLASH_XIP_ADDRESS = spiflash_origin + 0x20000`, and pops `sys_clk_freq` from `soc_core_argdict(args)` so `--sys-clk-freq 100e6` is preserved.
2. **`litex_sf2/cpu/smartfusion2_m3/crt0.S`:** Already relocates `SCB->VTOR` (`0xE000ED08`) to `g_pfnVectors`, skips `.data` copy when `_fdata_rom == _fdata`, and copies `.data` from `_fdata_rom` to `_fdata.._edata`.
3. **BIOS `cmd_spiflash.c` (outside repo under `/opt/litex/.../bios/cmds/cmd_spiflash.c`):** Includes `<generated/soc.h>`, `<system.h>`, and `<libbase/uart.h>`, and gates `xipboot` behind `#if defined(SPIFLASH_XIP_ADDRESS) && defined(__arm__)`. It validates `MSP` in eSRAM and `Reset_Handler | 1` in the XIP window, disables SysTick and NVIC active/pending interrupts, sets `VTOR`, and branches to `Reset_Handler`.
4. **Vector-table placement for raw XIP binaries:** Anchor `crt0.o` at offset `0x0` of `.text` in `linker_xip.ld` (`*crt0.o(.text)`). If `.text` starts with Thumb instructions (`08 b5 ...`) instead of `[MSP, Reset_Handler]`, `xipboot` rejects the image.

---

## Building & Programming the SoC

### Normal Mode (`0x50000000`, RAM-Shadow `flashboot`)

```bash
python3 ./targets/future_m2s_creative.py --sys-clk-freq 100e6 --with-spi-flash --build
python3 ./targets/future_m2s_creative.py --skip-litex-build --libero-mode PROGRAM
```

### XIP Mode (`0x70000000`, Direct Flash Execution + `xipboot`)

```bash
rm -rf build/creative_litex/software/liblitespi build/creative_litex/software/bios
python3 ./targets/future_m2s_creative.py --sys-clk-freq 100e6 --with-spi-flash-xip --build
python3 ./targets/future_m2s_creative.py --skip-litex-build --libero-mode PROGRAM
```

### BIOS-Only Updates (Preserve FPGA Fabric Flash Cycles)

```bash
rm -rf build/creative_litex/software/liblitespi build/creative_litex/software/bios
python3 ./targets/future_m2s_creative.py --sys-clk-freq 100e6 --with-spi-flash-xip
python3 ./targets/future_m2s_creative.py --skip-litex-build --prog-bios
```

---

## Building & Booting Software

### 1. Normal Bare-Metal Demo (`litex_bare_metal_demo` -> `.fbi` in RAM)

```bash
rm -rf demo build_demo demo.bin demo.fbi \
       /opt/litex/litex/litex/soc/software/demo/*.d \
       /opt/litex/litex/litex/soc/software/demo/*.o
litex_bare_metal_demo --build-path=build/creative_litex
```

### 2. Standalone XIP Demo (`examples/xip_demo/` -> Direct Execution at `0x70020000`)

Build using its own `Makefile` and `linker_xip.ld` so it does not clash with `litex_bare_metal_demo`:

```bash
cd ~/git/m2s_litex_sdk/examples/xip_demo
make clean && make BUILD_DIR=../../build/creative_litex
xxd -l 16 build/xip_demo.bin
```

Confirm bytes `0..3` are `00 80 00 20` (`0x20008000`) and bytes `4..7` end in `02 70` (`0x7002xxxx` with odd LSB).

Stage raw `xip_demo.bin` into RAM at `0x20001000` **without** `--pack-fbi` (prefer typing `serialboot` after `litex>` appears, or omitting `--serial-boot` if the banner collides with the first characters):

```bash
cd ~/git/m2s_litex_sdk
python3 mpfs-terminal.py /dev/ttyUSB0 \
    --kernel examples/xip_demo/build/xip_demo.bin \
    --kernel-adr 0x20001000 \
    --no-boot
```

At `litex>`, erase, write using the hex size printed by `mpfs-terminal.py`, verify `0x70020000`, and boot:

```text
flash_erase_range 0x20000 0x8000
flash_write 0x20000 0x20001000 <HEX_SIZE>
mem_read 0x70020000 16
xipboot
```

*(Note: `flash_write` accepts decimal or `0x`-prefixed sizes; using the printed `0x...` length avoids misreading byte counts.)*

---

## Updating Git

```bash
cd ~/git/m2s_litex_sdk
git status
git add readme.md mpfs-terminal.py targets/future_m2s_creative.py examples/xip_demo/
git commit -m "Add opt-in SPI flash XIP support and standalone xip_demo example"
```

---

## Troubleshooting Quick Reference

| Symptom | Root Cause | Resolution |
| :--- | :--- | :--- |
| **`No valid Cortex-M3 XIP vector table` (`MSP=0x4808b508`)** | `xip_demo.bin` starts with Thumb instructions instead of `g_pfnVectors` | Anchor `*crt0.o(.text)` at the start of `.text` in `examples/xip_demo/linker_xip.ld` and rebuild |
| **`rialboot: Command not found`** | `--serial-boot` sent `serialboot\n` before the prompt was idle | Omit `--serial-boot` and type `serialboot` at `litex>` |
| **`multiple definition of __gtdf2` when linking XIP** | `-Wl,--whole-archive` pulled all `libcompiler_rt.a` objects | Drop `--whole-archive` and link with `-Wl,--start-group -lcompiler_rt -lbase -lc -lgcc -Wl,--end-group` |
| **`PDC-01: port name doesn't exist... spiflash_hold_n`** | `hold_n` bundled in `spiflash` 1x resource | Keep `spiflash_wp_n` (`H14`) and `spiflash_hold_n` (`G16`) standalone and tied high |
| **`No rule to make target .../crt0.S`** | Stale `.d` dependency files from prior SDK path | Re-run `pip install -e . --no-build-isolation --no-deps` and delete stale `.d`/`.o` files |