#!/usr/bin/env python3
"""
targets/future_m2s_creative_ddr2_eth.py — SmartFusion2 Creative Board LiteX SoC Target (v1.02).

Hardware Architecture:
- Silicon  : Microchip SmartFusion2 `M2S025-1VF256` (`PA4M2500_N`)
- CPU      : Hard ARM Cortex-M3 @ 100 MHz (`256 KB` eNVM @ `0x00000000`,
               `64 KB` eSRAM @ `0x20000000`, NO hard MSS peripherals enabled)
- Bridge   : `FIC_0` 32-bit AHB-Lite -> LiteX Wishbone CSR bus (`0x30000000`)
- Flash    : On-board 64-Mbit SST26VF064B LiteSPI (`0x50000000` normal / `0x70000000` XIP)
- Memory   : Optional hard MSS MDDR DDR2 x16 (`64 MiB` @ `0xA0000000`)
- Ethernet : Optional LiteEth RMII MAC (Waveshare DP83848 on PMOD + Arduino SCL `T6`)
- Console  : LiteX Soft `UART` (`serial` on FTDI `G3`/`H3` @ exact `115,200` baud)
- Default  : LiteX `timer0` + LiteX `LedChaser` (`leds` on `J16`, `K16`, `M16`, `N16`)
- BootROM  : Upstream LiteX BIOS (`bios.bin`) compiled & embedded into eNVM (`ENVM.cfg`)
"""
import argparse
import re
import sys
from pathlib import Path

# Allow running `./targets/future_m2s_creative_ddr2_eth.py` directly without prior pip install
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from migen import *
from migen.fhdl.specials import Memory, READ_FIRST, WRITE_FIRST

from litex.build.generic_platform import IOStandard, Pins, Subsignal
from litex.build.io import SDRInput, SDROutput
from litex.soc.cores.bitbang import I2CMaster
from litex.soc.cores.gpio import GPIOIn, GPIOOut
from litex.soc.cores.led import LedChaser
from litex.soc.cores.pwm import PWM
from litex.soc.cores.spi import SPIMaster
from litex.soc.integration.builder import Builder, builder_argdict, builder_args
from litex.soc.integration.soc_core import soc_core_argdict, soc_core_args

from liteeth.phy.rmii import LiteEthPHYRMII

from litex_sf2.cpu.smartfusion2_m3.mss_config import MSSMinimalConfig
from litex_sf2.platforms import m2s_creative
from litex_sf2.soc_sf2 import SmartFusion2SoC, execute_target_build


# -----------------------------------------------------------------------------
# 1. Fallback SDRInput / SDROutput Lowering for Microchip SmartFusion2
# -----------------------------------------------------------------------------
# LiteEthPHYRMII wraps its 50 MHz RMII I/O pads in Migen SDRInput/SDROutput
# primitives to register signals close to the pad edge. Because some Microsemi
# Libero toolchain backends do not register SDRInput/SDROutput overrides by
# default, this fallback lowers each primitive into a clean synchronous D-FF
# clocked by dr.clk in a dedicated reset-less clock domain.
class _SF2SDRIOImpl(Module):
    def __init__(self, dr):
        self.clock_domains.cd_sdr = ClockDomain(reset_less=True)
        self.comb += self.cd_sdr.clk.eq(dr.clk)
        self.sync.sdr += dr.o.eq(dr.i)


class _SF2SDRInput:
    @staticmethod
    def lower(dr):
        return _SF2SDRIOImpl(dr)


class _SF2SDROutput:
    @staticmethod
    def lower(dr):
        return _SF2SDRIOImpl(dr)


def register_sf2_sdr_overrides(platform):
    """Install SF2 SDR lowering hooks only if the platform lacks built-in ones."""
    overrides = platform.toolchain.special_overrides
    if SDRInput not in overrides:
        overrides[SDRInput] = _SF2SDRInput
    if SDROutput not in overrides:
        overrides[SDROutput] = _SF2SDROutput


