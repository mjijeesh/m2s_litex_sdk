"""
litex_sf2/platforms/m2s_creative.py — Future Electronics SmartFusion2 Creative Board Platform.

Target Silicon : M2S025-1VF256 (Libero die `PA4M2500_N`, 256-ball VF256 BGA)
All board peripherals are exposed directly as FPGA fabric pins so LiteX soft IP
(`UART`, `LedChaser`, `GPIOIn`, `GPIOOut`, `SPIMaster`, `I2CMaster`, `PWM`) can
claim them without any hard MSS peripheral pin multiplexing or clock divider ambiguity.
"""

from migen import Module, TSTriple
from litex.build.generic_platform import IOStandard, Pins, Subsignal
from litex.build.io import SDRInput, SDROutput, SDRTristate
from litex.build.microsemi import MicrosemiPlatform


class SF2SDRTristate(Module):
    """Per-bit SDRTristate lowering so multi-bit buses (e.g. spiflash4x_dq[3:0])
    get independent BIBUF output-enables instead of a single vector reduction."""
    @staticmethod
    def lower(dr):
        return SF2SDRTristate(dr.io, dr.o, dr.oe, dr.i, dr.clk)

    def __init__(self, io, o, oe, i, clk):
        for bit in range(len(io)):
            _t  = TSTriple(1)
            self.specials += _t.get_tristate(io[bit])
            self.specials += SDROutput(
                i   = o[bit],
                o   = _t.o,
                clk = clk,
            )
            self.specials += SDROutput(
                i   = oe[bit] if len(oe) > 1 else oe,
                o   = _t.oe,
                clk = clk,
            )
            self.specials += SDRInput(
                i   = _t.i,
                o   = i[bit],
                clk = clk,
            )



