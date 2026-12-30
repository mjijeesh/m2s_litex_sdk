# SmartFusion2 Hard ARM Cortex-M3 & LiteX Integration Guide

## 1. Executive Summary

Microchip's **SmartFusion2 (`M2S025-1VF256`)** is a flash-based SoC FPGA that combines a hard **166 MHz-capable ARM Cortex-M3 Microcontroller Subsystem (MSS)**—complete with embedded Non-Volatile Memory (**eNVM**), embedded SRAM (**eSRAM**), and multi-layer AHB bus matrix—with low-power non-volatile FPGA fabric.

Normally, LiteX instantiates **soft-core CPUs** (such as VexRiscv, PicoRV32, or Cortex-M1) inside FPGA LUTs and uses FPGA Block RAM (LSRAM) for BootROM and SRAM. In `m2s_litex_sdk`, we inverted that model to maximize available FPGA fabric resources while preserving 100% compatibility with upstream LiteX software, CSR drivers, `LiteSPI`, and the LiteX BIOS:

1. **Zero-LUT Hard CPU & Memory Subsystem:** The hard ARM Cortex-M3 runs at **100 MHz**, executing the LiteX BIOS out of hard **256 KiB eNVM (`0x0000_0000`)** and placing both BIOS and application RAM in hard **64 KiB eSRAM (`0x2000_0000 – 0x2000_FFFF`)**. All hard MSS peripherals (hard UART, hard SPI, hard I2C, GPIO) are intentionally disabled to avoid pin-mux rigidity and APB clock-divider quirks.
2. **Synchronous `FIC_0` AHB-Lite to Wishbone Bridge:** All I/O peripherals (`UART`, `Timer`, `LedChaser`, `GPIOIn`/`Out`, `SPIMaster`, `I2CMaster`, `PWM`, and `LiteSPI`) live as soft LiteX cores in the FPGA fabric, bridged to the Cortex-M3's Fabric Interface Controller 0 (`FIC_0`) at a 1:1 synchronous 100 MHz clock.
3. **1x & 4x Quad-SPI Flash + Execute-In-Place (XIP):** The on-board **64-Mbit SST26VF064B** serial flash is driven by `LiteSPI` (combining `LiteSPIMMAP` for transparent CPU reads/instruction fetches and `LiteSPIMaster` for erase/programming) and mapped into `FIC_0` Region 2 (`0x7000_0000`) to enable high-speed **9.0 MiB/s 4x Quad-SPI XIP**.

---

## 2. Clocking, Reset, and Hard MSS Configuration

### 2.1 Clock Topology (`sf2_clk_rst` & FCCC PLL)

The Future Electronics Creative Board provides a **50 MHz** external crystal oscillator on ball **`H16`** (`CLK0_PAD`). `MSSMinimalConfig` (`litex_sf2/cpu/smartfusion2_m3/mss_config.py`) generates Tcl instructions for Libero SmartDesign (`litex_mss_config.tcl`) that instantiate:

* **`FCCC_C0` (Fabric CCC + PLL):** Multiplies the 50 MHz reference up to **100 MHz** (`GL0` -> `MCCC_CLK_BASE` and `FIC_0_CLK`).
* **1:1 Synchronous Ratio:** Setting `--mss-clk-freq 100e6 --sys-clk-freq 100e6` configures `M3_CLK = 100 MHz` and `FIC_0_CLK = 100 MHz` (`CLK_DIV = 1`) with zero clock-domain-crossing penalty across `FIC_0`.
* **`SYSRESET` Macro (`DEVRST_N` on ball `M11`):** Connected to pushbutton **SW1**. Because `M11` is a dedicated silicon pad rather than a general-purpose fabric I/O, `soc_sf2.py` automatically strips `devrst_n` from `*_io.pdc` prior to Libero Place-and-Route while keeping it wired in top-level Verilog.
* **Synchronous Fabric Reset (`sys_rst`):** Held asserted until both the PLL locks and the MSS finishes power-on initialization:
  $$\text{sys\_rst} = \neg(\text{MSS\_READY} \land \text{PLL\_LOCK})$$

### 2.2 `FIC_0` AHB Master Address Windows

The SmartFusion2 MSS AHB Bus Matrix routes Cortex-M3 bus transactions to the `FIC_0` 32-bit AHB-Lite master port based on programmable fabric regions enabled in `mss_config.py`:

