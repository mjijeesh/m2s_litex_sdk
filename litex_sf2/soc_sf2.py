"""
litex_sf2/soc_sf2.py — Base SmartFusion2 LiteX SoC & Build/Deployment Orchestrator.

Responsibilities:
  1. `_SF2SubsystemCRG` : Drives LiteX's `cd_sys` clock domain from `sf2_clk_rst`
     (`FIC_0_CLK`, 50 MHz) and holds fabric logic in reset until both FCCC `PLL_LOCK`
     and `CoreResetP` `MSS_READY` assert.
  2. `SmartFusion2SoC`  : Configures `SoCCore` for the hard `smartfusion2_m3` CPU,
     sets little-endian CSR ordering, 64-byte soft UART FIFOs at 115,200 baud,
     polled UART console mode, and registers the eNVM (`rom`) and partitioned 64 KB
     eSRAM (`main_ram` + `sram`) linker regions.
  3. `execute_target_build()` : Automates all hardware + firmware build and programming
     combinations (Libero full bitstream, FPGA fabric-only bitstream, Libero `UPDATE_ENVM`,
     OpenOCD eNVM-only flashing, OpenOCD direct eSRAM upload, and OpenOCD GDB server).
"""
import os
import shutil
import subprocess
from pathlib import Path
from typing import Optional

try:
    from migen import *
    from litex.soc.cores import cpu as litex_cpu_mod
    from litex.soc.integration.soc import SoCRegion
    from litex.soc.integration.soc_core import SoCCore
    from litex_sf2.cpu.smartfusion2_m3.core import SmartFusion2M3
except ImportError:
    Module = object
    SoCCore = object
    SoCRegion = None
    SmartFusion2M3 = None
    litex_cpu_mod = None
from litex_sf2.cpu.smartfusion2_m3.mss_config import MSSMinimalConfig
from litex_sf2.openocd import generate_envm_cfg, run_openocd_download


class _SF2SubsystemCRG(Module):
    """
    LiteX Clock and Reset Generator synchronized to SmartFusion2's FCCC PLL and
    CoreResetP power-on-reset sequencer.
    """
    def __init__(self, cpu: SmartFusion2M3):
        """Bind `cd_sys.clk` to `FIC_0_CLK` and `cd_sys.rst` to `~(MSS_READY & PLL_LOCK)`."""
        self.clock_domains.cd_sys = ClockDomain()
        self.comb += [
            self.cd_sys.clk.eq(cpu.fic0_clk),
            self.cd_sys.rst.eq(~(cpu.mss_ready & cpu.pll_lock)),
        ]


