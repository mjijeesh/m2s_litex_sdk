"""
litex_sf2/cpu/smartfusion2_m3/core.py — LiteX Hard-Core CPU Wrapper for SmartFusion2 M3.

Adapts Microchip's hard `m3_sys_MSS` and `sf2_clk_rst` blocks into a standard LiteX
`CPU` object so `SoCCore` can:
  1. Bridge `FIC_0` (32-bit AHB-Lite Master) onto LiteX's 32-bit Wishbone bus via
     `AHB2Wishbone`, automatically tying `HSEL=1` and zero-extending 2-bit `HSIZE`.
  2. Route LiteX soft peripheral interrupts (`uart`, `timer0`, `buttons`, etc.) into
     `MSS_INT_F2M[15:0]` (`FabricIrq0_IRQn` .. `FabricIrq15_IRQn`).
  3. Compile upstream `picolibc`, `libcompiler_rt`, `libbase`, `bios`, and
     `litex_bare_metal_demo` with ARM Cortex-M3 Thumb-2 flags (`-mcpu=cortex-m3 -mthumb`).
"""
from pathlib import Path
from migen import *

from litex.soc.cores.cpu import CPU
from litex.soc.interconnect import ahb
from litex_sf2.cpu.smartfusion2_m3.mss_config import MSSMinimalConfig


def _ahb_sig(bus, *candidates, width: int = 1):
    """
    Resolve an AHBInterface signal attribute across different LiteX releases
    (for example `addr` vs. `haddr`, or `readyout` vs. `hreadyout`).
    """
    for name in candidates:
        if hasattr(bus, name):
            return getattr(bus, name)
    return Signal(width)