| MSS `FIC_0` Region | Address Range | ARMv7-M Architectural Zone | Usage in `m2s_litex_sdk` |
| :--- | :--- | :--- | :--- |
| **Fabric Region 0** | `0x3000_0000 – 0x3FFF_FFFF` | SRAM / Device (`XN` configurable) | **LiteX CSR MMIO Bank** (`0x3000_0000`, 64 KiB) |
| **Fabric Region 1** | `0x5000_0000 – 0x5FFF_FFFF` | **Peripheral (`XN=1` Hardwired)** | **Normal `SPIFLASH` MMAP** (`0x5000_0000`, 8 MiB, Data/Copy only) |
| **Fabric Region 2** | `0x7000_0000 – 0x7FFF_FFFF` | **External RAM (`XN=0` Executable)** | **XIP `SPIFLASH` MMAP** (`0x7000_0000`, 8 MiB, Direct Code Execution) |

---

## 3. Hard Cortex-M3 CPU Integration in LiteX (`litex_sf2/cpu/smartfusion2_m3/`)

To make LiteX treat the hard SmartFusion2 MSS like a native LiteX CPU, four components were created under `litex_sf2/cpu/smartfusion2_m3/`:

### 3.1 `core.py` — CPU Definition & `AHB2Wishbone` Bridge

* **CPU Metadata:** Registers family `"arm"`, name `"smartfusion2_m3"`, endianness `"little"`, GCC flags `-mcpu=cortex-m3 -mthumb -mfloat-abi=soft`, and soft-IRQ lines routed into `MSS_INT_F2M[15:0]`.
* **Memory Map Overrides:**
  * `rom`: `0x0000_0000` (`256 KiB` eNVM — mapped via MSS remap at reset).
  * `main_ram`: `0x2000_0000` (`32 KiB` eSRAM0 — reserved for user applications or XIP `.data`/`.bss`/stack).
  * `sram`: `0x2000_8000` (`32 KiB` eSRAM1 — reserved for LiteX BIOS `.data`, `.bss`, and stack so BIOS and user apps never collide in RAM).
  * `csr`: `0x3000_0000`.
* **`FIC_0` AHB-Lite Adaptation:** The MSS `FIC_0` master port exports `HADDR[31:0]`, `HTRANS[1:0]`, `HWRITE`, `HSIZE[1:0]` (2-bit subset on SmartFusion2 MSS), `HWDATA[31:0]`, `HRDATA[31:0]`, `HREADY`, and `HRESP`.
  * `core.py` zero-extends `FIC_0_AHB_M_HSIZE[1:0]` to 3-bit standard AHB `HSIZE[2:0] = {1'b0, HSIZE_2B}`, ties `HSEL = 1'b1`, and feeds LiteX's `AHB2Wishbone` converter.
  * Byte-lane strobes (`wishbone.sel[3:0]`) are decoded from `HSIZE` and `HADDR[1:0]` so 8-bit, 16-bit, and 32-bit reads/writes (such as byte peeks in `spiflash` verification loops) work seamlessly over the 32-bit Wishbone bus.

### 3.2 `crt0.S` — Thumb-2 Startup, VTOR Relocation & Dual Boot Support

Cortex-M3 boots in **Thumb-2** state (`Reset_Handler` LSB must be `1`) and reads `[Initial_MSP, Reset_Vector]` from offset `0x0` of the active boot image. `crt0.S` was written to support **three** distinct execution contexts with the exact same startup file:
1. **BIOS in eNVM (`0x0000_0000`)** with `.data` copied from eNVM to eSRAM1 (`0x2000_8000`).
2. **RAM-loaded `.fbi` / Serialboot apps (`0x2000_0000`)** where `.text` and `.data` already reside at their final RAM addresses (`_fdata_rom == _fdata`).
3. **XIP apps in SPI Flash (`0x7002_0000`)** where `.text`/`.rodata` execute in place at `0x7002_0000` and initialized `.data` is copied from `_fdata_rom` (in flash) to `_fdata` (`0x2000_0000` in eSRAM0).