class SmartFusion2SoC(SoCCore):
    """
    Base SmartFusion2 Hard Cortex-M3 SoC using exclusively LiteX soft fabric peripherals.

    Memory Map:
      - `rom`      : `0x00000000` (256 KB eNVM boot mirror — executes upstream LiteX BIOS)
      - `main_ram` : `0x20000000` ( 32 KB eSRAM lower half — SerialBoot / OpenOCD app slot)
      - `sram`     : `0x20008000` ( 32 KB eSRAM upper half — `.data`, `.bss`, and stack)
      - `csr`      : `0x30000000` ( 64 KB FIC_0 Wishbone CSR peripheral bank)
    """
    def __init__(
        self,
        platform,
        mss_cfg: MSSMinimalConfig,
        sys_clk_freq: int = int(50e6),
        **kwargs,
    ):
        """Initialize `SoCCore` with `smartfusion2_m3` and register eNVM/eSRAM regions."""
        # Register custom hard-core CPU class with LiteX's CPU registry
        litex_cpu_mod.CPUS["smartfusion2_m3"] = SmartFusion2M3

        mss_cfg.fic0_clk_mhz = float(sys_clk_freq) / 1e6
        mss_cfg.validate()
        platform._sf2_mss_config = mss_cfg

        # Force hard-core memory & CSR settings (zero fabric BRAM wasted on ROM/SRAM)
        kwargs["cpu_type"]             = "smartfusion2_m3"
        kwargs["integrated_rom_size"]  = 0
        kwargs["integrated_sram_size"] = 0
        kwargs.setdefault("csr_ordering", "little")
        kwargs.setdefault("uart_name", "serial")
        kwargs.setdefault("uart_baudrate", 115200)
        kwargs.setdefault("uart_fifo_depth", 64)
        kwargs.setdefault("cpu_reset_address", 0x00000000)

        use_uart_polling = kwargs.pop("uart_polling", True)

        super().__init__(platform, int(sys_clk_freq), **kwargs)

        # Attach clock & reset domain driven by sf2_clk_rst
        self.submodules.crg = _SF2SubsystemCRG(self.cpu)

        # Register eNVM as `rom` and split 64 KB eSRAM into 32 KB `main_ram` + 32 KB `sram`
        if "rom" not in self.bus.regions:
            self.bus.add_region(
                "rom",
                SoCRegion(
                    origin=self.cpu.mem_map["rom"],
                    size=mss_cfg.envm_kb * 1024,
                    mode="rx",
                    cached=True,
                    linker=True,
                ),
            )
        if "main_ram" not in self.bus.regions:
            self.bus.add_region(
                "main_ram",
                SoCRegion(
                    origin=self.cpu.mem_map["main_ram"],
                    size=32 * 1024,
                    mode="rwx",
                    cached=True,
                    linker=True,
                ),
            )
        if "sram" not in self.bus.regions:
            self.bus.add_region(
                "sram",
                SoCRegion(
                    origin=self.cpu.mem_map["sram"],
                    size=32 * 1024,
                    mode="rwx",
                    cached=True,
                    linker=True,
                ),
            )
        if mss_cfg.with_mddr and "ddr2" not in self.bus.regions:
         ddr2_size = mss_cfg.mddr_size_mb * 1024 * 1024
         self.bus.add_region(
             "ddr2",
             SoCRegion(
                 origin=self.cpu.mem_map["ddr2"],
                 size=ddr2_size,
                 mode="rwx",
                 cached=True,
                 linker=False,
             ),
         )
         self.add_constant("WITH_MDDR", 1)
         self.add_constant("DDR2_BASE", self.cpu.mem_map["ddr2"])
         self.add_constant("DDR2_SIZE", ddr2_size)


        # Configure polled UART console & fast 2 KB power-on eSRAM sanity check in BIOS
        if use_uart_polling:
            self.add_constant("UART_POLLING")
        self.add_constant("MEMTEST_ADDR_SIZE", 2048)
        self.add_constant("MEMTEST_DATA_SIZE", 2048)

    def write_mss_tcl(self, output_dir: str) -> Path:
        """Write `gateware/litex_mss_config.tcl` and `litex_mss_config.json`."""
        return self.cpu.emit_tcl(Path(output_dir) / "gateware")["tcl"]


def clean_dedicated_pdc_pins(output_dir: str) -> None:
    """
    Remove dedicated non-GPIO silicon pins (`DEVRST_N`) from LiteX's auto-generated
    `*_io.pdc` constraint file.

    SmartFusion2's `SYSRESET` macro connects natively to the dedicated `DEVRST_N`
    pad; leaving a `set_io DEVRST_N` line in `*_io.pdc` triggers `PDC-01`/`PDC-13`
    errors during Libero Place-and-Route.
    """
    gw_dir = Path(output_dir) / "gateware"
    for pdc_path in gw_dir.glob("*_io.pdc"):
        lines = pdc_path.read_text(encoding="utf-8").splitlines()
        kept = [ln for ln in lines if "-pinname DEVRST_N" not in ln]
        pdc_path.write_text("\n".join(kept) + ("\n" if kept else ""), encoding="utf-8")

    for pdc_path in gw_dir.glob("*_io.pdc"):
     lines = pdc_path.read_text(encoding="utf-8").splitlines()
     kept = [
         ln for ln in lines
         if "-pinname DEVRST_N" not in ln and "{mddr_" not in ln
     ]
     pdc_path.write_text("\n".join(kept) + ("\n" if kept else ""), encoding="utf-8")