# Verified VF256 ball assignments from the SmartFusion2 Creative Board schematic & PDCs
_io = [
    # 50 MHz on-board crystal oscillator routed to hardwired FCCC CLK0_PAD
    ("clk50", 0, Pins("H16"), IOStandard("LVCMOS33")),

    # Dedicated active-low silicon reset button (SW1 -> SYSRESET macro)
    # Note: Automatically stripped from `*_io.pdc` before Libero Place-and-Route.
    ("devrst_n", 0, Pins("DEVRST_N")),

    # FTDI FT2232H Channel B USB-UART bridge -> LiteX Soft UART (`serial`)
    #   G3 = FPGA TX -> FTDI RXD
    #   H3 = FPGA RX <- FTDI TXD
    ("serial", 0,
        Subsignal("tx", Pins("G3")),
        Subsignal("rx", Pins("H3")),
        IOStandard("LVCMOS33"),
    ),

    # Dual bi-color user LEDs (LED1 Green/Red, LED2 Green/Red)
    ("user_led", 0, Pins("J16"), IOStandard("LVCMOS33")),
    ("user_led", 1, Pins("K16"), IOStandard("LVCMOS33")),
    ("user_led", 2, Pins("M16"), IOStandard("LVCMOS33")),
    ("user_led", 3, Pins("N16"), IOStandard("LVCMOS33")),

    # User pushbuttons (SW2 = H12, SW3 = H13)
    ("user_btn", 0, Pins("H12"), IOStandard("LVCMOS33")),
    ("user_btn", 1, Pins("H13"), IOStandard("LVCMOS33")),

    # On-board 64-Mbit SST26VF064B SPI Serial Flash (routed to LiteX soft SPI)
    # On-board 64-Mbit SST26VF064B SPI Serial Flash (1x SPI + standalone WP#/HOLD#)
    ("spiflash", 0,
        Subsignal("cs_n", Pins("J12")),
        Subsignal("clk",  Pins("J14")),
        Subsignal("mosi", Pins("K12")),
        Subsignal("miso", Pins("J13")),
        IOStandard("LVCMOS33"),
    ),
    ("spiflash_wp_n",   0, Pins("H14"), IOStandard("LVCMOS33")),
    ("spiflash_hold_n", 0, Pins("G16"), IOStandard("LVCMOS33")),

    # Optional 4x Quad-SPI pin mapping for SST26VF064B
    ("spiflash4x", 0,
        Subsignal("cs_n", Pins("J12")),
        Subsignal("clk",  Pins("J14")),
        Subsignal("dq",   Pins("K12 J13 H14 G16")),
        IOStandard("LVCMOS33"),
    ),
    

    # mikroBUS expansion socket (SPI, I2C, and INT/RST/PWM lines)
    ("mikrobus_spi", 0,
        Subsignal("cs_n", Pins("T12")),
        Subsignal("miso", Pins("T13")),
        Subsignal("mosi", Pins("R13")),
        Subsignal("clk",  Pins("R12")),
        IOStandard("LVCMOS33"),
    ),
    ("mikrobus_i2c", 0,
        Subsignal("scl", Pins("T7")),
        Subsignal("sda", Pins("R6")),
        IOStandard("LVCMOS33"),
    ),
    ("mikrobus_int", 0, Pins("R9"), IOStandard("LVCMOS33")),

    # PMOD 6-pin header (D0..D3)
    ("pmod_gpio", 0, Pins("L11 L14 N14 M15"), IOStandard("LVCMOS33")),

    # Arduino / Display-Touch shield header (SPI & PWM backlight pin)
    ("arduino_spi", 0,
        Subsignal("clk",  Pins("P13")),
        Subsignal("mosi", Pins("P10")),
        Subsignal("miso", Pins("P12")),
        Subsignal("cs_n", Pins("N10")),
        IOStandard("LVCMOS33"),
    ),
    ("arduino_pwm", 0, Pins("M10"), IOStandard("LVCMOS33")),

    # Dedicated hardwired DDR2 (16-bit) external pads
    # Dedicated hardwired MDDR (DDR2 x16) pads on M2S025-1VF256
    # Note: Automatically stripped from `*_io.pdc` so Libero binds dedicated MDDR balls.
    ("mddr", 0,
        Subsignal("addr",             Pins(" ".join(f"MDDR_A{i}" for i in range(16)))),
        Subsignal("ba",               Pins("MDDR_BA0 MDDR_BA1 MDDR_BA2")),
        Subsignal("cas_n",            Pins("MDDR_CAS_N")),
        Subsignal("cke",              Pins("MDDR_CKE")),
        Subsignal("clk",              Pins("MDDR_CLK")),
        Subsignal("clk_n",            Pins("MDDR_CLK_N")),
        Subsignal("cs_n",             Pins("MDDR_CS_N")),
        Subsignal("odt",              Pins("MDDR_ODT")),
        Subsignal("ras_n",            Pins("MDDR_RAS_N")),
        Subsignal("we_n",             Pins("MDDR_WE_N")),
        Subsignal("dq",               Pins(" ".join(f"MDDR_DQ{i}" for i in range(16)))),
        Subsignal("dqs_tmatch_0_in",  Pins("MDDR_TMATCH_IN")),
        Subsignal("dqs_tmatch_0_out", Pins("MDDR_TMATCH_OUT")),
        Subsignal("dqs",              Pins("MDDR_DQS0 MDDR_DQS1")),
        Subsignal("dqs_n",            Pins("MDDR_DQS_N0 MDDR_DQS_N1")),
        Subsignal("dm_rdqs",          Pins("MDDR_DM0 MDDR_DM1")),
        Subsignal("reset_n",          Pins("MDDR_RESET_N")),
    ),
]


class Platform(MicrosemiPlatform):
    """LiteX Microsemi/Libero SoC platform for the SmartFusion2 Creative Board."""
    default_clk_name   = "clk50"
    default_clk_period = 1e9 / 50e6

    def __init__(self, toolchain: str = "libero_soc"):
        """Initialize M2S025-1VF256 platform with Libero SoC toolchain support."""
        super().__init__("M2S025-1VF256", _io, connectors=[], toolchain=toolchain)
        self.toolchain.special_overrides = dict(self.toolchain.special_overrides)
        self.toolchain.special_overrides[SDRTristate] = SF2SDRTristate