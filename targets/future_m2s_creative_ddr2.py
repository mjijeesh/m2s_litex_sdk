#!/usr/bin/env python3
"""
targets/future_m2s_creative.py — SmartFusion2 Creative Board LiteX SoC Target (v1.02).

Hardware Architecture:
- Silicon  : Microchip SmartFusion2 `M2S025-1VF256` (`PA4M2500_N`)
- CPU      : Hard ARM Cortex-M3 @ 100 MHz (`256 KB` eNVM @ `0x00000000`,
               `64 KB` eSRAM @ `0x20000000`, NO hard MSS peripherals enabled)
- Bridge   : `FIC_0` 32-bit AHB-Lite -> LiteX Wishbone CSR bus (`0x30000000`)
- Flash    : On-board 64-Mbit SST26VF064B LiteSPI (`0x50000000` normal / `0x70000000` XIP)
- Console  : LiteX Soft `UART` (`serial` on FTDI `G3`/`H3` @ exact `115,200` baud)
- Default  : LiteX `timer0` + LiteX `LedChaser` (`leds` on `J16`, `K16`, `M16`, `N16`)
- BootROM  : Upstream LiteX BIOS (`bios.bin`) compiled & embedded into eNVM (`ENVM.cfg`)
"""
import argparse
import sys
from pathlib import Path

# Allow running `./targets/future_m2s_creative.py` directly without prior pip install
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from migen import *
from litex.soc.cores.bitbang import I2CMaster
from litex.soc.cores.gpio import GPIOIn, GPIOOut
from litex.soc.cores.led import LedChaser
from litex.soc.cores.pwm import PWM
from litex.soc.cores.spi import SPIMaster
from litex.soc.integration.builder import Builder, builder_argdict, builder_args
from litex.soc.integration.soc_core import soc_core_argdict, soc_core_args

from litex_sf2.cpu.smartfusion2_m3.mss_config import MSSMinimalConfig
from litex_sf2.platforms import m2s_creative
from litex_sf2.soc_sf2 import SmartFusion2SoC, execute_target_build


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
        **kwargs,
    ):
        """
        Construct the Creative Board SoC with the requested soft LiteX peripherals.
        """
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
    g_main.add_argument("--spi-flash-mode",     default="1x",      choices=["1x", "4x"], help="SPI flash mode (default: 1x).")
    g_main.add_argument("--with-mikrobus-spi",  action="store_true", help="Enable LiteX soft SPIMaster on mikroBUS socket.")
    g_main.add_argument("--with-mikrobus-i2c",  action="store_true", help="Enable LiteX soft I2CMaster on mikroBUS socket.")
    g_main.add_argument("--with-arduino-spi",   action="store_true", help="Enable LiteX soft SPIMaster on Arduino header.")
    g_main.add_argument("--with-pwm",           action="store_true", help="Enable LiteX soft PWM core on Arduino M10.")
    g_main.add_argument("--with-mddr", action="store_true", help="Enable hard MSS MDDR (DDR2 x16 @ 0xA0000000).")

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
        **soc_kwargs,
    )

    builder = Builder(soc, **builder_argdict(args))
    if args.with_mddr:
        from pathlib import Path
        libmddr_dir = Path(__file__).resolve().parents[1] / "litex_sf2" / "software" / "libmddr"
        builder.add_software_package("libmddr", str(libmddr_dir))
        builder.add_software_library("libmddr")
        
    execute_target_build(soc, builder, args)


if __name__ == "__main__":
    main()