class SmartFusion2M3(CPU):
    """
    LiteX CPU definition for the Microchip SmartFusion2 Hard ARM Cortex-M3.
    """
    category             = "hardcore"
    family               = "arm"
    name                 = "smartfusion2_m3"
    human_name           = "Microchip SmartFusion2 Cortex-M3 (Minimal FIC_0)"
    variants             = ["standard"]
    data_width           = 32
    endianness           = "little"
    gcc_triple           = ("arm-none-eabi",)
    clang_triple         = "thumbv7m-none-eabi"
    linker_output_format = "elf32-littlearm"
    nop                  = "nop"

    # SmartFusion2 Cortex-M3 FIC_0 fabric master windows (256 MB each)
    #io_regions           = {0x30000000: 0x10000000, 0x50000000: 0x10000000}
    # 0x30000000 (FIC_0 Region 0) = uncached CSR/MMIO;
    # 0x50000000 (FIC_0 Region 1) = left out of io_regions so cached/MMAP slaves (spiflash) are permitted.
    io_regions = {0x30000000: 0x10000000}

    # Default LiteX IRQ index assignments on MSS_INT_F2M[15:0]
    interrupts = {
        "uart":    0,   # MSS_INT_F2M[0] -> NVIC FabricIrq0_IRQn (External IRQ 34)
        "timer0":  1,   # MSS_INT_F2M[1] -> NVIC FabricIrq1_IRQn (External IRQ 35)
        "buttons": 2,   # MSS_INT_F2M[2] -> NVIC FabricIrq2_IRQn (External IRQ 36)
    }

    @property
    def mem_map(self) -> dict:
        """
        Return the Cortex-M3 system memory map used by LiteX linker script generation.

        The 64 KB internal eSRAM (`0x20000000 .. 0x2000FFFF`) is partitioned on clean
        32 KB power-of-2 boundaries so `SoCRegion` never rounds `main_ram` into `sram`:
          - `rom`      (`0x00000000`, 256 KB): eNVM boot mirror (executes LiteX BIOS)
          - `main_ram` (`0x20000000`,  32 KB): SerialBoot / OpenOCD RAM application slot
          - `sram`     (`0x20008000`,  32 KB): BIOS & demo `.data`, `.bss`, and stack
          - `csr`      (`0x30000000`,  64 KB): FIC_0 Wishbone CSR peripheral bank
          - `spiflash` (`0x50000000`,  64 KB): FIC_0 Wishbone SPI Flash peripheral bank
        """
        return {
            "rom":      0x00000000,
            "main_ram": 0x20000000,
            "sram":     0x20008000,
            "csr":      0x30000000,
            "spiflash": 0x50000000,
        }


    @property
    def gcc_flags(self) -> str:
        """Return GCC compilation flags for Cortex-M3 Thumb-2 bare-metal code."""
        return "-mcpu=cortex-m3 -mthumb -mno-unaligned-access -D__smartfusion2_m3__"

    @property
    def clang_flags(self) -> str:
        """Return Clang compilation flags for Cortex-M3 Thumb-2 bare-metal code."""
        return "-mcpu=cortex-m3 -mthumb -mno-unaligned-access -D__smartfusion2_m3__"

    def __init__(self, platform, variant: str = "standard"):
        """
        Initialize the SmartFusion2M3 CPU wrapper, internal clock/reset handshake
        signals, and the 32-bit `FIC_0` AHB-Lite peripheral master bus.
        """
        super().__init__()
        self.platform      = platform
        self.variant       = variant
        self.reset         = Signal()
        self.reset_address = self.mem_map["rom"]
        self.interrupt     = Signal(16)
        self.periph_buses  = []
        self.memory_buses  = []

        self.clk_rst_module_name = "sf2_clk_rst"
        self.mss_module_name     = "m3_sys_MSS"

        # Scalar clock & reset nets connecting sf2_clk_rst <-> m3_sys_MSS <-> LiteX CRG
        self.mccc_clk_base     = Signal()
        self.fic0_clk          = Signal()
        self.pll_lock          = Signal()
        self.mss_reset_n_f2m   = Signal()
        self.mss_reset_n_m2f   = Signal()
        self.fic2_apb_preset_n = Signal()
        self.mss_ready         = Signal()
        self.init_done         = Signal()
        self.power_on_reset_n  = Signal()
        self.fab_reset_n       = Signal(reset=1)

        # SmartFusion2 FIC_0 exports a 2-bit HSIZE[1:0]; zero-extended to 3 bits in do_finalize()
        self._fic0_hsize_2b    = Signal(2)

        cfg = getattr(platform, "_sf2_mss_config", None) or MSSMinimalConfig(device=platform.device)
        cfg.validate()
        self.mss_config = cfg

        # Register FIC_0 AHB-Lite master with LiteX SoCBusHandler (auto-adapted via AHB2Wishbone)
        self.fic0_m = ahb.AHBInterface(data_width=32, address_width=32)
        self.periph_buses.append(self.fic0_m)

    def set_reset_address(self, reset_address):
        """Record the CPU boot reset vector base (defaults to eNVM mirror at 0x00000000)."""
        self.reset_address = self.mem_map["rom"] if reset_address is None else reset_address

    def emit_tcl(self, build_dir: Path) -> dict:
        """Emit `litex_mss_config.tcl` and `litex_mss_config.json` into `build_dir`."""
        return self.mss_config.save(build_dir)

    def do_finalize(self):
        """
        Emit Verilog blackbox instances for `sf2_clk_rst` and `m3_sys_MSS` and adapt
        AHB-Lite `HSEL` / `HSIZE` signals for LiteX's `AHB2Wishbone` bridge.
        """
        super().do_finalize()

        # SmartFusion2 FIC_0 AHB-Lite master has no HSEL pin and a 2-bit HSIZE port.
        # Tie HSEL=1 permanently and zero-extend HSIZE[1:0] -> HSIZE[2:0].
        fic0_sel = _ahb_sig(self.fic0_m, "sel", "hsel", width=1)
        fic0_sz  = _ahb_sig(self.fic0_m, "size", "hsize", width=3)
        self.comb += [
            fic0_sel.eq(1),
            fic0_sz.eq(Cat(self._fic0_hsize_2b, Constant(0, 1))),
        ]

        # Request physical 50 MHz oscillator input (H16) and dedicated DEVRST_N reset pad
        clk50_pad  = self.platform.request("clk50")
        devrst_pad = self.platform.request("devrst_n")

        # Blackbox 1: Clock & Reset SmartDesign (sf2_clk_rst)
        self.specials += Instance(
            self.clk_rst_module_name,
            i_CLK0_PAD=clk50_pad,
            i_DEVRST_N=devrst_pad,
            i_FAB_RESET_N=self.fab_reset_n,
            i_MSS_RESET_N_M2F=self.mss_reset_n_m2f,
            o_MCCC_CLK_BASE=self.mccc_clk_base,
            o_FIC_0_CLK=self.fic0_clk,
            o_PLL_LOCK=self.pll_lock,
            o_MSS_RESET_N_F2M=self.mss_reset_n_f2m,
            i_FIC_2_APB_M_PRESET_N=self.fic2_apb_preset_n,
            o_MSS_READY=self.mss_ready,
            o_INIT_DONE=self.init_done,
            o_POWER_ON_RESET_N=self.power_on_reset_n,
        )

        # Blackbox 2: Minimal Hard Cortex-M3 MSS macro (m3_sys_MSS)
        self.specials += Instance(
            self.mss_module_name,
            i_MCCC_CLK_BASE=self.mccc_clk_base,
            i_MCCC_CLK_BASE_PLL_LOCK=self.pll_lock,
            i_MSS_RESET_N_F2M=self.mss_reset_n_f2m,
            o_MSS_RESET_N_M2F=self.mss_reset_n_m2f,
            o_FIC_2_APB_M_PRESET_N=self.fic2_apb_preset_n,
            i_FIC_2_APB_M_PRDATA=Constant(0, 32),
            i_FIC_2_APB_M_PREADY=Constant(1, 1),
            i_FIC_2_APB_M_PSLVERR=Constant(0, 1),
            i_MSS_INT_F2M=self.interrupt,
            o_FIC_0_AHB_M_HADDR=_ahb_sig(self.fic0_m, "addr", "haddr", width=32),
            o_FIC_0_AHB_M_HTRANS=_ahb_sig(self.fic0_m, "trans", "htrans", width=2),
            o_FIC_0_AHB_M_HWRITE=_ahb_sig(self.fic0_m, "write", "hwrite", width=1),
            o_FIC_0_AHB_M_HSIZE=self._fic0_hsize_2b,
            o_FIC_0_AHB_M_HWDATA=_ahb_sig(self.fic0_m, "wdata", "hwdata", width=32),
            i_FIC_0_AHB_M_HRDATA=_ahb_sig(self.fic0_m, "rdata", "hrdata", width=32),
            i_FIC_0_AHB_M_HREADY=_ahb_sig(self.fic0_m, "readyout", "hreadyout", "ready", width=1),
            i_FIC_0_AHB_M_HRESP=_ahb_sig(self.fic0_m, "resp", "hresp", width=1),
        )
