# SmartFusion2 Creative Board — LiteX SDK v1.00

Clean, production-ready hardware and software SDK integrating the **Future Electronics SmartFusion2 Creative Board (`M2S025-1VF256`)** Hard ARM Cortex-M3 with **pure LiteX soft fabric peripherals**, **upstream LiteX BIOS in eNVM**, **Libero SoC 2025.2**, and **SoftConsole OpenOCD**.

---

## Highlights of v1.00

* **Bare-Minimum Hard Cortex-M3 + `FIC_0` Architecture**:
  * Uses the hard ARM Cortex-M3 (`100 MHz`), `256 KB` internal **eNVM** (`0x00000000`), `64 KB` internal **eSRAM** (`0x20000000`), `FAB_CCC_0` PLL, `CoreResetP`, and `SYSRESET` (`DEVRST_N`), with **all hard MSS peripherals disabled**.
  * Eliminates MSS APB divider / baud-rate ambiguities by implementing **UART (`115,200` baud on FTDI `G3`/`H3`)**, **LEDs (`LedChaser`)**, **Timer (`timer0`)**, and optional **GPIO / SPI / I2C / PWM** exclusively as LiteX soft IP cores over the 50 MHz `FIC_0` Wishbone CSR bus (`0x30000000`).
* **Phase-Aligned 50 MHz `CLK_BASE` -> 100 MHz `M3_CLK` Clock Tree**:
  * `FAB_CCC_0` (`GL0` = `50 MHz`) drives `MCCC_CLK_BASE`, `CoreResetP`, and `FIC_0_CLK` from a single global clock net while `MSS_CCC` multiplies `M3_CLK` internally to `100 MHz` (`FIC32_0_DIVISOR = 2`), providing lossless 1:1 50 MHz transfers on `FIC_0`.
* **Native Upstream LiteX BIOS & `litex_bare_metal_demo` Support**:
  * Compiles upstream LiteX `bios.bin` (`picolibc` + `libcompiler_rt` + `libbase` + SFL `serialboot`) straight into eNVM, and boots upstream `litex_bare_metal_demo` (`demo.bin` — `helloc`, `donut`, `led`) in eSRAM at `0x20000000` over `litex_term` at **115,200 baud**.
* **Every Programming & Deployment Combination Supported**:
  * **Combined FPGA + eNVM** (single Libero FlashPro pass)
  * **FPGA Fabric-Only** (`--no-embed-bios`, leaves eNVM untouched)
  * **eNVM-Only via OpenOCD JTAG** (`--prog-bios` / `--prog-envm`, **zero FPGA fabric flash wear**)
  * **eNVM-Only Refresh via Libero** (`--update-envm` / `--libero-mode UPDATE_ENVM`, skips Synthesis & Place-and-Route)
  * **Volatile eSRAM Upload via UART SerialBoot** (`litex_term --kernel`, **zero flash wear**)
  * **Volatile eSRAM Direct Upload via OpenOCD JTAG** (`--run-esram`, bypasses UART & BIOS in ~1 second, **zero flash wear**)

---

## Repository Layout