def run_libero_flow(
    output_dir: str,
    device: str,
    mode: str = "BITFILE",
    clean: bool = True,
    libero_bin: str = "",
    envm_cfg: str = "",
) -> None:
    """
    Invoke `libero/build_libero_project.tcl` in headless batch mode.

    Args:
        output_dir: LiteX build output directory (e.g. `build/creative_litex`).
        device: Full SmartFusion2 part number (e.g. `M2S025-1VF256`).
        mode: Libero flow stage (`CREATE`, `SYNTHESIZE`, `PLACE_AND_ROUTE`,
              `VERIFY_TIMING`, `BITFILE`, `UPDATE_ENVM`, `PROGRAM`, `ALL`).
        clean: Recreate `libero_prj` from scratch if `True`; reuse existing `.prjx` if `False`.
        libero_bin: Optional explicit path to `libero` executable.
        envm_cfg: Optional path to `ENVM.cfg` (pass `"NONE"` for FPGA-fabric-only builds).
    """
    sdk_root = Path(__file__).resolve().parents[1]
    tcl_script = sdk_root / "libero" / "build_libero_project.tcl"
    exe = libero_bin or os.environ.get("LIBERO_BIN") or shutil.which("libero") or "libero"
    clean_tok = "CLEAN" if clean else "KEEP"
    out_posix = Path(output_dir).resolve().as_posix()

    script_args = f"{out_posix} {device} {mode} {clean_tok}"
    if envm_cfg:
        script_args += f" {envm_cfg}"

    cmd = [exe, f"SCRIPT:{tcl_script.as_posix()}", f"SCRIPT_ARGS:{script_args}"]
    print(f"[SF2-Libero] Running batch flow ({mode}, {clean_tok}): {' '.join(cmd)}")
    subprocess.run(cmd, check=True)


