"""
litex_sf2/cpu/smartfusion2_m3/core.py — LiteX Hard-Core CPU Wrapper for SmartFusion2 M3.
"""
from pathlib import Path
from migen import *

from litex.soc.cores.cpu import CPU
from litex.soc.interconnect import ahb
from litex_sf2.cpu.smartfusion2_m3.mss_config import MSSMinimalConfig


def _ahb_sig(bus, *candidates, width: int = 1):
    for name in candidates:
        if hasattr(bus, name):
            return getattr(bus, name)
    return Signal(width)


class SmartFusion2M3(CPU):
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

    io_regions = {0x30000000: 0x10000000}

    interrupts = {
        "uart":    0,
        "timer0":  1,
        "buttons": 2,
    }

    @property
    def mem_map(self) -> dict:
        return {
            "rom":      0x00000000,
            "main_ram": 0x20000000,
            "sram":     0x20008000,
            "csr":      0x30000000,
            "spiflash": 0x50000000,
            "ddr2":     0xA0000000,
        }

    @property
    def gcc_flags(self) -> str:
        return "-mcpu=cortex-m3 -mthumb -mno-unaligned-access -D__smartfusion2_m3__"

    @property
    def clang_flags(self) -> str:
        return "-mcpu=cortex-m3 -mthumb -mno-unaligned-access -D__smartfusion2_m3__"

    def __init__(self, platform, variant: str = "standard"):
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

        self.mccc_clk_base     = Signal()
        self.fic0_clk          = Signal()
        self.pll_lock          = Signal()
        self.mss_reset_n_f2m   = Signal()
        self.mss_reset_n_m2f   = Signal()
        self.fic2_apb_preset_n = Signal()
        self.mss_ready         = Signal()
        self.init_done         = Signal()
        self.ddr_ready         = Signal()
        self.power_on_reset_n  = Signal()
        self.fab_reset_n       = Signal(reset=1)

        self._fic0_hsize_2b    = Signal(2)

        cfg = getattr(platform, "_sf2_mss_config", None) or MSSMinimalConfig(device=platform.device)
        cfg.validate()
        self.mss_config = cfg

        self.fic0_m = ahb.AHBInterface(data_width=32, address_width=32)
        self.periph_buses.append(self.fic0_m)

    def set_reset_address(self, reset_address):
        self.reset_address = self.mem_map["rom"] if reset_address is None else reset_address

    def emit_tcl(self, build_dir: Path) -> dict:
        return self.mss_config.save(build_dir)

    def do_finalize(self):
        super().do_finalize()

        fic0_sel = _ahb_sig(self.fic0_m, "sel", "hsel", width=1)
        fic0_sz  = _ahb_sig(self.fic0_m, "size", "hsize", width=3)
        self.comb += [
            fic0_sel.eq(1),
            fic0_sz.eq(Cat(self._fic0_hsize_2b, Constant(0, 1))),
        ]

        clk50_pad  = self.platform.request("clk50")
        devrst_pad = self.platform.request("devrst_n")

        if self.mss_config.with_mddr:
            # Unified SmartDesign (sf2_clk_rst) wraps m3_sys_MSS + CoreConfigP + CoreResetP
            mddr_pads = self.platform.request("mddr")
            self.specials += Instance(
                self.clk_rst_module_name,
                i_CLK0_PAD=clk50_pad,
                i_DEVRST_N=devrst_pad,
                i_FAB_RESET_N=self.fab_reset_n,
                o_FIC_0_CLK=self.fic0_clk,
                o_PLL_LOCK=self.pll_lock,
                o_MSS_READY=self.mss_ready,
                o_DDR_READY=self.ddr_ready,
                o_INIT_DONE=self.init_done,
                o_POWER_ON_RESET_N=self.power_on_reset_n,
                i_MSS_INT_F2M=self.interrupt,
                o_FIC_0_AHB_M_HADDR=_ahb_sig(self.fic0_m, "addr", "haddr", width=32),
                o_FIC_0_AHB_M_HTRANS=_ahb_sig(self.fic0_m, "trans", "htrans", width=2),
                o_FIC_0_AHB_M_HWRITE=_ahb_sig(self.fic0_m, "write", "hwrite", width=1),
                o_FIC_0_AHB_M_HSIZE=self._fic0_hsize_2b,
                o_FIC_0_AHB_M_HWDATA=_ahb_sig(self.fic0_m, "wdata", "hwdata", width=32),
                i_FIC_0_AHB_M_HRDATA=_ahb_sig(self.fic0_m, "rdata", "hrdata", width=32),
                i_FIC_0_AHB_M_HREADY=_ahb_sig(self.fic0_m, "readyout", "hreadyout", "ready", width=1),
                i_FIC_0_AHB_M_HRESP=_ahb_sig(self.fic0_m, "resp", "hresp", width=1),
                o_MDDR_ADDR=mddr_pads.addr,
                o_MDDR_BA=mddr_pads.ba,
                o_MDDR_CAS_N=mddr_pads.cas_n,
                o_MDDR_CKE=mddr_pads.cke,
                o_MDDR_CLK=mddr_pads.clk,
                o_MDDR_CLK_N=mddr_pads.clk_n,
                o_MDDR_CS_N=mddr_pads.cs_n,
                o_MDDR_ODT=mddr_pads.odt,
                o_MDDR_RAS_N=mddr_pads.ras_n,
                o_MDDR_RESET_N=mddr_pads.reset_n,
                o_MDDR_WE_N=mddr_pads.we_n,
                io_MDDR_DQ=mddr_pads.dq,
                io_MDDR_DQS=mddr_pads.dqs,
                io_MDDR_DQS_N=mddr_pads.dqs_n,
                io_MDDR_DM_RDQS=mddr_pads.dm_rdqs,
                i_MDDR_DQS_TMATCH_0_IN=mddr_pads.dqs_tmatch_0_in,
                o_MDDR_DQS_TMATCH_0_OUT=mddr_pads.dqs_tmatch_0_out,
            )
        else:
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