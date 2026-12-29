# Step-by-Step Deployment & Programming Guide (All Combinations)

This guide covers every supported hardware and firmware workflow on the **SmartFusion2 Creative Board (`M2S025-1VF256`)**, including flash-wear preservation tips.

> **Flash Endurance Tip (`M2S025` Silicon):**
> SmartFusion2 FPGA fabric flash is rated for **500 erase/program cycles**, whereas internal **eNVM** supports **10,000+ cycles** and internal **eSRAM** (`0x20000000`) has **unlimited cycles**.
> - Re-run Libero `PROGRAMDEVICE` (`--load`) **only** when you change Verilog gateware or FPGA pin assignments.
> - Use **UART `serialboot` (`litex_term`)** or **OpenOCD `run-esram`** for daily C firmware iteration (0 flash cycles), and **OpenOCD `--prog-bios` / `--prog-envm`** when updating only eNVM (0 FPGA fabric cycles).

---

## Prerequisite Environment Setup (Once per Shell)

```bash
# Activate your LiteX Python virtual environment and verify tools
source /path/to/litex-env/bin/activate
export LIBERO_BIN=/opt/microchip/Libero_SoC_2025.2/Libero_SoC/Designer/bin/libero   # if not in PATH

cd sf2_litex_sdk
pip install -e .
```

*(Ensure `picocom` or any previous `litex_term` session on `/dev/ttyUSB0` is closed before programming or uploading.)*

---

## Setup 1: Full Combined Build & Program (FPGA Fabric + LiteX BIOS in eNVM)

Builds the LiteX Verilog gateware, compiles `picolibc` + upstream LiteX `bios.bin`, embeds `bios.bin` into Libero's `ENVM.cfg`, runs Synthesis + Place-and-Route + Timing, and programs **both FPGA Fabric and eNVM** in one pass.

```bash
./targets/future_m2s_creative.py --build --load
```

**Verify:**
```bash
litex_term /dev/ttyUSB0 --speed 115200
```
Press **SW1 (`DEVRST_N`)** — the LiteX banner, `Memtest OK`, and `litex>` prompt appear cleanly at `115,200` baud.

---

## Setup 2: FPGA Fabric-Only Build & Program (Leave eNVM Untouched)

When you add or modify FPGA soft peripherals (e.g., adding `--with-buttons` or `--with-spi-flash`) and want Libero to generate a `.ppd` bitstream that programs **only the FPGA Fabric** without touching eNVM:

```bash
# 2A. Build & program FPGA Fabric ONLY (omits eNVM client from .ppd):
./targets/future_m2s_creative.py     --with-buttons     --no-embed-bios     --build --load
```

*(If you only want to generate the FPGA-only `.ppd` bitstream without programming the board yet, omit `--load`. To program that already-built FPGA-only `.ppd` later without re-synthesizing, run:)*
```bash
./targets/future_m2s_creative.py --skip-litex-build --no-embed-bios --libero-mode PROGRAM
```

**Verify in Libero log:** Look for `file programs Fabric.` (instead of `file programs Fabric and eNVM.`).

---

## Setup 3: eNVM-Only Programming via OpenOCD JTAG (Zero FPGA Fabric Flash Wear)

Programs **only** the `256 KB` eNVM flash bank (`0x60000000`) over the on-board FlashPro5 JTAG probe in ~3 seconds. Does **not** touch the 500-cycle FPGA fabric flash array!

### 3A. Recompile & Flash LiteX BIOS to eNVM Only
```bash
./targets/future_m2s_creative.py --prog-bios
```

### 3B. Re-Flash Existing `bios.bin` Without Recompiling LiteX Software
```bash
./targets/future_m2s_creative.py --skip-litex-build --prog-bios
# Or directly via standalone OpenOCD script:
bash scripts/sf2_openocd.sh flash-envm build/creative_litex/software/bios/bios.bin
```

### 3C. Flash a Custom Standalone Application to eNVM (Replacing BIOS)
```bash
# Build blinky_uart_demo linked at 0x00000000 (linker_envm.ld) and flash to eNVM:
make -C firmware/blinky_uart_demo flash-envm

# Or flash any custom eNVM binary via the target CLI:
./targets/future_m2s_creative.py --skip-litex-build --prog-envm firmware/blinky_uart_demo/blinky_uart_demo_envm.bin
```
*(To restore the LiteX BIOS afterward, run `bash scripts/sf2_openocd.sh flash-envm build/creative_litex/software/bios/bios.bin`.)*

---

## Setup 4: Update eNVM via Libero `UPDATE_ENVM` (Skips Synthesis & Place-and-Route)

If an existing routed Libero project (`build/creative_litex/libero_prj/litex_sf2_soc.prjx`) is already built and you prefer using Libero FlashPro rather than OpenOCD to update the eNVM image without re-running Synplify or Place-and-Route:

```bash
# 4A. Refresh eNVM with newly compiled LiteX bios.bin & program:
./targets/future_m2s_creative.py --no-libero-clean --update-envm

# 4B. Refresh eNVM with a custom firmware .bin/.hex & program:
./targets/future_m2s_creative.py     --skip-litex-build     --no-libero-clean     --envm-image firmware/blinky_uart_demo/blinky_uart_demo_envm.bin     --update-envm
```
*(Note: Because Libero exports a `.ppd` programming file, `PROGRAMDEVICE` refreshes the FPGA array alongside `eNVM_0`; prefer **Setup 3** when you want strictly zero FPGA fabric cycles.)*

---

## Setup 5: Upload & Run Applications in eSRAM via UART `serialboot` (Recommended Daily Flow)