def execute_target_build(soc: SmartFusion2SoC, builder, args) -> None:
    """
    Execute the requested combination of LiteX generation, BIOS compilation,
    Libero FPGA/eNVM build & programming, and/or OpenOCD JTAG operations.
    """
    out_dir = Path(builder.output_dir).resolve()
    bios_bin = out_dir / "software" / "bios" / "bios.bin"

    # -------------------------------------------------------------------------
    # Stage 1: LiteX Gateware + CSR Headers + Upstream BIOS Generation
    #          (Skipped when `--skip-litex-build` is passed for instant JTAG ops)
    # -------------------------------------------------------------------------
    if not getattr(args, "skip_litex_build", False):
        builder.build(run=False)
        clean_dedicated_pdc_pins(str(out_dir))

    # -------------------------------------------------------------------------
    # Stage 2: Resolve eNVM Image (`ENVM.cfg`) or FPGA-Fabric-Only Selection
    # -------------------------------------------------------------------------
    envm_cfg_path = ""
    envm_cfg_arg_for_tcl = ""
    gw_envm_cfg = out_dir / "gateware" / "ENVM.cfg"

    if getattr(args, "no_embed_bios", False) and not getattr(args, "envm_image", ""):
        # Explicitly remove any stale ENVM.cfg so Libero builds an FPGA-only .ppd
        if gw_envm_cfg.exists():
            gw_envm_cfg.unlink()
        soc.cpu.mss_config.envm_cfg_file = ""
        envm_cfg_arg_for_tcl = "NONE"
        print("[SF2-eNVM] FPGA-only mode requested (--no-embed-bios): eNVM client disabled.")
    else:
        src_img: Optional[Path] = None
        client_label = "LITEX_BIOS"
        if getattr(args, "envm_image", ""):
            src_img = Path(args.envm_image).resolve()
            client_label = "CUSTOM_FIRMWARE"
        elif bios_bin.exists():
            src_img = bios_bin

        if src_img is not None:
            cfg = generate_envm_cfg(src_img, gw_envm_cfg, client_name=client_label)
            envm_cfg_path = cfg.as_posix()
            envm_cfg_arg_for_tcl = envm_cfg_path
            soc.cpu.mss_config.envm_cfg_file = envm_cfg_path
            print(f"[SF2-eNVM] Prepared Libero eNVM client ({client_label}) from {src_img} -> {cfg}")

    if not getattr(args, "skip_litex_build", False) or not (out_dir / "gateware" / "litex_mss_config.tcl").exists():
        tcl_path = soc.write_mss_tcl(str(out_dir))
        print(f"[SF2-MSS] Wrote Libero MSS & Clock/Reset Tcl: {tcl_path}")

    # -------------------------------------------------------------------------
    # Stage 3: Libero SoC Synthesis / Place-and-Route / eNVM Update / FlashPro
    # -------------------------------------------------------------------------
    mode = args.libero_mode
    if mode is None:
        if args.build and args.load:
            mode = "ALL"
        elif args.build:
            mode = "BITFILE"
        elif args.load:
            prjx = out_dir / "libero_prj" / "litex_sf2_soc.prjx"
            mode = "UPDATE_ENVM" if (envm_cfg_path and prjx.exists() and getattr(args, "update_envm", False)) else "PROGRAM"
        elif getattr(args, "update_envm", False):
            mode = "UPDATE_ENVM"

    if mode is not None:
        do_clean = (not args.no_libero_clean) and (mode not in ("PROGRAM", "UPDATE_ENVM"))
        run_libero_flow(
            output_dir=str(out_dir),
            device=soc.cpu.mss_config.device,
            mode=mode,
            clean=do_clean,
            libero_bin=args.libero_bin,
            envm_cfg=envm_cfg_arg_for_tcl,
        )

    # -------------------------------------------------------------------------
    # Stage 4: Direct OpenOCD JTAG Operations (Zero FPGA Fabric Flash Wear!)
    # -------------------------------------------------------------------------
    # 4A. Flash compiled LiteX BIOS to eNVM (`0x60000000`) over OpenOCD
    if getattr(args, "prog_bios", False):
        if not bios_bin.exists():
            raise FileNotFoundError(f"LiteX BIOS binary not found at {bios_bin}. Build without --skip-litex-build first.")
        run_openocd_download(
            image_path=str(bios_bin),
            die=soc.cpu.mss_config.die,
            target_mem="envm",
            openocd_bin=args.openocd_bin,
            flashpro_port=args.flashpro_port,
            verify=(not args.no_openocd_verify),
        )

    # 4B. Flash an arbitrary user `.bin` image to eNVM (`0x60000000`) over OpenOCD
    if getattr(args, "prog_envm", ""):
        run_openocd_download(
            image_path=args.prog_envm,
            die=soc.cpu.mss_config.die,
            target_mem="envm",
            openocd_bin=args.openocd_bin,
            flashpro_port=args.flashpro_port,
            verify=(not args.no_openocd_verify),
        )

    # 4C. Upload & execute a `.bin` image directly in volatile eSRAM (`0x20000000`)
    if getattr(args, "run_esram", ""):
        run_openocd_download(
            image_path=args.run_esram,
            die=soc.cpu.mss_config.die,
            target_mem="esram",
            openocd_bin=args.openocd_bin,
            flashpro_port=args.flashpro_port,
            verify=(not args.no_openocd_verify),
        )

    # 4D. Launch persistent OpenOCD GDB server (`:3333`)
    if getattr(args, "openocd_gdb", False):
        run_openocd_download(
            die=soc.cpu.mss_config.die,
            openocd_bin=args.openocd_bin,
            flashpro_port=args.flashpro_port,
            gdb_server=True,
            gdb_port=args.gdb_port,
        )