# -----------------------------------------------------------------------------
# 2. Creative Board M2S025-1VF256 RMII + MDIO Pin Extension
# -----------------------------------------------------------------------------
# Uses raw VF256 package pin names to guarantee exact bit-lane ordering:
#   rx_data[0] = L14, rx_data[1] = L13
#   tx_data[0] = L12, tx_data[1] = T6 (Arduino SCL, needed because PMOD has 8 I/Os)
# Omitting rst_n causes LiteEthPHYRMII to skip hardware reset pad instantiation;
# including mdio/mdc instantiates LiteEthPHYMDIO (BIBUF on M15, output on N15).
_creative_dp83848_rmii_io = [
    ("eth_clocks", 0,
        Subsignal("ref_clk", Pins("N14")),
        IOStandard("LVCMOS33"),
    ),
    ("eth", 0,
        Subsignal("crs_dv",  Pins("M13")),
        Subsignal("rx_data", Pins("L14 L13")),
        Subsignal("tx_en",   Pins("L11")),
        Subsignal("tx_data", Pins("L12 T6")),
        Subsignal("mdio",    Pins("M15")),
        Subsignal("mdc",     Pins("N15")),
        IOStandard("LVCMOS33"),
    ),
]



class BaseSoC(SmartFusion2SoC):
    """
    Configurable LiteX SoC for the Future Electronics SmartFusion2 Creative Board.
    All I/O peripherals are implemented as soft LiteX cores over `FIC_0`.
    """
    def __init__(
        self,
        mss_clk_freq: int = int(100e6),
        sys_clk_freq: int = int(50e6),
        with_leds: bool = True,
        with_buttons: bool = False,
        with_pmod_gpio: bool = False,
        with_spi_flash: bool = False,
        with_spi_flash_xip: bool = False,
        spi_flash_mode: str = "1x",
        with_mikrobus_spi: bool = False,
        with_mikrobus_i2c: bool = False,
        with_arduino_spi: bool = False,
        with_pwm: bool = False,
        with_mddr: bool = False,
        with_ethernet: bool = False,
        eth_ip: str = "192.168.20.74",
        remote_ip: str = "192.168.20.94",
        **kwargs,
    ):
        """
        Construct the Creative Board SoC with the requested soft LiteX peripherals.
        """
        if with_pmod_gpio and with_ethernet:
            raise ValueError(
                "Cannot enable --with-pmod-gpio and --with-ethernet simultaneously "
                "(shared PMOD pins L11, L14, N14, M15)."
            )

        platform = m2s_creative.Platform()
        mss_cfg = MSSMinimalConfig(
            board_name="m2s_creative",
            device="M2S025-1VF256",
            mss_clk_mhz=float(mss_clk_freq) / 1e6,
            fic0_clk_mhz=float(sys_clk_freq) / 1e6,
            with_mddr=with_mddr,
            mddr_size_mb=64 if with_mddr else 0,
        )

        kwargs.setdefault(
            "ident",
            "LiteX SoC on SmartFusion2 Creative Board (v1.02 - M3 + FIC_0 Soft IP)",
        )
        super().__init__(
            platform=platform,
            mss_cfg=mss_cfg,
            sys_clk_freq=int(sys_clk_freq),
            **kwargs,
        )

        # 1. User LEDs (`J16`, `K16`, `M16`, `N16`) — LiteX LedChaser (enabled by default)
        if with_leds:
            self.leds = LedChaser(
                pads=platform.request_all("user_led"),
                sys_clk_freq=int(sys_clk_freq),
            )

        # 2. User Pushbuttons (`SW2` = `H12`, `SW3` = `H13`) — LiteX GPIOIn + FabricIrq2
        if with_buttons:
            self.buttons = GPIOIn(
                pads=platform.request_all("user_btn"),
                with_irq=True,
            )
            self.irq.add("buttons", use_loc_if_exists=True)

        # 3. PMOD 4-bit Digital Output (`L11`, `L14`, `N14`, `M15`) — LiteX GPIOOut
        if with_pmod_gpio:
            self.pmod_gpio = GPIOOut(pads=platform.request("pmod_gpio"))

        # 4. On-Board 64-Mbit SST26VF064B Serial Flash — LiteSPI (MMAP + Master + 0x98 Unlock)
        if with_spi_flash_xip:
            with_spi_flash = True
            # Override SoC's active mem_map dictionary (copied during super().__init__)
            # to place spiflash in FIC_0 Region 2 (0x70000000, ARMv7-M Executable External RAM).
            self.mem_map["spiflash"] = 0x70000000

        if with_spi_flash:
            from litespi.modules import SST26VF064B
            from litespi.opcodes import SpiNorFlashOpCodes as Codes

            if spi_flash_mode == "4x":
                self.add_spi_flash(
                    name="spiflash",
                    mode="4x",
                    module=SST26VF064B(Codes.READ_1_1_4, erase_cmd=Codes.BE_4K),
                    with_master=True,
                    software_debug=False,
                )
                self.add_constant("SPIFLASH_MODULE_QUAD_ENABLE_WRR_CR1_BIT1", 1)
            else:
                wp_n   = platform.request("spiflash_wp_n")
                hold_n = platform.request("spiflash_hold_n")
                self.comb += [wp_n.eq(1), hold_n.eq(1)]
                self.add_spi_flash(
                    name="spiflash",
                    mode="1x",
                    module=SST26VF064B(Codes.READ_1_1_1, erase_cmd=Codes.BE_4K),
                    with_master=True,
                    software_debug=False,
                )

            spiflash_origin = self.bus.regions["spiflash"].origin
            self.add_constant("FLASH_BOOT_ADDRESS", spiflash_origin + 0x20000)
            self.add_constant("SPIFLASH_UNPROTECT", 1)
            if with_spi_flash_xip:
                self.add_constant("SPIFLASH_XIP_ADDRESS", spiflash_origin + 0x20000)

        # 5. mikroBUS Socket SPI Master (`R12`, `R13`, `T13`, `T12`)
        if with_mikrobus_spi:
            self.mikrobus_spi = SPIMaster(
                pads=platform.request("mikrobus_spi"),
                data_width=8,
                sys_clk_freq=int(sys_clk_freq),
                spi_clk_freq=int(4e6),
            )

        # 6. mikroBUS Socket Bit-Banged I2C Master (`T7`, `R6`)
        if with_mikrobus_i2c:
            self.mikrobus_i2c = I2CMaster(pads=platform.request("mikrobus_i2c"))

        # 7. Arduino Shield Header SPI Master (`P13`, `P10`, `P12`, `N10`)
        if with_arduino_spi:
            self.arduino_spi = SPIMaster(
                pads=platform.request("arduino_spi"),
                data_width=8,
                sys_clk_freq=int(sys_clk_freq),
                spi_clk_freq=int(10e6),
            )

        # 8. Arduino Header PWM Output (`M10`)
        if with_pwm:
            self.pwm = PWM(pwm=platform.request("arduino_pwm"))

        # Guard against conflicting PMOD pin requests at SoC construction time
        if with_pmod_gpio and with_ethernet:
            raise ValueError(
                "Cannot enable --with-pmod-gpio and --with-ethernet simultaneously "
                "(shared PMOD pins L11, L14, N14, M15)."
            )

        # 9. Ethernet (Waveshare DP83848 RMII via PMOD + Arduino SCL T6)
        if with_ethernet:
            # Ensure Migen can lower LiteEthPHYRMII's SDRInput/SDROutput specials
            register_sf2_sdr_overrides(platform)

            # Register the 9 RMII + MDIO pads with the Creative Board platform
            platform.add_extension(_creative_dp83848_rmii_io)

            # Place the 8 KiB ETHMAC RX/TX packet SRAM inside the active FIC_0
            # Wishbone window (0x30100000 = CSR_BASE + 1 MiB) so it avoids MSS MDDR.
            self.mem_map["ethmac"] = self.mem_map["csr"] + 0x00100000

            # Request the raw N14 50 MHz input pad and promote it through a
            # SmartFusion2 CLKINT buffer onto a global low-skew clock spine.
            raw_eth_clocks = platform.request("eth_clocks")
            eth_clocks_buf = Record([("ref_clk", 1)])
            self.specials += Instance("CLKINT",
                i_A=raw_eth_clocks.ref_clk,
                o_Y=eth_clocks_buf.ref_clk,
            )

            # refclk_cd=None tells LiteEthPHYRMII that the Waveshare board drives
            # the 50 MHz REF_CLK externally (input-only, preventing bus contention).
            self.ethphy = LiteEthPHYRMII(
                clock_pads=eth_clocks_buf,
                pads=platform.request("eth"),
                refclk_cd=None,
            )

            # Attach LiteEthMAC to Wishbone + CSRs + FabricIrq3.
            # nrxslots=2 and ntxslots=2 are mandatory so ETHMAC_TX aligns to a 4 KiB
            # boundary (0x30101000, adr[9]==0 for slot0), avoiding the 1-slot decoder bug.
            self.add_ethernet(
                phy=self.ethphy,
                local_ip=eth_ip,
                remote_ip=remote_ip,
                nrxslots=2,
                ntxslots=2,
                software_debug=False,
            )

            # Constrain external 50 MHz (20 ns) RMII clock in Libero SDC
            platform.add_period_constraint(raw_eth_clocks.ref_clk, 1e9 / 50e6)

    def get_fragment(self):
        """
        Post-finalization Migen hook executed once right before Verilog emission.
        Switches all large synchronous memories (depth >= 64, no async_read ports)
        from WRITE_FIRST to READ_FIRST so Migen emits `dat <= mem[adr]` instead of
        `adr_r <= adr; assign dat = mem[adr_r];`, enabling SmartFusion2 RAM1K18
        (LSRAM) inference instead of cascading RAM64x18 (uSRAM) blocks.
        """
        frag = super().get_fragment()
        for special in frag.specials:
            if isinstance(special, Memory) and special.depth >= 64:
                has_async_read = any(port.async_read for port in special.ports)
                if not has_async_read:
                    for port in special.ports:
                        if port.mode == WRITE_FIRST:
                            port.mode = READ_FIRST
                print(
                    f"[SF2-RAM] {special.name_override}: {special.depth}x{special.width} "
                    f"(async_read={has_async_read}, modes={[p.mode for p in special.ports]})"
                )
        return frag

    