```text
sf2_litex_sdk/
├── pyproject.toml                         # Editable Python package (`pip install -e .`)
├── README.md                              # Overview, pin map, quick start & CLI reference
├── docs/
│   ├── STEP_BY_STEP_WORKFLOWS.md          # Step-by-step recipes for all 9 build/load combinations
│   └── ARCHITECTURE.md                    # Clock tree, memory map, IRQ routing & boot sequence
├── litex_sf2/
│   ├── __init__.py
│   ├── soc_sf2.py                         # SmartFusion2SoC base class, CRG & build orchestrator
│   ├── openocd.py                         # Direct OpenOCD eNVM / eSRAM loader & ENVM.cfg helper
│   ├── cpu/smartfusion2_m3/
│   │   ├── core.py                        # LiteX CPU wrapper (FIC_0 AHB-Lite -> Wishbone, IRQs)
│   │   ├── mss_config.py                  # Libero 2025.2 Tcl generator (sf2_clk_rst + m3_sys_MSS)
│   │   ├── crt0.S                         # Thumb-2 vector table & startup (shared by BIOS & apps)
│   │   ├── boot-helper.S                  # BIOS -> eSRAM VTOR/MSP hand-off trampoline
│   │   ├── system.h                       # DSB-fenced FIC_0 CSR accessors & barrier helpers
│   │   └── irq.h                          # NVIC FabricIrq0..15 (IRQ 34..49) mask/pending helpers
│   └── platforms/
│       └── m2s_creative.py                # Creative Board (M2S025-1VF256) FPGA pin definitions
├── targets/
│   └── future_m2s_creative.py             # Main LiteX target CLI for the Creative Board
├── libero/
│   ├── build_libero_project.tcl           # Modular headless Libero batch script
│   └── constraints/creative_vf256/        # Reference VF256 pin constraint listing
├── scripts/
│   ├── sf2_openocd.sh                     # Standalone OpenOCD eNVM flash, eSRAM boot & GDB server
│   └── gdb/                               # GDB scripts (`debug_esram.gdb`, `attach_running.gdb`)
└── firmware/
    └── blinky_uart_demo/                  # Standalone pure-CSR C demo (supports eSRAM & eNVM)
```

---

## Quick Start (3 Commands)

```bash
# 1. Install the SDK into your active LiteX virtual environment
pip install -e .

# 2. Build FPGA gateware + upstream LiteX BIOS and program FPGA + eNVM
./targets/future_m2s_creative.py --build --load

# 3. Compile upstream LiteX bare-metal demo & boot into eSRAM via serialboot at 115200 baud
litex_bare_metal_demo --build-path=build/creative_litex
litex_term /dev/ttyUSB0 --speed 115200 --kernel demo.bin --kernel-adr 0x20000000
```
Press **SW1 (`DEVRST_N`)** (or type `reboot` at `litex>`). The eNVM BIOS uploads `demo.bin` to `0x20000000` and launches `litex-demo-app>` (`help`, `helloc`, `donut`, `led`)!

For every individual setup mode (FPGA-only, eNVM-only, `UPDATE_ENVM`, direct eSRAM JTAG load, GDB, custom firmware, and soft peripheral combinations), see **[`docs/STEP_BY_STEP_WORKFLOWS.md`](docs/STEP_BY_STEP_WORKFLOWS.md)**.

---

## Creative Board (`M2S025-1VF256`) Pin Map

| LiteX Resource | Board Net(s) | VF256 Ball(s) | Target CLI Flag |
| :--- | :--- | :--- | :--- |
| `clk50` | `CLK_50M` | `H16` | Always enabled (`FAB_CCC_0` `CLK0_PAD`) |
| `devrst_n` | `DEVRST_N` (`SW1`) | Dedicated pad | Always enabled (`SYSRESET_POR`) |
| `serial` | `FTDI_UART0_RXD/TXD` | `tx=G3`, `rx=H3` | Enabled by default (`115200` 8N1) |
| `user_led[0..3]` | `LED1_G/R`, `LED2_G/R` | `J16`, `K16`, `M16`, `N16` | Enabled by default (`--no-leds` to omit) |
| `user_btn[0..1]` | `SW2`, `SW3` | `H12`, `H13` | `--with-buttons` (`FabricIrq2`) |
| `pmod_gpio` | `PMOD_D0..D3` | `L11`, `L14`, `N14`, `M15` | `--with-pmod-gpio` |
| `spiflash` | `SST26VF064B` SPI + `HOLDn` | `J12`, `J14`, `K12`, `J13`, `G16` | `--with-spi-flash` |
| `mikrobus_spi` | `MIKRO_CS/MISO/MOSI/SCK` | `T12`, `T13`, `R13`, `R12` | `--with-mikrobus-spi` |
| `mikrobus_i2c` | `MIKRO_SCL/SDA` | `T7`, `R6` | `--with-mikrobus-i2c` |
| `arduino_spi` | `ARD_SPI_SCK/MOSI/MISO/CS` | `P13`, `P10`, `P12`, `N10` | `--with-arduino-spi` |
| `arduino_pwm` | `ARD_IO_LCD_BL` | `M10` | `--with-pwm` |