With the LiteX BIOS resident in eNVM, upload any RAM-linked binary (`0x20000000`) over the FTDI USB-UART cable at `115,200` baud with **zero flash wear** on both FPGA and eNVM:

### 5A. Upstream LiteX Default Test Application (`litex_bare_metal_demo`)
```bash
litex_bare_metal_demo --build-path=build/creative_litex
litex_term /dev/ttyUSB0 --speed 115200 --kernel demo.bin --kernel-adr 0x20000000
```
Press **SW1 (`DEVRST_N`)** (or type `reboot` / `serialboot` at `litex>`). Once `litex-demo-app>` appears, test `help`, `helloc`, `led`, and `donut`.

### 5B. Custom Minimal C Application (`firmware/blinky_uart_demo`)
```bash
make -C firmware/blinky_uart_demo serialboot UART_PORT=/dev/ttyUSB0
```
Press **SW1 (`DEVRST_N`)** to upload and run the interactive peripheral test menu.

---

## Setup 6: Upload & Run Directly in eSRAM via JTAG OpenOCD (No UART Bootloader Needed)

Loads a RAM-linked `.bin` (`0x20000000`) directly into SmartFusion2 eSRAM over JTAG, sets `SCB->VTOR = 0x20000000`, loads `MSP` and `PC` from the vector table, and resumes execution in ~1 second—works even if eNVM is blank!

```bash
# Option A: Using the Python target CLI (skipping SoC regeneration for speed)
./targets/future_m2s_creative.py --skip-litex-build --run-esram demo.bin

# Option B: Using the standalone OpenOCD script
bash scripts/sf2_openocd.sh run-esram demo.bin

# Option C: From firmware/blinky_uart_demo
make -C firmware/blinky_uart_demo run-esram
```
Attach any serial terminal (`litex_term /dev/ttyUSB0 --speed 115200` or `picocom -b 115200 /dev/ttyUSB0`) to interact with the running eSRAM program.

---

## Setup 7: Split Flow — FPGA-Only via Libero + BIOS/App via OpenOCD

Ideal when iterating independently on gateware vs. boot firmware:

```bash
# Step 1: Synthesize & program ONLY the FPGA fabric via Libero (no eNVM client):
./targets/future_m2s_creative.py --no-embed-bios --build --load

# Step 2: Program LiteX BIOS into eNVM via OpenOCD JTAG:
./targets/future_m2s_creative.py --skip-litex-build --prog-bios

# Step 3: Run applications in eSRAM over UART (Setup 5) or OpenOCD (Setup 6):
litex_term /dev/ttyUSB0 --speed 115200 --kernel demo.bin --kernel-adr 0x20000000
```

---

## Setup 8: Interactive JTAG Source-Level Debugging with GDB

> **Ubuntu 24.04 Note:** Some older standalone `arm-none-eabi-gdb` builds link against `libncursesw.so.5`. On Ubuntu 24.04, install `sudo apt install gdb-multiarch` and use `gdb-multiarch` seamlessly with ARM Cortex-M3 ELFs!

```bash
# Terminal 1: Launch persistent SoftConsole OpenOCD GDB server on :3333
bash scripts/sf2_openocd.sh server
# (or: ./targets/future_m2s_creative.py --skip-litex-build --openocd-gdb)

# Terminal 2: Load ELF into eSRAM (0x20000000), set VTOR/SP/PC, and break at main()
gdb-multiarch bare_metal_demo/demo.elf -x scripts/gdb/debug_esram.gdb
```

To halt and inspect a currently running eNVM BIOS or eSRAM app without resetting:
```bash
gdb-multiarch build/creative_litex/software/bios/bios.elf -x scripts/gdb/attach_running.gdb
```

---

## Setup 9: Expanding the SoC with Extra LiteX Soft Peripherals

Add any combination of Creative Board soft peripherals over `FIC_0` using CLI flags:

```bash
./targets/future_m2s_creative.py     --with-buttons     --with-pmod-gpio     --with-spi-flash     --with-mikrobus-spi     --with-mikrobus-i2c     --with-arduino-spi     --with-pwm     --build --load
```

Whenever you change peripheral flags, rebuild `demo.bin` (or `firmware/blinky_uart_demo`) so `<generated/csr.h>` reflects the updated CSR base addresses:
```bash
litex_bare_metal_demo --build-path=build/creative_litex
make -C firmware/blinky_uart_demo clean all
```

---

## Quick Reference Matrix

| Goal | Command | Rebuilds FPGA? |Touches FPGA Flash? | Touches eNVM? |
| :--- | :--- | :---: | :---: | :---: |
| Full FPGA + BIOS build & flash | `./targets/future_m2s_creative.py --build --load` | Yes | Yes | Yes |
| FPGA-only build & flash | `./targets/future_m2s_creative.py --no-embed-bios --build --load` | Yes | Yes | **No** |
| Libero eNVM refresh (no synth) | `./targets/future_m2s_creative.py --no-libero-clean --update-envm` | **No** | Yes (`.ppd`) | Yes |
| eNVM-only BIOS flash (OpenOCD) | `./targets/future_m2s_creative.py --skip-litex-build --prog-bios` | **No** | **No** | Yes |
| eNVM-only custom app (OpenOCD) | `./targets/future_m2s_creative.py --skip-litex-build --prog-envm app.bin` | **No** | **No** | Yes |
| eSRAM boot via UART `serialboot` | `litex_term /dev/ttyUSB0 --speed 115200 --kernel demo.bin --kernel-adr 0x20000000` | **No** | **No** | **No** |
| eSRAM direct boot via OpenOCD | `./targets/future_m2s_creative.py --skip-litex-build --run-esram demo.bin` | **No** | **No** | **No** |