def main() -> None:
    """Parse CLI arguments, instantiate `BaseSoC`, and run the requested build/load flow."""
    parser = argparse.ArgumentParser(
        description="SmartFusion2 Creative Board LiteX SoC Builder & Programmer (SDK v1.02)",
        conflict_handler="resolve",
    )

    # Register upstream LiteX args first so our explicit --sys-clk-freq wins cleanly
    builder_args(parser)
    soc_core_args(parser)

    # --- Primary Build, Program & Clock Options ---
    g_main = parser.add_argument_group("Build, Clock & Soft Peripheral Options")
    g_main.add_argument("--build",              action="store_true", help="Run Libero synthesis, P&R, timing & generate bitstream.")
    g_main.add_argument("--load",               action="store_true", help="Program SmartFusion2 via Libero FlashPro5 JTAG.")
    g_main.add_argument("--mss-clk-freq",       default=100e6, type=float, help="Hard Cortex-M3 clock in Hz (default: 100e6).")
    g_main.add_argument("--sys-clk-freq",       default=50e6,  type=float, help="LiteX fabric / FIC_0 clock in Hz (default: 50e6).")
    g_main.add_argument("--no-leds",            action="store_true", help="Disable default LiteX LedChaser core.")
    g_main.add_argument("--with-buttons",       action="store_true", help="Enable LiteX GPIOIn + IRQ on user buttons SW2/SW3.")
    g_main.add_argument("--with-pmod-gpio",     action="store_true", help="Enable LiteX 4-bit GPIOOut on PMOD connector.")
    g_main.add_argument("--with-spi-flash",     action="store_true", help="Enable LiteSPI MMAP + Master on SST26VF064B (@ 0x50000000).")
    g_main.add_argument("--with-spi-flash-xip", action="store_true", help="Enable LiteSPI @ 0x70000000 (FIC_0 Region 2) for Cortex-M3 XIP.")
    g_main.add_argument("--spi-flash-mode",     default="1x", choices=["1x", "4x"], help="SPI flash mode (default: 1x).")
    g_main.add_argument("--with-mikrobus-spi",  action="store_true", help="Enable LiteX soft SPIMaster on mikroBUS socket.")
    g_main.add_argument("--with-mikrobus-i2c",  action="store_true", help="Enable LiteX soft I2CMaster on mikroBUS socket.")
    g_main.add_argument("--with-arduino-spi",   action="store_true", help="Enable LiteX soft SPIMaster on Arduino header.")
    g_main.add_argument("--with-pwm",           action="store_true", help="Enable LiteX soft PWM core on Arduino M10.")
    g_main.add_argument("--with-mddr",          action="store_true", help="Enable hard MSS MDDR (DDR2 x16 @ 0xA0000000).")
    g_main.add_argument("--with-ethernet",      action="store_true", help="Enable LiteEth RMII MAC (DP83848).")
    g_main.add_argument("--eth-ip",             default="192.168.20.74", help="Local SoC IPv4 address.")
    g_main.add_argument("--remote-ip",          default="192.168.20.94", help="Host PC IPv4 address.")

    # --- Libero Stage & eNVM / FPGA Partitioning Options ---
    g_lib = parser.add_argument_group("Libero Flow & FPGA/eNVM Bitstream Selection")
    g_lib.add_argument(
        "--libero-mode",
        default=None,
        choices=[
            "CREATE", "SYNTHESIZE", "PLACE_AND_ROUTE", "VERIFY_TIMING",
            "BITFILE", "UPDATE_ENVM", "PROGRAM", "ALL",
        ],
        help="Run a specific Libero Tcl flow stage (overrides default --build / --load stage).",
    )
    g_lib.add_argument("--libero-bin",         default="",          help="Path to Libero executable (or set LIBERO_BIN).")
    g_lib.add_argument("--no-libero-clean",    action="store_true", help="Reuse existing libero_prj instead of recreating.")
    g_lib.add_argument("--no-embed-bios",      action="store_true", help="FPGA-ONLY bitstream: omit eNVM client from Libero .ppd.")
    g_lib.add_argument("--update-envm",        action="store_true", help="Update eNVM client in existing libero_prj & program (skips synth/P&R).")
    g_lib.add_argument("--envm-image",         default="",          help="Embed a custom .bin/.hex into Libero ENVM.cfg instead of bios.bin.")

    # --- Direct OpenOCD JTAG Operations (Zero FPGA Fabric Flash Wear!) ---
    g_ocd = parser.add_argument_group("OpenOCD Direct eNVM, eSRAM & GDB Operations")
    g_ocd.add_argument("--skip-litex-build",   action="store_true", help="Skip LiteX Verilog/BIOS regeneration (fast JTAG-only actions).")
    g_ocd.add_argument("--prog-bios",          action="store_true", help="Flash compiled software/bios/bios.bin to eNVM (0x60000000) via OpenOCD.")
    g_ocd.add_argument("--prog-envm",          default="",          help="Flash a custom .bin image to eNVM (0x60000000) via OpenOCD.")
    g_ocd.add_argument("--run-esram",          default="",          help="Upload & run a .bin directly in eSRAM (0x20000000) via OpenOCD.")
    g_ocd.add_argument("--openocd-gdb",        action="store_true", help="Start persistent OpenOCD GDB server on --gdb-port.")
    g_ocd.add_argument("--gdb-port",           default=3333, type=int, help="TCP port for --openocd-gdb (default: 3333).")
    g_ocd.add_argument("--openocd-bin",        default="",          help="Explicit path to SoftConsole openocd binary.")
    g_ocd.add_argument("--flashpro-port",      default="",          help="Optional FlashPro port selector.")
    g_ocd.add_argument("--no-openocd-verify",  action="store_true", help="Skip OpenOCD verify_image pass after download.")

    args = parser.parse_args()

    if not args.output_dir:
        args.output_dir = "build/creative_litex"

    soc_kwargs = soc_core_argdict(args)
    soc_kwargs.pop("sys_clk_freq", None)

    soc = BaseSoC(
        mss_clk_freq=int(args.mss_clk_freq),
        sys_clk_freq=int(args.sys_clk_freq),
        with_leds=(not args.no_leds),
        with_buttons=args.with_buttons,
        with_pmod_gpio=args.with_pmod_gpio,
        with_spi_flash=args.with_spi_flash,
        with_spi_flash_xip=args.with_spi_flash_xip,
        spi_flash_mode=args.spi_flash_mode,
        with_mikrobus_spi=args.with_mikrobus_spi,
        with_mikrobus_i2c=args.with_mikrobus_i2c,
        with_arduino_spi=args.with_arduino_spi,
        with_pwm=args.with_pwm,
        with_mddr=args.with_mddr,
        with_ethernet=args.with_ethernet,
        eth_ip=args.eth_ip,
        remote_ip=args.remote_ip,
        **soc_kwargs,
    )

    builder = Builder(soc, **builder_argdict(args))

    # Force LiteEth TX/RX packet slot arrays into RAM1K18 (LSRAM) instead of RAM64x18 (uSRAM).
    orig_builder_build = builder.build

    def _build_with_lsram(*b_args, **b_kwargs):
        res = orig_builder_build(*b_args, **b_kwargs)
        for vpath in Path(builder.gateware_dir).glob("*.v"):
            txt = vpath.read_text()
            patched, count = re.subn(
                r"^(reg \[31:0\] mac_sram_(?:reader|writer)_slot\d+\[0:\d+\]);$",
                r'\1 /* synthesis syn_ramstyle = "lsram" */;',
                txt,
                flags=re.MULTILINE,
            )
            if count:
                vpath.write_text(patched)
                print(
                    f'[SF2-RAM] Forced syn_ramstyle="lsram" on {count} '
                    f"LiteEth SRAM arrays in {vpath.name}"
                )
        return res

    builder.build = _build_with_lsram

    if args.with_mddr:
        libmddr_dir = Path(__file__).resolve().parents[1] / "litex_sf2" / "software" / "libmddr"
        builder.add_software_package("libmddr", str(libmddr_dir))
        builder.add_software_library("libmddr")

    execute_target_build(soc, builder, args)


if __name__ == "__main__":
    main()