Key startup actions in `crt0.S`:
* Emits `.section .text` starting immediately with `g_pfnVectors` (`_estack`, `Reset_Handler`, Fault handlers, and `IRQ0..IRQ15` mapped to LiteX's `isr()`).
* Writes the runtime address of `g_pfnVectors` into **`SCB->VTOR` (`0xE000_ED08`)** so interrupts and faults vector to the active image (eNVM, eSRAM0, or XIP Flash).
* Compares `_fdata` against `_fdata_rom`; only runs the `.data` copy loop when `_fdata != _fdata_rom` (avoiding redundant/overlapping self-copy in RAM-boot builds).
* Zeroes `.bss` (`_fbss .. _ebss`), executes `dsb` / `isb` barriers, and calls `main()`.

### 3.3 `system.h` & `irq.h` — CSR Accessors, Barriers & Cycle Delay

* **Big-Ordering 32-bit CSR Access:** LiteX defaults to 32-bit aligned CSRs (`CONFIG_CSR_DATA_WIDTH = 32`, `CONFIG_CSR_ORDERING_BIG`). Because each 32-bit Wishbone word carries the CSR value in native 32-bit lanes, `csr_read_simple()` and `csr_write_simple()` perform direct `volatile uint32_t *` accesses to `0x3000_xxxx`.
* **Cache & Pipeline Synchronization:** Provides `flush_cpu_icache()`, `flush_cpu_dcache()`, and `invd_cpu_dcache_range()` as `dsb` / `isb` barriers for ARMv7-M.
* **Calibration-Safe `cdelay(int i)`:** Implements a deterministic inline Thumb assembly `subs` / `bne` loop so `liblitespi` and BIOS polling timeouts behave accurately at 100 MHz without compiler dead-code elimination.
* **NVIC Mapping (`irq.h`):** Maps LiteX IRQ indices (`uart = 0`, `timer0 = 1`, `buttons = 2`) onto SmartFusion2 `FabricIrq0..15` NVIC enable/clear/mask registers (`0xE000_E100` / `0xE000_E180`).

---

## 4. Soft Peripherals & Build Pipeline (`soc_sf2.py`)

### 4.1 Soft Fabric Peripherals (`targets/future_m2s_creative.py`)

All board I/O pins are claimed directly in `litex_sf2/platforms/m2s_creative.py` as `LVCMOS33` fabric pins and connected to upstream LiteX cores:

* **`uart` (`RS232PHY` + `UART`):** Pins `G3` (`TX`) and `H3` (`RX`) to FTDI FT2232H Channel B at `115200 8N1`.
* **`timer0` (`Timer`):** 32-bit countdown timer used by LiteX BIOS for `serialboot` timeouts and `memspeed` benchmarks.
* **`leds` (`LedChaser`):** Pins `J16, K16, M16, N16` driving the dual bi-color user LEDs.
* **Optional Expansion Cores:** `buttons` (`H12, H13` with IRQ), `pmod_gpio` (`L11, L14, N14, M15`), `mikrobus_spi`, `mikrobus_i2c`, `arduino_spi`, and `arduino_pwm`.

> **CLI Argument Precedence Fix:** Upstream `soc_core_args(parser)` registers its own `--sys-clk-freq` argument that can overwrite custom target defaults inside `soc_core_argdict(args)`. In `targets/future_m2s_creative.py`, we explicitly `soc_kwargs.pop("sys_clk_freq", None)` before instantiating `BaseSoC` so `--sys-clk-freq 100e6` reliably configures the 100 MHz fabric and UART baud accumulator.

### 4.2 eNVM BIOS Embedding & Flash-Wear Saving Workflows

SmartFusion2 FPGA fabric and eNVM are flash-based with finite erase/write endurance. `soc_sf2.py` and `libero/build_libero_project.tcl` implement three distinct update paths:

1. **Full Build (`--build` + `--libero-mode PROGRAM`):** Compiles `bios.bin`, generates `ENVM.cfg` (`LITEX_BIOS` client at eNVM offset `0x0`), synthesizes Verilog with Synplify Pro, runs Place & Route, verifies 100 MHz timing, and programs both FPGA fabric and eNVM via FlashPro5.
2. **Libero eNVM-Only Update (`--update-envm` / `--libero-mode UPDATE_ENVM`):** Skips Synthesis and Place & Route on an existing project and updates only the eNVM client.
3. **Direct OpenOCD eNVM Flash (`--skip-litex-build --prog-bios`):** Uses SoftConsole's `openocd` over FlashPro5 JTAG to write `bios.bin` directly to the eNVM AHB alias (`0x6000_0000`) in ~3 seconds with **zero FPGA fabric flash wear**.

---

## 5. On-Board SST26VF064B SPI Flash Integration (1x & 4x Quad-SPI)

Bringing up the Future Electronics Creative Board's **64-Mbit Microchip SST26VF064B** flash required solving four hardware and protocol subtleties:

### 5.1 Challenge 1: SST26 Power-Up Individual Block Protection (`ULBPR 0x98`)

Unlike Winbond or Macronix NOR flashes that power up unprotected (or unlock via `WRSR 0x00`), the **SST26VF064B** powers up with all sectors **write- and erase-protected** inside a separate 18-byte Block-Protection Register (`BPR`). Standard sector erases (`0x20` / `0xD8`) and page programs (`0x02`) silently fail, leaving flash filled with old data.

* **Solution:** Added `spiflash_global_unprotect()` to `liblitespi/spiflash.c` (enabled by `self.add_constant("SPIFLASH_UNPROTECT", 1)`). Prior to any `spiflash_erase_range()` or `spiflash_write_stream()`, it sends:
  1. `WREN` (`0x06`)
  2. **`ULBPR` (`0x98`, Global Block-Protection Unlock)**
  3. Polls `RDSR` (`0x05`) bit 0 (`BUSY`) until `0`.

### 5.2 Challenge 2: `WP#` (`H14`) and `HOLD#` (`G16`) Pin Handling in `1x` Mode

In `1x` SPI mode (`READ_1_1_1`), `LiteSPI` only requests `cs_n`, `clk`, `mosi`, and `miso`. If `wp_n` and `hold_n` are defined as subsignals inside the `spiflash` 1x resource, `LiteSPI` ignores them or causes PDC port-name mismatches (`PDC-01: port name doesn't exist`).

* **Solution:** Defined standalone `spiflash_wp_n` (`H14`) and `spiflash_hold_n` (`G16`) 1-bit pins in `m2s_creative.py` and explicitly drove both high (`1`) in fabric combinatorial logic whenever `spi_flash_mode == "1x"`.

### 5.3 Challenge 3: Multi-Bit `BIBUF` Tristate Bug in `4x` Quad-SPI Mode (`0xCCCCCCCC` Bug)

When we initially enabled `mode="4x"` (`spiflash4x` with `dq = K12 J13 H14 G16`), memory-mapped reads at `0x7000_0000` returned solid **`0xCCCCCCCC`**, and 1-bit `LiteSPIMaster` register reads (`0x9F` JEDEC ID, `0x35` RDCR) returned **`00 00 00 00`**.

Inspection of the generated Verilog (`m2s_creative.v`) revealed the culprit in LiteX's generic `InferedSDRTristate` (`TSTriple(4)`):

```verilog
// BROKEN generic multi-bit lowering:
assign spiflash4x_dq = inferredsdrtristate_oe ? inferredsdrtristate__o : 4'bz;
```

In Verilog, using a 4-bit vector `inferredsdrtristate_oe` as the condition of `?:` performs a boolean reduction (`oe != 4'b0000`). During every **1-bit SPI command phase** (including `0x9F`, `0x35`, `0x06`, `0x01`, and the 1-bit `0x6B` opcode + 24-bit address of `READ_1_1_4`!):
1. `LiteSPIPHY` sets `oe = 4'b0001` (intending to drive only `dq[0]` / `MOSI` and tri-state `dq[3:1]`).
2. Because `4'b0001` is non-zero, **all four `BIBUF` output drivers turned ON**.
3. `dq_o[3:1]` is `3'b000` in 1-bit mode, so the FPGA actively drove **`dq[3]` (`HOLD#` / `G16`) and `dq[2]` (`WP#` / `H14`) hard LOW (`0V`)** against the board's 10 k$\Omega$ pull-up resistors, while also shorting `dq[1]` (`MISO` / `J13`) low against the flash's `SO` output.
4. Asserting `HOLD# = 0` froze the SST26VF064B state machine during every command/address phase; during the 4-bit data phase (`oe = 4'b0000`), the 10 k$\Omega$ pull-ups pulled `dq[3:2]` high (`11`) while `dq[1:0]` floated low (`00`), producing nibble `4'b1100` = **`0xC`** (`0xCCCCCCCC`).

* **Solution (`SF2SDRTristate` in `litex_sf2/platforms/m2s_creative.py`):** Implemented a custom per-bit `SDRTristate` lowering class registered on `self.toolchain.special_overrides[SDRTristate]` (since `MicrosemiPlatform.get_verilog()` reads `self.toolchain.special_overrides`). It loops over `range(len(io))` and instantiates four independent 1-bit `TSTriple(1)` primitives with per-bit `SDROutput` (`o`, `oe`) and `SDRInput` (`i`):

```verilog
// FIXED per-bit BIBUF lowering:
assign spiflash4x_dq[0] = tstriple0_oe ? tstriple0_o : 1'bz;
assign spiflash4x_dq[1] = tstriple1_oe ? tstriple1_o : 1'bz;
assign spiflash4x_dq[2] = tstriple2_oe ? tstriple2_o : 1'bz;
assign spiflash4x_dq[3] = tstriple3_oe ? tstriple3_o : 1'bz;
```

### 5.4 Challenge 4: SST26VF064B Non-Volatile `IOC` Quad-Enable Bit & Clock Calibration

Unlike the `SST26VF064BA`, the **SST26VF064B** powers up with `IOC = 0` in Configuration Register `0x35`, keeping pins `H14` and `G16` in `WP#`/`HOLD#` mode until `IOC` (bit 1 of CR) is written. Furthermore, sending `EQIO` (`0x38`) switches the SST26 into 4-4-4 SQI mode, which breaks 1-bit opcodes like `READ_1_1_4` (`0x6B`).

* **Solution:** Exported `self.add_constant("SPIFLASH_MODULE_QUAD_ENABLE_WRR_CR1_BIT1", 1)` in `4x` mode. During `spiflash_init()`, `liblitespi/spiflash.c` reads `RDSR` (`0x05`) and `RDCR` (`0x35`) `[0x08 -> 0x0A]`, issues `WREN` (`0x06`) + 3-byte `WRSR` (`0x01`, `SR`, `CR | 0x02`), waits for `BUSY` to clear, and verifies `(RDCR & 0x02) != 0` while keeping the chip in standard SPI command mode for `READ_1_1_4` (`0x6B`).
* **Auto-Calibration (`spiflash_freq_init`):** At 100 MHz `sys_clk`, `spiflash_freq_init()` tests `div: 4` (`25 MHz`) and `div: 2` (`50 MHz`) by comparing the CRC32 of the first 256-byte flash page. Because round-trip FPGA fabric + `BIBUF` pad + PCB trace delay exceeds half a 50 MHz period without input delay tuning, `div: 2` produces a CRC mismatch (`69826ab9` vs `5e15c727`), and `liblitespi` automatically locks to rock-solid **25 MHz (`div: 4`)**, delivering **9.0 MiB/s** sequential throughput (up **3.33x** from `2.7 MiB/s` in `1x` mode).

---

## 6. Execute-In-Place (XIP) Architecture (`0x70020000`)

### 6.1 Overcoming ARMv7-M Execute-Never (`XN`)

In normal builds (`--with-spi-flash`), `spiflash` is mapped to `FIC_0` Region 1 at `0x5000_0000`. In the ARMv7-M architecture manual, `0x4000_0000 – 0x5FFF_FFFF` is the **Peripheral** memory region, which enforces **`XN = 1` (Execute-Never)** unconditionally in silicon (even if an MPU region attempts to grant execute permission). Branching to `0x5002_0000` immediately triggers an Instruction Access Violation (`IACCVIOL`) HardFault.

To enable XIP without disturbing existing `0x5000_0000` workflows:
1. `mss_config.py` enables **`USE_FAB_REGION_2:true`**, opening the `0x7000_0000 – 0x7FFF_FFFF` External RAM (`XN = 0`) window on `FIC_0`.
2. Passing `--with-spi-flash-xip` to `targets/future_m2s_creative.py` sets `self.mem_map["spiflash"] = 0x70000000` (modifying the SoC instance's mutable `self.mem_map` rather than `self.cpu.mem_map`, which is a read-only property returning a fresh dictionary) and exports `SPIFLASH_XIP_ADDRESS = 0x70020000`.

### 6.2 BIOS `xipboot` Handover Sequence (`cmd_spiflash.c`)

Unlike `flashboot` (which expects an 8-byte `[length][crc32]` `.fbi` header, copies the payload into `MAIN_RAM`, and jumps to `0x2000_0000`), XIP images are flashed at offset `0x20000` (`0x7002_0000`) as **raw `.bin` files** starting directly with the Cortex-M3 vector table.

The custom `xipboot` BIOS command performs a clean architectural handover:
1. Reads `msp = *(uint32_t *)0x70020000` and `reset_pc = *(uint32_t *)0x70020004`.
2. Validates that `msp` points into valid SmartFusion2 eSRAM (`0x2000_0000 .. 0x2001_0000`) and `reset_pc` has Thumb bit 0 set (`reset_pc & 1`) and falls within the `spiflash` XIP window (`0x7000_0000 .. 0x707F_FFFF`).
3. Flushes UART TX (`uart_sync()`), disables interrupts (`__asm__ volatile("cpsid i")`), stops SysTick (`0xE000_E010 = 0`), clears all NVIC enables (`ICER0..7`) and pending bits (`ICPR0..7`).
4. Writes `0x7002_0000` to `SCB->VTOR` (`0xE000_ED08`), executes `dsb` + `isb`, loads `MSP`, re-enables `PRIMASK` cleanly for `crt0.S`, and branches (`bx`) to `reset_pc`.

### 6.3 Standalone XIP Application Build (`examples/xip_demo/`)

To prevent build artifacts or linker flags from clashing with `litex_bare_metal_demo`, `examples/xip_demo/` provides an isolated project:
* **`linker_xip.ld`:**
  * Places `.text`, `.rodata`, and `.ARM.exidx` in `xip_flash` (`ORIGIN = 0x70020000, LENGTH = 0x007E0000`).
  * Explicitly anchors **`*crt0.o(.text)`** as the very first input section in `.text` so `g_pfnVectors` is guaranteed to sit at `0x7002_0000` (preventing Thumb functions from displacing `[MSP, Reset_Handler]`).
  * Places `.data` and `.ramfunc` in `main_ram` (`0x2000_0000`) with `AT(_fdata_rom)` in `xip_flash`, and `.bss` + `_estack` (`0x2000_8000`) in `main_ram`.
* **`Makefile`:** Compiles with `-ffunction-sections -fdata-sections` and links against LiteX's `libcompiler_rt`, `libbase`, `libc` (picolibc), and `libgcc` using `-Wl,--start-group ... -Wl,--end-group` (avoiding `-Wl,--whole-archive`, which otherwise causes duplicate float comparison symbol collisions like `__gtdf2` between `libcompiler_rt` and `libgcc`).

---

## 7. Host Serial & Flash Staging Utility (`mpfs-terminal.py`)

LiteX's default `litex_term` assumes either a soft-CPU SFL payload or raw RAM boot without awareness of `.fbi` headers during manual SPI flash staging. `mpfs-terminal.py` was tailored specifically for the SmartFusion2 workflow:

* **Serialboot Handshake Engine:** Detects the BIOS `sL5DdSMmkekro` magic string and streams memory frames over the `115200` baud FTDI link.
* **Automatic `.bin` / `.fbi` Header Management:**
  * For direct RAM execution (`--kernel app.fbi`), automatically strips the 8-byte `.fbi` header so `0x2000_0000` receives the raw vector table.
  * For non-XIP `flashboot` staging (`--no-boot --pack-fbi`), prepends `[length_le32][crc32_le32]`.
  * For XIP staging (`--kernel xip_demo.bin --kernel-adr 0x20001000 --no-boot`), uploads the exact raw binary into eSRAM0 and sends the SFL `ABORT` frame so the user drops straight to `litex>` with the exact `flash_erase_range` and `flash_write` commands printed on screen.

---

## 8. Summary of Files Modified Outside the SDK Repository

If setting up a fresh machine with `/opt/litex`, apply these two upstream LiteX software patches alongside `m2s_litex_sdk`:

1. **`/opt/litex/litex/litex/soc/software/liblitespi/spiflash.c`:**
   * Add `spiflash_global_unprotect()` (`WREN 0x06` + `ULBPR 0x98` + `RDSR` busy wait) gated by `#ifdef SPIFLASH_UNPROTECT`, called once at the start of `spiflash_erase_range()` and `spiflash_write_stream()`.
   * Ensure `SPIFLASH_MODULE_QUAD_ENABLE_WRR_CR1_BIT1` branch is present in `spiflash_enable_quad_mode()` (supported in recent upstream LiteX) and keep `//#define SPIFLASH_DEBUG` commented out for production builds.
2. **`/opt/litex/litex/litex/soc/software/bios/cmds/cmd_spiflash.c`:**
   * Include `<generated/soc.h>`, `<system.h>`, and `<libbase/uart.h>`.
   * Add the `xipboot` command handler gated by `#if defined(SPIFLASH_XIP_ADDRESS) && defined(__arm__)` to validate the vector table at `SPIFLASH_XIP_ADDRESS`, quiesce interrupts/SysTick, relocate `SCB->VTOR`, set `MSP`, and branch to `Reset_Handler`.