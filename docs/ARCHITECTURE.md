# SmartFusion2 + LiteX Architecture Reference (SDK v1.00)

## 1. Block Diagram

```text
External Creative Board I/O        Libero Hard / SmartDesign Blocks             LiteX Soft Fabric (50 MHz cd_sys)
───────────────────────────        ────────────────────────────────             ─────────────────────────────────
clk50 (H16, 50 MHz) ─────────────► sf2_clk_rst (SmartDesign)
devrst_n (DEVRST_N / SW1) ───────►  ├── SYSRESET_POR
                                    ├── FABOSC_0 (50 MHz RC Osc)
                                    ├── CCC_0 (FCCC PLL: GL0 = 50 MHz) ───────► _SF2SubsystemCRG (cd_sys.clk / rst)
                                    └── CORERESETP_0 (MSS_READY, RESET_N_F2M)
                                              │  (50 MHz MCCC_CLK_BASE)
                                              ▼
                                   m3_sys_MSS (Bare MSS:1.1.500)
                                    ├── MSS_CCC (M3_CLK = 100 MHz, FIC0 = /2)
                                    ├── Cortex-M3 + 256 KB eNVM + 64 KB eSRAM
                                    ├── FIC_0_AHB_M (50 MHz, 32-bit AHB-Lite) ─► AHB2Wishbone (HSEL=1, HSIZE[2:0])
                                    │                                             └──► CSR Interconnect @ 0x30000000
                                    │                                                   ├── ctrl / identifier / timer0
FTDI UART (G3/H3) ◄───────────────┼───────────────────────────────────────────────────┼── uart (RS232PHY 115200 8N1)
User LEDs (J16/K16/M16/N16) ◄─────┼───────────────────────────────────────────────────┼── leds (LedChaser)
Buttons / SPI / I2C / PWM ◄───────┼───────────────────────────────────────────────────┴── optional LiteX soft cores
                                    └── MSS_INT_F2M[15:0] (FabricIrq0..15) ◄────────── SoCIRQHandler
```

---

## 2. Why the Single-`GL0` 50 MHz Clock Tree Matters

SmartFusion2's internal `MSS_CCC` sets its input reference expectation (`CLK_BASE`) to the **lowest** enabled clock among `M3_CLK`, `APB_0/1_CLK`, and `FIC_0_CLK`. When `M3_CLK = 100 MHz` and `FIC_0_CLK = 50 MHz` (`FIC32_0_DIVISOR = 2`), `MSS_CCC` expects a **50.00 MHz** input on `MCCC_CLK_BASE` and multiplies it internally by 2 to generate the 100 MHz Cortex-M3 clock.

In `mss_config.py`, `FAB_CCC_0` generates a single **50.00 MHz** PLL global output (`GL0`) that drives:
1. `m3_sys_MSS:MCCC_CLK_BASE`
2. `CORERESETP_0:CLK_BASE`
3. `FIC_0_CLK` -> LiteX `cd_sys.clk`

This guarantees the Cortex-M3 runs at **100 MHz** while both sides of the `FIC_0` AHB-to-Wishbone bridge run synchronously at **50 MHz** from the exact same global clock buffer, preventing 2:1 pipelined AHB-Lite transaction drops and keeping the LiteX soft UART locked to **115,200 baud**.

---

## 3. Memory Map & Non-Overlapping 64 KB eSRAM Split

| Region Name | Cortex-M3 Address Range | Size | Physical Backing & Role |
| :--- | :--- | :--- | :--- |
| `rom` | `0x0000_0000` – `0x0003_FFFF` | `256 KB` | MSS eNVM boot mirror (physical flash window at `0x6000_0000`). Holds upstream LiteX `bios.bin`. |
| `main_ram` | `0x2000_0000` – `0x2000_7FFF` | `32 KB` | Lower half of MSS eSRAM. Target destination for `serialboot` (`litex_term --kernel-adr 0x20000000`) and `litex_bare_metal_demo`. |
| `sram` | `0x2000_8000` – `0x2000_FFFF` | `32 KB` | Upper half of MSS eSRAM. Holds `.data`, `.bss`, and downward-growing stack (`_fstack = 0x20010000`). |
| `csr` (`io0`) | `0x3000_0000` – `0x3000_FFFF` | `64 KB` | `FIC_0` Master Region 0 -> LiteX Wishbone CSR registers (`little` ordering, 32-bit aligned). |
| MSS `SYSREG` | `0x4003_8000` – `0x4003_8FFF` | `4 KB` | Used in `crt0.S` only to disable Watchdog (`0x4003806C`) and release `FIC_0` reset (`0x40038048`). |

Splitting the 64 KB eSRAM on exact **32 KB (`0x8000`) power-of-2 boundaries** prevents LiteX's `SoCRegion` decoder from rounding `main_ram` upward into the BIOS stack (`sram`) during `serialboot` transfers.

---

## 4. Interrupt Routing (`MSS_INT_F2M[15:0]`)

LiteX peripheral interrupt lines connect to `m3_sys_MSS.MSS_INT_F2M[15:0]`, which map onto Cortex-M3 NVIC external interrupts **34 .. 49** (`FabricIrq0_IRQn` .. `FabricIrq15_IRQn`, ARMv7-M `IPSR` exception numbers **50 .. 65**):

| LiteX IRQ Index | `MSS_INT_F2M` Bit | NVIC External IRQ | ARMv7-M `IPSR` | Default Peripheral |
| :---: | :---: | :---: | :---: | :--- |
| `0` | `0` | `34` (`NVIC_ISER1[2]`) | `50` | LiteX soft `uart` |
| `1` | `1` | `35` (`NVIC_ISER1[3]`) | `51` | LiteX `timer0` |
| `2` | `2` | `36` (`NVIC_ISER1[4]`) | `52` | LiteX `buttons` (`--with-buttons`) |
